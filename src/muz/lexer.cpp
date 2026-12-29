#include "muz/lexer.hpp"

#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <unordered_map>

namespace muz {

namespace {

const std::unordered_map<std::string, TokenType>& keywords() {
    static const std::unordered_map<std::string, TokenType> map = {
        {"let",      TokenType::Let},
        {"const",    TokenType::Const},
        {"fn",       TokenType::Fn},
        {"return",   TokenType::Return},
        {"if",       TokenType::If},
        {"else",     TokenType::Else},
        {"while",    TokenType::While},
        {"for",      TokenType::For},
        {"in",       TokenType::In},
        {"true",     TokenType::True},
        {"false",    TokenType::False},
        {"null",     TokenType::Null},
        {"break",    TokenType::Break},
        {"continue", TokenType::Continue},
        {"try",      TokenType::Try},
        {"catch",    TokenType::Catch},
        {"throw",    TokenType::Throw},
        {"import",    TokenType::Import},
        {"export",    TokenType::Export},
        {"private",   TokenType::Private},
        {"struct",    TokenType::Struct},
        {"enum",      TokenType::Enum},
        {"interface", TokenType::Interface},
        {"match",     TokenType::Match},
        {"yield",     TokenType::Yield},
        {"async",     TokenType::Async},
        {"await",     TokenType::Await}
    };
    return map;
}

bool isIdentStart(char c) noexcept {
    return std::isalpha(static_cast<unsigned char>(c)) || c == '_';
}

bool isIdentContinue(char c) noexcept {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
}

bool isDigit(char c) noexcept {
    return std::isdigit(static_cast<unsigned char>(c)) != 0;
}

Token makeToken(TokenType type, std::string lexeme, SourceLocation loc) {
    Token tok;
    tok.type = type;
    tok.lexeme = std::move(lexeme);
    tok.location = std::move(loc);
    return tok;
}

} // namespace

Lexer::Lexer(std::string source, std::string filename, DiagnosticEngine& diagnostics)
    : source_(std::move(source)),
      filename_(std::move(filename)),
      diagnostics_(diagnostics) {}

bool Lexer::isAtEnd() const noexcept {
    return index_ >= source_.size();
}

char Lexer::peek() const noexcept {
    if (isAtEnd()) {
        return '\0';
    }
    return source_[index_];
}

char Lexer::peekNext() const noexcept {
    if (index_ + 1 >= source_.size()) {
        return '\0';
    }
    return source_[index_ + 1];
}

char Lexer::advance() noexcept {
    if (isAtEnd()) {
        return '\0';
    }
    char c = source_[index_++];
    if (c == '\n') {
        ++line_;
        column_ = 1;
    } else {
        ++column_;
    }
    return c;
}

bool Lexer::match(char expected) noexcept {
    if (isAtEnd() || source_[index_] != expected) {
        return false;
    }
    advance();
    return true;
}

SourceLocation Lexer::currentLocation() const {
    return SourceLocation{filename_, line_, column_};
}

void Lexer::skipWhitespaceAndComments() {
    while (!isAtEnd()) {
        char c = peek();
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            advance();
        } else if (c == '/' && peekNext() == '/') {
            while (!isAtEnd() && peek() != '\n') {
                advance();
            }
        } else if (c == '/' && peekNext() == '*') {
            SourceLocation commentStart = currentLocation();
            advance();
            advance();
            bool closed = false;
            while (!isAtEnd()) {
                if (peek() == '*' && peekNext() == '/') {
                    advance();
                    advance();
                    closed = true;
                    break;
                }
                advance();
            }
            if (!closed) {
                diagnostics_.reportLexical(commentStart, "Unterminated block comment.");
            }
        } else {
            break;
        }
    }
}

std::vector<Token> Lexer::tokenize() {
    std::vector<Token> tokens;
    while (true) {
        skipWhitespaceAndComments();
        if (isAtEnd()) {
            tokens.push_back(makeToken(TokenType::Eof, "", currentLocation()));
            break;
        }
        Token tok = scanToken();
        if (tok.type != TokenType::Invalid) {
            tokens.push_back(std::move(tok));
        }
    }
    return tokens;
}

Token Lexer::scanToken() {
    SourceLocation startLoc = currentLocation();
    std::size_t startIndex = index_;
    char c = advance();

    if (isDigit(c)) {
        index_ = startIndex;
        line_ = startLoc.line;
        column_ = startLoc.column;
        return scanNumber(startLoc);
    }

    if (isIdentStart(c)) {
        index_ = startIndex;
        line_ = startLoc.line;
        column_ = startLoc.column;
        return scanIdentifier(startLoc);
    }

    switch (c) {
        case '"':
            return scanString(startLoc);
        case '(':
            return makeToken(TokenType::LParen, "(", startLoc);
        case ')':
            return makeToken(TokenType::RParen, ")", startLoc);
        case '{':
            return makeToken(TokenType::LBrace, "{", startLoc);
        case '}':
            return makeToken(TokenType::RBrace, "}", startLoc);
        case '[':
            return makeToken(TokenType::LBracket, "[", startLoc);
        case ']':
            return makeToken(TokenType::RBracket, "]", startLoc);
        case ',':
            return makeToken(TokenType::Comma, ",", startLoc);
        case ';':
            return makeToken(TokenType::Semicolon, ";", startLoc);
        case ':':
            return makeToken(TokenType::Colon, ":", startLoc);
        case '.':
            if (match('.')) {
                if (match('.')) {
                    return makeToken(TokenType::DotDotDot, "...", startLoc);
                }
                return makeToken(TokenType::DotDot, "..", startLoc);
            }
            return makeToken(TokenType::Dot, ".", startLoc);
        case '?':
            if (match('.')) {
                return makeToken(TokenType::QuestionDot, "?.", startLoc);
            }
            if (match('?')) {
                return makeToken(TokenType::QuestionQuestion, "??", startLoc);
            }
            return makeToken(TokenType::Question, "?", startLoc);
        case '%':
            return makeToken(TokenType::Percent, "%", startLoc);
        case '+':
            if (match('=')) {
                return makeToken(TokenType::PlusEqual, "+=", startLoc);
            }
            return makeToken(TokenType::Plus, "+", startLoc);
        case '-':
            if (match('>')) {
                return makeToken(TokenType::Arrow, "->", startLoc);
            }
            if (match('=')) {
                return makeToken(TokenType::MinusEqual, "-=", startLoc);
            }
            return makeToken(TokenType::Minus, "-", startLoc);
        case '*':
            if (match('=')) {
                return makeToken(TokenType::StarEqual, "*=", startLoc);
            }
            return makeToken(TokenType::Star, "*", startLoc);
        case '/':
            if (match('=')) {
                return makeToken(TokenType::SlashEqual, "/=", startLoc);
            }
            return makeToken(TokenType::Slash, "/", startLoc);
        case '=':
            if (match('=')) {
                return makeToken(TokenType::EqualEqual, "==", startLoc);
            }
            if (match('>')) {
                return makeToken(TokenType::FatArrow, "=>", startLoc);
            }
            return makeToken(TokenType::Equal, "=", startLoc);
        case '!':
            if (match('=')) {
                return makeToken(TokenType::BangEqual, "!=", startLoc);
            }
            return makeToken(TokenType::Bang, "!", startLoc);
        case '<':
            if (match('=')) {
                return makeToken(TokenType::LessEqual, "<=", startLoc);
            }
            return makeToken(TokenType::Less, "<", startLoc);
        case '>':
            if (match('=')) {
                return makeToken(TokenType::GreaterEqual, ">=", startLoc);
            }
            return makeToken(TokenType::Greater, ">", startLoc);
        case '&':
            if (match('&')) {
                return makeToken(TokenType::AmpAmp, "&&", startLoc);
            }
            diagnostics_.reportLexical(startLoc, "Unexpected character '&'; did you mean '&&'?");
            return makeToken(TokenType::Invalid, "&", startLoc);
        case '|':
            if (match('|')) {
                return makeToken(TokenType::PipePipe, "||", startLoc);
            }
            return makeToken(TokenType::Pipe, "|", startLoc);
        default: {
            std::string msg = "Unexpected character '";
            msg.push_back(c);
            msg += "'.";
            diagnostics_.reportLexical(startLoc, std::move(msg));
            return makeToken(TokenType::Invalid, std::string(1, c), startLoc);
        }
    }
}

Token Lexer::scanNumber(const SourceLocation& startLoc) {
    std::size_t startIndex = index_;
    bool isFloat = false;

    while (isDigit(peek())) {
        advance();
    }

    if (peek() == '.' && isDigit(peekNext())) {
        isFloat = true;
        advance();
        while (isDigit(peek())) {
            advance();
        }
    }

    if (peek() == 'e' || peek() == 'E') {
        isFloat = true;
        advance();
        if (peek() == '+' || peek() == '-') {
            advance();
        }
        if (!isDigit(peek())) {
            while (isIdentContinue(peek())) {
                advance();
            }
            std::string badLexeme = source_.substr(startIndex, index_ - startIndex);
            diagnostics_.reportLexical(startLoc, "Invalid exponent in numeric literal '" + badLexeme + "'.");
            return makeToken(TokenType::Invalid, badLexeme, startLoc);
        }
        while (isDigit(peek())) {
            advance();
        }
    }

    if (isIdentStart(peek())) {
        while (isIdentContinue(peek())) {
            advance();
        }
        std::string badLexeme = source_.substr(startIndex, index_ - startIndex);
        diagnostics_.reportLexical(startLoc, "Invalid numeric literal '" + badLexeme + "'.");
        return makeToken(TokenType::Invalid, badLexeme, startLoc);
    }

    std::string lexeme = source_.substr(startIndex, index_ - startIndex);
    Token tok = makeToken(isFloat ? TokenType::FloatLiteral : TokenType::IntLiteral, lexeme, startLoc);

    if (isFloat) {
        char* endPtr = nullptr;
        errno = 0;
        tok.floatValue = std::strtod(lexeme.c_str(), &endPtr);
        if (endPtr == lexeme.c_str() || !std::isfinite(tok.floatValue) ||
            (errno == ERANGE && tok.floatValue != 0.0 && std::fabs(tok.floatValue) > 1.0)) {
            diagnostics_.reportLexical(startLoc, "Floating-point literal out of range: '" + lexeme + "'.");
            tok.type = TokenType::Invalid;
        }
    } else {
        char* endPtr = nullptr;
        errno = 0;
        long long parsed = std::strtoll(lexeme.c_str(), &endPtr, 10);
        if (errno == ERANGE || endPtr == lexeme.c_str()) {
            // Allow 2^63 magnitude specifically so the parser can fold -9223372036854775808
            // into INT64_MIN while still rejecting bare positive 9223372036854775808.
            unsigned long long uParsed = 0;
            errno = 0;
            char* uEnd = nullptr;
            uParsed = std::strtoull(lexeme.c_str(), &uEnd, 10);
            if (errno == 0 && uEnd != lexeme.c_str() && *uEnd == '\0' &&
                uParsed == 9223372036854775808ULL) {
                tok.intValue = 0;
                tok.isInt64MinMagnitude = true;
            } else {
                diagnostics_.reportLexical(startLoc, "Integer literal out of 64-bit range: '" + lexeme + "'.");
                tok.type = TokenType::Invalid;
            }
        } else {
            tok.intValue = static_cast<std::int64_t>(parsed);
        }
    }
    return tok;
}

Token Lexer::scanString(const SourceLocation& startLoc) {
    std::string value;
    std::size_t lexemeStart = index_ - 1;

    while (!isAtEnd() && peek() != '"') {
        char c = peek();
        if (c == '\n') {
            diagnostics_.reportLexical(startLoc, "Unterminated string literal.");
            return makeToken(TokenType::Invalid, source_.substr(lexemeStart, index_ - lexemeStart), startLoc);
        }
        if (c == '\\') {
            SourceLocation escLoc = currentLocation();
            advance();
            if (isAtEnd()) {
                diagnostics_.reportLexical(startLoc, "Unterminated string literal.");
                return makeToken(TokenType::Invalid, source_.substr(lexemeStart, index_ - lexemeStart), startLoc);
            }
            char esc = advance();
            switch (esc) {
                case 'n':  value.push_back('\n'); break;
                case 't':  value.push_back('\t'); break;
                case 'r':  value.push_back('\r'); break;
                case '\\': value.push_back('\\'); break;
                case '"':  value.push_back('"');  break;
                case '0':  value.push_back('\0'); break;
                default:
                    diagnostics_.reportLexical(escLoc, std::string("Unknown escape sequence '\\") + esc + "'.");
                    value.push_back(esc);
                    break;
            }
        } else {
            value.push_back(advance());
        }
    }

    if (isAtEnd()) {
        diagnostics_.reportLexical(startLoc, "Unterminated string literal.");
        return makeToken(TokenType::Invalid, source_.substr(lexemeStart, index_ - lexemeStart), startLoc);
    }

    advance();
    Token tok = makeToken(TokenType::StringLiteral,
                          source_.substr(lexemeStart, index_ - lexemeStart),
                          startLoc);
    tok.stringValue = std::move(value);
    return tok;
}

Token Lexer::scanIdentifier(const SourceLocation& startLoc) {
    std::size_t startIndex = index_;
    while (isIdentContinue(peek())) {
        advance();
    }
    std::string lexeme = source_.substr(startIndex, index_ - startIndex);

    const auto& kw = keywords();
    auto it = kw.find(lexeme);
    TokenType type = (it != kw.end()) ? it->second : TokenType::Identifier;
    return makeToken(type, lexeme, startLoc);
}

} // namespace muz
