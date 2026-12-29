#include "test_harness.hpp"
#include "muz/engine.hpp"
#include "muz/vm.hpp"

#include <limits>
#include <new>
#include <sstream>
#include <streambuf>

void registerVmTests() {}

namespace {

MUZ_TEST(vm_executes_user_reference_example) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    std::string src = R"(
say("Hello from MUZ!")
let name = "Muiz"
let age = 18
say("Name: " + name)
say("Age: " + age)

fn add(a, b) {
    return a + b
}

let result = add(10, 20)
say(result)

if result > 20 {
    say("Result is greater than 20")
} else {
    say("Result is not greater than 20")
}
)";
    int code = engine.run(src, "example.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT_EQ(out.str(),
        std::string("Hello from MUZ!\nName: Muiz\nAge: 18\n30\nResult is greater than 20\n"));
}

MUZ_TEST(vm_recursion_loops_break_continue_and_short_circuit) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    std::string src = R"(
fn fib(n) {
    if n <= 1 {
        return n
    }
    return fib(n - 1) + fib(n - 2)
}

say(fib(8))

let sum = 0
let i = 0
while i < 10 {
    i += 1
    if i % 2 == 0 {
        continue
    }
    if i > 7 {
        break
    }
    sum += i
}
say(sum)

let calls = 0
fn bump() {
    calls += 1
    return true
}
let a = false && bump()
let b = true || bump()
say(calls)
say(a)
say(b)
)";
    int code = engine.run(src, "rec.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT_EQ(out.str(), std::string("21\n16\n0\nfalse\ntrue\n"));
}

MUZ_TEST(vm_arrays_indexing_mutation_and_for_loops) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    std::string src = R"(
let nums = [10, 20, 30]
nums[1] += 5
push(nums, 40)
say(nums)

let acc = 0
for n in nums {
    acc += n
}
say(acc)

let gridSum = 0
for (let k = 0; k < len(nums); k += 1) {
    gridSum += nums[k]
}
say(gridSum)
)";
    int code = engine.run(src, "arr.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT_EQ(out.str(), std::string("[10, 25, 30, 40]\n105\n105\n"));
}

MUZ_TEST(vm_resets_cleanly_between_programs_and_catches_runtime_errors) {
    muz::MuzEngine engine;

    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        int code = engine.run("let x = 10 / 0\nsay(x)", "div0.muz", diag, out, in);
        MUZ_ASSERT_EQ(code, 3);
        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Runtime Error: Division by zero.");
    }

    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        int code = engine.run("fn inf() { return inf() }\ninf()", "stack.muz", diag, out, in);
        MUZ_ASSERT_EQ(code, 3);
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Maximum function call depth exceeded");
    }

    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        int code = engine.run("let ok = 7 * 6\nsay(ok)", "clean.muz", diag, out, in);
        MUZ_ASSERT_EQ(code, 0);
        MUZ_ASSERT_EQ(out.str(), std::string("42\n"));
    }
}

MUZ_TEST(vm_normal_and_nested_function_calls_preserve_returns) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    std::string src = R"(
fn inc(x) {
    return x + 1
}

fn square(x) {
    let sq = x * x
    return sq
}

fn combine(a, b) {
    let left = square(inc(a))
    let right = inc(square(b))
    return left + right
}

say(inc(4))
say(combine(2, 3))
)";
    int code = engine.run(src, "nested.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT(!diag.hasErrors());
    // inc(4) = 5; combine(2, 3) = square(3) + inc(9) = 9 + 10 = 19
    MUZ_ASSERT_EQ(out.str(), std::string("5\n19\n"));
}

MUZ_TEST(vm_recursive_calls_with_base_case_and_local_isolation) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    std::string src = R"(
let globalScale = 10

fn sum_down(n) {
    let original = n
    if n <= 0 {
        return 0
    }
    n = n - 1
    let sub = sum_down(n)
    // Verify caller's 'original' and mutated 'n' are isolated from inner calls
    return original + sub + (original - n - 1)
}

fn fact(k) {
    if k <= 1 {
        return 1
    }
    return k * fact(k - 1)
}

fn scaled_add(x) {
    return x + globalScale
}

say(sum_down(5))
say(fact(6))
say(scaled_add(7))
)";
    int code = engine.run(src, "isolation.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT(!diag.hasErrors());
    // sum_down(5) = 5+4+3+2+1 = 15, fact(6) = 720, scaled_add(7) = 17
    MUZ_ASSERT_EQ(out.str(), std::string("15\n720\n17\n"));
}

MUZ_TEST(vm_unbounded_recursion_descend_hits_limit_without_crash) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    std::string src = R"(
fn descend(n) {
    return descend(n - 1)
}

let result = descend(5)
say(result)
)";
    int code = engine.run(src, "descend.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 3);
    MUZ_ASSERT(diag.hasErrors());
    MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "descend.muz:3:");
    MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Runtime Error: Maximum function call depth exceeded (limit: 256).");
    MUZ_ASSERT_EQ(out.str(), std::string(""));
}

MUZ_TEST(vm_configurable_depth_and_stack_restoration_on_single_vm) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    muz::VirtualMachine vm(diag, out, in);
    MUZ_ASSERT_EQ(vm.maxCallDepth(), 256u);
    vm.setMaxCallDepth(8);
    MUZ_ASSERT_EQ(vm.maxCallDepth(), 8u);

    // Program 1: valid recursion within depth 8
    {
        auto compiled = engine.compile(
            "fn count_down(n) {\n"
            "    if n <= 0 { return 0 }\n"
            "    return 1 + count_down(n - 1)\n"
            "}\n"
            "say(count_down(6))\n",
            "ok_depth.muz",
            diag);
        MUZ_ASSERT(compiled.ok);
        bool ok = vm.execute(compiled.bytecode);
        MUZ_ASSERT(ok);
        MUZ_ASSERT_EQ(vm.callDepth(), 0u);
        MUZ_ASSERT_EQ(vm.stackSize(), 0u);
        MUZ_ASSERT_EQ(out.str(), std::string("6\n"));
    }

    // Program 2: exceeds depth 8 -> fails cleanly and restores stack & callDepth to 0
    out.str("");
    out.clear();
    diag.clear();
    {
        auto compiled = engine.compile(
            "fn descend(n) {\n"
            "    return descend(n - 1)\n"
            "}\n"
            "let r = 10 + descend(5)\n",
            "exceed_depth.muz",
            diag);
        MUZ_ASSERT(compiled.ok);
        bool ok = vm.execute(compiled.bytecode);
        MUZ_ASSERT(!ok);
        MUZ_ASSERT_EQ(vm.callDepth(), 0u);
        MUZ_ASSERT_EQ(vm.stackSize(), 0u);
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(),
                            "Maximum function call depth exceeded (limit: 8).");
    }

    // Program 3: runtime division error with active operand stack & nested call -> unwinds cleanly
    out.str("");
    out.clear();
    diag.clear();
    {
        auto compiled = engine.compile(
            "fn bad(x) {\n"
            "    return 100 / x\n"
            "}\n"
            "let v = 1 + bad(0)\n",
            "div_err.muz",
            diag);
        MUZ_ASSERT(compiled.ok);
        bool ok = vm.execute(compiled.bytecode);
        MUZ_ASSERT(!ok);
        MUZ_ASSERT_EQ(vm.callDepth(), 0u);
        MUZ_ASSERT_EQ(vm.stackSize(), 0u);
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Runtime Error: Division by zero.");
    }

    // Program 4: subsequent valid program runs cleanly on the same VM instance
    out.str("");
    out.clear();
    diag.clear();
    {
        auto compiled = engine.compile(
            "let g = 21\n"
            "fn dbl(x) { return x * 2 }\n"
            "say(dbl(g))\n",
            "recover_ok.muz",
            diag);
        MUZ_ASSERT(compiled.ok);
        bool ok = vm.execute(compiled.bytecode);
        MUZ_ASSERT(ok);
        MUZ_ASSERT(!diag.hasErrors());
        MUZ_ASSERT_EQ(vm.callDepth(), 0u);
        MUZ_ASSERT_EQ(vm.stackSize(), 0u);
        MUZ_ASSERT_EQ(out.str(), std::string("42\n"));
    }
}

MUZ_TEST(vm_integer_overflow_and_int64_min_division_are_caught_safely) {
    muz::MuzEngine engine;

    auto expectRuntimeErr = [&](const std::string& src, const std::string& expectedMsg) {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        int code = engine.run(src, "overflow.muz", diag, out, in);
        MUZ_ASSERT_EQ(code, 3);
        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), expectedMsg);
    };

    expectRuntimeErr("let x = 9223372036854775807 + 1", "Integer overflow on '+'");
    expectRuntimeErr("let minv = -9223372036854775807 - 1\nlet x = minv - 1", "Integer overflow on '-'");
    expectRuntimeErr("let x = 9223372036854775807 * 2", "Integer overflow on '*'");
    expectRuntimeErr("let minv = -9223372036854775807 - 1\nlet x = minv / -1", "Integer division overflow.");
    expectRuntimeErr("let minv = -9223372036854775807 - 1\nlet x = minv % -1", "Integer modulo overflow.");
    expectRuntimeErr("let minv = -9223372036854775807 - 1\nlet x = -minv", "Integer negation overflow.");

    // Safe extreme integer operations still succeed
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;
    int code = engine.run(
        "let minv = -9223372036854775807 - 1\n"
        "say(minv / 2)\n"
        "say(minv % 2)\n"
        "say(-9223372036854775807 + 9223372036854775807)\n",
        "safe_extremes.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT_EQ(out.str(), std::string("-4611686018427387904\n0\n0\n"));
}

MUZ_TEST(bytecode_disassembly_formats_offsets_with_leading_zeros) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    auto compiled = engine.compile("let a = 1\nlet b = 2\nsay(a + b)\n", "dis.muz", diag);
    MUZ_ASSERT(compiled.ok);

    std::string text = compiled.bytecode.disassemble();
    MUZ_ASSERT_CONTAINS(text, "\n0000  ");
    MUZ_ASSERT_CONTAINS(text, "\n0005  ");
    MUZ_ASSERT_CONTAINS(text, "\n0010  ");
    MUZ_ASSERT(text.find("\n5000  ") == std::string::npos);
    MUZ_ASSERT(text.find("\n1000  ") == std::string::npos);
}

MUZ_TEST(vm_cyclic_arrays_formatting_equality_and_dag_preservation) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    std::string src = R"(
let self = []
push(self, self)
say(self)

let withVal = [1]
push(withVal, withVal)
say(withVal)

let a = []
let b = []
push(a, b)
push(b, a)
say(a)

say(self == self)
say(a == self)

let c1 = [1]
push(c1, c1)
let c2 = [2]
push(c2, c2)
say(c1 == c2)
say(c1 == [1, [1]])

let shared = [1, 2]
let dag = [shared, shared]
say(dag)
say(contains([self], self))
)";
    int code = engine.run(src, "cycles.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT_EQ(out.str(),
        std::string("[[...]]\n"
                    "[1, [...]]\n"
                    "[[[...]]]\n"
                    "true\n"
                    "true\n"
                    "false\n"
                    "false\n"
                    "[[1, 2], [1, 2]]\n"
                    "true\n"));
}

MUZ_TEST(vm_deeply_nested_arrays_format_and_compare_without_recursion_overflow) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    std::string src = R"(
let a = [1]
let b = [1]
let c = [2]
let i = 0
while i < 600 {
    a = [a]
    b = [b]
    c = [c]
    i += 1
}
say(a == b)
say(a == c)
let s = to_str(a)
say(len(s))
)";
    int code = engine.run(src, "deep_nest.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT(!diag.hasErrors());
    // 601 '[' + '1' + 601 ']' = 1203 characters
    MUZ_ASSERT_EQ(out.str(), std::string("true\nfalse\n1203\n"));
}

MUZ_TEST(vm_gc_reclaims_cyclic_arrays_and_resets_tracked_count) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    muz::VirtualMachine vm(diag, out, in);
    MUZ_ASSERT_EQ(vm.maxMemoryBytes(), muz::VirtualMachine::kDefaultMaxMemoryBytes);
    // Tight 64 KiB budget: creating 500 cyclic arrays in a loop would exceed the limit
    // unless cyclic garbage is reclaimed during execution.
    vm.setMaxMemoryBytes(64ULL * 1024ULL);

    auto compiled = engine.compile(
        "fn make_cycle() {\n"
        "    let x = [1, 2, 3]\n"
        "    push(x, x)\n"
        "    return null\n"
        "}\n"
        "let i = 0\n"
        "while i < 500 {\n"
        "    make_cycle()\n"
        "    i += 1\n"
        "}\n"
        "let liveCycle = [42]\n"
        "push(liveCycle, liveCycle)\n"
        "say(liveCycle)\n",
        "gc_cycles.muz",
        diag);
    MUZ_ASSERT(compiled.ok);
    bool ok = vm.execute(compiled.bytecode);
    MUZ_ASSERT(ok);
    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT_EQ(out.str(), std::string("[42, [...]]\n"));
    // execute() collects unreachable cycles on exit; only liveCycle remains in globals
    MUZ_ASSERT_EQ(vm.trackedArrayCount(), 1u);

    vm.reset();
    MUZ_ASSERT_EQ(vm.trackedArrayCount(), 0u);
    MUZ_ASSERT_EQ(vm.currentMemoryBytes(), 0u);
}

MUZ_TEST(vm_enforces_configurable_memory_limits_and_recovers) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    muz::VirtualMachine vm(diag, out, in);
    vm.setMaxMemoryBytes(32ULL * 1024ULL);

    // 1. String growth exceeds memory limit cleanly
    {
        auto compiled = engine.compile(
            "fn grow() {\n"
            "    let s = \"abcdefgh\"\n"
            "    while true {\n"
            "        s = s + s\n"
            "    }\n"
            "}\n"
            "grow()\n",
            "mem_str.muz",
            diag);
        MUZ_ASSERT(compiled.ok);
        bool ok = vm.execute(compiled.bytecode);
        MUZ_ASSERT(!ok);
        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Memory allocation limit exceeded");
        MUZ_ASSERT_EQ(vm.callDepth(), 0u);
        MUZ_ASSERT_EQ(vm.stackSize(), 0u);
    }

    // 2. Push array growth exceeds memory limit cleanly
    diag.clear();
    out.str("");
    out.clear();
    {
        auto compiled = engine.compile(
            "let arr = []\n"
            "let i = 0\n"
            "while i < 5000 {\n"
            "    push(arr, i)\n"
            "    i += 1\n"
            "}\n",
            "mem_arr.muz",
            diag);
        MUZ_ASSERT(compiled.ok);
        bool ok = vm.execute(compiled.bytecode);
        MUZ_ASSERT(!ok);
        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Memory allocation limit exceeded");
        MUZ_ASSERT_EQ(vm.callDepth(), 0u);
        MUZ_ASSERT_EQ(vm.stackSize(), 0u);
    }

    // 3. Subsequent program within limit succeeds on the same VM
    diag.clear();
    out.str("");
    out.clear();
    {
        auto compiled = engine.compile(
            "let a = [1, 2, 3]\n"
            "push(a, 4)\n"
            "say(a)\n",
            "mem_recover.muz",
            diag);
        MUZ_ASSERT(compiled.ok);
        bool ok = vm.execute(compiled.bytecode);
        MUZ_ASSERT(ok);
        MUZ_ASSERT(!diag.hasErrors());
        MUZ_ASSERT_EQ(out.str(), std::string("[1, 2, 3, 4]\n"));
    }

    // 4. Setting maxMemoryBytes = 0 disables limit enforcement
    diag.clear();
    out.str("");
    out.clear();
    vm.setMaxMemoryBytes(0);
    {
        auto compiled = engine.compile(
            "let a = range(0, 2000)\n"
            "say(len(a))\n",
            "mem_unlimited.muz",
            diag);
        MUZ_ASSERT(compiled.ok);
        bool ok = vm.execute(compiled.bytecode);
        MUZ_ASSERT(ok);
        MUZ_ASSERT(!diag.hasErrors());
        MUZ_ASSERT_EQ(out.str(), std::string("2000\n"));
    }
}

MUZ_TEST(vm_closures_upvalues_loop_capture_and_gc) {
    muz::MuzEngine engine;

    // 1. Closure factories, shared upvalues, multi-level capture, nested recursion, per-iteration loop capture
    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        std::string src = R"(
fn make_counter(start) {
    let count = start
    return {
        inc: fn() {
            count += 1
            return count
        },
        dec: fn() {
            count -= 1
            return count
        },
        value: fn() {
            return count
        }
    }
}

let c1 = make_counter(10)
let c2 = make_counter(100)
say(c1.inc(), c1.inc(), c1.dec(), c1.value(), c2.value())

fn make_adder(a) {
    return fn(b) {
        return fn(c) {
            return a + b + c
        }
    }
}
say(make_adder(1)(2)(3))

// Top-level mutually recursive functions hoisted as closures
say(is_even(6), is_odd(6))
fn is_even(n) {
    if n == 0 { return true }
    return is_odd(n - 1)
}
fn is_odd(n) {
    if n == 0 { return false }
    return is_even(n - 1)
}

// Per-iteration loop variable capture & nested recursive fn
let funcs = []
for x in [10, 20, 30] {
    push(funcs, fn() { return x })
}
say(funcs[0](), funcs[1](), funcs[2]())

fn fact_wrap(k) {
    fn inner_fact(n) {
        if n <= 1 { return 1 }
        return n * inner_fact(n - 1)
    }
    return inner_fact(k)
}
say(fact_wrap(5))
say(fn(v) { return v * 3 }(7))
)";
        int code = engine.run(src, "closures.muz", diag, out, in);
        MUZ_ASSERT_EQ(code, 0);
        MUZ_ASSERT(!diag.hasErrors());
        MUZ_ASSERT_EQ(out.str(),
            std::string("11 12 11 11 100\n"
                        "6\n"
                        "true false\n"
                        "10 20 30\n"
                        "120\n"
                        "21\n"));
    }

    // 2. Cyclic closure + dict + array GC reclamation under tight memory budget
    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        muz::VirtualMachine vm(diag, out, in);
        vm.setMaxMemoryBytes(64ULL * 1024ULL);

        auto compiled = engine.compile(
            "fn spawn_cycle() {\n"
            "    let obj = { arr: [] }\n"
            "    let f = fn() { return obj }\n"
            "    obj.fn_ref = f\n"
            "    push(obj.arr, f)\n"
            "    return null\n"
            "}\n"
            "for i in range(0, 300) {\n"
            "    spawn_cycle()\n"
            "}\n"
            "say(\"ok\")\n",
            "closure_cycle_gc.muz",
            diag);
        MUZ_ASSERT(compiled.ok);
        bool ok = vm.execute(compiled.bytecode);
        MUZ_ASSERT(ok);
        MUZ_ASSERT(!diag.hasErrors());
        MUZ_ASSERT_EQ(out.str(), std::string("ok\n"));
        vm.reset();
        MUZ_ASSERT_EQ(vm.trackedArrayCount(), 0u);
        MUZ_ASSERT_EQ(vm.trackedDictCount(), 0u);
        MUZ_ASSERT_EQ(vm.trackedClosureCount(), 0u);
    }
}

MUZ_TEST(vm_dictionaries_objects_dot_access_and_cycles) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    std::string src = R"(
let empty = {}
say(empty, type(empty), len(empty))

let user = { name: "Muiz", age: 18, 1: "one", true: "yes" }
say(user.name, user["age"], user[1], user[1.0], user[true])
user.age += 2
user.city = "Kano"
say(user.age, user.city)

// Order-independent equality & insertion-order iteration
let d1 = { a: 1, b: 2 }
let d2 = { b: 2, a: 1 }
say(d1 == d2, d1 == { a: 1, b: 3 })

let iterKeys = []
for k in user {
    push(iterKeys, k)
}
say(iterKeys)

// Cyclic dictionary formatting and equality
let c1 = { id: 1 }
c1.self = c1
let c2 = { id: 1 }
c2.self = c2
say(c1)
say(c1 == c2)
)";
    int code = engine.run(src, "dicts.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT_EQ(out.str(),
        std::string("{} dict 0\n"
                    "Muiz 18 one one yes\n"
                    "20 Kano\n"
                    "true false\n"
                    "[\"name\", \"age\", 1, true, \"city\"]\n"
                    "{\"id\": 1, \"self\": {...}}\n"
                    "true\n"));
}

MUZ_TEST(vm_exceptions_try_catch_throw_and_safety_limits) {
    muz::MuzEngine engine;

    // 1. User throw, catch forms, unwinding across functions, runtime error catching, loop break/continue/return in try
    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        std::string src = R"(
fn boom(flag) {
    if flag {
        throw { code: 500, msg: "fail" }
    }
    return 42
}

try {
    say(boom(false))
    boom(true)
    say("unreachable")
} catch err {
    say(err.code, err.msg)
}

try {
    let x = 10 / 0
} catch (e) {
    say(contains(e, "Division by zero"))
}

try {
    let d = { a: 1 }
    say(d["missing"])
} catch {
    say("caught without binding")
}

// Nested try/catch and loop control inside try
let hits = 0
for i in range(0, 5) {
    try {
        if i == 1 { continue }
        if i == 3 { break }
        hits += 1
    } catch e {
        say("should not run")
    }
}
// Uncaught after loop verifies tryHandlers_ were cleanly popped on break/continue
try {
    assert(hits == 2, "expected 2 hits")
    say("handlers clean")
} catch err {
    say("unexpected:", err)
}

fn return_inside_try() {
    try {
        return 99
    } catch e {
        return -1
    }
}
say(return_inside_try())
try {
    throw "after return_inside_try"
} catch msg {
    say(msg)
}
)";
        int code = engine.run(src, "exceptions.muz", diag, out, in);
        MUZ_ASSERT_EQ(code, 0);
        MUZ_ASSERT(!diag.hasErrors());
        MUZ_ASSERT_EQ(out.str(),
            std::string("42\n"
                        "500 fail\n"
                        "true\n"
                        "caught without binding\n"
                        "handlers clean\n"
                        "99\n"
                        "after return_inside_try\n"));
    }

    // 2. Uncaught throw reports diagnostic and returns exit code 3
    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        int code = engine.run("throw \"fatal user error\"", "uncaught.muz", diag, out, in);
        MUZ_ASSERT_EQ(code, 3);
        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Uncaught exception: fatal user error");
    }

    // 3. Safety limits (max-steps, max-call-depth, max-memory) cannot be bypassed by try/catch
    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        int code = engine.run("try { while true {} } catch e { say(\"bypassed\") }",
                              "limit_steps.muz", diag, out, in, 200);
        MUZ_ASSERT_EQ(code, 3);
        MUZ_ASSERT(out.str().empty());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Execution limit exceeded");
    }
    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        int code = engine.run("fn rec() { return rec() }\ntry { rec() } catch e { say(\"bypassed\") }",
                              "limit_depth.muz", diag, out, in, 0, nullptr, 8);
        MUZ_ASSERT_EQ(code, 3);
        MUZ_ASSERT(out.str().empty());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Maximum function call depth exceeded");
    }
    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        int code = engine.run(
            "try { let r = range(0, 5000) } catch e { say(\"bypassed\") }",
            "limit_mem.muz", diag, out, in, 0, nullptr, 256, 8ULL * 1024ULL);
        MUZ_ASSERT_EQ(code, 3);
        MUZ_ASSERT(out.str().empty());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Memory allocation limit exceeded");
    }
}

MUZ_TEST(vm_utf8_indexing_and_iteration) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    std::string src = R"(
let s = "café🚀!"
say(len(s), s[0], s[3], s[4], s[5])
let chars = []
for ch in "こんにちは" {
    push(chars, ch)
}
say(chars, len("こんにちは"))
try {
    say(s[99])
} catch e {
    say(contains(e, "out of bounds"))
}
)";
    int code = engine.run(src, "utf8_vm.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT_EQ(out.str(),
        std::string("6 c é 🚀 !\n"
                    "[\"こ\", \"ん\", \"に\", \"ち\", \"は\"] 5\n"
                    "true\n"));
}

MUZ_TEST(vm_shared_upvalues_preserved_when_cyclic_sibling_collected) {
    muz::MuzEngine engine;

    // 1. Supplied reproduction case + shared upvalues across arrays, dictionaries, and closures
    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        std::string src = R"(
// Supplied reproduction: cyclic dict closure dies, live sibling getter retains shared array upvalue
fn make_store() {
    let items = []
    let obj = {}
    obj.add = fn(v) { push(items, v) }
    obj.get_all = fn() { return items }
    obj.self_ref = obj
    return obj
}

let s = make_store()
s.add(1)
s.add(2)
let getter = s.get_all
s = null

for i in range(0, 4200) {
    let tmp = [i]
}
say(getter())

// Shared upvalues holding a dictionary, an array, and a closure
fn make_pair() {
    let shared_arr = [10, 20]
    let shared_dict = { count: 1, tag: "live" }
    let shared_fn = fn(n) { return n * 2 }

    let dead_box = {
        touch: fn() {
            push(shared_arr, 999)
            shared_dict.count += 100
            return shared_fn(5)
        }
    }
    dead_box.self_ref = dead_box

    let live_reader = fn(x) {
        shared_dict.count += 1
        return [shared_arr, shared_dict.count, shared_dict.tag, shared_fn(x)]
    }
    return { dead: dead_box, live: live_reader }
}

let pair = make_pair()
let reader = pair.live
pair = null

for i in range(0, 4200) {
    let tmp = [i]
}
say(reader(7))
say(reader(8))
)";
        int code = engine.run(src, "shared_upvalue_gc.muz", diag, out, in);
        MUZ_ASSERT_EQ(code, 0);
        MUZ_ASSERT(!diag.hasErrors());
        MUZ_ASSERT_EQ(out.str(),
            std::string("[1, 2]\n"
                        "[[10, 20], 2, \"live\", 14]\n"
                        "[[10, 20], 3, \"live\", 16]\n"));
    }

    // 2. When all closures referencing a cycle die, GC reclaims the entire cycle cleanly
    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        muz::VirtualMachine vm(diag, out, in);
        vm.setMaxMemoryBytes(64ULL * 1024ULL);

        auto compiled = engine.compile(
            "fn spawn_shared_cycle() {\n"
            "    let bag = { items: [1, 2] }\n"
            "    let a = fn() { return bag.items }\n"
            "    let b = fn() { return len(bag.items) }\n"
            "    bag.a = a\n"
            "    bag.b = b\n"
            "    bag.self_ref = bag\n"
            "    return b\n"
            "}\n"
            "for i in range(0, 300) {\n"
            "    let f = spawn_shared_cycle()\n"
            "    if i == 299 {\n"
            "        say(f())\n"
            "    }\n"
            "}\n",
            "shared_upvalue_reclaim.muz",
            diag);
        MUZ_ASSERT(compiled.ok);
        bool ok = vm.execute(compiled.bytecode);
        MUZ_ASSERT(ok);
        MUZ_ASSERT(!diag.hasErrors());
        MUZ_ASSERT_EQ(out.str(), std::string("2\n"));
        MUZ_ASSERT_EQ(vm.trackedArrayCount(), 0u);
        MUZ_ASSERT_EQ(vm.trackedDictCount(), 0u);
        // Only the top-level global function `spawn_shared_cycle` remains in globals_
        MUZ_ASSERT_EQ(vm.trackedClosureCount(), 1u);
        vm.reset();
        MUZ_ASSERT_EQ(vm.trackedClosureCount(), 0u);
        MUZ_ASSERT_EQ(vm.currentMemoryBytes(), 0u);
    }
}

MUZ_TEST(vm_cstyle_for_loop_closure_capture_per_iteration) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    std::string src = R"(
// 1. Basic C-style for loop captures a distinct binding per iteration
let fns = []
for (let i = 0; i < 4; i += 1) {
    push(fns, fn() { return i })
}
say([fns[0](), fns[1](), fns[2](), fns[3]()])

// 2. Continue (including inside try) closes the iteration binding cleanly before increment
let contFns = []
for (let i = 0; i < 5; i += 1) {
    push(contFns, fn() { return i })
    try {
        if i % 2 == 0 {
            continue
        }
    } catch e {}
}
say([contFns[0](), contFns[1](), contFns[2](), contFns[3](), contFns[4]()])

// 3. Per-iteration mutation stays isolated between captured closures
let mutFns = []
for (let i = 0; i < 3; i += 1) {
    let local = 0
    push(mutFns, fn() {
        local += 1
        return [i, local]
    })
}
say(mutFns[0](), mutFns[0](), mutFns[1](), mutFns[2]())

// 4. Reusing an outer variable in for(i = 0; ...) keeps sharing that outer binding
let outer = 0
let sharedFns = []
for (outer = 0; outer < 3; outer += 1) {
    push(sharedFns, fn() { return outer })
}
say([sharedFns[0](), sharedFns[1](), sharedFns[2]()])
)";
    int code = engine.run(src, "for_closure_capture.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT_EQ(out.str(),
        std::string("[0, 1, 2, 3]\n"
                    "[0, 1, 2, 3, 4]\n"
                    "[0, 1] [0, 2] [1, 1] [2, 1]\n"
                    "[3, 3, 3]\n"));
}

MUZ_TEST(vm_exact_int_float_equality_comparison_and_dict_keys) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    std::string src = R"(
let big = 9007199254740993
let flt = 9007199254740992.0
let intMax = 9223372036854775807
let two63 = pow(2.0, 63.0)
let intMin = -9223372036854775807 - 1
let negTwo63 = -two63
let nan = pow(-1.0, 0.5)

// Equality & ordering near 2^53 and 2^63 must be exact
say(big == flt, big != flt, big > flt, big < flt)
say(intMax == two63, intMax < two63, intMax > two63)
say(intMin == negTwo63, (intMin + 1) > negTwo63, intMin < negTwo63)
say(0 == -0.0, 1 == 1.0, 1 < 1.5, -1 > -1.5, 0 > -0.5)

// Unordered NaN comparisons
say(0 == nan, 0 != nan, 0 < nan, 0 <= nan, 0 > nan, 0 >= nan)

// Dictionary key canonicalization must match ==
let d1 = {}
d1[big] = "int"
d1[flt] = "float"
say(len(d1), d1[big], d1[flt])

let d2 = {}
d2[intMax] = "max"
d2[two63] = "two63"
say(len(d2), d2[intMax], d2[two63])

let d3 = {}
d3[1] = "a"
d3[1.0] = "b"
d3[0] = "z0"
d3[-0.0] = "z1"
d3[intMin] = "min0"
d3[negTwo63] = "min1"
say(len(d3), d3[1], d3[0], d3[intMin])

// Container equality & contains() must agree too
say([big] == [flt], contains([flt], big))
)";
    int code = engine.run(src, "exact_num_eq.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT_EQ(out.str(),
        std::string("false true true false\n"
                    "false true false\n"
                    "true true false\n"
                    "true true true true true\n"
                    "false true false false false false\n"
                    "2 int float\n"
                    "2 max two63\n"
                    "3 b z1 min1\n"
                    "false false\n"));
}

MUZ_TEST(vm_bytecode_validation_and_safe_disassembly) {
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;
    muz::VirtualMachine vm(diag, out, in);
    const muz::SourceLocation loc{"bad.muz", 1, 1};

    auto expectRejected = [&](const muz::BytecodeProgram& prog, const std::string& label) {
        std::string valErr;
        MUZ_ASSERT(!muz::validateBytecode(prog, 44, valErr));
        MUZ_ASSERT(!valErr.empty());

        // Disassembly must never crash or throw on malformed bytecode
        std::string dis = prog.disassemble();
        MUZ_ASSERT(!dis.empty());

        diag.clear();
        bool ok = vm.execute(prog);
        MUZ_ASSERT(!ok);
        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Runtime Error:");
        MUZ_ASSERT_EQ(vm.callDepth(), 0u);
        MUZ_ASSERT_EQ(vm.stackSize(), 0u);
        (void)label;
    };

    auto makeBase = [&]() {
        muz::BytecodeProgram prog;
        muz::FunctionObject fn;
        fn.name = "<script>";
        fn.arity = 0;
        fn.localCount = 1;
        prog.functions.push_back(std::move(fn));
        return prog;
    };

    // 1. Invalid opcode
    {
        auto p = makeBase();
        p.functions[0].chunk.emitByte(0xFF, loc);
        expectRejected(p, "invalid_op");
    }
    // 2. Truncated PushConst operand
    {
        auto p = makeBase();
        p.functions[0].chunk.emitOp(muz::OpCode::PushConst, loc);
        p.functions[0].chunk.emitByte(0x01, loc);
        expectRejected(p, "truncated_const");
    }
    // 3. Out-of-bounds constant index
    {
        auto p = makeBase();
        p.functions[0].chunk.emitOp(muz::OpCode::PushConst, loc);
        p.functions[0].chunk.emitU32(99, loc);
        p.functions[0].chunk.emitOp(muz::OpCode::Halt, loc);
        expectRejected(p, "oob_const");
    }
    // 4. Out-of-bounds local / global / builtin
    {
        auto p = makeBase();
        p.functions[0].chunk.emitOp(muz::OpCode::LoadLocal, loc);
        p.functions[0].chunk.emitU32(5, loc);
        p.functions[0].chunk.emitOp(muz::OpCode::Halt, loc);
        expectRejected(p, "oob_local");
    }
    {
        auto p = makeBase();
        p.functions[0].chunk.emitOp(muz::OpCode::LoadGlobal, loc);
        p.functions[0].chunk.emitU32(0, loc);
        p.functions[0].chunk.emitOp(muz::OpCode::Halt, loc);
        expectRejected(p, "oob_global");
    }
    {
        auto p = makeBase();
        p.functions[0].chunk.emitOp(muz::OpCode::LoadBuiltin, loc);
        p.functions[0].chunk.emitU32(999, loc);
        p.functions[0].chunk.emitOp(muz::OpCode::Halt, loc);
        expectRejected(p, "oob_builtin");
    }
    // 5. Out-of-bounds jump & misaligned jump into operand bytes
    {
        auto p = makeBase();
        p.functions[0].chunk.emitOp(muz::OpCode::Jump, loc);
        p.functions[0].chunk.emitU32(100, loc);
        p.functions[0].chunk.emitOp(muz::OpCode::Halt, loc);
        expectRejected(p, "oob_jump");
    }
    {
        auto p = makeBase();
        p.functions[0].chunk.emitOp(muz::OpCode::Jump, loc);
        p.functions[0].chunk.emitU32(2, loc); // middle of Jump's operand
        p.functions[0].chunk.emitOp(muz::OpCode::Halt, loc);
        expectRejected(p, "misaligned_jump");
    }
    // 6. Truncated PushTry / bad close slot
    {
        auto p = makeBase();
        p.functions[0].chunk.emitOp(muz::OpCode::PushTry, loc);
        p.functions[0].chunk.emitU32(0, loc);
        expectRejected(p, "truncated_pushtry");
    }
    {
        auto p = makeBase();
        p.functions[0].chunk.emitOp(muz::OpCode::PushTry, loc);
        p.functions[0].chunk.emitU32(10, loc);
        p.functions[0].chunk.emitU32(99, loc);
        p.functions[0].chunk.emitOp(muz::OpCode::Halt, loc);
        expectRejected(p, "oob_pushtry_slot");
    }
    // 7. Closure upvalue count mismatch, invalid isLocal flag, and truncated upvalue entry
    {
        auto p = makeBase();
        muz::FunctionObject child;
        child.name = "child";
        child.upvalueCount = 1;
        child.chunk.emitOp(muz::OpCode::Halt, loc);
        p.functions.push_back(std::move(child));
        p.functions[0].chunk.emitOp(muz::OpCode::Closure, loc);
        p.functions[0].chunk.emitU32(1, loc); // fn index 1
        p.functions[0].chunk.emitU32(0, loc); // mismatch: expects 1
        p.functions[0].chunk.emitOp(muz::OpCode::Halt, loc);
        expectRejected(p, "closure_uv_mismatch");
    }
    {
        auto p = makeBase();
        muz::FunctionObject child;
        child.name = "child";
        child.upvalueCount = 1;
        child.chunk.emitOp(muz::OpCode::Halt, loc);
        p.functions.push_back(std::move(child));
        p.functions[0].chunk.emitOp(muz::OpCode::Closure, loc);
        p.functions[0].chunk.emitU32(1, loc);
        p.functions[0].chunk.emitU32(1, loc);
        p.functions[0].chunk.emitByte(2, loc); // invalid isLocal flag (must be 0 or 1)
        p.functions[0].chunk.emitU32(0, loc);
        p.functions[0].chunk.emitOp(muz::OpCode::Halt, loc);
        expectRejected(p, "closure_bad_islocal");
    }
    {
        auto p = makeBase();
        muz::FunctionObject child;
        child.name = "child";
        child.upvalueCount = 1;
        child.chunk.emitOp(muz::OpCode::Halt, loc);
        p.functions.push_back(std::move(child));
        p.functions[0].chunk.emitOp(muz::OpCode::Closure, loc);
        p.functions[0].chunk.emitU32(1, loc);
        p.functions[0].chunk.emitU32(1, loc);
        p.functions[0].chunk.emitByte(1, loc); // truncated index
        expectRejected(p, "closure_truncated_uv");
    }
    // 8. arity > localCount rejected
    {
        auto p = makeBase();
        p.functions[0].arity = 3;
        p.functions[0].localCount = 1;
        p.functions[0].chunk.emitOp(muz::OpCode::Halt, loc);
        expectRejected(p, "arity_gt_locals");
    }
}

MUZ_TEST(vm_runtime_stack_traces_and_truncation) {
    muz::MuzEngine engine;

    // 1. Multi-level outer -> middle -> inner error trace & snippet ordering
    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        std::string src =
            "fn inner(x) {\n"
            "    return 10 / x\n"
            "}\n"
            "fn middle(x) {\n"
            "    return inner(x)\n"
            "}\n"
            "fn outer(x) {\n"
            "    return middle(x)\n"
            "}\n"
            "outer(0)\n";
        int code = engine.run(src, "trace.muz", diag, out, in);
        MUZ_ASSERT_EQ(code, 3);
        MUZ_ASSERT(diag.hasErrors());
        std::string formatted = diag.diagnostics()[0].formatWithSnippet(src);
        MUZ_ASSERT_CONTAINS(formatted, "Stack trace:");
        MUZ_ASSERT_CONTAINS(formatted, "at inner (trace.muz:2:");
        MUZ_ASSERT_CONTAINS(formatted, "at middle (trace.muz:5:");
        MUZ_ASSERT_CONTAINS(formatted, "at outer (trace.muz:8:");
        MUZ_ASSERT_CONTAINS(formatted, "at <script> (trace.muz:10:");
        // Snippet appears before Stack trace
        std::size_t caretPos = formatted.find("10 / x");
        std::size_t tracePos = formatted.find("Stack trace:");
        MUZ_ASSERT(caretPos != std::string::npos && tracePos != std::string::npos);
        MUZ_ASSERT(caretPos < tracePos);
    }

    // 2. Higher-order callback error includes outer caller and callback frames
    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        std::string src =
            "fn boom(v) {\n"
            "    return 1 / v\n"
            "}\n"
            "fn run() {\n"
            "    return map([0], boom)\n"
            "}\n"
            "run()\n";
        int code = engine.run(src, "hof_trace.muz", diag, out, in);
        MUZ_ASSERT_EQ(code, 3);
        std::string formatted = diag.diagnostics()[0].format();
        MUZ_ASSERT_CONTAINS(formatted, "at boom (hof_trace.muz:2:");
        MUZ_ASSERT_CONTAINS(formatted, "at run (hof_trace.muz:5:");
        MUZ_ASSERT_CONTAINS(formatted, "at <script> (hof_trace.muz:7:");
    }

    // 3. Deep recursion > 64 frames truncates middle frames cleanly
    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        std::string src =
            "fn deep(n) {\n"
            "    return deep(n + 1)\n"
            "}\n"
            "deep(0)\n";
        int code = engine.run(src, "deep_trace.muz", diag, out, in);
        MUZ_ASSERT_EQ(code, 3);
        std::string formatted = diag.diagnostics()[0].format();
        MUZ_ASSERT_CONTAINS(formatted, "Stack trace:");
        MUZ_ASSERT_CONTAINS(formatted, "frame(s) omitted) ...");
        MUZ_ASSERT_CONTAINS(formatted, "at <script> (deep_trace.muz:4:");
    }
}

MUZ_TEST(vm_memory_accounting_dict_keys_and_pinned_snapshots) {
    muz::MuzEngine engine;

    // 1. Dictionary string keys in dict->index count toward VM memory accounting and limit
    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        muz::VirtualMachine vm(diag, out, in);
        vm.setMaxMemoryBytes(32ULL * 1024ULL);

        auto compiled = engine.compile(
            "let d = {}\n"
            "let base = \"key_\" + \"0123456789abcdef0123456789abcdef\"\n"
            "for i in range(0, 1200) {\n"
            "    d[base + \"_\" + to_str(i)] = 1\n"
            "}\n",
            "dict_keys_mem.muz",
            diag);
        MUZ_ASSERT(compiled.ok);
        bool ok = vm.execute(compiled.bytecode);
        MUZ_ASSERT(!ok);
        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Memory allocation limit exceeded");
        MUZ_ASSERT(vm.peakMemoryBytes() > 0u);
    }

    // 2. map() pinned snapshots count toward VM memory limit cleanly
    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        muz::VirtualMachine vm(diag, out, in);
        vm.setMaxMemoryBytes(64ULL * 1024ULL);

        auto compiled = engine.compile(
            "let arr = range(0, 2000)\n"
            "let out = map(arr, fn(x) { return x })\n",
            "pin_mem.muz",
            diag);
        MUZ_ASSERT(compiled.ok);
        bool ok = vm.execute(compiled.bytecode);
        MUZ_ASSERT(!ok);
        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Memory allocation limit exceeded");
        MUZ_ASSERT_EQ(vm.callDepth(), 0u);
        MUZ_ASSERT_EQ(vm.stackSize(), 0u);
    }
}

MUZ_TEST(vm_recursive_higher_order_callback_depth_limit) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    muz::VirtualMachine vm(diag, out, in);
    // Raise VM call depth very high so native callback depth guard must trigger first
    vm.setMaxCallDepth(10000);
    MUZ_ASSERT_EQ(vm.maxNativeCallDepth(), muz::VirtualMachine::kDefaultMaxNativeCallDepth);

    auto compiled = engine.compile(
        "fn recurse_hof(x) {\n"
        "    return map([x], recurse_hof)\n"
        "}\n"
        "try {\n"
        "    recurse_hof(1)\n"
        "    say(\"bypassed\")\n"
        "} catch e {\n"
        "    say(\"caught:\" + e)\n"
        "}\n",
        "hof_depth.muz",
        diag);
    MUZ_ASSERT(compiled.ok);
    bool ok = vm.execute(compiled.bytecode);
    MUZ_ASSERT(!ok);
    MUZ_ASSERT(out.str().empty());
    MUZ_ASSERT(diag.hasErrors());
    MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(),
                        "Maximum higher-order callback depth exceeded (limit: 64).");
    MUZ_ASSERT_EQ(vm.callDepth(), 0u);
    MUZ_ASSERT_EQ(vm.stackSize(), 0u);
}

MUZ_TEST(vm_handles_std_bad_alloc_safely) {
    struct ThrowingBuf : std::streambuf {
        int_type overflow(int_type) override {
            throw std::bad_alloc();
        }
        std::streamsize xsputn(const char*, std::streamsize) override {
            throw std::bad_alloc();
        }
    };

    ThrowingBuf tbuf;
    std::ostream badOut(&tbuf);
    badOut.exceptions(std::ios::badbit);
    std::istringstream in;
    muz::DiagnosticEngine diag;
    muz::MuzEngine engine;

    auto compiled = engine.compile("say(\"boom\")\n", "oom.muz", diag);
    MUZ_ASSERT(compiled.ok);

    muz::VirtualMachine vm(diag, badOut, in);
    bool ok = vm.execute(compiled.bytecode);
    MUZ_ASSERT(!ok);
    MUZ_ASSERT(diag.hasErrors());
    MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Out of memory");
    MUZ_ASSERT_EQ(vm.callDepth(), 0u);
    MUZ_ASSERT_EQ(vm.stackSize(), 0u);
}

MUZ_TEST(vm_int64_min_literal_and_scientific_notation_execution) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    std::string src = R"(
let m = -9223372036854775808
say(m)
say(m == to_int("-9223372036854775808"))
try {
    let bad = -m
    say(bad)
} catch e {
    say(contains(e, "negation overflow"))
}
say(1e5 == 100000.0, 2.5e-2 == 0.025, 1.5E+2)
)";
    int code = engine.run(src, "lit_exec.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT_EQ(out.str(),
        std::string("-9223372036854775808\n"
                    "true\n"
                    "true\n"
                    "true true 150\n"));
}

MUZ_TEST(vm_container_inspection_string_escaping) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    std::string src =
        "let raw = \"a\\nb\\tc\\r\\\"\\\\\\0\" + chr(1) + chr(31) + chr(127) + \"café🚀\"\n"
        "say(\"a\\nb\")\n"
        "say([raw])\n"
        "let d = {}\n"
        "d[raw] = raw\n"
        "say(d)\n";
    int code = engine.run(src, "esc.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT(!diag.hasErrors());
    std::string expectedEscaped = "\"a\\nb\\tc\\r\\\"\\\\\\0\\x01\\x1f\\x7fcafé🚀\"";
    MUZ_ASSERT_EQ(out.str(),
        "a\nb\n[" + expectedEscaped + "]\n{" + expectedEscaped + ": " + expectedEscaped + "}\n");
}

} // namespace



