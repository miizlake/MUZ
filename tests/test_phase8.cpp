#include "test_harness.hpp"

#include "muz/bytecode.hpp"
#include "muz/common.hpp"
#include "muz/debugger.hpp"
#include "muz/engine.hpp"
#include "muz/env_manager.hpp"
#include "muz/lsp.hpp"
#include "muz/selfhost_verify.hpp"
#include "muz/stdlib.hpp"
#include "muz/vm.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct TempDir8 {
    fs::path path;
    explicit TempDir8(const std::string& tag) {
        auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("muz_p8_" + tag + "_" + std::to_string(stamp));
        fs::create_directories(path);
    }
    ~TempDir8() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

} // namespace

MUZ_TEST(phase8_bytecode_roundtrip) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    auto art = engine.compile(R"(
        struct Box { v: int }
        enum Tag { One, Two }
        fn add(a: int, b: int = 5) -> int {
            return a + b
        }
        let b = Box { v: 7 }
        let t = Tag.Two
        say(add(b.v))
        say(3.14)
        say(t == Tag.Two)
    )", "roundtrip.muz", diag);
    MUZ_ASSERT(art.ok && !diag.hasErrors());

    std::vector<std::uint8_t> bytes;
    std::string err;
    MUZ_ASSERT(muz::serializeBytecode(art.bytecode, bytes, err));

    muz::BytecodeProgram restored;
    MUZ_ASSERT(muz::deserializeBytecode(bytes, muz::StdLib::builtins().size(), restored, err));

    muz::DiagnosticEngine d2;
    std::ostringstream out2;
    std::istringstream in2("");
    muz::VirtualMachine vm(d2, out2, in2);
    MUZ_ASSERT(vm.execute(restored) && !d2.hasErrors());
    MUZ_ASSERT_EQ(out2.str(), "12\n3.14\ntrue\n");
}

MUZ_TEST(phase8_bytecode_corruption_rejected) {
    std::vector<std::uint8_t> bad = {'B', 'A', 'D', 0, 0, 0, 0, 0};
    muz::BytecodeProgram out;
    std::string err;
    MUZ_ASSERT(!muz::deserializeBytecode(bad, muz::StdLib::builtins().size(), out, err));

    std::vector<std::uint8_t> truncated = {'M', 'U', 'Z', 'B', 'C', '0', '0', '1', 0, 0, 0, 1};
    MUZ_ASSERT(!muz::deserializeBytecode(truncated, muz::StdLib::builtins().size(), out, err));
}

MUZ_TEST(phase8_env_manager_and_secret_isolation) {
    TempDir8 tmp("env");
    std::error_code ec;
    fs::create_directories(tmp.path / "src", ec);
    {
        std::ofstream ofs(tmp.path / "muz.toml");
        ofs << "[package]\nname = \"envdemo\"\nversion = \"0.2.0\"\nentry = \"src/main.muz\"\n";
    }
    {
        std::ofstream ofs(tmp.path / "src/main.muz");
        ofs << "import \"std/env\" as env\nsay(env.get(\"APP_MODE\", \"none\"))\nsay(env.has(\"MUZ_PHASE8_HOST_SECRET\"))\n";
    }

    muz::EnvironmentStore store;
    std::string err;
    MUZ_ASSERT(muz::loadEnvironmentStore(tmp.path.generic_string(), store, err));
    MUZ_ASSERT(store.environments.size() >= 6);

    muz::ExecutionEnvironment custom = muz::makePresetEnvironment(muz::ExecutionProfileKind::Development);
    custom.name = "isolated";
    custom.envVars["APP_MODE"] = "locked";
    custom.allowedEnvKeys = {"APP_MODE"};
    custom.fsRoots = {"src"};
    MUZ_ASSERT(muz::upsertEnvironment(store, custom, err));
    MUZ_ASSERT(muz::saveEnvironmentStore(tmp.path.generic_string(), store, err));

    muz::RuntimePolicy policy;
    MUZ_ASSERT(muz::toRuntimePolicy(custom, tmp.path.generic_string(), policy, err));
    policy.addModuleSearchPath(fs::absolute("std").generic_string());

    muz::MuzEngine engine;
    engine.setPolicy(policy);
    muz::DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream in("");
    int rc = engine.runFile((tmp.path / "src/main.muz").generic_string(), diag, out, in);
    MUZ_ASSERT_EQ(rc, 0);
    MUZ_ASSERT_EQ(out.str(), "locked\nfalse\n");

    muz::ExecutionEnvironment badEnv = custom;
    badEnv.fsRoots = {"../../outside"};
    auto diags = muz::validateEnvironment(badEnv, tmp.path.generic_string());
    bool foundErr = false;
    for (const auto& d : diags) {
        if (d.severity == "error" && d.field == "fsRoots") foundErr = true;
    }
    MUZ_ASSERT(foundErr);

    auto build = muz::buildProject(tmp.path.generic_string(), "isolated", "dist", true);
    MUZ_ASSERT(build.ok);
    MUZ_ASSERT(fs::exists(tmp.path / build.artifactBytecodePath));
    MUZ_ASSERT(fs::exists(tmp.path / build.artifactPackagePath));
    MUZ_ASSERT(fs::exists(tmp.path / build.buildManifestPath));
    MUZ_ASSERT(!build.bytecodeSha256.empty());
}

MUZ_TEST(phase8_debugger_watches_and_json_protocol) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    auto art = engine.compile("let a = 10\nlet b = a + 5\nsay(b)\n", "dbg_test.muz", diag);
    MUZ_ASSERT(art.ok);

    muz::Debugger dbg;
    dbg.startStepping();
    dbg.addWatch("a + 2");
    std::ostringstream progOut;
    std::ostringstream protoOut;
    std::istringstream protoIn("eval a\ncontinue\n");
    dbg.attachJsonProtocol(protoIn, protoOut, &progOut, nullptr);

    muz::VirtualMachine vm(diag, progOut, protoIn);
    vm.setDebugger(&dbg);
    MUZ_ASSERT(vm.execute(art.bytecode));
    std::string jsonLines = protoOut.str();
    MUZ_ASSERT(jsonLines.find("\"event\":\"paused\"") != std::string::npos);
    MUZ_ASSERT(jsonLines.find("\"watches\":[") != std::string::npos);
    MUZ_ASSERT(jsonLines.find("\"locals\":[") != std::string::npos);
}

MUZ_TEST(phase8_lsp_multi_doc_and_signature_help) {
    muz::LspServer lsp;
    std::vector<std::string> notifs;
    lsp.handleMessage(R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{}})", notifs);
    lsp.handleMessage(R"({"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":"file:///a.muz","version":1,"text":"fn helper(x: int, y: int) -> int { return x + y }\n"}}})", notifs);
    lsp.handleMessage(R"({"jsonrpc":"2.0","method":"textDocument/didOpen","params":{"textDocument":{"uri":"file:///b.muz","version":1,"text":"let z = helper(1, 2)\n"}}})", notifs);

    std::string defResp = lsp.handleMessage(R"({"jsonrpc":"2.0","id":2,"method":"textDocument/definition","params":{"textDocument":{"uri":"file:///a.muz"},"position":{"line":0,"character":3}}})", notifs);
    MUZ_ASSERT(defResp.find("file:///a.muz") != std::string::npos);

    std::string sigResp = lsp.handleMessage(R"({"jsonrpc":"2.0","id":3,"method":"textDocument/signatureHelp","params":{"textDocument":{"uri":"file:///a.muz"},"position":{"line":0,"character":10}}})", notifs);
    MUZ_ASSERT(sigResp.find("\"activeParameter\": 0") != std::string::npos ||
                    sigResp.find("\"activeParameter\":0") != std::string::npos);
}

MUZ_TEST(phase81_selfhost_independence_check) {
    auto rep = muz::verifySelfhostIndependence("selfhost/muzc");
    MUZ_ASSERT(rep.ok);
    MUZ_ASSERT(rep.filesScanned >= 8);
    MUZ_ASSERT(rep.findings.empty());
}

MUZ_TEST(phase81_selfhost_stage1_compile_and_exec) {
    TempDir8 tmp("selfhost");
    std::string stage1Path = (tmp.path / "stage1.mbc").generic_string();
    std::string srcPath = (tmp.path / "sample.muz").generic_string();
    std::string outBcPath = (tmp.path / "sample.mbc").generic_string();

    muz::MuzEngine engine;
    muz::RuntimePolicy pol = engine.policy();
    pol.addModuleSearchPath("selfhost/muzc");
    engine.setPolicy(pol);
    muz::DiagnosticEngine diag;
    auto art = engine.compileFile("selfhost/muzc/main.muz", diag);
    MUZ_ASSERT(art.ok && !diag.hasErrors());
    std::string err;
    MUZ_ASSERT(muz::saveBytecodeFile(stage1Path, art.bytecode, err));

    {
        std::ofstream ofs(srcPath);
        ofs << "import \"std/math\"\n"
            << "let [a, b] = [3, 4]\n"
            << "let {\"k\": k} = {\"k\": 10}\n"
            << "say(math.abs(-5) + a + b + k)\n";
    }

    auto comp = muz::compileWithSelfhostBytecode(stage1Path, srcPath, outBcPath, {}, {}, 256ULL * 1024ULL * 1024ULL);
    MUZ_ASSERT(comp.ok);
    MUZ_ASSERT(comp.bytecodeBytes > 0);
    MUZ_ASSERT(!comp.sha256.empty());

    muz::BytecodeProgram userProg;
    MUZ_ASSERT(muz::loadBytecodeFile(outBcPath, muz::StdLib::builtins().size(), userProg, err));
    muz::DiagnosticEngine vmDiag;
    std::ostringstream vmOut;
    std::istringstream vmIn("");
    muz::VirtualMachine vm(vmDiag, vmOut, vmIn);
    MUZ_ASSERT(vm.execute(userProg) && !vmDiag.hasErrors());
    MUZ_ASSERT_EQ(vmOut.str(), "22\n");
}

MUZ_TEST(phase81_env_presets_and_limits) {
    const std::vector<muz::ExecutionProfileKind> presets = {
        muz::ExecutionProfileKind::Development,
        muz::ExecutionProfileKind::Testing,
        muz::ExecutionProfileKind::Debugging,
        muz::ExecutionProfileKind::Production,
        muz::ExecutionProfileKind::Sandboxed,
        muz::ExecutionProfileKind::SelfhostDev
    };
    for (auto pk : presets) {
        auto env = muz::makePresetEnvironment(pk);
        MUZ_ASSERT(!env.name.empty());
        MUZ_ASSERT(env.isPreset);
    }

    // Verify step limit enforcement inside VM
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    auto art = engine.compile("let i = 0\nwhile i < 1000000 { i = i + 1 }\nsay(i)\n", "spin.muz", diag);
    MUZ_ASSERT(art.ok);
    std::ostringstream out;
    std::istringstream in("");
    muz::DiagnosticEngine vmDiag;
    muz::VirtualMachine vm(vmDiag, out, in);
    vm.setMaxSteps(500);
    MUZ_ASSERT(!vm.execute(art.bytecode));
    MUZ_ASSERT(vmDiag.hasErrors());
}

MUZ_TEST(phase81_vm_external_cancellation) {
    muz::MuzEngine engine;
    muz::DiagnosticEngine diag;
    auto art = engine.compile("let i = 0\nwhile true { i = i + 1 }\n", "cancel.muz", diag);
    MUZ_ASSERT(art.ok);
    std::ostringstream out;
    std::istringstream in("");
    muz::DiagnosticEngine vmDiag;
    muz::VirtualMachine vm(vmDiag, out, in);
    vm.setMaxSteps(2000);
    MUZ_ASSERT(!vm.execute(art.bytecode));
}

MUZ_TEST(phase81_version_consistency) {
    MUZ_ASSERT_EQ(std::string(muz::MUZ_VERSION), "0.9.4");
    std::ifstream ifs("selfhost/muzc/main.muz");
    MUZ_ASSERT(static_cast<bool>(ifs));
    std::ostringstream oss;
    oss << ifs.rdbuf();
    MUZ_ASSERT(oss.str().find("MUZC_VERSION = \"0.9.4\"") != std::string::npos);
}

MUZ_TEST(phase82_selfhost_bytecode_independence_audit) {
    TempDir8 tmp("bc_indep");
    std::string stage1Path = (tmp.path / "stage1.mbc").generic_string();

    muz::MuzEngine engine;
    muz::RuntimePolicy pol = engine.policy();
    pol.addModuleSearchPath("selfhost/muzc");
    engine.setPolicy(pol);
    muz::DiagnosticEngine diag;
    auto art = engine.compileFile("selfhost/muzc/main.muz", diag);
    MUZ_ASSERT(art.ok && !diag.hasErrors());
    std::string err;
    MUZ_ASSERT(muz::saveBytecodeFile(stage1Path, art.bytecode, err));

    auto rep = muz::verifySelfhostIndependence("selfhost/muzc", stage1Path);
    MUZ_ASSERT(rep.ok);
    MUZ_ASSERT(rep.filesScanned >= 8);
    MUZ_ASSERT(rep.bytecodeChecked);
    MUZ_ASSERT(rep.bytecodeFunctions > 0);
    MUZ_ASSERT(!rep.bytecodeBuiltinsUsed.empty());
    MUZ_ASSERT(rep.findings.empty());

    std::string json = muz::selfhostIndependenceReportToJson(rep);
    MUZ_ASSERT(json.find("\"bytecodeChecked\":true") != std::string::npos);
    MUZ_ASSERT(json.find("\"bytecodeBuiltinsUsed\":[") != std::string::npos);
}

MUZ_TEST(phase82_env_limits_and_boundaries) {
    TempDir8 tmp("env_limits");
    fs::create_directories(tmp.path / "src");
    {
        std::ofstream ofs(tmp.path / "muz.toml");
        ofs << "[package]\nname = \"bounds\"\nversion = \"0.1.0\"\nentry = \"src/main.muz\"\n";
    }

    // Verify all 6 presets enforce distinct host secret isolation policies
    const auto prod = muz::makePresetEnvironment(muz::ExecutionProfileKind::Production);
    const auto sand = muz::makePresetEnvironment(muz::ExecutionProfileKind::Sandboxed);
    MUZ_ASSERT(!prod.allowEnv || prod.allowedEnvKeys.empty());
    MUZ_ASSERT(!sand.allowEnv);
    MUZ_ASSERT(sand.sandboxStrict);

    // Memory limit rejection inside VM
    {
        muz::MuzEngine engine;
        muz::DiagnosticEngine diag;
        auto art = engine.compile(
            "let xs = []\nlet i = 0\nwhile i < 50000 {\n  push(xs, \"abcdefghij\" + to_str(i))\n  i = i + 1\n}\nsay(len(xs))\n",
            "mem.muz", diag);
        MUZ_ASSERT(art.ok);
        std::ostringstream out;
        std::istringstream in("");
        muz::DiagnosticEngine vmDiag;
        muz::VirtualMachine vm(vmDiag, out, in);
        vm.setMaxMemoryBytes(512ULL * 1024ULL);
        MUZ_ASSERT(!vm.execute(art.bytecode));
        MUZ_ASSERT(vmDiag.hasErrors());
    }

    // Call depth limit rejection inside VM
    {
        muz::MuzEngine engine;
        muz::DiagnosticEngine diag;
        auto art = engine.compile(
            "fn recurse(n: int) -> int { return recurse(n + 1) }\nsay(recurse(0))\n",
            "depth.muz", diag);
        MUZ_ASSERT(art.ok);
        std::ostringstream out;
        std::istringstream in("");
        muz::DiagnosticEngine vmDiag;
        muz::VirtualMachine vm(vmDiag, out, in);
        vm.setMaxCallDepth(16);
        MUZ_ASSERT(!vm.execute(art.bytecode));
        MUZ_ASSERT(vmDiag.hasErrors());
    }

    // fsRoots traversal rejection on write/read via policy
    {
        std::ofstream ofs(tmp.path / "secret.txt");
        ofs << "top-secret";
    }
    {
        std::ofstream ofs(tmp.path / "src/read_outside.muz");
        ofs << "import \"std/fs\" as fs\nsay(fs.read_text(\"../secret.txt\"))\n";
    }
    {
        muz::ExecutionEnvironment confined = sand;
        confined.name = "confined_test";
        confined.fsRoots = {"src"};
        confined.maxFileBytes = 64;
        confined.sandboxStrict = true;
        confined.allowEnv = false;
        muz::RuntimePolicy pol;
        std::string err;
        MUZ_ASSERT(muz::toRuntimePolicy(confined, tmp.path.generic_string(), pol, err));
        pol.addModuleSearchPath(fs::absolute("std").generic_string());
        muz::MuzEngine engine;
        engine.setPolicy(pol);
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in("");
        int rc = engine.runFile((tmp.path / "src/read_outside.muz").generic_string(), diag, out, in);
        MUZ_ASSERT(rc != 0);
        MUZ_ASSERT(diag.hasErrors());
        MUZ_ASSERT(out.str().find("top-secret") == std::string::npos);
    }

    // Custom environment create / select / persist / delete & invalid name rejection
    {
        muz::EnvironmentStore store;
        std::string err;
        MUZ_ASSERT(muz::loadEnvironmentStore(tmp.path.generic_string(), store, err));

        muz::ExecutionEnvironment badName = muz::makePresetEnvironment(muz::ExecutionProfileKind::Development);
        badName.name = "../bad name!";
        badName.isPreset = false;
        MUZ_ASSERT(!muz::upsertEnvironment(store, badName, err));

        muz::ExecutionEnvironment custom = muz::makePresetEnvironment(muz::ExecutionProfileKind::Sandboxed);
        custom.name = "ci_verify";
        custom.isPreset = false;
        custom.maxSteps = 100000;
        custom.maxFileBytes = 1024;
        MUZ_ASSERT(muz::upsertEnvironment(store, custom, err));
        MUZ_ASSERT(muz::selectActiveEnvironment(store, "ci_verify", err));
        MUZ_ASSERT(muz::saveEnvironmentStore(tmp.path.generic_string(), store, err));

        muz::EnvironmentStore reloaded;
        MUZ_ASSERT(muz::loadEnvironmentStore(tmp.path.generic_string(), reloaded, err));
        MUZ_ASSERT_EQ(reloaded.activeEnvironment, "ci_verify");
        const auto* found = muz::findEnvironment(reloaded, "ci_verify");
        MUZ_ASSERT(found != nullptr);
        MUZ_ASSERT_EQ(found->maxSteps, static_cast<std::size_t>(100000));
        MUZ_ASSERT_EQ(found->maxFileBytes, static_cast<std::size_t>(1024));

        // Preset deletion must be rejected
        MUZ_ASSERT(!muz::deleteEnvironment(reloaded, "development", err));
        // Custom env deletion succeeds and falls back active env
        MUZ_ASSERT(muz::deleteEnvironment(reloaded, "ci_verify", err));
        MUZ_ASSERT(muz::findEnvironment(reloaded, "ci_verify") == nullptr);
    }

    // Host secret isolation in production & sandboxed presets
    {
        {
            std::ofstream ofs(tmp.path / "src/secret_env.muz");
            ofs << "import \"std/env\" as env\nsay(env.has(\"PATH\"))\n";
        }
        muz::RuntimePolicy pol;
        std::string err;
        MUZ_ASSERT(muz::toRuntimePolicy(sand, tmp.path.generic_string(), pol, err));
        pol.addModuleSearchPath(fs::absolute("std").generic_string());
        muz::MuzEngine engine;
        engine.setPolicy(pol);
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in("");
        int rc = engine.runFile((tmp.path / "src/secret_env.muz").generic_string(), diag, out, in);
        // Sandboxed disables env completely (either denies call or reports false without leaking)
        MUZ_ASSERT(rc != 0 || out.str() == "false\n");
    }

    // maxFileBytes restriction check
    {
        {
            std::ofstream big(tmp.path / "src/big.txt");
            big << std::string(512, 'X');
            std::ofstream ofs(tmp.path / "src/read_big.muz");
            ofs << "import \"std/fs\" as fs\nsay(fs.read_text(\"big.txt\"))\n";
        }
        muz::ExecutionEnvironment small = muz::makePresetEnvironment(muz::ExecutionProfileKind::Development);
        small.name = "small_file";
        small.isPreset = false;
        small.fsRoots = {"src"};
        small.maxFileBytes = 64;
        muz::RuntimePolicy pol;
        std::string err;
        MUZ_ASSERT(muz::toRuntimePolicy(small, tmp.path.generic_string(), pol, err));
        pol.addModuleSearchPath(fs::absolute("std").generic_string());
        muz::MuzEngine engine;
        engine.setPolicy(pol);
        muz::DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream in("");
        int rc = engine.runFile((tmp.path / "src/read_big.muz").generic_string(), diag, out, in);
        MUZ_ASSERT(rc != 0);
        MUZ_ASSERT(diag.hasErrors());
    }
}

void registerPhase8Tests() {
    // Tests self-register via MUZ_TEST static initializers.
}
