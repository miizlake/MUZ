#include "muz/token.hpp"

#include <sstream>

namespace muz {

std::string tokenTypeName(TokenType type) {
    switch (type) {
        case TokenType::IntLiteral:    return "IntLiteral";
        case TokenType::FloatLiteral:  return "FloatLiteral";
        case TokenType::StringLiteral: return "StringLiteral";
        case TokenType::Identifier:    return "Identifier";
        case TokenType::Let:           return "Let";
        case TokenType::Const:         return "Const";
        case TokenType::Fn:            return "Fn";
        case TokenType::Return:        return "Return";
        case TokenType::If:            return "If";
        case TokenType::Else:          return "Else";
        case TokenType::While:         return "While";
        case TokenType::For:           return "For";
        case TokenType::In:            return "In";
        case TokenType::True:          return "True";
        case TokenType::False:         return "False";
        case TokenType::Null:          return "Null";
        case TokenType::Break:         return "Break";
        case TokenType::Continue:      return "Continue";
        case TokenType::Try:           return "Try";
        case TokenType::Catch:         return "Catch";
        case TokenType::Throw:         return "Throw";
        case TokenType::Import:           return "Import";
        case TokenType::Export:           return "Export";
        case TokenType::Private:          return "Private";
        case TokenType::Struct:           return "Struct";
        case TokenType::Enum:             return "Enum";
        case TokenType::Interface:        return "Interface";
        case TokenType::Match:            return "Match";
        case TokenType::Yield:            return "Yield";
        case TokenType::Async:            return "Async";
        case TokenType::Await:            return "Await";
        case TokenType::Plus:             return "Plus";
        case TokenType::Minus:            return "Minus";
        case TokenType::Star:             return "Star";
        case TokenType::Slash:            return "Slash";
        case TokenType::Percent:          return "Percent";
        case TokenType::Equal:            return "Equal";
        case TokenType::PlusEqual:        return "PlusEqual";
        case TokenType::MinusEqual:       return "MinusEqual";
        case TokenType::StarEqual:        return "StarEqual";
        case TokenType::SlashEqual:       return "SlashEqual";
        case TokenType::EqualEqual:       return "EqualEqual";
        case TokenType::BangEqual:        return "BangEqual";
        case TokenType::Bang:             return "Bang";
        case TokenType::Less:             return "Less";
        case TokenType::LessEqual:        return "LessEqual";
        case TokenType::Greater:          return "Greater";
        case TokenType::GreaterEqual:     return "GreaterEqual";
        case TokenType::AmpAmp:           return "AmpAmp";
        case TokenType::PipePipe:         return "PipePipe";
        case TokenType::Pipe:             return "Pipe";
        case TokenType::Arrow:            return "Arrow";
        case TokenType::FatArrow:         return "FatArrow";
        case TokenType::Question:         return "Question";
        case TokenType::QuestionDot:      return "QuestionDot";
        case TokenType::QuestionQuestion: return "QuestionQuestion";
        case TokenType::DotDot:           return "DotDot";
        case TokenType::DotDotDot:        return "DotDotDot";
        case TokenType::LParen:           return "LParen";
        case TokenType::RParen:           return "RParen";
        case TokenType::LBrace:           return "LBrace";
        case TokenType::RBrace:           return "RBrace";
        case TokenType::LBracket:         return "LBracket";
        case TokenType::RBracket:         return "RBracket";
        case TokenType::Comma:            return "Comma";
        case TokenType::Semicolon:        return "Semicolon";
        case TokenType::Colon:            return "Colon";
        case TokenType::Dot:              return "Dot";
        case TokenType::Eof:              return "Eof";
        case TokenType::Invalid:          return "Invalid";
    }
    return "Unknown";
}

std::string Token::toString() const {
    std::ostringstream oss;
    oss << "[" << location.line << ":" << location.column << "] "
        << tokenTypeName(type) << "('" << lexeme << "')";
    return oss.str();
}

} // namespace muz
