#include "test_harness.hpp"

#include "muz/compat.hpp"
#include "muz/deploy.hpp"
#include "muz/muz_c_api.h"
#include "muz/platform.hpp"
#include "muz/wasm_backend.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

bool hasWasmMagic(const std::vector<std::uint8_t>& b) {
    return b.size() >= 8 &&
           b[0] == 0x00 && b[1] == 0x61 && b[2] == 0x73 && b[3] == 0x6d &&
           b[4] == 0x01 && b[5] == 0x00 && b[6] == 0x00 && b[7] == 0x00;
}

} // namespace

MUZ_TEST(phase92_version_and_cross_platform_targets) {
    MUZ_ASSERT_EQ(std::string(muz::MUZ_VERSION), "0.9.4");
    MUZ_ASSERT_EQ(std::string(muz::MUZ_LANGUAGE_VERSION), "0.9.4");
    MUZ_ASSERT_EQ(std::string(muz_version_string()), "0.9.4");
    MUZ_ASSERT(muz::checkRuntimeRequirement(">=0.9.4").ok);

    auto targets = muz::listSupportedTargets();
    std::vector<std::string> required = {
        "linux-x86_64", "linux-arm64",
        "windows-x86_64", "windows-arm64",
        "macos-x86_64", "macos-arm64",
        "android-arm64",
        "wasm32", "wasm32-wasi"
    };
    for (const auto& id : required) {
        muz::TargetSpec spec;
        MUZ_ASSERT(muz::findTargetSpec(id, spec));
        MUZ_ASSERT_EQ(spec.id, id);
    }

    muz::TargetSpec wasmSpec, wasiSpec;
    MUZ_ASSERT(muz::findTargetSpec("wasm32", wasmSpec));
    MUZ_ASSERT(muz::findTargetSpec("wasm32-wasi", wasiSpec));
    MUZ_ASSERT(wasmSpec.available);
    MUZ_ASSERT(wasiSpec.available);
    MUZ_ASSERT_EQ(wasmSpec.backendKind, "native-wasm");
    MUZ_ASSERT_EQ(wasiSpec.backendKind, "native-wasm-wasi");

    // Path normalization across Windows and POSIX separators
    MUZ_ASSERT_EQ(muz::normalizePlatformPath("foo\\bar\\..\\baz.muz"), "foo/baz.muz");

    // Legacy C API alias vs new clearly named host sandbox function
    muz_runtime_t* rt = muz_runtime_create();
    MUZ_ASSERT(rt != nullptr);
    muz_bytecode_t* bc = nullptr;
    MUZ_ASSERT_EQ(muz_runtime_compile_source(rt, "say(21 * 2)\n", "sb.muz", &bc), MUZ_OK);
    std::string tmpDir, err;
    MUZ_ASSERT(muz::createSafeTempDirectory("muz_p92_sb", tmpDir, err));
    std::string mbcPath = tmpDir + "/sb.mbc";
    char errBuf[256] = {0};
    MUZ_ASSERT_EQ(muz_bytecode_save_file(bc, mbcPath.c_str(), errBuf, sizeof(errBuf)), MUZ_OK);
    muz_bytecode_destroy(bc);
    muz_runtime_destroy(rt);

    std::string raw;
    {
        std::ifstream ifs(mbcPath, std::ios::binary);
        raw.assign((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    }
    char outBuf[256] = {0};
    MUZ_ASSERT_EQ(muz_sandbox_run_bytecode(reinterpret_cast<const uint8_t*>(raw.data()),
                                           raw.size(), 8 * 1024 * 1024, 100000,
                                           outBuf, sizeof(outBuf), errBuf, sizeof(errBuf)), MUZ_OK);
    MUZ_ASSERT_EQ(std::string(outBuf), "42\n");
    fs::remove_all(tmpDir);
}

MUZ_TEST(phase92_wasm_compile_validate_and_wasi_execute) {
    const std::string src = R"(
fn fib(n: int) -> int {
    if (n <= 1) { return n }
    return fib(n - 1) + fib(n - 2)
}

fn sum_even(limit: int) -> int {
    let s = 0
    for (let i = 0; i <= limit; i = i + 1) {
        if (i % 2 != 0) { continue }
        s = s + i
    }
    return s
}

fn test_float(a: float, b: int) -> float {
    return a + b
}

say("fib10:", fib(10))
say("even10:", sum_even(10))
say("neg:", -12345)
say("flt:", test_float(2.5, 3))
say("bools:", true, false)
say("sqrt9:", sqrt(9.0))
)";

    muz::WasmCompileOptions copts;
    copts.wasi = true;
    auto cres = muz::compileMuzSourceToWasm(src, "demo.muz", copts);
    MUZ_ASSERT(cres.ok);
    MUZ_ASSERT(hasWasmMagic(cres.wasmBytes));
    MUZ_ASSERT(cres.usesWasi);
    MUZ_ASSERT_EQ(cres.sha256.size(), std::size_t{64});

    auto info = muz::inspectWasmModule(cres.wasmBytes);
    MUZ_ASSERT(info.valid);
    MUZ_ASSERT_EQ(info.version, std::uint32_t{1});
    MUZ_ASSERT(info.hasMemory);
    MUZ_ASSERT(info.imports.size() == 2);
    MUZ_ASSERT_EQ(info.imports[0].module, "wasi_snapshot_preview1");
    MUZ_ASSERT_EQ(info.imports[0].field, "fd_write");

    std::string rtName;
    MUZ_ASSERT(muz::isWasmRuntimeAvailable(rtName));

    auto rres = muz::runWasmBytes(cres.wasmBytes);
    MUZ_ASSERT(rres.ok);
    MUZ_ASSERT_EQ(rres.exitCode, 0);
    MUZ_ASSERT_CONTAINS(rres.stdoutText, "fib10: 55\n");
    MUZ_ASSERT_CONTAINS(rres.stdoutText, "even10: 30\n");
    MUZ_ASSERT_CONTAINS(rres.stdoutText, "neg: -12345\n");
    MUZ_ASSERT_CONTAINS(rres.stdoutText, "flt: 5.5\n");
    MUZ_ASSERT_CONTAINS(rres.stdoutText, "bools: true false\n");
    MUZ_ASSERT_CONTAINS(rres.stdoutText, "sqrt9: 3\n");
}

MUZ_TEST(phase92_wasm_standalone_export_and_security_limits) {
    const std::string src = R"(
fn add_mul(a: int, b: int, c: int) -> int {
    return (a + b) * c
}
)";
    muz::WasmCompileOptions copts;
    copts.wasi = false;
    auto cres = muz::compileMuzSourceToWasm(src, "math.muz", copts);
    MUZ_ASSERT(cres.ok);
    MUZ_ASSERT(hasWasmMagic(cres.wasmBytes));
    MUZ_ASSERT(!cres.usesWasi);

    muz::WasmRunOptions ropts;
    ropts.exportName = "add_mul";
    ropts.args = {"3", "4", "6"};
    auto rres = muz::runWasmBytes(cres.wasmBytes, ropts);
    MUZ_ASSERT(rres.ok);
    MUZ_ASSERT_EQ(rres.exitCode, 0);
    MUZ_ASSERT_EQ(rres.returnValue, "42");

    // Unsupported dynamic feature must fail explicitly (no native shim fallback!)
    auto bad1 = muz::compileMuzSourceToWasm("let xs = [1, 2, 3]\nsay(xs)\n", "arr.muz", copts);
    MUZ_ASSERT(!bad1.ok);
    MUZ_ASSERT(!bad1.error.empty());

    auto bad2 = muz::compileMuzSourceToWasm("import \"std/fs\" as fs\n", "imp.muz", copts);
    MUZ_ASSERT(!bad2.ok);

    // Invalid binary rejected by validator
    std::vector<std::uint8_t> junk = {0xde, 0xad, 0xbe, 0xef, 0x01, 0x02, 0x03, 0x04};
    std::string verr;
    MUZ_ASSERT(!muz::validateWasmModule(junk, verr));

    // Memory page limit enforced at runtime
    muz::WasmRunOptions tight;
    tight.exportName = "add_mul";
    tight.args = {"1", "2", "3"};
    tight.maxMemoryPages = 0; // clamped to 1 inside runner; test huge declared min memory directly below
    std::vector<std::uint8_t> hugeMem = {
        0x00, 0x61, 0x73, 0x6d, 0x01, 0x00, 0x00, 0x00,
        0x05, 0x04, 0x01, 0x00, 0x80, 0x01 // memory section: min=128 pages (8 MiB)
    };
    tight.maxMemoryPages = 2;
    auto hugeRes = muz::runWasmBytes(hugeMem, tight);
    MUZ_ASSERT(!hugeRes.ok || hugeRes.exitCode != 0);
    MUZ_ASSERT_CONTAINS(hugeRes.stderrText + hugeRes.error, "exceeds limit");
}

MUZ_TEST(phase92_wasm_wasi_exit_code_and_build_target) {
    const std::string src = R"(
say("before exit")
exit(7)
say("unreachable")
)";
    auto cres = muz::compileMuzSourceToWasm(src, "exit.muz");
    MUZ_ASSERT(cres.ok);
    auto rres = muz::runWasmBytes(cres.wasmBytes);
    MUZ_ASSERT(rres.ok);
    MUZ_ASSERT_EQ(rres.exitCode, 7);
    MUZ_ASSERT_EQ(rres.stdoutText, "before exit\n");

    // Verify muz build --target wasm32-wasi produces a real .wasm artifact + manifest
    std::string tmpDir, err;
    MUZ_ASSERT(muz::createSafeTempDirectory("muz_p92_build", tmpDir, err));
    {
        std::ofstream mf(tmpDir + "/muz.toml");
        mf << "[package]\nname = \"wasm_proj\"\nversion = \"0.9.4\"\nentry = \"src/main.muz\"\n";
        fs::create_directories(tmpDir + "/src");
        std::ofstream sf(tmpDir + "/src/main.muz");
        sf << "say(\"built wasm!\")\n";
    }
    muz::AppBuildConfig bcfg;
    bcfg.projectDir = tmpDir;
    bcfg.targetId = "wasm32-wasi";
    bcfg.outDir = "dist";
    auto brep = muz::buildApplication(bcfg);
    MUZ_ASSERT(brep.ok);
    MUZ_ASSERT_EQ(brep.mode, "wasm");
    MUZ_ASSERT(brep.usesWasi);
    MUZ_ASSERT(fs::exists(brep.wasmPath));
    auto insp = muz::inspectWasmFile(brep.wasmPath);
    MUZ_ASSERT(insp.valid);
    auto br = muz::runWasmFile(brep.wasmPath);
    MUZ_ASSERT(br.ok);
    MUZ_ASSERT_EQ(br.stdoutText, "built wasm!\n");
    fs::remove_all(tmpDir);
}
