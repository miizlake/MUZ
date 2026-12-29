#pragma once

#include "muz/common.hpp"
#include "muz/token.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace muz {

class Lexer {
public:
    Lexer(std::string source, std::string filename, DiagnosticEngine& diagnostics);

    std::vector<Token> tokenize();

private:
    bool isAtEnd() const noexcept;
    char peek() const noexcept;
    char peekNext() const noexcept;
    char advance() noexcept;
    bool match(char expected) noexcept;

    void skipWhitespaceAndComments();
    Token scanToken();
    Token scanNumber(const SourceLocation& startLoc);
    Token scanString(const SourceLocation& startLoc);
    Token scanIdentifier(const SourceLocation& startLoc);

    SourceLocation currentLocation() const;

    std::string source_;
    std::string filename_;
    DiagnosticEngine& diagnostics_;

    std::size_t index_ = 0;
    std::size_t line_ = 1;
    std::size_t column_ = 1;
};

} // namespace muz
