#include "test_harness.hpp"
#include "muz/engine.hpp"
#include "muz/vm.hpp"

#include <sstream>

void registerStdlibTests() {}

namespace {

MUZ_TEST(stdlib_io_types_and_strings) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in("Muiz\n");

    std::string src = R"(
let user = ask("Enter name: ")
say("Hello, " + trim(upper(user)))
say(type(42), type(3.5), type(true), type(null), type([1]))
say(to_int("123") + 7)
say(to_float("2.5") * 2)
say(replace("foo bar foo", "foo", "muz"))
say(split("a,b,c", ","))
say(join(["m", "u", "z"], "-"))
say(contains("compiler", "pil"))
)";
    int code = engine.run(src, "stdlib.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT_EQ(out.str(),
        std::string("Enter name: Hello, MUIZ\nint float bool null array\n130\n5\nmuz bar muz\n[\"a\", \"b\", \"c\"]\nm-u-z\ntrue\n"));
}

MUZ_TEST(stdlib_collections_and_math) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    std::string src = R"(
let r = range(1, 6)
say(r)
say(pop(r))
say(slice(r, 1, 3))
say(reverse(r))
say(abs(-9), min(5, 2, 8), max(5, 2, 8))
say(floor(3.9), ceil(3.1), round(3.6), pow(2, 5))
assert(sqrt(16) == 4.0, "sqrt failed")
say("ok")
)";
    int code = engine.run(src, "math.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT_EQ(out.str(),
        std::string("[1, 2, 3, 4, 5]\n5\n[2, 3]\n[4, 3, 2, 1]\n9 2 8\n3 4 4 32\nok\n"));
}

MUZ_TEST(stdlib_numeric_conversion_and_edge_case_safety) {
    muz::MuzEngine engine;

    auto expectRuntimeErr = [&](const std::string& src) {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        int code = engine.run(src, "stdlib_err.muz", diag, out, in);
        MUZ_ASSERT_EQ(code, 3);
        MUZ_ASSERT(diag.hasErrors());
    };

    // String-to-number overflow and non-finite strings
    expectRuntimeErr("say(to_int(\"99999999999999999999999\"))");
    expectRuntimeErr("say(to_float(\"1e500\"))");
    expectRuntimeErr("say(to_float(\"nan\"))");
    expectRuntimeErr("say(to_float(\"inf\"))");

    // Unsafe double-to-int conversions
    expectRuntimeErr("say(to_int(pow(10.0, 400.0)))");
    expectRuntimeErr("say(to_int(pow(-1.0, 0.5)))");
    expectRuntimeErr("say(floor(pow(-1.0, 0.5)))");
    expectRuntimeErr("say(ceil(pow(10.0, 20.0)))");
    expectRuntimeErr("say(round(pow(10.0, 400.0)))");

    // abs(INT64_MIN) controlled error
    expectRuntimeErr("let minv = -9223372036854775807 - 1\nsay(abs(minv))");

    // Safe edge cases: exact int floor/ceil/round, pow(INT64_MIN, 1/2), range near INT64_MAX
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;
    int code = engine.run(
        "let minv = -9223372036854775807 - 1\n"
        "say(pow(minv, 0), pow(minv, 1), type(pow(minv, 2)))\n"
        "say(floor(9223372036854775807), ceil(minv), round(9223372036854775807))\n"
        "say(range(9223372036854775800, 9223372036854775807, 10))\n"
        "say(to_int(\"-9223372036854775808\") == minv)\n",
        "stdlib_safe.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT_EQ(out.str(),
        std::string("1 -9223372036854775808 float\n"
                    "9223372036854775807 -9223372036854775808 9223372036854775807\n"
                    "[9223372036854775800]\n"
                    "true\n"));
}

MUZ_TEST(stdlib_enforces_vm_memory_limits) {
    muz::MuzEngine engine;

    auto expectMemErr = [&](const std::string& src) {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        int code = engine.run(src, "stdlib_mem.muz", diag, out, in, 0, nullptr, 256, 16ULL * 1024ULL);
        MUZ_ASSERT_EQ(code, 3);
        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Memory allocation limit exceeded");
    };

    expectMemErr("let r = range(0, 2000)");
    expectMemErr("let r = range(0, 200)\nlet j = join(r, \",,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,,\")");
    expectMemErr("let s = replace(\"aaaaaaaaaaaaaaaa\", \"a\", \"bbbbbbbbbbbbbbbb\")\ns = replace(s, \"b\", \"cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc\")");

    // Normal stdlib array/string work within 16 KiB succeeds
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;
    int code = engine.run(
        "let r = slice(reverse(range(1, 6)), 1, 4)\n"
        "say(join(r, \"-\"))\n"
        "say(split(\"a:b:c\", \":\"))\n",
        "stdlib_mem_ok.muz", diag, out, in, 0, nullptr, 256, 16ULL * 1024ULL);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT_EQ(out.str(), std::string("4-3-2\n[\"a\", \"b\", \"c\"]\n"));
}

MUZ_TEST(stdlib_utf8_string_operations) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    std::string src = R"(
let s = "a🚀café"
say(len(s), byte_len(s))
say(slice(s, 1, 5), slice(s, -4))
say(reverse(s))
say(split("ab🚀c", ""))
say(ord("🚀"), chr(128640), ord("é"), chr(233))
say(is_valid_utf8(s))
try {
    chr(55296)
} catch e {
    say(contains(e, "surrogate"))
}
try {
    ord("")
} catch e {
    say(contains(e, "non-empty"))
}
)";
    int code = engine.run(src, "utf8_stdlib.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT_EQ(out.str(),
        std::string("6 10\n"
                    "🚀caf café\n"
                    "éfac🚀a\n"
                    "[\"a\", \"b\", \"🚀\", \"c\"]\n"
                    "128640 🚀 233 é\n"
                    "true\n"
                    "true\n"
                    "true\n"));
}

MUZ_TEST(stdlib_dict_builtins) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    std::string src = R"(
let d = { a: 1, b: 2, c: 3 }
say(has(d, "a"), has(d, "z"), contains(d, "b"))
say(get(d, "b"), get(d, "z", 99), get(d, "z"))
say(keys(d))
say(values(d))
say(entries(d))
say(remove(d, "b"), remove(d, "b"))
say(len(d), keys(d))
)";
    int code = engine.run(src, "dict_stdlib.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT_EQ(out.str(),
        std::string("true false true\n"
                    "2 99 null\n"
                    "[\"a\", \"b\", \"c\"]\n"
                    "[1, 2, 3]\n"
                    "[[\"a\", 1], [\"b\", 2], [\"c\", 3]]\n"
                    "true false\n"
                    "2 [\"a\", \"c\"]\n"));
}

MUZ_TEST(stdlib_higher_order_map_filter_reduce) {
    muz::MuzEngine engine;

    // 1. Closures, 1-arg / 2-arg / 3-arg callbacks, builtins as callbacks, nested HOFs, and exceptions
    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        std::string src = R"(
let factor = 3
let nums = [1, 2, 3, 4, 5]
say(map(nums, fn(x) { return x * factor }))
say(map(["a", "b", "c"], fn(x, i) { return x + to_str(i) }))
say(filter(nums, fn(x) { return x % 2 == 1 }))
say(reduce(nums, fn(acc, x) { return acc + x }, 10))
say(reduce(nums, fn(acc, x) { return acc + x }))
say(reduce([10, 20, 30], fn(acc, x, idx) { return acc + x * idx }, 0))

// Passing native built-ins directly to map/filter
say(map([" 1 ", " 2 ", " 3 "], trim))
say(filter(["", "hi", "", "muz"], to_bool))

// Nested higher-order calls
let total = reduce(
    map(filter(range(1, 7), fn(n) { return n % 2 == 0 }), fn(n) { return n * n }),
    fn(a, b) { return a + b },
    0
)
say(total)

// Exception caught INSIDE callback does not abort map
let handled = map([1, 2, 3], fn(x) {
    try {
        if x == 2 { throw "skip" }
        return x * 10
    } catch e {
        return -1
    }
})
say(handled)

// Exception thrown from callback unwinds cleanly to outer try/catch
try {
    map([1, 2, 3], fn(x) {
        if x == 2 { throw "stop map" }
        return x
    })
} catch err {
    say(err)
}

// Empty array reduce without initial value throws catchable error
try {
    reduce([], fn(a, b) { return a + b })
} catch err {
    say(contains(err, "empty array"))
}
)";
        int code = engine.run(src, "hof.muz", diag, out, in);
        MUZ_ASSERT_EQ(code, 0);
        MUZ_ASSERT(!diag.hasErrors());
        MUZ_ASSERT_EQ(out.str(),
            std::string("[3, 6, 9, 12, 15]\n"
                        "[\"a0\", \"b1\", \"c2\"]\n"
                        "[1, 3, 5]\n"
                        "25\n"
                        "15\n"
                        "80\n"
                        "[\"1\", \"2\", \"3\"]\n"
                        "[\"hi\", \"muz\"]\n"
                        "56\n"
                        "[10, -1, 30]\n"
                        "stop map\n"
                        "true\n"));
    }

    // 2. Memory limit enforcement inside map/filter
    {
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in;
        int code = engine.run(
            "let big = range(0, 1000)\n"
            "let mapped = map(big, fn(x) { return to_str(x) + \"abcdefgh\" })\n",
            "hof_mem.muz", diag, out, in, 0, nullptr, 256, 16ULL * 1024ULL);
        MUZ_ASSERT_EQ(code, 3);
        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT_CONTAINS(diag.diagnostics()[0].format(), "Memory allocation limit exceeded");
    }
}

MUZ_TEST(stdlib_hof_snapshot_gc_roots_arrays_dicts_and_closures) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;
    muz::VirtualMachine vm(diag, out, in);

    std::string src = R"(
fn trigger_gc() {
    for i in range(0, 4200) {
        let tmp = [i]
    }
}

// 1. Dictionaries in map, filter, reduce when callback pops source array and triggers GC
let d_map_src = [{ v: 10 }, { v: 20 }]
let d_mapped = map(d_map_src, fn(item, idx) {
    if idx == 0 {
        pop(d_map_src)
        trigger_gc()
    }
    return item.v
})
say(d_mapped)

let d_filter_src = [{ v: 10 }, { v: 20 }]
let d_filtered = filter(d_filter_src, fn(item, idx) {
    if idx == 0 {
        pop(d_filter_src)
        trigger_gc()
    }
    return item.v >= 10
})
say(d_filtered)

let d_reduce_src = [{ v: 10 }, { v: 20 }]
let d_reduced = reduce(d_reduce_src, fn(acc, item, idx) {
    if idx == 0 {
        pop(d_reduce_src)
        trigger_gc()
    }
    return acc + item.v
}, 0)
say(d_reduced)

// 2. Arrays in map, filter, reduce when callback pops source array and triggers GC
let a_map_src = [[1, 2], [3, 4]]
let a_mapped = map(a_map_src, fn(item, idx) {
    if idx == 0 {
        pop(a_map_src)
        trigger_gc()
    }
    return [item[0] * 10, item[1] * 10]
})
say(a_mapped)

let a_filter_src = [[1, 2], [3, 4]]
let a_filtered = filter(a_filter_src, fn(item, idx) {
    if idx == 0 {
        pop(a_filter_src)
        trigger_gc()
    }
    return len(item) == 2
})
say(a_filtered)

let a_reduce_src = [[1, 2], [3, 4]]
let a_reduced = reduce(a_reduce_src, fn(acc, item, idx) {
    if idx == 0 {
        pop(a_reduce_src)
        trigger_gc()
    }
    return acc + item[0] + item[1]
}, 0)
say(a_reduced)

// 3. Closures in map, filter, reduce (supplied reproduction case + filter/reduce)
fn make_fn(val) {
    return fn() { return val }
}

let c_map_src = [make_fn(11), make_fn(22)]
let c_mapped = map(c_map_src, fn(f, idx) {
    if idx == 0 {
        pop(c_map_src)
        trigger_gc()
    }
    return f()
})
say(c_mapped)

let c_filter_src = [make_fn(11), make_fn(22)]
let c_filtered = filter(c_filter_src, fn(f, idx) {
    if idx == 0 {
        pop(c_filter_src)
        trigger_gc()
    }
    return f() > 0
})
say(map(c_filtered, fn(f) { return f() }))

let c_reduce_src = [make_fn(11), make_fn(22)]
let c_reduced = reduce(c_reduce_src, fn(acc, f, idx) {
    if idx == 0 {
        pop(c_reduce_src)
        trigger_gc()
    }
    return acc + f()
}, 0)
say(c_reduced)

// 4. Exception thrown from nested HOF still unpins cleanly and frees tracked objects
try {
    let ex_src = [{ v: 1 }, { v: 2 }]
    map(ex_src, fn(item, idx) {
        if idx == 0 {
            pop(ex_src)
            trigger_gc()
            throw item.v
        }
        return item.v
    })
} catch err {
    say(err)
}
)";
    auto compiled = engine.compile(src, "hof_gc_roots.muz", diag);
    MUZ_ASSERT(compiled.ok);
    bool ok = vm.execute(compiled.bytecode);
    MUZ_ASSERT(ok);
    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT_EQ(out.str(),
        std::string("[10, 20]\n"
                    "[{\"v\": 10}, {\"v\": 20}]\n"
                    "30\n"
                    "[[10, 20], [30, 40]]\n"
                    "[[1, 2], [3, 4]]\n"
                    "10\n"
                    "[11, 22]\n"
                    "[11, 22]\n"
                    "33\n"
                    "1\n"));
    vm.reset();
    MUZ_ASSERT_EQ(vm.trackedArrayCount(), 0u);
    MUZ_ASSERT_EQ(vm.trackedDictCount(), 0u);
    MUZ_ASSERT_EQ(vm.trackedClosureCount(), 0u);
    MUZ_ASSERT_EQ(vm.currentMemoryBytes(), 0u);
}

MUZ_TEST(stdlib_hof_builtin_callbacks_do_not_receive_index) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in;

    std::string src = R"MUZ(
// 1-arg built-ins work in map/filter; 2-arg/variadic built-ins work in reduce without index injection
say(map([" 1 ", " 2 "], trim))
say(filter(["", "hi", ""], to_bool))
say(reduce([3, 7, 2], max))
say(reduce([3, 7, 2], min))
say(reduce([2, 3, 2], pow))

// Multi-arg built-ins requiring 2+ args must NOT silently receive the loop index
try {
    map([[0], [1]], contains)
    say("unexpected map success")
} catch e {
    say(contains(e, "invalid argument count (1)"))
}

try {
    filter([[0], [1]], contains)
    say("unexpected filter success")
} catch e {
    say(contains(e, "invalid argument count (1)"))
}

try {
    reduce(["a", "b"], replace, "x")
    say("unexpected reduce success")
} catch e {
    say(contains(e, "invalid argument count (2)"))
}

// User-defined closures of arity 2 (map/filter) and arity 3 (reduce) still receive index
say(map(["a", "b"], fn(v, i) { return v + to_str(i) }))
say(filter([10, 20, 30], fn(v, i) { return i % 2 == 0 }))
say(reduce([5, 6], fn(acc, v, i) { return acc + v + i }, 0))
)MUZ";
    int code = engine.run(src, "hof_builtin_args.muz", diag, out, in);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT(!diag.hasErrors());
    MUZ_ASSERT_EQ(out.str(),
        std::string("[\"1\", \"2\"]\n"
                    "[\"hi\"]\n"
                    "7\n"
                    "2\n"
                    "64\n"
                    "true\n"
                    "true\n"
                    "true\n"
                    "[\"a0\", \"b1\"]\n"
                    "[10, 30]\n"
                    "12\n"));
}

} // namespace


