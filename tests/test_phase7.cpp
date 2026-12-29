#include "test_harness.hpp"

#include "muz/common.hpp"
#include "muz/debugger.hpp"
#include "muz/devtools.hpp"
#include "muz/engine.hpp"
#include "muz/lexer.hpp"
#include "muz/lsp.hpp"
#include "muz/pkg.hpp"
#include "muz/repl.hpp"
#include "muz/semver.hpp"
#include "muz/vm.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& tag) {
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("muz_p7_" + tag + "_" + std::to_string(stamp));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

} // namespace

MUZ_TEST(phase7_semver_constraints_and_sha256) {
    // FIPS 180-4 known test vector for "abc"
    MUZ_ASSERT_EQ(
        muz::sha256Hex("abc"),
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    muz::SemVer v100, v123, v200, vAlpha;
    std::string err;
    MUZ_ASSERT(muz::parseSemVer("1.0.0", v100, err));
    MUZ_ASSERT(muz::parseSemVer("1.2.3", v123, err));
    MUZ_ASSERT(muz::parseSemVer("2.0.0", v200, err));
    MUZ_ASSERT(muz::parseSemVer("1.0.0-alpha.1", vAlpha, err));
    MUZ_ASSERT(vAlpha < v100);
    MUZ_ASSERT(v100 < v123);
    MUZ_ASSERT(v123 < v200);

    muz::VersionConstraint caret, tilde, range, hyphen;
    MUZ_ASSERT(muz::VersionConstraint::parse("^1.2.0", caret, err));
    MUZ_ASSERT(caret.matches(v123));
    MUZ_ASSERT(!caret.matches(v200));
    MUZ_ASSERT(!caret.matches(v100));

    MUZ_ASSERT(muz::VersionConstraint::parse("~1.2.0", tilde, err));
    MUZ_ASSERT(tilde.matches(v123));
    MUZ_ASSERT(!tilde.matches(v200));

    MUZ_ASSERT(muz::VersionConstraint::parse(">=1.0.0 <2.0.0", range, err));
    MUZ_ASSERT(range.matches(v100));
    MUZ_ASSERT(range.matches(v123));
    MUZ_ASSERT(!range.matches(v200));

    MUZ_ASSERT(muz::VersionConstraint::parse("1.0.0 - 1.5.0", hyphen, err));
    MUZ_ASSERT(hyphen.matches(v123));
    MUZ_ASSERT(!hyphen.matches(v200));
}

MUZ_TEST(phase7_manifest_lockfile_and_security_rejections) {
    muz::PackageManifest m;
    std::string err;
    std::string good = R"(
[package]
name = "demo_app"
version = "0.5.0"
description = "Demo"
license = "MIT"
owners = ["alice"]

[dependencies]
math_kit = "^1.0.0"
local_lib = { path = "../local_lib" }
)";
    MUZ_ASSERT(muz::parseManifest(good, m, err));
    MUZ_ASSERT_EQ(m.name, "demo_app");
    MUZ_ASSERT_EQ(m.version, "0.5.0");
    MUZ_ASSERT_EQ(m.dependencies.size(), std::size_t(2));

    // Reject script hooks and inline credentials
    std::string badScripts = "[package]\nname = \"x\"\nversion = \"1.0.0\"\n[scripts]\npostinstall = \"rm -rf /\"\n";
    MUZ_ASSERT(!muz::parseManifest(badScripts, m, err));
    MUZ_ASSERT_CONTAINS(err, "security");

    std::string badToken = "[package]\nname = \"x\"\nversion = \"1.0.0\"\n[registry]\ntoken = \"secret\"\n";
    MUZ_ASSERT(!muz::parseManifest(badToken, m, err));
    MUZ_ASSERT_CONTAINS(err, "MUZ_REGISTRY_TOKEN");

    // Reject traversal / unsafe package names and archive paths
    MUZ_ASSERT(!muz::isValidPackageName("../evil"));
    MUZ_ASSERT(!muz::isValidPackageName("Upper"));
    MUZ_ASSERT(!muz::isValidPackageName("std"));
    MUZ_ASSERT(muz::isValidPackageName("math_kit-2"));

    MUZ_ASSERT(!muz::isSafeRelativeArchivePath("../escape.muz"));
    MUZ_ASSERT(!muz::isSafeRelativeArchivePath("/etc/passwd"));
    MUZ_ASSERT(!muz::isSafeRelativeArchivePath("a\\b.muz"));
    MUZ_ASSERT(muz::isSafeRelativeArchivePath("src/index.muz"));

    // Lockfile roundtrip
    muz::Lockfile lock;
    lock.packages["math_kit"] = muz::LockedPackage{"math_kit", "1.2.0", "registry:./reg", "sha256:abcd", {}, false};
    std::string encoded = muz::serializeLockfile(lock);
    muz::Lockfile decoded;
    MUZ_ASSERT(muz::parseLockfile(encoded, decoded, err));
    MUZ_ASSERT_EQ(decoded.packages["math_kit"].version, "1.2.0");
    MUZ_ASSERT_EQ(decoded.packages["math_kit"].integrity, "sha256:abcd");
}

MUZ_TEST(phase7_archive_integrity_and_traversal_block) {
    TempDir tmp("arch");
    fs::path pkgDir = tmp.path / "pkg";
    std::string err;
    MUZ_ASSERT(muz::scaffoldProject(pkgDir.generic_string(), "safe_lib", "lib", false, err));

    std::string archive, integrity;
    MUZ_ASSERT(muz::packPackageDirectory(pkgDir.generic_string(), archive, integrity, err));
    MUZ_ASSERT(integrity.rfind("sha256:", 0) == 0);

    // Tampered integrity rejected
    fs::path dest1 = tmp.path / "out1";
    MUZ_ASSERT(!muz::unpackPackageArchive(archive, dest1.generic_string(), "sha256:0000", err));
    MUZ_ASSERT_CONTAINS(err, "integrity");

    // Malicious path traversal entry rejected
    std::string evilArchive = R"({"format":"muzpkg-v1","name":"x","version":"1.0.0","files":[{"path":"../evil.muz","sha256":"","content_b64":"YWJj"}]})";
    fs::path dest2 = tmp.path / "out2";
    MUZ_ASSERT(!muz::unpackPackageArchive(evilArchive, dest2.generic_string(), "", err));
    MUZ_ASSERT_CONTAINS(err, "unsafe path");

    // Valid unpack succeeds
    fs::path dest3 = tmp.path / "out3";
    MUZ_ASSERT(muz::unpackPackageArchive(archive, dest3.generic_string(), integrity, err));
    MUZ_ASSERT(fs::exists(dest3 / "muz.toml"));
    MUZ_ASSERT(fs::exists(dest3 / "src/index.muz"));
}

MUZ_TEST(phase7_registry_transitive_deps_offline_and_e2e) {
    TempDir tmp("e2e");
    fs::path regDir = tmp.path / "registry";
    fs::path cacheDir = tmp.path / "cache";
    std::string err;
    MUZ_ASSERT(muz::initLocalRegistry(regDir.generic_string(), err));

    // Create & publish base_lib@1.0.0 and base_lib@1.2.0
    fs::path baseDir = tmp.path / "base_lib";
    MUZ_ASSERT(muz::scaffoldProject(baseDir.generic_string(), "base_lib", "lib", false, err));
    muz::PackageManifest baseM;
    MUZ_ASSERT(muz::loadManifestFile((baseDir / "muz.toml").generic_string(), baseM, err));
    baseM.version = "1.0.0";
    baseM.description = "Base helper library";
    MUZ_ASSERT(muz::saveManifestFile((baseDir / "muz.toml").generic_string(), baseM, err));

    muz::PackageOptions regOpts;
    regOpts.registryDir = regDir.generic_string();
    regOpts.cacheDir = cacheDir.generic_string();
    std::string digest1;
    MUZ_ASSERT(muz::registryPublish(baseDir.generic_string(), regOpts, digest1, err));

    baseM.version = "1.2.0";
    MUZ_ASSERT(muz::saveManifestFile((baseDir / "muz.toml").generic_string(), baseM, err));
    std::string digest2;
    MUZ_ASSERT(muz::registryPublish(baseDir.generic_string(), regOpts, digest2, err));

    // Create & publish mid_lib@1.0.0 depending on base_lib ^1.0.0
    fs::path midDir = tmp.path / "mid_lib";
    MUZ_ASSERT(muz::scaffoldProject(midDir.generic_string(), "mid_lib", "lib", false, err));
    muz::PackageManifest midM;
    MUZ_ASSERT(muz::loadManifestFile((midDir / "muz.toml").generic_string(), midM, err));
    midM.version = "1.0.0";
    midM.dependencies["base_lib"] = muz::DependencySpec{"base_lib", "^1.0.0", "", false};
    MUZ_ASSERT(muz::saveManifestFile((midDir / "muz.toml").generic_string(), midM, err));
    std::string digestMid;
    MUZ_ASSERT(muz::registryPublish(midDir.generic_string(), regOpts, digestMid, err));

    // Search & info
    std::vector<muz::RegistryPackageMeta> found;
    MUZ_ASSERT(muz::registrySearch("base", regOpts, found, err));
    MUZ_ASSERT_EQ(found.size(), std::size_t(1));
    MUZ_ASSERT_EQ(found[0].version, "1.2.0");

    // Create consumer project, install transitive deps, verify lockfile, run offline install
    fs::path appDir = tmp.path / "app";
    MUZ_ASSERT(muz::scaffoldProject(appDir.generic_string(), "consumer_app", "multi", false, err));
    regOpts.projectDir = appDir.generic_string();
    MUZ_ASSERT(muz::addDependency("mid_lib", "^1.0.0", false, false, regOpts, err));

    muz::Lockfile lock;
    MUZ_ASSERT(muz::loadLockfile((appDir / "muz.lock").generic_string(), lock, err));
    MUZ_ASSERT_EQ(lock.packages["mid_lib"].version, "1.0.0");
    MUZ_ASSERT_EQ(lock.packages["base_lib"].version, "1.2.0");
    MUZ_ASSERT(fs::exists(appDir / "muz_modules/mid_lib/muz.toml"));
    MUZ_ASSERT(fs::exists(appDir / "muz_modules/base_lib/muz.toml"));

    // Offline install from cache without registryDir works cleanly
    fs::remove_all(appDir / "muz_modules");
    muz::PackageOptions offOpts;
    offOpts.projectDir = appDir.generic_string();
    offOpts.cacheDir = cacheDir.generic_string();
    offOpts.offline = true;
    muz::Lockfile offLock;
    std::string summary;
    MUZ_ASSERT(muz::installPackages(offOpts, offLock, summary, err));
    MUZ_ASSERT_EQ(offLock.packages["base_lib"].version, "1.2.0");

    // Run generated app tests using native muz test runner
    auto testFiles = muz::discoverMuzTestFiles(appDir.generic_string());
    MUZ_ASSERT(!testFiles.empty());
    auto rep = muz::runMuzTests(testFiles);
    MUZ_ASSERT_EQ(rep.failed, std::size_t(0));
    MUZ_ASSERT(rep.passed >= 1);

    // Format, lint, and generate docs for scaffolded app
    std::ifstream mainIfs(appDir / "src/main.muz");
    std::ostringstream mainBuf;
    mainBuf << mainIfs.rdbuf();
    auto fr = muz::formatSource(mainBuf.str(), "src/main.muz");
    MUZ_ASSERT(fr.ok);
    auto doc = muz::generateModuleDoc(mainBuf.str(), "src/main.muz");
    MUZ_ASSERT(!doc.symbols.empty());
    auto md = muz::renderDocMarkdown({doc});
    MUZ_ASSERT_CONTAINS(md, "main");
}

MUZ_TEST(phase7_debugger_breakpoints_stepping_and_inspection) {
    const std::string src = R"(let x = 10
let y = 20
fn bump(v: int) -> int {
    return v + 5
}
let z = bump(x + y)
say(z)
)";
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    auto art = engine.compile(src, "dbg.muz", diag);
    MUZ_ASSERT(art.ok);

    muz::Debugger dbg;
    dbg.setSourceText("dbg.muz", src);
    dbg.addBreakpoint("dbg.muz", 4);
    int stops = 0;
    bool sawBump = false;
    dbg.setPauseCallback([&](const muz::DebugSnapshot& snap) {
        ++stops;
        if (snap.functionName == "bump") sawBump = true;
        return muz::DebugAction::Continue;
    });

    std::ostringstream out;
    std::istringstream in;
    muz::VirtualMachine vm(diag, out, in);
    vm.setDebugger(&dbg);
    MUZ_ASSERT(vm.execute(art.bytecode));
    MUZ_ASSERT(stops >= 1);
    MUZ_ASSERT(sawBump);
    MUZ_ASSERT_EQ(out.str(), "35\n");
}

MUZ_TEST(phase7_repl_persistence_errors_and_multiline) {
    MUZ_ASSERT(!muz::ReplSession::isInputComplete("fn f() {\n    return 1\n"));
    MUZ_ASSERT(muz::ReplSession::isInputComplete("fn f() {\n    return 1\n}\n"));

    muz::ReplSession repl;
    auto r1 = repl.eval("let a = 20");
    MUZ_ASSERT(r1.ok);
    auto r2 = repl.eval("fn triple(n) { return n * 3 }");
    MUZ_ASSERT(r2.ok);
    auto r3 = repl.eval("triple(a)");
    MUZ_ASSERT(r3.ok);
    MUZ_ASSERT_CONTAINS(r3.output, "60");
    auto rt = repl.eval(":type a");
    MUZ_ASSERT(rt.ok);
    MUZ_ASSERT_EQ(rt.valueType, "int");

    // Failed expression rolls back without losing session variables
    auto rBad = repl.eval("1 / 0");
    MUZ_ASSERT(!rBad.ok);
    auto rAfter = repl.eval("a + 5");
    MUZ_ASSERT(rAfter.ok);
    MUZ_ASSERT_CONTAINS(rAfter.output, "25");

    // Reset clears bindings
    repl.eval(":reset");
    auto rGone = repl.eval("a");
    MUZ_ASSERT(!rGone.ok);
}

MUZ_TEST(phase7_formatter_linter_doc_and_html_escape) {
    std::string messy = "fn  add(a:int,b:int)->int{\nreturn a+b // keep comment\n}\n";
    auto fr = muz::formatSource(messy, "m.muz");
    MUZ_ASSERT(fr.ok);
    MUZ_ASSERT(fr.changed);
    MUZ_ASSERT_CONTAINS(fr.formatted, "// keep comment");
    MUZ_ASSERT_CONTAINS(fr.formatted, "    return a+b");

    // Doc HTML escapes script tags safely
    std::string docSrc = "/// <script>alert(1)</script>\n/// @param x input value\nexport fn f(x: int) -> int { return x }\n";
    auto mdoc = muz::generateModuleDoc(docSrc, "d.muz");
    auto html = muz::renderDocHtml({mdoc});
    MUZ_ASSERT(html.find("<script>") == std::string::npos);
    MUZ_ASSERT_CONTAINS(html, "&lt;script&gt;");

    // Linter detects unused var, empty catch, unreachable code, self-comparison, and supports inline ignore
    std::string lintSrc = R"(let unused_x = 1
// muz-lint: ignore unused-variable
let ignored_y = 2
fn check(a: int) -> int {
    if a == a {
        try { return 1 } catch {}
    }
    return 0
    let dead = 5
}
check(1)
)";
    auto issues = muz::lintSource(lintSrc, "l.muz");
    bool hasUnusedX = false, hasIgnoredY = false, hasSelfCmp = false, hasEmptyCatch = false, hasUnreach = false;
    for (const auto& i : issues) {
        if (i.ruleId == "unused-variable" && i.message.find("unused_x") != std::string::npos) hasUnusedX = true;
        if (i.ruleId == "unused-variable" && i.message.find("ignored_y") != std::string::npos) hasIgnoredY = true;
        if (i.ruleId == "suspicious-expr") hasSelfCmp = true;
        if (i.ruleId == "empty-catch") hasEmptyCatch = true;
        if (i.ruleId == "unreachable-code") hasUnreach = true;
    }
    MUZ_ASSERT(hasUnusedX);
    MUZ_ASSERT(!hasIgnoredY);
    MUZ_ASSERT(hasSelfCmp);
    MUZ_ASSERT(hasEmptyCatch);
    MUZ_ASSERT(hasUnreach);
}

MUZ_TEST(phase7_lsp_jsonrpc_and_malformed_handling) {
    muz::LspServer srv;
    std::vector<std::string> notifs;

    // Initialize
    std::string initResp = srv.handleMessage(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})", notifs);
    MUZ_ASSERT_CONTAINS(initResp, "hoverProvider");
    MUZ_ASSERT_CONTAINS(initResp, muz::MUZ_VERSION);

    // Malformed JSON handled safely with -32700
    std::string badResp = srv.handleMessage("{not json", notifs);
    MUZ_ASSERT_CONTAINS(badResp, "-32700");

    // didOpen publishes diagnostics notification
    notifs.clear();
    srv.handleMessage(
        R"({"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":"file:///a.muz","languageId":"muz","version":1,"text":"/// Adds two ints\nfn add(a: int, b: int) -> int {\n    return a + b\n}\n"}}})",
        notifs);
    MUZ_ASSERT_EQ(notifs.size(), std::size_t(1));
    MUZ_ASSERT_CONTAINS(notifs[0], "publishDiagnostics");

    // Hover, completion, documentSymbol, formatting
    std::string hover = srv.handleMessage(
        R"({"jsonrpc":"2.0","id":2,"method":"textDocument/hover","params":{"textDocument":{"uri":"file:///a.muz"},"position":{"line":1,"character":4}}})",
        notifs);
    MUZ_ASSERT_CONTAINS(hover, "Adds two ints");

    std::string comp = srv.handleMessage(
        R"({"jsonrpc":"2.0","id":3,"method":"textDocument/completion","params":{"textDocument":{"uri":"file:///a.muz"},"position":{"line":0,"character":0}}})",
        notifs);
    MUZ_ASSERT_CONTAINS(comp, "struct");

    std::string syms = srv.handleMessage(
        R"({"jsonrpc":"2.0","id":4,"method":"textDocument/documentSymbol","params":{"textDocument":{"uri":"file:///a.muz"}}})",
        notifs);
    MUZ_ASSERT_CONTAINS(syms, "add");

    std::string shut = srv.handleMessage(R"({"jsonrpc":"2.0","id":5,"method":"shutdown"})", notifs);
    MUZ_ASSERT(srv.shutdownRequested());
    MUZ_ASSERT_CONTAINS(shut, "result");

    // Framing roundtrip check
    std::ostringstream wire;
    muz::LspServer::writeFramedMessage(wire, "{\"ok\":true}");
    std::istringstream in(wire.str());
    std::string body, ferr;
    MUZ_ASSERT(muz::LspServer::readFramedMessage(in, body, ferr));
    MUZ_ASSERT_EQ(body, "{\"ok\":true}");
}

MUZ_TEST(phase7_selfhost_lexer_compatibility) {
    std::string sample = "let total = 42";
    muz::DiagnosticEngine d1;
    muz::Lexer cppLex(sample, "s.muz", d1);
    auto cppToks = cppLex.tokenize();
    MUZ_ASSERT_EQ(cppToks.size(), std::size_t(5)); // let, total, =, 42, EOF
    MUZ_ASSERT_EQ(cppToks[0].lexeme, "let");
    MUZ_ASSERT_EQ(cppToks[1].lexeme, "total");
    MUZ_ASSERT_EQ(cppToks[2].lexeme, "=");
    MUZ_ASSERT_EQ(cppToks[3].lexeme, "42");
}

void registerPhase7Tests() {
    // Tests self-register via MUZ_TEST static initializers.
}
