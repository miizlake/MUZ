#include "test_harness.hpp"

#include "muz/common.hpp"
#include "muz/engine.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace {

namespace fs = std::filesystem;

struct RunResult {
    int code = -1;
    std::string out;
    std::string diag;
};

RunResult runCode(const std::string& source) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diagnostics;
    std::ostringstream oss;
    std::istringstream iss;
    int code = engine.run(source, "<test>", diagnostics, oss, iss);
    std::ostringstream ds;
    diagnostics.printAll(ds);
    return RunResult{code, oss.str(), ds.str()};
}

RunResult runFileInTemp(const std::string& entryCode,
                        const std::vector<std::pair<std::string, std::string>>& files) {
    fs::path dir = fs::temp_directory_path() / "muz_test_phase6_types_mod";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);

    for (const auto& [rel, content] : files) {
        fs::path full = dir / rel;
        fs::create_directories(full.parent_path(), ec);
        std::ofstream ofs(full, std::ios::binary);
        ofs << content;
    }
    fs::path entry = dir / "main.muz";
    {
        std::ofstream ofs(entry, std::ios::binary);
        ofs << entryCode;
    }

    muz::MuzEngine engine;
    muz::DiagnosticEngine diagnostics;
    std::ostringstream oss;
    std::istringstream iss;
    int code = engine.runFile(entry.string(), diagnostics, oss, iss);
    std::ostringstream ds;
    diagnostics.printAll(ds);

    fs::remove_all(dir, ec);
    return RunResult{code, oss.str(), ds.str()};
}

} // namespace

MUZ_TEST(types_annotations_and_inference) {
    auto res = runCode(R"(
let a: int = 42
let b: float = 3.5
let c: float = 10
let s: string = "muz"
let ok: bool = true
let nums: array<int> = [1, 2, 3]
let scores: dict<string, int> = {"alice": 9, "bob": 10}
let pair: (string, int) = ("x", 7)

fn add(x: int, y: int) -> int {
    return x + y
}

let f: fn(int, int) -> int = add
say(add(a, 8))
say(f(3, 4))
say(b + c)
say(s)
say(ok)
say(nums[1])
say(scores["bob"])
say(pair.0 + ":" + to_str(pair.1))
)");
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out, "50\n7\n13.5\nmuz\ntrue\n2\n10\nx:7\n");
}

MUZ_TEST(types_static_mismatch_rejected) {
    auto r1 = runCode(R"(let x: int = "oops")");
    MUZ_ASSERT(r1.code != 0);
    MUZ_ASSERT(r1.diag.find("Cannot initialize") != std::string::npos);

    auto r2 = runCode(R"(
fn greet(name: string) -> string {
    return "hi " + name
}
greet(123)
)");
    MUZ_ASSERT(r2.code != 0);

    auto r3 = runCode(R"(
fn bad() -> int {
    return "nope"
}
)");
    MUZ_ASSERT(r3.code != 0);

    auto r4 = runCode(R"(
let x: int = 5
x = "str"
)");
    MUZ_ASSERT(r4.code != 0);
}

MUZ_TEST(types_any_vs_unknown_and_runtime_check) {
    // any permits dynamic assignment with runtime CheckType enforcement
    auto okRes = runCode(R"(
let dyn: any = 42
let n: int = dyn
say(n + 1)
)");
    MUZ_ASSERT_EQ(okRes.code, 0);
    MUZ_ASSERT_EQ(okRes.out, "43\n");

    auto failRes = runCode(R"(
try {
    let dyn: any = "not an int"
    let n: int = dyn
    say(n)
} catch (e) {
    say("caught: " + e)
}
)");
    MUZ_ASSERT_EQ(failRes.code, 0);
    MUZ_ASSERT(failRes.out.find("caught: Runtime type error") != std::string::npos);

    // unknown rejects direct assignment / member access without narrowing or cast
    auto unkAssign = runCode(R"(
let u: unknown = 10
let x: int = u
)");
    MUZ_ASSERT(unkAssign.code != 0);

    auto unkMember = runCode(R"(
let u: unknown = {"k": 1}
say(u.k)
)");
    MUZ_ASSERT(unkMember.code != 0);

    // Narrowing unknown with `is` succeeds
    auto unkNarrow = runCode(R"(
fn describe(v: unknown) -> string {
    if (v is int) {
        let n: int = v
        return "int:" + to_str(n + 1)
    }
    if (v is string) {
        return "str:" + (v as string)
    }
    return "other"
}
say(describe(41))
say(describe("ok"))
say(describe(true))
)");
    MUZ_ASSERT_EQ(unkNarrow.code, 0);
    MUZ_ASSERT_EQ(unkNarrow.out, "int:42\nstr:ok\nother\n");
}

MUZ_TEST(types_is_as_operators) {
    auto res = runCode(R"(
say(10 is int)
say(10 is float)
say(10.5 is float)
say("hi" is string)
say(null is null)
say([1, 2] is array<int>)
say([1, "a"] is array<int>)
say((1, "a") is (int, string))
say((1, 2) as (int, int))
say(5 as float)
say(3.9 as int)
try {
    let x = "abc" as int
    say(x)
} catch (e) {
    say("cast failed")
}
)");
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out,
        "true\nfalse\ntrue\ntrue\ntrue\ntrue\nfalse\ntrue\n(1, 2)\n5\n3\ncast failed\n");
}

MUZ_TEST(types_optionals_and_null_narrowing) {
    // Reject unguarded access on optional type
    auto bad = runCode(R"(
let name: string? = "muz"
let d: dict<string, int>? = {"a": 1}
say(d.a)
)");
    MUZ_ASSERT(bad.code != 0);

    // Reject initializing non-optional with null
    auto badInit = runCode(R"(let x: int = null)");
    MUZ_ASSERT(badInit.code != 0);

    // Allow safe narrowing with != null, == null, ?., ??
    auto ok = runCode(R"(
fn unwrap_or(x: int?, fallback: int) -> int {
    if (x != null) {
        return x + 10
    }
    return fallback
}
let a: int? = null
let b: int? = 5
say(a ?? 99)
say(b ?? 99)
say(unwrap_or(a, -1))
say(unwrap_or(b, -1))

let d: dict<string, int>? = null
say(d?.a)
let d2: dict<string, int>? = {"a": 77}
say(d2?.a)
)");
    MUZ_ASSERT_EQ(ok.code, 0);
    MUZ_ASSERT_EQ(ok.out, "99\n5\n-1\n15\nnull\n77\n");
}

MUZ_TEST(types_interfaces_explicit_and_structural) {
    // Explicit interface conformance failure caught at compile time
    auto bad = runCode(R"(
interface Greetable {
    fn greet(self) -> string
}
struct Empty : Greetable {
    x: int = 0
}
)");
    MUZ_ASSERT(bad.code != 0);

    // Explicit AND structural conformance work at compile time and runtime
    auto ok = runCode(R"(
interface Area {
    fn area(self) -> float
}

struct Square : Area {
    side: float = 1.0
    fn area(self) -> float {
        return self.side * self.side
    }
}

struct Rect {
    w: float = 2.0
    h: float = 3.0
    fn area(self) -> float {
        return self.w * self.h
    }
}

fn show_area(shape: Area) -> float {
    return shape.area()
}

let s = Square { side: 4.0 }
let r = Rect { w: 5.0, h: 6.0 }
say(show_area(s))
say(show_area(r))
say(s is Area)
say(r is Area)
say(42 is Area)
)");
    MUZ_ASSERT_EQ(ok.code, 0);
    MUZ_ASSERT_EQ(ok.out, "16\n30\ntrue\ntrue\nfalse\n");
}

MUZ_TEST(types_cross_module_exports_and_conformance) {
    std::string geom = R"(
export interface Shape {
    fn area(self) -> float
}

export enum Color {
    Red,
    Green,
    Blue
}

export struct Box : Shape {
    w: float = 1.0
    h: float = 2.0
    fn area(self) -> float {
        return self.w * self.h
    }
}
)";
    std::string main = R"(
import { Shape, Color, Box } from "./geom.muz"

fn print_area(s: Shape) -> float {
    return s.area()
}

let b: Box = Box { w: 3.0, h: 7.0 }
let c: Color = Color.Green
say(print_area(b))
say(b is Shape)
say(c == Color.Green)
say(to_str(c))
)";
    auto res = runFileInTemp(main, {{"geom.muz", geom}});
    MUZ_ASSERT_EQ(res.code, 0);
    MUZ_ASSERT_EQ(res.out, "21\ntrue\ntrue\nColor.Green\n");
}

void registerTypeTests() {
    // Tests self-register via MUZ_TEST static initializers.
}
