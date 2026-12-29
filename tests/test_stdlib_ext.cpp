#include "test_harness.hpp"

#include "muz/common.hpp"
#include "muz/engine.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

namespace {

struct TempSandbox {
    fs::path path;

    explicit TempSandbox(const std::string& tag) {
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("muz_stdlib_ext_" + tag + "_" + std::to_string(stamp));
        fs::create_directories(path);
    }
    ~TempSandbox() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

struct ExecResult {
    int code = -1;
    std::string out;
    std::string err;
};

ExecResult runCode(const std::string& source, const muz::RuntimePolicy& policy = {}) {
    muz::MuzEngine engine;
    engine.setPolicy(policy);
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    int code = engine.run(source, "<test>", diag, out);
    std::ostringstream err;
    diag.printAll(err);
    return ExecResult{code, out.str(), err.str()};
}

} // namespace

// ---------------------------------------------------------------------------
// std/fs tests
// ---------------------------------------------------------------------------

MUZ_TEST(stdlib_fs_denied_by_default) {
    auto res = runCode(R"(
import "std/fs" as fs
try {
    fs.read_text("anything.txt")
    say("should not reach")
} catch (e) {
    say("denied")
}
)");
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out, "denied\n");
}

MUZ_TEST(stdlib_fs_text_binary_dir_and_lifecycle) {
    TempSandbox sb("lifecycle");
    muz::RuntimePolicy policy;
    policy.addFsRoot(sb.path.string());

    std::string base = sb.path.generic_string();
    auto res = runCode(R"(
import "std/fs" as fs
let dir = ")" + base + R"(/sub"
fs.mkdir(dir)
let f = dir + "/hello.txt"
fs.write_text(f, "line1\n")
fs.append_text(f, "line2\n")
say(fs.exists(f))
say(fs.read_text(f))
let info = fs.info(f)
say(info["is_file"])
say(info["size"])
let cp = dir + "/copy.txt"
fs.copy(f, cp)
let mv = dir + "/moved.txt"
fs.move(cp, mv)
say(fs.exists(cp))
say(fs.exists(mv))
let items = fs.list_dir(dir)
say(len(items))

let bin = dir + "/data.bin"
fs.write_bytes(bin, [0, 65, 255, 42])
let bytes = fs.read_bytes(bin)
say(len(bytes))
say(bytes[0])
say(bytes[1])
say(bytes[2])
say(bytes[3])

fs.remove(f)
fs.remove(mv)
fs.remove(bin)
fs.rmdir(dir)
say(fs.exists(dir))
)", policy);
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out, "true\nline1\nline2\n\ntrue\n12\nfalse\ntrue\n2\n4\n0\n65\n255\n42\nfalse\n");
}

MUZ_TEST(stdlib_fs_traversal_and_root_protection_and_limits) {
    TempSandbox sb("sec");
    muz::RuntimePolicy policy;
    policy.addFsRoot(sb.path.string());
    policy.maxFileBytes = 10;

    std::string base = sb.path.generic_string();
    auto res = runCode(R"(
import "std/fs" as fs
try {
    fs.read_text(")" + base + R"(/../../etc/passwd")
    say("escape ok")
} catch (e) {
    say("escape blocked")
}
try {
    fs.rmdir(")" + base + R"(")
    say("rmdir root ok")
} catch (e) {
    say("rmdir root blocked")
}
try {
    fs.write_text(")" + base + R"(/big.txt", "0123456789abcdef")
    say("big ok")
} catch (e) {
    say("big blocked")
}
let bad = ")" + base + R"(/bad.txt"
fs.write_bytes(bad, [255, 254, 253])
try {
    fs.read_text(bad)
    say("utf8 ok")
} catch (e) {
    say("utf8 blocked")
}
)", policy);
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out, "escape blocked\nrmdir root blocked\nbig blocked\nutf8 blocked\n");
}

// ---------------------------------------------------------------------------
// std/json tests
// ---------------------------------------------------------------------------

MUZ_TEST(stdlib_json_parse_stringify_unicode_and_errors) {
    auto res = runCode(R"(
import "std/json" as json
let raw = "{\"name\":\"MUZ\",\"ver\":3,\"pi\":3.5,\"ok\":true,\"none\":null,\"arr\":[1,2],\"sym\":\"\\u2603\",\"emoji\":\"\\uD83D\\uDE00\"}"
let obj = json.parse(raw)
say(obj["name"])
say(obj["ver"])
say(obj["pi"])
say(obj["ok"])
say(obj["none"] == null)
say(len(obj["arr"]))
say(obj["sym"])
say(obj["emoji"])
say(json.is_valid("{\"a\":1}"))
say(json.is_valid("{bad}"))

let back = json.stringify({"a": 1, "b": [true, null]})
say(back)
let pretty = json.stringify({"a": 1}, true, 2)
say(contains(pretty, "\n  \"a\": 1"))

let cyc = []
push(cyc, cyc)
try {
    json.stringify(cyc)
    say("cycle ok")
} catch (e) {
    say("cycle rejected")
}
)");
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out,
        "MUZ\n3\n3.5\ntrue\ntrue\n2\n\xE2\x98\x83\n\xF0\x9F\x98\x80\ntrue\nfalse\n"
        "{\"a\":1,\"b\":[true,null]}\ntrue\ncycle rejected\n");
}

MUZ_TEST(stdlib_json_depth_and_size_limits) {
    muz::RuntimePolicy policy;
    policy.maxJsonDepth = 4;
    policy.maxJsonBytes = 32;
    auto res = runCode(R"(
import "std/json" as json
try {
    json.parse("[[[[[1]]]]]")
    say("deep ok")
} catch (e) {
    say("deep blocked")
}
try {
    json.parse("\"0123456789012345678901234567890123\"")
    say("size ok")
} catch (e) {
    say("size blocked")
}
)", policy);
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out, "deep blocked\nsize blocked\n");
}

// ---------------------------------------------------------------------------
// std/env tests
// ---------------------------------------------------------------------------

MUZ_TEST(stdlib_env_policy_args_platform_and_exit) {
    muz::RuntimePolicy policy;
    policy.executableName = "muz-test";
    policy.scriptArgs = {"alpha", "beta"};
    auto res = runCode(R"(
import "std/env" as env
say(env.exe())
let a = env.args()
say(len(a))
say(a[0])
say(a[1])
say(len(env.platform()) > 0)
say(len(env.cwd()) > 0)
say(env.get("MUZ_DEFINITELY_MISSING_VAR_XYZ", "fallback"))
say(env.has("MUZ_DEFINITELY_MISSING_VAR_XYZ"))
try {
    env.chdir(".")
    say("chdir ok")
} catch (e) {
    say("chdir denied")
}
env.exit(42)
say("unreachable")
)", policy);
    MUZ_ASSERT_EQ(res.code, 42);
    MUZ_ASSERT_EQ(res.out, "muz-test\n2\nalpha\nbeta\ntrue\ntrue\nfallback\nfalse\nchdir denied\n");

    muz::RuntimePolicy denied;
    denied.allowEnv = false;
    auto res2 = runCode(R"(
import "std/env" as env
try {
    env.get("PATH")
    say("env ok")
} catch (e) {
    say("env denied")
}
)", denied);
    MUZ_ASSERT_EQ(res2.code, 0);
    MUZ_ASSERT_EQ(res2.out, "env denied\n");
}

// ---------------------------------------------------------------------------
// std/math tests
// ---------------------------------------------------------------------------

MUZ_TEST(stdlib_math_constants_and_functions) {
    auto res = runCode(R"(
import "std/math" as math
say(math.PI > 3.14 && math.PI < 3.15)
say(math.E > 2.71 && math.E < 2.72)
say(math.TAU > 6.28 && math.TAU < 6.29)
say(math.SQRT2 > 1.41 && math.SQRT2 < 1.42)
say(math.trunc(-3.9))
say(math.cbrt(27))
say(math.round(math.exp(0)))
say(math.round(math.log(math.E)))
say(math.round(math.log2(8)))
say(math.round(math.log10(1000)))
say(math.round(math.sin(0)))
say(math.round(math.cos(0)))
say(math.round(math.tan(0)))
say(math.round(math.asin(0)))
say(math.round(math.acos(1)))
say(math.round(math.atan(0)))
say(math.atan2(0, 1))
say(math.round(math.sinh(0)))
say(math.round(math.cosh(0)))
say(math.round(math.tanh(0)))
say(math.hypot(3, 4))
say(math.clamp(15, 0, 10))
say(math.clamp(-5, 0, 10))
say(math.is_finite(1.0))
say(math.is_nan(1.0))
say(math.is_inf(1.0))
try {
    math.log(-1)
    say("log ok")
} catch (e) {
    say("log err")
}
)");
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out,
        "true\ntrue\ntrue\ntrue\n-3\n3\n1\n1\n3\n3\n0\n1\n0\n0\n0\n0\n0\n0\n1\n0\n5\n10\n0\n"
        "true\nfalse\nfalse\nlog err\n");
}

// ---------------------------------------------------------------------------
// std/collections tests
// ---------------------------------------------------------------------------

MUZ_TEST(stdlib_collections_operations) {
    auto res = runCode(R"(
import "std/collections" as col
let nums = [5, 2, 9, 1, 2, 5]
say(col.sort(nums))
say(col.sort(nums, fn(a, b) { return b - a }))
say(col.unique(nums))
say(col.find(nums, fn(x) { return x > 4 }))
say(col.find_index(nums, 9))
say(col.flatten([[1, 2], [3], 4]))
say(col.zip([1, 2, 3], ["a", "b"]))
say(col.count(nums, 2))
say(col.count(nums, fn(x) { return x >= 5 }))
say(col.any(nums, fn(x) { return x == 9 }))
say(col.all(nums, fn(x) { return x > 0 }))
say(col.all(nums, fn(x) { return x > 2 }))
)");
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out,
        "[1, 2, 2, 5, 5, 9]\n[9, 5, 5, 2, 2, 1]\n[5, 2, 9, 1]\n5\n2\n"
        "[1, 2, 3, 4]\n[[1, \"a\"], [2, \"b\"]]\n2\n3\ntrue\ntrue\nfalse\n");
}

// ---------------------------------------------------------------------------
// std/random tests
// ---------------------------------------------------------------------------

MUZ_TEST(stdlib_random_seeded_reproducible) {
    auto res = runCode(R"(
import "std/random" as rnd
rnd.seed(12345)
let a = [rnd.int(1, 100), rnd.int(1, 100), rnd.int(1, 100)]
let f1 = rnd.float(0.0, 1.0)
let c1 = rnd.choice(["x", "y", "z"])
let s1 = rnd.shuffle([1, 2, 3, 4, 5])

rnd.seed(12345)
let b = [rnd.int(1, 100), rnd.int(1, 100), rnd.int(1, 100)]
let f2 = rnd.float(0.0, 1.0)
let c2 = rnd.choice(["x", "y", "z"])
let s2 = rnd.shuffle([1, 2, 3, 4, 5])

say(a == b)
say(f1 == f2)
say(c1 == c2)
say(s1 == s2)
say(len(s1))
)");
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out, "true\ntrue\ntrue\ntrue\n5\n");
}

// ---------------------------------------------------------------------------
// std/time tests
// ---------------------------------------------------------------------------

MUZ_TEST(stdlib_time_utc_format_parse_diff) {
    auto res = runCode(R"(
import "std/time" as tm
say(tm.now() > 0)
say(tm.now_ms() > 0)
let ts = tm.from_parts({"year": 2024, "month": 2, "day": 29, "hour": 12, "minute": 30, "second": 45})
let fmt = tm.format(ts, "%Y-%m-%d %H:%M:%S")
say(fmt)
let parsed = tm.parse(fmt, "%Y-%m-%d %H:%M:%S")
say(tm.diff(parsed, ts))
let d = tm.date(ts)
say(d["year"])
say(d["month"])
say(d["day"])
let c = tm.clock_parts(ts)
say(c["hour"])
say(c["minute"])
say(c["second"])
try {
    tm.from_parts({"year": 2023, "month": 2, "day": 29})
    say("bad leap ok")
} catch (e) {
    say("bad leap rejected")
}
)");
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out, "true\ntrue\n2024-02-29 12:30:45\n0\n2024\n2\n29\n12\n30\n45\nbad leap rejected\n");
}

// ---------------------------------------------------------------------------
// std/str tests
// ---------------------------------------------------------------------------

MUZ_TEST(stdlib_str_utf8_and_format) {
    auto res = runCode(R"(
import "std/str" as str
say(str.trim_left("  hi  "))
say(str.trim_right("  hi  "))
say(str.starts_with("hello", "he"))
say(str.ends_with("hello", "lo"))
say(str.index_of("héllo", "l"))
say(str.last_index_of("héllo", "l"))
say(str.repeat("ab", 3))
say(str.pad_left("7", 3, "0"))
say(str.pad_right("é", 3, "."))
say(str.format("name={}, count={}, repeat={0}, {{esc}}", "MUZ", 5))
)");
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out, "hi  \n  hi\ntrue\ntrue\n2\n3\nababab\n007\né..\nname=MUZ, count=5, repeat=MUZ, {esc}\n");
}

// ---------------------------------------------------------------------------
// std/regex tests
// ---------------------------------------------------------------------------

MUZ_TEST(stdlib_regex_ops_and_redos_guard) {
    auto res = runCode(R"(
import "std/regex" as re
say(re.test("\\d+", "abc123"))
say(re.match("^(\\w+)-(\\d+)$", "muz-300"))
say(re.search("\\d+", "foo 42 bar"))
say(re.find_all("\\d+", "a1 b22 c333"))
say(re.replace("\\d+", "a1 b22", "#"))
say(re.split("[,;]\\s*", "a, b;c"))
try {
    re.test("(a+)+$", "aaaaaaaaaa!")
    say("redos ok")
} catch (e) {
    say("redos blocked")
}
try {
    re.test("[unclosed", "abc")
    say("bad regex ok")
} catch (e) {
    say("bad regex rejected")
}
)");
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out,
        "true\ntrue\n{\"matched\": true, \"index\": 4, \"text\": \"42\", \"groups\": [\"42\"]}\n"
        "[{\"matched\": true, \"index\": 1, \"text\": \"1\", \"groups\": [\"1\"]}, "
        "{\"matched\": true, \"index\": 4, \"text\": \"22\", \"groups\": [\"22\"]}, "
        "{\"matched\": true, \"index\": 8, \"text\": \"333\", \"groups\": [\"333\"]}]\n"
        "a# b#\n[\"a\", \"b\", \"c\"]\nredos blocked\nbad regex rejected\n");
}

// ---------------------------------------------------------------------------
// std/data tests
// ---------------------------------------------------------------------------

MUZ_TEST(stdlib_data_deep_copy_merge_and_json) {
    auto res = runCode(R"(
import "std/data" as data
let a = {"x": 1, "nested": [1, 2]}
let b = data.deep_copy(a)
b["nested"][0] = 99
say(a["nested"][0])
say(b["nested"][0])

let cyc = []
push(cyc, cyc)
let cyc2 = data.deep_copy(cyc)
say(cyc2[0] == cyc2)

let merged = data.merge({"a": 1, "b": 2}, {"b": 3, "c": 4})
say(merged["a"])
say(merged["b"])
say(merged["c"])

let txt = data.to_json({"k": "v"})
say(txt)
say(data.from_json(txt)["k"])
say(data.inspect("a\nb"))
)");
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out, "1\n99\ntrue\n1\n3\n4\n{\"k\":\"v\"}\nv\n\"a\\nb\"\n");
}

void registerStdlibExtTests() {
    // Tests self-register via MUZ_TEST static initializers.
}
