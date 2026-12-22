#include "cli/CliSupport.h"

#include "core/Geometry.h"
#include "project/ProjectIO.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <iomanip>
#include <iterator>
#include <locale>
#include <ostream>
#include <sstream>
#include <system_error>

namespace rme::cli {

namespace fs = std::filesystem;

std::string toLowerAscii(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return text;
}

bool endsWithIgnoreCase(const std::string& text, const std::string& suffix) {
    if (suffix.size() > text.size()) return false;
    const size_t offset = text.size() - suffix.size();
    for (size_t i = 0; i < suffix.size(); ++i) {
        char a = text[offset + i];
        char b = suffix[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

std::string lowerExtension(const std::string& path) {
    const fs::path p(path);
    return toLowerAscii(p.extension().string());
}

bool isLuaPath(const std::string& path) {
    return lowerExtension(path) == ".lua";
}

std::string pathStem(const std::string& path) {
    return fs::path(path).stem().string();
}

std::string normalizeUnitName(const std::string& raw) {
    std::string out;
    out.reserve(raw.size());
    bool lastUnderscore = false;
    for (unsigned char c : raw) {
        char ch = static_cast<char>(c);
        if (c >= 'A' && c <= 'Z') ch = static_cast<char>(c - 'A' + 'a');
        if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
            out.push_back(ch);
            lastUnderscore = false;
        } else if (!out.empty() && !lastUnderscore) {
            out.push_back('_');
            lastUnderscore = true;
        }
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    if (out.empty()) out = "unit";
    return out;
}

std::string formatFloat(float value, int precision) {
    if (!std::isfinite(value)) return "nan";
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(precision) << value;
    return os.str();
}

std::string formatVec3(const Vec3& value, int precision) {
    return "(" + formatFloat(value.x, precision) + ", " + formatFloat(value.y, precision) + ", " +
           formatFloat(value.z, precision) + ")";
}

bool parseFloatStrict(const std::string& text, float& out) {
    if (text.empty()) return false;
    std::string_view view(text);
    if (view.front() == '+') view.remove_prefix(1);
    if (view.empty()) return false;
    float value = 0.0f;
    const auto result = std::from_chars(view.data(), view.data() + view.size(), value, std::chars_format::general);
    if (result.ec != std::errc() || result.ptr != view.data() + view.size()) return false;
    if (!std::isfinite(value)) return false;
    out = value;
    return true;
}

bool parsePositiveIntStrict(const std::string& text, int minValue, int maxValue, int& out) {
    if (text.empty()) return false;
    std::string_view view(text);
    if (view.front() == '+') view.remove_prefix(1);
    if (view.empty()) return false;
    int value = 0;
    const auto result = std::from_chars(view.data(), view.data() + view.size(), value);
    if (result.ec != std::errc() || result.ptr != view.data() + view.size()) return false;
    if (value < minValue || value > maxValue) return false;
    out = value;
    return true;
}

const char* severityTag(Severity severity) {
    switch (severity) {
        case Severity::Info: return "[INFO]";
        case Severity::Warning: return "[WARN]";
        case Severity::Error: return "[ERROR]";
    }
    return "[INFO]";
}

void printDiagnostics(const std::vector<Diagnostic>& diagnostics, std::ostream& os, const std::string& context) {
    for (const auto& d : diagnostics) {
        os << severityTag(d.severity) << ' ';
        if (!context.empty()) os << context << ": ";
        os << d.message << '\n';
    }
    os.flush();
}

std::string firstErrorMessage(const std::vector<Diagnostic>& diagnostics, const std::string& fallback) {
    for (const auto& d : diagnostics) {
        if (d.severity == Severity::Error && !d.message.empty()) return d.message;
    }
    return fallback;
}

bool hasErrorDiagnostic(const std::vector<Diagnostic>& diagnostics) {
    return std::any_of(diagnostics.begin(), diagnostics.end(),
                       [](const Diagnostic& d) { return d.severity == Severity::Error; });
}

JsonWriter::JsonWriter(bool pretty) : pretty_(pretty) {}

void JsonWriter::newlineAndIndent(size_t depth) {
    if (!pretty_) return;
    out_.push_back('\n');
    out_.append(depth * 2, ' ');
}

void JsonWriter::beforeValue() {
    if (afterKey_) {
        afterKey_ = false;
        return;
    }
    if (scopes_.empty()) return;
    Scope& scope = scopes_.back();
    if (!scope.first) out_.push_back(',');
    scope.first = false;
    newlineAndIndent(scopes_.size());
}

void JsonWriter::beginObject() {
    beforeValue();
    out_.push_back('{');
    scopes_.push_back({false, true});
}

void JsonWriter::endObject() {
    if (scopes_.empty()) return;
    const Scope scope = scopes_.back();
    scopes_.pop_back();
    if (!scope.first) newlineAndIndent(scopes_.size());
    out_.push_back('}');
}

void JsonWriter::beginArray() {
    beforeValue();
    out_.push_back('[');
    scopes_.push_back({true, true});
}

void JsonWriter::endArray() {
    if (scopes_.empty()) return;
    const Scope scope = scopes_.back();
    scopes_.pop_back();
    if (!scope.first) newlineAndIndent(scopes_.size());
    out_.push_back(']');
}

void JsonWriter::key(std::string_view keyText) {
    if (!scopes_.empty()) {
        Scope& scope = scopes_.back();
        if (!scope.isArray) {
            if (!scope.first) out_.push_back(',');
            scope.first = false;
            newlineAndIndent(scopes_.size());
        }
    }
    out_.push_back('"');
    out_ += escape(keyText);
    out_.push_back('"');
    out_.push_back(':');
    if (pretty_) out_.push_back(' ');
    afterKey_ = true;
}

std::string JsonWriter::escape(std::string_view text) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(text.size() + 8);
    for (unsigned char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    out += "\\u00";
                    out.push_back(kHex[(c >> 4) & 0xF]);
                    out.push_back(kHex[c & 0xF]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    return out;
}

void JsonWriter::valueString(std::string_view value) {
    beforeValue();
    out_.push_back('"');
    out_ += escape(value);
    out_.push_back('"');
}

void JsonWriter::valueInt(long long value) {
    beforeValue();
    out_ += std::to_string(value);
}

void JsonWriter::valueSize(size_t value) {
    beforeValue();
    out_ += std::to_string(value);
}

void JsonWriter::valueFloat(float value) {
    if (!std::isfinite(value)) {
        valueNull();
        return;
    }
    beforeValue();
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(7) << value;
    out_ += os.str();
}

void JsonWriter::valueDouble(double value) {
    if (!std::isfinite(value)) {
        valueNull();
        return;
    }
    beforeValue();
    std::ostringstream os;
    os.imbue(std::locale::classic());
    os << std::setprecision(12) << value;
    out_ += os.str();
}

void JsonWriter::valueBool(bool value) {
    beforeValue();
    out_ += value ? "true" : "false";
}

void JsonWriter::valueNull() {
    beforeValue();
    out_ += "null";
}

bool isSupportedInputExtension(const std::string& extensionLower) {
    if (extensionLower == ".rmodel" || extensionLower == ".s3o") return true;
    static const char* const kKnown[] = {".obj", ".fbx", ".stl", ".gltf", ".glb", ".dae"};
    for (const char* known : kKnown) {
        if (extensionLower == known) return true;
    }
    for (const std::string& ext : supportedImportExtensions()) {
        if (toLowerAscii(ext) == extensionLower) return true;
    }
    return false;
}

bool isSupportedInputPath(const std::string& path) {
    return isSupportedInputExtension(lowerExtension(path));
}

Result<LoadedModel> loadModelFile(const std::string& path, const ImportOptions& importOptions,
                                  bool captureRawS3O) {
    std::error_code ec;
    if (!fs::exists(path, ec) || ec) {
        return failureWithDiagnostics<LoadedModel>({}, "Input file not found: " + path);
    }
    if (!fs::is_regular_file(path, ec) || ec) {
        return failureWithDiagnostics<LoadedModel>({}, "Input path is not a regular file: " + path);
    }

    const std::string ext = lowerExtension(path);
    if (!isSupportedInputExtension(ext)) {
        const std::string shown = ext.empty() ? "(none)" : ext;
        return failureWithDiagnostics<LoadedModel>(
            {}, "Unsupported input format '" + shown + "' for file: " + path);
    }

    LoadedModel loaded;
    loaded.format = ext.size() > 1 ? ext.substr(1) : ext;

    if (ext == ".rmodel") {
        auto result = project::loadProjectFile(path);
        std::vector<Diagnostic> diagnostics = std::move(result.diagnostics);
        if (!result.ok()) {
            return failureWithDiagnostics<LoadedModel>(std::move(diagnostics),
                                                       "Failed to load project file: " + path);
        }
        loaded.model = std::move(*result.value);
        loaded.diagnostics = std::move(diagnostics);
        return Result<LoadedModel>::success(std::move(loaded));
    }

    if (ext == ".s3o" && captureRawS3O) {
        // `info` inspects raw S3O data directly (header fields/version + strict
        // parser diagnostics) rather than through the import options pipeline.
        auto result = s3o::importFile(path);
        std::vector<Diagnostic> diagnostics = std::move(result.diagnostics);
        if (!result.ok()) {
            return failureWithDiagnostics<LoadedModel>(std::move(diagnostics),
                                                       "Failed to load S3O file: " + path);
        }
        if (!result->diagnostics.empty()) {
            diagnostics.insert(diagnostics.end(), std::make_move_iterator(result->diagnostics.begin()),
                               std::make_move_iterator(result->diagnostics.end()));
        }
        loaded.model = std::move(result->model);
        auto rawResult = s3o::readFile(path);
        if (rawResult.ok()) {
            RawS3OHeader header;
            header.version = rawResult->version;
            header.radius = rawResult->radius;
            header.height = rawResult->height;
            header.mid = rawResult->mid;
            header.texture1 = rawResult->texture1;
            header.texture2 = rawResult->texture2;
            loaded.rawS3O = std::move(header);
        } else {
            diagnostics.push_back(Diagnostic::warning(
                "Could not read raw S3O header for info: " + firstErrorMessage(rawResult.diagnostics)));
        }
        loaded.diagnostics = std::move(diagnostics);
        return Result<LoadedModel>::success(std::move(loaded));
    }

    // All importable formats (including .s3o for convert/validate/optimize/batch)
    // go through importModelFile so ImportOptions are honored.
    auto result = importModelFile(path, importOptions);
    std::vector<Diagnostic> diagnostics = std::move(result.diagnostics);
    if (!result.ok()) {
        return failureWithDiagnostics<LoadedModel>(std::move(diagnostics),
                                                   "Failed to import model: " + path);
    }
    loaded.model = std::move(*result.value);
    loaded.diagnostics = std::move(diagnostics);
    return Result<LoadedModel>::success(std::move(loaded));
}

std::optional<ExportFormat> exportFormatFromPath(const std::string& path) {
    const std::string ext = lowerExtension(path);
    if (ext == ".s3o") return ExportFormat::S3O;
    if (ext == ".rmodel") return ExportFormat::RModel;
    return std::nullopt;
}

const char* exportFormatExtension(ExportFormat format) {
    switch (format) {
        case ExportFormat::S3O: return ".s3o";
        case ExportFormat::RModel: return ".rmodel";
    }
    return "";
}

Result<PackageExportResult> saveModelToFile(const Model& model, ExportFormat format,
                                            const std::string& path) {
    if (format == ExportFormat::S3O) {
        auto result = exportS3OToFile(model, path);
        std::vector<Diagnostic> allDiagnostics = std::move(result.diagnostics);
        if (!result.ok()) {
            return failureWithDiagnostics<PackageExportResult>(std::move(allDiagnostics),
                                                               "Failed to write S3O file: " + path);
        }
        PackageExportResult payload = std::move(*result.value);
        if (!payload.diagnostics.empty()) {
            allDiagnostics.insert(allDiagnostics.end(), std::make_move_iterator(payload.diagnostics.begin()),
                                  std::make_move_iterator(payload.diagnostics.end()));
            payload.diagnostics.clear();
        }
        if (payload.filesWritten.empty()) payload.filesWritten.push_back(path);
        return Result<PackageExportResult>::success(std::move(payload), std::move(allDiagnostics));
    }

    fs::path outputPath(path);
    if (outputPath.has_parent_path()) {
        std::error_code ec;
        fs::create_directories(outputPath.parent_path(), ec);
        if (ec) {
            return failureWithDiagnostics<PackageExportResult>(
                {}, "Cannot create output directory '" + outputPath.parent_path().string() + "': " + ec.message());
        }
    }
    Status status = project::saveProjectFile(model, path);
    std::vector<Diagnostic> diagnostics = std::move(status.diagnostics);
    if (!status.success) {
        return failureWithDiagnostics<PackageExportResult>(std::move(diagnostics),
                                                           "Failed to write project file: " + path);
    }
    PackageExportResult payload;
    payload.filesWritten.push_back(path);
    return Result<PackageExportResult>::success(std::move(payload), std::move(diagnostics));
}

Result<PackageExportResult> exportPackageToDirectory(const Model& model, const std::string& directory,
                                                     bool overwriteScripts, bool overwriteModelAndTextures,
                                                     bool exportTextures) {
    PackageExportOptions options;
    options.outputDirectory = directory;
    options.overwriteExistingScripts = overwriteScripts;
    options.overwriteModelAndTextures = overwriteModelAndTextures;
    options.exportScripts = true;
    options.exportTextures = exportTextures;

    auto result = exportFullPackage(model, options);
    std::vector<Diagnostic> allDiagnostics = std::move(result.diagnostics);
    if (!result.ok()) {
        return failureWithDiagnostics<PackageExportResult>(std::move(allDiagnostics),
                                                           "Failed to export package to: " + directory);
    }
    PackageExportResult payload = std::move(*result.value);
    if (!payload.diagnostics.empty()) {
        allDiagnostics.insert(allDiagnostics.end(), std::make_move_iterator(payload.diagnostics.begin()),
                              std::make_move_iterator(payload.diagnostics.end()));
        payload.diagnostics.clear();
    }
    return Result<PackageExportResult>::success(std::move(payload), std::move(allDiagnostics));
}

void applyModelIdentity(Model& model, const std::string& displayName) {
    model.name = displayName;
    model.exportSettings.unitName = normalizeUnitName(displayName);
    model.exportSettings.objectName = model.exportSettings.unitName + ".s3o";
}

bool pathExists(const std::string& path) {
    std::error_code ec;
    const bool exists = fs::exists(path, ec);
    return exists && !ec;
}

bool samePathLexically(const std::string& a, const std::string& b) {
    std::error_code ecA;
    fs::path absA = fs::absolute(fs::path(a), ecA);
    if (ecA) return a == b;
    std::error_code ecB;
    fs::path absB = fs::absolute(fs::path(b), ecB);
    if (ecB) return a == b;
    return absA.lexically_normal() == absB.lexically_normal();
}

} // namespace rme::cli
