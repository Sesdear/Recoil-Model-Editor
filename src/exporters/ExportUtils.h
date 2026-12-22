#pragma once

#include "core/Model.h"

#include <cctype>
#include <string>
#include <string_view>
#include <vector>

namespace rme::export_detail {

inline std::string trimCopy(std::string_view text) {
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    return std::string(text.substr(begin, end - begin));
}

inline std::string asciiLower(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (unsigned char c : text) {
        if (c >= 'A' && c <= 'Z') {
            out.push_back(static_cast<char>(c - 'A' + 'a'));
        } else {
            out.push_back(static_cast<char>(c));
        }
    }
    return out;
}

inline bool startsWithIgnoreCase(std::string_view text, std::string_view prefix) {
    if (text.size() < prefix.size()) return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        const unsigned char a = static_cast<unsigned char>(text[i]);
        const unsigned char b = static_cast<unsigned char>(prefix[i]);
        const unsigned char la = (a >= 'A' && a <= 'Z') ? static_cast<unsigned char>(a - 'A' + 'a') : a;
        const unsigned char lb = (b >= 'A' && b <= 'Z') ? static_cast<unsigned char>(b - 'A' + 'a') : b;
        if (la != lb) return false;
    }
    return true;
}

inline bool endsWithIgnoreCase(std::string_view text, std::string_view suffix) {
    if (text.size() < suffix.size()) return false;
    return startsWithIgnoreCase(text.substr(text.size() - suffix.size()), suffix);
}

inline std::string stripLuaSuffix(std::string text) {
    if (endsWithIgnoreCase(text, ".lua")) text.resize(text.size() - 4);
    return text;
}

/// Lower-case Lua/path identifier: [a-z0-9_], separators collapsed to one '_'.
inline std::string sanitizeIdentifier(std::string_view raw, std::string_view fallback = "unit") {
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
    if (out.empty()) out.assign(fallback);
    return out;
}

/// Safe single file name (keeps case, letters, digits, '.', '_', '-'). Path
/// separators and other unsafe bytes are folded into '_'; leading dots are
/// removed so the result cannot be "." or "..".
inline std::string sanitizeBaseFileName(std::string_view raw, std::string_view fallback) {
    std::string out;
    out.reserve(raw.size());
    bool lastReplaced = false;
    for (unsigned char c : raw) {
        const bool allowed = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                             (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (allowed) {
            out.push_back(static_cast<char>(c));
            lastReplaced = false;
        } else if (!out.empty() && !lastReplaced) {
            out.push_back('_');
            lastReplaced = true;
        }
    }
    size_t begin = 0;
    while (begin < out.size() && (out[begin] == '.' || out[begin] == '_')) ++begin;
    out.erase(0, begin);
    while (!out.empty() && (out.back() == '_' || out.back() == '.')) out.pop_back();
    if (out.empty() || out == "." || out == "..") out.assign(fallback);
    return out;
}

/// Appends ".s3o" when the final path component has no extension. Existing
/// extensions (including non-.s3o ones supplied explicitly) are preserved.
inline std::string ensureS3oExtension(std::string name) {
    if (name.empty() || endsWithIgnoreCase(name, ".s3o")) return name;
    const size_t slash = name.find_last_of("/\\");
    const std::string_view base = slash == std::string::npos
                                      ? std::string_view(name)
                                      : std::string_view(name).substr(slash + 1);
    if (base.find('.') == std::string_view::npos) name += ".s3o";
    return name;
}

/// Human-readable title derived from a name: underscores/whitespace become
/// single spaces and the first letter of each word is capitalized.
inline std::string prettifyDisplayName(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    bool pendingSpace = false;
    bool newWord = true;
    for (unsigned char c : raw) {
        const bool separator = std::isspace(c) || c == '_' || c < 0x20 || c == 0x7F;
        if (separator) {
            if (!out.empty()) pendingSpace = true;
            continue;
        }
        if (pendingSpace) {
            out.push_back(' ');
            pendingSpace = false;
            newWord = true;
        }
        char ch = static_cast<char>(c);
        if (newWord && ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
        out.push_back(ch);
        newWord = false;
    }
    return out;
}

/// Normalizes a script reference to a path relative to scripts/ ending in
/// ".lua". Accepts "unit", "unit.lua", "scripts/unit.lua" and safe subpaths
/// such as "custom/unit.lua"; path traversal is collapsed to a safe name.
inline std::string normalizeScriptValue(std::string_view raw, std::string_view fallbackStem) {
    std::string text = trimCopy(raw);
    for (char& c : text) {
        if (c == '\\') c = '/';
    }
    if (startsWithIgnoreCase(text, "scripts/")) text.erase(0, 8);
    while (!text.empty() && text.front() == '/') text.erase(text.begin());
    text = stripLuaSuffix(std::move(text));

    std::vector<std::string> parts;
    bool bad = false;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t slash = text.find('/', start);
        const std::string comp = slash == std::string::npos ? text.substr(start)
                                                            : text.substr(start, slash - start);
        start = slash == std::string::npos ? text.size() + 1 : slash + 1;
        if (comp.empty() || comp == ".") continue;
        if (comp == "..") {
            bad = true;
            break;
        }
        std::string safe = sanitizeIdentifier(comp, "");
        if (safe.empty()) {
            bad = true;
            break;
        }
        parts.push_back(std::move(safe));
    }

    std::string result;
    if (bad || parts.empty()) {
        result = sanitizeIdentifier(fallbackStem, "unit");
    } else {
        for (size_t i = 0; i < parts.size(); ++i) {
            if (i > 0) result.push_back('/');
            result += parts[i];
        }
    }
    result += ".lua";
    return result;
}

struct ExportIdentity {
    std::string unitName;       // sanitized lower-case identifier
    std::string scriptBaseName; // sanitized single file stem without .lua
    std::string scriptLuaPath;  // UnitDef `script` value: relative to scripts/, ends in .lua
    std::string objectName;     // UnitDef `objectname` value (base .s3o filename in packages)
    std::string humanName;
    std::string side;
};

inline ExportIdentity resolveExportIdentity(const Model& model, bool baseObjectName) {
    ExportIdentity id;
    const ExportSettings& settings = model.exportSettings;

    std::string rawUnit = trimCopy(settings.unitName);
    if (rawUnit.empty()) rawUnit = trimCopy(model.name);
    if (rawUnit.empty()) rawUnit = "unit";
    id.unitName = sanitizeIdentifier(rawUnit, "unit");

    std::string rawScript = trimCopy(settings.scriptName);
    if (rawScript.empty()) rawScript = id.unitName;
    id.scriptLuaPath = normalizeScriptValue(rawScript, id.unitName);
    std::string scriptBaseRaw = stripLuaSuffix(rawScript);
    if (startsWithIgnoreCase(scriptBaseRaw, "scripts/")) scriptBaseRaw.erase(0, 8);
    id.scriptBaseName = sanitizeIdentifier(scriptBaseRaw, id.unitName);

    const std::string rawObject = trimCopy(settings.objectName);
    const std::string defaultObject = id.unitName + ".s3o";
    if (rawObject.empty()) {
        id.objectName = defaultObject;
    } else if (baseObjectName) {
        id.objectName = ensureS3oExtension(sanitizeBaseFileName(rawObject, defaultObject));
    } else {
        id.objectName = ensureS3oExtension(rawObject);
    }

    std::string display = trimCopy(model.name);
    if (display.empty() || (display == "unit" && id.unitName != "unit")) {
        display = trimCopy(settings.unitName);
        if (display.empty()) display = id.unitName;
    }
    id.humanName = prettifyDisplayName(display);
    if (id.humanName.empty()) id.humanName = id.unitName;

    id.side = trimCopy(settings.side);
    if (id.side.empty()) id.side = "ARM";
    return id;
}

} // namespace rme::export_detail
