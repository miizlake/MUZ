#include "test_harness.hpp"

#include "muz/common.hpp"
#include "muz/engine.hpp"
#include "muz/module.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path path;

    explicit TempDir(const std::string& tag) {
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("muz_mod_test_" + tag + "_" + std::to_string(stamp));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }

    fs::path writeFile(const std::string& rel, const std::string& content) const {
        fs::path full = path / rel;
        fs::create_directories(full.parent_path());
        std::ofstream ofs(full, std::ios::binary);
        ofs << content;
        ofs.close();
        return full;
    }
};

struct RunResult {
    int exitCode = -1;
    std::string stdoutText;
    std::string diagText;
};

RunResult runProject(const fs::path& entry, const muz::RuntimePolicy& policy = {}) {
    muz::MuzEngine engine;
    engine.setPolicy(policy);
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    int code = engine.runFile(entry.string(), diag, out);
    std::ostringstream err;
    diag.printAll(err);
    return RunResult{code, out.str(), err.str()};
}

RunResult checkProject(const fs::path& entry, const muz::RuntimePolicy& policy = {}) {
    muz::MuzEngine engine;
    engine.setPolicy(policy);
    muz::DiagnosticEngine diag;
    auto artifacts = engine.checkFile(entry.string(), diag);
    std::ostringstream err;
    diag.printAll(err);
    return RunResult{artifacts.ok ? 0 : 2, "", err.str()};
}

} // namespace

MUZ_TEST(modules_whole_import_and_member_access) {
    TempDir dir("whole");
    dir.writeFile("math_utils.muz", R"(
export const FACTOR = 10
export fn double(x) {
    return x * 2
}
private fn secret(x) {
    return x + 999
}
)");
    auto entry = dir.writeFile("main.muz", R"(
import "./math_utils" as mu
say(mu.FACTOR)
say(mu.double(21))
let m = mu
say(m["FACTOR"])
say(m["double"](5))
)");
    auto res = runProject(entry);
    MUZ_ASSERT_EQ(res.exitCode, 0);
    MUZ_ASSERT_EQ(res.stdoutText, "10\n42\n10\n10\n");
}

MUZ_TEST(modules_selective_imports_and_aliases) {
    TempDir dir("selective");
    dir.writeFile("helpers.muz", R"(
export const GREETING = "hello"
export fn add(a, b) { return a + b }
export fn sub(a, b) { return a - b }
)");
    auto entry = dir.writeFile("main.muz", R"(
import { GREETING, add as plus, sub } from "./helpers"
say(GREETING)
say(plus(10, 5))
say(sub(10, 3))
)");
    auto res = runProject(entry);
    MUZ_ASSERT_EQ(res.exitCode, 0);
    MUZ_ASSERT_EQ(res.stdoutText, "hello\n15\n7\n");
}

MUZ_TEST(modules_export_list_syntax) {
    TempDir dir("export_list");
    dir.writeFile("lib.muz", R"(
let count = 5
const TAG = "v1"
fn inc() {
    count = count + 1
    return count
}
fn hidden() {
    return 123
}
export { count, TAG, inc }
)");
    auto entry = dir.writeFile("main.muz", R"(
import "./lib" as lib
say(lib.TAG)
say(lib.count)
say(lib.inc())
say(lib.count)
)");
    auto res = runProject(entry);
    MUZ_ASSERT_EQ(res.exitCode, 0);
    MUZ_ASSERT_EQ(res.stdoutText, "v1\n5\n6\n6\n");
}

MUZ_TEST(modules_private_visibility_enforced) {
    TempDir dir("private");
    dir.writeFile("secret.muz", R"(
private const KEY = "top-secret"
private fn internal() { return 42 }
export fn public_fn() { return internal() }
)");
    auto entry1 = dir.writeFile("main1.muz", R"(
import "./secret" as s
say(s.KEY)
)");
    auto res1 = checkProject(entry1);
    MUZ_ASSERT_EQ(res1.exitCode, 2);
    MUZ_ASSERT_CONTAINS(res1.diagText, "private");

    auto entry2 = dir.writeFile("main2.muz", R"(
import { internal } from "./secret"
say(internal())
)");
    auto res2 = checkProject(entry2);
    MUZ_ASSERT_EQ(res2.exitCode, 2);
    MUZ_ASSERT_CONTAINS(res2.diagText, "private");

    auto entry3 = dir.writeFile("main3.muz", R"(
import { public_fn } from "./secret"
say(public_fn())
)");
    auto res3 = runProject(entry3);
    MUZ_ASSERT_EQ(res3.exitCode, 0);
    MUZ_ASSERT_EQ(res3.stdoutText, "42\n");
}

MUZ_TEST(modules_export_private_rejected) {
    TempDir dir("exp_priv");
    auto entry = dir.writeFile("bad.muz", R"(
private let x = 1
export { x }
)");
    auto res = checkProject(entry);
    MUZ_ASSERT_EQ(res.exitCode, 2);
    MUZ_ASSERT_CONTAINS(res.diagText, "private");
}

MUZ_TEST(modules_cannot_reassign_imported_or_mutate_namespace) {
    TempDir dir("readonly");
    dir.writeFile("mod.muz", R"(
export let x = 10
)");
    auto entry1 = dir.writeFile("main1.muz", R"(
import { x } from "./mod"
x = 20
)");
    auto r1 = checkProject(entry1);
    MUZ_ASSERT_EQ(r1.exitCode, 2);
    MUZ_ASSERT_CONTAINS(r1.diagText, "imported");

    auto entry2 = dir.writeFile("main2.muz", R"(
import "./mod" as m
m.x = 20
)");
    auto r2 = checkProject(entry2);
    MUZ_ASSERT_EQ(r2.exitCode, 2);
    MUZ_ASSERT_CONTAINS(r2.diagText, "mutate");
}

MUZ_TEST(modules_diamond_init_once_and_shared_state) {
    TempDir dir("diamond");
    dir.writeFile("shared.muz", R"(
say("INIT shared")
export let counter = 0
export fn bump() {
    counter += 1
    return counter
}
)");
    dir.writeFile("a.muz", R"(
import "./shared" as s
export fn bump_a() { return s.bump() }
)");
    dir.writeFile("b.muz", R"(
import { bump, counter } from "./shared"
export fn bump_b() { return bump() }
export fn read_b() { return counter }
)");
    auto entry = dir.writeFile("main.muz", R"(
import "./a" as a
import "./b" as b
import "./shared" as s
say(a.bump_a())
say(b.bump_b())
say(b.read_b())
say(s.counter)
)");
    auto res = runProject(entry);
    MUZ_ASSERT_EQ(res.exitCode, 0);
    MUZ_ASSERT_EQ(res.stdoutText, "INIT shared\n1\n2\n2\n2\n");
}

MUZ_TEST(modules_closures_and_exceptions_across_modules) {
    TempDir dir("closures_exc");
    dir.writeFile("closures.muz", R"(
export fn make_adder(base) {
    return fn(delta) {
        return base + delta
    }
}
export fn risky(x) {
    if (x < 0) {
        throw "negative input"
    }
    return x * 2
}
)");
    auto entry = dir.writeFile("main.muz", R"(
import { make_adder, risky } from "./closures"
let add10 = make_adder(10)
say(add10(7))
try {
    say(risky(-1))
} catch (err) {
    say("caught: " + err)
}
say(risky(6))
)");
    auto res = runProject(entry);
    MUZ_ASSERT_EQ(res.exitCode, 0);
    MUZ_ASSERT_EQ(res.stdoutText, "17\ncaught: negative input\n12\n");
}

MUZ_TEST(modules_circular_dependency_detected) {
    TempDir dir("cycle2");
    dir.writeFile("a.muz", R"(
import "./b" as b
export fn fa() { return 1 }
)");
    dir.writeFile("b.muz", R"(
import "./a" as a
export fn fb() { return 2 }
)");
    auto entry = dir.writeFile("main.muz", R"(
import "./a" as a
say(a.fa())
)");
    auto res = checkProject(entry);
    MUZ_ASSERT_EQ(res.exitCode, 2);
    MUZ_ASSERT_CONTAINS(res.diagText, "Circular");
    MUZ_ASSERT_CONTAINS(res.diagText, "a.muz");
    MUZ_ASSERT_CONTAINS(res.diagText, "b.muz");
}

MUZ_TEST(modules_three_node_cycle_detected) {
    TempDir dir("cycle3");
    dir.writeFile("a.muz", "import \"./b\" as b\nexport const A = 1\n");
    dir.writeFile("b.muz", "import \"./c\" as c\nexport const B = 2\n");
    dir.writeFile("c.muz", "import \"./a\" as a\nexport const C = 3\n");
    auto entry = dir.writeFile("main.muz", "import \"./a\" as a\nsay(a.A)\n");
    auto res = checkProject(entry);
    MUZ_ASSERT_EQ(res.exitCode, 2);
    MUZ_ASSERT_CONTAINS(res.diagText, "Circular");
    MUZ_ASSERT_CONTAINS(res.diagText, "a.muz");
    MUZ_ASSERT_CONTAINS(res.diagText, "b.muz");
    MUZ_ASSERT_CONTAINS(res.diagText, "c.muz");
}

MUZ_TEST(modules_missing_and_traversal_rejected) {
    TempDir outer("outer");
    TempDir proj("proj");
    outer.writeFile("outside.muz", "export const BAD = 1\n");

    auto missing = proj.writeFile("missing.muz", "import \"./nope\" as n\n");
    auto rMissing = checkProject(missing);
    MUZ_ASSERT_EQ(rMissing.exitCode, 2);
    MUZ_ASSERT_CONTAINS(rMissing.diagText, "not found");

    auto absEntry = proj.writeFile("abs.muz", "import \"/etc/passwd\" as p\n");
    auto rAbs = checkProject(absEntry);
    MUZ_ASSERT_EQ(rAbs.exitCode, 2);
    MUZ_ASSERT_CONTAINS(rAbs.diagText, "Absolute");

    auto relEscape = proj.writeFile("escape.muz",
        "import \"../" + outer.path.filename().string() + "/outside\" as o\n");
    auto rEsc = checkProject(relEscape);
    MUZ_ASSERT_EQ(rEsc.exitCode, 2);
    MUZ_ASSERT_CONTAINS(rEsc.diagText, "escapes");
}

MUZ_TEST(modules_search_path_and_index_muz_resolution) {
    TempDir proj("proj_sp");
    TempDir lib("lib_sp");
    lib.writeFile("pkg/index.muz", R"(
export const NAME = "pkg-index"
export fn greet(who) { return "hi " + who }
)");
    lib.writeFile("util.muz", "export const VAL = 99\n");
    auto entry = proj.writeFile("main.muz", R"(
import "pkg" as pkg
import { VAL } from "util"
say(pkg.NAME)
say(pkg.greet("muz"))
say(VAL)
)");
    muz::RuntimePolicy policy;
    policy.addModuleSearchPath(lib.path.string());
    auto res = runProject(entry, policy);
    MUZ_ASSERT_EQ(res.exitCode, 0);
    MUZ_ASSERT_EQ(res.stdoutText, "pkg-index\nhi muz\n99\n");
}

MUZ_TEST(modules_failed_init_propagates_cleanly) {
    TempDir dir("fail_init");
    dir.writeFile("boom.muz", R"(
export const X = 1
throw "init exploded"
)");
    auto entry = dir.writeFile("main.muz", R"(
import "./boom" as boom
say(boom.X)
)");
    auto res = runProject(entry);
    MUZ_ASSERT_EQ(res.exitCode, 3);
    MUZ_ASSERT_CONTAINS(res.diagText, "init exploded");
}

MUZ_TEST(modules_arity_and_import_location_checks) {
    TempDir dir("arity_loc");
    dir.writeFile("m.muz", "export fn pair(a, b) { return a + b }\n");
    auto badArity = dir.writeFile("bad_arity.muz", R"(
import "./m" as m
say(m.pair(1))
)");
    auto r1 = checkProject(badArity);
    MUZ_ASSERT_EQ(r1.exitCode, 2);
    MUZ_ASSERT_CONTAINS(r1.diagText, "expects 2");

    auto badImportScope = dir.writeFile("bad_scope.muz", R"(
fn f() {
    import "./m" as m
}
)");
    auto r2 = checkProject(badImportScope);
    MUZ_ASSERT_EQ(r2.exitCode, 2);
    MUZ_ASSERT_CONTAINS(r2.diagText, "top level");
}

MUZ_TEST(modules_source_file_diagnostics_and_trace) {
    TempDir dir("diag_trace");
    dir.writeFile("sub/bad.muz", "let x = 1\nlet x = 2\n");
    auto entry = dir.writeFile("main.muz", "import \"./sub/bad\" as b\n");

    muz::RuntimePolicy policy;
    policy.traceModules = true;
    muz::DiagnosticEngine diag;
    std::ostringstream trace;
    muz::ModuleLoader loader(policy, diag, trace);
    auto res = loader.loadAndCheck(entry.string());
    MUZ_ASSERT(!res.ok);
    MUZ_ASSERT_CONTAINS(trace.str(), "sub/bad.muz");

    std::ostringstream err;
    diag.printAll(err);
    MUZ_ASSERT_CONTAINS(err.str(), "sub/bad.muz:2:");
}

MUZ_TEST(modules_std_imports_work_in_memory) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    int code = engine.run(R"(
import "std/math" as math
import { PI, sin } from "std/math"
say(round(math.sqrt(144)))
say(round(sin(PI / 2) * 100))
)", "<mem>", diag, out);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT_EQ(out.str(), "12\n100\n");
}

MUZ_TEST(modules_std_selective_inside_functions_and_closures) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    int code = engine.run(R"(
import { PI, hypot } from "std/math"
fn make_norm(scale) {
    return fn(x, y) {
        return hypot(x, y) * scale + round(PI)
    }
}
let norm = make_norm(2)
say(norm(3, 4))
)", "<mem>", diag, out);
    MUZ_ASSERT_EQ(code, 0);
    MUZ_ASSERT_EQ(out.str(), "13\n");
}

void registerModuleTests() {
    // Tests self-register via MUZ_TEST static initializers.
}
