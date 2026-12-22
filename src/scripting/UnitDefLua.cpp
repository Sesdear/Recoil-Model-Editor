#include "scripting/UnitDefLua.h"

#include "exporters/ExportUtils.h"
#include "exporters/LuaExport.h"
#include "scripting/LuaSyntax.h"
#include "scripting/ScriptProtection.h"
#include "scripting/UnitModes.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rme {
namespace {

using export_detail::asciiLower;
using export_detail::ensureS3oExtension;
using export_detail::normalizeScriptValue;
using export_detail::trimCopy;

// ---------------------------------------------------------------------------
// Lua lexer (static analysis only; never executes code)
// ---------------------------------------------------------------------------

enum class LuaTokKind { Identifier, Keyword, Number, String, Symbol };

struct LuaTok {
    LuaTokKind kind = LuaTokKind::Symbol;
    std::string text;
    size_t begin = 0;
    size_t end = 0;
    int line = 1;
};

bool isIdentStart(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

bool isIdentChar(unsigned char c) {
    return isIdentStart(c) || (c >= '0' && c <= '9');
}

bool isDigitChar(char c) {
    return c >= '0' && c <= '9';
}

bool isLuaKeyword(const std::string& text) {
    static const char* const kKeywords[] = {
        "and", "break", "do", "else", "elseif", "end", "false", "for", "function",
        "goto", "if", "in", "local", "nil", "not", "or", "repeat", "return",
        "then", "true", "until", "while",
    };
    for (const char* keyword : kKeywords) {
        if (text == keyword) return true;
    }
    return false;
}

size_t countNewlines(const std::string& text, size_t begin, size_t end) {
    size_t count = 0;
    for (size_t i = begin; i < end && i < text.size(); ++i) {
        if (text[i] == '\n') ++count;
    }
    return count;
}

bool longBracketLevelAt(const std::string& src, size_t pos, size_t& level) {
    if (pos >= src.size() || src[pos] != '[') return false;
    size_t i = pos + 1;
    size_t eq = 0;
    while (i < src.size() && src[i] == '=') {
        ++eq;
        ++i;
    }
    if (i < src.size() && src[i] == '[') {
        level = eq;
        return true;
    }
    return false;
}

bool findLongBracketEnd(const std::string& src, size_t contentStart, size_t level, size_t& endPos) {
    for (size_t i = contentStart; i < src.size(); ++i) {
        if (src[i] != ']') continue;
        size_t j = i + 1;
        size_t eq = 0;
        while (j < src.size() && src[j] == '=' && eq < level) {
            ++eq;
            ++j;
        }
        if (eq == level && j < src.size() && src[j] == ']') {
            endPos = j + 1;
            return true;
        }
    }
    return false;
}

bool lexLua(const std::string& src, std::vector<LuaTok>& tokens, std::string& error) {
    tokens.clear();
    size_t i = 0;
    int line = 1;
    while (i < src.size()) {
        const char c = src[i];
        if (c == '\n') {
            ++line;
            ++i;
            continue;
        }
        if (c == '\r' || c == ' ' || c == '\t' || c == '\f' || c == '\v') {
            ++i;
            continue;
        }

        if (c == '-' && i + 1 < src.size() && src[i + 1] == '-') {
            size_t level = 0;
            if (longBracketLevelAt(src, i + 2, level)) {
                const size_t contentStart = i + 2 + level + 2;
                size_t endPos = 0;
                if (!findLongBracketEnd(src, contentStart, level, endPos)) {
                    error = "unterminated long comment at line " + std::to_string(line);
                    return false;
                }
                line += static_cast<int>(countNewlines(src, i, endPos));
                i = endPos;
            } else {
                while (i < src.size() && src[i] != '\n') ++i;
            }
            continue;
        }

        size_t longLevel = 0;
        if (longBracketLevelAt(src, i, longLevel)) {
            const size_t contentStart = i + longLevel + 2;
            size_t endPos = 0;
            if (!findLongBracketEnd(src, contentStart, longLevel, endPos)) {
                error = "unterminated long string at line " + std::to_string(line);
                return false;
            }
            LuaTok tok;
            tok.kind = LuaTokKind::String;
            tok.begin = i;
            tok.end = endPos;
            tok.line = line;
            tok.text = src.substr(i, endPos - i);
            line += static_cast<int>(countNewlines(src, i, endPos));
            tokens.push_back(std::move(tok));
            i = endPos;
            continue;
        }

        if (c == '"' || c == '\'') {
            const size_t start = i;
            const int startLine = line;
            const char quote = c;
            ++i;
            bool closed = false;
            while (i < src.size()) {
                const char ch = src[i];
                if (ch == quote) {
                    ++i;
                    closed = true;
                    break;
                }
                if (ch == '\\') {
                    ++i;
                    if (i >= src.size()) break;
                    if (src[i] == '\r') {
                        ++i;
                        if (i < src.size() && src[i] == '\n') ++i;
                        ++line;
                    } else if (src[i] == '\n') {
                        ++i;
                        ++line;
                    } else {
                        ++i;
                    }
                    continue;
                }
                if (ch == '\n' || ch == '\r') {
                    error = "unfinished string at line " + std::to_string(startLine);
                    return false;
                }
                ++i;
            }
            if (!closed) {
                error = "unfinished string at line " + std::to_string(startLine);
                return false;
            }
            LuaTok tok;
            tok.kind = LuaTokKind::String;
            tok.begin = start;
            tok.end = i;
            tok.line = startLine;
            tok.text = src.substr(start, i - start);
            tokens.push_back(std::move(tok));
            continue;
        }

        if (isDigitChar(c) || (c == '.' && i + 1 < src.size() && isDigitChar(src[i + 1]))) {
            const size_t start = i;
            const int startLine = line;
            if (c == '0' && i + 1 < src.size() && (src[i + 1] == 'x' || src[i + 1] == 'X')) {
                i += 2;
                while (i < src.size() &&
                       (std::isxdigit(static_cast<unsigned char>(src[i])) || src[i] == '.')) {
                    ++i;
                }
                if (i < src.size() && (src[i] == 'p' || src[i] == 'P')) {
                    ++i;
                    if (i < src.size() && (src[i] == '+' || src[i] == '-')) ++i;
                    while (i < src.size() && isDigitChar(src[i])) ++i;
                }
            } else {
                while (i < src.size() && isDigitChar(src[i])) ++i;
                if (i < src.size() && src[i] == '.') {
                    ++i;
                    while (i < src.size() && isDigitChar(src[i])) ++i;
                }
                if (i < src.size() && (src[i] == 'e' || src[i] == 'E')) {
                    ++i;
                    if (i < src.size() && (src[i] == '+' || src[i] == '-')) ++i;
                    while (i < src.size() && isDigitChar(src[i])) ++i;
                }
            }
            LuaTok tok;
            tok.kind = LuaTokKind::Number;
            tok.begin = start;
            tok.end = i;
            tok.line = startLine;
            tok.text = src.substr(start, i - start);
            tokens.push_back(std::move(tok));
            continue;
        }

        if (isIdentStart(static_cast<unsigned char>(c))) {
            const size_t start = i;
            const int startLine = line;
            ++i;
            while (i < src.size() && isIdentChar(static_cast<unsigned char>(src[i]))) ++i;
            LuaTok tok;
            tok.begin = start;
            tok.end = i;
            tok.line = startLine;
            tok.text = src.substr(start, i - start);
            tok.kind = isLuaKeyword(tok.text) ? LuaTokKind::Keyword : LuaTokKind::Identifier;
            tokens.push_back(std::move(tok));
            continue;
        }

        static const char* const kMultiSymbols[] = {
            "...", "..", "==", "~=", "<=", ">=", "//", "::", "<<", ">>",
        };
        bool matched = false;
        for (const char* sym : kMultiSymbols) {
            const std::string_view view(sym);
            if (src.compare(i, view.size(), view) == 0) {
                LuaTok tok;
                tok.kind = LuaTokKind::Symbol;
                tok.begin = i;
                tok.end = i + view.size();
                tok.line = line;
                tok.text = std::string(view);
                tokens.push_back(std::move(tok));
                i += view.size();
                matched = true;
                break;
            }
        }
        if (matched) continue;

        static const std::string_view kSingleSymbols = "+-*/%^#&~|<>=(){}[];:,.?";
        if (kSingleSymbols.find(c) != std::string_view::npos) {
            LuaTok tok;
            tok.kind = LuaTokKind::Symbol;
            tok.begin = i;
            tok.end = i + 1;
            tok.line = line;
            tok.text = std::string(1, c);
            tokens.push_back(std::move(tok));
            ++i;
            continue;
        }

        error = std::string("unexpected character '") + c + "' at line " + std::to_string(line);
        return false;
    }
    return true;
}

bool validateLuaStructure(const std::vector<LuaTok>& tokens, std::string& error) {
    std::vector<std::string> bracketStack;
    std::vector<std::string> blockStack;
    for (const LuaTok& tok : tokens) {
        if (tok.kind == LuaTokKind::Symbol) {
            if (tok.text == "(" || tok.text == "[" || tok.text == "{") {
                bracketStack.push_back(tok.text);
            } else if (tok.text == ")" || tok.text == "]" || tok.text == "}") {
                const char expectedOpen = tok.text == ")" ? '(' : tok.text == "]" ? '[' : '{';
                if (bracketStack.empty() || bracketStack.back()[0] != expectedOpen) {
                    error = "unbalanced '" + tok.text + "' at line " + std::to_string(tok.line);
                    return false;
                }
                bracketStack.pop_back();
            }
        } else if (tok.kind == LuaTokKind::Keyword) {
            if (tok.text == "function" || tok.text == "if" || tok.text == "do" ||
                tok.text == "repeat") {
                blockStack.push_back(tok.text);
            } else if (tok.text == "end" || tok.text == "until") {
                const bool isUntil = tok.text == "until";
                if (blockStack.empty()) {
                    error = "unexpected '" + tok.text + "' at line " + std::to_string(tok.line);
                    return false;
                }
                const std::string opener = blockStack.back();
                const bool valid = isUntil ? (opener == "repeat")
                                           : (opener == "function" || opener == "if" ||
                                              opener == "do");
                if (!valid) {
                    error = "unexpected '" + tok.text + "' at line " + std::to_string(tok.line);
                    return false;
                }
                blockStack.pop_back();
            }
        }
    }
    if (!bracketStack.empty()) {
        error = "unclosed '" + bracketStack.back() + "'";
        return false;
    }
    if (!blockStack.empty()) {
        error = "unclosed '" + blockStack.back() + "' block";
        return false;
    }
    return true;
}

int findMatchingToken(const std::vector<LuaTok>& tokens, int openIndex, const char* openSym,
                      const char* closeSym) {
    int depth = 0;
    for (int i = openIndex; i < static_cast<int>(tokens.size()); ++i) {
        if (tokens[static_cast<size_t>(i)].kind != LuaTokKind::Symbol) continue;
        if (tokens[static_cast<size_t>(i)].text == openSym) {
            ++depth;
        } else if (tokens[static_cast<size_t>(i)].text == closeSym) {
            --depth;
            if (depth == 0) return i;
        }
    }
    return -1;
}

bool decodeLuaString(const std::string& raw, std::string& out) {
    out.clear();
    if (raw.size() >= 2 && raw[0] == '[') {
        size_t level = 0;
        size_t p = 1;
        while (p < raw.size() && raw[p] == '=') {
            ++level;
            ++p;
        }
        if (p >= raw.size() || raw[p] != '[') return false;
        const size_t contentStart = p + 1;
        size_t closeStart = raw.size();
        for (size_t i = contentStart; i < raw.size(); ++i) {
            if (raw[i] != ']') continue;
            size_t j = i + 1;
            size_t eq = 0;
            while (j < raw.size() && raw[j] == '=' && eq < level) {
                ++eq;
                ++j;
            }
            if (eq == level && j < raw.size() && raw[j] == ']') {
                closeStart = i;
                break;
            }
        }
        if (closeStart == raw.size()) return false;
        size_t start = contentStart;
        if (start < closeStart && raw[start] == '\n') {
            ++start;
        } else if (start + 1 < closeStart && raw[start] == '\r' && raw[start + 1] == '\n') {
            start += 2;
        }
        out = raw.substr(start, closeStart - start);
        return true;
    }

    if (raw.size() < 2 || (raw.front() != '"' && raw.front() != '\'')) return false;
    const char quote = raw.front();
    if (raw.back() != quote) return false;
    size_t p = 1;
    const size_t end = raw.size() - 1;
    while (p < end) {
        const char c = raw[p++];
        if (c != '\\') {
            out.push_back(c);
            continue;
        }
        if (p >= end) return false;
        const char esc = raw[p++];
        switch (esc) {
            case 'a': out.push_back('\a'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'v': out.push_back('\v'); break;
            case '\\': out.push_back('\\'); break;
            case '"': out.push_back('"'); break;
            case '\'': out.push_back('\''); break;
            case '\n': out.push_back('\n'); break;
            case '\r':
                if (p < end && raw[p] == '\n') ++p;
                out.push_back('\n');
                break;
            case 'z':
                while (p < end && std::isspace(static_cast<unsigned char>(raw[p]))) ++p;
                break;
            case 'x':
            case 'X': {
                if (p + 1 >= end) return false;
                const auto hexVal = [](char h) -> int {
                    if (h >= '0' && h <= '9') return h - '0';
                    if (h >= 'a' && h <= 'f') return h - 'a' + 10;
                    if (h >= 'A' && h <= 'F') return h - 'A' + 10;
                    return -1;
                };
                const int hi = hexVal(raw[p]);
                const int lo = hexVal(raw[p + 1]);
                if (hi < 0 || lo < 0) return false;
                out.push_back(static_cast<char>(hi * 16 + lo));
                p += 2;
                break;
            }
            case 'u': {
                if (p >= end || raw[p] != '{') return false;
                ++p;
                uint32_t code = 0;
                int digits = 0;
                while (p < end && raw[p] != '}') {
                    const char h = raw[p++];
                    int v = -1;
                    if (h >= '0' && h <= '9') v = h - '0';
                    else if (h >= 'a' && h <= 'f') v = h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') v = h - 'A' + 10;
                    if (v < 0) return false;
                    code = code * 16 + static_cast<uint32_t>(v);
                    ++digits;
                    if (code > 0x10FFFFu) return false;
                }
                if (p >= end || raw[p] != '}' || digits == 0) return false;
                ++p;
                if (code <= 0x7Fu) {
                    out.push_back(static_cast<char>(code));
                } else if (code <= 0x7FFu) {
                    out.push_back(static_cast<char>(0xC0u | (code >> 6)));
                    out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
                } else if (code <= 0xFFFFu) {
                    out.push_back(static_cast<char>(0xE0u | (code >> 12)));
                    out.push_back(static_cast<char>(0x80u | ((code >> 6) & 0x3Fu)));
                    out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
                } else {
                    out.push_back(static_cast<char>(0xF0u | (code >> 18)));
                    out.push_back(static_cast<char>(0x80u | ((code >> 12) & 0x3Fu)));
                    out.push_back(static_cast<char>(0x80u | ((code >> 6) & 0x3Fu)));
                    out.push_back(static_cast<char>(0x80u | (code & 0x3Fu)));
                }
                break;
            }
            default:
                if (esc >= '0' && esc <= '9') {
                    int value = esc - '0';
                    int digits = 1;
                    while (digits < 3 && p < end && raw[p] >= '0' && raw[p] <= '9') {
                        value = value * 10 + (raw[p] - '0');
                        ++p;
                        ++digits;
                    }
                    if (value > 255) return false;
                    out.push_back(static_cast<char>(value));
                } else {
                    out.push_back(esc);
                }
                break;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Managed UnitDef field mapping
// ---------------------------------------------------------------------------

enum class FieldKind { String, Float, Int, Bool };

enum class UnitField {
    InternalName,
    DisplayName,
    Description,
    ModelName,
    ScriptName,
    Icon,
    Category,
    Health,
    MetalCost,
    EnergyCost,
    BuildTime,
    FootprintX,
    FootprintZ,
    SightDistance,
    CanMove,
    MovementClass,
    Speed,
    RSpeed,
    MaxAcc,
    MaxDec,
    TurnRate,
    TurnInPlace,
    CanAttack,
    CanGuard,
    CanPatrol,
    Builder,
    Reclaimable,
    Repairable,
};

struct FieldSpec {
    UnitField field;
    FieldKind kind;
    const char* canonicalKey;
    const char* lookupKey; // lower-case, matched case-insensitively
};

const std::vector<FieldSpec>& fieldSpecs() {
    static const std::vector<FieldSpec> specs = {
        {UnitField::InternalName, FieldKind::String, "name", "name"},
        {UnitField::DisplayName, FieldKind::String, "humanName", "humanname"},
        {UnitField::Description, FieldKind::String, "description", "description"},
        {UnitField::ModelName, FieldKind::String, "objectname", "objectname"},
        {UnitField::ScriptName, FieldKind::String, "script", "script"},
        {UnitField::Icon, FieldKind::String, "buildPic", "buildpic"},
        {UnitField::Category, FieldKind::String, "category", "category"},
        {UnitField::Health, FieldKind::Float, "health", "health"},
        {UnitField::MetalCost, FieldKind::Float, "metalCost", "metalcost"},
        {UnitField::EnergyCost, FieldKind::Float, "energyCost", "energycost"},
        {UnitField::BuildTime, FieldKind::Float, "buildTime", "buildtime"},
        {UnitField::FootprintX, FieldKind::Int, "footprintX", "footprintx"},
        {UnitField::FootprintZ, FieldKind::Int, "footprintZ", "footprintz"},
        {UnitField::SightDistance, FieldKind::Float, "sightDistance", "sightdistance"},
        {UnitField::CanMove, FieldKind::Bool, "canMove", "canmove"},
        {UnitField::MovementClass, FieldKind::String, "movementClass", "movementclass"},
        {UnitField::Speed, FieldKind::Float, "speed", "speed"},
        {UnitField::RSpeed, FieldKind::Float, "rSpeed", "rspeed"},
        {UnitField::MaxAcc, FieldKind::Float, "maxAcc", "maxacc"},
        {UnitField::MaxDec, FieldKind::Float, "maxDec", "maxdec"},
        {UnitField::TurnRate, FieldKind::Float, "turnRate", "turnrate"},
        {UnitField::TurnInPlace, FieldKind::Bool, "turnInPlace", "turninplace"},
        {UnitField::CanAttack, FieldKind::Bool, "canAttack", "canattack"},
        {UnitField::CanGuard, FieldKind::Bool, "canGuard", "canguard"},
        {UnitField::CanPatrol, FieldKind::Bool, "canPatrol", "canpatrol"},
        {UnitField::Builder, FieldKind::Bool, "builder", "builder"},
        {UnitField::Reclaimable, FieldKind::Bool, "reclaimable", "reclaimable"},
        {UnitField::Repairable, FieldKind::Bool, "repairable", "repairable"},
    };
    return specs;
}

const FieldSpec* findFieldSpec(const std::string& key) {
    const std::string lower = asciiLower(key);
    for (const FieldSpec& spec : fieldSpecs()) {
        if (lower == spec.lookupKey) return &spec;
    }
    return nullptr;
}

void applyParsedString(UnitConfig& config, UnitField field, const std::string& value) {
    switch (field) {
        case UnitField::InternalName: config.internalName = value; break;
        case UnitField::DisplayName: config.displayName = value; break;
        case UnitField::Description: config.description = value; break;
        case UnitField::ModelName: config.modelName = value; break;
        case UnitField::ScriptName: config.scriptName = value; break;
        case UnitField::Icon: config.icon = value; break;
        case UnitField::Category: config.category = value; break;
        case UnitField::MovementClass: config.movementClass = value; break;
        default: break;
    }
}

void applyParsedNumber(UnitConfig& config, UnitField field, double value) {
    const float f = static_cast<float>(value);
    switch (field) {
        case UnitField::Health: config.health = f; break;
        case UnitField::MetalCost: config.metalCost = f; break;
        case UnitField::EnergyCost: config.energyCost = f; break;
        case UnitField::BuildTime: config.buildTime = f; break;
        case UnitField::SightDistance: config.sightDistance = f; break;
        case UnitField::Speed: config.speed = f; break;
        case UnitField::RSpeed: config.rSpeed = f; break;
        case UnitField::MaxAcc: config.maxAcc = f; break;
        case UnitField::MaxDec: config.maxDec = f; break;
        case UnitField::TurnRate: config.turnRate = f; break;
        case UnitField::FootprintX:
            config.footprintX = static_cast<int>(std::llround(value));
            break;
        case UnitField::FootprintZ:
            config.footprintZ = static_cast<int>(std::llround(value));
            break;
        default: break;
    }
}

void applyParsedBool(UnitConfig& config, UnitField field, bool value) {
    switch (field) {
        case UnitField::CanMove: config.canMove = value; break;
        case UnitField::TurnInPlace: config.turnInPlace = value; break;
        case UnitField::CanAttack: config.canAttack = value; break;
        case UnitField::CanGuard: config.canGuard = value; break;
        case UnitField::CanPatrol: config.canPatrol = value; break;
        case UnitField::Builder: config.builder = value; break;
        case UnitField::Reclaimable: config.reclaimable = value; break;
        case UnitField::Repairable: config.repairable = value; break;
        default: break;
    }
}

std::string formatFieldValue(const FieldSpec& spec, const UnitConfig& config) {
    switch (spec.kind) {
        case FieldKind::String: {
            switch (spec.field) {
                case UnitField::InternalName: return luaQuote(config.internalName);
                case UnitField::DisplayName: return luaQuote(trimCopy(config.displayName));
                case UnitField::Description: return luaQuote(config.description);
                case UnitField::ModelName:
                    return luaQuote(ensureS3oExtension(trimCopy(config.modelName)));
                case UnitField::ScriptName:
                    return luaQuote(normalizeScriptValue(config.scriptName, config.internalName));
                case UnitField::Icon: return luaQuote(trimCopy(config.icon));
                case UnitField::Category: return luaQuote(trimCopy(config.category));
                case UnitField::MovementClass: return luaQuote(trimCopy(config.movementClass));
                default: return luaQuote("");
            }
        }
        case FieldKind::Float: {
            switch (spec.field) {
                case UnitField::Health: return luaNumber(config.health);
                case UnitField::MetalCost: return luaNumber(config.metalCost);
                case UnitField::EnergyCost: return luaNumber(config.energyCost);
                case UnitField::BuildTime: return luaNumber(config.buildTime);
                case UnitField::SightDistance: return luaNumber(config.sightDistance);
                case UnitField::Speed: return luaNumber(config.speed);
                case UnitField::RSpeed: return luaNumber(config.rSpeed);
                case UnitField::MaxAcc: return luaNumber(config.maxAcc);
                case UnitField::MaxDec: return luaNumber(config.maxDec);
                case UnitField::TurnRate: return luaNumber(config.turnRate);
                default: return "0";
            }
        }
        case FieldKind::Int:
            if (spec.field == UnitField::FootprintX) return std::to_string(config.footprintX);
            if (spec.field == UnitField::FootprintZ) return std::to_string(config.footprintZ);
            return "0";
        case FieldKind::Bool: {
            bool value = false;
            switch (spec.field) {
                case UnitField::CanMove: value = config.canMove; break;
                case UnitField::TurnInPlace: value = config.turnInPlace; break;
                case UnitField::CanAttack: value = config.canAttack; break;
                case UnitField::CanGuard: value = config.canGuard; break;
                case UnitField::CanPatrol: value = config.canPatrol; break;
                case UnitField::Builder: value = config.builder; break;
                case UnitField::Reclaimable: value = config.reclaimable; break;
                case UnitField::Repairable: value = config.repairable; break;
                default: break;
            }
            return value ? "true" : "false";
        }
    }
    return "nil";
}

bool unitFieldVisibleForMode(const UnitModeVisibility& visibility, UnitField field) {
    switch (field) {
        case UnitField::MovementClass:
        case UnitField::Speed:
        case UnitField::RSpeed:
        case UnitField::MaxAcc:
        case UnitField::MaxDec:
        case UnitField::TurnRate:
        case UnitField::TurnInPlace:
            return visibility.movementDetails;
        case UnitField::CanAttack: return visibility.canAttack;
        case UnitField::CanGuard: return visibility.canGuard;
        case UnitField::CanPatrol: return visibility.canPatrol;
        case UnitField::Builder: return visibility.builder;
        case UnitField::Reclaimable: return visibility.reclaimable;
        case UnitField::Repairable: return visibility.repairable;
        default:
            return true;
    }
}

// ---------------------------------------------------------------------------
// Table analysis
// ---------------------------------------------------------------------------

struct TableEntry {
    bool named = false;
    bool computedKey = false;
    bool bracketKey = false;
    std::string key;
    int keyFirst = -1;
    int keyLast = -1;
    int first = -1;
    int last = -1;
    int valueFirst = -1;
    int valueLast = -1;
    int separator = -1;
};

bool parseTableEntries(const std::vector<LuaTok>& tokens, int openIdx, int closeIdx,
                       std::vector<TableEntry>& entries, std::string& error) {
    entries.clear();
    if (openIdx < 0 || closeIdx < 0 || closeIdx <= openIdx ||
        openIdx >= static_cast<int>(tokens.size()) || closeIdx >= static_cast<int>(tokens.size())) {
        error = "invalid table range";
        return false;
    }

    auto finalizeEntry = [&](int first, int last, int separator) -> bool {
        if (first > last) return true;
        TableEntry entry;
        entry.first = first;
        entry.last = last;
        entry.separator = separator;

        if (tokens[static_cast<size_t>(first)].kind == LuaTokKind::Identifier &&
            first + 1 <= last &&
            tokens[static_cast<size_t>(first + 1)].kind == LuaTokKind::Symbol &&
            tokens[static_cast<size_t>(first + 1)].text == "=") {
            if (first + 2 > last) {
                error = "missing value for field '" + tokens[static_cast<size_t>(first)].text +
                        "' at line " + std::to_string(tokens[static_cast<size_t>(first)].line);
                return false;
            }
            entry.named = true;
            entry.key = tokens[static_cast<size_t>(first)].text;
            entry.keyFirst = first;
            entry.keyLast = first;
            entry.valueFirst = first + 2;
            entry.valueLast = last;
            entries.push_back(std::move(entry));
            return true;
        }

        if (tokens[static_cast<size_t>(first)].kind == LuaTokKind::Symbol &&
            tokens[static_cast<size_t>(first)].text == "[") {
            int depth = 0;
            int closeBracket = -1;
            for (int k = first; k <= last; ++k) {
                if (tokens[static_cast<size_t>(k)].kind != LuaTokKind::Symbol) continue;
                if (tokens[static_cast<size_t>(k)].text == "[") {
                    ++depth;
                } else if (tokens[static_cast<size_t>(k)].text == "]") {
                    --depth;
                    if (depth == 0) {
                        closeBracket = k;
                        break;
                    }
                }
            }
            if (closeBracket < 0 || closeBracket + 1 > last ||
                tokens[static_cast<size_t>(closeBracket + 1)].kind != LuaTokKind::Symbol ||
                tokens[static_cast<size_t>(closeBracket + 1)].text != "=") {
                error = "invalid computed key at line " +
                        std::to_string(tokens[static_cast<size_t>(first)].line);
                return false;
            }
            if (closeBracket + 2 > last) {
                error = "missing value for computed key at line " +
                        std::to_string(tokens[static_cast<size_t>(first)].line);
                return false;
            }
            entry.computedKey = true;
            entry.bracketKey = true;
            entry.keyFirst = first;
            entry.keyLast = closeBracket;
            entry.valueFirst = closeBracket + 2;
            entry.valueLast = last;
            if (closeBracket == first + 2 &&
                tokens[static_cast<size_t>(first + 1)].kind == LuaTokKind::String) {
                std::string decoded;
                if (decodeLuaString(tokens[static_cast<size_t>(first + 1)].text, decoded)) {
                    entry.key = decoded;
                }
            }
            entries.push_back(std::move(entry));
            return true;
        }

        if (tokens[static_cast<size_t>(first)].kind == LuaTokKind::Symbol &&
            tokens[static_cast<size_t>(first)].text == "=") {
            error = "unexpected '=' at line " + std::to_string(tokens[static_cast<size_t>(first)].line);
            return false;
        }

        // Array-style value entry; preserved as custom content.
        entries.push_back(std::move(entry));
        return true;
    };

    int entryStart = openIdx + 1;
    int depthParen = 0;
    int depthBracket = 0;
    int depthBrace = 0;
    int blockDepth = 0;

    for (int j = openIdx + 1; j < closeIdx; ++j) {
        const LuaTok& tok = tokens[static_cast<size_t>(j)];
        if (tok.kind == LuaTokKind::Symbol) {
            if (tok.text == "(") ++depthParen;
            else if (tok.text == ")") { if (depthParen > 0) --depthParen; }
            else if (tok.text == "[") ++depthBracket;
            else if (tok.text == "]") { if (depthBracket > 0) --depthBracket; }
            else if (tok.text == "{") ++depthBrace;
            else if (tok.text == "}") { if (depthBrace > 0) --depthBrace; }
        } else if (tok.kind == LuaTokKind::Keyword) {
            if (tok.text == "function" || tok.text == "if" || tok.text == "do" ||
                tok.text == "repeat") {
                ++blockDepth;
            } else if (tok.text == "end" || tok.text == "until") {
                if (blockDepth > 0) --blockDepth;
            }
        }

        if (depthParen == 0 && depthBracket == 0 && depthBrace == 0 && blockDepth == 0 &&
            tok.kind == LuaTokKind::Symbol && (tok.text == "," || tok.text == ";")) {
            if (j > entryStart) {
                if (!finalizeEntry(entryStart, j - 1, j)) return false;
            }
            entryStart = j + 1;
        }
    }

    if (entryStart <= closeIdx - 1) {
        if (!finalizeEntry(entryStart, closeIdx - 1, -1)) return false;
    }
    return true;
}

struct MapKeyInfo {
    bool valid = false;
    int keyFirst = -1;
    int keyLast = -1;
    bool bracket = false;
    std::string decoded;
};

MapKeyInfo mapKeyFromEntry(const TableEntry& entry) {
    MapKeyInfo info;
    if (entry.named) {
        info.valid = true;
        info.keyFirst = entry.keyFirst;
        info.keyLast = entry.keyLast;
        info.bracket = false;
        info.decoded = entry.key;
    } else if (entry.computedKey && entry.bracketKey && !entry.key.empty()) {
        info.valid = true;
        info.keyFirst = entry.keyFirst;
        info.keyLast = entry.keyLast;
        info.bracket = true;
        info.decoded = entry.key;
    }
    return info;
}

struct LocalTableDecl {
    std::string name;
    int nameToken = -1;
    int openToken = -1;
    int closeToken = -1;
};

struct ReturnMapKey {
    MapKeyInfo key;
    int valueIdentifierToken = -1;
};

struct TableLocation {
    bool found = false;
    bool localVariable = false;
    bool directReturnTable = false;
    std::string variableName;
    int declNameToken = -1;
    int openToken = -1;
    int closeToken = -1;
    int returnTableOpen = -1;
    int returnTableClose = -1;
    std::vector<ReturnMapKey> mapKeys;
    std::vector<int> allowedReferenceTokens;
};

struct UnitDefAnalysis {
    bool safeToEdit = false;
    std::string reason;
    std::vector<LuaTok> tokens;
    std::vector<TableEntry> entries;
    std::map<UnitField, std::vector<int>> occurrences;
    TableLocation table;
    UnitConfig config;
    std::vector<Diagnostic> diagnostics;
};

bool tableHasManagedField(const std::vector<LuaTok>& tokens, int openToken, int closeToken,
                          bool& parseError, std::string& error) {
    std::vector<TableEntry> entries;
    if (!parseTableEntries(tokens, openToken, closeToken, entries, error)) {
        parseError = true;
        return false;
    }
    for (const TableEntry& entry : entries) {
        if (entry.named && findFieldSpec(entry.key) != nullptr) return true;
        if (entry.computedKey && !entry.key.empty() && findFieldSpec(entry.key) != nullptr) {
            return true;
        }
    }
    return false;
}

bool parseManagedLiteral(const FieldSpec& spec, const std::vector<LuaTok>& tokens,
                         const TableEntry& entry, std::string& stringOut, double& numberOut,
                         bool& boolOut, std::string& error) {
    const int count = entry.valueLast - entry.valueFirst + 1;
    if (count <= 0) {
        error = "missing value";
        return false;
    }
    if (spec.kind == FieldKind::String) {
        if (count != 1 || tokens[static_cast<size_t>(entry.valueFirst)].kind != LuaTokKind::String) {
            error = "expected a string literal";
            return false;
        }
        if (!decodeLuaString(tokens[static_cast<size_t>(entry.valueFirst)].text, stringOut)) {
            error = "invalid string literal";
            return false;
        }
        return true;
    }
    if (spec.kind == FieldKind::Bool) {
        if (count != 1 || tokens[static_cast<size_t>(entry.valueFirst)].kind != LuaTokKind::Keyword) {
            error = "expected true or false";
            return false;
        }
        const std::string& text = tokens[static_cast<size_t>(entry.valueFirst)].text;
        if (text == "true") {
            boolOut = true;
            return true;
        }
        if (text == "false") {
            boolOut = false;
            return true;
        }
        error = "expected true or false";
        return false;
    }

    std::string numberText;
    if (count == 1 && tokens[static_cast<size_t>(entry.valueFirst)].kind == LuaTokKind::Number) {
        numberText = tokens[static_cast<size_t>(entry.valueFirst)].text;
    } else if (count == 2 &&
               tokens[static_cast<size_t>(entry.valueFirst)].kind == LuaTokKind::Symbol &&
               (tokens[static_cast<size_t>(entry.valueFirst)].text == "-" ||
                tokens[static_cast<size_t>(entry.valueFirst)].text == "+") &&
               tokens[static_cast<size_t>(entry.valueFirst + 1)].kind == LuaTokKind::Number) {
        numberText = tokens[static_cast<size_t>(entry.valueFirst)].text +
                     tokens[static_cast<size_t>(entry.valueFirst + 1)].text;
    } else {
        error = "expected a numeric literal";
        return false;
    }

    errno = 0;
    char* end = nullptr;
    const double value = std::strtod(numberText.c_str(), &end);
    if (end == numberText.c_str() || *end != '\0' || errno == ERANGE || !std::isfinite(value)) {
        error = "invalid numeric literal";
        return false;
    }
    if (spec.kind == FieldKind::Int &&
        (value < static_cast<double>(std::numeric_limits<int>::min()) ||
         value > static_cast<double>(std::numeric_limits<int>::max()))) {
        error = "integer value is out of range";
        return false;
    }
    numberOut = value;
    return true;
}

void failAnalysis(UnitDefAnalysis& analysis, const std::string& reason) {
    analysis.safeToEdit = false;
    if (analysis.reason.empty()) analysis.reason = reason;
}

UnitDefAnalysis analyzeUnitDefSource(const std::string& code, const Model& model) {
    UnitDefAnalysis analysis;
    analysis.config = effectiveUnitConfig(model);

    const LuaSyntaxResult syntax = parseLuaSyntax(code);
    if (!syntax.ok) {
        std::string message = "Lua syntax error";
        if (!syntax.errors.empty()) {
            const LuaSyntaxError& first = syntax.errors.front();
            message += " at line " + std::to_string(first.line) + ", column " +
                       std::to_string(first.column) + ": " + first.message;
        }
        failAnalysis(analysis, message);
        analysis.diagnostics.push_back(Diagnostic::warning(analysis.reason));
        return analysis;
    }

    std::string lexError;
    if (!lexLua(code, analysis.tokens, lexError)) {
        failAnalysis(analysis, "Lua syntax error: " + lexError);
        analysis.diagnostics.push_back(Diagnostic::warning(analysis.reason));
        return analysis;
    }
    if (!validateLuaStructure(analysis.tokens, lexError)) {
        failAnalysis(analysis, "Lua syntax error: " + lexError);
        analysis.diagnostics.push_back(Diagnostic::warning(analysis.reason));
        return analysis;
    }

    const std::vector<LuaTok>& tokens = analysis.tokens;
    const int tokenCount = static_cast<int>(tokens.size());

    std::vector<LocalTableDecl> locals;
    std::vector<int> topLevelReturns;
    int depthParen = 0;
    int depthBracket = 0;
    int depthBrace = 0;
    int blockDepth = 0;

    for (int i = 0; i < tokenCount; ++i) {
        const LuaTok& tok = tokens[static_cast<size_t>(i)];
        const bool topLevel = depthParen == 0 && depthBracket == 0 && depthBrace == 0 &&
                              blockDepth == 0;

        if (topLevel && tok.kind == LuaTokKind::Keyword && tok.text == "local" &&
            i + 3 < tokenCount &&
            tokens[static_cast<size_t>(i + 1)].kind == LuaTokKind::Identifier &&
            tokens[static_cast<size_t>(i + 2)].kind == LuaTokKind::Symbol &&
            tokens[static_cast<size_t>(i + 2)].text == "=" &&
            tokens[static_cast<size_t>(i + 3)].kind == LuaTokKind::Symbol &&
            tokens[static_cast<size_t>(i + 3)].text == "{") {
            const int close = findMatchingToken(tokens, i + 3, "{", "}");
            if (close < 0) {
                failAnalysis(analysis, "Lua syntax error: unclosed table at line " +
                                           std::to_string(tokens[static_cast<size_t>(i + 3)].line));
                analysis.diagnostics.push_back(Diagnostic::warning(analysis.reason));
                return analysis;
            }
            LocalTableDecl decl;
            decl.name = tokens[static_cast<size_t>(i + 1)].text;
            decl.nameToken = i + 1;
            decl.openToken = i + 3;
            decl.closeToken = close;
            locals.push_back(std::move(decl));
        }

        if (topLevel && tok.kind == LuaTokKind::Keyword && tok.text == "return") {
            topLevelReturns.push_back(i);
        }

        if (tok.kind == LuaTokKind::Symbol) {
            if (tok.text == "(") ++depthParen;
            else if (tok.text == ")") { if (depthParen > 0) --depthParen; }
            else if (tok.text == "[") ++depthBracket;
            else if (tok.text == "]") { if (depthBracket > 0) --depthBracket; }
            else if (tok.text == "{") ++depthBrace;
            else if (tok.text == "}") { if (depthBrace > 0) --depthBrace; }
        } else if (tok.kind == LuaTokKind::Keyword) {
            if (tok.text == "function" || tok.text == "if" || tok.text == "do" ||
                tok.text == "repeat") {
                ++blockDepth;
            } else if (tok.text == "end" || tok.text == "until") {
                if (blockDepth > 0) --blockDepth;
            }
        }
    }

    if (topLevelReturns.size() > 1) {
        failAnalysis(analysis, "Multiple top-level return statements; cannot determine the UnitDef table.");
        analysis.diagnostics.push_back(Diagnostic::warning(analysis.reason));
        return analysis;
    }

    int preferredLocalIndex = -1;
    int allowedReturnIdentifierToken = -1;
    int returnTableOpen = -1;
    int returnTableClose = -1;
    std::vector<TableEntry> returnEntries;
    bool directReturnHasManaged = false;
    struct ReturnRef {
        int localIndex = -1;
        MapKeyInfo key;
        int valueIdentifierToken = -1;
        int inlineOpen = -1;
        int inlineClose = -1;
    };
    std::vector<ReturnRef> returnRefs;
    std::vector<ReturnRef> inlineRefs;

    if (!topLevelReturns.empty()) {
        const int ret = topLevelReturns.front();
        if (ret + 1 < tokenCount &&
            tokens[static_cast<size_t>(ret + 1)].kind == LuaTokKind::Identifier) {
            for (size_t li = 0; li < locals.size(); ++li) {
                if (locals[li].name == tokens[static_cast<size_t>(ret + 1)].text) {
                    preferredLocalIndex = static_cast<int>(li);
                    allowedReturnIdentifierToken = ret + 1;
                    break;
                }
            }
        } else if (ret + 1 < tokenCount &&
                   tokens[static_cast<size_t>(ret + 1)].kind == LuaTokKind::Symbol &&
                   tokens[static_cast<size_t>(ret + 1)].text == "{") {
            returnTableOpen = ret + 1;
            returnTableClose = findMatchingToken(tokens, returnTableOpen, "{", "}");
            if (returnTableClose < 0) {
                failAnalysis(analysis, "Lua syntax error: unclosed return table.");
                analysis.diagnostics.push_back(Diagnostic::warning(analysis.reason));
                return analysis;
            }
            std::string tableError;
            if (!parseTableEntries(tokens, returnTableOpen, returnTableClose, returnEntries,
                                   tableError)) {
                failAnalysis(analysis, "Lua syntax error: " + tableError);
                analysis.diagnostics.push_back(Diagnostic::warning(analysis.reason));
                return analysis;
            }
            for (const TableEntry& entry : returnEntries) {
                if (entry.named && findFieldSpec(entry.key) != nullptr) {
                    directReturnHasManaged = true;
                }
                if (entry.computedKey && !entry.key.empty() &&
                    findFieldSpec(entry.key) != nullptr) {
                    directReturnHasManaged = true;
                }

                const bool singleIdentifier =
                    entry.valueFirst == entry.valueLast &&
                    entry.valueFirst >= 0 &&
                    tokens[static_cast<size_t>(entry.valueFirst)].kind == LuaTokKind::Identifier;
                if (singleIdentifier) {
                    const std::string& name =
                        tokens[static_cast<size_t>(entry.valueFirst)].text;
                    for (size_t li = 0; li < locals.size(); ++li) {
                        if (locals[li].name == name) {
                            ReturnRef ref;
                            ref.localIndex = static_cast<int>(li);
                            ref.key = mapKeyFromEntry(entry);
                            ref.valueIdentifierToken = entry.valueFirst;
                            returnRefs.push_back(std::move(ref));
                            break;
                        }
                    }
                    continue;
                }

                const bool valueIsTable =
                    entry.valueFirst >= 0 && entry.valueFirst <= entry.valueLast &&
                    tokens[static_cast<size_t>(entry.valueFirst)].kind == LuaTokKind::Symbol &&
                    tokens[static_cast<size_t>(entry.valueFirst)].text == "{" &&
                    findMatchingToken(tokens, entry.valueFirst, "{", "}") == entry.valueLast;
                if (valueIsTable) {
                    bool parseError = false;
                    std::string innerError;
                    const bool hasManaged = tableHasManagedField(
                        tokens, entry.valueFirst, entry.valueLast, parseError, innerError);
                    if (parseError) {
                        failAnalysis(analysis, "Lua syntax error: " + innerError);
                        analysis.diagnostics.push_back(Diagnostic::warning(analysis.reason));
                        return analysis;
                    }
                    if (hasManaged) {
                        ReturnRef ref;
                        ref.localIndex = -1;
                        ref.key = mapKeyFromEntry(entry);
                        ref.inlineOpen = entry.valueFirst;
                        ref.inlineClose = entry.valueLast;
                        inlineRefs.push_back(std::move(ref));
                    }
                }
            }
        }
    }

    bool chosen = false;
    if (!returnRefs.empty()) {
        int chosenLocal = returnRefs.front().localIndex;
        for (const ReturnRef& ref : returnRefs) {
            if (ref.localIndex != chosenLocal) {
                failAnalysis(analysis, "Return table maps multiple different UnitDef tables; cannot choose one safely.");
                analysis.diagnostics.push_back(Diagnostic::warning(analysis.reason));
                return analysis;
            }
        }
        const LocalTableDecl& decl = locals[static_cast<size_t>(chosenLocal)];
        analysis.table.found = true;
        analysis.table.localVariable = true;
        analysis.table.variableName = decl.name;
        analysis.table.declNameToken = decl.nameToken;
        analysis.table.openToken = decl.openToken;
        analysis.table.closeToken = decl.closeToken;
        analysis.table.returnTableOpen = returnTableOpen;
        analysis.table.returnTableClose = returnTableClose;
        for (const ReturnRef& ref : returnRefs) {
            if (ref.localIndex != chosenLocal) continue;
            if (ref.key.valid) {
                ReturnMapKey key;
                key.key = ref.key;
                key.valueIdentifierToken = ref.valueIdentifierToken;
                analysis.table.mapKeys.push_back(std::move(key));
            }
            if (ref.valueIdentifierToken >= 0) {
                analysis.table.allowedReferenceTokens.push_back(ref.valueIdentifierToken);
            }
        }
        chosen = true;
    } else if (!inlineRefs.empty()) {
        if (inlineRefs.size() > 1) {
            failAnalysis(analysis, "Return table contains multiple UnitDef tables; cannot choose one safely.");
            analysis.diagnostics.push_back(Diagnostic::warning(analysis.reason));
            return analysis;
        }
        const ReturnRef& ref = inlineRefs.front();
        analysis.table.found = true;
        analysis.table.localVariable = false;
        analysis.table.openToken = ref.inlineOpen;
        analysis.table.closeToken = ref.inlineClose;
        analysis.table.returnTableOpen = returnTableOpen;
        analysis.table.returnTableClose = returnTableClose;
        if (ref.key.valid) {
            ReturnMapKey key;
            key.key = ref.key;
            analysis.table.mapKeys.push_back(std::move(key));
        }
        chosen = true;
    } else if (directReturnHasManaged) {
        analysis.table.found = true;
        analysis.table.localVariable = false;
        analysis.table.directReturnTable = true;
        analysis.table.openToken = returnTableOpen;
        analysis.table.closeToken = returnTableClose;
        analysis.table.returnTableOpen = returnTableOpen;
        analysis.table.returnTableClose = returnTableClose;
        chosen = true;
    }

    if (!chosen && !topLevelReturns.empty() && preferredLocalIndex < 0) {
        failAnalysis(analysis,
                     returnTableOpen >= 0
                         ? "Return table does not reference a literal UnitDef table; cannot safely edit."
                         : "Unsupported return statement; cannot determine the UnitDef table safely.");
        analysis.diagnostics.push_back(Diagnostic::warning(analysis.reason));
        return analysis;
    }

    if (!chosen) {
        std::vector<int> candidates;
        for (size_t li = 0; li < locals.size(); ++li) {
            const LocalTableDecl& decl = locals[li];
            const std::string lower = asciiLower(decl.name);
            const bool namedUnitDef = (lower == "unitdef" || lower == "unit_def");
            bool parseError = false;
            std::string tableError;
            const bool hasManaged = tableHasManagedField(tokens, decl.openToken, decl.closeToken,
                                                         parseError, tableError);
            if (parseError) {
                failAnalysis(analysis, "Lua syntax error: " + tableError);
                analysis.diagnostics.push_back(Diagnostic::warning(analysis.reason));
                return analysis;
            }
            if (namedUnitDef || hasManaged) candidates.push_back(static_cast<int>(li));
        }

        int chosenLocal = -1;
        if (preferredLocalIndex >= 0 &&
            std::find(candidates.begin(), candidates.end(), preferredLocalIndex) != candidates.end()) {
            chosenLocal = preferredLocalIndex;
        } else if (candidates.size() == 1) {
            chosenLocal = candidates.front();
        } else if (candidates.size() > 1) {
            std::vector<int> named;
            for (int idx : candidates) {
                const std::string lower = asciiLower(locals[static_cast<size_t>(idx)].name);
                if (lower == "unitdef" || lower == "unit_def") named.push_back(idx);
            }
            if (named.size() == 1) {
                chosenLocal = named.front();
            } else {
                failAnalysis(analysis, "Multiple candidate UnitDef tables found; cannot choose one safely.");
                analysis.diagnostics.push_back(Diagnostic::warning(analysis.reason));
                return analysis;
            }
        }

        if (chosenLocal >= 0) {
            const LocalTableDecl& decl = locals[static_cast<size_t>(chosenLocal)];
            analysis.table.found = true;
            analysis.table.localVariable = true;
            analysis.table.variableName = decl.name;
            analysis.table.declNameToken = decl.nameToken;
            analysis.table.openToken = decl.openToken;
            analysis.table.closeToken = decl.closeToken;
            if (preferredLocalIndex == chosenLocal && allowedReturnIdentifierToken >= 0) {
                analysis.table.allowedReferenceTokens.push_back(allowedReturnIdentifierToken);
            }
            chosen = true;
        }
    }

    if (!chosen) {
        failAnalysis(analysis, "No recognizable UnitDef table found (expected 'local unitDef = { ... }' or 'return { ... }').");
        analysis.diagnostics.push_back(Diagnostic::warning(analysis.reason));
        return analysis;
    }

    std::string tableError;
    if (!parseTableEntries(tokens, analysis.table.openToken, analysis.table.closeToken,
                           analysis.entries, tableError)) {
        failAnalysis(analysis, "Lua syntax error: " + tableError);
        analysis.diagnostics.push_back(Diagnostic::warning(analysis.reason));
        return analysis;
    }

    analysis.safeToEdit = true;

    // Reject computed/mutated UnitDef tables: references to the local table
    // outside its declaration and the simple return map, and setmetatable/rawset.
    for (int i = 0; i < tokenCount; ++i) {
        const LuaTok& tok = tokens[static_cast<size_t>(i)];
        if (tok.kind == LuaTokKind::Identifier &&
            (tok.text == "setmetatable" || tok.text == "rawset") &&
            i + 1 < tokenCount &&
            tokens[static_cast<size_t>(i + 1)].kind == LuaTokKind::Symbol &&
            tokens[static_cast<size_t>(i + 1)].text == "(") {
            failAnalysis(analysis, "Use of " + tok.text +
                                       "() can modify the UnitDef table; source is preserved untouched.");
            break;
        }
    }
    if (analysis.safeToEdit && analysis.table.localVariable) {
        for (int i = 0; i < tokenCount; ++i) {
            const LuaTok& tok = tokens[static_cast<size_t>(i)];
            if (tok.kind != LuaTokKind::Identifier || tok.text != analysis.table.variableName) {
                continue;
            }
            if (i == analysis.table.declNameToken) continue;
            if (std::find(analysis.table.allowedReferenceTokens.begin(),
                          analysis.table.allowedReferenceTokens.end(), i) !=
                analysis.table.allowedReferenceTokens.end()) {
                continue;
            }
            failAnalysis(analysis,
                         "UnitDef table '" + analysis.table.variableName +
                             "' is modified or referenced outside its declaration at line " +
                             std::to_string(tok.line) + "; source is preserved untouched.");
            break;
        }
    }

    bool hadManagedError = false;
    if (analysis.safeToEdit) {
        for (int idx = 0; idx < static_cast<int>(analysis.entries.size()); ++idx) {
            const TableEntry& entry = analysis.entries[static_cast<size_t>(idx)];
            const FieldSpec* spec = nullptr;
            if (entry.named) {
                spec = findFieldSpec(entry.key);
            } else if (entry.computedKey && !entry.key.empty()) {
                const FieldSpec* computedSpec = findFieldSpec(entry.key);
                if (computedSpec != nullptr) {
                    hadManagedError = true;
                    if (analysis.reason.empty()) {
                        analysis.reason =
                            "Managed UnitDef field '" + std::string(computedSpec->canonicalKey) +
                            "' is written with a computed/string key at line " +
                            std::to_string(tokens[static_cast<size_t>(entry.keyFirst)].line) +
                            "; cannot safely edit.";
                    }
                }
                continue;
            }
            if (spec == nullptr) continue;

            analysis.occurrences[spec->field].push_back(idx);
            std::string stringValue;
            double numberValue = 0.0;
            bool boolValue = false;
            std::string valueError;
            if (!parseManagedLiteral(*spec, tokens, entry, stringValue, numberValue, boolValue,
                                     valueError)) {
                hadManagedError = true;
                if (analysis.reason.empty()) {
                    analysis.reason =
                        "Managed UnitDef field '" + std::string(spec->canonicalKey) +
                        "' at line " + std::to_string(tokens[static_cast<size_t>(entry.keyFirst)].line) +
                        " has a non-literal/unsupported value (" + valueError +
                        "); cannot safely edit.";
                }
                continue;
            }
            if (spec->kind == FieldKind::String) {
                applyParsedString(analysis.config, spec->field, stringValue);
            } else if (spec->kind == FieldKind::Bool) {
                applyParsedBool(analysis.config, spec->field, boolValue);
            } else {
                applyParsedNumber(analysis.config, spec->field, numberValue);
            }
        }
    }

    if (hadManagedError) {
        if (analysis.reason.empty()) {
            analysis.reason = "UnitDef Lua source cannot be safely edited.";
        }
        analysis.safeToEdit = false;
    }
    if (!analysis.safeToEdit) {
        if (analysis.reason.empty()) {
            analysis.reason = "UnitDef Lua source cannot be safely edited.";
        }
        analysis.diagnostics.push_back(Diagnostic::warning(analysis.reason));
    }
    return analysis;
}

// ---------------------------------------------------------------------------
// Source editing helpers
// ---------------------------------------------------------------------------

bool isLuaIdentifier(std::string_view text) {
    if (text.empty()) return false;
    auto isStart = [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
    };
    auto isRest = [&](unsigned char c) {
        return isStart(c) || (c >= '0' && c <= '9');
    };
    if (!isStart(static_cast<unsigned char>(text[0]))) return false;
    for (size_t i = 1; i < text.size(); ++i) {
        if (!isRest(static_cast<unsigned char>(text[i]))) return false;
    }
    return !isLuaKeyword(std::string(text));
}

struct Replacement {
    size_t start = 0;
    size_t end = 0;
    std::string text;
};

size_t lineStartOf(const std::string& text, size_t pos) {
    if (pos == 0) return 0;
    const size_t nl = text.rfind('\n', pos - 1);
    return nl == std::string::npos ? 0 : nl + 1;
}

bool isOnlySpacesTabs(const std::string& text, size_t begin, size_t end) {
    for (size_t i = begin; i < end && i < text.size(); ++i) {
        if (text[i] != ' ' && text[i] != '\t') return false;
    }
    return true;
}

std::string leadingSpacesTabs(const std::string& text, size_t lineStart, size_t pos) {
    size_t i = lineStart;
    while (i < pos && i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
    return text.substr(lineStart, i - lineStart);
}

} // namespace

ParsedUnitDef parseUnitDefLuaForVisual(const std::string& code, const Model& model) {
    const UnitDefAnalysis analysis = analyzeUnitDefSource(code, model);
    ParsedUnitDef result;
    result.safeToEdit = analysis.safeToEdit;
    result.foundUnitDefTable = analysis.table.found;
    result.reason = analysis.reason;
    result.config = analysis.config;
    result.diagnostics = analysis.diagnostics;
    return result;
}

bool updateUnitDefLuaFields(const std::string& code, const UnitConfig& config,
                            const Model& model, std::string& outCode,
                            std::vector<Diagnostic>* diagnostics) {
    if (trimCopy(code).empty()) {
        Model copy = model;
        copy.scripting.initialized = true;
        copy.scripting.unit = config;
        outCode = generateUnitDefLua(copy, diagnostics);
        return true;
    }

    const UnitDefAnalysis analysis = analyzeUnitDefSource(code, model);
    if (!analysis.safeToEdit) {
        outCode = code;
        const std::string reason =
            analysis.reason.empty() ? "UnitDef Lua source cannot be safely edited." : analysis.reason;
        if (diagnostics != nullptr) {
            diagnostics->push_back(Diagnostic::warning(
                "UnitDef Lua source was left unchanged: " + reason));
        }
        return false;
    }

    const bool hasInternalName = !trimCopy(config.internalName).empty();
    const bool hasDisplayName = !trimCopy(config.displayName).empty();
    const bool hasModelName = !trimCopy(config.modelName).empty();
    const bool hasScriptName = !trimCopy(config.scriptName).empty();

    UnitConfig normalized = config;
    sanitizeUnitConfig(normalized);
    const UnitModeVisibility visibility = unitModeVisibility(normalized.mode);

    const std::vector<LuaTok>& tokens = analysis.tokens;
    std::vector<Replacement> replacements;
    std::vector<const FieldSpec*> missingFields;

    for (const FieldSpec& spec : fieldSpecs()) {
        bool shouldUpdate = true;
        if (spec.field == UnitField::InternalName && !hasInternalName) shouldUpdate = false;
        if (spec.field == UnitField::DisplayName && !hasDisplayName) shouldUpdate = false;
        if (spec.field == UnitField::ModelName && !hasModelName) shouldUpdate = false;
        if (spec.field == UnitField::ScriptName && !hasScriptName) shouldUpdate = false;
        if (!shouldUpdate) continue;

        const auto it = analysis.occurrences.find(spec.field);
        if (it != analysis.occurrences.end() && !it->second.empty()) {
            const std::string formatted = formatFieldValue(spec, normalized);
            for (int entryIndex : it->second) {
                const TableEntry& entry = analysis.entries[static_cast<size_t>(entryIndex)];
                const size_t start = tokens[static_cast<size_t>(entry.valueFirst)].begin;
                const size_t end = tokens[static_cast<size_t>(entry.valueLast)].end;
                replacements.push_back(Replacement{start, end, formatted});
            }
        } else {
            if (spec.field == UnitField::MovementClass &&
                trimCopy(normalized.movementClass).empty()) {
                continue;
            }
            if (!unitFieldVisibleForMode(visibility, spec.field)) continue;
            missingFields.push_back(&spec);
        }
    }

    // Keep the return map key in sync with the UnitDef internal name when it
    // matches the old internal name (generated style).
    if (hasInternalName) {
        const std::string oldName = trimCopy(analysis.config.internalName);
        const std::string newName = normalized.internalName;
        if (!oldName.empty() && oldName != newName) {
            for (const ReturnMapKey& mapKey : analysis.table.mapKeys) {
                if (!mapKey.key.valid) continue;
                if (mapKey.key.decoded != oldName) continue;
                const size_t start = tokens[static_cast<size_t>(mapKey.key.keyFirst)].begin;
                const size_t end = tokens[static_cast<size_t>(mapKey.key.keyLast)].end;
                std::string newText;
                if (mapKey.key.bracket) {
                    newText = "[" + luaQuote(newName) + "]";
                } else if (isLuaIdentifier(newName)) {
                    newText = newName;
                } else {
                    newText = "[" + luaQuote(newName) + "]";
                }
                replacements.push_back(Replacement{start, end, std::move(newText)});
            }
        }
    }

    if (!missingFields.empty()) {
        const int openToken = analysis.table.openToken;
        const int closeToken = analysis.table.closeToken;
        const size_t openBraceOffset = tokens[static_cast<size_t>(openToken)].begin;
        const size_t closeBraceOffset = tokens[static_cast<size_t>(closeToken)].begin;
        const size_t closeLineStart = lineStartOf(code, closeBraceOffset);
        const bool closeOnOwnLine =
            isOnlySpacesTabs(code, closeLineStart, closeBraceOffset);
        const std::string closeIndent =
            leadingSpacesTabs(code, closeLineStart, closeBraceOffset);

        // If the table contains an RME auto-generated END marker, insert missing
        // managed fields before that marker so they stay inside the generated block.
        size_t insertionOffset = closeBraceOffset;
        bool insertOnOwnLine = closeOnOwnLine;
        size_t markerPos = code.rfind(kAutoEndMarker, closeBraceOffset);
        if (markerPos == std::string::npos || markerPos <= openBraceOffset) {
            markerPos = std::string::npos;
        }
        if (markerPos != std::string::npos) {
            const size_t markerLineStart = lineStartOf(code, markerPos);
            if (markerLineStart > openBraceOffset && markerLineStart < closeBraceOffset &&
                isOnlySpacesTabs(code, markerLineStart, markerPos)) {
                insertionOffset = markerLineStart;
                insertOnOwnLine = true;
            }
        }

        const size_t openLineStart = lineStartOf(code, openBraceOffset);
        std::string fieldIndent;
        bool foundIndent = false;
        for (const TableEntry& entry : analysis.entries) {
            if (entry.first < 0) continue;
            const size_t tokenBegin = tokens[static_cast<size_t>(entry.first)].begin;
            if (tokenBegin >= insertionOffset) break;
            const size_t entryLineStart = lineStartOf(code, tokenBegin);
            if (entryLineStart <= openLineStart) continue;
            if (isOnlySpacesTabs(code, entryLineStart, tokenBegin)) {
                fieldIndent = code.substr(entryLineStart, tokenBegin - entryLineStart);
                foundIndent = true;
                break;
            }
        }
        if (!foundIndent) {
            fieldIndent = closeIndent;
            fieldIndent += (closeIndent.find('\t') != std::string::npos) ? "\t" : "    ";
        }

        const std::string newline = code.find("\r\n") != std::string::npos ? "\r\n" : "\n";

        // Ensure the field immediately preceding the insertion point has a
        // separator before we add new entries.
        const TableEntry* precedingEntry = nullptr;
        for (const TableEntry& entry : analysis.entries) {
            if (entry.last < 0) continue;
            const size_t endOffset = tokens[static_cast<size_t>(entry.last)].end;
            if (endOffset > insertionOffset) continue;
            if (precedingEntry == nullptr || endOffset >
                tokens[static_cast<size_t>(precedingEntry->last)].end) {
                precedingEntry = &entry;
            }
        }
        if (precedingEntry != nullptr) {
            const bool hasSeparator =
                precedingEntry->separator >= 0 &&
                tokens[static_cast<size_t>(precedingEntry->separator)].end <= insertionOffset;
            if (!hasSeparator) {
                const size_t endOffset = tokens[static_cast<size_t>(precedingEntry->last)].end;
                replacements.push_back(Replacement{endOffset, endOffset, ","});
            }
        }

        std::string insertedLines;
        for (const FieldSpec* spec : missingFields) {
            insertedLines += fieldIndent;
            insertedLines += spec->canonicalKey;
            insertedLines += " = ";
            insertedLines += formatFieldValue(*spec, normalized);
            insertedLines += ",";
            insertedLines += newline;
        }

        if (insertOnOwnLine) {
            replacements.push_back(Replacement{insertionOffset, insertionOffset, insertedLines});
        } else {
            std::string insertion = newline + insertedLines + closeIndent;
            replacements.push_back(Replacement{closeBraceOffset, closeBraceOffset,
                                               std::move(insertion)});
        }
    }

    std::sort(replacements.begin(), replacements.end(),
              [](const Replacement& a, const Replacement& b) {
                  if (a.start != b.start) return a.start > b.start;
                  return a.end > b.end;
              });

    std::string result = code;
    for (const Replacement& replacement : replacements) {
        if (replacement.start > replacement.end || replacement.end > result.size()) continue;
        result.replace(replacement.start, replacement.end - replacement.start,
                       replacement.text);
    }
    outCode = std::move(result);
    return true;
}

} // namespace rme
