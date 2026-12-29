#pragma once

#include "muz/common.hpp"

#include <cstdint>
#include <string>

namespace muz {

enum class TokenType {
    // Literals & identifiers
    IntLiteral,
    FloatLiteral,
    StringLiteral,
    Identifier,

    // Keywords
    Let,
    Const,
    Fn,
    Return,
    If,
    Else,
    While,
    For,
    In,
    True,
    False,
    Null,
    Break,
    Continue,
    Try,
    Catch,
    Throw,
    Import,
    Export,
    Private,
    Struct,
    Enum,
    Interface,
    Match,
    Yield,
    Async,
    Await,

    // Operators
    Plus,
    Minus,
    Star,
    Slash,
    Percent,
    Equal,
    PlusEqual,
    MinusEqual,
    StarEqual,
    SlashEqual,
    EqualEqual,
    BangEqual,
    Bang,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,
    AmpAmp,
    PipePipe,
    Pipe,
    Arrow,
    FatArrow,
    Question,
    QuestionDot,
    QuestionQuestion,
    DotDot,
    DotDotDot,

    // Delimiters
    LParen,
    RParen,
    LBrace,
    RBrace,
    LBracket,
    RBracket,
    Comma,
    Semicolon,
    Colon,
    Dot,

    // Special
    Eof,
    Invalid
};

std::string tokenTypeName(TokenType type);

struct Token {
    TokenType type = TokenType::Invalid;
    std::string lexeme;
    SourceLocation location;

    std::int64_t intValue = 0;
    bool isInt64MinMagnitude = false;
    double floatValue = 0.0;
    std::string stringValue;

    std::string toString() const;
};

} // namespace muz
