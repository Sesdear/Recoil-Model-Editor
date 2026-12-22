#include "scripting/GameProject.h"

#include "exporters/ExportUtils.h"
#include "formats/s3o/S3OFormat.h"
#include "materials/Texture.h"
#include "scripting/ScriptGenerator.h"
#include "scripting/ScriptProtection.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace rme {
namespace {

namespace fs = std::filesystem;

using export_detail::asciiLower;
using export_detail::ensureS3oExtension;
using export_detail::normalizeScriptValue;
using export_detail::sanitizeBaseFileName;
using export_detail::sanitizeIdentifier;
using export_detail::trimCopy;

std::string normalizeSeparators(std::string text) {
    for (char& c : text) {
        if (c == '\\') c = '/';
    }
    return text;
}

/// Normalizes a safe relative path: forward slashes, no "." components, no
/// leading slash/drive prefix, no NUL bytes and no ".." components.
bool normalizeSafeRelative(const std::string& raw, std::string& out, std::string& error) {
    std::string text = normalizeSeparators(trimCopy(raw));
    if (text.empty()) {
        error = "path is empty";
        return false;
    }
    if (text.find('\0') != std::string::npos) {
        error = "path contains a NUL byte";
        return false;
    }
    if (text.front() == '/') {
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
        error = "path does not name a file or directory";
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

bool pathWithinRoot(const fs::path& root, const fs::path& target) {
    std::error_code ec;
    fs::path canonicalRoot = fs::weakly_canonical(root, ec);
    if (ec) canonicalRoot = root.lexically_normal();
    ec.clear();
    fs::path check = fs::weakly_canonical(target, ec);
    if (ec) check = target.lexically_normal();
    const fs::path relative = check.lexically_relative(canonicalRoot);
    if (relative.empty() || relative.is_absolute()) return false;
    const std::string text = relative.generic_string();
    if (text == "." || text == ".." || text.rfind("../", 0) == 0) return false;
    return true;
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

std::vector<uint8_t> textToBytes(const std::string& text) {
    std::vector<uint8_t> bytes;
    bytes.reserve(text.size());
    for (char c : text) bytes.push_back(static_cast<uint8_t>(c));
    return bytes;
}

std::string bytesToText(const std::vector<uint8_t>& bytes) {
    return std::string(bytes.begin(), bytes.end());
}

bool readFileBytes(const fs::path& path, std::vector<uint8_t>& out, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "cannot open file for reading";
        return false;
    }
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    if (in.bad()) {
        out.clear();
        error = "failed while reading file";
        return false;
    }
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

std::string joinStrings(const std::vector<std::string>& items, const std::string& separator) {
    std::string out;
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) out += separator;
        out += items[i];
    }
    return out;
}

// ---------------------------------------------------------------------------
// Loader scanning helpers
// ---------------------------------------------------------------------------

enum class DirCategory { Units, Scripts, Weapons, Features };

const char* canonicalDirName(DirCategory category) {
    switch (category) {
        case DirCategory::Units: return "units";
        case DirCategory::Scripts: return "scripts";
        case DirCategory::Weapons: return "weapons";
        case DirCategory::Features: return "features";
    }
    return "units";
}

struct LoaderSuggestion {
    DirCategory category = DirCategory::Units;
    std::string dir;
};

struct LuaStringLiteral {
    std::string value;
    size_t start = 0;
    size_t end = 0;
};

bool isIdentChar(char c) {
    const unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '_';
}

void extractLuaStringLiterals(const std::string& text, std::vector<LuaStringLiteral>& out) {
    const size_t n = text.size();
    size_t i = 0;
    while (i < n) {
        const char c = text[i];
        if (c == '-' && i + 1 < n && text[i + 1] == '-') {
            size_t j = i + 2;
            if (j < n && text[j] == '[') {
                size_t eq = 0;
                while (j + 1 + eq < n && text[j + 1 + eq] == '=') ++eq;
                if (j + 1 + eq < n && text[j + 1 + eq] == '[') {
                    const std::string close = "]" + std::string(eq, '=') + "]";
                    const size_t pos = text.find(close, j + 2 + eq);
                    i = pos == std::string::npos ? n : pos + close.size();
                    continue;
                }
            }
            const size_t pos = text.find('\n', i + 2);
            i = pos == std::string::npos ? n : pos + 1;
            continue;
        }
        if (c == '[') {
            size_t j = i + 1;
            size_t eq = 0;
            while (j < n && text[j] == '=') {
                ++eq;
                ++j;
            }
            if (j < n && text[j] == '[') {
                const std::string close = "]" + std::string(eq, '=') + "]";
                const size_t contentStart = j + 1;
                const size_t pos = text.find(close, contentStart);
                const size_t contentEnd = pos == std::string::npos ? n : pos;
                LuaStringLiteral literal;
                literal.value = text.substr(contentStart, contentEnd - contentStart);
                literal.start = i;
                literal.end = pos == std::string::npos ? n : pos + close.size();
                out.push_back(std::move(literal));
                i = pos == std::string::npos ? n : pos + close.size();
                continue;
            }
        }
        if (c == '"' || c == '\'') {
            const char quote = c;
            size_t j = i + 1;
            std::string value;
            while (j < n && text[j] != quote) {
                if (text[j] == '\\' && j + 1 < n) {
                    const char esc = text[j + 1];
                    switch (esc) {
                        case 'n': value.push_back('\n'); break;
                        case 't': value.push_back('\t'); break;
                        case 'r': value.push_back('\r'); break;
                        default: value.push_back(esc); break;
                    }
                    j += 2;
                } else {
                    value.push_back(text[j]);
                    ++j;
                }
            }
            if (j < n && text[j] == quote) {
                LuaStringLiteral literal;
                literal.value = std::move(value);
                literal.start = i;
                literal.end = j + 1;
                out.push_back(std::move(literal));
                i = j + 1;
                continue;
            }
            break;
        }
        ++i;
    }
}

bool hasKnownFileExtension(const std::string& path) {
    std::string text = normalizeSeparators(path);
    while (!text.empty() && text.back() == '/') text.pop_back();
    const size_t slash = text.find_last_of('/');
    const std::string last = slash == std::string::npos ? text : text.substr(slash + 1);
    const size_t dot = last.find_last_of('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 >= last.size()) return false;
    const std::string ext = asciiLower(last.substr(dot + 1));
    static const std::set<std::string> kExtensions = {
        "lua", "tdf", "s3o", "png", "jpg", "jpeg", "bmp", "tga", "dds", "txt",
        "json", "xml", "cfg", "ini", "wav", "ogg", "mp3", "frag", "vert", "glsl",
        "h", "hpp", "cpp", "c", "dat", "zip", "7z", "def", "gfx",
    };
    return kExtensions.count(ext) != 0;
}

bool parseSafeDirCandidate(const std::string& value, std::string& outDir) {
    std::string text = normalizeSeparators(trimCopy(value));
    while (text.rfind("./", 0) == 0) text.erase(0, 2);
    while (!text.empty() && text.back() == '/') text.pop_back();
    if (text.empty() || text.find('\0') != std::string::npos) return false;
    if (text.front() == '/') return false;
    if (text.size() >= 2 && std::isalpha(static_cast<unsigned char>(text[0])) && text[1] == ':') {
        return false;
    }
    if (text.find("://") != std::string::npos) return false;
    if (text.find('*') != std::string::npos || text.find('?') != std::string::npos ||
        text.find('$') != std::string::npos || text.find('%') != std::string::npos) {
        return false;
    }

    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t slash = text.find('/', start);
        const std::string comp = slash == std::string::npos ? text.substr(start)
                                                            : text.substr(start, slash - start);
        start = slash == std::string::npos ? text.size() + 1 : slash + 1;
        if (comp.empty() || comp == ".") continue;
        if (comp == "..") return false;
        parts.push_back(comp);
    }
    if (parts.empty() || parts.size() > 5) return false;

    const std::string firstLower = asciiLower(parts[0]);
    if (firstLower == "gamedata" || firstLower == "luarules" || firstLower == "libs" ||
        firstLower == "objects3d" || firstLower == "modinfo.lua") {
        return false;
    }
    outDir.clear();
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) outDir.push_back('/');
        outDir += parts[i];
    }
    return true;
}

std::optional<DirCategory> categoryFromPath(const std::string& dir) {
    bool hasWeapon = false;
    bool hasFeature = false;
    bool hasScript = false;
    bool hasUnit = false;
    const std::string lower = asciiLower(dir);
    size_t start = 0;
    while (start <= lower.size()) {
        const size_t slash = lower.find('/', start);
        const std::string comp = slash == std::string::npos ? lower.substr(start)
                                                            : lower.substr(start, slash - start);
        start = slash == std::string::npos ? lower.size() + 1 : slash + 1;
        if (comp.empty()) continue;
        if (comp.find("weapon") != std::string::npos) hasWeapon = true;
        if (comp.find("feature") != std::string::npos) hasFeature = true;
        if (comp.find("script") != std::string::npos) hasScript = true;
        if (comp.find("unit") != std::string::npos && comp.find("texture") == std::string::npos) {
            hasUnit = true;
        }
    }
    if (hasWeapon) return DirCategory::Weapons;
    if (hasFeature) return DirCategory::Features;
    if (hasScript) return DirCategory::Scripts;
    if (hasUnit) return DirCategory::Units;
    return std::nullopt;
}

bool tokenStartsWithKeyword(const std::string& token, const char* keyword) {
    const std::string kw(keyword);
    if (token.rfind(kw, 0) != 0) return false;
    if (kw == "unit" && token.find("texture") != std::string::npos) return false;
    return true;
}

std::optional<DirCategory> categoryFromContext(const std::string& text, size_t litStart,
                                               size_t litEnd) {
    constexpr size_t kWindow = 120;
    const size_t begin = litStart > kWindow ? litStart - kWindow : 0;
    const size_t end = std::min(text.size(), litEnd + kWindow);
    std::string context = asciiLower(text.substr(begin, end - begin));
    // Mask the literal itself so its own content does not count as context.
    for (size_t i = litStart; i < litEnd && i < end; ++i) {
        if (i >= begin) context[i - begin] = ' ';
    }

    const size_t literalCenter = (litStart + litEnd) / 2;
    struct KeywordHit {
        DirCategory category;
        size_t distance;
    };
    std::optional<KeywordHit> best;
    size_t i = 0;
    while (i < context.size()) {
        while (i < context.size() && !isIdentChar(context[i])) ++i;
        if (i >= context.size()) break;
        const size_t tokenStart = i;
        while (i < context.size() && isIdentChar(context[i])) ++i;
        const std::string token = context.substr(tokenStart, i - tokenStart);
        if (token.empty()) continue;

        std::optional<DirCategory> cat;
        if (tokenStartsWithKeyword(token, "weapon")) cat = DirCategory::Weapons;
        else if (tokenStartsWithKeyword(token, "feature")) cat = DirCategory::Features;
        else if (tokenStartsWithKeyword(token, "script")) cat = DirCategory::Scripts;
        else if (tokenStartsWithKeyword(token, "unit")) cat = DirCategory::Units;
        if (!cat) continue;

        const size_t globalPos = begin + tokenStart;
        const size_t distance = globalPos > literalCenter ? globalPos - literalCenter
                                                          : literalCenter - globalPos;
        if (!best || distance < best->distance) {
            best = KeywordHit{*cat, distance};
        }
    }
    if (best) return best->category;
    return std::nullopt;
}

void scanLoaderTextForSuggestions(const std::string& text,
                                  std::vector<LoaderSuggestion>& suggestions) {
    std::vector<LuaStringLiteral> literals;
    extractLuaStringLiterals(text, literals);
    for (const LuaStringLiteral& literal : literals) {
        std::string raw = trimCopy(literal.value);
        if (raw.empty()) continue;
        const std::string normalized = normalizeSeparators(raw);
        const bool trailingSlash = !normalized.empty() && normalized.back() == '/';

        // Wildcard/placeholder path such as "custom_units/*.lua" or
        // "custom_units/..." refers to the parent directory.
        std::string candidateRaw = raw;
        const std::string shape = trailingSlash && normalized.size() > 1
                                      ? normalized.substr(0, normalized.size() - 1)
                                      : normalized;
        const size_t shapeSlash = shape.find_last_of('/');
        if (shapeSlash != std::string::npos && shapeSlash > 0) {
            const std::string lastComp = shape.substr(shapeSlash + 1);
            if (!lastComp.empty() &&
                (lastComp.find('*') != std::string::npos ||
                 lastComp.find('?') != std::string::npos ||
                 lastComp.find('$') != std::string::npos ||
                 lastComp.find('%') != std::string::npos || lastComp == "...")) {
                candidateRaw = shape.substr(0, shapeSlash);
            }
        }
        const std::string candidateNormalized = normalizeSeparators(trimCopy(candidateRaw));
        const bool candidateTrailingSlash =
            !candidateNormalized.empty() && candidateNormalized.back() == '/';
        const bool looksLikeFile =
            !candidateTrailingSlash && hasKnownFileExtension(candidateNormalized);

        std::string dir;
        std::optional<DirCategory> category;
        if (looksLikeFile) {
            const size_t slash = candidateNormalized.find_last_of('/');
            if (slash == std::string::npos || slash == 0) continue;
            const std::string parent = candidateNormalized.substr(0, slash);
            if (!parseSafeDirCandidate(parent, dir)) continue;
            category = categoryFromPath(dir);
            if (!category) continue;
        } else {
            if (!parseSafeDirCandidate(candidateRaw, dir)) continue;
            category = categoryFromPath(dir);
            if (!category) {
                category = categoryFromContext(text, literal.start, literal.end);
            }
        }
        if (!category) continue;

        const std::string lowerDir = asciiLower(dir);
        const std::string canonical = canonicalDirName(*category);
        if (lowerDir == canonical) continue;
        // Do not remap a canonical category directory or its subdirectories.
        const size_t firstSlash = lowerDir.find('/');
        const std::string firstComp = firstSlash == std::string::npos
                                          ? lowerDir
                                          : lowerDir.substr(0, firstSlash);
        if (firstComp == canonical) continue;
        if (*category == DirCategory::Units && lowerDir.find("texture") != std::string::npos) {
            continue;
        }
        if (firstComp == "unittextures" || firstComp == "objects3d" || firstComp == "gamedata" ||
            firstComp == "luarules") {
            continue;
        }
        suggestions.push_back(LoaderSuggestion{*category, dir});
    }
}

// ---------------------------------------------------------------------------
// Texture reference normalization
// ---------------------------------------------------------------------------

std::string defaultTextureFileName(const std::string& unitId, int slotIndex,
                                   const TextureAsset* asset) {
    std::string ext = asset != nullptr ? asciiLower(trimCopy(asset->format)) : std::string();
    if (ext.empty() || ext.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789") != std::string::npos) {
        ext = "png";
    }
    return unitId + "_tex" + std::to_string(slotIndex + 1) + "." + ext;
}

/// Converts a raw texture reference into a canonical path under "unittextures/".
/// Preserves safe subdirectories under the texture directory and falls back to
/// the asset name or default slot name for unsafe/empty references.
std::string canonicalizeTextureReference(const std::string& raw, const std::string& unitId,
                                         int slotIndex, const TextureAsset* asset,
                                         const GameProjectLayout& layout,
                                         std::vector<Diagnostic>& diagnostics) {
    auto makeDefault = [&]() {
        if (asset != nullptr) {
            std::string assetName = trimCopy(asset->name);
            if (!assetName.empty()) {
                std::string assetNorm;
                std::string ignored;
                if (normalizeSafeRelative(assetName, assetNorm, ignored)) {
                    const std::string lower = asciiLower(assetNorm);
                    if (lower.rfind("unittextures/", 0) == 0) {
                        return "unittextures/" + assetNorm.substr(13);
                    }
                    const size_t slash = assetNorm.find_last_of('/');
                    const std::string base = slash == std::string::npos ? assetNorm
                                                                        : assetNorm.substr(slash + 1);
                    if (!base.empty()) return "unittextures/" + base;
                }
            }
        }
        return "unittextures/" + defaultTextureFileName(unitId, slotIndex, asset);
    };

    std::string text = trimCopy(raw);
    if (text.empty()) return makeDefault();
    text = normalizeSeparators(std::move(text));
    const std::string normalizedRaw = text;

    bool strippedLeadingSlash = false;
    if (text.size() >= 2 && text[0] == '/' && text[1] == '/') {
        appendDiagnosticUnique(
            diagnostics,
            Diagnostic::warning("Путь текстуры '" + raw +
                                "' некорректен (UNC/сетевой путь); используется путь по умолчанию."));
        return makeDefault();
    }
    if (!text.empty() && text[0] == '/') {
        text.erase(text.begin());
        strippedLeadingSlash = true;
    }
    if (text.empty() || text.find('\0') != std::string::npos) {
        appendDiagnosticUnique(
            diagnostics,
            Diagnostic::warning("Путь текстуры '" + raw +
                                "' некорректен; используется путь по умолчанию."));
        return makeDefault();
    }
    if (text.size() >= 2 && std::isalpha(static_cast<unsigned char>(text[0])) && text[1] == ':') {
        appendDiagnosticUnique(
            diagnostics,
            Diagnostic::warning("Путь текстуры '" + raw +
                                "' содержит абсолютный путь; используется путь по умолчанию."));
        return makeDefault();
    }

    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t slash = text.find('/', start);
        const std::string comp = slash == std::string::npos ? text.substr(start)
                                                            : text.substr(start, slash - start);
        start = slash == std::string::npos ? text.size() + 1 : slash + 1;
        if (comp.empty() || comp == ".") continue;
        if (comp == "..") {
            appendDiagnosticUnique(
                diagnostics,
                Diagnostic::warning("Путь текстуры '" + raw +
                                    "' содержит '..'; используется путь по умолчанию."));
            return makeDefault();
        }
        parts.push_back(comp);
    }
    if (parts.empty()) return makeDefault();

    std::vector<std::string> remainder;
    const std::string firstLower = asciiLower(parts[0]);
    if (firstLower == "unittextures" && parts.size() > 1) {
        remainder.assign(parts.begin() + 1, parts.end());
    } else if (parts.size() > 1) {
        // Check whether the path starts with the configured texture directory.
        std::vector<std::string> texParts;
        std::string texNorm;
        std::string ignored;
        if (normalizeSafeRelative(layout.texturesDir, texNorm, ignored)) {
            size_t s = 0;
            while (s <= texNorm.size()) {
                const size_t sl = texNorm.find('/', s);
                const std::string comp = sl == std::string::npos ? texNorm.substr(s)
                                                                 : texNorm.substr(s, sl - s);
                s = sl == std::string::npos ? texNorm.size() + 1 : sl + 1;
                if (!comp.empty()) texParts.push_back(asciiLower(comp));
            }
        }
        bool matchesTexDir = !texParts.empty() && parts.size() > texParts.size();
        if (matchesTexDir) {
            for (size_t i = 0; i < texParts.size(); ++i) {
                if (asciiLower(parts[i]) != texParts[i]) {
                    matchesTexDir = false;
                    break;
                }
            }
        }
        if (matchesTexDir) {
            remainder.assign(parts.begin() + static_cast<std::ptrdiff_t>(texParts.size()),
                             parts.end());
        } else if (parts.size() == 1) {
            remainder = parts;
        } else {
            // Outside the texture directory: keep only the safe basename.
            remainder.clear();
            remainder.push_back(parts.back());
            appendDiagnosticUnique(
                diagnostics,
                Diagnostic::warning("Путь текстуры '" + raw +
                                    "' находится вне каталога текстур; используется 'unittextures/" +
                                    parts.back() + "'."));
        }
    } else {
        remainder = parts;
    }

    if (remainder.empty()) return makeDefault();
    std::string canonical = "unittextures/";
    for (size_t i = 0; i < remainder.size(); ++i) {
        if (i > 0) canonical.push_back('/');
        canonical += remainder[i];
    }
    if (strippedLeadingSlash) {
        appendDiagnosticUnique(
            diagnostics,
            Diagnostic::warning("Путь текстуры '" + raw +
                                "' начинался с '/'; ведущий слэш удалён, используется '" +
                                canonical + "'."));
    } else if (canonical != normalizedRaw) {
        appendDiagnosticUnique(
            diagnostics,
            Diagnostic::info("Путь текстуры '" + raw + "' нормализован в '" + canonical + "'."));
    }
    return canonical;
}

// ---------------------------------------------------------------------------
// Plan helpers
// ---------------------------------------------------------------------------

struct PlannedFileDraft {
    std::string canonicalPath;
    std::string source;
    ScriptFileKind kind = ScriptFileKind::Other;
    bool text = false;
    std::vector<uint8_t> bytes;
    std::string newText;
    bool overwrittenByMerge = false;
};

struct TextureSlotPlan {
    std::string label;
    std::string rawInput;
    bool referenced = false;
    bool needed = false;
    bool hasBytes = false;
    const TextureAsset* asset = nullptr;
    std::vector<uint8_t> bytes;
    std::string sourceDetail;
    std::string canonicalPath;
};

bool isLoaderPath(const GameProjectLayout& layout, const std::string& relativePath) {
    const std::string lower = asciiLower(relativePath);
    for (const std::string& loader : layout.loaderFiles) {
        std::string norm;
        std::string error;
        if (!normalizeSafeRelative(loader, norm, error)) continue;
        if (asciiLower(norm) == lower) return true;
    }
    return false;
}

std::string joinDiagnosticsForError(const std::vector<Diagnostic>& diagnostics,
                                    const std::string& fallback) {
    std::string out;
    for (const Diagnostic& d : diagnostics) {
        if (d.severity != Severity::Error) continue;
        if (!out.empty()) out += "; ";
        out += d.message;
    }
    return out.empty() ? fallback : out;
}

std::string utcTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#if defined(_WIN32)
    gmtime_s(&tm, &t);
#else
    gmtime_r(&t, &tm);
#endif
    char buffer[32];
    if (std::strftime(buffer, sizeof(buffer), "%Y%m%d-%H%M%S", &tm) == 0) {
        return "backup";
    }
    return std::string(buffer);
}

} // namespace

Result<GameProjectLayout> detectGameProjectLayout(const std::string& targetDirectory,
                                                   const Model& model) {
    const std::string rawTarget = trimCopy(targetDirectory);
    if (rawTarget.empty()) {
        return Result<GameProjectLayout>::failure("Целевой каталог проекта игры не указан.");
    }
    if (rawTarget.find('\0') != std::string::npos) {
        return Result<GameProjectLayout>::failure("Путь целевого каталога содержит NUL-байт.");
    }

    const fs::path rootPath(rawTarget);
    std::error_code ec;
    const bool rootExists = fs::exists(rootPath, ec);
    if (ec) {
        return Result<GameProjectLayout>::failure("Не удалось проверить целевой каталог '" +
                                                  rawTarget + "': " + ec.message());
    }
    if (rootExists) {
        const bool isDir = fs::is_directory(rootPath, ec);
        if (ec) {
            return Result<GameProjectLayout>::failure("Не удалось проверить целевой каталог '" +
                                                      rawTarget + "': " + ec.message());
        }
        if (!isDir) {
            return Result<GameProjectLayout>::failure("Целевой путь не является каталогом: '" +
                                                      rawTarget + "'");
        }
    }

    GameProjectLayout layout;
    layout.root = resolveRootPath(rootPath).string();
    layout.rootExists = rootExists;

    struct TopEntry {
        std::string name;
        bool isDir = false;
        bool isFile = false;
    };
    std::vector<TopEntry> entries;
    if (rootExists) {
        fs::directory_iterator it(rootPath, fs::directory_options::skip_permission_denied, ec);
        if (ec) {
            return Result<GameProjectLayout>::failure("Не удалось прочитать содержимое целевого каталога '" +
                                                      rawTarget + "': " + ec.message());
        }
        for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
            const fs::directory_entry& entry = *it;
            std::error_code typeEc;
            bool isDir = entry.is_directory(typeEc);
            if (typeEc) isDir = false;
            typeEc.clear();
            bool isFile = entry.is_regular_file(typeEc);
            if (typeEc) isFile = false;
            entries.push_back(TopEntry{entry.path().filename().string(), isDir, isFile});
        }
        if (ec) {
            layout.diagnostics.push_back(Diagnostic::warning(
                "Не удалось полностью прочитать содержимое целевого каталога '" + rawTarget +
                "': " + ec.message()));
        }
        std::sort(entries.begin(), entries.end(), [](const TopEntry& a, const TopEntry& b) {
            const std::string la = asciiLower(a.name);
            const std::string lb = asciiLower(b.name);
            if (la != lb) return la < lb;
            return a.name < b.name;
        });
    }

    std::map<std::string, std::string> topDirsLower;
    std::map<std::string, std::string> topFilesLower;
    for (const TopEntry& entry : entries) {
        const std::string lower = asciiLower(entry.name);
        if (entry.isDir) {
            if (topDirsLower.find(lower) == topDirsLower.end()) topDirsLower[lower] = entry.name;
        } else if (entry.isFile) {
            if (topFilesLower.find(lower) == topFilesLower.end()) topFilesLower[lower] = entry.name;
        }
    }

    auto findTopDir = [&](const std::string& lowerName) -> std::string {
        const auto it = topDirsLower.find(lowerName);
        return it == topDirsLower.end() ? std::string() : it->second;
    };
    auto canonicalOrExisting = [&](const std::string& canonical) -> std::string {
        const std::string existing = findTopDir(canonical);
        return existing.empty() ? canonical : existing;
    };

    layout.unitsDir = canonicalOrExisting("units");
    layout.scriptsDir = canonicalOrExisting("scripts");
    layout.weaponsDir = canonicalOrExisting("weapons");
    layout.featuresDir = canonicalOrExisting("features");
    layout.objectsDir = canonicalOrExisting("objects3d");

    const std::string rawTextureDir = trimCopy(model.exportSettings.textureDir);
    if (rawTextureDir.empty() || asciiLower(rawTextureDir) == "unittextures") {
        layout.texturesDir = canonicalOrExisting("unittextures");
    } else {
        std::string normalizedTextureDir;
        std::string pathError;
        if (!normalizeSafeRelative(rawTextureDir, normalizedTextureDir, pathError)) {
            layout.diagnostics.push_back(Diagnostic::warning(
                "Некорректный exportSettings.textureDir '" + rawTextureDir + "': " + pathError +
                "; используется 'unittextures'."));
            layout.texturesDir = canonicalOrExisting("unittextures");
        } else {
            const size_t slash = normalizedTextureDir.find('/');
            const std::string first = slash == std::string::npos
                                          ? normalizedTextureDir
                                          : normalizedTextureDir.substr(0, slash);
            const auto it = topDirsLower.find(asciiLower(first));
            if (it != topDirsLower.end()) {
                normalizedTextureDir = it->second +
                                       (slash == std::string::npos
                                            ? std::string()
                                            : normalizedTextureDir.substr(slash));
            }
            layout.texturesDir = normalizedTextureDir;
        }
    }

    const bool hasCanonicalDir = !findTopDir("units").empty() ||
                                 !findTopDir("scripts").empty() ||
                                 !findTopDir("weapons").empty() ||
                                 !findTopDir("features").empty() ||
                                 !findTopDir("objects3d").empty() ||
                                 !findTopDir("unittextures").empty();
    const bool hasModInfo = topFilesLower.find("modinfo.lua") != topFilesLower.end();
    const bool hasGamedata = !findTopDir("gamedata").empty();
    const bool hasLuaRules = !findTopDir("luarules").empty();
    layout.looksLikeGameProject = hasCanonicalDir || hasModInfo || hasGamedata || hasLuaRules;

    // Collect read-only loader files.
    std::vector<std::string> loaderCandidates;
    if (hasModInfo) loaderCandidates.push_back(topFilesLower["modinfo.lua"]);

    auto collectLuaFiles = [&](const std::string& dirActual) {
        const fs::path base = rootPath / dirActual;
        std::error_code iterEc;
        fs::recursive_directory_iterator rit(base, fs::directory_options::skip_permission_denied,
                                             iterEc);
        if (iterEc) {
            layout.diagnostics.push_back(Diagnostic::warning(
                "Не удалось прочитать каталог загрузчиков '" + dirActual + "': " + iterEc.message()));
            return;
        }
        for (; !iterEc && rit != fs::recursive_directory_iterator(); rit.increment(iterEc)) {
            std::error_code typeEc;
            if (!rit->is_regular_file(typeEc) || typeEc) continue;
            if (asciiLower(rit->path().extension().string()) != ".lua") continue;
            const fs::path rel = rit->path().lexically_relative(rootPath);
            if (rel.empty() || rel.is_absolute()) continue;
            loaderCandidates.push_back(rel.generic_string());
        }
        if (iterEc) {
            layout.diagnostics.push_back(Diagnostic::warning(
                "Не удалось полностью прочитать каталог загрузчиков '" + dirActual + "': " +
                iterEc.message()));
        }
    };

    if (hasGamedata) collectLuaFiles(topDirsLower["gamedata"]);
    if (hasLuaRules) collectLuaFiles(topDirsLower["luarules"]);

    std::sort(loaderCandidates.begin(), loaderCandidates.end(),
              [](const std::string& a, const std::string& b) {
                  const std::string la = asciiLower(a);
                  const std::string lb = asciiLower(b);
                  if (la != lb) return la < lb;
                  return a < b;
              });
    loaderCandidates.erase(std::unique(loaderCandidates.begin(), loaderCandidates.end()),
                           loaderCandidates.end());
    layout.loaderFiles = loaderCandidates;

    if (!layout.loaderFiles.empty()) {
        constexpr size_t kMaxListed = 8;
        std::vector<std::string> listed;
        const size_t count = std::min(layout.loaderFiles.size(), kMaxListed);
        for (size_t i = 0; i < count; ++i) listed.push_back(layout.loaderFiles[i]);
        std::string list = joinStrings(listed, ", ");
        if (layout.loaderFiles.size() > kMaxListed) {
            list += " ...";
        }
        layout.diagnostics.push_back(Diagnostic::info(
            "Обнаружены файлы загрузчиков игры (" +
            std::to_string(layout.loaderFiles.size()) + "): " + list +
            ". Они только анализируются и не будут изменяться при экспорте."));
    }

    // Scan loader files for custom directory references.
    constexpr size_t kMaxLoaderFilesToScan = 64;
    constexpr std::uintmax_t kMaxLoaderFileSize = 2u * 1024u * 1024u;
    std::vector<LoaderSuggestion> suggestions;
    size_t scanned = 0;
    for (const std::string& rel : layout.loaderFiles) {
        if (scanned >= kMaxLoaderFilesToScan) {
            layout.diagnostics.push_back(Diagnostic::warning(
                "Найдено больше " + std::to_string(kMaxLoaderFilesToScan) +
                " файлов загрузчиков; анализируются только первые " +
                std::to_string(kMaxLoaderFilesToScan) + "."));
            break;
        }
        const fs::path abs = rootPath / fs::path(rel);
        std::error_code sizeEc;
        const std::uintmax_t size = fs::file_size(abs, sizeEc);
        if (sizeEc) {
            layout.diagnostics.push_back(Diagnostic::warning(
                "Не удалось определить размер файла загрузчика '" + rel + "': " + sizeEc.message()));
            continue;
        }
        if (size > kMaxLoaderFileSize) {
            layout.diagnostics.push_back(Diagnostic::warning(
                "Файл загрузчика '" + rel + "' пропущен при анализе: размер превышает 2 МБ."));
            continue;
        }
        std::ifstream in(abs, std::ios::binary);
        if (!in) {
            layout.diagnostics.push_back(Diagnostic::warning(
                "Не удалось открыть файл загрузчика '" + rel + "' для чтения."));
            continue;
        }
        std::string content((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
        if (in.bad()) {
            layout.diagnostics.push_back(Diagnostic::warning(
                "Не удалось прочитать файл загрузчика '" + rel + "'."));
            continue;
        }
        ++scanned;
        scanLoaderTextForSuggestions(content, suggestions);
    }

    if (!suggestions.empty()) {
        std::map<DirCategory, std::vector<std::string>> byCategory;
        for (const LoaderSuggestion& suggestion : suggestions) {
            byCategory[suggestion.category].push_back(suggestion.dir);
        }
        auto resolveSuggestionDir = [&](const std::string& raw) -> std::string {
            std::string normalized;
            std::string error;
            if (!normalizeSafeRelative(raw, normalized, error)) return {};
            const size_t slash = normalized.find('/');
            const std::string first = slash == std::string::npos
                                          ? normalized
                                          : normalized.substr(0, slash);
            const auto it = topDirsLower.find(asciiLower(first));
            if (it != topDirsLower.end()) {
                normalized = it->second +
                             (slash == std::string::npos ? std::string() : normalized.substr(slash));
            }
            return normalized;
        };
        auto chooseDir = [&](DirCategory category, std::string& current) {
            const auto it = byCategory.find(category);
            if (it == byCategory.end() || it->second.empty()) return;
            std::string firstCandidate;
            for (const std::string& raw : it->second) {
                std::string dir = resolveSuggestionDir(raw);
                if (dir.empty()) continue;
                if (firstCandidate.empty()) firstCandidate = dir;
                if (!rootExists) continue;
                std::error_code dirEc;
                if (fs::is_directory(rootPath / fs::path(dir), dirEc) && !dirEc) {
                    current = dir;
                    return;
                }
            }
            if (!firstCandidate.empty()) current = firstCandidate;
        };
        chooseDir(DirCategory::Units, layout.unitsDir);
        chooseDir(DirCategory::Scripts, layout.scriptsDir);
        chooseDir(DirCategory::Weapons, layout.weaponsDir);
        chooseDir(DirCategory::Features, layout.featuresDir);
    }

    if (!layout.looksLikeGameProject) {
        layout.diagnostics.push_back(Diagnostic::warning(
            "Целевой каталог не похож на игровой проект Recoil; используются стандартные каталоги "
            "units/, scripts/, weapons/, features/, objects3d/, unittextures/."));
    }

    std::vector<Diagnostic> resultDiagnostics = layout.diagnostics;
    return Result<GameProjectLayout>::success(std::move(layout), std::move(resultDiagnostics));
}

std::string mapCanonicalToGamePath(const GameProjectLayout& layout,
                                   const std::string& canonicalPath) {
    std::string norm;
    std::string error;
    if (!normalizeSafeRelative(canonicalPath, norm, error)) return {};
    const std::string lower = asciiLower(norm);

    auto mapPrefix = [&](const std::string& canonicalPrefix,
                         const std::string& targetDir) -> std::optional<std::string> {
        const std::string prefix = canonicalPrefix + "/";
        if (lower.size() <= prefix.size()) return std::nullopt;
        if (lower.compare(0, prefix.size(), prefix) != 0) return std::nullopt;
        const std::string remainder = norm.substr(prefix.size());
        if (remainder.empty()) return std::nullopt;
        if (targetDir.empty()) return remainder;
        return targetDir + "/" + remainder;
    };

    if (auto mapped = mapPrefix("scripts/generated", layout.scriptsDir + "/generated")) {
        return *mapped;
    }
    if (auto mapped = mapPrefix("units", layout.unitsDir)) return *mapped;
    if (auto mapped = mapPrefix("scripts", layout.scriptsDir)) return *mapped;
    if (auto mapped = mapPrefix("weapons", layout.weaponsDir)) return *mapped;
    if (auto mapped = mapPrefix("features", layout.featuresDir)) return *mapped;
    if (auto mapped = mapPrefix("objects3d", layout.objectsDir)) return *mapped;
    if (auto mapped = mapPrefix("unittextures", layout.texturesDir)) return *mapped;
    return norm;
}

Result<UnitExportPlan> buildUnitExportPlan(const Model& model, const ScriptingState& scripting,
                                           const UnitExportOptions& options) {
    const std::string rawTarget = !trimCopy(options.targetDirectory).empty()
                                      ? trimCopy(options.targetDirectory)
                                      : trimCopy(scripting.generator.targetGameDirectory);
    if (rawTarget.empty()) {
        return Result<UnitExportPlan>::failure(
            "Целевой каталог проекта игры не указан (options.targetDirectory / "
            "scripting.generator.targetGameDirectory).");
    }

    Model exportModel = model;
    ScriptingState state = scripting;
    exportModel.scripting = state;
    exportModel.exportSettings.fullPackage = true;

    const UnitConfig baseConfig = effectiveUnitConfig(exportModel);
    const std::string rawUnitName = trimCopy(options.unitName);
    const std::string rawInternalId = trimCopy(options.internalId);
    const std::string fallbackId = effectiveUnitId(exportModel);
    const std::string internalId = sanitizeIdentifier(
        !rawInternalId.empty() ? rawInternalId : (!rawUnitName.empty() ? rawUnitName : fallbackId),
        "unit");

    UnitConfig config = baseConfig;
    config.internalName = internalId;
    if (!rawUnitName.empty()) {
        config.displayName = rawUnitName;
    } else if (trimCopy(config.displayName).empty()) {
        config.displayName = internalId;
    }

    const std::string explicitModelName = [&]() {
        if (scripting.initialized && !trimCopy(scripting.unit.modelName).empty()) {
            return trimCopy(scripting.unit.modelName);
        }
        return trimCopy(model.exportSettings.objectName);
    }();
    const std::string defaultObjectName = internalId + ".s3o";
    const std::string objectName =
        explicitModelName.empty()
            ? defaultObjectName
            : ensureS3oExtension(sanitizeBaseFileName(explicitModelName, defaultObjectName));
    config.modelName = objectName;

    std::string scriptRaw;
    if (scripting.initialized && !trimCopy(scripting.unit.scriptName).empty()) {
        scriptRaw = trimCopy(scripting.unit.scriptName);
    } else if (!trimCopy(model.exportSettings.scriptName).empty()) {
        scriptRaw = trimCopy(model.exportSettings.scriptName);
    } else {
        scriptRaw = internalId;
    }
    config.scriptName = normalizeScriptValue(scriptRaw, internalId);
    sanitizeUnitConfig(config);

    state.initialized = true;
    state.unit = config;
    exportModel.scripting = state;
    exportModel.exportSettings.unitName = internalId;
    exportModel.exportSettings.objectName = objectName;
    exportModel.exportSettings.scriptName = config.scriptName;

    auto detectResult = detectGameProjectLayout(rawTarget, exportModel);
    if (!detectResult.ok()) {
        return Result<UnitExportPlan>::failure(
            detectResult.diagnostics.empty()
                ? std::string("Не удалось определить структуру проекта игры.")
                : detectResult.diagnostics.back().message,
            detectResult.diagnostics);
    }
    GameProjectLayout layout = *detectResult;

    UnitExportPlan plan;
    plan.layout = layout;
    std::vector<Diagnostic> collected = layout.diagnostics;
    bool manualOverwriteProposed = false;

    auto failPlan = [&](const std::string& message) -> Result<UnitExportPlan> {
        return Result<UnitExportPlan>::failure(message, collected);
    };

    const fs::path rootPath(layout.root);
    std::vector<PlannedFileDraft> drafts;
    drafts.reserve(8);

    // ------------------------------------------------------------------
    // Script planning
    // ------------------------------------------------------------------
    if (options.exportScripts) {
        const bool categoriesExplicit = !options.categories.empty();
        std::set<ScriptFileKind> explicitCategories(options.categories.begin(),
                                                    options.categories.end());
        auto workspaceHasKind = [&](ScriptFileKind kind) {
            for (const ScriptFile& file : scripting.files) {
                if (file.kind == kind) return true;
            }
            return false;
        };
        bool collisionApplicable = exportModel.usePieceCollisionVolumes ||
                                   exportModel.usePieceSelectionVolumes ||
                                   exportModel.unitCollision.enabled() ||
                                   exportModel.selectionCollision.enabled() ||
                                   workspaceHasKind(ScriptFileKind::Collision);
        if (!collisionApplicable) {
            for (const Piece& piece : exportModel.pieces) {
                if (piece.collision.enabled()) {
                    collisionApplicable = true;
                    break;
                }
            }
        }
        const bool animationsApplicable = !exportModel.animations.empty() ||
                                          workspaceHasKind(ScriptFileKind::Animations);
        const bool weaponApplicable = config.canAttack ||
                                      workspaceHasKind(ScriptFileKind::WeaponDefs);
        const bool featureApplicable = workspaceHasKind(ScriptFileKind::FeatureDefs);

        std::set<ScriptFileKind> selectedCategories;
        if (categoriesExplicit) {
            selectedCategories = explicitCategories;
        } else {
            selectedCategories.insert(ScriptFileKind::UnitDef);
            selectedCategories.insert(ScriptFileKind::UnitScript);
            if (collisionApplicable) selectedCategories.insert(ScriptFileKind::Collision);
            if (animationsApplicable) selectedCategories.insert(ScriptFileKind::Animations);
            if (weaponApplicable) selectedCategories.insert(ScriptFileKind::WeaponDefs);
            if (featureApplicable) selectedCategories.insert(ScriptFileKind::FeatureDefs);
        }

        const bool hasPathFilter = !options.scriptPaths.empty();
        std::set<std::string> selectedPathLower;
        if (hasPathFilter) {
            for (const std::string& rawPath : options.scriptPaths) {
                std::string normalized;
                std::string error;
                if (!normalizeScriptPath(rawPath, normalized, &error)) {
                    return failPlan("Некорректный путь в options.scriptPaths '" + rawPath + "': " +
                                    error);
                }
                selectedPathLower.insert(asciiLower(normalized));
            }
        }

        for (const ScriptFile& file : scripting.files) {
            std::string normalizedPath;
            std::string pathError;
            if (!normalizeScriptPath(file.path, normalizedPath, &pathError)) {
                return failPlan("Некорректный путь файла скрипта '" + file.path + "': " + pathError);
            }
            bool include = false;
            if (hasPathFilter) {
                include = selectedPathLower.count(asciiLower(normalizedPath)) != 0;
            } else if (categoriesExplicit) {
                include = selectedCategories.count(file.kind) != 0;
            } else {
                include = true;
            }
            if (!include) continue;

            PlannedFileDraft draft;
            draft.canonicalPath = normalizedPath;
            draft.source = "script";
            draft.kind = file.kind;
            draft.text = true;

            std::string content;
            if (file.kind == ScriptFileKind::Other) {
                content = file.content;
            } else if (file.excludedFromGeneration) {
                content = file.content;
                appendDiagnosticUnique(
                    collected,
                    Diagnostic::info("Файл скрипта '" + normalizedPath +
                                     "' исключён из генерации; используется сохранённое содержимое."));
            } else {
                GeneratedScript generated =
                    generateScriptContentForPath(file.kind, normalizedPath, exportModel, state);
                appendDiagnosticsUnique(collected, generated.diagnostics);
                for (const Diagnostic& diagnostic : generated.diagnostics) {
                    if (diagnostic.severity == Severity::Error) {
                        return failPlan("Ошибка генерации скрипта '" + normalizedPath + "': " +
                                        diagnostic.message);
                    }
                }
                const bool useGeneratedDirectly =
                    file.content.empty() ||
                    (file.autoGenerated && file.content == file.lastGeneratedContent);
                if (useGeneratedDirectly) {
                    content = generated.content;
                } else {
                    BlockMergeResult merge = mergeAutoGeneratedBlocks(
                        file.content, generated.content, scriptFileKindKey(file.kind));
                    if (merge.hadMarkers && merge.success) {
                        content = merge.content;
                        draft.overwrittenByMerge = true;
                    } else if (merge.success) {
                        content = generated.content;
                        if (file.content != generated.content) {
                            manualOverwriteProposed = true;
                            appendDiagnosticUnique(
                                collected,
                                Diagnostic::warning(
                                    "В файле скрипта '" + normalizedPath +
                                    "' нет авто-генерируемых блоков; предлагается заменить его "
                                    "сгенерированным содержимым (потребуется подтверждение)."));
                        }
                    } else {
                        content = generated.content;
                        if (file.content != generated.content || !merge.success) {
                            manualOverwriteProposed = true;
                        }
                        std::string detail = merge.error.empty() ? std::string("не удалось объединить авто-блоки")
                                                                 : merge.error;
                        appendDiagnosticUnique(
                            collected,
                            Diagnostic::warning(
                                "Не удалось безопасно объединить изменения в файле скрипта '" +
                                normalizedPath + "': " + detail +
                                "; предлагается заменить его сгенерированным содержимым "
                                "(потребуется подтверждение)."));
                    }
                }
            }
            draft.newText = content;
            draft.bytes = textToBytes(content);
            drafts.push_back(std::move(draft));
        }

        if (options.generateMissingScripts && !hasPathFilter) {
            for (ScriptFileKind kind : allScriptFileKinds()) {
                if (selectedCategories.count(kind) == 0) continue;
                if (kind == ScriptFileKind::Other && !categoriesExplicit) continue;
                if (workspaceHasKind(kind)) continue;
                GeneratedScript generated = generateScriptContent(kind, exportModel, state);
                appendDiagnosticsUnique(collected, generated.diagnostics);
                for (const Diagnostic& diagnostic : generated.diagnostics) {
                    if (diagnostic.severity == Severity::Error) {
                        return failPlan("Ошибка генерации скрипта категории '" +
                                        std::string(scriptFileKindKey(kind)) + "': " +
                                        diagnostic.message);
                    }
                }
                std::string normalizedPath;
                std::string pathError;
                if (!normalizeScriptPath(generated.path, normalizedPath, &pathError)) {
                    return failPlan("Некорректный путь сгенерированного скрипта '" + generated.path +
                                    "': " + pathError);
                }
                PlannedFileDraft draft;
                draft.canonicalPath = normalizedPath;
                draft.source = "script";
                draft.kind = kind;
                draft.text = true;
                draft.newText = generated.content;
                draft.bytes = textToBytes(generated.content);
                drafts.push_back(std::move(draft));
            }
        }
    }

    // ------------------------------------------------------------------
    // Model and texture planning
    // ------------------------------------------------------------------
    std::string modelCanonicalPath;
    if (options.exportModel || options.exportTextures) {
        std::string modelRelative;
        const std::string customModelPath = trimCopy(model.exportSettings.modelRelativePath);
        if (!customModelPath.empty()) {
            std::string pathError;
            if (!normalizeSafeRelative(customModelPath, modelRelative, pathError)) {
                return failPlan("Некорректный exportSettings.modelRelativePath '" + customModelPath +
                                "': " + pathError);
            }
            const std::string expected = "objects3d/" + objectName;
            if (asciiLower(modelRelative) != asciiLower(expected)) {
                appendDiagnosticUnique(
                    collected,
                    Diagnostic::warning(
                        "Путь модели '" + modelRelative + "' отличается от UnitDef objectname '" +
                        objectName + "' (Recoil ищет модели в objects3d/)."));
            }
        } else {
            modelRelative = "objects3d/" + objectName;
        }
        modelCanonicalPath = modelRelative;

        const bool effectiveExportTextures = options.exportTextures;
        Model s3oModel = exportModel;

        auto lookupAsset = [&](const std::string& name) -> const TextureAsset* {
            const std::string trimmed = trimCopy(name);
            if (trimmed.empty()) return nullptr;
            return findTexture(model, trimmed);
        };
        const Material* material0 = model.materials.empty() ? nullptr : &model.materials[0];

        std::string slot1Raw = trimCopy(model.texture1);
        const TextureAsset* slot1Asset = lookupAsset(slot1Raw);
        const bool slot1MatchedDirect = slot1Asset != nullptr;
        if (slot1Asset == nullptr && material0 != nullptr) {
            slot1Asset = lookupAsset(material0->colorTexture);
        }
        if (slot1Asset == nullptr && !model.textures.empty()) slot1Asset = &model.textures[0];
        if (!slot1Raw.empty() && !slot1MatchedDirect && slot1Asset != nullptr) {
            appendDiagnosticUnique(
                collected,
                Diagnostic::info("Ссылка на текстуру '" + slot1Raw +
                                 "' не совпала с текстурой модели; для texture1 используется '" +
                                 slot1Asset->name + "'."));
        }

        std::string slot2Raw = trimCopy(model.texture2);
        const TextureAsset* slot2Asset = lookupAsset(slot2Raw);
        const bool slot2MatchedDirect = slot2Asset != nullptr;
        if (slot2Asset == nullptr && material0 != nullptr) {
            slot2Asset = lookupAsset(material0->otherTexture);
        }
        if (slot2Asset == nullptr && model.textures.size() > 1) slot2Asset = &model.textures[1];
        if (!slot2Raw.empty() && !slot2MatchedDirect && slot2Asset != nullptr) {
            appendDiagnosticUnique(
                collected,
                Diagnostic::info("Ссылка на текстуру '" + slot2Raw +
                                 "' не совпала с текстурой модели; для texture2 используется '" +
                                 slot2Asset->name + "'."));
        }

        std::vector<std::string> textureErrors;
        auto prepareSlot = [&](int slotIndex, const std::string& rawInput, bool referenced,
                               const TextureAsset* asset) -> TextureSlotPlan {
            TextureSlotPlan slot;
            slot.label = slotIndex == 0 ? "texture1" : "texture2";
            slot.rawInput = rawInput;
            slot.referenced = referenced;
            slot.asset = asset;
            if (asset != nullptr) {
                slot.needed = true;
                slot.hasBytes = readTextureAssetBytes(*asset, slot.bytes, slot.sourceDetail);
            } else {
                slot.needed = referenced;
            }

            if (referenced || asset != nullptr) {
                slot.canonicalPath = canonicalizeTextureReference(
                    rawInput, internalId, slotIndex, asset, layout, collected);
            }

            if (slot.needed && effectiveExportTextures && !slot.hasBytes) {
                if (asset != nullptr) {
                    textureErrors.push_back("No texture data found for " + slot.label +
                                            " (asset '" + asset->name + "'): " + slot.sourceDetail);
                } else {
                    textureErrors.push_back("No texture data found for " + slot.label + " ('" +
                                            rawInput + "'): no matching texture asset exists in "
                                            "the model.");
                }
            } else if (slot.needed && !effectiveExportTextures && !slot.hasBytes) {
                if (asset != nullptr) {
                    appendDiagnosticUnique(
                        collected,
                        Diagnostic::warning(
                            "Данные текстуры для " + slot.label + " (asset '" + asset->name +
                            "') недоступны: " + slot.sourceDetail +
                            " Экспорт текстур отключён, файл текстуры не записывается."));
                } else {
                    appendDiagnosticUnique(
                        collected,
                        Diagnostic::warning(
                            "Текстура " + slot.label + " ('" + rawInput +
                            "') не найдена среди текстур модели; экспорт текстур отключён, файл "
                            "текстуры не записывается."));
                }
            }
            return slot;
        };

        const TextureSlotPlan slot1 = prepareSlot(0, slot1Raw, !slot1Raw.empty(), slot1Asset);
        const TextureSlotPlan slot2 = prepareSlot(1, slot2Raw, !slot2Raw.empty(), slot2Asset);

        if (!textureErrors.empty()) {
            std::string message = "Texture export failed: ";
            for (size_t i = 0; i < textureErrors.size(); ++i) {
                if (i > 0) message += "; ";
                message += textureErrors[i];
            }
            return failPlan(message);
        }

        if (!effectiveExportTextures &&
            (!slot1Raw.empty() || !slot2Raw.empty() || !model.textures.empty())) {
            appendDiagnosticUnique(
                collected,
                Diagnostic::info("Экспорт текстур отключён; файлы текстур не записываются."));
        }
        if (effectiveExportTextures && options.exportModel) {
            if (slot1.canonicalPath.empty() && slot2.canonicalPath.empty()) {
                appendDiagnosticUnique(
                    collected,
                    Diagnostic::warning(
                        "Ссылки на текстуры и текстуры модели отсутствуют; S3O будет экспортирован "
                        "без текстур."));
            } else if (slot1.canonicalPath.empty()) {
                appendDiagnosticUnique(
                    collected,
                    Diagnostic::warning(
                        "Не найдена основная текстура (texture1); S3O будет экспортирован без "
                        "основной текстуры."));
            }
        }

        s3oModel.texture1 = slot1.referenced || (slot1.asset != nullptr && effectiveExportTextures)
                                ? slot1.canonicalPath
                                : std::string();
        s3oModel.texture2 = slot2.referenced || (slot2.asset != nullptr && effectiveExportTextures)
                                ? slot2.canonicalPath
                                : std::string();

        if (options.exportModel) {
            std::vector<Diagnostic> s3oDiags;
            auto s3oResult = s3o::exportModel(s3oModel, &s3oDiags);
            appendDiagnosticsUnique(collected, s3oDiags);
            if (!s3oResult.ok()) {
                std::string message = joinDiagnosticsForError(
                    s3oDiags, "Не удалось экспортировать модель S3O.");
                return failPlan("Failed to export S3O model: " + message);
            }
            PlannedFileDraft modelDraft;
            modelDraft.canonicalPath = modelCanonicalPath;
            modelDraft.source = "model";
            modelDraft.kind = ScriptFileKind::Other;
            modelDraft.text = false;
            modelDraft.bytes = std::move(*s3oResult.value);
            drafts.push_back(std::move(modelDraft));
        }

        if (effectiveExportTextures) {
            auto addTextureDraft = [&](const TextureSlotPlan& slot) {
                if (!slot.needed || !slot.hasBytes || slot.canonicalPath.empty()) return;
                PlannedFileDraft draft;
                draft.canonicalPath = slot.canonicalPath;
                draft.source = "texture";
                draft.kind = ScriptFileKind::Other;
                draft.text = false;
                draft.bytes = slot.bytes;
                drafts.push_back(std::move(draft));
            };
            addTextureDraft(slot1);
            addTextureDraft(slot2);
        }
    }

    // ------------------------------------------------------------------
    // Finalize planned files: mapping, collision/loader checks, target state
    // ------------------------------------------------------------------
    auto addFinalizedFile = [&](const PlannedFileDraft& draft) -> std::optional<std::string> {
        std::string canonicalNorm;
        std::string pathError;
        if (!normalizeSafeRelative(draft.canonicalPath, canonicalNorm, pathError)) {
            return "Некорректный канонический путь '" + draft.canonicalPath + "': " + pathError;
        }
        std::string mapped = mapCanonicalToGamePath(layout, canonicalNorm);
        if (mapped.empty()) {
            return "Не удалось преобразовать путь '" + canonicalNorm + "' в путь проекта игры.";
        }
        std::string relativeNorm;
        if (!normalizeSafeRelative(mapped, relativeNorm, pathError)) {
            return "Некорректный путь назначения '" + mapped + "': " + pathError;
        }
        if (isLoaderPath(layout, relativeNorm)) {
            return "Refusing to overwrite game loader file: '" + relativeNorm + "'";
        }
        const fs::path abs = rootPath / fs::path(relativeNorm);
        if (!pathWithinRoot(rootPath, abs)) {
            return "Путь назначения '" + relativeNorm + "' выходит за пределы целевого каталога.";
        }
        const std::string lowerRelative = asciiLower(relativeNorm);
        for (const PlannedGameFile& existing : plan.files) {
            if (asciiLower(existing.relativePath) != lowerRelative) continue;
            if (existing.source == "texture" && draft.source == "texture" &&
                existing.bytes == draft.bytes) {
                return std::nullopt;
            }
            return "Output path collision: '" + relativeNorm + "' is used by multiple outputs.";
        }

        PlannedGameFile file;
        file.canonicalPath = canonicalNorm;
        file.relativePath = relativeNorm;
        file.source = draft.source;
        file.kind = draft.kind;
        file.text = draft.text;
        file.bytes = draft.bytes;
        file.newText = draft.newText;
        file.overwrittenByMerge = draft.overwrittenByMerge;

        std::error_code existsEc;
        const bool exists = fs::exists(abs, existsEc);
        if (existsEc) {
            return "Не удалось проверить целевой путь '" + abs.string() + "': " + existsEc.message();
        }
        if (exists) {
            std::error_code dirEc;
            if (fs::is_directory(abs, dirEc) && !dirEc) {
                return "Целевой путь является каталогом: '" + abs.string() + "'";
            }
            std::vector<uint8_t> oldBytes;
            std::string readError;
            if (!readFileBytes(abs, oldBytes, readError)) {
                return "Не удалось прочитать существующий файл '" + abs.string() + "': " + readError;
            }
            file.exists = true;
            file.changed = oldBytes != draft.bytes;
            if (file.text) {
                file.oldText = bytesToText(oldBytes);
                if (file.newText.empty()) file.newText = bytesToText(draft.bytes);
            }
            if (file.changed) plan.needsOverwriteConfirmation = true;
        } else {
            file.exists = false;
            file.changed = true;
            if (file.text && file.newText.empty()) file.newText = bytesToText(draft.bytes);
        }

        // Check whether parent directories exist.
        const size_t lastSlash = relativeNorm.find_last_of('/');
        if (lastSlash != std::string::npos) {
            const std::string parentRel = relativeNorm.substr(0, lastSlash);
            std::error_code parentEc;
            if (!fs::is_directory(rootPath / fs::path(parentRel), parentEc) || parentEc) {
                file.directoriesNeeded = true;
            }
        }

        plan.files.push_back(std::move(file));
        return std::nullopt;
    };

    for (const PlannedFileDraft& draft : drafts) {
        if (auto error = addFinalizedFile(draft)) {
            return failPlan(*error);
        }
    }

    // Determine all missing directories needed by planned files.
    std::set<std::string> dirsToCreate;
    for (const PlannedGameFile& file : plan.files) {
        const size_t lastSlash = file.relativePath.find_last_of('/');
        if (lastSlash == std::string::npos) continue;
        const std::string parent = file.relativePath.substr(0, lastSlash);
        size_t start = 0;
        while (start <= parent.size()) {
            const size_t slash = parent.find('/', start);
            const std::string prefix = slash == std::string::npos
                                           ? parent.substr(start)
                                           : parent.substr(start, slash - start);
            start = slash == std::string::npos ? parent.size() + 1 : slash + 1;
            if (prefix.empty()) continue;
            const std::string relDir = parent.substr(0, slash == std::string::npos ? parent.size()
                                                                                   : slash);
            const fs::path dirAbs = rootPath / fs::path(relDir);
            std::error_code dirEc;
            const bool exists = fs::exists(dirAbs, dirEc);
            if (dirEc) {
                return failPlan("Не удалось проверить каталог '" + dirAbs.string() + "': " +
                                dirEc.message());
            }
            if (exists) {
                std::error_code isDirEc;
                if (!fs::is_directory(dirAbs, isDirEc) || isDirEc) {
                    return failPlan("Путь каталога существует, но не является каталогом: '" +
                                    relDir + "'");
                }
                continue;
            }
            if (isLoaderPath(layout, relDir)) {
                return failPlan("Refusing to overwrite game loader file: '" + relDir + "'");
            }
            dirsToCreate.insert(relDir);
        }
    }
    plan.directoriesToCreate.assign(dirsToCreate.begin(), dirsToCreate.end());
    for (PlannedGameFile& file : plan.files) {
        const size_t lastSlash = file.relativePath.find_last_of('/');
        if (lastSlash == std::string::npos) {
            file.directoriesNeeded = false;
            continue;
        }
        bool needed = false;
        const std::string parent = file.relativePath.substr(0, lastSlash);
        for (const std::string& dir : plan.directoriesToCreate) {
            if (parent == dir || parent.rfind(dir + "/", 0) == 0) {
                needed = true;
                break;
            }
        }
        file.directoriesNeeded = needed;
    }

    if (!options.createDirectories && !plan.directoriesToCreate.empty()) {
        return failPlan("Directory does not exist and createDirectories is disabled: '" +
                        plan.directoriesToCreate.front() + "'");
    }

    if (manualOverwriteProposed) {
        plan.needsOverwriteConfirmation = true;
    }
    plan.hasErrors = false;
    plan.diagnostics = collected;
    std::vector<Diagnostic> resultDiagnostics = plan.diagnostics;
    return Result<UnitExportPlan>::success(std::move(plan), std::move(resultDiagnostics));
}

Result<UnitExportApplyResult> applyUnitExportPlan(const UnitExportPlan& plan,
                                                  const UnitExportOptions& options) {
    if (trimCopy(plan.layout.root).empty()) {
        return Result<UnitExportApplyResult>::failure(
            "В плане экспорта не указан корневой каталог проекта игры.");
    }
    if (plan.hasErrors) {
        return Result<UnitExportApplyResult>::failure(
            "План экспорта содержит ошибки; применение невозможно.");
    }
    const fs::path rootPath(plan.layout.root);
    std::error_code rootEc;
    const bool rootExists = fs::exists(rootPath, rootEc);
    if (rootEc) {
        return Result<UnitExportApplyResult>::failure("Не удалось проверить целевой каталог '" +
                                                      plan.layout.root + "': " + rootEc.message());
    }
    if (rootExists) {
        std::error_code dirEc;
        if (!fs::is_directory(rootPath, dirEc) || dirEc) {
            return Result<UnitExportApplyResult>::failure("Целевой путь не является каталогом: '" +
                                                          plan.layout.root + "'");
        }
    }

    struct WriteItem {
        const PlannedGameFile* file = nullptr;
        fs::path abs;
        bool willWrite = false;
        bool needsOverwriteConfirmation = false;
    };
    std::vector<WriteItem> items;
    items.reserve(plan.files.size());
    std::vector<std::string> overwriteConflicts;
    for (const PlannedGameFile& file : plan.files) {
        std::string relativeNorm;
        std::string pathError;
        if (!normalizeSafeRelative(file.relativePath, relativeNorm, pathError)) {
            return Result<UnitExportApplyResult>::failure("Некорректный путь в плане '" +
                                                          file.relativePath + "': " + pathError);
        }
        if (isLoaderPath(plan.layout, relativeNorm)) {
            return Result<UnitExportApplyResult>::failure(
                "Refusing to overwrite game loader file: '" + relativeNorm + "'");
        }
        const fs::path abs = rootPath / fs::path(relativeNorm);
        if (!pathWithinRoot(rootPath, abs)) {
            return Result<UnitExportApplyResult>::failure(
                "Путь назначения '" + relativeNorm + "' выходит за пределы целевого каталога.");
        }
        std::error_code existsEc;
        const bool absExists = fs::exists(abs, existsEc);
        if (existsEc) {
            return Result<UnitExportApplyResult>::failure("Не удалось проверить путь '" +
                                                          abs.string() + "': " + existsEc.message());
        }
        if (absExists) {
            std::error_code dirEc;
            if (fs::is_directory(abs, dirEc) && !dirEc) {
                return Result<UnitExportApplyResult>::failure("Целевой путь является каталогом: '" +
                                                              abs.string() + "'");
            }
        }
        WriteItem item;
        item.file = &file;
        item.abs = abs;
        item.willWrite = !file.exists || file.changed;
        item.needsOverwriteConfirmation = file.exists && file.changed;
        if (absExists && !file.exists) {
            // Target appeared after planning; require explicit overwrite too.
            item.willWrite = true;
            item.needsOverwriteConfirmation = true;
        }
        if (item.needsOverwriteConfirmation) overwriteConflicts.push_back(relativeNorm);
        items.push_back(std::move(item));
    }

    if (!options.overwriteExisting && !overwriteConflicts.empty()) {
        return Result<UnitExportApplyResult>::failure(
            "Перезапись существующих файлов требует подтверждения (overwriteExisting=false): " +
            joinStrings(overwriteConflicts, ", "));
    }

    // Determine required directories (from plan plus current filesystem state).
    std::set<std::string> requiredDirs(plan.directoriesToCreate.begin(),
                                       plan.directoriesToCreate.end());
    for (const WriteItem& item : items) {
        if (!item.willWrite) continue;
        const std::string relativeNorm = normalizeSeparators(item.file->relativePath);
        const size_t lastSlash = relativeNorm.find_last_of('/');
        if (lastSlash == std::string::npos) continue;
        const std::string parent = relativeNorm.substr(0, lastSlash);
        size_t start = 0;
        while (start <= parent.size()) {
            const size_t slash = parent.find('/', start);
            const std::string prefix = slash == std::string::npos
                                           ? parent.substr(start)
                                           : parent.substr(start, slash - start);
            const std::string relDir = parent.substr(0, slash == std::string::npos ? parent.size()
                                                                                   : slash);
            start = slash == std::string::npos ? parent.size() + 1 : slash + 1;
            if (prefix.empty()) continue;
            std::error_code dirEc;
            if (!fs::is_directory(rootPath / fs::path(relDir), dirEc) || dirEc) {
                requiredDirs.insert(relDir);
            }
        }
    }
    std::vector<std::string> dirsToCreate(requiredDirs.begin(), requiredDirs.end());
    std::sort(dirsToCreate.begin(), dirsToCreate.end(),
              [](const std::string& a, const std::string& b) {
                  const auto countA = static_cast<size_t>(std::count(a.begin(), a.end(), '/'));
                  const auto countB = static_cast<size_t>(std::count(b.begin(), b.end(), '/'));
                  if (countA != countB) return countA < countB;
                  return a < b;
              });

    if (!options.createDirectories) {
        if (!rootExists && !items.empty()) {
            return Result<UnitExportApplyResult>::failure(
                "Directory does not exist and createDirectories is disabled: '" +
                plan.layout.root + "'");
        }
        for (const std::string& dir : dirsToCreate) {
            std::error_code dirEc;
            if (!fs::is_directory(rootPath / fs::path(dir), dirEc) || dirEc) {
                return Result<UnitExportApplyResult>::failure(
                    "Directory does not exist and createDirectories is disabled: '" + dir + "'");
            }
        }
    }

    // Read old bytes for all files that will be overwritten and prepare backups.
    std::vector<std::vector<uint8_t>> oldBytesByItem(items.size());
    if (options.backupOverwritten) {
        for (size_t i = 0; i < items.size(); ++i) {
            const WriteItem& item = items[i];
            if (!item.willWrite) continue;
            if (item.needsOverwriteConfirmation) {
                std::string readError;
                if (!readFileBytes(item.abs, oldBytesByItem[i], readError)) {
                    return Result<UnitExportApplyResult>::failure(
                        "Не удалось прочитать существующий файл для резервной копии '" +
                        item.abs.string() + "': " + readError);
                }
            }
        }
    }

    std::vector<std::string> backupFiles;
    if (options.backupOverwritten) {
        bool anyBackup = false;
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].willWrite && items[i].needsOverwriteConfirmation) {
                anyBackup = true;
                break;
            }
        }
        if (anyBackup) {
            const std::string baseTimestamp = utcTimestamp();
            std::string backupStamp = baseTimestamp;
            int suffix = 1;
            std::error_code ec;
            while (fs::exists(rootPath / ".rme_backups" / backupStamp, ec) && !ec) {
                backupStamp = baseTimestamp + "-" + std::to_string(suffix++);
            }
            const fs::path backupRoot = rootPath / ".rme_backups" / backupStamp;
            for (size_t i = 0; i < items.size(); ++i) {
                const WriteItem& item = items[i];
                if (!item.willWrite || !item.needsOverwriteConfirmation) continue;
                std::string relativeNorm;
                std::string pathError;
                if (!normalizeSafeRelative(item.file->relativePath, relativeNorm, pathError)) {
                    return Result<UnitExportApplyResult>::failure(
                        "Некорректный путь резервной копии '" + item.file->relativePath + "'.");
                }
                const fs::path backupAbs = backupRoot / fs::path(relativeNorm);
                const std::vector<uint8_t>& oldBytes = oldBytesByItem[i];
                std::string writeError;
                if (!writeBytesAtomic(backupAbs, oldBytes.data(), oldBytes.size(), writeError)) {
                    return Result<UnitExportApplyResult>::failure(
                        "Не удалось создать резервную копию '" +
                        (".rme_backups/" + backupStamp + "/" + relativeNorm) + "': " + writeError);
                }
                backupFiles.push_back(".rme_backups/" + backupStamp + "/" + relativeNorm);
            }
        }
    }

    // Create target directories before writing files.
    std::vector<std::string> directoriesCreated;
    if (options.createDirectories) {
        if (!rootExists) {
            std::error_code ec;
            fs::create_directories(rootPath, ec);
            if (ec) {
                return Result<UnitExportApplyResult>::failure(
                    "Не удалось создать целевой каталог '" + rootPath.string() + "': " + ec.message());
            }
        }
        for (const std::string& dir : dirsToCreate) {
            const fs::path abs = rootPath / fs::path(dir);
            std::error_code existsEc;
            const bool existed = fs::is_directory(abs, existsEc) && !existsEc;
            std::error_code createEc;
            fs::create_directories(abs, createEc);
            if (createEc) {
                return Result<UnitExportApplyResult>::failure(
                    "Не удалось создать каталог '" + dir + "': " + createEc.message());
            }
            if (!existed) directoriesCreated.push_back(dir);
        }
        std::sort(directoriesCreated.begin(), directoriesCreated.end());
    }

    // Write new/changed files.
    std::vector<std::string> filesWritten;
    for (const WriteItem& item : items) {
        if (!item.willWrite) continue;
        std::string relativeNorm;
        std::string pathError;
        normalizeSafeRelative(item.file->relativePath, relativeNorm, pathError);
        const std::vector<uint8_t>& bytes = item.file->bytes;
        std::string writeError;
        if (!writeBytesAtomic(item.abs, bytes.data(), bytes.size(), writeError)) {
            std::string message = "Не удалось записать файл '" + relativeNorm + "'";
            if (!writeError.empty()) message += ": " + writeError;
            if (!filesWritten.empty()) {
                message += " (уже записаны: " + joinStrings(filesWritten, ", ") + ")";
            } else {
                message += " (ни один файл не записан)";
            }
            return Result<UnitExportApplyResult>::failure(message);
        }
        filesWritten.push_back(relativeNorm);
    }

    UnitExportApplyResult payload;
    payload.filesWritten = filesWritten;
    payload.backupFiles = backupFiles;
    payload.directoriesCreated = directoriesCreated;
    payload.diagnostics = plan.diagnostics;
    appendDiagnosticUnique(
        payload.diagnostics,
        Diagnostic::info("Экспорт завершён: записано файлов " + std::to_string(filesWritten.size()) +
                         ", создано каталогов " + std::to_string(directoriesCreated.size()) +
                         ", резервных копий " + std::to_string(backupFiles.size()) + "."));
    std::vector<Diagnostic> resultDiagnostics = payload.diagnostics;
    return Result<UnitExportApplyResult>::success(std::move(payload), std::move(resultDiagnostics));
}

std::string formatUnitExportPlanPreview(const UnitExportPlan& plan) {
    std::ostringstream out;
    out << "Целевой каталог: " << plan.layout.root << "\n";
    out << "Каталоги: units=" << plan.layout.unitsDir
        << ", scripts=" << plan.layout.scriptsDir
        << ", weapons=" << plan.layout.weaponsDir
        << ", features=" << plan.layout.featuresDir
        << ", objects3d=" << plan.layout.objectsDir
        << ", unittextures=" << plan.layout.texturesDir;
    out << "\n";
    if (!plan.layout.loaderFiles.empty()) {
        out << "Загрузчики игры (не изменяются): "
            << joinStrings(plan.layout.loaderFiles, ", ") << "\n";
    }
    if (!plan.directoriesToCreate.empty()) {
        out << "Будут созданы каталоги: "
            << joinStrings(plan.directoriesToCreate, ", ") << "\n";
    }
    if (plan.needsOverwriteConfirmation) {
        out << "Требуется подтверждение перезаписи существующих файлов.\n";
    }
    out << "Файлы (" << plan.files.size() << "):\n";
    for (const PlannedGameFile& file : plan.files) {
        const char* status = !file.exists ? "new" : (file.changed ? "changed" : "unchanged");
        out << "  [" << status << "] " << file.relativePath << " (" << file.bytes.size()
            << " байт, " << file.source;
        if (file.source == "script") {
            out << ", " << scriptFileKindKey(file.kind);
        }
        out << ")";
        if (file.overwrittenByMerge) out << " [merged]";
        out << "\n";
    }
    for (const PlannedGameFile& file : plan.files) {
        if (!file.changed) continue;
        if (file.text) {
            out << "\n=== " << file.relativePath << " ===\n";
            const std::string diff = formatUnifiedDiff("a/" + file.relativePath,
                                                       "b/" + file.relativePath, file.oldText,
                                                       file.newText);
            // Cap very large diffs to keep the preview readable.
            constexpr size_t kMaxDiffLines = 2000;
            size_t lines = 0;
            size_t start = 0;
            bool truncated = false;
            while (start <= diff.size()) {
                const size_t nl = diff.find('\n', start);
                const std::string line = nl == std::string::npos ? diff.substr(start)
                                                                 : diff.substr(start, nl - start);
                if (lines >= kMaxDiffLines) {
                    truncated = true;
                    break;
                }
                out << line;
                if (nl == std::string::npos) break;
                out << "\n";
                ++lines;
                start = nl + 1;
            }
            if (truncated) {
                out << "\n... diff сокращён (превышен лимит строк) ...\n";
            } else if (!diff.empty() && diff.back() != '\n') {
                out << "\n";
            }
        } else {
            out << "\nБинарный файл " << file.relativePath
                << " изменён (diff недоступен).\n";
        }
    }
    if (!plan.diagnostics.empty()) {
        out << "\nДиагностика:\n";
        for (const Diagnostic& diagnostic : plan.diagnostics) {
            const char* severity = diagnostic.severity == Severity::Error
                                       ? "error"
                                       : (diagnostic.severity == Severity::Warning ? "warning"
                                                                                   : "info");
            out << "  [" << severity << "] " << diagnostic.message << "\n";
        }
    }
    return out.str();
}

} // namespace rme
