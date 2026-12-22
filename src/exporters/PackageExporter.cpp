#include "exporters/PackageExporter.h"

#include "exporters/ExportUtils.h"
#include "exporters/LuaAnimation.h"
#include "exporters/LuaExport.h"
#include "formats/s3o/S3OFormat.h"
#include "materials/Texture.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace rme {
namespace {

namespace fs = std::filesystem;

template <typename T>
Result<T> failureFromDiagnostics(std::vector<Diagnostic> diagnostics, std::string fallback) {
    const bool hasError = std::any_of(diagnostics.begin(), diagnostics.end(),
                                      [](const Diagnostic& d) { return d.severity == Severity::Error; });
    if (!hasError) {
        if (diagnostics.empty()) return Result<T>::failure(std::move(fallback));
        diagnostics.push_back(Diagnostic::error(std::move(fallback)));
    }
    Result<T> result;
    result.diagnostics = std::move(diagnostics);
    return result;
}

void appendDiagnosticUnique(std::vector<Diagnostic>& target, const Diagnostic& diagnostic) {
    for (const Diagnostic& existing : target) {
        if (existing.severity == diagnostic.severity && existing.message == diagnostic.message) return;
    }
    target.push_back(diagnostic);
}

void appendDiagnosticsUnique(std::vector<Diagnostic>& target,
                             const std::vector<Diagnostic>& source) {
    for (const Diagnostic& diagnostic : source) appendDiagnosticUnique(target, diagnostic);
}

std::string normalizeSeparators(std::string text) {
    for (char& c : text) {
        if (c == '\\') c = '/';
    }
    return text;
}

/// Normalizes a relative output path: forward slashes, no "." components,
/// rejects absolute paths/drive prefixes, NUL bytes and ".." components.
bool normalizeRelativeFilePath(const std::string& raw, std::string& out, std::string& error) {
    std::string text = export_detail::trimCopy(raw);
    text = normalizeSeparators(std::move(text));
    if (text.empty()) {
        error = "path is empty";
        return false;
    }
    if (text.find('\0') != std::string::npos) {
        error = "path contains a NUL byte";
        return false;
    }
    if (!text.empty() && (text.front() == '/' || text.front() == '\\')) {
        error = "absolute paths are not allowed";
        return false;
    }
    if (text.size() >= 2 && std::isalpha(static_cast<unsigned char>(text[0])) && text[1] == ':') {
        error = "absolute paths and drive prefixes are not allowed";
        return false;
    }
    {
        const fs::path candidate(text);
        if (candidate.is_absolute() || candidate.has_root_name() ||
            candidate.has_root_directory() || candidate.has_root_path()) {
            error = "absolute paths are not allowed";
            return false;
        }
    }

    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t slash = text.find('/', start);
        const std::string component = slash == std::string::npos
                                          ? text.substr(start)
                                          : text.substr(start, slash - start);
        start = slash == std::string::npos ? text.size() + 1 : slash + 1;
        if (component.empty() || component == ".") continue;
        if (component == "..") {
            error = "path must not contain '..'";
            return false;
        }
        parts.push_back(component);
    }
    if (parts.empty()) {
        error = "path does not name a file";
        return false;
    }
    out.clear();
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back('/');
        out += parts[i];
    }
    return true;
}

fs::path resolveRootPath(const fs::path& root) {
    std::error_code ec;
    fs::path absolute = fs::absolute(root, ec);
    if (ec) absolute = root;
    absolute = absolute.lexically_normal();
    const fs::path canonical = fs::weakly_canonical(absolute, ec);
    if (!ec) return canonical;
    return absolute;
}

bool pathWithinRoot(const fs::path& canonicalRoot, const fs::path& target) {
    std::error_code ec;
    const fs::path canonicalTarget = fs::weakly_canonical(target, ec);
    const fs::path check = ec ? target.lexically_normal() : canonicalTarget;
    const fs::path relative = check.lexically_relative(canonicalRoot);
    if (relative.empty() || relative.is_absolute()) return false;
    const std::string text = relative.generic_string();
    if (text == "." || text == ".." || text.rfind("../", 0) == 0) return false;
    return true;
}

bool writeBytesAtomic(const fs::path& path, const uint8_t* data, size_t size, std::string& error) {
    if (size > static_cast<size_t>(std::numeric_limits<std::streamsize>::max())) {
        error = "file is too large to write";
        return false;
    }
    std::error_code ec;
    const fs::path parent = path.parent_path();
    if (!parent.empty()) {
        fs::create_directories(parent, ec);
        if (ec) {
            error = "cannot create directory '" + parent.string() + "': " + ec.message();
            return false;
        }
    }
    if (fs::is_directory(path, ec)) {
        error = "target path is a directory";
        return false;
    }

    fs::path temporary = path;
    temporary += ".rme.tmp";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) {
            error = "cannot open temporary file '" + temporary.string() + "' for writing";
            return false;
        }
        if (size > 0) {
            out.write(reinterpret_cast<const char*>(data), static_cast<std::streamsize>(size));
        }
        out.flush();
        if (!out) {
            out.close();
            std::error_code removeEc;
            fs::remove(temporary, removeEc);
            error = "failed while writing file";
            return false;
        }
        out.close();
        if (!out) {
            std::error_code removeEc;
            fs::remove(temporary, removeEc);
            error = "failed while closing file";
            return false;
        }
    }
    fs::rename(temporary, path, ec);
    if (ec) {
        std::error_code removeEc;
        fs::remove(temporary, removeEc);
        error = "cannot replace target file: " + ec.message();
        return false;
    }
    return true;
}

bool readTextureAssetBytes(const TextureAsset& asset, std::vector<uint8_t>& out, std::string& detail) {
    if (!asset.data.empty()) {
        out = asset.data;
        return true;
    }
    if (!asset.originalPath.empty()) {
        std::ifstream in(asset.originalPath, std::ios::binary);
        if (!in) {
            detail = "cannot read source file '" + asset.originalPath + "'";
            return false;
        }
        out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if (in.bad()) {
            out.clear();
            detail = "failed reading source file '" + asset.originalPath + "'";
            return false;
        }
        if (out.empty()) {
            detail = "source file '" + asset.originalPath + "' is empty";
            return false;
        }
        return true;
    }
    detail = "asset has no embedded bytes and no source path";
    return false;
}

/// Normalizes a texture reference into a safe path relative to outputDir.
/// A single leading slash is stripped (and reported to the caller); UNC paths,
/// absolute drive paths, NUL bytes and ".." components are rejected and must be
/// remapped by the caller. Single-component paths go into textureDir, and a
/// leading textureDir component is replaced with its exact configured spelling
/// so the on-disk directory matches the S3O reference on case-sensitive systems.
bool normalizeTexturePath(const std::string& raw, const std::string& textureDir, std::string& out,
                          bool& strippedLeadingSlash, bool normalizeTextureDirPrefix = true) {
    strippedLeadingSlash = false;
    std::string text = export_detail::trimCopy(raw);
    text = normalizeSeparators(std::move(text));
    if (text.empty() || text.find('\0') != std::string::npos) return false;
    if (text.size() >= 2 && text[0] == '/' && text[1] == '/') return false; // UNC/rooted UNC
    if (!text.empty() && text[0] == '/') {
        text.erase(text.begin());
        strippedLeadingSlash = true;
    }
    if (text.empty()) return false;
    if (text.size() >= 2 && std::isalpha(static_cast<unsigned char>(text[0])) && text[1] == ':') {
        return false;
    }

    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t slash = text.find('/', start);
        const std::string component = slash == std::string::npos
                                          ? text.substr(start)
                                          : text.substr(start, slash - start);
        start = slash == std::string::npos ? text.size() + 1 : slash + 1;
        if (component.empty() || component == ".") continue;
        if (component == "..") return false;
        parts.push_back(component);
    }
    if (parts.empty()) return false;
    if (parts.size() == 1) {
        out = textureDir + "/" + parts[0];
        return true;
    }

    std::vector<std::string> dirParts;
    {
        size_t dirStart = 0;
        while (dirStart <= textureDir.size()) {
            const size_t slash = textureDir.find('/', dirStart);
            const std::string component =
                slash == std::string::npos ? textureDir.substr(dirStart)
                                           : textureDir.substr(dirStart, slash - dirStart);
            dirStart = slash == std::string::npos ? textureDir.size() + 1 : slash + 1;
            if (!component.empty()) dirParts.push_back(component);
        }
    }
    if (normalizeTextureDirPrefix && !dirParts.empty() && parts.size() > dirParts.size()) {
        bool prefixMatches = true;
        for (size_t i = 0; i < dirParts.size(); ++i) {
            if (export_detail::asciiLower(parts[i]) !=
                export_detail::asciiLower(dirParts[i])) {
                prefixMatches = false;
                break;
            }
        }
        if (prefixMatches) {
            out = textureDir;
            for (size_t i = dirParts.size(); i < parts.size(); ++i) {
                out.push_back('/');
                out += parts[i];
            }
            return true;
        }
    }

    out.clear();
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back('/');
        out += parts[i];
    }
    return true;
}

bool resolveTextureDirectory(const ExportSettings& settings, std::string& textureDir,
                             std::string& error) {
    textureDir = "unittextures";
    const std::string rawTextureDir = export_detail::trimCopy(settings.textureDir);
    if (rawTextureDir.empty()) return true;
    std::string dirError;
    std::string normalized;
    if (!normalizeRelativeFilePath(rawTextureDir, normalized, dirError)) {
        error = "Invalid exportSettings.textureDir '" + settings.textureDir + "': " + dirError;
        return false;
    }
    textureDir = normalized;
    return true;
}

std::vector<uint8_t> textToBytes(const std::string& text) {
    std::vector<uint8_t> bytes;
    bytes.reserve(text.size());
    for (char c : text) bytes.push_back(static_cast<uint8_t>(c));
    return bytes;
}

TextureExportOptions buildTextureExportOptions(const ExportSettings& settings) {
    TextureExportOptions options;
    options.format = settings.textureConvertOnExport ? settings.textureFormat
                                                     : TextureExportFormat::Original;
    options.colorDepth = settings.textureColorDepth;
    options.preserveAlpha = settings.texturePreserveAlpha;
    options.rleCompression = settings.textureRleCompression;
    return options;
}

std::string firstFailureMessage(const std::vector<Diagnostic>& diagnostics,
                                const std::string& fallback) {
    std::string firstNonEmpty;
    for (const Diagnostic& diagnostic : diagnostics) {
        if (diagnostic.message.empty()) continue;
        if (diagnostic.severity == Severity::Error) return diagnostic.message;
        if (firstNonEmpty.empty()) firstNonEmpty = diagnostic.message;
    }
    return firstNonEmpty.empty() ? fallback : firstNonEmpty;
}

std::string normalizeFormatExtension(const std::string& raw) {
    std::string text = export_detail::trimCopy(raw);
    while (!text.empty() && text.front() == '.') text.erase(text.begin());
    if (text.empty()) return {};
    std::string out;
    out.reserve(text.size());
    for (unsigned char c : text) {
        if (c >= 'A' && c <= 'Z') {
            out.push_back(static_cast<char>(c - 'A' + 'a'));
        } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            out.push_back(static_cast<char>(c));
        } else {
            return {};
        }
    }
    return out;
}

std::string textureAssetFormatExtension(const TextureAsset* asset) {
    if (asset == nullptr) return {};
    return normalizeFormatExtension(asset->format);
}

bool pathHasExtension(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    const size_t basenameStart = slash == std::string::npos ? 0 : slash + 1;
    const size_t dot = path.find_last_of('.');
    return dot != std::string::npos && dot > basenameStart;
}

std::string replaceFinalExtension(const std::string& path, const std::string& extension) {
    const size_t slash = path.find_last_of('/');
    const size_t basenameStart = slash == std::string::npos ? 0 : slash + 1;
    const size_t dot = path.find_last_of('.');
    if (dot != std::string::npos && dot > basenameStart) {
        return path.substr(0, dot) + "." + extension;
    }
    return path + "." + extension;
}

std::string defaultTextureRelPath(const std::string& textureDir, const std::string& namePrefix,
                                  int slotIndex, bool exporting, TextureExportFormat format,
                                  const TextureAsset* asset) {
    const std::string base =
        textureDir + "/" + namePrefix + "_tex" + std::to_string(slotIndex + 1);
    if (!exporting) return base + ".png";
    std::string extension;
    if (format == TextureExportFormat::Original) {
        extension = textureAssetFormatExtension(asset);
        if (extension.empty()) extension = "png";
    } else {
        extension = textureExportExtension(format);
        if (extension.empty()) extension = format == TextureExportFormat::Png ? "png" : "tga";
    }
    return base + "." + extension;
}

std::string applyTextureOutputExtension(const std::string& relPath, TextureExportFormat format,
                                        const TextureAsset* asset,
                                        const std::string& convertedFormat) {
    if (format == TextureExportFormat::Original) {
        if (pathHasExtension(relPath)) return relPath;
        const std::string extension = textureAssetFormatExtension(asset);
        if (extension.empty()) return relPath;
        return relPath + "." + extension;
    }
    std::string extension = textureExportExtension(format);
    if (extension.empty()) extension = normalizeFormatExtension(convertedFormat);
    if (extension.empty()) extension = format == TextureExportFormat::Png ? "png" : "tga";
    return replaceFinalExtension(relPath, extension);
}

std::string makeS3OHeaderTextureReference(const std::string& relPath,
                                          const std::string& textureDir) {
    if (export_detail::asciiLower(textureDir) == "unittextures") {
        const std::string prefix = textureDir + "/";
        if (relPath.size() > prefix.size() &&
            export_detail::startsWithIgnoreCase(relPath, prefix)) {
            return relPath.substr(prefix.size());
        }
    }
    return relPath;
}

struct TextureSlotPlan {
    std::string label;
    std::string rawInput;
    bool referenced = false;
    bool needed = false;
    bool hasBytes = false;
    const TextureAsset* asset = nullptr;
    std::vector<uint8_t> bytes;
    std::string sourceDetail;
    std::string relPath;
    std::string headerRef;
};

struct TextureSlotsResolved {
    std::string slot1Raw;
    const TextureAsset* slot1Asset = nullptr;
    bool slot1MatchedDirect = false;
    std::string slot2Raw;
    const TextureAsset* slot2Asset = nullptr;
    bool slot2MatchedDirect = false;
};

struct TexturePlanningOutcome {
    TextureSlotPlan slot1;
    TextureSlotPlan slot2;
    std::vector<std::string> errors;
};

TextureSlotsResolved resolveTextureSlots(const Model& model, const std::string& teamColorOption,
                                         std::vector<Diagnostic>& diagnostics) {
    TextureSlotsResolved resolved;
    auto lookupAsset = [&](const std::string& name) -> const TextureAsset* {
        const std::string trimmed = export_detail::trimCopy(name);
        if (trimmed.empty()) return nullptr;
        return findTexture(model, trimmed);
    };

    const Material* material0 = model.materials.empty() ? nullptr : &model.materials[0];

    resolved.slot1Raw = export_detail::trimCopy(model.texture1);
    resolved.slot1Asset = lookupAsset(resolved.slot1Raw);
    resolved.slot1MatchedDirect = resolved.slot1Asset != nullptr;
    if (resolved.slot1Asset == nullptr && material0 != nullptr) {
        resolved.slot1Asset = lookupAsset(material0->colorTexture);
    }
    if (resolved.slot1Asset == nullptr && !model.textures.empty()) {
        resolved.slot1Asset = &model.textures[0];
    }
    if (!resolved.slot1Raw.empty() && !resolved.slot1MatchedDirect &&
        resolved.slot1Asset != nullptr) {
        appendDiagnosticUnique(diagnostics,
                               Diagnostic::info("Texture reference '" + resolved.slot1Raw +
                                                "' did not match a model texture asset; using '" +
                                                resolved.slot1Asset->name + "' for texture1."));
    }

    const std::string teamColor = export_detail::trimCopy(teamColorOption);
    resolved.slot2Raw = export_detail::trimCopy(model.texture2);
    if (!teamColor.empty()) {
        const TextureAsset* teamAsset = lookupAsset(teamColor);
        if (teamAsset != nullptr) {
            resolved.slot2Raw = teamColor;
            resolved.slot2Asset = teamAsset;
            resolved.slot2MatchedDirect = true;
        } else {
            appendDiagnosticUnique(
                diagnostics,
                Diagnostic::warning("teamColorTexture '" + teamColorOption +
                                    "' does not match any texture asset; using the model's "
                                    "texture2 instead."));
        }
    }
    if (resolved.slot2Asset == nullptr) {
        resolved.slot2Asset = lookupAsset(resolved.slot2Raw);
        resolved.slot2MatchedDirect = resolved.slot2Asset != nullptr;
    }
    if (resolved.slot2Asset == nullptr && material0 != nullptr) {
        resolved.slot2Asset = lookupAsset(material0->otherTexture);
    }
    if (resolved.slot2Asset == nullptr && model.textures.size() > 1) {
        resolved.slot2Asset = &model.textures[1];
    }
    if (!resolved.slot2Raw.empty() && !resolved.slot2MatchedDirect &&
        resolved.slot2Asset != nullptr) {
        appendDiagnosticUnique(diagnostics,
                               Diagnostic::info("Texture reference '" + resolved.slot2Raw +
                                                "' did not match a model texture asset; using '" +
                                                resolved.slot2Asset->name + "' for texture2."));
    }
    return resolved;
}

std::string describeTextureSlot(const TextureSlotPlan& plan) {
    std::string text = plan.label + " (";
    bool hasField = false;
    if (!plan.rawInput.empty()) {
        text += "reference '" + plan.rawInput + "'";
        hasField = true;
    }
    if (plan.asset != nullptr) {
        if (hasField) text += ", ";
        text += "asset '" + plan.asset->name + "'";
        hasField = true;
        if (!plan.asset->originalPath.empty()) {
            text += ", file '" + plan.asset->originalPath + "'";
        }
    }
    text += ")";
    return text;
}

TexturePlanningOutcome planTextureSlots(const TextureSlotsResolved& slots,
                                        const std::string& textureDir,
                                        const std::string& defaultNamePrefix,
                                        bool effectiveExportTextures,
                                        const TextureExportOptions& conversionOptions,
                                        std::vector<Diagnostic>& diagnostics) {
    TexturePlanningOutcome outcome;
    const TextureExportFormat effectiveFormat = conversionOptions.format;

    auto prepareSlot = [&](int slotIndex, const std::string& rawInput, bool referenced,
                           const TextureAsset* asset) -> TextureSlotPlan {
        TextureSlotPlan plan;
        plan.label = slotIndex == 0 ? "texture1" : "texture2";
        plan.rawInput = rawInput;
        plan.referenced = referenced;
        plan.asset = asset;

        if (asset != nullptr) {
            plan.needed = true;
            plan.hasBytes = readTextureAssetBytes(*asset, plan.bytes, plan.sourceDetail);
        } else {
            plan.needed = referenced;
        }

        const std::string defaultPath =
            defaultTextureRelPath(textureDir, defaultNamePrefix, slotIndex,
                                  effectiveExportTextures, effectiveFormat, asset);
        if (referenced) {
            std::string resolved;
            bool strippedLeadingSlash = false;
            if (normalizeTexturePath(rawInput, textureDir, resolved, strippedLeadingSlash,
                                     effectiveExportTextures)) {
                plan.relPath = resolved;
                if (strippedLeadingSlash) {
                    appendDiagnosticUnique(
                        diagnostics,
                        Diagnostic::warning(
                            "Texture path '" + rawInput + "' for " + plan.label +
                            " is rooted (leading '/'); stripped the leading slash to '" +
                            resolved + "' inside the output directory."));
                }
            } else {
                plan.relPath = defaultPath;
                appendDiagnosticUnique(
                    diagnostics,
                    Diagnostic::warning(
                        "Texture path '" + rawInput + "' for " + plan.label +
                        " is not a safe relative path inside the output directory; remapped to '" +
                        defaultPath + "'."));
            }
        } else if (asset != nullptr && effectiveExportTextures) {
            plan.relPath = defaultPath;
        }

        if (plan.needed && effectiveExportTextures && !plan.hasBytes) {
            if (asset != nullptr) {
                outcome.errors.push_back("No texture data found for " + describeTextureSlot(plan) +
                                         ": " + plan.sourceDetail);
            } else {
                outcome.errors.push_back("No texture data found for " + plan.label + " ('" +
                                         rawInput + "'): no matching texture asset exists in the "
                                         "model.");
            }
            return plan;
        }
        if (plan.needed && !effectiveExportTextures && !plan.hasBytes) {
            if (asset != nullptr) {
                appendDiagnosticUnique(
                    diagnostics,
                    Diagnostic::warning("Texture data for " + plan.label + " (asset '" +
                                        asset->name + "') is unavailable: " + plan.sourceDetail +
                                        " Texture export is disabled, so no texture file was "
                                        "written."));
            } else {
                appendDiagnosticUnique(
                    diagnostics,
                    Diagnostic::warning("Texture " + plan.label + " ('" + rawInput +
                                        "') has no matching texture asset; texture export is "
                                        "disabled, so no texture file was written."));
            }
            return plan;
        }

        if (plan.needed && effectiveExportTextures && plan.hasBytes) {
            if (asset == nullptr) {
                outcome.errors.push_back("No texture data found for " + plan.label + " ('" +
                                         rawInput +
                                         "'): no matching texture asset exists in the model.");
                return plan;
            }
            TextureAsset conversionAsset = *asset;
            conversionAsset.data = plan.bytes;
            auto converted = convertTextureAsset(conversionAsset, conversionOptions);
            if (!converted.ok()) {
                const std::string reason = firstFailureMessage(converted.diagnostics,
                                                               "texture conversion failed");
                outcome.errors.push_back("Texture conversion failed for " +
                                         describeTextureSlot(plan) + ": " + reason);
                return plan;
            }
            appendDiagnosticsUnique(diagnostics, converted.diagnostics);
            plan.bytes = std::move(converted.value->data);
            plan.relPath = applyTextureOutputExtension(plan.relPath, effectiveFormat, asset,
                                                       converted.value->format);
            plan.headerRef = makeS3OHeaderTextureReference(plan.relPath, textureDir);
        }
        return plan;
    };

    outcome.slot1 = prepareSlot(0, slots.slot1Raw, !slots.slot1Raw.empty(), slots.slot1Asset);
    outcome.slot2 = prepareSlot(1, slots.slot2Raw, !slots.slot2Raw.empty(), slots.slot2Asset);
    return outcome;
}

} // namespace

Result<PackageExportResult> exportS3OToFile(const Model& model, const std::string& outputPath) {
    if (outputPath.empty()) {
        return Result<PackageExportResult>::failure("Output path is empty; cannot export S3O file.");
    }

    std::vector<Diagnostic> diagnostics;
    auto fail = [&](std::string message) -> Result<PackageExportResult> {
        appendDiagnosticUnique(diagnostics, Diagnostic::error(std::move(message)));
        return failureFromDiagnostics<PackageExportResult>(std::move(diagnostics),
                                                           "Failed to export S3O file");
    };

    const ExportSettings& settings = model.exportSettings;
    const bool effectiveExportTextures = settings.exportTextures;

    const fs::path outputFsPath(outputPath);
    const fs::path outputParent = outputFsPath.parent_path();
    const bool parentIsObjects3d =
        !outputParent.empty() &&
        export_detail::asciiLower(outputParent.filename().string()) == "objects3d";
    const fs::path rootBase = parentIsObjects3d ? outputParent.parent_path() : outputParent;

    Model exportModel = model;

    struct StandaloneFile {
        std::string rel;
        fs::path abs;
        std::vector<uint8_t> bytes;
        bool isModel = false;
    };
    std::vector<StandaloneFile> planned;
    auto insertPlannedFile = [&](const std::string& rel, const fs::path& abs,
                                 std::vector<uint8_t> bytes, bool isModel,
                                 std::string& error) -> bool {
        for (const StandaloneFile& existing : planned) {
            if (existing.rel != rel) continue;
            if (!isModel && !existing.isModel) {
                if (existing.bytes == bytes) return true;
                error = "Output path collision: texture files '" + rel +
                        "' have different contents.";
                return false;
            }
            error = "Output path collision: '" + rel + "' is used by multiple outputs.";
            return false;
        }
        StandaloneFile file;
        file.rel = rel;
        file.abs = abs;
        file.bytes = std::move(bytes);
        file.isModel = isModel;
        planned.push_back(std::move(file));
        return true;
    };

    std::string modelRelForCollision =
        parentIsObjects3d ? "objects3d/" + outputFsPath.filename().string()
                          : outputFsPath.filename().string();
    if (modelRelForCollision.empty()) modelRelForCollision = outputPath;
    {
        std::string error;
        if (!insertPlannedFile(modelRelForCollision, outputFsPath, {}, true, error)) {
            return fail(error);
        }
    }

    const bool hasTextureInputs =
        !export_detail::trimCopy(model.texture1).empty() ||
        !export_detail::trimCopy(model.texture2).empty() || !model.textures.empty();

    if (effectiveExportTextures && hasTextureInputs) {
        std::string textureDir;
        std::string textureDirError;
        if (!resolveTextureDirectory(settings, textureDir, textureDirError)) {
            return fail(textureDirError);
        }

        const export_detail::ExportIdentity identity =
            export_detail::resolveExportIdentity(model, true);
        const TextureExportOptions conversionOptions = buildTextureExportOptions(settings);
        const TextureSlotsResolved slots = resolveTextureSlots(model, {}, diagnostics);
        TexturePlanningOutcome texturePlan =
            planTextureSlots(slots, textureDir, identity.unitName, true, conversionOptions,
                             diagnostics);
        if (!texturePlan.errors.empty()) {
            std::string message = "Texture export failed: ";
            for (size_t i = 0; i < texturePlan.errors.size(); ++i) {
                if (i > 0) message += "; ";
                message += texturePlan.errors[i];
            }
            return fail(message);
        }

        exportModel.texture1 = texturePlan.slot1.headerRef;
        exportModel.texture2 = texturePlan.slot2.headerRef;

        const fs::path rootResolveBase = rootBase.empty() ? fs::path(".") : rootBase;
        const fs::path rootCanonical = resolveRootPath(rootResolveBase);
        auto addTextureFile = [&](const TextureSlotPlan& slot) -> std::optional<std::string> {
            if (!slot.needed || !slot.hasBytes || slot.relPath.empty()) return std::nullopt;
            const fs::path candidate = rootCanonical / fs::path(slot.relPath);
            if (!pathWithinRoot(rootCanonical, candidate)) {
                return slot.label + " path '" + slot.relPath +
                       "' resolves outside the texture output directory";
            }
            const fs::path abs = rootBase.empty() ? fs::path(slot.relPath)
                                                  : (rootBase / fs::path(slot.relPath));
            std::string error;
            if (!insertPlannedFile(slot.relPath, abs, slot.bytes, false, error)) {
                return error;
            }
            return std::nullopt;
        };
        if (auto err = addTextureFile(texturePlan.slot1)) return fail(*err);
        if (auto err = addTextureFile(texturePlan.slot2)) return fail(*err);
    }

    std::vector<Diagnostic> s3oDiags;
    auto s3oResult = s3o::exportModel(exportModel, &s3oDiags);
    appendDiagnosticsUnique(diagnostics, s3oDiags);
    if (!s3oResult.ok()) {
        return failureFromDiagnostics<PackageExportResult>(std::move(diagnostics),
                                                           "Failed to export S3O model");
    }
    for (StandaloneFile& file : planned) {
        if (file.isModel) {
            file.bytes = std::move(*s3oResult.value);
            break;
        }
    }

    std::vector<std::string> filesWritten;
    filesWritten.reserve(planned.size());
    for (const StandaloneFile& file : planned) {
        std::string writeError;
        if (!writeBytesAtomic(file.abs, file.bytes.data(), file.bytes.size(), writeError)) {
            std::string message =
                file.isModel ? "Failed to write S3O file '" + outputPath + "'"
                             : "Failed to write texture file '" + file.abs.string() + "'";
            if (!writeError.empty()) message += ": " + writeError;
            return fail(std::move(message));
        }
        filesWritten.push_back(file.isModel ? outputPath : file.abs.string());
    }

    PackageExportResult payload;
    payload.filesWritten = std::move(filesWritten);
    payload.diagnostics = std::move(diagnostics);
    return Result<PackageExportResult>::success(std::move(payload));
}

Result<PackageExportResult> exportFullPackage(const Model& model, const PackageExportOptions& options) {
    std::vector<Diagnostic> collected;
    auto addDiag = [&](Diagnostic diagnostic) {
        appendDiagnosticUnique(collected, diagnostic);
    };
    auto fail = [&](std::string message) -> Result<PackageExportResult> {
        addDiag(Diagnostic::error(std::move(message)));
        return failureFromDiagnostics<PackageExportResult>(std::move(collected),
                                                           "Package export failed");
    };

    const ExportSettings& settings = model.exportSettings;

    const std::string outputDirText = !options.outputDirectory.empty()
                                          ? options.outputDirectory
                                          : settings.outputDirectory;
    if (outputDirText.empty()) {
        return fail("Output directory is empty; specify an output directory for package export.");
    }

    const fs::path rootPath(outputDirText);
    std::error_code ec;
    const bool rootExists = fs::exists(rootPath, ec);
    if (ec) {
        return fail("Cannot inspect output directory '" + outputDirText + "': " + ec.message());
    }
    if (rootExists) {
        const bool isDir = fs::is_directory(rootPath, ec);
        if (ec) {
            return fail("Cannot inspect output directory '" + outputDirText + "': " + ec.message());
        }
        if (!isDir) return fail("Output path is not a directory: '" + outputDirText + "'");
    }
    const fs::path rootCanonical = resolveRootPath(rootPath);

    const export_detail::ExportIdentity identity =
        export_detail::resolveExportIdentity(model, true);

    std::string textureDir;
    {
        std::string textureDirError;
        if (!resolveTextureDirectory(settings, textureDir, textureDirError)) {
            return fail(textureDirError);
        }
    }

    std::string modelRel;
    std::string unitDefRel;
    std::string scriptRel;
    std::string collisionRel;
    auto resolveSettingPath = [&](const std::string& value, const std::string& defaultValue,
                                  const char* settingName,
                                  std::string& out) -> std::optional<std::string> {
        if (export_detail::trimCopy(value).empty()) {
            out = defaultValue;
            return std::nullopt;
        }
        std::string pathError;
        if (!normalizeRelativeFilePath(value, out, pathError)) {
            return std::string("Invalid ") + settingName + " '" + value + "': " + pathError;
        }
        return std::nullopt;
    };

    if (auto err = resolveSettingPath(settings.modelRelativePath,
                                      "objects3d/" + identity.objectName,
                                      "exportSettings.modelRelativePath", modelRel)) {
        return fail(*err);
    }
    if (auto err = resolveSettingPath(settings.unitDefRelativePath,
                                      "units/" + identity.unitName + ".lua",
                                      "exportSettings.unitDefRelativePath", unitDefRel)) {
        return fail(*err);
    }
    if (auto err = resolveSettingPath(settings.scriptRelativePath,
                                      "scripts/" + identity.scriptBaseName + ".lua",
                                      "exportSettings.scriptRelativePath", scriptRel)) {
        return fail(*err);
    }
    if (auto err = resolveSettingPath(settings.collisionLuaRelativePath,
                                      "scripts/generated/" + identity.unitName + "_collision.lua",
                                      "exportSettings.collisionLuaRelativePath", collisionRel)) {
        return fail(*err);
    }

    auto resolveTargetPath = [&](const std::string& rel, const std::string& label,
                                 fs::path& absOut) -> std::optional<std::string> {
        const fs::path candidate = rootCanonical / fs::path(rel);
        if (!pathWithinRoot(rootCanonical, candidate)) {
            return label + " path '" + rel + "' resolves outside the output directory";
        }
        absOut = candidate;
        return std::nullopt;
    };
    fs::path modelAbs;
    fs::path unitDefAbs;
    fs::path scriptAbs;
    fs::path collisionAbs;
    if (auto err = resolveTargetPath(modelRel, "model", modelAbs)) return fail(*err);
    if (auto err = resolveTargetPath(unitDefRel, "UnitDef", unitDefAbs)) return fail(*err);
    if (auto err = resolveTargetPath(scriptRel, "unit script", scriptAbs)) return fail(*err);
    if (auto err = resolveTargetPath(collisionRel, "collision Lua", collisionAbs)) return fail(*err);

    // ------------------------------------------------------------------
    // Texture planning (no writes yet)
    // ------------------------------------------------------------------
    const bool effectiveExportTextures = options.exportTextures && settings.exportTextures;
    Model exportModel = model;
    exportModel.exportSettings.unitName = identity.unitName;
    exportModel.exportSettings.scriptName = identity.scriptBaseName;
    exportModel.exportSettings.objectName = identity.objectName;

    const TextureSlotsResolved resolvedSlots =
        resolveTextureSlots(model, options.teamColorTexture, collected);
    const TextureExportOptions conversionOptions = buildTextureExportOptions(settings);
    TexturePlanningOutcome texturePlan =
        planTextureSlots(resolvedSlots, textureDir, identity.unitName, effectiveExportTextures,
                         conversionOptions, collected);

    if (!texturePlan.errors.empty()) {
        std::string message = "Texture export failed: ";
        for (size_t i = 0; i < texturePlan.errors.size(); ++i) {
            if (i > 0) message += "; ";
            message += texturePlan.errors[i];
        }
        return fail(message);
    }

    const TextureSlotPlan& slot1 = texturePlan.slot1;
    const TextureSlotPlan& slot2 = texturePlan.slot2;
    const std::string& slot1Raw = resolvedSlots.slot1Raw;
    const std::string& slot2Raw = resolvedSlots.slot2Raw;

    if (!effectiveExportTextures &&
        (!slot1Raw.empty() || !slot2Raw.empty() || !model.textures.empty())) {
        addDiag(Diagnostic::info("Texture export is disabled; texture files were not written."));
    }
    if (effectiveExportTextures) {
        if (slot1.relPath.empty() && slot2.relPath.empty()) {
            addDiag(Diagnostic::warning(
                "No texture references or texture assets are available; exporting S3O without "
                "textures."));
        } else if (slot1.relPath.empty()) {
            addDiag(Diagnostic::warning(
                "No primary texture (texture1) reference or asset found; exporting S3O without a "
                "primary texture."));
        }
    }

    if (effectiveExportTextures) {
        exportModel.texture1 = slot1.headerRef;
        exportModel.texture2 = slot2.headerRef;
    } else {
        exportModel.texture1 = slot1.relPath;
        exportModel.texture2 = slot2.relPath;
    }

    // ------------------------------------------------------------------
    // Plan output files and preflight overwrite policy (still no writes)
    // ------------------------------------------------------------------
    enum class OutputKind { Model, Texture, UnitDef, CollisionLua, UnitScript };
    struct PendingFile {
        std::string rel;
        fs::path abs;
        OutputKind kind = OutputKind::Model;
        std::vector<uint8_t> bytes;
    };
    std::vector<PendingFile> planned;
    auto insertPlanned = [&](const std::string& rel, const fs::path& abs, OutputKind kind,
                             std::vector<uint8_t> bytes, std::string& error) -> bool {
        for (const PendingFile& existing : planned) {
            if (existing.rel != rel) continue;
            if (kind == OutputKind::Texture && existing.kind == OutputKind::Texture) {
                if (existing.bytes == bytes) return true;
                error = "Output path collision: texture files '" + rel + "' have different contents.";
                return false;
            }
            error = "Output path collision: '" + rel + "' is used by multiple outputs.";
            return false;
        }
        PendingFile file;
        file.rel = rel;
        file.abs = abs;
        file.kind = kind;
        file.bytes = std::move(bytes);
        planned.push_back(std::move(file));
        return true;
    };

    {
        std::string error;
        if (!insertPlanned(modelRel, modelAbs, OutputKind::Model, {}, error)) {
            return fail(error);
        }
    }
    if (effectiveExportTextures) {
        auto addTextureFile = [&](const TextureSlotPlan& slot) -> std::optional<std::string> {
            if (!slot.needed || !slot.hasBytes || slot.relPath.empty()) return std::nullopt;
            fs::path abs;
            if (auto err = resolveTargetPath(slot.relPath, slot.label, abs)) return err;
            std::string error;
            if (!insertPlanned(slot.relPath, abs, OutputKind::Texture, slot.bytes, error)) {
                return error;
            }
            return std::nullopt;
        };
        if (auto err = addTextureFile(slot1)) return fail(*err);
        if (auto err = addTextureFile(slot2)) return fail(*err);
    }

    const bool exportScripts = options.exportScripts;
    const bool exportCollisionLua = exportScripts && settings.exportCollisionLua;
    const bool writeUnitDef = exportScripts;
    const bool writeUnitScript =
        exportScripts &&
        (settings.exportAnimationLua || (model.usePieceCollisionVolumes && settings.exportCollisionLua));

    if (writeUnitDef) {
        std::string error;
        if (!insertPlanned(unitDefRel, unitDefAbs, OutputKind::UnitDef, {}, error)) {
            return fail(error);
        }
    }
    if (exportCollisionLua) {
        std::string error;
        if (!insertPlanned(collisionRel, collisionAbs, OutputKind::CollisionLua, {}, error)) {
            return fail(error);
        }
    }
    if (writeUnitScript) {
        std::string error;
        if (!insertPlanned(scriptRel, scriptAbs, OutputKind::UnitScript, {}, error)) {
            return fail(error);
        }
    }

    std::vector<std::string> luaConflicts;
    std::vector<std::string> modelTextureConflicts;
    for (const PendingFile& file : planned) {
        std::error_code existsEc;
        const bool exists = fs::exists(file.abs, existsEc);
        if (existsEc) {
            return fail("Cannot inspect target path '" + file.abs.string() + "': " +
                        existsEc.message());
        }
        if (!exists) continue;
        std::error_code dirEc;
        if (fs::is_directory(file.abs, dirEc)) {
            return fail("Target path is a directory: '" + file.abs.string() + "'");
        }
        const bool isLua = file.kind == OutputKind::UnitDef ||
                           file.kind == OutputKind::CollisionLua ||
                           file.kind == OutputKind::UnitScript;
        if (isLua) {
            const bool allowOverwrite =
                options.overwriteExistingScripts && !settings.useExistingScripts;
            if (!allowOverwrite) luaConflicts.push_back(file.abs.string());
        } else if (!options.overwriteModelAndTextures) {
            modelTextureConflicts.push_back(file.abs.string());
        }
    }

    if (!luaConflicts.empty() || !modelTextureConflicts.empty()) {
        auto joinPaths = [](const std::vector<std::string>& items) {
            std::string joined;
            for (size_t i = 0; i < items.size(); ++i) {
                if (i > 0) joined += ", ";
                joined += items[i];
            }
            return joined;
        };
        std::string message;
        if (!luaConflicts.empty()) {
            message = "Refusing to overwrite existing Lua file(s)";
            if (settings.useExistingScripts) {
                message += " (exportSettings.useExistingScripts is enabled)";
            } else {
                message += " (set overwriteExistingScripts=true to allow)";
            }
            message += ": " + joinPaths(luaConflicts);
        }
        if (!modelTextureConflicts.empty()) {
            if (!message.empty()) message += "; ";
            message += "Refusing to overwrite existing model/texture file(s) (set "
                       "overwriteModelAndTextures=true to allow): " +
                       joinPaths(modelTextureConflicts);
        }
        return fail(std::move(message));
    }

    // ------------------------------------------------------------------
    // Generate all file contents in memory before writing anything
    // ------------------------------------------------------------------
    if (writeUnitDef && !export_detail::trimCopy(settings.scriptRelativePath).empty()) {
        if (export_detail::startsWithIgnoreCase(scriptRel, "scripts/")) {
            const std::string scriptWithin = scriptRel.substr(8);
            const std::string scriptKey =
                export_detail::normalizeScriptValue(scriptWithin, identity.scriptBaseName);
            std::string expectedRelative = scriptWithin;
            if (!export_detail::endsWithIgnoreCase(expectedRelative, ".lua")) {
                expectedRelative += ".lua";
                addDiag(Diagnostic::warning(
                    "Custom scriptRelativePath '" + scriptRel +
                    "' does not end in .lua; the generated UnitDef script key references 'scripts/" +
                    scriptKey + "'."));
            }
            if (export_detail::asciiLower(scriptKey) !=
                export_detail::asciiLower(expectedRelative)) {
                addDiag(Diagnostic::warning(
                    "Custom scriptRelativePath '" + scriptRel +
                    "' does not match generated UnitDef script key 'scripts/" + scriptKey + "'."));
            }
            exportModel.exportSettings.scriptName = scriptKey;
        } else {
            addDiag(Diagnostic::warning(
                "Custom scriptRelativePath '" + scriptRel +
                "' is outside scripts/; UnitDef script key remains 'scripts/" +
                identity.scriptBaseName + ".lua'."));
        }
    }
    if (writeUnitDef) {
        const std::string expectedModelRel =
            export_detail::asciiLower("objects3d/" + identity.objectName);
        if (export_detail::asciiLower(modelRel) != expectedModelRel) {
            addDiag(Diagnostic::warning(
                "Exported model path '" + modelRel + "' differs from UnitDef objectname '" +
                identity.objectName + "' (Recoil resolves objectname under objects3d/)."));
        }
    }

    std::vector<Diagnostic> s3oDiags;
    auto s3oResult = s3o::exportModel(exportModel, &s3oDiags);
    appendDiagnosticsUnique(collected, s3oDiags);
    if (!s3oResult.ok()) {
        return failureFromDiagnostics<PackageExportResult>(std::move(collected),
                                                           "Failed to export S3O model");
    }
    for (PendingFile& file : planned) {
        if (file.kind == OutputKind::Model) {
            file.bytes = std::move(*s3oResult.value);
            break;
        }
    }

    auto assignText = [&](OutputKind kind, const std::string& text) {
        const std::vector<uint8_t> bytes = textToBytes(text);
        for (PendingFile& file : planned) {
            if (file.kind == kind) {
                file.bytes = bytes;
                return;
            }
        }
    };

    if (exportScripts) {
        std::vector<Diagnostic> luaDiags;
        if (writeUnitDef) {
            assignText(OutputKind::UnitDef, generateUnitDefLua(exportModel, &luaDiags));
        }
        if (exportCollisionLua) {
            assignText(OutputKind::CollisionLua,
                       generateCollisionFragmentLua(exportModel, &luaDiags));
        }
        if (writeUnitScript) {
            Model scriptModel = exportModel;
            if (!settings.exportAnimationLua) {
                // Keep per-piece collision setup but omit animation functions.
                scriptModel.animations.clear();
            }
            assignText(OutputKind::UnitScript,
                       generateAnimationUnitScriptLua(scriptModel, identity.unitName, &luaDiags));
        }
        appendDiagnosticsUnique(collected, luaDiags);
        const bool luaError = std::any_of(luaDiags.begin(), luaDiags.end(),
                                          [](const Diagnostic& d) {
                                              return d.severity == Severity::Error;
                                          });
        if (luaError) {
            return failureFromDiagnostics<PackageExportResult>(std::move(collected),
                                                               "Lua generation failed");
        }
    }

    // ------------------------------------------------------------------
    // Write files
    // ------------------------------------------------------------------
    std::vector<std::string> filesWritten;
    filesWritten.reserve(planned.size());
    for (const PendingFile& file : planned) {
        std::string writeError;
        if (!writeBytesAtomic(file.abs, file.bytes.data(), file.bytes.size(), writeError)) {
            std::string message = "Failed to write '" + file.abs.string() + "'";
            if (!writeError.empty()) message += ": " + writeError;
            if (!filesWritten.empty()) {
                message += " (already written: ";
                for (size_t i = 0; i < filesWritten.size(); ++i) {
                    if (i > 0) message += ", ";
                    message += filesWritten[i];
                }
                message += ")";
            } else {
                message += " (no files were written)";
            }
            return fail(std::move(message));
        }
        filesWritten.push_back(file.rel);
    }

    addDiag(Diagnostic::info("Exported Recoil package with " +
                             std::to_string(filesWritten.size()) + " file(s) to '" +
                             rootPath.string() + "'."));
    PackageExportResult payload;
    payload.filesWritten = std::move(filesWritten);
    payload.diagnostics = std::move(collected);
    return Result<PackageExportResult>::success(std::move(payload));
}

Result<PackageExportResult> exportFullPackage(const Model& model, const std::string& outputDirectory,
                                              bool overwriteExistingScripts) {
    PackageExportOptions options;
    options.outputDirectory = outputDirectory;
    options.overwriteExistingScripts = overwriteExistingScripts;
    options.overwriteModelAndTextures = true;
    options.exportScripts = true;
    options.exportTextures = true;
    return exportFullPackage(model, options);
}

} // namespace rme
