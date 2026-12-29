#pragma once

#include "muz/ast.hpp"
#include "muz/common.hpp"
#include "muz/token.hpp"

#include <cstddef>
#include <stdexcept>
#include <string>
#include <vector>

namespace muz {

class Parser {
public:
    static constexpr std::size_t kDefaultMaxRecursionDepth = 128;

    Parser(std::vector<Token> tokens, DiagnosticEngine& diagnostics);

    void setMaxRecursionDepth(std::size_t maxDepth) noexcept { maxRecursionDepth_ = maxDepth; }
    std::size_t maxRecursionDepth() const noexcept { return maxRecursionDepth_; }

    Program parse();

private:
    struct ParseError : public std::runtime_error {
        ParseError() : std::runtime_error("parse error") {}
    };

    struct DepthGuard {
        Parser& parser;
        explicit DepthGuard(Parser& p, const Token& tok) : parser(p) {
            if (parser.recursionDepth_ >= parser.maxRecursionDepth_) {
                if (!parser.abortParse_) {
                    parser.abortParse_ = true;
                    parser.diagnostics_.reportSyntax(
                        tok.location,
                        "Maximum parser nesting depth exceeded (limit: " +
                            std::to_string(parser.maxRecursionDepth_) + ").");
                }
                throw ParseError();
            }
            ++parser.recursionDepth_;
        }
        ~DepthGuard() noexcept { --parser.recursionDepth_; }
    };

    bool isAtEnd() const noexcept;
    const Token& peek() const noexcept;
    const Token& peekNext() const noexcept;
    const Token& previous() const noexcept;
    const Token& advance() noexcept;
    bool check(TokenType type) const noexcept;
    bool checkNext(TokenType type) const noexcept;
    bool match(TokenType type) noexcept;

    const Token& consume(TokenType type, const std::string& message);
    void consumeOptionalSemicolon() noexcept;
    ParseError errorAt(const Token& token, const std::string& message);
    void synchronize();

    std::unique_ptr<Stmt> parseDeclaration();
    std::unique_ptr<Stmt> parseVarDeclaration(bool isConst, Visibility visibility = Visibility::Default);
    std::unique_ptr<Stmt> parseFnDeclaration(Visibility visibility = Visibility::Default,
                                             bool isAsync = false,
                                             bool isMethod = false);
    std::unique_ptr<Stmt> parseStructDeclaration(Visibility visibility = Visibility::Default);
    std::unique_ptr<Stmt> parseEnumDeclaration(Visibility visibility = Visibility::Default);
    std::unique_ptr<Stmt> parseInterfaceDeclaration(Visibility visibility = Visibility::Default);
    std::unique_ptr<Stmt> parseImportStatement();
    std::unique_ptr<Stmt> parseExportStatement();
    std::unique_ptr<Stmt> parsePrivateStatement();
    std::unique_ptr<Stmt> parseStatement();
    std::unique_ptr<BlockStmt> parseBlock();
    std::unique_ptr<Stmt> parseIfStatement();
    std::unique_ptr<Stmt> parseWhileStatement();
    std::unique_ptr<Stmt> parseForStatement();
    std::unique_ptr<Stmt> parseReturnStatement();
    std::unique_ptr<Stmt> parseBreakStatement();
    std::unique_ptr<Stmt> parseContinueStatement();
    std::unique_ptr<Stmt> parseTryStatement();
    std::unique_ptr<Stmt> parseThrowStatement();
    std::unique_ptr<Stmt> parseExpressionStatement();

    std::unique_ptr<TypeAnnotation> parseTypeAnnotation();
    std::vector<ParamDecl> parseParamList(bool& outVariadic, std::size_t& outMinArity);
    std::unique_ptr<Pattern> parsePattern();
    std::unique_ptr<Pattern> parseSinglePattern();
    std::unique_ptr<Expr> parseMatchExpression();
    bool isStructInitAhead() const noexcept;

    std::unique_ptr<Expr> parseExpression();
    std::unique_ptr<Expr> parseAssignment();
    std::unique_ptr<Expr> parseNullCoalesce();
    std::unique_ptr<Expr> parseLogicalOr();
    std::unique_ptr<Expr> parseLogicalAnd();
    std::unique_ptr<Expr> parseEquality();
    std::unique_ptr<Expr> parseComparison();
    std::unique_ptr<Expr> parseRange();
    std::unique_ptr<Expr> parseTerm();
    std::unique_ptr<Expr> parseFactor();
    std::unique_ptr<Expr> parseUnary();
    std::unique_ptr<Expr> parsePostfix();
    std::unique_ptr<Expr> parsePrimary();

    std::vector<Token> tokens_;
    DiagnosticEngine& diagnostics_;
    std::size_t current_ = 0;
    std::size_t recursionDepth_ = 0;
    std::size_t maxRecursionDepth_ = kDefaultMaxRecursionDepth;
    bool abortParse_ = false;
    bool allowStructInit_ = true;
};

} // namespace muz
