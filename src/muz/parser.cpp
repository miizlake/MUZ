#include "muz/parser.hpp"

#include <limits>
#include <utility>

namespace muz {

Parser::Parser(std::vector<Token> tokens, DiagnosticEngine& diagnostics)
    : tokens_(std::move(tokens)), diagnostics_(diagnostics) {}

bool Parser::isAtEnd() const noexcept {
    return peek().type == TokenType::Eof;
}

const Token& Parser::peek() const noexcept {
    if (current_ >= tokens_.size()) {
        return tokens_.back();
    }
    return tokens_[current_];
}

const Token& Parser::peekNext() const noexcept {
    if (current_ + 1 >= tokens_.size()) {
        return tokens_.back();
    }
    return tokens_[current_ + 1];
}

const Token& Parser::previous() const noexcept {
    if (current_ == 0) {
        return tokens_.front();
    }
    return tokens_[current_ - 1];
}

const Token& Parser::advance() noexcept {
    if (!isAtEnd()) {
        ++current_;
    }
    return previous();
}

bool Parser::check(TokenType type) const noexcept {
    if (isAtEnd()) {
        return type == TokenType::Eof;
    }
    return peek().type == type;
}

bool Parser::checkNext(TokenType type) const noexcept {
    return peekNext().type == type;
}

bool Parser::match(TokenType type) noexcept {
    if (!check(type)) {
        return false;
    }
    advance();
    return true;
}

const Token& Parser::consume(TokenType type, const std::string& message) {
    if (check(type)) {
        return advance();
    }
    throw errorAt(peek(), message);
}

void Parser::consumeOptionalSemicolon() noexcept {
    while (match(TokenType::Semicolon)) {}
}

Parser::ParseError Parser::errorAt(const Token& token, const std::string& message) {
    diagnostics_.reportSyntax(token.location, message);
    return ParseError();
}

void Parser::synchronize() {
    auto isStmtStarter = [](TokenType t) {
        switch (t) {
            case TokenType::Fn:
            case TokenType::Async:
            case TokenType::Let:
            case TokenType::Const:
            case TokenType::Struct:
            case TokenType::Enum:
            case TokenType::Interface:
            case TokenType::If:
            case TokenType::While:
            case TokenType::For:
            case TokenType::Match:
            case TokenType::Return:
            case TokenType::Break:
            case TokenType::Continue:
            case TokenType::Try:
            case TokenType::Throw:
            case TokenType::Import:
            case TokenType::Export:
            case TokenType::Private:
                return true;
            default:
                return false;
        }
    };

    if (!isAtEnd() && isStmtStarter(peek().type) &&
        (current_ == 0 || peek().location.line > previous().location.line)) {
        return;
    }

    if (!isAtEnd()) {
        advance();
    }
    while (!isAtEnd()) {
        if (previous().type == TokenType::Semicolon) {
            return;
        }
        if (isStmtStarter(peek().type) || peek().type == TokenType::RBrace) {
            return;
        }
        advance();
    }
}

Program Parser::parse() {
    Program program;
    recursionDepth_ = 0;
    abortParse_ = false;
    allowStructInit_ = true;
    if (tokens_.empty()) {
        return program;
    }
    while (!isAtEnd() && !abortParse_) {
        if (match(TokenType::Semicolon)) {
            continue;
        }
        auto stmt = parseDeclaration();
        if (stmt) {
            program.statements.push_back(std::move(stmt));
        }
    }
    return program;
}

std::unique_ptr<Stmt> Parser::parseDeclaration() {
    try {
        if (match(TokenType::Import)) {
            return parseImportStatement();
        }
        if (match(TokenType::Export)) {
            return parseExportStatement();
        }
        if (match(TokenType::Private)) {
            return parsePrivateStatement();
        }
        if (match(TokenType::Struct)) {
            return parseStructDeclaration(Visibility::Default);
        }
        if (match(TokenType::Enum)) {
            return parseEnumDeclaration(Visibility::Default);
        }
        if (match(TokenType::Interface)) {
            return parseInterfaceDeclaration(Visibility::Default);
        }
        if (check(TokenType::Async) && checkNext(TokenType::Fn)) {
            advance(); // async
            if (current_ + 1 < tokens_.size() && tokens_[current_ + 1].type == TokenType::Identifier) {
                advance(); // fn
                return parseFnDeclaration(Visibility::Default, true, false);
            }
            // Otherwise anonymous async fn expression statement
            --current_;
        }
        if (check(TokenType::Fn) && checkNext(TokenType::Identifier)) {
            advance();
            return parseFnDeclaration(Visibility::Default, false, false);
        }
        if (match(TokenType::Let)) {
            return parseVarDeclaration(false, Visibility::Default);
        }
        if (match(TokenType::Const)) {
            return parseVarDeclaration(true, Visibility::Default);
        }
        return parseStatement();
    } catch (const ParseError&) {
        if (!abortParse_) {
            synchronize();
        }
        return nullptr;
    }
}

std::unique_ptr<TypeAnnotation> Parser::parseTypeAnnotation() {
    DepthGuard guard(*this, peek());
    SourceLocation loc = peek().location;
    std::unique_ptr<TypeAnnotation> base;

    if (match(TokenType::LParen)) {
        // Tuple type: (T1, T2) or grouped type: (T)
        std::vector<std::unique_ptr<TypeAnnotation>> elems;
        bool trailingComma = false;
        if (!check(TokenType::RParen)) {
            do {
                if (check(TokenType::RParen)) {
                    trailingComma = true;
                    break;
                }
                elems.push_back(parseTypeAnnotation());
            } while (match(TokenType::Comma));
        }
        consume(TokenType::RParen, "Expected ')' after tuple type.");
        if (elems.size() == 1 && !trailingComma) {
            base = std::move(elems[0]);
        } else {
            base = std::make_unique<TypeAnnotation>();
            base->kind = TypeAnnotKind::Tuple;
            base->location = loc;
            base->args = std::move(elems);
        }
    } else if (match(TokenType::Fn)) {
        consume(TokenType::LParen, "Expected '(' in function type annotation.");
        base = std::make_unique<TypeAnnotation>();
        base->kind = TypeAnnotKind::Function;
        base->location = loc;
        if (!check(TokenType::RParen)) {
            do {
                if (match(TokenType::DotDotDot)) {
                    base->variadicElem = parseTypeAnnotation();
                    break;
                }
                base->args.push_back(parseTypeAnnotation());
            } while (match(TokenType::Comma));
        }
        consume(TokenType::RParen, "Expected ')' after function type parameters.");
        if (match(TokenType::Arrow)) {
            base->returnType = parseTypeAnnotation();
        } else {
            auto anyRet = std::make_unique<TypeAnnotation>();
            anyRet->kind = TypeAnnotKind::Named;
            anyRet->location = loc;
            anyRet->name = "any";
            base->returnType = std::move(anyRet);
        }
    } else if (match(TokenType::Null)) {
        base = std::make_unique<TypeAnnotation>();
        base->kind = TypeAnnotKind::Named;
        base->location = loc;
        base->name = "null";
    } else {
        const Token& nameTok = consume(TokenType::Identifier, "Expected type name.");
        base = std::make_unique<TypeAnnotation>();
        base->kind = TypeAnnotKind::Named;
        base->location = nameTok.location;
        base->name = nameTok.lexeme;

        if (match(TokenType::Less)) {
            base->kind = TypeAnnotKind::Generic;
            if (!check(TokenType::Greater)) {
                do {
                    base->args.push_back(parseTypeAnnotation());
                } while (match(TokenType::Comma));
            }
            consume(TokenType::Greater, "Expected '>' after generic type arguments.");
        }
    }

    while (match(TokenType::Question)) {
        auto opt = std::make_unique<TypeAnnotation>();
        opt->kind = TypeAnnotKind::Optional;
        opt->location = previous().location;
        opt->inner = std::move(base);
        base = std::move(opt);
    }

    return base;
}

std::vector<ParamDecl> Parser::parseParamList(bool& outVariadic, std::size_t& outMinArity) {
    outVariadic = false;
    outMinArity = 0;
    bool seenDefault = false;
    std::vector<ParamDecl> params;

    if (!check(TokenType::RParen)) {
        do {
            ParamDecl param;
            if (match(TokenType::DotDotDot)) {
                param.isVariadic = true;
                outVariadic = true;
            }
            const Token& paramTok = consume(TokenType::Identifier, "Expected parameter name.");
            param.name = paramTok.lexeme;
            param.location = paramTok.location;

            if (match(TokenType::Colon)) {
                param.typeAnnot = parseTypeAnnotation();
            }

            if (match(TokenType::Equal)) {
                if (param.isVariadic) {
                    throw errorAt(previous(), "Variadic parameter cannot have a default value.");
                }
                seenDefault = true;
                param.defaultValue = parseExpression();
            } else if (!param.isVariadic) {
                if (seenDefault) {
                    throw errorAt(paramTok, "Required parameter '" + param.name +
                                  "' cannot follow a parameter with a default value.");
                }
                ++outMinArity;
            }

            params.push_back(std::move(param));

            if (outVariadic && check(TokenType::Comma)) {
                throw errorAt(peek(), "Variadic parameter must be the last parameter.");
            }
        } while (match(TokenType::Comma));
    }
    return params;
}

std::unique_ptr<Pattern> Parser::parsePattern() {
    auto pat = parseSinglePattern();
    if (check(TokenType::Pipe)) {
        auto orPat = std::make_unique<Pattern>();
        orPat->kind = PatternKind::Or;
        orPat->location = pat->location;
        orPat->elements.push_back(std::move(pat));
        while (match(TokenType::Pipe)) {
            orPat->elements.push_back(parseSinglePattern());
        }
        return orPat;
    }
    return pat;
}

std::unique_ptr<Pattern> Parser::parseSinglePattern() {
    DepthGuard guard(*this, peek());
    SourceLocation loc = peek().location;

    if (match(TokenType::Minus)) {
        if (check(TokenType::IntLiteral)) {
            const Token& tok = advance();
            auto pat = std::make_unique<Pattern>();
            pat->kind = PatternKind::Literal;
            pat->location = loc;
            pat->literalKind = LiteralKind::Int;
            pat->intValue = tok.isInt64MinMagnitude
                                ? std::numeric_limits<std::int64_t>::min()
                                : -tok.intValue;
            return pat;
        }
        if (check(TokenType::FloatLiteral)) {
            const Token& tok = advance();
            auto pat = std::make_unique<Pattern>();
            pat->kind = PatternKind::Literal;
            pat->location = loc;
            pat->literalKind = LiteralKind::Float;
            pat->floatValue = -tok.floatValue;
            return pat;
        }
        throw errorAt(peek(), "Expected numeric literal after '-' in pattern.");
    }
    if (match(TokenType::IntLiteral)) {
        if (previous().isInt64MinMagnitude) {
            throw errorAt(previous(), "Integer literal out of 64-bit range.");
        }
        auto pat = std::make_unique<Pattern>();
        pat->kind = PatternKind::Literal;
        pat->location = loc;
        pat->literalKind = LiteralKind::Int;
        pat->intValue = previous().intValue;
        return pat;
    }
    if (match(TokenType::FloatLiteral)) {
        auto pat = std::make_unique<Pattern>();
        pat->kind = PatternKind::Literal;
        pat->location = loc;
        pat->literalKind = LiteralKind::Float;
        pat->floatValue = previous().floatValue;
        return pat;
    }
    if (match(TokenType::StringLiteral)) {
        auto pat = std::make_unique<Pattern>();
        pat->kind = PatternKind::Literal;
        pat->location = loc;
        pat->literalKind = LiteralKind::String;
        pat->stringValue = previous().stringValue;
        return pat;
    }
    if (match(TokenType::True)) {
        auto pat = std::make_unique<Pattern>();
        pat->kind = PatternKind::Literal;
        pat->location = loc;
        pat->literalKind = LiteralKind::Bool;
        pat->boolValue = true;
        return pat;
    }
    if (match(TokenType::False)) {
        auto pat = std::make_unique<Pattern>();
        pat->kind = PatternKind::Literal;
        pat->location = loc;
        pat->literalKind = LiteralKind::Bool;
        pat->boolValue = false;
        return pat;
    }
    if (match(TokenType::Null)) {
        auto pat = std::make_unique<Pattern>();
        pat->kind = PatternKind::Literal;
        pat->location = loc;
        pat->literalKind = LiteralKind::Null;
        return pat;
    }
    if (match(TokenType::LParen)) {
        auto pat = std::make_unique<Pattern>();
        pat->kind = PatternKind::Tuple;
        pat->location = loc;
        if (!check(TokenType::RParen)) {
            do {
                if (check(TokenType::RParen)) break;
                pat->elements.push_back(parsePattern());
            } while (match(TokenType::Comma));
        }
        consume(TokenType::RParen, "Expected ')' after tuple pattern.");
        return pat;
    }
    if (match(TokenType::LBracket)) {
        auto pat = std::make_unique<Pattern>();
        pat->kind = PatternKind::Array;
        pat->location = loc;
        if (!check(TokenType::RBracket)) {
            do {
                if (check(TokenType::RBracket)) break;
                pat->elements.push_back(parsePattern());
            } while (match(TokenType::Comma));
        }
        consume(TokenType::RBracket, "Expected ']' after array pattern.");
        return pat;
    }
    if (match(TokenType::LBrace)) {
        auto pat = std::make_unique<Pattern>();
        pat->kind = PatternKind::Dict;
        pat->location = loc;
        if (!check(TokenType::RBrace)) {
            do {
                if (check(TokenType::RBrace)) break;
                PatternField field;
                if (match(TokenType::StringLiteral)) {
                    field.name = previous().stringValue;
                    field.location = previous().location;
                    consume(TokenType::Colon, "Expected ':' after string key in dictionary pattern.");
                    field.pattern = parsePattern();
                } else {
                    const Token& keyTok = consume(TokenType::Identifier, "Expected field or key name in pattern.");
                    field.name = keyTok.lexeme;
                    field.location = keyTok.location;
                    if (match(TokenType::Colon)) {
                        field.pattern = parsePattern();
                    } else {
                        auto bind = std::make_unique<Pattern>();
                        bind->kind = PatternKind::Binding;
                        bind->location = keyTok.location;
                        bind->name = keyTok.lexeme;
                        field.pattern = std::move(bind);
                    }
                }
                pat->fields.push_back(std::move(field));
            } while (match(TokenType::Comma));
        }
        consume(TokenType::RBrace, "Expected '}' after dictionary pattern.");
        return pat;
    }
    if (match(TokenType::Identifier)) {
        const Token& tok = previous();
        if (tok.lexeme == "_") {
            auto pat = std::make_unique<Pattern>();
            pat->kind = PatternKind::Wildcard;
            pat->location = tok.location;
            return pat;
        }
        if (match(TokenType::Dot)) {
            const Token& varTok = consume(TokenType::Identifier, "Expected enum variant name after '.'.");
            auto pat = std::make_unique<Pattern>();
            pat->kind = PatternKind::EnumVariant;
            pat->location = tok.location;
            pat->name = tok.lexeme;
            pat->variant = varTok.lexeme;
            return pat;
        }
        if (match(TokenType::LBrace)) {
            auto pat = std::make_unique<Pattern>();
            pat->kind = PatternKind::Struct;
            pat->location = tok.location;
            pat->name = tok.lexeme;
            if (!check(TokenType::RBrace)) {
                do {
                    if (check(TokenType::RBrace)) break;
                    const Token& fieldTok = consume(TokenType::Identifier, "Expected field name in struct pattern.");
                    PatternField field;
                    field.name = fieldTok.lexeme;
                    field.location = fieldTok.location;
                    if (match(TokenType::Colon)) {
                        field.pattern = parsePattern();
                    } else {
                        auto bind = std::make_unique<Pattern>();
                        bind->kind = PatternKind::Binding;
                        bind->location = fieldTok.location;
                        bind->name = fieldTok.lexeme;
                        field.pattern = std::move(bind);
                    }
                    pat->fields.push_back(std::move(field));
                } while (match(TokenType::Comma));
            }
            consume(TokenType::RBrace, "Expected '}' after struct pattern.");
            return pat;
        }
        auto pat = std::make_unique<Pattern>();
        pat->kind = PatternKind::Binding;
        pat->location = tok.location;
        pat->name = tok.lexeme;
        return pat;
    }

    throw errorAt(peek(), "Expected pattern.");
}

std::unique_ptr<Stmt> Parser::parseVarDeclaration(bool isConst, Visibility visibility) {
    SourceLocation loc = previous().location;

    // Destructuring declaration: let [a, b] = ..., let (a, b) = ..., let { a, b } = ..., let Point { x, y } = ...
    bool isDestructure =
        check(TokenType::LBracket) ||
        check(TokenType::LParen) ||
        check(TokenType::LBrace) ||
        (check(TokenType::Identifier) && checkNext(TokenType::LBrace));

    if (isDestructure) {
        auto pattern = parseSinglePattern();
        std::unique_ptr<TypeAnnotation> typeAnnot;
        if (match(TokenType::Colon)) {
            typeAnnot = parseTypeAnnotation();
        }
        consume(TokenType::Equal, "Destructuring declaration must be initialized with '='.");
        auto initializer = parseExpression();
        consumeOptionalSemicolon();

        auto stmt = std::make_unique<DestructureVarStmt>();
        stmt->location = loc;
        stmt->isConst = isConst;
        stmt->visibility = visibility;
        stmt->pattern = std::move(pattern);
        stmt->typeAnnot = std::move(typeAnnot);
        stmt->initializer = std::move(initializer);
        return stmt;
    }

    const Token& nameTok = consume(TokenType::Identifier, "Expected variable name.");

    std::unique_ptr<TypeAnnotation> typeAnnot;
    if (match(TokenType::Colon)) {
        typeAnnot = parseTypeAnnotation();
    }

    std::unique_ptr<Expr> initializer;
    if (match(TokenType::Equal)) {
        initializer = parseExpression();
    } else if (isConst) {
        throw errorAt(peek(), "Constant '" + nameTok.lexeme + "' must be initialized with '='.");
    }

    consumeOptionalSemicolon();

    auto stmt = std::make_unique<VarDeclStmt>();
    stmt->location = loc;
    stmt->isConst = isConst;
    stmt->visibility = visibility;
    stmt->name = nameTok.lexeme;
    stmt->typeAnnot = std::move(typeAnnot);
    stmt->initializer = std::move(initializer);
    return stmt;
}

std::unique_ptr<Stmt> Parser::parseFnDeclaration(Visibility visibility, bool isAsync, bool isMethod) {
    SourceLocation loc = previous().location;
    const Token& nameTok = consume(TokenType::Identifier, "Expected function name.");
    consume(TokenType::LParen, "Expected '(' after function name.");

    bool isVariadic = false;
    std::size_t minArity = 0;
    auto paramDecls = parseParamList(isVariadic, minArity);
    consume(TokenType::RParen, "Expected ')' after parameters.");

    std::unique_ptr<TypeAnnotation> returnTypeAnnot;
    if (match(TokenType::Arrow)) {
        returnTypeAnnot = parseTypeAnnotation();
    }

    if (!check(TokenType::LBrace)) {
        throw errorAt(peek(), "Expected '{' before function body.");
    }
    auto body = parseBlock();

    auto stmt = std::make_unique<FnDeclStmt>();
    stmt->location = loc;
    stmt->name = nameTok.lexeme;
    stmt->params.reserve(paramDecls.size());
    for (const auto& p : paramDecls) {
        stmt->params.push_back(p.name);
    }
    stmt->paramDecls = std::move(paramDecls);
    stmt->returnTypeAnnot = std::move(returnTypeAnnot);
    stmt->body = std::move(body);
    stmt->visibility = visibility;
    stmt->isAsync = isAsync;
    stmt->isMethod = isMethod;
    stmt->isVariadic = isVariadic;
    stmt->minArity = minArity;
    return stmt;
}

std::unique_ptr<Stmt> Parser::parseStructDeclaration(Visibility visibility) {
    SourceLocation loc = previous().location;
    const Token& nameTok = consume(TokenType::Identifier, "Expected struct name.");

    auto stmt = std::make_unique<StructDeclStmt>();
    stmt->location = loc;
    stmt->name = nameTok.lexeme;
    stmt->visibility = visibility;

    // Optional interface conformance list: struct Circle : Drawable, Serializable { ... }
    if (match(TokenType::Colon)) {
        do {
            const Token& ifaceTok = consume(TokenType::Identifier, "Expected interface name after ':'.");
            stmt->interfaces.push_back(ifaceTok.lexeme);
            stmt->interfaceLocations.push_back(ifaceTok.location);
        } while (match(TokenType::Comma));
    }

    consume(TokenType::LBrace, "Expected '{' before struct body.");
    DepthGuard guard(*this, previous());

    while (!check(TokenType::RBrace) && !isAtEnd() && !abortParse_) {
        if (match(TokenType::Semicolon) || match(TokenType::Comma)) {
            continue;
        }
        bool methodAsync = false;
        if (match(TokenType::Async)) {
            methodAsync = true;
            consume(TokenType::Fn, "Expected 'fn' after 'async' in struct body.");
            auto method = parseFnDeclaration(Visibility::Default, methodAsync, true);
            stmt->methods.emplace_back(static_cast<FnDeclStmt*>(method.release()));
            continue;
        }
        if (match(TokenType::Fn)) {
            auto method = parseFnDeclaration(Visibility::Default, false, true);
            stmt->methods.emplace_back(static_cast<FnDeclStmt*>(method.release()));
            continue;
        }

        const Token& fieldTok = consume(TokenType::Identifier, "Expected field or method declaration in struct.");
        StructFieldDecl field;
        field.name = fieldTok.lexeme;
        field.location = fieldTok.location;
        if (match(TokenType::Colon)) {
            field.typeAnnot = parseTypeAnnotation();
        }
        if (match(TokenType::Equal)) {
            field.defaultValue = parseExpression();
        }
        consumeOptionalSemicolon();
        match(TokenType::Comma);
        stmt->fields.push_back(std::move(field));
    }

    consume(TokenType::RBrace, "Expected '}' after struct body.");
    return stmt;
}

std::unique_ptr<Stmt> Parser::parseEnumDeclaration(Visibility visibility) {
    SourceLocation loc = previous().location;
    const Token& nameTok = consume(TokenType::Identifier, "Expected enum name.");

    auto stmt = std::make_unique<EnumDeclStmt>();
    stmt->location = loc;
    stmt->name = nameTok.lexeme;
    stmt->visibility = visibility;

    consume(TokenType::LBrace, "Expected '{' before enum body.");
    while (!check(TokenType::RBrace) && !isAtEnd() && !abortParse_) {
        const Token& varTok = consume(TokenType::Identifier, "Expected enum variant name.");
        stmt->variants.push_back(EnumVariantDecl{varTok.lexeme, varTok.location});
        if (!match(TokenType::Comma)) {
            consumeOptionalSemicolon();
        }
    }
    consume(TokenType::RBrace, "Expected '}' after enum body.");
    return stmt;
}

std::unique_ptr<Stmt> Parser::parseInterfaceDeclaration(Visibility visibility) {
    SourceLocation loc = previous().location;
    const Token& nameTok = consume(TokenType::Identifier, "Expected interface name.");

    auto stmt = std::make_unique<InterfaceDeclStmt>();
    stmt->location = loc;
    stmt->name = nameTok.lexeme;
    stmt->visibility = visibility;

    consume(TokenType::LBrace, "Expected '{' before interface body.");
    while (!check(TokenType::RBrace) && !isAtEnd() && !abortParse_) {
        if (match(TokenType::Semicolon)) {
            continue;
        }
        bool isAsync = match(TokenType::Async);
        consume(TokenType::Fn, "Expected 'fn' in interface body.");
        const Token& methodTok = consume(TokenType::Identifier, "Expected method name in interface.");
        consume(TokenType::LParen, "Expected '(' after interface method name.");
        bool isVariadic = false;
        std::size_t minArity = 0;
        auto params = parseParamList(isVariadic, minArity);
        (void)isVariadic;
        (void)minArity;
        consume(TokenType::RParen, "Expected ')' after interface method parameters.");
        std::unique_ptr<TypeAnnotation> retAnnot;
        if (match(TokenType::Arrow)) {
            retAnnot = parseTypeAnnotation();
        }
        consumeOptionalSemicolon();

        InterfaceMethodDecl m;
        m.name = methodTok.lexeme;
        m.location = methodTok.location;
        m.params = std::move(params);
        m.returnTypeAnnot = std::move(retAnnot);
        m.isAsync = isAsync;
        stmt->methods.push_back(std::move(m));
    }
    consume(TokenType::RBrace, "Expected '}' after interface body.");
    return stmt;
}

namespace {

bool isValidIdentName(const std::string& name) noexcept {
    if (name.empty()) return false;
    auto isStart = [](unsigned char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; };
    auto isCont = [&](unsigned char c) { return isStart(c) || (c >= '0' && c <= '9'); };
    if (!isStart(static_cast<unsigned char>(name[0]))) return false;
    for (std::size_t i = 1; i < name.size(); ++i) {
        if (!isCont(static_cast<unsigned char>(name[i]))) return false;
    }
    return true;
}

std::string deriveModuleAlias(const std::string& path) {
    std::size_t slash = path.find_last_of("/\\");
    std::string base = (slash == std::string::npos) ? path : path.substr(slash + 1);
    if (base.size() > 4 && base.compare(base.size() - 4, 4, ".muz") == 0) {
        base.erase(base.size() - 4);
    }
    return base;
}

} // namespace

std::unique_ptr<Stmt> Parser::parseImportStatement() {
    SourceLocation loc = previous().location;
    auto stmt = std::make_unique<ImportStmt>();
    stmt->location = loc;

    if (match(TokenType::LBrace)) {
        stmt->isSelective = true;
        if (!check(TokenType::RBrace)) {
            do {
                if (check(TokenType::RBrace)) break;
                const Token& nameTok = consume(TokenType::Identifier, "Expected imported symbol name.");
                ImportItem item;
                item.name = nameTok.lexeme;
                item.alias = nameTok.lexeme;
                item.location = nameTok.location;
                if (check(TokenType::Identifier) && peek().lexeme == "as") {
                    advance();
                    const Token& aliasTok = consume(TokenType::Identifier, "Expected alias name after 'as'.");
                    item.alias = aliasTok.lexeme;
                }
                stmt->items.push_back(std::move(item));
            } while (match(TokenType::Comma));
        }
        consume(TokenType::RBrace, "Expected '}' after import list.");
        if (!check(TokenType::Identifier) || peek().lexeme != "from") {
            throw errorAt(peek(), "Expected 'from' after selective import list.");
        }
        advance();
        const Token& pathTok = consume(TokenType::StringLiteral, "Expected module path string after 'from'.");
        stmt->modulePath = pathTok.stringValue;
        consumeOptionalSemicolon();
        return stmt;
    }

    const Token& pathTok = consume(TokenType::StringLiteral, "Expected module path string or '{' after 'import'.");
    stmt->modulePath = pathTok.stringValue;
    if (check(TokenType::Identifier) && peek().lexeme == "as") {
        advance();
        const Token& aliasTok = consume(TokenType::Identifier, "Expected alias name after 'as'.");
        stmt->namespaceAlias = aliasTok.lexeme;
    } else {
        std::string derived = deriveModuleAlias(stmt->modulePath);
        if (!isValidIdentName(derived)) {
            throw errorAt(pathTok,
                "Cannot derive a valid module alias from '" + stmt->modulePath +
                "'; specify an explicit alias using 'as <name>'.");
        }
        stmt->namespaceAlias = std::move(derived);
    }
    consumeOptionalSemicolon();
    return stmt;
}

std::unique_ptr<Stmt> Parser::parseExportStatement() {
    SourceLocation loc = previous().location;
    if (match(TokenType::LBrace)) {
        auto stmt = std::make_unique<ExportListStmt>();
        stmt->location = loc;
        if (!check(TokenType::RBrace)) {
            do {
                if (check(TokenType::RBrace)) break;
                const Token& nameTok = consume(TokenType::Identifier, "Expected symbol name in export list.");
                stmt->names.push_back(nameTok.lexeme);
                stmt->nameLocations.push_back(nameTok.location);
            } while (match(TokenType::Comma));
        }
        consume(TokenType::RBrace, "Expected '}' after export list.");
        consumeOptionalSemicolon();
        return stmt;
    }
    if (match(TokenType::Struct)) {
        return parseStructDeclaration(Visibility::Export);
    }
    if (match(TokenType::Enum)) {
        return parseEnumDeclaration(Visibility::Export);
    }
    if (match(TokenType::Interface)) {
        return parseInterfaceDeclaration(Visibility::Export);
    }
    if (match(TokenType::Async)) {
        consume(TokenType::Fn, "Expected 'fn' after 'export async'.");
        return parseFnDeclaration(Visibility::Export, true, false);
    }
    if (check(TokenType::Fn) && checkNext(TokenType::Identifier)) {
        advance();
        return parseFnDeclaration(Visibility::Export, false, false);
    }
    if (match(TokenType::Let)) {
        return parseVarDeclaration(false, Visibility::Export);
    }
    if (match(TokenType::Const)) {
        return parseVarDeclaration(true, Visibility::Export);
    }
    throw errorAt(peek(), "Expected 'fn', 'async fn', 'let', 'const', 'struct', 'enum', 'interface', or '{' after 'export'.");
}

std::unique_ptr<Stmt> Parser::parsePrivateStatement() {
    if (match(TokenType::Struct)) {
        return parseStructDeclaration(Visibility::Private);
    }
    if (match(TokenType::Enum)) {
        return parseEnumDeclaration(Visibility::Private);
    }
    if (match(TokenType::Interface)) {
        return parseInterfaceDeclaration(Visibility::Private);
    }
    if (match(TokenType::Async)) {
        consume(TokenType::Fn, "Expected 'fn' after 'private async'.");
        return parseFnDeclaration(Visibility::Private, true, false);
    }
    if (check(TokenType::Fn) && checkNext(TokenType::Identifier)) {
        advance();
        return parseFnDeclaration(Visibility::Private, false, false);
    }
    if (match(TokenType::Let)) {
        return parseVarDeclaration(false, Visibility::Private);
    }
    if (match(TokenType::Const)) {
        return parseVarDeclaration(true, Visibility::Private);
    }
    throw errorAt(peek(), "Expected 'fn', 'async fn', 'let', 'const', 'struct', 'enum', or 'interface' after 'private'.");
}

std::unique_ptr<Stmt> Parser::parseStatement() {
    if (match(TokenType::If)) {
        return parseIfStatement();
    }
    if (match(TokenType::While)) {
        return parseWhileStatement();
    }
    if (match(TokenType::For)) {
        return parseForStatement();
    }
    if (match(TokenType::Return)) {
        return parseReturnStatement();
    }
    if (match(TokenType::Break)) {
        return parseBreakStatement();
    }
    if (match(TokenType::Continue)) {
        return parseContinueStatement();
    }
    if (match(TokenType::Try)) {
        return parseTryStatement();
    }
    if (match(TokenType::Throw)) {
        return parseThrowStatement();
    }
    if (check(TokenType::LBrace)) {
        return parseBlock();
    }
    return parseExpressionStatement();
}

std::unique_ptr<BlockStmt> Parser::parseBlock() {
    const Token& openBrace = consume(TokenType::LBrace, "Expected '{'.");
    DepthGuard guard(*this, openBrace);
    auto block = std::make_unique<BlockStmt>();
    block->location = openBrace.location;

    bool savedAllow = allowStructInit_;
    allowStructInit_ = true;
    while (!check(TokenType::RBrace) && !isAtEnd() && !abortParse_) {
        if (match(TokenType::Semicolon)) {
            continue;
        }
        auto stmt = parseDeclaration();
        if (stmt) {
            block->statements.push_back(std::move(stmt));
        }
    }
    allowStructInit_ = savedAllow;

    if (abortParse_) {
        throw ParseError();
    }
    consume(TokenType::RBrace, "Expected '}' after block.");
    return block;
}

std::unique_ptr<Stmt> Parser::parseIfStatement() {
    SourceLocation loc = previous().location;
    bool savedAllow = allowStructInit_;
    allowStructInit_ = false;
    auto condition = parseExpression();
    allowStructInit_ = savedAllow;

    if (!check(TokenType::LBrace)) {
        throw errorAt(peek(), "Expected '{' after 'if' condition.");
    }
    auto thenBranch = parseBlock();

    std::unique_ptr<Stmt> elseBranch;
    if (match(TokenType::Else)) {
        if (match(TokenType::If)) {
            DepthGuard guard(*this, previous());
            elseBranch = parseIfStatement();
        } else {
            if (!check(TokenType::LBrace)) {
                throw errorAt(peek(), "Expected '{' or 'if' after 'else'.");
            }
            elseBranch = parseBlock();
        }
    }

    auto stmt = std::make_unique<IfStmt>();
    stmt->location = loc;
    stmt->condition = std::move(condition);
    stmt->thenBranch = std::move(thenBranch);
    stmt->elseBranch = std::move(elseBranch);
    return stmt;
}

std::unique_ptr<Stmt> Parser::parseWhileStatement() {
    SourceLocation loc = previous().location;
    bool savedAllow = allowStructInit_;
    allowStructInit_ = false;
    auto condition = parseExpression();
    allowStructInit_ = savedAllow;

    if (!check(TokenType::LBrace)) {
        throw errorAt(peek(), "Expected '{' after 'while' condition.");
    }
    auto body = parseBlock();

    auto stmt = std::make_unique<WhileStmt>();
    stmt->location = loc;
    stmt->condition = std::move(condition);
    stmt->body = std::move(body);
    return stmt;
}

std::unique_ptr<Stmt> Parser::parseForStatement() {
    SourceLocation loc = previous().location;

    if (check(TokenType::Identifier) && checkNext(TokenType::In)) {
        const Token& varTok = advance();
        advance(); // consume 'in'
        bool savedAllow = allowStructInit_;
        allowStructInit_ = false;
        auto iterable = parseExpression();
        allowStructInit_ = savedAllow;
        if (!check(TokenType::LBrace)) {
            throw errorAt(peek(), "Expected '{' after 'for ... in' iterable.");
        }
        auto body = parseBlock();

        auto stmt = std::make_unique<ForInStmt>();
        stmt->location = loc;
        stmt->varName = varTok.lexeme;
        stmt->iterable = std::move(iterable);
        stmt->body = std::move(body);
        return stmt;
    }

    consume(TokenType::LParen, "Expected '(' or '<ident> in' after 'for'.");

    std::unique_ptr<Stmt> initializer;
    if (match(TokenType::Semicolon)) {
        initializer = nullptr;
    } else if (match(TokenType::Let)) {
        SourceLocation initLoc = previous().location;
        const Token& nameTok = consume(TokenType::Identifier, "Expected variable name.");
        std::unique_ptr<TypeAnnotation> typeAnnot;
        if (match(TokenType::Colon)) {
            typeAnnot = parseTypeAnnotation();
        }
        std::unique_ptr<Expr> initExpr;
        if (match(TokenType::Equal)) {
            initExpr = parseExpression();
        }
        consume(TokenType::Semicolon, "Expected ';' after for-loop initializer.");
        auto varDecl = std::make_unique<VarDeclStmt>();
        varDecl->location = initLoc;
        varDecl->isConst = false;
        varDecl->name = nameTok.lexeme;
        varDecl->typeAnnot = std::move(typeAnnot);
        varDecl->initializer = std::move(initExpr);
        initializer = std::move(varDecl);
    } else {
        auto expr = parseExpression();
        SourceLocation exprLoc = expr->location;
        consume(TokenType::Semicolon, "Expected ';' after for-loop initializer.");
        auto exprStmt = std::make_unique<ExprStmt>();
        exprStmt->location = exprLoc;
        exprStmt->expression = std::move(expr);
        initializer = std::move(exprStmt);
    }

    std::unique_ptr<Expr> condition;
    if (!check(TokenType::Semicolon)) {
        condition = parseExpression();
    }
    consume(TokenType::Semicolon, "Expected ';' after for-loop condition.");

    std::unique_ptr<Expr> increment;
    if (!check(TokenType::RParen)) {
        increment = parseExpression();
    }
    consume(TokenType::RParen, "Expected ')' after for-loop clauses.");

    if (!check(TokenType::LBrace)) {
        throw errorAt(peek(), "Expected '{' before for-loop body.");
    }
    auto body = parseBlock();

    auto stmt = std::make_unique<ForStmt>();
    stmt->location = loc;
    stmt->initializer = std::move(initializer);
    stmt->condition = std::move(condition);
    stmt->increment = std::move(increment);
    stmt->body = std::move(body);
    return stmt;
}

std::unique_ptr<Stmt> Parser::parseReturnStatement() {
    SourceLocation loc = previous().location;
    std::unique_ptr<Expr> value;

    if (!check(TokenType::Semicolon) &&
        !check(TokenType::RBrace) &&
        !isAtEnd() &&
        peek().location.line == loc.line) {
        value = parseExpression();
    }
    consumeOptionalSemicolon();

    auto stmt = std::make_unique<ReturnStmt>();
    stmt->location = loc;
    stmt->value = std::move(value);
    return stmt;
}

std::unique_ptr<Stmt> Parser::parseBreakStatement() {
    SourceLocation loc = previous().location;
    consumeOptionalSemicolon();
    auto stmt = std::make_unique<BreakStmt>();
    stmt->location = loc;
    return stmt;
}

std::unique_ptr<Stmt> Parser::parseContinueStatement() {
    SourceLocation loc = previous().location;
    consumeOptionalSemicolon();
    auto stmt = std::make_unique<ContinueStmt>();
    stmt->location = loc;
    return stmt;
}

std::unique_ptr<Stmt> Parser::parseTryStatement() {
    SourceLocation loc = previous().location;
    if (!check(TokenType::LBrace)) {
        throw errorAt(peek(), "Expected '{' after 'try'.");
    }
    auto tryBlock = parseBlock();

    consume(TokenType::Catch, "Expected 'catch' after 'try' block.");
    std::string catchVar;
    if (match(TokenType::LParen)) {
        const Token& varTok = consume(TokenType::Identifier, "Expected exception variable name.");
        catchVar = varTok.lexeme;
        consume(TokenType::RParen, "Expected ')' after exception variable name.");
    } else if (match(TokenType::Identifier)) {
        catchVar = previous().lexeme;
    }

    if (!check(TokenType::LBrace)) {
        throw errorAt(peek(), "Expected '{' after 'catch'.");
    }
    auto catchBlock = parseBlock();

    auto stmt = std::make_unique<TryStmt>();
    stmt->location = loc;
    stmt->tryBlock = std::move(tryBlock);
    stmt->catchVar = std::move(catchVar);
    stmt->catchBlock = std::move(catchBlock);
    return stmt;
}

std::unique_ptr<Stmt> Parser::parseThrowStatement() {
    SourceLocation loc = previous().location;
    if (check(TokenType::Semicolon) || check(TokenType::RBrace) || isAtEnd()) {
        throw errorAt(peek(), "Expected expression after 'throw'.");
    }
    auto value = parseExpression();
    consumeOptionalSemicolon();
    auto stmt = std::make_unique<ThrowStmt>();
    stmt->location = loc;
    stmt->value = std::move(value);
    return stmt;
}

std::unique_ptr<Stmt> Parser::parseExpressionStatement() {
    auto expr = parseExpression();
    SourceLocation loc = expr->location;
    consumeOptionalSemicolon();

    auto stmt = std::make_unique<ExprStmt>();
    stmt->location = loc;
    stmt->expression = std::move(expr);
    return stmt;
}

bool Parser::isStructInitAhead() const noexcept {
    if (!check(TokenType::LBrace)) {
        return false;
    }
    if (current_ + 1 >= tokens_.size()) {
        return false;
    }
    TokenType t1 = tokens_[current_ + 1].type;
    if (t1 == TokenType::RBrace) {
        return allowStructInit_;
    }
    if (t1 == TokenType::Identifier && current_ + 2 < tokens_.size() &&
        tokens_[current_ + 2].type == TokenType::Colon) {
        return true;
    }
    return false;
}

std::unique_ptr<Expr> Parser::parseMatchExpression() {
    SourceLocation loc = previous().location;
    bool savedAllow = allowStructInit_;
    allowStructInit_ = false;
    auto subject = parseExpression();
    allowStructInit_ = savedAllow;

    consume(TokenType::LBrace, "Expected '{' after match subject.");
    DepthGuard guard(*this, previous());

    auto matchExpr = std::make_unique<MatchExpr>();
    matchExpr->location = loc;
    matchExpr->subject = std::move(subject);

    while (!check(TokenType::RBrace) && !isAtEnd() && !abortParse_) {
        if (match(TokenType::Semicolon) || match(TokenType::Comma)) {
            continue;
        }
        MatchArm arm;
        arm.location = peek().location;
        arm.pattern = parsePattern();
        if (match(TokenType::If)) {
            arm.guard = parseExpression();
        }
        consume(TokenType::FatArrow, "Expected '=>' after match pattern.");
        if (check(TokenType::LBrace)) {
            // Disambiguate block vs dict literal in match arm:
            // empty {} is empty block, { ident: expr } is dict literal
            if (isStructInitAhead()) {
                // dict literal only if next is ident:
                if (current_ + 2 < tokens_.size() &&
                    tokens_[current_ + 1].type == TokenType::Identifier &&
                    tokens_[current_ + 2].type == TokenType::Colon) {
                    arm.bodyExpr = parseExpression();
                } else {
                    arm.bodyBlock = parseBlock();
                }
            } else {
                arm.bodyBlock = parseBlock();
            }
        } else {
            arm.bodyExpr = parseExpression();
        }
        match(TokenType::Comma);
        consumeOptionalSemicolon();
        matchExpr->arms.push_back(std::move(arm));
    }

    consume(TokenType::RBrace, "Expected '}' after match arms.");
    return matchExpr;
}

std::unique_ptr<Expr> Parser::parseExpression() {
    DepthGuard guard(*this, peek());
    return parseAssignment();
}

std::unique_ptr<Expr> Parser::parseAssignment() {
    auto expr = parseNullCoalesce();

    if (match(TokenType::Equal) ||
        match(TokenType::PlusEqual) ||
        match(TokenType::MinusEqual) ||
        match(TokenType::StarEqual) ||
        match(TokenType::SlashEqual)) {
        Token opTok = previous();
        AssignOp op = AssignOp::Assign;
        switch (opTok.type) {
            case TokenType::Equal:      op = AssignOp::Assign; break;
            case TokenType::PlusEqual:  op = AssignOp::AddAssign; break;
            case TokenType::MinusEqual: op = AssignOp::SubAssign; break;
            case TokenType::StarEqual:  op = AssignOp::MulAssign; break;
            case TokenType::SlashEqual: op = AssignOp::DivAssign; break;
            default: break;
        }

        DepthGuard guard(*this, opTok);
        auto value = parseAssignment();

        if (auto* ident = dynamic_cast<IdentifierExpr*>(expr.get())) {
            auto assign = std::make_unique<AssignExpr>();
            assign->location = ident->location;
            assign->name = ident->name;
            assign->op = op;
            assign->value = std::move(value);
            return assign;
        }
        if (auto* idx = dynamic_cast<IndexExpr*>(expr.get())) {
            auto assign = std::make_unique<IndexAssignExpr>();
            assign->location = idx->location;
            assign->target = std::move(idx->target);
            assign->index = std::move(idx->index);
            assign->op = op;
            assign->value = std::move(value);
            assign->isDotAccess = idx->isDotAccess;
            assign->fieldName = idx->memberName;
            return assign;
        }

        throw errorAt(opTok, "Invalid assignment target.");
    }

    return expr;
}

std::unique_ptr<Expr> Parser::parseNullCoalesce() {
    auto expr = parseLogicalOr();
    while (match(TokenType::QuestionQuestion)) {
        Token opTok = previous();
        auto right = parseLogicalOr();
        auto nc = std::make_unique<NullCoalesceExpr>();
        nc->location = opTok.location;
        nc->left = std::move(expr);
        nc->right = std::move(right);
        expr = std::move(nc);
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseLogicalOr() {
    auto expr = parseLogicalAnd();
    while (match(TokenType::PipePipe)) {
        Token opTok = previous();
        auto right = parseLogicalAnd();
        auto bin = std::make_unique<BinaryExpr>();
        bin->location = opTok.location;
        bin->op = BinaryOp::Or;
        bin->left = std::move(expr);
        bin->right = std::move(right);
        expr = std::move(bin);
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseLogicalAnd() {
    auto expr = parseEquality();
    while (match(TokenType::AmpAmp)) {
        Token opTok = previous();
        auto right = parseEquality();
        auto bin = std::make_unique<BinaryExpr>();
        bin->location = opTok.location;
        bin->op = BinaryOp::And;
        bin->left = std::move(expr);
        bin->right = std::move(right);
        expr = std::move(bin);
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseEquality() {
    auto expr = parseComparison();
    while (match(TokenType::EqualEqual) || match(TokenType::BangEqual)) {
        Token opTok = previous();
        BinaryOp op = (opTok.type == TokenType::EqualEqual) ? BinaryOp::Eq : BinaryOp::Neq;
        auto right = parseComparison();
        auto bin = std::make_unique<BinaryExpr>();
        bin->location = opTok.location;
        bin->op = op;
        bin->left = std::move(expr);
        bin->right = std::move(right);
        expr = std::move(bin);
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseComparison() {
    auto expr = parseRange();
    while (true) {
        if (match(TokenType::Less) ||
            match(TokenType::LessEqual) ||
            match(TokenType::Greater) ||
            match(TokenType::GreaterEqual)) {
            Token opTok = previous();
            BinaryOp op = BinaryOp::Lt;
            switch (opTok.type) {
                case TokenType::Less:         op = BinaryOp::Lt; break;
                case TokenType::LessEqual:    op = BinaryOp::Lte; break;
                case TokenType::Greater:      op = BinaryOp::Gt; break;
                case TokenType::GreaterEqual: op = BinaryOp::Gte; break;
                default: break;
            }
            auto right = parseRange();
            auto bin = std::make_unique<BinaryExpr>();
            bin->location = opTok.location;
            bin->op = op;
            bin->left = std::move(expr);
            bin->right = std::move(right);
            expr = std::move(bin);
        } else if (check(TokenType::Identifier) && peek().lexeme == "is") {
            Token isTok = advance();
            auto test = std::make_unique<TypeTestExpr>();
            test->location = isTok.location;
            test->target = std::move(expr);
            test->typeAnnot = parseTypeAnnotation();
            expr = std::move(test);
        } else {
            break;
        }
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseRange() {
    auto expr = parseTerm();
    if (match(TokenType::DotDot)) {
        Token opTok = previous();
        auto endExpr = parseTerm();
        auto range = std::make_unique<RangeExpr>();
        range->location = opTok.location;
        range->start = std::move(expr);
        range->end = std::move(endExpr);
        return range;
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseTerm() {
    auto expr = parseFactor();
    while (match(TokenType::Plus) || match(TokenType::Minus)) {
        Token opTok = previous();
        BinaryOp op = (opTok.type == TokenType::Plus) ? BinaryOp::Add : BinaryOp::Sub;
        auto right = parseFactor();
        auto bin = std::make_unique<BinaryExpr>();
        bin->location = opTok.location;
        bin->op = op;
        bin->left = std::move(expr);
        bin->right = std::move(right);
        expr = std::move(bin);
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseFactor() {
    auto expr = parseUnary();
    while (match(TokenType::Star) || match(TokenType::Slash) || match(TokenType::Percent)) {
        Token opTok = previous();
        BinaryOp op = BinaryOp::Mul;
        if (opTok.type == TokenType::Slash) op = BinaryOp::Div;
        else if (opTok.type == TokenType::Percent) op = BinaryOp::Mod;
        auto right = parseUnary();
        auto bin = std::make_unique<BinaryExpr>();
        bin->location = opTok.location;
        bin->op = op;
        bin->left = std::move(expr);
        bin->right = std::move(right);
        expr = std::move(bin);
    }
    return expr;
}

std::unique_ptr<Expr> Parser::parseUnary() {
    if (match(TokenType::Await)) {
        Token awTok = previous();
        DepthGuard guard(*this, awTok);
        auto operand = parseUnary();
        auto aw = std::make_unique<AwaitExpr>();
        aw->location = awTok.location;
        aw->value = std::move(operand);
        return aw;
    }
    if (match(TokenType::Yield)) {
        Token yTok = previous();
        DepthGuard guard(*this, yTok);
        auto y = std::make_unique<YieldExpr>();
        y->location = yTok.location;
        if (!check(TokenType::Semicolon) &&
            !check(TokenType::RBrace) &&
            !check(TokenType::RParen) &&
            !check(TokenType::Comma) &&
            !isAtEnd() &&
            peek().location.line == yTok.location.line) {
            y->value = parseExpression();
        }
        return y;
    }
    if (match(TokenType::Bang) || match(TokenType::Minus)) {
        Token opTok = previous();
        if (opTok.type == TokenType::Minus &&
            check(TokenType::IntLiteral) &&
            peek().isInt64MinMagnitude) {
            advance();
            auto lit = std::make_unique<LiteralExpr>();
            lit->location = opTok.location;
            lit->kind = LiteralKind::Int;
            lit->intValue = std::numeric_limits<std::int64_t>::min();
            return lit;
        }
        DepthGuard guard(*this, opTok);
        UnaryOp op = (opTok.type == TokenType::Minus) ? UnaryOp::Negate : UnaryOp::LogicalNot;
        auto right = parseUnary();
        auto unary = std::make_unique<UnaryExpr>();
        unary->location = opTok.location;
        unary->op = op;
        unary->operand = std::move(right);
        return unary;
    }
    return parsePostfix();
}

std::unique_ptr<Expr> Parser::parsePostfix() {
    auto expr = parsePrimary();

    while (true) {
        if (check(TokenType::LParen) && peek().location.line == previous().location.line) {
            Token lparen = advance();
            bool savedAllow = allowStructInit_;
            allowStructInit_ = true;
            std::vector<std::unique_ptr<Expr>> args;
            if (!check(TokenType::RParen)) {
                do {
                    args.push_back(parseExpression());
                } while (match(TokenType::Comma));
            }
            consume(TokenType::RParen, "Expected ')' after arguments.");
            allowStructInit_ = savedAllow;
            auto call = std::make_unique<CallExpr>();
            call->location = lparen.location;
            call->callee = std::move(expr);
            call->args = std::move(args);
            expr = std::move(call);
        } else if (check(TokenType::LBracket) && peek().location.line == previous().location.line) {
            Token lbracket = advance();
            bool savedAllow = allowStructInit_;
            allowStructInit_ = true;
            auto index = parseExpression();
            consume(TokenType::RBracket, "Expected ']' after index expression.");
            allowStructInit_ = savedAllow;
            auto idx = std::make_unique<IndexExpr>();
            idx->location = lbracket.location;
            idx->target = std::move(expr);
            idx->index = std::move(index);
            expr = std::move(idx);
        } else if (match(TokenType::Dot)) {
            Token dotTok = previous();
            if (match(TokenType::IntLiteral)) {
                // Tuple index access: t.0, t.1
                const Token& numTok = previous();
                auto keyLit = std::make_unique<LiteralExpr>();
                keyLit->location = numTok.location;
                keyLit->kind = LiteralKind::Int;
                keyLit->intValue = numTok.intValue;

                auto idx = std::make_unique<IndexExpr>();
                idx->location = dotTok.location;
                idx->target = std::move(expr);
                idx->index = std::move(keyLit);
                idx->isTupleIndex = true;
                idx->tupleIndex = static_cast<std::size_t>(numTok.intValue >= 0 ? numTok.intValue : 0);
                expr = std::move(idx);
            } else {
                auto isMemberKeyword = [](TokenType t) {
                    return t == TokenType::Match || t == TokenType::Yield ||
                           t == TokenType::Async || t == TokenType::Await ||
                           t == TokenType::Struct || t == TokenType::Enum ||
                           t == TokenType::Interface;
                };
                Token fieldTok;
                if (check(TokenType::Identifier) || isMemberKeyword(peek().type)) {
                    fieldTok = advance();
                } else {
                    fieldTok = consume(TokenType::Identifier, "Expected property name after '.'.");
                }
                // Module-qualified struct literal: mod.Point { x: 1, y: 2 }
                if (auto* modIdent = dynamic_cast<IdentifierExpr*>(expr.get());
                    modIdent && isStructInitAhead()) {
                    advance(); // '{'
                    auto sinit = std::make_unique<StructInitExpr>();
                    sinit->location = fieldTok.location;
                    sinit->moduleQualifier = modIdent->name;
                    sinit->typeName = fieldTok.lexeme;
                    if (!check(TokenType::RBrace)) {
                        do {
                            if (check(TokenType::RBrace)) break;
                            const Token& fnTok = consume(TokenType::Identifier, "Expected field name in struct literal.");
                            consume(TokenType::Colon, "Expected ':' after field name in struct literal.");
                            auto val = parseExpression();
                            sinit->fields.push_back(StructFieldInit{fnTok.lexeme, fnTok.location, std::move(val)});
                        } while (match(TokenType::Comma));
                    }
                    consume(TokenType::RBrace, "Expected '}' after struct literal.");
                    expr = std::move(sinit);
                    continue;
                }

                auto keyLit = std::make_unique<LiteralExpr>();
                keyLit->location = fieldTok.location;
                keyLit->kind = LiteralKind::String;
                keyLit->stringValue = fieldTok.lexeme;

                auto idx = std::make_unique<IndexExpr>();
                idx->location = dotTok.location;
                idx->target = std::move(expr);
                idx->index = std::move(keyLit);
                idx->isDotAccess = true;
                idx->memberName = fieldTok.lexeme;
                expr = std::move(idx);
            }
        } else if (match(TokenType::QuestionDot)) {
            Token qTok = previous();
            auto oc = std::make_unique<OptionalChainExpr>();
            oc->location = qTok.location;
            oc->target = std::move(expr);
            if (match(TokenType::LBracket)) {
                oc->isIndex = true;
                oc->index = parseExpression();
                consume(TokenType::RBracket, "Expected ']' after optional index expression.");
            } else if (match(TokenType::LParen)) {
                oc->isCall = true;
                if (!check(TokenType::RParen)) {
                    do {
                        oc->args.push_back(parseExpression());
                    } while (match(TokenType::Comma));
                }
                consume(TokenType::RParen, "Expected ')' after optional call arguments.");
            } else {
                auto isMemberKeyword = [](TokenType t) {
                    return t == TokenType::Match || t == TokenType::Yield ||
                           t == TokenType::Async || t == TokenType::Await ||
                           t == TokenType::Struct || t == TokenType::Enum ||
                           t == TokenType::Interface;
                };
                Token fieldTok;
                if (check(TokenType::Identifier) || isMemberKeyword(peek().type)) {
                    fieldTok = advance();
                } else {
                    fieldTok = consume(TokenType::Identifier, "Expected property name after '?.'.");
                }
                oc->memberName = fieldTok.lexeme;
            }
            expr = std::move(oc);
        } else if (check(TokenType::Identifier) && peek().lexeme == "as" &&
                   peek().location.line == previous().location.line) {
            Token asTok = advance();
            auto cast = std::make_unique<CastExpr>();
            cast->location = asTok.location;
            cast->target = std::move(expr);
            cast->typeAnnot = parseTypeAnnotation();
            expr = std::move(cast);
        } else {
            break;
        }
    }

    return expr;
}

std::unique_ptr<Expr> Parser::parsePrimary() {
    if (match(TokenType::Match)) {
        return parseMatchExpression();
    }
    if (match(TokenType::IntLiteral)) {
        if (previous().isInt64MinMagnitude) {
            throw errorAt(previous(), "Integer literal out of 64-bit range: '" + previous().lexeme + "'.");
        }
        auto lit = std::make_unique<LiteralExpr>();
        lit->location = previous().location;
        lit->kind = LiteralKind::Int;
        lit->intValue = previous().intValue;
        return lit;
    }
    if (match(TokenType::FloatLiteral)) {
        auto lit = std::make_unique<LiteralExpr>();
        lit->location = previous().location;
        lit->kind = LiteralKind::Float;
        lit->floatValue = previous().floatValue;
        return lit;
    }
    if (match(TokenType::StringLiteral)) {
        auto lit = std::make_unique<LiteralExpr>();
        lit->location = previous().location;
        lit->kind = LiteralKind::String;
        lit->stringValue = previous().stringValue;
        return lit;
    }
    if (match(TokenType::True)) {
        auto lit = std::make_unique<LiteralExpr>();
        lit->location = previous().location;
        lit->kind = LiteralKind::Bool;
        lit->boolValue = true;
        return lit;
    }
    if (match(TokenType::False)) {
        auto lit = std::make_unique<LiteralExpr>();
        lit->location = previous().location;
        lit->kind = LiteralKind::Bool;
        lit->boolValue = false;
        return lit;
    }
    if (match(TokenType::Null)) {
        auto lit = std::make_unique<LiteralExpr>();
        lit->location = previous().location;
        lit->kind = LiteralKind::Null;
        return lit;
    }
    if (match(TokenType::Identifier)) {
        const Token& idTok = previous();
        if (isStructInitAhead()) {
            advance(); // '{'
            auto sinit = std::make_unique<StructInitExpr>();
            sinit->location = idTok.location;
            sinit->typeName = idTok.lexeme;
            bool savedAllow = allowStructInit_;
            allowStructInit_ = true;
            if (!check(TokenType::RBrace)) {
                do {
                    if (check(TokenType::RBrace)) break;
                    const Token& fnTok = consume(TokenType::Identifier, "Expected field name in struct literal.");
                    consume(TokenType::Colon, "Expected ':' after field name in struct literal.");
                    auto val = parseExpression();
                    sinit->fields.push_back(StructFieldInit{fnTok.lexeme, fnTok.location, std::move(val)});
                } while (match(TokenType::Comma));
            }
            allowStructInit_ = savedAllow;
            consume(TokenType::RBrace, "Expected '}' after struct literal.");
            return sinit;
        }
        auto ident = std::make_unique<IdentifierExpr>();
        ident->location = idTok.location;
        ident->name = idTok.lexeme;
        return ident;
    }
    if (match(TokenType::LParen)) {
        SourceLocation loc = previous().location;
        bool savedAllow = allowStructInit_;
        allowStructInit_ = true;

        if (match(TokenType::RParen)) {
            allowStructInit_ = savedAllow;
            auto tup = std::make_unique<TupleExpr>();
            tup->location = loc;
            return tup;
        }
        auto first = parseExpression();
        if (match(TokenType::Comma)) {
            auto tup = std::make_unique<TupleExpr>();
            tup->location = loc;
            tup->elements.push_back(std::move(first));
            if (!check(TokenType::RParen)) {
                do {
                    if (check(TokenType::RParen)) break;
                    tup->elements.push_back(parseExpression());
                } while (match(TokenType::Comma));
            }
            consume(TokenType::RParen, "Expected ')' after tuple elements.");
            allowStructInit_ = savedAllow;
            return tup;
        }
        consume(TokenType::RParen, "Expected ')' after expression.");
        allowStructInit_ = savedAllow;
        auto group = std::make_unique<GroupingExpr>();
        group->location = loc;
        group->expression = std::move(first);
        return group;
    }
    if (match(TokenType::LBracket)) {
        SourceLocation loc = previous().location;
        bool savedAllow = allowStructInit_;
        allowStructInit_ = true;
        std::vector<std::unique_ptr<Expr>> elements;
        if (!check(TokenType::RBracket)) {
            do {
                if (check(TokenType::RBracket)) {
                    break;
                }
                elements.push_back(parseExpression());
            } while (match(TokenType::Comma));
        }
        consume(TokenType::RBracket, "Expected ']' after array elements.");
        allowStructInit_ = savedAllow;
        auto arr = std::make_unique<ArrayExpr>();
        arr->location = loc;
        arr->elements = std::move(elements);
        return arr;
    }
    if (match(TokenType::LBrace)) {
        SourceLocation loc = previous().location;
        bool savedAllow = allowStructInit_;
        allowStructInit_ = true;
        std::vector<DictEntry> entries;
        if (!check(TokenType::RBrace)) {
            do {
                if (check(TokenType::RBrace)) {
                    break;
                }
                std::unique_ptr<Expr> key;
                if (check(TokenType::Identifier) && checkNext(TokenType::Colon)) {
                    const Token& keyTok = advance();
                    auto lit = std::make_unique<LiteralExpr>();
                    lit->location = keyTok.location;
                    lit->kind = LiteralKind::String;
                    lit->stringValue = keyTok.lexeme;
                    key = std::move(lit);
                } else {
                    key = parseExpression();
                }
                consume(TokenType::Colon, "Expected ':' between dictionary key and value.");
                auto value = parseExpression();
                entries.push_back(DictEntry{std::move(key), std::move(value)});
            } while (match(TokenType::Comma));
        }
        consume(TokenType::RBrace, "Expected '}' after dictionary entries.");
        allowStructInit_ = savedAllow;
        auto dict = std::make_unique<DictExpr>();
        dict->location = loc;
        dict->entries = std::move(entries);
        return dict;
    }
    if (match(TokenType::Async)) {
        SourceLocation loc = previous().location;
        consume(TokenType::Fn, "Expected 'fn' after 'async'.");
        consume(TokenType::LParen, "Expected '(' after 'async fn'.");
        bool isVariadic = false;
        std::size_t minArity = 0;
        auto paramDecls = parseParamList(isVariadic, minArity);
        consume(TokenType::RParen, "Expected ')' after anonymous async function parameters.");
        std::unique_ptr<TypeAnnotation> retAnnot;
        if (match(TokenType::Arrow)) {
            retAnnot = parseTypeAnnotation();
        }
        if (!check(TokenType::LBrace)) {
            throw errorAt(peek(), "Expected '{' before anonymous async function body.");
        }
        auto body = parseBlock();
        auto fn = std::make_unique<FnExpr>();
        fn->location = loc;
        fn->isAsync = true;
        fn->isVariadic = isVariadic;
        fn->minArity = minArity;
        fn->params.reserve(paramDecls.size());
        for (const auto& p : paramDecls) fn->params.push_back(p.name);
        fn->paramDecls = std::move(paramDecls);
        fn->returnTypeAnnot = std::move(retAnnot);
        fn->body = std::move(body);
        return fn;
    }
    if (match(TokenType::Fn)) {
        SourceLocation loc = previous().location;
        consume(TokenType::LParen, "Expected '(' or function name after 'fn'.");
        bool isVariadic = false;
        std::size_t minArity = 0;
        auto paramDecls = parseParamList(isVariadic, minArity);
        consume(TokenType::RParen, "Expected ')' after anonymous function parameters.");
        std::unique_ptr<TypeAnnotation> retAnnot;
        if (match(TokenType::Arrow)) {
            retAnnot = parseTypeAnnotation();
        }
        if (!check(TokenType::LBrace)) {
            throw errorAt(peek(), "Expected '{' before anonymous function body.");
        }
        auto body = parseBlock();
        auto fn = std::make_unique<FnExpr>();
        fn->location = loc;
        fn->isVariadic = isVariadic;
        fn->minArity = minArity;
        fn->params.reserve(paramDecls.size());
        for (const auto& p : paramDecls) fn->params.push_back(p.name);
        fn->paramDecls = std::move(paramDecls);
        fn->returnTypeAnnot = std::move(retAnnot);
        fn->body = std::move(body);
        return fn;
    }

    throw errorAt(peek(), "Expected an expression.");
}

} // namespace muz
