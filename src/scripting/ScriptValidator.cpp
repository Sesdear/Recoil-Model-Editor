#include "scripting/ScriptValidator.h"

#include "core/Validation.h"
#include "exporters/ExportUtils.h"
#include "materials/Texture.h"
#include "scripting/LuaSyntax.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace rme {
namespace {

namespace fs = std::filesystem;
constexpr size_t kNpos = static_cast<size_t>(-1);

std::string toLower(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (unsigned char c : text) {
        if (c >= 'A' && c <= 'Z') out.push_back(static_cast<char>(c - 'A' + 'a'));
        else out.push_back(static_cast<char>(c));
    }
    return out;
}

std::string trimText(std::string_view text) {
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    return std::string(text.substr(begin, end - begin));
}

bool startsWithIgnoreCase(std::string_view text, std::string_view prefix) {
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

bool endsWithIgnoreCase(std::string_view text, std::string_view suffix) {
    if (text.size() < suffix.size()) return false;
    return startsWithIgnoreCase(text.substr(text.size() - suffix.size()), suffix);
}

std::string replaceBackslashes(std::string_view text) {
    std::string out(text);
    std::replace(out.begin(), out.end(), '\\', '/');
    return out;
}

std::string baseNameOf(std::string_view path) {
    std::string norm = replaceBackslashes(path);
    const size_t slash = norm.find_last_of('/');
    if (slash == std::string::npos) return norm;
    return norm.substr(slash + 1);
}

bool isHexDigit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return 0;
}

bool decodeLuaStringToken(const std::string& raw, std::string& out) {
    out.clear();
    if (raw.size() >= 2 && (raw.front() == '"' || raw.front() == '\'')) {
        const char quote = raw.front();
        size_t end = raw.size();
        if (raw.size() >= 2 && raw.back() == quote) end = raw.size() - 1;
        size_t i = 1;
        while (i < end) {
            const char c = raw[i++];
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (i >= end) break;
            const char escape = raw[i++];
            switch (escape) {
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
                case '\n': break;
                case '\r':
                    if (i < end && raw[i] == '\n') ++i;
                    break;
                case 'z':
                    while (i < end &&
                           std::isspace(static_cast<unsigned char>(raw[i]))) {
                        ++i;
                    }
                    break;
                case 'x': {
                    int value = 0;
                    int digits = 0;
                    while (digits < 2 && i < end && isHexDigit(raw[i])) {
                        value = value * 16 + hexValue(raw[i++]);
                        ++digits;
                    }
                    if (digits > 0) out.push_back(static_cast<char>(value));
                    break;
                }
                default:
                    if (escape >= '0' && escape <= '9') {
                        int value = escape - '0';
                        int digits = 1;
                        while (digits < 3 && i < end && raw[i] >= '0' && raw[i] <= '9') {
                            value = value * 10 + (raw[i++] - '0');
                            ++digits;
                        }
                        out.push_back(static_cast<char>(value));
                    } else {
                        out.push_back(escape);
                    }
                    break;
            }
        }
        return true;
    }
    if (!raw.empty() && raw.front() == '[') {
        size_t pos = 1;
        int level = 0;
        while (pos < raw.size() && raw[pos] == '=') {
            ++level;
            ++pos;
        }
        if (pos >= raw.size() || raw[pos] != '[') return false;
        ++pos;
        const size_t openEnd = pos;
        const size_t closeLen = static_cast<size_t>(level) + 2;
        size_t closeStart = raw.size();
        if (raw.size() >= closeLen) {
            const size_t candidate = raw.size() - closeLen;
            if (raw[candidate] == ']' && raw.back() == ']') {
                bool matches = true;
                for (int i = 0; i < level; ++i) {
                    if (raw[candidate + 1 + static_cast<size_t>(i)] != '=') {
                        matches = false;
                        break;
                    }
                }
                if (matches) closeStart = candidate;
            }
        }
        if (closeStart > openEnd) out = raw.substr(openEnd, closeStart - openEnd);
        if (!out.empty() && (out.front() == '\n' || out.front() == '\r')) {
            if (out.front() == '\r' && out.size() >= 2 && out[1] == '\n') {
                out.erase(0, 2);
            } else {
                out.erase(0, 1);
            }
        }
        return true;
    }
    return false;
}

bool parseLuaNumberLiteral(const std::string& text, double& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || *end != '\0') return false;
    out = value;
    return true;
}

std::string formatNumber(double value) {
    std::ostringstream os;
    os << value;
    return os.str();
}

std::string diagnosticPath(const std::string& path) {
    const std::string trimmed = trimText(path);
    return trimmed.empty() ? "<buffer>" : trimmed;
}

void addFileDiagnostic(std::vector<Diagnostic>& out, Severity severity, const std::string& path,
                       int line, const std::string& message) {
    const std::string label = diagnosticPath(path);
    if (line > 0) {
        out.push_back({severity, label + ":" + std::to_string(line) + ": " + message});
    } else {
        out.push_back({severity, label + ": " + message});
    }
}

void addFileError(std::vector<Diagnostic>& out, const std::string& path, int line,
                  const std::string& message) {
    addFileDiagnostic(out, Severity::Error, path, line, message);
}

void addFileWarning(std::vector<Diagnostic>& out, const std::string& path, int line,
                    const std::string& message) {
    addFileDiagnostic(out, Severity::Warning, path, line, message);
}

// ---------------------------------------------------------------------------
// Minimal static Lua table/literal scanner (no execution)
// ---------------------------------------------------------------------------

struct LuaValue {
    enum class Kind { Other, Number, String, Bool, Identifier, Table, Nil };
    Kind kind = Kind::Other;
    double number = 0.0;
    std::string text;
    bool boolean = false;
    size_t tableOpen = kNpos;
};

struct LuaField {
    bool hasKey = false;
    std::string key;
    size_t keyTokenIndex = kNpos;
    int line = 1;
    int valueLine = 1;
    size_t valueStart = 0;
    size_t valueEnd = 0;
    LuaValue value;
};

struct LuaTable {
    size_t openIndex = 0;
    size_t closeIndex = 0;
    int line = 1;
    std::vector<LuaField> fields;
};

struct LuaDocument {
    const std::string* source = nullptr;
    std::vector<LuaToken> tokens;
    std::unordered_map<size_t, size_t> matching;
    std::vector<LuaTable> tables;
    std::unordered_map<size_t, size_t> tableByOpen;
    std::unordered_map<std::string, size_t> aliasToken;
    size_t returnTableOpen = kNpos;
    int returnLine = 1;
};

size_t scanValueEnd(const LuaDocument& doc, size_t start, size_t tableClose) {
    struct BlockFrame {
        enum class Kind { Function, If, For, While, Do, Repeat };
        Kind kind = Kind::Function;
        bool doSeen = false;
    };
    const std::vector<LuaToken>& tokens = doc.tokens;
    size_t j = start;
    int nestParen = 0;
    int nestBracket = 0;
    int nestBrace = 0;
    std::vector<BlockFrame> blocks;
    while (j < tableClose && j < tokens.size()) {
        const LuaToken& token = tokens[j];
        const bool atTop = nestParen == 0 && nestBracket == 0 && nestBrace == 0 &&
                           blocks.empty();
        if (atTop && token.kind == LuaTokenKind::Symbol &&
            (token.text == "," || token.text == ";")) {
            break;
        }
        if (token.kind == LuaTokenKind::Symbol) {
            if (token.text == "(") ++nestParen;
            else if (token.text == ")" && nestParen > 0) --nestParen;
            else if (token.text == "[") ++nestBracket;
            else if (token.text == "]" && nestBracket > 0) --nestBracket;
            else if (token.text == "{") ++nestBrace;
            else if (token.text == "}" && nestBrace > 0) --nestBrace;
        } else if (token.kind == LuaTokenKind::Keyword) {
            if (token.text == "function") {
                blocks.push_back({BlockFrame::Kind::Function, false});
            } else if (token.text == "if") {
                blocks.push_back({BlockFrame::Kind::If, false});
            } else if (token.text == "for") {
                blocks.push_back({BlockFrame::Kind::For, false});
            } else if (token.text == "while") {
                blocks.push_back({BlockFrame::Kind::While, false});
            } else if (token.text == "do") {
                if (!blocks.empty() &&
                    (blocks.back().kind == BlockFrame::Kind::For ||
                     blocks.back().kind == BlockFrame::Kind::While) &&
                    !blocks.back().doSeen) {
                    blocks.back().doSeen = true;
                } else {
                    blocks.push_back({BlockFrame::Kind::Do, true});
                }
            } else if (token.text == "repeat") {
                blocks.push_back({BlockFrame::Kind::Repeat, false});
            } else if (token.text == "end") {
                if (!blocks.empty()) blocks.pop_back();
            } else if (token.text == "until") {
                if (!blocks.empty() && blocks.back().kind == BlockFrame::Kind::Repeat) {
                    blocks.pop_back();
                }
            }
        }
        ++j;
    }
    return j;
}

LuaValue classifyValue(const LuaDocument& doc, size_t start, size_t end) {
    LuaValue value;
    if (start >= end || start >= doc.tokens.size()) return value;
    const std::vector<LuaToken>& tokens = doc.tokens;

    if (tokens[start].kind == LuaTokenKind::Symbol && tokens[start].text == "{" ) {
        auto match = doc.matching.find(start);
        if (match != doc.matching.end() && end > 0 && match->second + 1 == end) {
            value.kind = LuaValue::Kind::Table;
            value.tableOpen = start;
            return value;
        }
    }

    if (end - start == 1) {
        const LuaToken& token = tokens[start];
        if (token.kind == LuaTokenKind::Number) {
            double number = 0.0;
            if (parseLuaNumberLiteral(token.text, number)) {
                value.kind = LuaValue::Kind::Number;
                value.number = number;
            }
        } else if (token.kind == LuaTokenKind::String) {
            value.kind = LuaValue::Kind::String;
            decodeLuaStringToken(token.text, value.text);
        } else if (token.kind == LuaTokenKind::Identifier) {
            value.kind = LuaValue::Kind::Identifier;
            value.text = token.text;
        } else if (token.kind == LuaTokenKind::Keyword) {
            if (token.text == "true" || token.text == "false") {
                value.kind = LuaValue::Kind::Bool;
                value.boolean = token.text == "true";
            } else if (token.text == "nil") {
                value.kind = LuaValue::Kind::Nil;
            }
        }
        return value;
    }

    if (end - start == 2 && tokens[start].kind == LuaTokenKind::Symbol &&
        (tokens[start].text == "-" || tokens[start].text == "+") &&
        tokens[start + 1].kind == LuaTokenKind::Number) {
        double number = 0.0;
        if (parseLuaNumberLiteral(tokens[start + 1].text, number)) {
            value.kind = LuaValue::Kind::Number;
            value.number = tokens[start].text == "-" ? -number : number;
        }
    }
    return value;
}

size_t ensureTable(LuaDocument& doc, size_t open) {
    const auto existing = doc.tableByOpen.find(open);
    if (existing != doc.tableByOpen.end()) return existing->second;
    if (open >= doc.tokens.size() || doc.tokens[open].text != "{") return kNpos;
    const auto closeIt = doc.matching.find(open);
    if (closeIt == doc.matching.end()) return kNpos;
    const size_t close = closeIt->second;
    if (close >= doc.tokens.size() || close <= open) return kNpos;

    const size_t tableIndex = doc.tables.size();
    doc.tableByOpen.emplace(open, tableIndex);
    LuaTable placeholder;
    placeholder.openIndex = open;
    placeholder.closeIndex = close;
    placeholder.line = doc.tokens[open].line;
    doc.tables.push_back(std::move(placeholder));

    LuaTable table;
    table.openIndex = open;
    table.closeIndex = close;
    table.line = doc.tokens[open].line;

    size_t i = open + 1;
    while (i < close) {
        if (doc.tokens[i].text == "," || doc.tokens[i].text == ";") {
            ++i;
            continue;
        }
        if (doc.tokens[i].text == "}") {
            ++i;
            continue;
        }
        const size_t fieldStart = i;
        LuaField field;
        field.line = doc.tokens[i].line;
        field.valueLine = field.line;
        size_t valueStart = i;

        if (doc.tokens[i].kind == LuaTokenKind::Symbol && doc.tokens[i].text == "[") {
            const auto bracketIt = doc.matching.find(i);
            if (bracketIt != doc.matching.end() && bracketIt->second < close) {
                const size_t closeBracket = bracketIt->second;
                if (closeBracket == i + 2) {
                    const LuaToken& keyToken = doc.tokens[i + 1];
                    if (keyToken.kind == LuaTokenKind::String) {
                        std::string key;
                        if (decodeLuaStringToken(keyToken.text, key)) {
                            field.hasKey = true;
                            field.key = std::move(key);
                            field.keyTokenIndex = i + 1;
                            field.line = keyToken.line;
                        }
                    } else if (keyToken.kind == LuaTokenKind::Number) {
                        field.hasKey = true;
                        field.key = keyToken.text;
                        field.keyTokenIndex = i + 1;
                        field.line = keyToken.line;
                    }
                }
                if (closeBracket + 1 < close &&
                    doc.tokens[closeBracket + 1].kind == LuaTokenKind::Symbol &&
                    doc.tokens[closeBracket + 1].text == "=") {
                    valueStart = closeBracket + 2;
                } else {
                    valueStart = closeBracket + 1;
                }
            }
        } else if ((doc.tokens[i].kind == LuaTokenKind::Identifier ||
                    doc.tokens[i].kind == LuaTokenKind::Keyword) &&
                   i + 1 < close && doc.tokens[i + 1].kind == LuaTokenKind::Symbol &&
                   doc.tokens[i + 1].text == "=") {
            field.hasKey = true;
            field.key = doc.tokens[i].text;
            field.keyTokenIndex = i;
            field.line = doc.tokens[i].line;
            valueStart = i + 2;
        }

        if (valueStart > close) valueStart = close;
        field.valueStart = valueStart;
        field.valueEnd = scanValueEnd(doc, valueStart, close);
        if (valueStart < doc.tokens.size()) field.valueLine = doc.tokens[valueStart].line;
        field.value = classifyValue(doc, field.valueStart, field.valueEnd);
        table.fields.push_back(std::move(field));

        i = table.fields.back().valueEnd;
        if (i < close && (doc.tokens[i].text == "," || doc.tokens[i].text == ";")) ++i;
        if (i <= fieldStart) i = fieldStart + 1;
    }

    doc.tables[tableIndex] = std::move(table);
    return tableIndex;
}

size_t resolveTableOpen(const LuaDocument& doc, size_t tokenIndex, int depth = 0) {
    if (tokenIndex >= doc.tokens.size() || depth > 8) return kNpos;
    const LuaToken& token = doc.tokens[tokenIndex];
    if (token.kind == LuaTokenKind::Symbol && token.text == "{") return tokenIndex;
    if (token.kind == LuaTokenKind::Identifier) {
        const auto it = doc.aliasToken.find(token.text);
        if (it != doc.aliasToken.end()) {
            return resolveTableOpen(doc, it->second, depth + 1);
        }
    }
    return kNpos;
}

LuaDocument buildLuaDocument(const std::string& source) {
    LuaDocument doc;
    doc.source = &source;
    doc.tokens = tokenizeLua(source);

    std::vector<size_t> parens;
    std::vector<size_t> brackets;
    std::vector<size_t> braces;
    for (size_t i = 0; i < doc.tokens.size(); ++i) {
        const LuaToken& token = doc.tokens[i];
        if (token.kind != LuaTokenKind::Symbol) continue;
        if (token.text == "(") {
            parens.push_back(i);
        } else if (token.text == ")" && !parens.empty()) {
            const size_t open = parens.back();
            parens.pop_back();
            doc.matching[open] = i;
            doc.matching[i] = open;
        } else if (token.text == "[") {
            brackets.push_back(i);
        } else if (token.text == "]" && !brackets.empty()) {
            const size_t open = brackets.back();
            brackets.pop_back();
            doc.matching[open] = i;
            doc.matching[i] = open;
        } else if (token.text == "{") {
            braces.push_back(i);
        } else if (token.text == "}" && !braces.empty()) {
            const size_t open = braces.back();
            braces.pop_back();
            doc.matching[open] = i;
            doc.matching[i] = open;
        }
    }

    // Top-level simple identifier aliases: local foo = { ... } / return foo.
    {
        int braceDepth = 0;
        int parenDepth = 0;
        int bracketDepth = 0;
        for (size_t i = 0; i < doc.tokens.size(); ++i) {
            const LuaToken& token = doc.tokens[i];
            if (braceDepth == 0 && parenDepth == 0 && bracketDepth == 0 &&
                token.kind == LuaTokenKind::Identifier && i + 2 < doc.tokens.size() &&
                doc.tokens[i + 1].kind == LuaTokenKind::Symbol &&
                doc.tokens[i + 1].text == "=") {
                const bool memberAccess =
                    i > 0 && (doc.tokens[i - 1].text == "." || doc.tokens[i - 1].text == ":");
                if (!memberAccess) {
                    const LuaToken& valueToken = doc.tokens[i + 2];
                    if ((valueToken.kind == LuaTokenKind::Symbol && valueToken.text == "{") ||
                        valueToken.kind == LuaTokenKind::Identifier) {
                        doc.aliasToken[token.text] = i + 2;
                    }
                }
            }
            if (token.kind == LuaTokenKind::Symbol) {
                if (token.text == "{") ++braceDepth;
                else if (token.text == "}" && braceDepth > 0) --braceDepth;
                else if (token.text == "(") ++parenDepth;
                else if (token.text == ")" && parenDepth > 0) --parenDepth;
                else if (token.text == "[") ++bracketDepth;
                else if (token.text == "]" && bracketDepth > 0) --bracketDepth;
            }
        }
    }

    for (size_t i = 0; i < doc.tokens.size(); ++i) {
        if (doc.tokens[i].kind == LuaTokenKind::Symbol && doc.tokens[i].text == "{") {
            ensureTable(doc, i);
        }
    }

    // Locate the final/top-level return table (including local alias forms).
    {
        struct BlockFrame {
            enum class Kind { Function, If, For, While, Do, Repeat };
            Kind kind = Kind::Function;
            bool doSeen = false;
        };
        std::vector<BlockFrame> blocks;
        int braceDepth = 0;
        int parenDepth = 0;
        int bracketDepth = 0;
        for (size_t i = 0; i < doc.tokens.size(); ++i) {
            const LuaToken& token = doc.tokens[i];
            const bool top = braceDepth == 0 && parenDepth == 0 && bracketDepth == 0 &&
                             blocks.empty();
            if (top && token.kind == LuaTokenKind::Keyword && token.text == "return") {
                doc.returnLine = token.line;
                if (i + 1 < doc.tokens.size()) {
                    const size_t next = i + 1;
                    if (doc.tokens[next].kind == LuaTokenKind::Symbol &&
                        doc.tokens[next].text == "{") {
                        doc.returnTableOpen = next;
                    } else if (doc.tokens[next].kind == LuaTokenKind::Identifier) {
                        const size_t resolved = resolveTableOpen(doc, next);
                        if (resolved != kNpos) {
                            doc.returnTableOpen = resolved;
                        } else if (next + 1 < doc.tokens.size() &&
                                   doc.tokens[next + 1].text == "(") {
                            // Forms like return lowerkeys({ ... }): use the
                            // first table literal inside the call arguments.
                            const auto match = doc.matching.find(next + 1);
                            const size_t limit = match != doc.matching.end()
                                                     ? std::min(match->second, doc.tokens.size())
                                                     : std::min(next + 32, doc.tokens.size());
                            for (size_t k = next + 2; k < limit; ++k) {
                                if (doc.tokens[k].kind == LuaTokenKind::Symbol &&
                                    doc.tokens[k].text == "{") {
                                    doc.returnTableOpen = k;
                                    break;
                                }
                            }
                        }
                    }
                }
                break;
            }
            if (token.kind == LuaTokenKind::Symbol) {
                if (token.text == "{") ++braceDepth;
                else if (token.text == "}" && braceDepth > 0) --braceDepth;
                else if (token.text == "(") ++parenDepth;
                else if (token.text == ")" && parenDepth > 0) --parenDepth;
                else if (token.text == "[") ++bracketDepth;
                else if (token.text == "]" && bracketDepth > 0) --bracketDepth;
            } else if (token.kind == LuaTokenKind::Keyword) {
                if (token.text == "function") {
                    blocks.push_back({BlockFrame::Kind::Function, false});
                } else if (token.text == "if") {
                    blocks.push_back({BlockFrame::Kind::If, false});
                } else if (token.text == "for") {
                    blocks.push_back({BlockFrame::Kind::For, false});
                } else if (token.text == "while") {
                    blocks.push_back({BlockFrame::Kind::While, false});
                } else if (token.text == "do") {
                    if (!blocks.empty() &&
                        (blocks.back().kind == BlockFrame::Kind::For ||
                         blocks.back().kind == BlockFrame::Kind::While) &&
                        !blocks.back().doSeen) {
                        blocks.back().doSeen = true;
                    } else {
                        blocks.push_back({BlockFrame::Kind::Do, true});
                    }
                } else if (token.text == "repeat") {
                    blocks.push_back({BlockFrame::Kind::Repeat, false});
                } else if (token.text == "end") {
                    if (!blocks.empty()) blocks.pop_back();
                } else if (token.text == "until") {
                    if (!blocks.empty() && blocks.back().kind == BlockFrame::Kind::Repeat) {
                        blocks.pop_back();
                    }
                }
            }
        }
    }

    return doc;
}

// ---------------------------------------------------------------------------
// File kind and definition extraction
// ---------------------------------------------------------------------------

enum class DefKind { None, UnitDef, WeaponDefs, FeatureDefs, Collision };

bool matchesAnyLower(const std::string& lower,
                     std::initializer_list<std::string_view> names) {
    for (std::string_view name : names) {
        if (lower == name) return true;
    }
    return false;
}

bool isDirectDirectKey(DefKind kind, const std::string& lowerKey) {
    switch (kind) {
        case DefKind::UnitDef:
            return matchesAnyLower(
                lowerKey,
                {"name", "humanname", "description", "objectname", "script", "buildpic",
                 "category", "health", "metalcost", "energycost", "buildtime", "footprintx",
                 "footprintz", "sightdistance", "canmove", "movementclass", "speed", "rspeed",
                 "maxacc", "maxdec", "turnrate", "turninplace", "canattack", "canguard",
                 "canpatrol", "builder", "reclaimable", "repairable", "side", "collisionvolumetype",
                 "collisionvolumescales", "collisionvolumeoffsets", "selectionvolumetype",
                 "selectionvolumescales", "selectionvolumeoffsets", "usepiececollisionvolumes",
                 "usepieceselectionvolumes", "weapons", "customparams", "weapontype", "range",
                 "reloadtime", "weaponvelocity", "damage", "areaofeffect"});
        case DefKind::WeaponDefs:
            return matchesAnyLower(
                lowerKey,
                {"weapontype", "range", "reloadtime", "weaponvelocity", "damage", "areaofeffect",
                 "edgeeffectiveness", "burst", "burstrate", "projectiles", "accuracy",
                 "sprayangle", "targetable", "turret", "onlyforward", "waterweapon",
                 "collidefriendly", "avoidfriendly", "avoidfeature", "avoidground", "soundstart",
                 "rgbcolor", "size", "stages", "duration", "beamlaser", "sweepfire", "hardstop",
                 "weaponacceleration", "flighttime", "tracks", "turnrate", "wobble", "dance"});
        case DefKind::FeatureDefs:
            return matchesAnyLower(
                lowerKey,
                {"description", "object", "blocking", "noselect", "flammable", "indestructible",
                 "reclaimable", "autoreclaimable", "resurrectable", "floating", "geothermal",
                 "metal", "energy", "health", "reclaimtime", "smoketime", "mass", "footprintx",
                 "footprintz", "collisionvolumetype", "collisionvolumescales",
                 "collisionvolumeoffsets", "selectionvolumetype", "selectionvolumescales",
                 "selectionvolumeoffsets"});
        case DefKind::Collision:
            return matchesAnyLower(lowerKey,
                                   {"collisionvolumetype", "collisionvolumescales",
                                    "collisionvolumeoffsets", "selectionvolumetype",
                                    "selectionvolumescales", "selectionvolumeoffsets",
                                    "usepiececollisionvolumes", "usepieceselectionvolumes"});
        case DefKind::None:
            break;
    }
    return false;
}

struct DefKey {
    std::string key;
    int line = 1;
};

struct FileDefinitions {
    DefKind kind = DefKind::None;
    size_t returnedTableIndex = kNpos;
    bool returnedDirect = false;
    std::vector<DefKey> mapKeys;
    std::vector<size_t> definitionTables;
};

bool isDirectDefinitionTable(const LuaTable& table, DefKind kind) {
    for (const LuaField& field : table.fields) {
        if (!field.hasKey) continue;
        if (isDirectDirectKey(kind, toLower(field.key))) return true;
    }
    return false;
}

FileDefinitions analyzeDefinitions(const LuaDocument& doc, DefKind kind) {
    FileDefinitions result;
    result.kind = kind;
    if (kind == DefKind::None || doc.returnTableOpen == kNpos) return result;
    const auto tableIt = doc.tableByOpen.find(doc.returnTableOpen);
    if (tableIt == doc.tableByOpen.end() || tableIt->second >= doc.tables.size()) return result;
    const size_t startIndex = tableIt->second;
    const LuaTable& table = doc.tables[startIndex];
    result.returnedTableIndex = startIndex;

    if (isDirectDefinitionTable(table, kind)) {
        result.returnedDirect = true;
        result.definitionTables.push_back(startIndex);
        return result;
    }

    for (const LuaField& field : table.fields) {
        if (!field.hasKey) continue;
        result.mapKeys.push_back({field.key, field.line});
        size_t open = kNpos;
        if (field.value.kind == LuaValue::Kind::Table) {
            open = field.value.tableOpen;
        } else if (field.value.kind == LuaValue::Kind::Identifier) {
            open = resolveTableOpen(doc, field.valueStart);
        }
        if (open != kNpos) {
            const auto resolved = doc.tableByOpen.find(open);
            if (resolved != doc.tableByOpen.end() && resolved->second < doc.tables.size()) {
                result.definitionTables.push_back(resolved->second);
            }
        }
    }
    return result;
}

DefKind detectDefKind(const std::string& path, const ScriptingState& scripting,
                      const std::vector<LuaToken>& tokens, const std::string& content) {
    const std::string lowerPath = toLower(replaceBackslashes(path));
    const std::string pathBase = baseNameOf(lowerPath);

    // Explicit workspace kind wins when it is not Other.
    for (const ScriptFile& file : scripting.files) {
        const std::string filePathLower = toLower(replaceBackslashes(file.path));
        if (filePathLower == lowerPath) {
            switch (file.kind) {
                case ScriptFileKind::UnitDef: return DefKind::UnitDef;
                case ScriptFileKind::WeaponDefs: return DefKind::WeaponDefs;
                case ScriptFileKind::FeatureDefs: return DefKind::FeatureDefs;
                case ScriptFileKind::Collision: return DefKind::Collision;
                case ScriptFileKind::UnitScript:
                case ScriptFileKind::Animations:
                case ScriptFileKind::Other:
                    break;
            }
            break;
        }
    }

    if (lowerPath.find("/weapons/") != std::string::npos ||
        lowerPath.rfind("weapons/", 0) == 0) {
        return DefKind::WeaponDefs;
    }
    if (lowerPath.find("/features/") != std::string::npos ||
        lowerPath.rfind("features/", 0) == 0) {
        return DefKind::FeatureDefs;
    }
    if (lowerPath.find("collision") != std::string::npos && endsWithIgnoreCase(pathBase, ".lua")) {
        return DefKind::Collision;
    }
    if (lowerPath.find("/units/") != std::string::npos ||
        lowerPath.rfind("units/", 0) == 0 || pathBase.find("unitdef") != std::string::npos) {
        return DefKind::UnitDef;
    }
    if (lowerPath.find("/scripts/") != std::string::npos ||
        lowerPath.rfind("scripts/", 0) == 0) {
        return DefKind::None;
    }

    bool hasWeaponType = false;
    bool hasUnitDefField = false;
    bool hasHealth = false;
    bool hasName = false;
    bool hasFeatureField = false;
    for (const LuaToken& token : tokens) {
        if (token.kind != LuaTokenKind::Identifier) continue;
        const std::string lower = toLower(token.text);
        if (lower == "weapontype" || lower == "weaponvelocity" || lower == "reloadtime") {
            hasWeaponType = true;
        }
        if (lower == "objectname" || lower == "humanname" || lower == "buildtime" ||
            lower == "footprintx" || lower == "movementclass" ||
            lower == "collisionvolumetype" || lower == "metalcost" || lower == "speed" ||
            lower == "rspeed" || lower == "maxacc" || lower == "maxdec" ||
            lower == "turnrate" || lower == "sightdistance" || lower == "canmove" ||
            lower == "canattack" || lower == "builder") {
            hasUnitDefField = true;
        }
        if (lower == "health") hasHealth = true;
        if (lower == "name") hasName = true;
        if (lower == "featuredead" || lower == "geothermal" || lower == "noselect" ||
            lower == "autoreclaimable") {
            hasFeatureField = true;
        }
    }
    if (hasWeaponType) return DefKind::WeaponDefs;
    if (hasFeatureField) return DefKind::FeatureDefs;
    if (hasUnitDefField || (hasHealth && hasName)) return DefKind::UnitDef;
    if (pathBase.find("weapon") != std::string::npos) return DefKind::WeaponDefs;
    if (pathBase.find("feature") != std::string::npos) return DefKind::FeatureDefs;
    (void)content;
    return DefKind::None;
}

// ---------------------------------------------------------------------------
// Filesystem/project helpers
// ---------------------------------------------------------------------------

bool readTextFile(const fs::path& path, std::string& out) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return false;
    std::ostringstream buffer;
    buffer << input.rdbuf();
    out = buffer.str();
    return true;
}

bool pathExistsCaseInsensitive(const std::string& rootDirectory, const std::string& relative) {
    if (rootDirectory.empty() || relative.empty()) return false;
    std::error_code ec;
    fs::path current(rootDirectory);
    if (!fs::is_directory(current, ec)) return false;
    const std::string normalized = replaceBackslashes(relative);
    size_t start = 0;
    while (start <= normalized.size()) {
        const size_t slash = normalized.find('/', start);
        const std::string component = slash == std::string::npos
                                          ? normalized.substr(start)
                                          : normalized.substr(start, slash - start);
        start = slash == std::string::npos ? normalized.size() + 1 : slash + 1;
        if (component.empty() || component == ".") continue;
        if (component == "..") return false;
        const fs::path direct = current / component;
        if (fs::exists(direct, ec)) {
            current = direct;
            continue;
        }
        bool found = false;
        fs::directory_iterator it(current, ec);
        const fs::directory_iterator end;
        if (ec) return false;
        const std::string wanted = toLower(component);
        for (; it != end; it.increment(ec)) {
            if (ec) break;
            const std::string name = it->path().filename().string();
            if (toLower(name) == wanted) {
                current = it->path();
                found = true;
                break;
            }
        }
        if (!found) return false;
    }
    return fs::exists(current, ec);
}

std::optional<fs::path> findChildDirectoryCaseInsensitive(const fs::path& root,
                                                          const std::string& name) {
    std::error_code ec;
    if (!fs::is_directory(root, ec)) return std::nullopt;
    const fs::path direct = root / name;
    if (fs::is_directory(direct, ec)) return direct;
    const std::string wanted = toLower(name);
    for (const auto& entry : fs::directory_iterator(root, ec)) {
        if (ec) break;
        if (!entry.is_directory(ec)) continue;
        if (toLower(entry.path().filename().string()) == wanted) return entry.path();
    }
    return std::nullopt;
}

bool workspaceHasFieldIdentifier(const ScriptingState& scripting, const std::string& fieldLower) {
    for (const ScriptFile& file : scripting.files) {
        const std::string lowerPath = toLower(replaceBackslashes(file.path));
        const bool unitFile = file.kind == ScriptFileKind::UnitDef ||
                              lowerPath.find("units/") != std::string::npos ||
                              lowerPath.find("unitdef") != std::string::npos;
        if (!unitFile) continue;
        const std::vector<LuaToken> tokens = tokenizeLua(file.content);
        for (const LuaToken& token : tokens) {
            if (token.kind == LuaTokenKind::Identifier && toLower(token.text) == fieldLower) {
                return true;
            }
        }
    }
    return false;
}

bool workspaceHasUnitDefFile(const ScriptingState& scripting) {
    for (const ScriptFile& file : scripting.files) {
        if (file.kind == ScriptFileKind::UnitDef) return true;
        const std::string lowerPath = toLower(replaceBackslashes(file.path));
        if (lowerPath.find("units/") != std::string::npos ||
            lowerPath.find("unitdef") != std::string::npos) {
            return true;
        }
    }
    return false;
}

struct ValidationResources {
    const Model* model = nullptr;
    const ScriptingState* scripting = nullptr;
    std::string targetDir;

    bool moveDefsLoaded = false;
    std::unordered_set<std::string> moveDefNames;
    bool weaponNamesLoaded = false;
    std::unordered_set<std::string> weaponNames;
};

std::unordered_set<std::string> collectProjectMoveDefNames(const std::string& targetDirectory) {
    std::unordered_set<std::string> names;
    if (targetDirectory.empty()) return names;
    std::error_code ec;
    const fs::path root(targetDirectory);
    if (!fs::is_directory(root, ec)) return names;

    int filesRead = 0;
    fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec);
    const fs::recursive_directory_iterator end;
    if (ec) return names;
    while (it != end && filesRead < 400) {
        if (ec) break;
        const fs::directory_entry& entry = *it;
        if (entry.is_directory(ec)) {
            const std::string dirName = toLower(entry.path().filename().string());
            if (dirName == ".git" || dirName == ".rme_backups" || dirName == "node_modules") {
                it.disable_recursion_pending();
            }
            it.increment(ec);
            continue;
        }
        if (!entry.is_regular_file(ec)) {
            it.increment(ec);
            continue;
        }
        const fs::path path = entry.path();
        const std::string fileNameLower = toLower(path.filename().string());
        if (!endsWithIgnoreCase(fileNameLower, ".lua")) {
            it.increment(ec);
            continue;
        }
        const std::string relLower = toLower(fs::relative(path, root, ec).generic_string());
        if (ec) ec.clear();
        const bool nameLooksMovedef = startsWithIgnoreCase(fileNameLower, "movedef");
        const bool inGamedata =
            relLower.rfind("gamedata/", 0) == 0 || relLower.find("/gamedata/") != std::string::npos;
        if (!nameLooksMovedef && !inGamedata) {
            it.increment(ec);
            continue;
        }
        std::string content;
        if (!readTextFile(path, content)) {
            it.increment(ec);
            continue;
        }
        const std::string lowerContent = toLower(content);
        if (!nameLooksMovedef && lowerContent.find("movedef") == std::string::npos &&
            lowerContent.find("movementclass") == std::string::npos) {
            it.increment(ec);
            continue;
        }
        ++filesRead;
        const std::vector<LuaToken> tokens = tokenizeLua(content);
        for (size_t i = 0; i < tokens.size(); ++i) {
            const LuaToken& token = tokens[i];
            if (token.kind == LuaTokenKind::Identifier && toLower(token.text) == "name" &&
                i + 2 < tokens.size() && tokens[i + 1].text == "=" &&
                tokens[i + 2].kind == LuaTokenKind::String) {
                std::string value;
                if (decodeLuaStringToken(tokens[i + 2].text, value) && !value.empty()) {
                    names.insert(toLower(value));
                }
            }
            if (token.kind == LuaTokenKind::Symbol && token.text == "[" && i + 4 < tokens.size() &&
                tokens[i + 1].kind == LuaTokenKind::String && tokens[i + 2].text == "]" &&
                tokens[i + 3].text == "=" && tokens[i + 4].text == "{") {
                std::string value;
                if (decodeLuaStringToken(tokens[i + 1].text, value) && !value.empty()) {
                    names.insert(toLower(value));
                }
            }
            if (token.kind == LuaTokenKind::Identifier && i + 2 < tokens.size() &&
                tokens[i + 1].kind == LuaTokenKind::Symbol && tokens[i + 1].text == "=" &&
                tokens[i + 2].kind == LuaTokenKind::Symbol && tokens[i + 2].text == "{") {
                if (i > 0 && (tokens[i - 1].text == "{" || tokens[i - 1].text == "," ||
                              tokens[i - 1].text == ";")) {
                    const std::string key = toLower(token.text);
                    if (key != "movedefs" && key != "movedef" && key != "name" &&
                        key != "description") {
                        names.insert(key);
                    }
                }
            }
        }
        it.increment(ec);
    }
    return names;
}

void collectReturnDefinitionKeys(const std::string& content, DefKind kind,
                                 std::unordered_set<std::string>& out) {
    if (kind != DefKind::WeaponDefs && kind != DefKind::UnitDef &&
        kind != DefKind::FeatureDefs) {
        return;
    }
    const LuaDocument doc = buildLuaDocument(content);
    const FileDefinitions defs = analyzeDefinitions(doc, kind);
    for (const DefKey& key : defs.mapKeys) {
        if (!key.key.empty()) out.insert(toLower(key.key));
    }
}

std::unordered_set<std::string> collectWeaponNames(const ValidationResources& res) {
    std::unordered_set<std::string> names;
    if (res.scripting != nullptr) {
        for (const ScriptFile& file : res.scripting->files) {
            const std::string lowerPath = toLower(replaceBackslashes(file.path));
            const bool weaponFile = file.kind == ScriptFileKind::WeaponDefs ||
                                    lowerPath.find("/weapons/") != std::string::npos ||
                                    lowerPath.rfind("weapons/", 0) == 0;
            if (!weaponFile) continue;
            collectReturnDefinitionKeys(file.content, DefKind::WeaponDefs, names);
        }
    }
    if (!res.targetDir.empty()) {
        const auto weaponsDir = findChildDirectoryCaseInsensitive(fs::path(res.targetDir), "weapons");
        if (weaponsDir.has_value()) {
            std::error_code ec;
            int filesRead = 0;
            fs::recursive_directory_iterator it(*weaponsDir,
                                                fs::directory_options::skip_permission_denied, ec);
            const fs::recursive_directory_iterator end;
            while (!ec && it != end && filesRead < 300) {
                if (it->is_regular_file(ec) &&
                    endsWithIgnoreCase(it->path().filename().string(), ".lua")) {
                    std::string content;
                    if (readTextFile(it->path(), content)) {
                        collectReturnDefinitionKeys(content, DefKind::WeaponDefs, names);
                        ++filesRead;
                    }
                }
                it.increment(ec);
            }
        }
    }
    return names;
}

const std::unordered_set<std::string>& moveDefNamesFor(ValidationResources& res) {
    if (!res.moveDefsLoaded) {
        res.moveDefsLoaded = true;
        res.moveDefNames = collectProjectMoveDefNames(res.targetDir);
    }
    return res.moveDefNames;
}

const std::unordered_set<std::string>& weaponNamesFor(ValidationResources& res) {
    if (!res.weaponNamesLoaded) {
        res.weaponNamesLoaded = true;
        res.weaponNames = collectWeaponNames(res);
    }
    return res.weaponNames;
}

// ---------------------------------------------------------------------------
// Piece references
// ---------------------------------------------------------------------------

void scanPieceReferences(const LuaDocument& doc, const Model& model, const std::string& path,
                         std::vector<Diagnostic>& out) {
    std::unordered_set<std::string> pieceNames;
    for (const Piece& piece : model.pieces) {
        if (!piece.name.empty()) pieceNames.insert(toLower(piece.name));
    }
    const std::vector<LuaToken>& tokens = doc.tokens;
    for (size_t i = 0; i < tokens.size(); ++i) {
        const LuaToken& token = tokens[i];
        if (token.kind != LuaTokenKind::Identifier || token.text != "piece") continue;
        if (i > 0 && (tokens[i - 1].text == "." || tokens[i - 1].text == ":")) continue;
        if (i > 0 && tokens[i - 1].kind == LuaTokenKind::Keyword &&
            tokens[i - 1].text == "function") {
            continue;
        }
        size_t argIndex = kNpos;
        if (i + 2 < tokens.size() && tokens[i + 1].text == "(" &&
            tokens[i + 2].kind == LuaTokenKind::String) {
            argIndex = i + 2;
        } else if (i + 1 < tokens.size() && tokens[i + 1].kind == LuaTokenKind::String) {
            argIndex = i + 1;
        }
        if (argIndex == kNpos) continue;
        if (tokens[argIndex].malformed) continue;
        std::string pieceName;
        if (!decodeLuaStringToken(tokens[argIndex].text, pieceName)) continue;
        if (pieceName.empty()) continue;
        if (pieceNames.find(toLower(pieceName)) == pieceNames.end()) {
            addFileError(out, path, token.line,
                         "piece '" + pieceName + "' not found in model");
        }
    }
}

// ---------------------------------------------------------------------------
// UnitDef / WeaponDef / FeatureDef compatibility checks
// ---------------------------------------------------------------------------

bool isValidCollisionTypeName(const std::string& raw) {
    const std::string lower = toLower(trimText(raw));
    return lower == "box" || lower == "sphere" || lower == "ellipsoid" ||
           lower == "cylinder" || lower == "cylinderx" || lower == "cylindery" ||
           lower == "cylinderz";
}

const char* const kKnownWeaponTypes[] = {
    "Cannon",         "LaserCannon",    "BeamLaser",        "MissileLauncher",
    "TorpedoLauncher", "StarburstLauncher", "AircraftBomb", "Flame",
    "LightningCannon", "Melee",          "DGun",             "EmgCannon",
    "Rifle",          "Shield",          "LargeBeamLaser",   "NoWeapon",
    "NOWEAPON",
};

bool isKnownWeaponType(const std::string& value) {
    for (const char* type : kKnownWeaponTypes) {
        if (value == type) return true;
    }
    return false;
}

std::string collisionTypeList() {
    return "Box, Sphere, Ellipsoid, CylinderX/Y/Z";
}

void validateCollisionTypeField(const LuaDocument&, const LuaField& field,
                                const std::string& path, const std::string& label,
                                std::vector<Diagnostic>& out) {
    if (field.value.kind == LuaValue::Kind::Identifier ||
        field.value.kind == LuaValue::Kind::Other) {
        return;
    }
    if (field.value.kind != LuaValue::Kind::String) {
        addFileError(out, path, field.line,
                     label + " field '" + field.key + "' must be a string");
        return;
    }
    if (!isValidCollisionTypeName(field.value.text)) {
        addFileError(out, path, field.line,
                     label + " field '" + field.key + "' has invalid value '" +
                         field.value.text + "' (supported: " + collisionTypeList() + ")");
    }
}

bool objectNameInvalidReason(const std::string& value, std::string& reason) {
    if (value.empty()) {
        reason = "must not be empty";
        return true;
    }
    if (value.find('/') != std::string::npos || value.find('\\') != std::string::npos) {
        reason = "must not contain path separators";
        return true;
    }
    if (value == "." || value == ".." || startsWithIgnoreCase(value, "..")) {
        reason = "must not be a path traversal";
        return true;
    }
    if (value.find(':') != std::string::npos) {
        reason = "must be a plain base file name";
        return true;
    }
    return false;
}

void validateObjectNameField(const LuaDocument&, const LuaField& field,
                             const std::string& path, ValidationResources& res,
                             const std::string& label, std::vector<Diagnostic>& out) {
    if (field.value.kind == LuaValue::Kind::Identifier ||
        field.value.kind == LuaValue::Kind::Other) {
        return;
    }
    if (field.value.kind != LuaValue::Kind::String) {
        addFileError(out, path, field.line,
                     label + " field '" + field.key + "' must be a string");
        return;
    }
    const std::string& value = field.value.text;
    std::string reason;
    if (objectNameInvalidReason(value, reason)) {
        addFileError(out, path, field.line,
                     label + " field '" + field.key + "' value '" + value +
                         "' is invalid: " + reason);
        return;
    }
    if (!res.targetDir.empty()) {
        if (!pathExistsCaseInsensitive(res.targetDir, "objects3d/" + value)) {
            addFileWarning(out, path, field.line,
                           label + " objectname '" + value +
                               "' not found in target project objects3d/");
        }
    }
}

bool hasUnsafeScriptPath(const std::string& raw, std::string& reason) {
    if (raw.empty()) {
        reason = "must not be empty";
        return true;
    }
    const std::string norm = replaceBackslashes(raw);
    if (!norm.empty() && norm.front() == '/') {
        reason = "absolute paths are not allowed";
        return true;
    }
    if (norm.size() >= 2 && std::isalpha(static_cast<unsigned char>(norm[0])) &&
        norm[1] == ':') {
        reason = "drive/absolute paths are not allowed";
        return true;
    }
    size_t start = 0;
    while (start <= norm.size()) {
        const size_t slash = norm.find('/', start);
        const std::string comp = slash == std::string::npos ? norm.substr(start)
                                                             : norm.substr(start, slash - start);
        start = slash == std::string::npos ? norm.size() + 1 : slash + 1;
        if (comp == "..") {
            reason = "path must not contain '..'";
            return true;
        }
    }
    if (!endsWithIgnoreCase(norm, ".lua")) {
        reason = "must end in .lua";
        return true;
    }
    return false;
}

bool workspaceHasUnitScriptMatch(const ScriptingState& scripting, const std::string& scriptValue) {
    std::string rel = replaceBackslashes(scriptValue);
    while (!rel.empty() && rel.front() == '/') rel.erase(rel.begin());
    if (startsWithIgnoreCase(rel, "scripts/")) rel.erase(0, 8);
    const std::string canonical = toLower("scripts/" + rel);
    const std::string bare = toLower(rel);
    const std::string wantedBase = toLower(baseNameOf(rel));
    for (const ScriptFile& file : scripting.files) {
        const std::string filePath = toLower(replaceBackslashes(file.path));
        if (filePath == canonical || filePath == bare) return true;
        const bool underScripts = filePath.rfind("scripts/", 0) == 0;
        if ((file.kind == ScriptFileKind::UnitScript || underScripts) &&
            toLower(baseNameOf(filePath)) == wantedBase) {
            return true;
        }
    }
    return false;
}

void validateScriptField(const LuaDocument&, const LuaField& field, const std::string& path,
                         ValidationResources& res, const std::string& label,
                         std::vector<Diagnostic>& out) {
    if (field.value.kind == LuaValue::Kind::Identifier ||
        field.value.kind == LuaValue::Kind::Other) {
        return;
    }
    if (field.value.kind != LuaValue::Kind::String) {
        addFileError(out, path, field.line,
                     label + " field '" + field.key + "' must be a string");
        return;
    }
    const std::string& raw = field.value.text;
    std::string reason;
    if (hasUnsafeScriptPath(raw, reason)) {
        addFileError(out, path, field.line,
                     label + " field '" + field.key + "' value '" + raw +
                         "' is unsafe: " + reason +
                         " (script is relative to scripts/ and must end in .lua)");
        return;
    }
    const std::string norm = replaceBackslashes(raw);
    if (startsWithIgnoreCase(norm, "scripts/")) {
        addFileWarning(out, path, field.line,
                       label + " field '" + field.key +
                           "' should be relative to scripts/ without leading 'scripts/'");
    }
    if (res.scripting == nullptr || res.scripting->files.empty()) return;
    if (workspaceHasUnitScriptMatch(*res.scripting, raw)) return;
    bool inProject = false;
    if (!res.targetDir.empty()) {
        std::string rel = norm;
        if (startsWithIgnoreCase(rel, "scripts/")) rel.erase(0, 8);
        inProject = pathExistsCaseInsensitive(res.targetDir, "scripts/" + rel) ||
                    pathExistsCaseInsensitive(res.targetDir, "scripts/" + baseNameOf(rel));
    }
    if (!inProject) {
        addFileError(out, path, field.line,
                     label + " field '" + field.key + "' references script '" + raw +
                         "' not found in workspace or target project scripts/");
    }
}

void validateMovementClassField(const LuaDocument&, const LuaField& field,
                                const std::string& path, ValidationResources& res,
                                const std::string& label, std::vector<Diagnostic>& out) {
    if (field.value.kind != LuaValue::Kind::String) return;
    const std::string& value = field.value.text;
    if (value.empty() || res.targetDir.empty()) return;
    const std::unordered_set<std::string>& names = moveDefNamesFor(res);
    if (names.empty()) return;
    if (names.find(toLower(value)) == names.end()) {
        addFileError(out, path, field.line,
                     "movementClass '" + value + "' not found in project move definitions");
        (void)label;
    }
}

bool isWeaponEntryExcludedKey(const std::string& lowerKey) {
    static const char* const kExcluded[] = {
        "badtargetcategory", "onlytargetcategory", "soundstart", "soundhit",
        "soundstartvolume", "soundhitvolume", "cegtag", "explosiongenerator",
        "smoketrail", "sweepfire", "maindir", "maxangledif", "targetable",
    };
    for (const char* key : kExcluded) {
        if (lowerKey == key) return true;
    }
    return false;
}

struct WeaponCandidate {
    std::string name;
    int line = 1;
};

void walkWeaponsTable(const LuaDocument& doc, size_t tableIndex, int depth, bool topLevel,
                      std::vector<WeaponCandidate>& explicitNames,
                      std::vector<WeaponCandidate>& looseNames) {
    if (depth > 5 || tableIndex >= doc.tables.size()) return;
    const LuaTable& table = doc.tables[tableIndex];
    for (const LuaField& field : table.fields) {
        const std::string keyLower = field.hasKey ? toLower(field.key) : std::string();
        if (field.value.kind == LuaValue::Kind::String) {
            if (field.hasKey &&
                (keyLower == "def" || keyLower == "weapon" || keyLower == "weaponname" ||
                 keyLower == "name")) {
                explicitNames.push_back({field.value.text, field.valueLine});
            } else if (!field.hasKey) {
                looseNames.push_back({field.value.text, field.valueLine});
            } else if (topLevel && !isWeaponEntryExcludedKey(keyLower)) {
                looseNames.push_back({field.value.text, field.valueLine});
            }
        } else if (field.value.kind == LuaValue::Kind::Table) {
            const auto it = doc.tableByOpen.find(field.value.tableOpen);
            if (it != doc.tableByOpen.end()) {
                walkWeaponsTable(doc, it->second, depth + 1, false, explicitNames, looseNames);
            }
        }
    }
}

void validateWeaponsField(const LuaDocument& doc, const LuaField& field, const std::string& path,
                          ValidationResources& res, std::vector<Diagnostic>& out) {
    if (field.value.kind == LuaValue::Kind::Table) {
        const auto it = doc.tableByOpen.find(field.value.tableOpen);
        if (it == doc.tableByOpen.end()) return;
        std::vector<WeaponCandidate> explicitNames;
        std::vector<WeaponCandidate> looseNames;
        walkWeaponsTable(doc, it->second, 0, true, explicitNames, looseNames);
        const std::vector<WeaponCandidate>& chosen =
            !explicitNames.empty() ? explicitNames : looseNames;
        if (chosen.empty()) return;
        const std::unordered_set<std::string>& known = weaponNamesFor(res);
        if (known.empty()) return;
        std::unordered_set<std::string> reported;
        for (const WeaponCandidate& candidate : chosen) {
            if (candidate.name.empty()) continue;
            const std::string lower = toLower(candidate.name);
            if (known.find(lower) != known.end()) continue;
            if (!reported.insert(lower).second) continue;
            addFileWarning(out, path, candidate.line,
                           "UnitDef references weapon '" + candidate.name +
                               "' not found in WeaponDefs");
        }
    }
}

void validateNumericField(const LuaField& field, const std::string& path,
                          const std::string& label, const char* rule, double threshold,
                          bool strictly, std::vector<Diagnostic>& out) {
    if (field.value.kind != LuaValue::Kind::Number) return;
    const double value = field.value.number;
    const bool bad = strictly ? !(value > threshold) : !(value >= threshold);
    if (bad) {
        std::ostringstream os;
        os << label << " field '" << field.key << "' must be " << rule << " (got "
           << formatNumber(value) << ")";
        addFileError(out, path, field.line, os.str());
    }
}

void validateUnitDefTable(const LuaDocument& doc, size_t tableIndex, const std::string& path,
                          ValidationResources& res, const std::string& label,
                          std::vector<Diagnostic>& out) {
    const LuaTable& table = doc.tables[tableIndex];
    for (const LuaField& field : table.fields) {
        if (!field.hasKey) continue;
        const std::string lower = toLower(field.key);
        if (lower == "health") {
            validateNumericField(field, path, label, "> 0", 0.0, true, out);
        } else if (lower == "metalcost" || lower == "energycost") {
            validateNumericField(field, path, label, ">= 0", 0.0, false, out);
        } else if (lower == "buildtime") {
            validateNumericField(field, path, label, "> 0", 0.0, true, out);
        } else if (lower == "footprintx" || lower == "footprintz") {
            validateNumericField(field, path, label, ">= 1", 1.0, false, out);
        } else if (lower == "sightdistance" || lower == "speed" || lower == "rspeed" ||
                   lower == "maxacc" || lower == "maxdec" || lower == "turnrate") {
            validateNumericField(field, path, label, ">= 0", 0.0, false, out);
        }
        if (lower == "objectname") {
            validateObjectNameField(doc, field, path, res, label, out);
        } else if (lower == "script") {
            validateScriptField(doc, field, path, res, label, out);
        } else if (lower == "collisionvolumetype" || lower == "selectionvolumetype") {
            validateCollisionTypeField(doc, field, path, label, out);
        } else if (lower == "movementclass") {
            validateMovementClassField(doc, field, path, res, label, out);
        } else if (lower == "weapons") {
            validateWeaponsField(doc, field, path, res, out);
        }
    }
}

void validateWeaponDefTable(const LuaDocument& doc, size_t tableIndex, const std::string& path,
                            ValidationResources& res, std::vector<Diagnostic>& out) {
    const LuaTable& table = doc.tables[tableIndex];
    for (const LuaField& field : table.fields) {
        if (!field.hasKey) continue;
        const std::string lower = toLower(field.key);
        if (lower == "weapontype") {
            if (field.value.kind == LuaValue::Kind::String) {
                if (!isKnownWeaponType(field.value.text)) {
                    addFileWarning(out, path, field.line,
                                   "Unknown weaponType '" + field.value.text +
                                       "' (expected one of Cannon, LaserCannon, BeamLaser, "
                                       "MissileLauncher, TorpedoLauncher, StarburstLauncher, "
                                       "AircraftBomb, Flame, LightningCannon, Melee, DGun, "
                                       "EmgCannon, Rifle, Shield, NoWeapon)");
                }
            } else if (field.value.kind == LuaValue::Kind::Identifier ||
                       field.value.kind == LuaValue::Kind::Other) {
                // Computed value: cannot verify statically.
            } else {
                addFileWarning(out, path, field.line,
                               "Unknown weaponType value (weaponType must be a string)");
            }
        } else if (lower == "range") {
            validateNumericField(field, path, "WeaponDef", ">= 0", 0.0, false, out);
        } else if (lower == "reloadtime") {
            validateNumericField(field, path, "WeaponDef", "> 0", 0.0, true, out);
        } else if (lower == "weaponvelocity" || lower == "areaofeffect") {
            validateNumericField(field, path, "WeaponDef", ">= 0", 0.0, false, out);
        } else if (lower == "collisionvolumetype" || lower == "selectionvolumetype") {
            validateCollisionTypeField(doc, field, path, "WeaponDef", out);
        }
    }
    (void)res;
}

void validateFeatureDefTable(const LuaDocument& doc, size_t tableIndex, const std::string& path,
                             ValidationResources& res, std::vector<Diagnostic>& out) {
    const LuaTable& table = doc.tables[tableIndex];
    for (const LuaField& field : table.fields) {
        if (!field.hasKey) continue;
        const std::string lower = toLower(field.key);
        if (lower == "health") {
            validateNumericField(field, path, "FeatureDef", ">= 0", 0.0, false, out);
        } else if (lower == "footprintx" || lower == "footprintz") {
            validateNumericField(field, path, "FeatureDef", ">= 1", 1.0, false, out);
        } else if (lower == "metal" || lower == "energy") {
            validateNumericField(field, path, "FeatureDef", ">= 0", 0.0, false, out);
        } else if (lower == "collisionvolumetype" || lower == "selectionvolumetype") {
            validateCollisionTypeField(doc, field, path, "FeatureDef", out);
        }
    }
    (void)res;
}

void checkDuplicateFields(const LuaTable& table, const std::string& path,
                          const std::string& description, std::vector<Diagnostic>& out) {
    std::unordered_map<std::string, int> seen;
    for (const LuaField& field : table.fields) {
        if (!field.hasKey) continue;
        const std::string keyLower = toLower(field.key);
        const auto it = seen.find(keyLower);
        if (it != seen.end()) {
            addFileError(out, path, field.line,
                         "duplicate " + description + " '" + field.key +
                             "' (first defined at line " + std::to_string(it->second) + ")");
        } else {
            seen.emplace(keyLower, field.line);
        }
    }
}

std::string fieldLineName(DefKind kind) {
    switch (kind) {
        case DefKind::UnitDef: return "UnitDef";
        case DefKind::WeaponDefs: return "WeaponDef";
        case DefKind::FeatureDefs: return "FeatureDef";
        case DefKind::Collision: return "UnitDef";
        case DefKind::None: break;
    }
    return "UnitDef";
}

void validateDefinitions(const LuaDocument& doc, DefKind kind, const std::string& path,
                         ValidationResources& res, std::vector<Diagnostic>& out) {
    if (kind == DefKind::None) return;
    const FileDefinitions defs = analyzeDefinitions(doc, kind);
    if (defs.returnedTableIndex == kNpos) return;

    std::unordered_set<size_t> duplicateChecked;
    if (defs.returnedDirect) {
        checkDuplicateFields(doc.tables[defs.returnedTableIndex], path, "field", out);
        duplicateChecked.insert(defs.returnedTableIndex);
    } else if (!defs.mapKeys.empty() || !defs.definitionTables.empty()) {
        // The returned map keys are definition identifiers in Recoil
        // (case-insensitive identifiers); duplicate keys are never useful.
        checkDuplicateFields(doc.tables[defs.returnedTableIndex], path, "definition key", out);
        duplicateChecked.insert(defs.returnedTableIndex);
    }
    for (size_t tableIndex : defs.definitionTables) {
        if (tableIndex >= doc.tables.size()) continue;
        if (duplicateChecked.insert(tableIndex).second) {
            checkDuplicateFields(doc.tables[tableIndex], path, "field", out);
        }
        switch (kind) {
            case DefKind::UnitDef:
            case DefKind::Collision:
                validateUnitDefTable(doc, tableIndex, path, res, fieldLineName(kind), out);
                break;
            case DefKind::WeaponDefs:
                validateWeaponDefTable(doc, tableIndex, path, res, out);
                break;
            case DefKind::FeatureDefs:
                validateFeatureDefTable(doc, tableIndex, path, res, out);
                break;
            case DefKind::None:
                break;
        }
    }
}

void validateLuaBufferImpl(const Model& model, const ScriptingState& scripting,
                           const std::string& path, const std::string& content,
                           ValidationResources& res, std::vector<Diagnostic>& out) {
    const LuaSyntaxResult syntax = parseLuaSyntax(content);
    if (!syntax.ok) {
        for (const LuaSyntaxError& error : syntax.errors) {
            addFileError(out, path, error.line, error.message);
        }
        return;
    }

    LuaDocument doc = buildLuaDocument(content);
    scanPieceReferences(doc, model, path, out);
    const DefKind kind = detectDefKind(path, scripting, doc.tokens, content);
    validateDefinitions(doc, kind, path, res, out);
}

// ---------------------------------------------------------------------------
// Configuration / model checks
// ---------------------------------------------------------------------------

UnitConfig effectiveConfigFor(const Model& model, const ScriptingState& scripting) {
    if (&model.scripting == &scripting) return effectiveUnitConfig(model);
    UnitConfig config = scripting.unit;
    if (!scripting.initialized) {
        const export_detail::ExportIdentity id =
            export_detail::resolveExportIdentity(model, false);
        config.internalName = id.unitName;
        config.displayName = id.humanName;
        config.modelName = id.objectName;
        config.scriptName = id.scriptLuaPath;
    }
    if (trimText(config.internalName).empty()) {
        config.internalName = effectiveUnitId(model);
    }
    if (trimText(config.displayName).empty()) {
        config.displayName = effectiveUnitDisplayName(model);
    }
    if (trimText(config.modelName).empty()) {
        config.modelName = export_detail::resolveExportIdentity(model, false).objectName;
    }
    if (trimText(config.scriptName).empty()) {
        config.scriptName = export_detail::resolveExportIdentity(model, false).scriptLuaPath;
    }
    return config;
}

void validateUnitConfigValues(const UnitConfig& config, std::vector<Diagnostic>& out) {
    auto checkPositive = [&](float value, const char* field, bool strictlyPositive) {
        if (!std::isfinite(value) || (strictlyPositive ? !(value > 0.0f) : !(value >= 0.0f))) {
            std::ostringstream os;
            os << "model: UnitDef field '" << field << "' must be "
               << (strictlyPositive ? "> 0" : ">= 0") << " (got " << formatNumber(value) << ")";
            out.push_back(Diagnostic::error(os.str()));
        }
    };
    auto checkFootprint = [&](int value, const char* field) {
        if (value < 1) {
            out.push_back(Diagnostic::error("model: UnitDef field '" + std::string(field) +
                                            "' must be >= 1 (got " + std::to_string(value) + ")"));
        }
    };
    checkPositive(config.health, "health", true);
    checkPositive(config.metalCost, "metalCost", false);
    checkPositive(config.energyCost, "energyCost", false);
    checkPositive(config.buildTime, "buildTime", true);
    checkFootprint(config.footprintX, "footprintX");
    checkFootprint(config.footprintZ, "footprintZ");
    checkPositive(config.sightDistance, "sightDistance", false);
    checkPositive(config.speed, "speed", false);
    checkPositive(config.rSpeed, "rSpeed", false);
    checkPositive(config.maxAcc, "maxAcc", false);
    checkPositive(config.maxDec, "maxDec", false);
    checkPositive(config.turnRate, "turnRate", false);
}

void validateConfigObjectAndScript(const UnitConfig& config, ValidationResources& res,
                                   std::vector<Diagnostic>& out) {
    const std::string modelName = trimText(config.modelName);
    if (!modelName.empty()) {
        std::string reason;
        if (objectNameInvalidReason(modelName, reason)) {
            out.push_back(Diagnostic::error("model: UnitDef field 'objectname' value '" +
                                            modelName + "' is invalid: " + reason));
        } else if (!res.targetDir.empty()) {
            ExportSettings defaultSettings;
            const ExportSettings& es =
                res.model != nullptr ? res.model->exportSettings : defaultSettings;
            bool exists = pathExistsCaseInsensitive(res.targetDir, "objects3d/" + modelName);
            if (!exists && !trimText(es.modelRelativePath).empty()) {
                exists = pathExistsCaseInsensitive(res.targetDir, es.modelRelativePath);
            }
            if (!exists) {
                out.push_back(Diagnostic::warning(
                    "model: object file '" + modelName +
                    "' not found in target project objects3d/"));
            }
        }
    }

    const std::string scriptName = trimText(config.scriptName);
    if (!scriptName.empty()) {
        std::string reason;
        if (hasUnsafeScriptPath(scriptName, reason)) {
            out.push_back(Diagnostic::error("model: UnitDef field 'script' value '" + scriptName +
                                            "' is unsafe: " + reason +
                                            " (script is relative to scripts/ and must end in .lua)"));
        } else if (!res.scripting->files.empty() &&
                   !workspaceHasUnitScriptMatch(*res.scripting, scriptName)) {
            bool inProject = false;
            if (!res.targetDir.empty()) {
                std::string rel = replaceBackslashes(scriptName);
                if (startsWithIgnoreCase(rel, "scripts/")) rel.erase(0, 8);
                inProject = pathExistsCaseInsensitive(res.targetDir, "scripts/" + rel) ||
                            pathExistsCaseInsensitive(res.targetDir,
                                                      "scripts/" + baseNameOf(rel));
            }
            if (!inProject) {
                out.push_back(Diagnostic::error(
                    "model: UnitDef field 'script' references script '" + scriptName +
                    "' not found in workspace or target project scripts/"));
            }
        }
    }
}

void validateModelTextures(const Model& model, const std::string& targetDir,
                           std::vector<Diagnostic>& out) {
    std::vector<std::string> references;
    if (!model.texture1.empty()) references.push_back(model.texture1);
    if (!model.texture2.empty()) references.push_back(model.texture2);
    for (const Material& material : model.materials) {
        if (!material.colorTexture.empty()) references.push_back(material.colorTexture);
        if (!material.otherTexture.empty()) references.push_back(material.otherTexture);
    }
    std::unordered_set<std::string> reported;
    for (const std::string& reference : references) {
        if (reference.empty()) continue;
        const std::string lower = toLower(reference);
        if (!reported.insert(lower).second) continue;
        bool found = findTexture(model, reference) != nullptr;
        if (!found && !targetDir.empty()) {
            const std::string norm = replaceBackslashes(reference);
            std::string base = baseNameOf(norm);
            if (base.empty()) base = norm;
            std::vector<std::string> candidates;
            candidates.push_back(norm);
            candidates.push_back("unittextures/" + base);
            if (!model.exportSettings.textureDir.empty()) {
                candidates.push_back(
                    replaceBackslashes(model.exportSettings.textureDir) + "/" + base);
            }
            for (const std::string& candidate : candidates) {
                if (pathExistsCaseInsensitive(targetDir, candidate)) {
                    found = true;
                    break;
                }
            }
        }
        if (!found) {
            out.push_back(Diagnostic::error("model: texture '" + reference +
                                            "' not found in model assets or target project"));
        }
    }
}

} // namespace

std::vector<Diagnostic> validateLuaBuffer(const Model& model, const ScriptingState& scripting,
                                          const std::string& path, const std::string& content) {
    std::vector<Diagnostic> out;
    ValidationResources res;
    res.model = &model;
    res.scripting = &scripting;
    res.targetDir = scripting.generator.targetGameDirectory;
    validateLuaBufferImpl(model, scripting, path, content, res, out);
    return out;
}

std::vector<Diagnostic> validateScriptConfiguration(const Model& model,
                                                    const ScriptingState& scripting,
                                                    const std::string& gameProjectDirectory) {
    std::vector<Diagnostic> out;

    const std::string targetDir =
        !gameProjectDirectory.empty() ? gameProjectDirectory
                                       : scripting.generator.targetGameDirectory;

    ValidationResources res;
    res.model = &model;
    res.scripting = &scripting;
    res.targetDir = targetDir;

    // Model structure diagnostics (duplicate piece ids/names, etc.).
    for (const ValidationIssue& issue : validateModel(model)) {
        if (issue.severity == Severity::Info) continue;
        out.push_back({issue.severity, "model: " + issue.message});
    }
    for (const auto& [pieceId, role] : scripting.pieceRoles) {
        (void)role;
        if (model.findPiece(pieceId) == nullptr) {
            out.push_back(Diagnostic::warning(
                "model: piece role assignment references missing piece " +
                std::to_string(pieceId)));
        }
    }

    const UnitConfig config = effectiveConfigFor(model, scripting);
    validateUnitConfigValues(config, out);
    if (!workspaceHasUnitDefFile(scripting)) {
        validateConfigObjectAndScript(config, res, out);
    } else {
        if (!workspaceHasFieldIdentifier(scripting, "objectname")) {
            const std::string modelName = trimText(config.modelName);
            if (!modelName.empty()) {
                std::string reason;
                if (objectNameInvalidReason(modelName, reason)) {
                    out.push_back(Diagnostic::error(
                        "model: UnitDef field 'objectname' value '" + modelName +
                        "' is invalid: " + reason));
                } else if (!targetDir.empty()) {
                    bool exists = pathExistsCaseInsensitive(targetDir, "objects3d/" + modelName);
                    if (!exists && !trimText(model.exportSettings.modelRelativePath).empty()) {
                        exists = pathExistsCaseInsensitive(
                            targetDir, model.exportSettings.modelRelativePath);
                    }
                    if (!exists) {
                        out.push_back(Diagnostic::warning(
                            "model: object file '" + modelName +
                            "' not found in target project objects3d/"));
                    }
                }
            }
        }
        if (!workspaceHasFieldIdentifier(scripting, "script")) {
            // The UnitDef file has no script field; still validate the
            // effective config script value if workspace files exist.
            const std::string scriptName = trimText(config.scriptName);
            if (!scriptName.empty()) {
                std::string reason;
                if (hasUnsafeScriptPath(scriptName, reason)) {
                    out.push_back(Diagnostic::error(
                        "model: UnitDef field 'script' value '" + scriptName +
                        "' is unsafe: " + reason +
                        " (script is relative to scripts/ and must end in .lua)"));
                } else if (!scripting.files.empty() &&
                           !workspaceHasUnitScriptMatch(scripting, scriptName)) {
                    bool inProject = false;
                    if (!targetDir.empty()) {
                        std::string rel = replaceBackslashes(scriptName);
                        if (startsWithIgnoreCase(rel, "scripts/")) rel.erase(0, 8);
                        inProject =
                            pathExistsCaseInsensitive(targetDir, "scripts/" + rel) ||
                            pathExistsCaseInsensitive(targetDir,
                                                      "scripts/" + baseNameOf(rel));
                    }
                    if (!inProject) {
                        out.push_back(Diagnostic::error(
                            "model: UnitDef field 'script' references script '" + scriptName +
                            "' not found in workspace or target project scripts/"));
                    }
                }
            }
        }
    }

    // Duplicate workspace paths (including case-only conflicts).
    std::unordered_map<std::string, std::string> seenPaths;
    for (const ScriptFile& file : scripting.files) {
        const std::string normalized = toLower(replaceBackslashes(file.path));
        const auto it = seenPaths.find(normalized);
        if (it != seenPaths.end()) {
            addFileError(out, file.path, 0,
                         "duplicate script file path (also present as '" + it->second + "')");
        } else {
            seenPaths.emplace(normalized, file.path);
        }
    }

    // Validate each Lua file.
    for (const ScriptFile& file : scripting.files) {
        validateLuaBufferImpl(model, scripting, file.path, file.content, res, out);
    }

    // Duplicate definition names across workspace files of the same category.
    struct SeenDefinition {
        std::string path;
        int line = 1;
        std::string key;
    };
    std::unordered_map<std::string, SeenDefinition> seenUnitDefs;
    std::unordered_map<std::string, SeenDefinition> seenWeaponDefs;
    std::unordered_map<std::string, SeenDefinition> seenFeatureDefs;
    for (const ScriptFile& file : scripting.files) {
        const LuaSyntaxResult syntax = parseLuaSyntax(file.content);
        if (!syntax.ok) continue;
        const LuaDocument doc = buildLuaDocument(file.content);
        const DefKind kind = detectDefKind(file.path, scripting, doc.tokens, file.content);
        std::unordered_map<std::string, SeenDefinition>* targetMap = nullptr;
        if (kind == DefKind::UnitDef) targetMap = &seenUnitDefs;
        else if (kind == DefKind::WeaponDefs) targetMap = &seenWeaponDefs;
        else if (kind == DefKind::FeatureDefs) targetMap = &seenFeatureDefs;
        if (targetMap == nullptr) continue;
        const FileDefinitions defs = analyzeDefinitions(doc, kind);
        for (const DefKey& key : defs.mapKeys) {
            if (key.key.empty()) continue;
            const std::string lower = toLower(key.key);
            const auto it = targetMap->find(lower);
            if (it != targetMap->end()) {
                if (it->second.path == file.path) continue; // reported per-file
                addFileError(out, file.path, key.line,
                             "duplicate definition '" + key.key + "' (also defined in " +
                                 it->second.path + ":" + std::to_string(it->second.line) + ")");
            } else {
                targetMap->emplace(lower, SeenDefinition{file.path, key.line, key.key});
            }
        }
    }

    // movementClass declared in the model configuration.
    if (!targetDir.empty() && !trimText(config.movementClass).empty()) {
        const std::unordered_set<std::string>& names = moveDefNamesFor(res);
        if (!names.empty() &&
            names.find(toLower(trimText(config.movementClass))) == names.end()) {
            out.push_back(Diagnostic::error(
                "model: movementClass '" + trimText(config.movementClass) +
                "' not found in project move definitions"));
        }
    }

    validateModelTextures(model, targetDir, out);
    return out;
}

} // namespace rme
