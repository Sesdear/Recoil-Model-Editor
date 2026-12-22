#include "scripting/LuaSyntax.h"

#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rme {
namespace {

bool isAsciiDigit(unsigned char c) {
    return c >= '0' && c <= '9';
}

bool isHexDigit(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

bool isIdentStart(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80;
}

bool isIdentContinue(unsigned char c) {
    return isIdentStart(c) || isAsciiDigit(c);
}

bool isWhitespace(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\v' || c == '\f' || c == '\r' || c == '\n';
}

bool isLuaKeyword(std::string_view text) {
    static constexpr std::string_view kKeywords[] = {
        "and",   "break", "do",     "else",  "elseif", "end",    "false", "for",
        "function", "goto", "if",  "in",    "local",  "nil",    "not",   "or",
        "repeat", "return", "then", "true", "until",  "while",
    };
    for (std::string_view keyword : kKeywords) {
        if (text == keyword) return true;
    }
    return false;
}

class Lexer {
public:
    explicit Lexer(const std::string& source) : source_(source) {}

    std::vector<LuaToken> tokenize() {
        std::vector<LuaToken> tokens;
        tokens.reserve(source_.size() / 4 + 8);

        // Lua's standalone loader accepts a leading '#' shebang line.
        if (!source_.empty() && source_[0] == '#') {
            while (pos_ < source_.size() && source_[pos_] != '\n' && source_[pos_] != '\r') {
                advanceByte();
            }
        }

        while (true) {
            skipWhitespaceAndComments(tokens);
            if (failedComment_) break;
            if (pos_ >= source_.size()) break;

            const size_t start = pos_;
            const int startLine = line_;
            const int startColumn = column_;
            const unsigned char c = static_cast<unsigned char>(source_[pos_]);

            if (isIdentStart(c)) {
                advanceByte();
                while (pos_ < source_.size() &&
                       isIdentContinue(static_cast<unsigned char>(source_[pos_]))) {
                    advanceByte();
                }
                const std::string text = source_.substr(start, pos_ - start);
                tokens.push_back({isLuaKeyword(text) ? LuaTokenKind::Keyword
                                                     : LuaTokenKind::Identifier,
                                  text, start, startLine, startColumn, false});
                continue;
            }

            if (isAsciiDigit(c) ||
                (c == '.' && pos_ + 1 < source_.size() &&
                 isAsciiDigit(static_cast<unsigned char>(source_[pos_ + 1])))) {
                tokens.push_back(scanNumber());
                continue;
            }

            if (c == '"' || c == '\'') {
                tokens.push_back(scanQuotedString());
                continue;
            }

            if (c == '[') {
                const int level = longBracketLevel(pos_);
                if (level >= 0) {
                    tokens.push_back(scanLongString(level));
                    continue;
                }
            }

            if (c == '-' && pos_ + 1 < source_.size() && source_[pos_ + 1] == '-') {
                // Well-formed comments are skipped in skipWhitespaceAndComments;
                // an unterminated long comment is emitted there as a malformed
                // String token so the parser can report its position.
                advanceByte();
                advanceByte();
                continue;
            }

            tokens.push_back(scanSymbol());
        }

        tokens.push_back({LuaTokenKind::Eof, {}, source_.size(), line_, column_, false});
        return tokens;
    }

private:
    const std::string& source_;
    size_t pos_ = 0;
    int line_ = 1;
    int column_ = 1;
    bool failedComment_ = false;

    void advanceByte() {
        if (pos_ >= source_.size()) return;
        const char c = source_[pos_];
        if (c == '\r') {
            ++pos_;
            if (pos_ < source_.size() && source_[pos_] == '\n') ++pos_;
            ++line_;
            column_ = 1;
        } else if (c == '\n') {
            ++pos_;
            ++line_;
            column_ = 1;
        } else {
            ++pos_;
            ++column_;
        }
    }

    int longBracketLevel(size_t start) const {
        if (start >= source_.size() || source_[start] != '[') return -1;
        size_t p = start + 1;
        int level = 0;
        while (p < source_.size() && source_[p] == '=') {
            ++level;
            ++p;
        }
        if (p < source_.size() && source_[p] == '[') return level;
        return -1;
    }

    bool consumeLongBracketClose(int level) {
        // Caller verified the sequence starts at pos_.
        const size_t length = static_cast<size_t>(level) + 2;
        for (size_t i = 0; i < length; ++i) advanceByte();
        return true;
    }

    bool matchesLongClose(size_t p, int level) const {
        const size_t length = static_cast<size_t>(level) + 2;
        if (p >= source_.size() || source_[p] != ']') return false;
        if (p + length > source_.size()) return false;
        for (int i = 0; i < level; ++i) {
            if (source_[p + 1 + static_cast<size_t>(i)] != '=') return false;
        }
        return source_[p + length - 1] == ']';
    }

    void consumeLongBracketBody(int level, bool& closed) {
        closed = false;
        while (pos_ < source_.size()) {
            if (source_[pos_] == ']' && matchesLongClose(pos_, level)) {
                consumeLongBracketClose(level);
                closed = true;
                return;
            }
            advanceByte();
        }
    }

    void skipWhitespaceAndComments(std::vector<LuaToken>& tokens) {
        while (pos_ < source_.size()) {
            const unsigned char c = static_cast<unsigned char>(source_[pos_]);
            if (isWhitespace(c)) {
                advanceByte();
                continue;
            }
            if (c == '-' && pos_ + 1 < source_.size() && source_[pos_ + 1] == '-') {
                const size_t commentStart = pos_;
                const int commentLine = line_;
                const int commentColumn = column_;
                advanceByte();
                advanceByte();
                if (pos_ < source_.size() && source_[pos_] == '[') {
                    const int level = longBracketLevel(pos_);
                    if (level >= 0) {
                        for (int i = 0; i < level + 2; ++i) advanceByte();
                        bool closed = false;
                        consumeLongBracketBody(level, closed);
                        if (!closed) {
                            tokens.push_back({LuaTokenKind::String,
                                              source_.substr(commentStart, pos_ - commentStart),
                                              commentStart, commentLine, commentColumn, true});
                            failedComment_ = true;
                            return;
                        }
                        continue;
                    }
                }
                // Line comment: stop before the newline so the newline still
                // advances line/column for the next token.
                while (pos_ < source_.size() && source_[pos_] != '\n' &&
                       source_[pos_] != '\r') {
                    advanceByte();
                }
                continue;
            }
            break;
        }
    }

    LuaToken scanNumber() {
        const size_t start = pos_;
        const int startLine = line_;
        const int startColumn = column_;
        bool malformed = false;

        if (source_[pos_] == '0' && pos_ + 1 < source_.size() &&
            (source_[pos_ + 1] == 'x' || source_[pos_ + 1] == 'X')) {
            advanceByte();
            advanceByte();
            int hexDigits = 0;
            while (pos_ < source_.size() &&
                   isHexDigit(static_cast<unsigned char>(source_[pos_]))) {
                advanceByte();
                ++hexDigits;
            }
            if (pos_ < source_.size() && source_[pos_] == '.' &&
                !(pos_ + 1 < source_.size() && source_[pos_ + 1] == '.')) {
                advanceByte();
                while (pos_ < source_.size() &&
                       isHexDigit(static_cast<unsigned char>(source_[pos_]))) {
                    advanceByte();
                    ++hexDigits;
                }
            }
            if (pos_ < source_.size() && (source_[pos_] == 'p' || source_[pos_] == 'P')) {
                advanceByte();
                if (pos_ < source_.size() &&
                    (source_[pos_] == '+' || source_[pos_] == '-')) {
                    advanceByte();
                }
                int exponentDigits = 0;
                while (pos_ < source_.size() &&
                       isAsciiDigit(static_cast<unsigned char>(source_[pos_]))) {
                    advanceByte();
                    ++exponentDigits;
                }
                if (exponentDigits == 0) malformed = true;
            }
            if (hexDigits == 0) malformed = true;
        } else {
            if (source_[pos_] == '.') {
                advanceByte();
                while (pos_ < source_.size() &&
                       isAsciiDigit(static_cast<unsigned char>(source_[pos_]))) {
                    advanceByte();
                }
            } else {
                while (pos_ < source_.size() &&
                       isAsciiDigit(static_cast<unsigned char>(source_[pos_]))) {
                    advanceByte();
                }
                if (pos_ < source_.size() && source_[pos_] == '.' &&
                    !(pos_ + 1 < source_.size() && source_[pos_ + 1] == '.')) {
                    advanceByte();
                    while (pos_ < source_.size() &&
                           isAsciiDigit(static_cast<unsigned char>(source_[pos_]))) {
                        advanceByte();
                    }
                }
            }
            if (pos_ < source_.size() && (source_[pos_] == 'e' || source_[pos_] == 'E')) {
                advanceByte();
                if (pos_ < source_.size() &&
                    (source_[pos_] == '+' || source_[pos_] == '-')) {
                    advanceByte();
                }
                int exponentDigits = 0;
                while (pos_ < source_.size() &&
                       isAsciiDigit(static_cast<unsigned char>(source_[pos_]))) {
                    advanceByte();
                    ++exponentDigits;
                }
                if (exponentDigits == 0) malformed = true;
            }
        }

        // Lua folds adjacent identifier characters into the numeral and
        // reports a malformed number (e.g. "123abc").
        while (pos_ < source_.size() &&
               isIdentContinue(static_cast<unsigned char>(source_[pos_]))) {
            advanceByte();
            malformed = true;
        }

        return {LuaTokenKind::Number, source_.substr(start, pos_ - start), start, startLine,
                startColumn, malformed};
    }

    LuaToken scanQuotedString() {
        const size_t start = pos_;
        const int startLine = line_;
        const int startColumn = column_;
        const char quote = source_[pos_];
        advanceByte();
        bool closed = false;
        bool malformed = false;

        while (pos_ < source_.size()) {
            const char c = source_[pos_];
            if (c == quote) {
                advanceByte();
                closed = true;
                break;
            }
            if (c == '\n' || c == '\r') {
                malformed = true;
                break;
            }
            if (c == '\\') {
                advanceByte();
                if (pos_ >= source_.size()) {
                    malformed = true;
                    break;
                }
                const char escape = source_[pos_];
                if (escape == '\n' || escape == '\r') {
                    advanceByte();
                    continue;
                }
                if (escape == 'z') {
                    advanceByte();
                    while (pos_ < source_.size() &&
                           isWhitespace(static_cast<unsigned char>(source_[pos_]))) {
                        advanceByte();
                    }
                    continue;
                }
                if (escape == 'x') {
                    advanceByte();
                    int digits = 0;
                    while (digits < 2 && pos_ < source_.size() &&
                           isHexDigit(static_cast<unsigned char>(source_[pos_]))) {
                        advanceByte();
                        ++digits;
                    }
                    if (digits != 2) malformed = true;
                    continue;
                }
                if (isAsciiDigit(static_cast<unsigned char>(escape))) {
                    int digits = 0;
                    while (digits < 3 && pos_ < source_.size() &&
                           isAsciiDigit(static_cast<unsigned char>(source_[pos_]))) {
                        advanceByte();
                        ++digits;
                    }
                    continue;
                }
                advanceByte();
                continue;
            }
            advanceByte();
        }

        if (!closed) malformed = true;
        return {LuaTokenKind::String, source_.substr(start, pos_ - start), start, startLine,
                startColumn, malformed};
    }

    LuaToken scanLongString(int level) {
        const size_t start = pos_;
        const int startLine = line_;
        const int startColumn = column_;
        for (int i = 0; i < level + 2; ++i) advanceByte();
        bool closed = false;
        consumeLongBracketBody(level, closed);
        return {LuaTokenKind::String, source_.substr(start, pos_ - start), start, startLine,
                startColumn, !closed};
    }

    LuaToken scanSymbol() {
        const size_t start = pos_;
        const int startLine = line_;
        const int startColumn = column_;
        static constexpr std::string_view kMultiSymbols[] = {
            "...", "..", "==", "~=", "<=", ">=", "<<", ">>", "//", "::",
        };
        for (std::string_view symbol : kMultiSymbols) {
            if (pos_ + symbol.size() <= source_.size() &&
                source_.compare(pos_, symbol.size(), symbol) == 0) {
                for (size_t i = 0; i < symbol.size(); ++i) advanceByte();
                return {LuaTokenKind::Symbol, std::string(symbol), start, startLine, startColumn,
                        false};
            }
        }
        const char c = source_[pos_];
        advanceByte();
        return {LuaTokenKind::Symbol, std::string(1, c), start, startLine, startColumn, false};
    }
};

class Parser {
public:
    Parser(const std::vector<LuaToken>& tokens, LuaSyntaxResult& result)
        : tokens_(tokens), result_(result) {}

    bool parseChunk() {
        if (!parseBlock()) return false;
        if (!expectEof()) return false;
        result_.ok = true;
        return true;
    }

private:
    struct SuffixInfo {
        bool assignable = false;
        bool isCall = false;
    };

    const std::vector<LuaToken>& tokens_;
    LuaSyntaxResult& result_;
    size_t index_ = 0;
    bool failed_ = false;
    int loopDepth_ = 0;
    std::vector<bool> varargScopes_{true}; // top-level chunk is vararg

    const LuaToken& current() const {
        return tokens_[index_ < tokens_.size() ? index_ : tokens_.size() - 1];
    }

    void advance() {
        if (index_ + 1 < tokens_.size()) ++index_;
    }

    std::string nearToken(const LuaToken& token) const {
        if (token.kind == LuaTokenKind::Eof) return "<eof>";
        if (token.text.size() > 32) return token.text.substr(0, 32) + "...";
        return token.text;
    }

    bool failAt(const LuaToken& token, const std::string& message) {
        if (failed_) return false;
        LuaSyntaxError error;
        error.line = token.line > 0 ? token.line : 1;
        error.column = token.column > 0 ? token.column : 1;
        error.message = message;
        result_.ok = false;
        result_.errors.push_back(std::move(error));
        failed_ = true;
        return false;
    }

    bool fail(const std::string& message) {
        return failAt(current(), message);
    }

    bool validateCurrent() {
        if (failed_) return false;
        const LuaToken& token = current();
        if (!token.malformed) return true;
        std::string message = "malformed token";
        if (token.kind == LuaTokenKind::String) {
            if (token.text.rfind("--", 0) == 0) {
                message = "unfinished long comment";
            } else if (!token.text.empty() && token.text[0] == '[') {
                message = "unfinished long string";
            } else {
                message = "unfinished string";
            }
        } else if (token.kind == LuaTokenKind::Number) {
            message = "malformed number";
        }
        return failAt(token, message + " near '" + nearToken(token) + "'");
    }

    bool is(std::string_view text) {
        if (!validateCurrent()) return false;
        return current().text == text;
    }

    bool isKeyword(std::string_view text) {
        if (!validateCurrent()) return false;
        return current().kind == LuaTokenKind::Keyword && current().text == text;
    }

    bool expect(std::string_view text) {
        if (!validateCurrent()) return false;
        if (current().text != text) {
            return fail("'" + std::string(text) + "' expected near '" + nearToken(current()) + "'");
        }
        advance();
        return validateCurrent();
    }

    bool expectClosing(std::string_view text, const LuaToken& opener) {
        if (!validateCurrent()) return false;
        if (current().text != text) {
            return failAt(opener, "'" + std::string(text) + "' expected near '" +
                                     nearToken(current()) + "' (opened at line " +
                                     std::to_string(opener.line) + ")");
        }
        advance();
        return validateCurrent();
    }

    bool expectEof() {
        if (!validateCurrent()) return false;
        if (current().kind != LuaTokenKind::Eof) {
            return fail("'<eof>' expected near '" + nearToken(current()) + "'");
        }
        return true;
    }

    bool expectIdentifier() {
        if (!validateCurrent()) return false;
        if (current().kind != LuaTokenKind::Identifier) {
            return fail("<name> expected near '" + nearToken(current()) + "'");
        }
        advance();
        return validateCurrent();
    }

    bool isBlockEnd() {
        if (!validateCurrent()) return false;
        const LuaToken& token = current();
        return token.kind == LuaTokenKind::Eof || token.text == "end" || token.text == "else" ||
               token.text == "elseif" || token.text == "until";
    }

    bool varargAllowed() const {
        return !varargScopes_.empty() && varargScopes_.back();
    }

    bool parseBlock() {
        while (!failed_) {
            if (!validateCurrent()) return false;
            if (isBlockEnd()) return true;
            if (isKeyword("return")) return parseReturn();
            if (!parseStatement()) return false;
        }
        return !failed_;
    }

    bool parseReturn() {
        if (!validateCurrent()) return false;
        advance();
        if (!validateCurrent()) return false;
        if (!isBlockEnd() && current().text != ";") {
            if (!parseExpList()) return false;
        }
        if (!validateCurrent()) return false;
        if (current().text == ";") advance();
        return validateCurrent();
    }

    bool parseStatement() {
        if (!validateCurrent()) return false;
        const LuaToken startToken = current();

        if (is(";")) {
            advance();
            return validateCurrent();
        }
        if (current().text == "::") {
            advance();
            if (!expectIdentifier()) return false;
            return expect("::");
        }
        if (current().kind == LuaTokenKind::Keyword) {
            const std::string keyword = current().text;
            if (keyword == "break") {
                advance();
                if (loopDepth_ <= 0) {
                    return failAt(startToken, "no loop to break near 'break'");
                }
                return validateCurrent();
            }
            if (keyword == "goto") {
                advance();
                return expectIdentifier();
            }
            if (keyword == "do") {
                advance();
                if (!parseBlock()) return false;
                return expectClosing("end", startToken);
            }
            if (keyword == "while") {
                advance();
                if (!parseExpr()) return false;
                if (!expect("do")) return false;
                ++loopDepth_;
                const bool ok = parseBlock();
                --loopDepth_;
                if (!ok) return false;
                return expectClosing("end", startToken);
            }
            if (keyword == "repeat") {
                advance();
                ++loopDepth_;
                const bool ok = parseBlock();
                --loopDepth_;
                if (!ok) return false;
                if (!expectClosing("until", startToken)) return false;
                return parseExpr();
            }
            if (keyword == "if") return parseIf();
            if (keyword == "for") return parseFor();
            if (keyword == "function") {
                advance();
                if (!expectIdentifier()) return false;
                while (is(".")) {
                    advance();
                    if (!expectIdentifier()) return false;
                }
                if (is(":")) {
                    advance();
                    if (!expectIdentifier()) return false;
                }
                return parseFunctionBody(startToken);
            }
            if (keyword == "local") {
                advance();
                if (!validateCurrent()) return false;
                if (isKeyword("function")) {
                    const LuaToken functionToken = current();
                    advance();
                    if (!expectIdentifier()) return false;
                    return parseFunctionBody(functionToken);
                }
                if (!expectIdentifier()) return false;
                while (is(",")) {
                    advance();
                    if (!expectIdentifier()) return false;
                }
                if (is("=")) {
                    advance();
                    return parseExpList();
                }
                return !failed_;
            }
            return fail("unexpected symbol near '" + nearToken(current()) + "'");
        }

        if (current().kind == LuaTokenKind::Identifier || current().text == "(") {
            return parseExpressionStatement();
        }
        return fail("unexpected symbol near '" + nearToken(current()) + "'");
    }

    bool parseExpressionStatement() {
        SuffixInfo first;
        if (!parseSuffixedExpression(first)) return false;
        if (first.isCall) {
            if (is(",") || is("=")) {
                return fail("cannot assign to function call near '" + nearToken(current()) + "'");
            }
            return true;
        }
        if (!first.assignable) {
            if (is("=") || is(",")) {
                return fail("cannot assign to parenthesized expression near '" +
                            nearToken(current()) + "'");
            }
            return fail("unexpected symbol near '" + nearToken(current()) + "'");
        }
        while (is(",")) {
            advance();
            SuffixInfo next;
            if (!parseSuffixedExpression(next)) return false;
            if (next.isCall || !next.assignable) {
                return fail("cannot assign to expression near '" + nearToken(current()) + "'");
            }
        }
        if (!expect("=")) return false;
        return parseExpList();
    }

    bool parseIf() {
        const LuaToken ifToken = current();
        advance(); // if
        if (!parseExpr()) return false;
        if (!expect("then")) return false;
        if (!parseBlock()) return false;
        while (is("elseif")) {
            advance();
            if (!parseExpr()) return false;
            if (!expect("then")) return false;
            if (!parseBlock()) return false;
        }
        if (is("else")) {
            advance();
            if (!parseBlock()) return false;
        }
        return expectClosing("end", ifToken);
    }

    bool parseFor() {
        const LuaToken forToken = current();
        advance(); // for
        if (!expectIdentifier()) return false;
        if (is("=")) {
            advance();
            if (!parseExpr()) return false;
            if (!expect(",")) return false;
            if (!parseExpr()) return false;
            if (is(",")) {
                advance();
                if (!parseExpr()) return false;
            }
            if (!expect("do")) return false;
            ++loopDepth_;
            const bool ok = parseBlock();
            --loopDepth_;
            if (!ok) return false;
            return expectClosing("end", forToken);
        }
        while (is(",")) {
            advance();
            if (!expectIdentifier()) return false;
        }
        if (!expect("in")) return false;
        if (!parseExpList()) return false;
        if (!expect("do")) return false;
        ++loopDepth_;
        const bool ok = parseBlock();
        --loopDepth_;
        if (!ok) return false;
        return expectClosing("end", forToken);
    }

    bool parseFunctionBody(const LuaToken& opener) {
        const LuaToken parenToken = current();
        if (!expect("(")) return false;
        bool vararg = false;
        if (!is(")")) {
            if (is("...")) {
                advance();
                vararg = true;
            } else {
                if (!expectIdentifier()) return false;
                while (is(",")) {
                    advance();
                    if (is("...")) {
                        advance();
                        vararg = true;
                        break;
                    }
                    if (!expectIdentifier()) return false;
                }
            }
        }
        if (!expectClosing(")", parenToken)) return false;
        varargScopes_.push_back(vararg);
        const int savedLoopDepth = loopDepth_;
        loopDepth_ = 0;
        const bool bodyOk = parseBlock();
        loopDepth_ = savedLoopDepth;
        varargScopes_.pop_back();
        if (!bodyOk) return false;
        return expectClosing("end", opener);
    }

    bool parseExpList() {
        if (!parseExpr()) return false;
        while (is(",")) {
            advance();
            if (!parseExpr()) return false;
        }
        return !failed_;
    }

    bool parseExpr() {
        return parseSubExpression(0);
    }

    static bool binaryOperator(const LuaToken& token, int& left, int& right) {
        if (token.kind == LuaTokenKind::Keyword) {
            if (token.text == "or") {
                left = 1;
                right = 1;
                return true;
            }
            if (token.text == "and") {
                left = 2;
                right = 2;
                return true;
            }
            return false;
        }
        const std::string& text = token.text;
        if (text == "<" || text == ">" || text == "<=" || text == ">=" || text == "~=" ||
            text == "==") {
            left = 3;
            right = 3;
            return true;
        }
        if (text == "..") {
            left = 9;
            right = 8; // right associative
            return true;
        }
        if (text == "+" || text == "-") {
            left = 10;
            right = 10;
            return true;
        }
        if (text == "*" || text == "/" || text == "//" || text == "%") {
            left = 11;
            right = 11;
            return true;
        }
        if (text == "^") {
            left = 14;
            right = 13; // right associative; binds tighter than unary operators
            return true;
        }
        return false;
    }

    bool parseSubExpression(int limit) {
        if (!validateCurrent()) return false;
        const bool unary = isKeyword("not") || is("#") || is("-");
        if (unary) {
            advance();
            if (!parseSubExpression(12)) return false;
        } else {
            if (!parseSimpleExpression()) return false;
        }
        while (!failed_) {
            if (!validateCurrent()) return false;
            int left = 0;
            int right = 0;
            if (!binaryOperator(current(), left, right)) break;
            if (left <= limit) break;
            advance();
            if (!parseSubExpression(right)) return false;
        }
        return !failed_;
    }

    bool parseSimpleExpression() {
        if (!validateCurrent()) return false;
        const LuaToken& token = current();
        if (token.kind == LuaTokenKind::Number || token.kind == LuaTokenKind::String) {
            advance();
            return validateCurrent();
        }
        if (token.kind == LuaTokenKind::Keyword) {
            if (token.text == "nil" || token.text == "true" || token.text == "false") {
                advance();
                return validateCurrent();
            }
            if (token.text == "function") {
                const LuaToken functionToken = token;
                advance();
                return parseFunctionBody(functionToken);
            }
            return fail("unexpected symbol near '" + nearToken(token) + "'");
        }
        if (token.text == "...") {
            if (!varargAllowed()) {
                return failAt(token, "cannot use '...' outside a vararg function near '...'");
            }
            advance();
            return validateCurrent();
        }
        if (token.text == "{") return parseTable();
        if (token.kind == LuaTokenKind::Identifier || token.text == "(") {
            SuffixInfo info;
            return parseSuffixedExpression(info);
        }
        return fail("unexpected symbol near '" + nearToken(token) + "'");
    }

    bool parseSuffixedExpression(SuffixInfo& info) {
        if (!validateCurrent()) return false;
        info = {};
        if (current().kind == LuaTokenKind::Identifier) {
            advance();
            if (!validateCurrent()) return false;
            info.assignable = true;
        } else if (current().text == "(") {
            const LuaToken parenToken = current();
            advance();
            if (!parseExpr()) return false;
            if (!expectClosing(")", parenToken)) return false;
            info.assignable = false;
        } else {
            return fail("unexpected symbol near '" + nearToken(current()) + "'");
        }

        while (!failed_) {
            if (!validateCurrent()) return false;
            if (is(".")) {
                advance();
                if (!expectIdentifier()) return false;
                info.assignable = true;
                info.isCall = false;
                continue;
            }
            if (is("[")) {
                const LuaToken bracketToken = current();
                advance();
                if (!parseExpr()) return false;
                if (!expectClosing("]", bracketToken)) return false;
                info.assignable = true;
                info.isCall = false;
                continue;
            }
            if (is(":")) {
                advance();
                if (!expectIdentifier()) return false;
                if (!parseCallArguments()) return false;
                info.assignable = false;
                info.isCall = true;
                continue;
            }
            if (is("(") || is("{") || current().kind == LuaTokenKind::String) {
                if (!parseCallArguments()) return false;
                info.assignable = false;
                info.isCall = true;
                continue;
            }
            break;
        }
        return !failed_;
    }

    bool parseCallArguments() {
        if (!validateCurrent()) return false;
        if (is("(")) {
            const LuaToken parenToken = current();
            advance();
            if (!validateCurrent()) return false;
            if (!is(")")) {
                if (!parseExpList()) return false;
            }
            return expectClosing(")", parenToken);
        }
        if (is("{")) return parseTable();
        if (current().kind == LuaTokenKind::String) {
            advance();
            return validateCurrent();
        }
        return fail("function arguments expected near '" + nearToken(current()) + "'");
    }

    bool parseTable() {
        const LuaToken openToken = current();
        if (!expect("{")) return false;
        if (is("}")) {
            advance();
            return !failed_;
        }
        while (!failed_) {
            if (!validateCurrent()) return false;
            if (current().kind == LuaTokenKind::Eof) break;
            if (isBlockEnd()) break;
            if (is("}")) break;
            if (is("]")) return fail("unexpected symbol near ']'");
            if (is("[")) {
                const LuaToken bracketToken = current();
                advance();
                if (!parseExpr()) return false;
                if (!expectClosing("]", bracketToken)) return false;
                if (!expect("=")) return false;
                if (!parseExpr()) return false;
            } else if (current().kind == LuaTokenKind::Identifier && index_ + 1 < tokens_.size() &&
                       tokens_[index_ + 1].text == "=" &&
                       tokens_[index_ + 1].kind == LuaTokenKind::Symbol) {
                advance();
                advance();
                if (!parseExpr()) return false;
            } else {
                if (!parseExpr()) return false;
            }
            if (!validateCurrent()) return false;
            if (is(",") || is(";")) {
                advance();
                if (!validateCurrent()) return false;
                if (is("}")) {
                    advance();
                    return !failed_;
                }
                continue;
            }
            break;
        }
        return expectClosing("}", openToken);
    }
};

} // namespace

std::vector<LuaToken> tokenizeLua(const std::string& source) {
    Lexer lexer(source);
    return lexer.tokenize();
}

LuaSyntaxResult parseLuaSyntax(const std::string& source) {
    LuaSyntaxResult result;
    result.ok = true;
    const std::vector<LuaToken> tokens = tokenizeLua(source);
    Parser parser(tokens, result);
    if (!parser.parseChunk() && result.errors.empty()) {
        result.ok = false;
        result.errors.push_back({1, 1, "syntax error"});
    }
    return result;
}

} // namespace rme
