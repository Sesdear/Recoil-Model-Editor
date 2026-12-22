#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace rme {

/// Static Lua analysis (no execution) used by the editor for syntax
/// highlighting and configuration validation.
struct LuaSyntaxError {
    int line = 1;   // 1-based
    int column = 1; // 1-based (byte column)
    std::string message;
};

enum class LuaTokenKind {
    Eof,
    Identifier,
    Keyword,
    Number,
    String,
    Symbol,
};

struct LuaToken {
    LuaTokenKind kind = LuaTokenKind::Eof;
    std::string text;
    size_t offset = 0;
    int line = 1;
    int column = 1;
    /// True for lexically malformed tokens (unterminated strings/long
    /// comments, malformed numbers). The token is still returned so callers
    /// can highlight or report it; the parser turns it into a syntax error.
    bool malformed = false;
};

/// Lexes Lua source. Never throws or executes code; malformed tokens are
/// still returned so callers can debug or complete.
std::vector<LuaToken> tokenizeLua(const std::string& source);

struct LuaSyntaxResult {
    bool ok = true;
    std::vector<LuaSyntaxError> errors; // sorted by source position
};

/// Validates Lua syntax (Lua 5.1/5.2 constructs used by Recoil scripts:
/// comments, long strings, tables, functions, if/for/while/repeat/do,
/// return/local/break/goto). Never executes or loads code.
LuaSyntaxResult parseLuaSyntax(const std::string& source);

} // namespace rme
