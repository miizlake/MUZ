#include "test_harness.hpp"
#include "muz/compiler.hpp"
#include "muz/engine.hpp"
#include "muz/lexer.hpp"
#include "muz/parser.hpp"
#include "muz/semantic.hpp"

void registerSemanticTests() {}

namespace {

MUZ_TEST(semantic_undefined_variable_and_const_reassign) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::string src = R"(
const MAX = 100
MAX = 200
say(total)
)";
    auto res = engine.check(src, "sem.muz", diag);
    MUZ_ASSERT(!res.ok);
    MUZ_ASSERT_EQ(diag.count(), 2u);
    MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Cannot reassign constant 'MAX'");
    MUZ_ASSERT_CONTAINS(diag.diagnostics()[1].format(), "Undefined variable 'total'");
}

MUZ_TEST(semantic_arity_and_control_flow_checks) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::string src = R"(
fn add(a, b) {
    return a + b
}
add(1)
return 5
break
continue
)";
    auto res = engine.check(src, "ctrl.muz", diag);
    MUZ_ASSERT(!res.ok);
    MUZ_ASSERT_EQ(diag.count(), 4u);
    MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "expects 2 argument(s), got 1");
    MUZ_ASSERT_CONTAINS(diag.diagnostics()[1].format(), "'return' outside of a function");
    MUZ_ASSERT_CONTAINS(diag.diagnostics()[2].format(), "'break' outside of a loop");
    MUZ_ASSERT_CONTAINS(diag.diagnostics()[3].format(), "'continue' outside of a loop");
}

MUZ_TEST(semantic_forward_function_and_block_scoping) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::string src = R"(
say(double(5))
fn double(n) {
    let x = n * 2
    if true {
        let x = 99
        return x
    }
    return x
}
)";
    auto res = engine.check(src, "scope.muz", diag);
    MUZ_ASSERT(res.ok);
    MUZ_ASSERT(!diag.hasErrors());
}

MUZ_TEST(semantic_closures_upvalue_capture_and_const_protection) {
    muz::MuzEngine engine;

    // 1. Nested fn declaration & anonymous fn capturing outer locals analyze cleanly
    {
        muz::DiagnosticEngine diag;
        std::string src = R"(
fn outer(base) {
    let secret = 42
    fn inner(delta) {
        return secret + base + delta
    }
    let lambda = fn(x) { return inner(x) }
    return lambda(1)
}
)";
        auto res = engine.check(src, "capture_ok.muz", diag);
        MUZ_ASSERT(res.ok);
        MUZ_ASSERT(!diag.hasErrors());
    }

    // 2. Reassigning a captured const across nested closures is still rejected
    {
        muz::DiagnosticEngine diag;
        std::string src = R"(
fn outer() {
    const LIMIT = 10
    return fn() {
        LIMIT = 20
        return LIMIT
    }
}
)";
        auto res = engine.check(src, "capture_const.muz", diag);
        MUZ_ASSERT(!res.ok);
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Cannot reassign constant 'LIMIT'");
    }

    // 3. Loop/return context is per-function and catch variable is scoped to catch block
    {
        muz::DiagnosticEngine diag;
        std::string src = R"(
while true {
    let bad = fn() {
        break
    }
    break
}
try {
    throw "boom"
} catch err {
    say(err)
}
say(err)
)";
        auto res = engine.check(src, "closure_scope.muz", diag);
        MUZ_ASSERT(!res.ok);
        MUZ_ASSERT_EQ(diag.count(), 2u);
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "'break' outside of a loop");
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[1].format(), "Undefined variable 'err'");
    }
}

MUZ_TEST(semantic_and_compiler_guard_unresolved_fn_bindings) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::string src = R"(
fn dup() { return 1 }
fn dup() { return 2 }
fn say() { return 3 }
say(42)
)";
    auto res = engine.check(src, "dup.muz", diag);
    MUZ_ASSERT(!res.ok);
    // Exactly one error for 'dup' redeclaration and one for 'say' redefinition (no double-report)
    MUZ_ASSERT_EQ(diag.count(), 2u);
    MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Redeclaration of symbol 'dup'");
    MUZ_ASSERT_CONTAINS(diag.diagnostics()[1].format(), "Cannot redefine built-in function 'say'");

    // Invoking BytecodeCompiler directly after failed SemanticAnalyzer must not overwrite slot 0 (<script>)
    muz::DiagnosticEngine directDiag;
    muz::Lexer lexer(src, "dup.muz", directDiag);
    muz::Parser parser(lexer.tokenize(), directDiag);
    muz::Program prog = parser.parse();
    muz::SemanticAnalyzer semantic(directDiag);
    semantic.analyze(prog);

    muz::BytecodeCompiler compiler(directDiag);
    muz::BytecodeProgram bytecode = compiler.compile(prog);
    MUZ_ASSERT(!bytecode.functions.empty());
    MUZ_ASSERT_EQ(bytecode.functions[0].name, std::string("<script>"));
    MUZ_ASSERT(directDiag.count() > 2u);
}

MUZ_TEST(semantic_and_compiler_recursion_limits) {
    // Build a depth-30 nested unary/grouping AST that fits safely under the parser default (128)
    std::string src = "let x = " + std::string(30, '(') + "1" + std::string(30, ')');

    // Semantic analyzer limit
    {
        muz::DiagnosticEngine diag;
        muz::Lexer lexer(src, "sem_depth.muz", diag);
        auto tokens = lexer.tokenize();
        muz::Parser parser(std::move(tokens), diag);
        muz::Program prog = parser.parse();
        MUZ_ASSERT(!diag.hasErrors());

        muz::SemanticAnalyzer semantic(diag);
        semantic.setMaxRecursionDepth(16);
        MUZ_ASSERT_EQ(semantic.maxRecursionDepth(), 16u);
        semantic.analyze(prog);
        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(),
                            "Maximum semantic analysis nesting depth exceeded");
    }

    // Bytecode compiler limit
    {
        muz::DiagnosticEngine diag;
        muz::Lexer lexer(src, "comp_depth.muz", diag);
        auto tokens = lexer.tokenize();
        muz::Parser parser(std::move(tokens), diag);
        muz::Program prog = parser.parse();
        MUZ_ASSERT(!diag.hasErrors());

        muz::SemanticAnalyzer semantic(diag);
        semantic.analyze(prog);
        MUZ_ASSERT(!diag.hasErrors());

        muz::BytecodeCompiler compiler(diag);
        compiler.setMaxRecursionDepth(16);
        MUZ_ASSERT_EQ(compiler.maxRecursionDepth(), 16u);
        (void)compiler.compile(prog);
        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(),
                            "Maximum compiler nesting depth exceeded");
    }
}

} // namespace

