#include "test_harness.hpp"
#include "muz/lexer.hpp"
#include "muz/parser.hpp"

void registerParserTests() {}

namespace {

MUZ_TEST(parser_precedence_and_control_flow) {
    muz::DiagnosticEngine diag;
    std::string src = R"(
let x = 1 + 2 * 3 - 4 / 2
if x > 3 && !false {
    say(x)
} else if x == 3 {
    say("three")
} else {
    say("other")
}
)";
    muz::Lexer lexer(src, "flow.muz", diag);
    auto tokens = lexer.tokenize();
    muz::Parser parser(std::move(tokens), diag);
    muz::Program prog = parser.parse();

    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT_EQ(prog.statements.size(), 2u);
    std::string dump = prog.dump();
    MUZ_ASSERT_CONTAINS(dump, "VarDecl(x)");
    MUZ_ASSERT_CONTAINS(dump, "If");
    MUZ_ASSERT_CONTAINS(dump, "Else");
}

MUZ_TEST(parser_functions_loops_and_arrays) {
    muz::DiagnosticEngine diag;
    std::string src = R"(
fn sum(arr) {
    let total = 0
    for item in arr {
        total += item
    }
    return total
}
for (let i = 0; i < 3; i += 1) {
    say(i)
}
)";
    muz::Lexer lexer(src, "fn.muz", diag);
    auto tokens = lexer.tokenize();
    muz::Parser parser(std::move(tokens), diag);
    muz::Program prog = parser.parse();

    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT_EQ(prog.statements.size(), 2u);
    std::string dump = prog.dump();
    MUZ_ASSERT_CONTAINS(dump, "FnDecl(sum(arr))");
    MUZ_ASSERT_CONTAINS(dump, "ForIn(item)");
    MUZ_ASSERT_CONTAINS(dump, "For");
}

MUZ_TEST(parser_error_recovery_reports_multiple_errors) {
    muz::DiagnosticEngine diag;
    std::string src = R"(
let a =
let b = 42
fn broken(x {
    return x
}
let c = + 5
)";
    muz::Lexer lexer(src, "recover.muz", diag);
    auto tokens = lexer.tokenize();
    muz::Parser parser(std::move(tokens), diag);
    muz::Program prog = parser.parse();

    MUZ_ASSERT(diag.hasErrors());
    MUZ_ASSERT(diag.count() >= 3u);
    // 'let b = 42' should still parse cleanly between errors
    bool foundB = false;
    for (const auto& stmt : prog.statements) {
        if (stmt && stmt->dump().find("VarDecl(b)") != std::string::npos) {
            foundB = true;
        }
    }
    MUZ_ASSERT(foundB);
}

MUZ_TEST(parser_closures_dicts_dot_and_exceptions) {
    muz::DiagnosticEngine diag;
    std::string src = R"(
let empty = {}
let person = { name: "Muiz", "score": 10, inc: fn(x) { return x + 1 } }
person.name = "Amina"
person.score += 5
let val = fn(n) { return n * 2 }(7)
try {
    throw { code: 404 }
} catch (err) {
    say(err.code)
}
try {
    let inner = 1
} catch {
    say("fallback")
}
)";
    muz::Lexer lexer(src, "phase3_parse.muz", diag);
    auto tokens = lexer.tokenize();
    muz::Parser parser(std::move(tokens), diag);
    muz::Program prog = parser.parse();

    MUZ_ASSERT(!diag.hasErrors());
    std::string dump = prog.dump();
    MUZ_ASSERT_CONTAINS(dump, "Dict");
    MUZ_ASSERT_CONTAINS(dump, "FnExpr");
    MUZ_ASSERT_CONTAINS(dump, "IndexAssign");
    MUZ_ASSERT_CONTAINS(dump, "Try");
    MUZ_ASSERT_CONTAINS(dump, "Throw");
}

MUZ_TEST(parser_recursion_limit_blocks_parens_unary_elseif_and_assign) {
    auto expectDepthError = [](const std::string& src) {
        muz::DiagnosticEngine diag;
        muz::Lexer lexer(src, "deep_parse.muz", diag);
        auto tokens = lexer.tokenize();
        muz::Parser parser(std::move(tokens), diag);
        (void)parser.parse();

        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT_EQ(diag.count(), 1u);
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Maximum parser nesting depth exceeded");
    };

    // Deep blocks: {{{...}}}
    expectDepthError(std::string(200, '{') + std::string(200, '}'));
    // Deep parentheses: (((...1...)))
    expectDepthError(std::string(200, '(') + "1" + std::string(200, ')'));
    // Deep unary chain: -----1
    expectDepthError(std::string(200, '-') + "1");
    // Deep else-if chain
    {
        std::string src = "if true { let x = 1 }";
        for (int i = 0; i < 200; ++i) {
            src += " else if true { let x = 1 }";
        }
        expectDepthError(src);
    }
    // Deep chained assignment: a = a = ... = 1
    {
        std::string src;
        for (int i = 0; i < 200; ++i) {
            src += "a = ";
        }
        src += "1";
        expectDepthError(src);
    }
}

MUZ_TEST(parser_int64_min_literal_folding_and_unnegated_rejection) {
    // Negated -9223372036854775808 folds directly to INT64_MIN
    {
        muz::DiagnosticEngine diag;
        muz::Lexer lexer("let m = -9223372036854775808", "min_ok.muz", diag);
        auto tokens = lexer.tokenize();
        muz::Parser parser(std::move(tokens), diag);
        muz::Program prog = parser.parse();

        MUZ_ASSERT(!diag.hasErrors());
        MUZ_ASSERT_EQ(prog.statements.size(), 1u);
        MUZ_ASSERT_CONTAINS(prog.dump(), "-9223372036854775808");
    }

    // Bare 9223372036854775808 must be rejected
    {
        muz::DiagnosticEngine diag;
        muz::Lexer lexer("let m = 9223372036854775808", "min_bare.muz", diag);
        auto tokens = lexer.tokenize();
        muz::Parser parser(std::move(tokens), diag);
        (void)parser.parse();

        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "out of 64-bit range");
    }

    // Parenthesized -(9223372036854775808) must also be rejected
    {
        muz::DiagnosticEngine diag;
        muz::Lexer lexer("let m = -(9223372036854775808)", "min_paren.muz", diag);
        auto tokens = lexer.tokenize();
        muz::Parser parser(std::move(tokens), diag);
        (void)parser.parse();

        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "out of 64-bit range");
    }
}

MUZ_TEST(ast_dump_recursion_protection_and_custom_limits) {
    // 1. Default constant matches specification
    MUZ_ASSERT_EQ(muz::kDefaultMaxAstDumpDepth, 256u);

    // 2. Normal AST output remains completely unchanged and untruncated
    {
        muz::DiagnosticEngine diag;
        muz::Lexer lexer("let x = 1 + 2\nsay(x)\n", "normal_dump.muz", diag);
        auto tokens = lexer.tokenize();
        muz::Parser parser(std::move(tokens), diag);
        muz::Program prog = parser.parse();
        MUZ_ASSERT(!diag.hasErrors());

        std::string out = prog.dump();
        std::string expected =
            "Program\n"
            "  VarDecl(x)\n"
            "    Binary(+)\n"
            "      Literal(1)\n"
            "      Literal(2)\n"
            "  ExprStmt\n"
            "    Call\n"
            "      Identifier(say)\n"
            "      Identifier(x)\n";
        MUZ_ASSERT_EQ(out, expected);
        MUZ_ASSERT(out.find("truncated") == std::string::npos);

        // Custom limit 0 truncates immediately without emitting child nodes
        std::string zeroDump = prog.dump(0);
        MUZ_ASSERT_EQ(zeroDump,
            std::string("Program\n  ... (AST truncated: maximum dump depth 0 exceeded)\n"));

        // Custom limit 3 keeps Program -> VarDecl -> Binary and truncates deeper operands
        std::string limitedDump = prog.dump(3);
        MUZ_ASSERT_CONTAINS(limitedDump, "VarDecl(x)");
        MUZ_ASSERT_CONTAINS(limitedDump, "Binary(+)");
        MUZ_ASSERT_CONTAINS(limitedDump, "... (AST truncated: maximum dump depth 3 exceeded)");
        MUZ_ASSERT(limitedDump.find("Literal(1)") == std::string::npos);
        MUZ_ASSERT(limitedDump.find("Identifier(say)") == std::string::npos);
    }

    // 3. Deeply nested expression AST (depth 600 > 256) safely truncates under default limit
    {
        auto expr = std::unique_ptr<muz::Expr>(std::make_unique<muz::LiteralExpr>());
        static_cast<muz::LiteralExpr*>(expr.get())->kind = muz::LiteralKind::Int;
        static_cast<muz::LiteralExpr*>(expr.get())->intValue = 42;
        for (int i = 0; i < 600; ++i) {
            auto group = std::make_unique<muz::GroupingExpr>();
            group->expression = std::move(expr);
            expr = std::move(group);
        }
        auto decl = std::make_unique<muz::VarDeclStmt>();
        decl->name = "deep";
        decl->initializer = std::move(expr);
        muz::Program prog;
        prog.statements.push_back(std::move(decl));

        std::string dumped = prog.dump();
        MUZ_ASSERT_CONTAINS(dumped, "VarDecl(deep)");
        MUZ_ASSERT_CONTAINS(dumped, "... (AST truncated: maximum dump depth 256 exceeded)");
        MUZ_ASSERT(dumped.find("Literal(42)") == std::string::npos);

        // Custom limit 10 truncates at depth 10
        std::string custom = prog.dump(10);
        MUZ_ASSERT_CONTAINS(custom, "... (AST truncated: maximum dump depth 10 exceeded)");
        MUZ_ASSERT(custom.find("Literal(42)") == std::string::npos);

        // Higher custom limit (650) displays the entire 600-deep tree untruncated
        std::string full = prog.dump(650);
        MUZ_ASSERT(full.find("truncated") == std::string::npos);
        MUZ_ASSERT_CONTAINS(full, "Literal(42)");
    }

    // 4. Deeply nested BlockStmt / ArrayExpr / DictExpr AST safely truncates
    {
        auto block = std::make_unique<muz::BlockStmt>();
        auto leaf = std::make_unique<muz::BreakStmt>();
        block->statements.push_back(std::move(leaf));
        for (int i = 0; i < 400; ++i) {
            auto outer = std::make_unique<muz::BlockStmt>();
            outer->statements.push_back(std::move(block));
            block = std::move(outer);
        }
        std::string dumped = block->dump();
        MUZ_ASSERT_CONTAINS(dumped, "... (AST truncated: maximum dump depth 256 exceeded)");
        MUZ_ASSERT(dumped.find("Break") == std::string::npos);

        // Wide container right at depth boundary emits a single truncation indicator
        auto arr = std::make_unique<muz::ArrayExpr>();
        for (int i = 0; i < 5; ++i) {
            auto lit = std::make_unique<muz::LiteralExpr>();
            lit->kind = muz::LiteralKind::Int;
            lit->intValue = i;
            arr->elements.push_back(std::move(lit));
        }
        std::string arrDump = arr->dump(0, 1);
        MUZ_ASSERT_EQ(arrDump,
            std::string("Array[5]\n  ... (AST truncated: maximum dump depth 1 exceeded)\n"));

        auto dict = std::make_unique<muz::DictExpr>();
        for (int i = 0; i < 3; ++i) {
            auto k = std::make_unique<muz::LiteralExpr>();
            k->kind = muz::LiteralKind::Int;
            k->intValue = i;
            auto v = std::make_unique<muz::LiteralExpr>();
            v->kind = muz::LiteralKind::Int;
            v->intValue = i * 10;
            dict->entries.push_back({std::move(k), std::move(v)});
        }
        std::string dictDump = dict->dump(0, 1);
        MUZ_ASSERT_EQ(dictDump,
            std::string("Dict[3]\n  ... (AST truncated: maximum dump depth 1 exceeded)\n"));

        // Negative indent does not underflow or crash
        auto safeLit = std::make_unique<muz::LiteralExpr>();
        safeLit->kind = muz::LiteralKind::Int;
        safeLit->intValue = 7;
        MUZ_ASSERT_EQ(safeLit->dump(-5, 4), std::string("Literal(7)\n"));
    }

    // 5. Direct call to a leaf node at depth == maxDepth truncates cleanly
    {
        auto lit = std::make_unique<muz::LiteralExpr>();
        lit->kind = muz::LiteralKind::Int;
        lit->intValue = 9;
        MUZ_ASSERT_EQ(lit->dump(2, 2),
            std::string("    ... (AST truncated: maximum dump depth 2 exceeded)\n"));
    }
}

} // namespace


