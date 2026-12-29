#include "test_harness.hpp"

#include "muz/bytecode.hpp"
#include "muz/common.hpp"
#include "muz/compat.hpp"
#include "muz/deploy.hpp"
#include "muz/engine.hpp"
#include "muz/env_manager.hpp"
#include "muz/ffi.hpp"
#include "muz/muz_c_api.h"
#include "muz/pkg.hpp"
#include "muz/platform.hpp"
#include "muz/stdlib.hpp"
#include "muz/vm.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::string p9ReadFile(const fs::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

void p9WriteFile(const fs::path& p, const std::string& content) {
    fs::create_directories(p.parent_path());
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    ofs << content;
}

std::string p9MakeTemp(const std::string& prefix) {
    std::string dir;
    std::string err;
    MUZ_ASSERT(muz::createSafeTempDirectory(prefix, dir, err));
    return dir;
}

void p9WriteU32BE(std::string& out, std::uint32_t v) {
    out.push_back(static_cast<char>((v >> 24) & 0xFF));
    out.push_back(static_cast<char>((v >> 16) & 0xFF));
    out.push_back(static_cast<char>((v >> 8) & 0xFF));
    out.push_back(static_cast<char>(v & 0xFF));
}

muz_error_code_t cCallbackAdd(muz_runtime_t* /*rt*/,
                              size_t argc,
                              const muz_value_t* const* argv,
                              muz_value_t** out_result,
                              char* err_buf,
                              size_t err_buf_size,
                              void* /*user_data*/) {
    if (argc != 2 || muz_value_kind(argv[0]) != MUZ_VAL_INT || muz_value_kind(argv[1]) != MUZ_VAL_INT) {
        std::snprintf(err_buf, err_buf_size, "expected two ints");
        return MUZ_ERR_INVALID_ARG;
    }
    *out_result = muz_value_int(muz_value_as_int(argv[0]) + muz_value_as_int(argv[1]));
    return MUZ_OK;
}

muz_error_code_t cCallbackFail(muz_runtime_t* /*rt*/,
                               size_t /*argc*/,
                               const muz_value_t* const* /*argv*/,
                               muz_value_t** /*out_result*/,
                               char* err_buf,
                               size_t err_buf_size,
                               void* /*user_data*/) {
    std::snprintf(err_buf, err_buf_size, "intentional host callback error");
    return MUZ_ERR_FFI;
}

std::string findFfiPluginPath() {
    std::error_code ec;
    if (const char* envPath = std::getenv("MUZ_FFI_PLUGIN_PATH"); envPath && *envPath) {
        if (fs::exists(envPath, ec)) return std::string(envPath);
    }
    auto host = muz::detectHostPlatform();
    const std::string ext = host.sharedLibSuffix.empty() ? ".so" : host.sharedLibSuffix;
    std::vector<fs::path> candidates;
    std::string exeDir = muz::currentExecutableDir();
    if (!exeDir.empty()) {
        candidates.push_back(fs::path(exeDir) / "examples" / "phase9" / ("ffi_plugin" + ext));
        candidates.push_back(fs::path(exeDir) / ("ffi_plugin" + ext));
        candidates.push_back(fs::path(exeDir) / ("libffi_plugin" + ext));
    }
    candidates.push_back(fs::path("build") / "examples" / "phase9" / ("ffi_plugin" + ext));
    for (const auto& c : candidates) {
        ec.clear();
        if (fs::exists(c, ec)) return c.generic_string();
    }
    return "build/examples/phase9/ffi_plugin" + ext;
}

std::string runCommandCapture(const std::string& cmd, int& outExitCode) {
#if defined(_WIN32)
    FILE* fp = _popen(cmd.c_str(), "r");
    if (!fp) {
        outExitCode = -1;
        return "";
    }
    std::string out;
    char buf[512];
    while (fgets(buf, sizeof(buf), fp)) out += buf;
    outExitCode = _pclose(fp);
    return out;
#elif defined(__wasi__) || defined(__EMSCRIPTEN__)
    (void)cmd;
    outExitCode = -1;
    return "";
#else
    FILE* fp = popen(cmd.c_str(), "r");
    if (!fp) {
        outExitCode = -1;
        return "";
    }
    std::string out;
    char buf[512];
    while (fgets(buf, sizeof(buf), fp)) out += buf;
    int status = pclose(fp);
    outExitCode = WIFEXITED(status) ? WEXITSTATUS(status) : status;
    return out;
#endif
}

bool runMuzWithFfi(const std::string& source,
                   const muz::RuntimePolicy& policy,
                   const std::shared_ptr<muz::FfiRegistry>& ffi,
                   std::string& outStdout,
                   std::string& outErr) {
    muz::DiagnosticEngine diag;
    muz::MuzEngine engine;
    engine.setPolicy(policy);
    auto art = engine.compile(source, "ffi_test.muz", diag);
    if (!art.ok || diag.hasErrors()) {
        std::ostringstream dss;
        diag.printAll(dss);
        outErr = dss.str();
        return false;
    }
    std::ostringstream out;
    std::istringstream in("");
    muz::VirtualMachine vm(diag, out, in);
    vm.setPolicy(policy);
    vm.runtimeState().ffi = ffi;
    bool ok = vm.execute(art.bytecode);
    outStdout = out.str();
    if (!ok || diag.hasErrors()) {
        std::ostringstream dss;
        diag.printAll(dss);
        outErr = dss.str();
        return false;
    }
    return true;
}

} // namespace

MUZ_TEST(phase9_platform_detection_and_targets) {
    auto host = muz::detectHostPlatform();
    MUZ_ASSERT(!host.targetId.empty());
    MUZ_ASSERT(!host.osName.empty());
    MUZ_ASSERT(!host.archName.empty());
    MUZ_ASSERT(host.pointerBits == 64 || host.pointerBits == 32);

    auto tools = muz::detectAvailableToolchains();
    MUZ_ASSERT(!tools.empty());

    auto targets = muz::listSupportedTargets();
    MUZ_ASSERT(targets.size() >= 8);

    muz::TargetSpec hostSpec;
    MUZ_ASSERT(muz::findTargetSpec(host.targetId, hostSpec));
    MUZ_ASSERT(hostSpec.testedOnHost);
    bool hasHostCpp = !muz::findExecutableInPath("g++").empty() ||
                      !muz::findExecutableInPath("clang++").empty() ||
                      !muz::findExecutableInPath("cl").empty();
    if (hasHostCpp) {
        MUZ_ASSERT(hostSpec.available);
    }

    muz::TargetSpec unknown;
    MUZ_ASSERT(!muz::findTargetSpec("plan9-riscv128", unknown));

    std::string norm = muz::normalizePlatformPath("foo\\bar//baz/../qux");
    MUZ_ASSERT_EQ(norm, "foo/bar/qux");

    auto json = muz::hostPlatformInfoToJson(host);
    MUZ_ASSERT_CONTAINS(json, host.targetId);
    auto tJson = muz::targetsToJson(targets);
    MUZ_ASSERT_CONTAINS(tJson, "linux-x86_64");
    MUZ_ASSERT_CONTAINS(tJson, "windows-x86_64");
    MUZ_ASSERT_CONTAINS(tJson, "wasm32");
}

MUZ_TEST(phase9_compat_versions_and_validators) {
    auto info = muz::getSystemVersionInfo();
    MUZ_ASSERT_EQ(info.languageVersion, "0.9.4");
    MUZ_ASSERT_EQ(info.compilerVersion, "0.9.4");
    MUZ_ASSERT_EQ(info.runtimeVersion, "0.9.4");
    MUZ_ASSERT_EQ(info.bytecodeFormatVersion, 1u);
    MUZ_ASSERT_EQ(info.packageFormatVersion, 1u);
    MUZ_ASSERT_EQ(info.registryProtocolVersion, 1u);
    MUZ_ASSERT_EQ(info.cApiVersion, "1.0.0");
    MUZ_ASSERT_EQ(info.ffiInterfaceVersion, 1u);

    // Valid bytecode passes compatibility check
    muz::DiagnosticEngine diag;
    muz::MuzEngine engine;
    auto art = engine.compile("say(\"ok\")\n", "compat.muz", diag);
    MUZ_ASSERT(art.ok);
    std::vector<std::uint8_t> bytes;
    std::string err;
    MUZ_ASSERT(muz::serializeBytecode(art.bytecode, bytes, err));
    MUZ_ASSERT(muz::checkBytecodeCompatibility(bytes).ok);

    // Corrupted magic rejected
    auto badMagic = bytes;
    badMagic[0] = 'X';
    MUZ_ASSERT(!muz::checkBytecodeCompatibility(badMagic).ok);

    // Unsupported bytecode version rejected
    auto badVer = bytes;
    badVer[11] = 99;
    MUZ_ASSERT(!muz::checkBytecodeCompatibility(badVer).ok);

    // Runtime requirement checks
    MUZ_ASSERT(muz::checkRuntimeRequirement(">=0.9.4").ok);
    MUZ_ASSERT(muz::checkRuntimeRequirement("^0.9.0").ok);
    MUZ_ASSERT(!muz::checkRuntimeRequirement(">=1.5.0").ok);
    MUZ_ASSERT(!muz::checkRuntimeRequirement("not-a-constraint").ok);

    // Package format and FFI version checks
    MUZ_ASSERT(muz::checkPackageFormatCompatibility(1).ok);
    MUZ_ASSERT(!muz::checkPackageFormatCompatibility(2).ok);
    MUZ_ASSERT(muz::checkFfiVersionCompatibility(1).ok);
    MUZ_ASSERT(!muz::checkFfiVersionCompatibility(99).ok);

    // Target check
    MUZ_ASSERT(muz::checkTargetCompatibility(muz::detectHostPlatform().targetId).ok);
    MUZ_ASSERT(!muz::checkTargetCompatibility("nonexistent-cpu").ok);
}

MUZ_TEST(phase9_app_build_bytecode_and_launcher_from_clean_dir) {
    std::string tmp = p9MakeTemp("muz_p9_build");
    std::string cleanDir = p9MakeTemp("muz_p9_cleanrun");
    fs::path proj(tmp);
    p9WriteFile(proj / "muz.toml",
                "[package]\n"
                "name = \"hello_deploy\"\n"
                "version = \"1.2.3\"\n"
                "entry = \"src/main.muz\"\n");
    p9WriteFile(proj / "src/main.muz",
                "import \"std/env\" as env\n"
                "say(\"hello-from-standalone\")\n"
                "say(\"args:\", len(env.args()))\n");

    // 1. Bytecode build
    muz::AppBuildConfig bcCfg;
    bcCfg.projectDir = tmp;
    bcCfg.outDir = "dist_bc";
    bcCfg.mode = "bytecode";
    bcCfg.release = true;
    auto bcRes = muz::buildApplication(bcCfg);
    MUZ_ASSERT(bcRes.ok);
    MUZ_ASSERT_EQ(bcRes.projectName, "hello_deploy");
    MUZ_ASSERT_EQ(bcRes.bytecodeSha256.size(), 64u);
    MUZ_ASSERT(fs::exists(bcRes.bytecodePath));
    MUZ_ASSERT(fs::exists(bcRes.manifestPath));

    // 2. Native launcher build & execution from a completely clean working directory
    muz::AppBuildConfig lnCfg;
    lnCfg.projectDir = tmp;
    lnCfg.outDir = "dist_native";
    lnCfg.mode = "launcher";
    lnCfg.envName = "production";
    lnCfg.release = true;
    auto lnRes = muz::buildApplication(lnCfg);
    bool hasHostCpp = !muz::findExecutableInPath("g++").empty() ||
                      !muz::findExecutableInPath("clang++").empty() ||
                      !muz::findExecutableInPath("cl").empty();
    if (hasHostCpp) {
        MUZ_ASSERT(lnRes.ok);
        MUZ_ASSERT(!lnRes.launcherPath.empty());
        MUZ_ASSERT(fs::exists(lnRes.launcherPath));
        MUZ_ASSERT_EQ(lnRes.launcherSha256.size(), 64u);

        int rc = 0;
#if defined(_WIN32)
        std::string cmd = "\"cd /d \"" + fs::path(cleanDir).make_preferred().string() +
                          "\" && \"" + fs::path(lnRes.launcherPath).make_preferred().string() + "\" alpha beta\"";
        std::string out = runCommandCapture(cmd, rc);
#else
        std::string out = runCommandCapture(
            "sh -c 'cd \"" + cleanDir + "\" && \"" + lnRes.launcherPath + "\" alpha beta'", rc);
#endif
        MUZ_ASSERT_EQ(rc, 0);
        MUZ_ASSERT_CONTAINS(out, "hello-from-standalone");
        MUZ_ASSERT_CONTAINS(out, "args: 2");
    } else {
        MUZ_ASSERT(!lnRes.ok);
        MUZ_ASSERT(!lnRes.error.empty());
    }

    // 3. Unknown target rejected
    muz::AppBuildConfig badCfg = bcCfg;
    badCfg.targetId = "amiga-m68k";
    MUZ_ASSERT(!muz::buildApplication(badCfg).ok);

    // 4. Cross-target native launcher rejected honestly if unavailable
    auto targets = muz::listSupportedTargets();
    for (const auto& t : targets) {
        if (!t.available) {
            muz::AppBuildConfig crossCfg = lnCfg;
            crossCfg.targetId = t.id;
            auto crossRes = muz::buildApplication(crossCfg);
            MUZ_ASSERT(!crossRes.ok);
            MUZ_ASSERT(!crossRes.error.empty());
            break;
        }
    }

    fs::remove_all(tmp);
    fs::remove_all(cleanDir);
}

MUZ_TEST(phase9_package_deterministic_verify_extract_and_security) {
    std::string tmp = p9MakeTemp("muz_p9_pkg");
    fs::path proj(tmp);
    p9WriteFile(proj / "muz.toml",
                "[package]\n"
                "name = \"pkg_demo\"\n"
                "version = \"0.4.0\"\n"
                "description = \"Phase 9 package test\"\n"
                "entry = \"src/main.muz\"\n");
    p9WriteFile(proj / "src/main.muz", "say(\"packed-ok\")\n");
    p9WriteFile(proj / "assets/msg.txt", "resource-payload-42\n");

    muz::AppPackageConfig cfg1;
    cfg1.projectDir = tmp;
    cfg1.outPath = (proj / "out1.muzapp").generic_string();
    cfg1.resources = {"assets/msg.txt"};
    auto r1 = muz::createAppPackage(cfg1);
    MUZ_ASSERT(r1.ok);

    muz::AppPackageConfig cfg2 = cfg1;
    cfg2.outPath = (proj / "out2.muzapp").generic_string();
    auto r2 = muz::createAppPackage(cfg2);
    MUZ_ASSERT(r2.ok);

    // Deterministic packaging produces identical SHA-256
    MUZ_ASSERT_EQ(r1.sha256, r2.sha256);
    MUZ_ASSERT_EQ(r1.sizeBytes, r2.sizeBytes);

    // Inspect and verify
    auto insp = muz::inspectAppPackage(r1.packagePath);
    MUZ_ASSERT(insp.ok);
    MUZ_ASSERT_EQ(insp.formatKind, "muzapp");
    MUZ_ASSERT_EQ(insp.formatVersion, 1u);
    MUZ_ASSERT_EQ(insp.manifest.name, "pkg_demo");
    MUZ_ASSERT_EQ(insp.manifest.version, "0.4.0");
    MUZ_ASSERT_EQ(insp.manifest.permissions.allowFfi, false);

    std::string err;
    muz::AppPackageInspection verifyInsp;
    MUZ_ASSERT(muz::verifyAppPackage(r1.packagePath, r1.sha256, verifyInsp, err));
    MUZ_ASSERT(!muz::verifyAppPackage(r1.packagePath, std::string(64, '0'), verifyInsp, err));

    // Extract safely
    std::string extractDir = (proj / "extracted").generic_string();
    MUZ_ASSERT(muz::extractAppPackage(r1.packagePath, extractDir, r1.sha256, err));
    MUZ_ASSERT(fs::exists(fs::path(extractDir) / "app.mbc"));
    MUZ_ASSERT(fs::exists(fs::path(extractDir) / "app-manifest.json"));
    MUZ_ASSERT_CONTAINS(p9ReadFile(fs::path(extractDir) / "resources/assets/msg.txt"), "resource-payload-42");

    // Corrupted byte rejected
    std::string raw = p9ReadFile(r1.packagePath);
    raw[raw.size() - 5] ^= 0xFF;
    fs::path corruptPath = proj / "corrupt.muzapp";
    p9WriteFile(corruptPath, raw);
    MUZ_ASSERT(!muz::verifyAppPackage(corruptPath.generic_string(), "", verifyInsp, err));

    // Unsupported format version rejected
    std::string badVer = "MUZAPP01";
    p9WriteU32BE(badVer, 99);
    p9WriteU32BE(badVer, 0);
    fs::path badVerPath = proj / "badver.muzapp";
    p9WriteFile(badVerPath, badVer);
    MUZ_ASSERT(!muz::inspectAppPackage(badVerPath.generic_string()).ok);

    // Path traversal archive rejected
    std::string trav = "MUZAPP01";
    p9WriteU32BE(trav, 1);
    p9WriteU32BE(trav, 1);
    std::string badRel = "../escape.txt";
    p9WriteU32BE(trav, static_cast<std::uint32_t>(badRel.size()));
    trav += badRel;
    p9WriteU32BE(trav, 4);
    trav += "evil";
    fs::path travPath = proj / "trav.muzapp";
    p9WriteFile(travPath, trav);
    MUZ_ASSERT(!muz::extractAppPackage(travPath.generic_string(), extractDir, "", err));
    MUZ_ASSERT_CONTAINS(err, "traversal");

    // Duplicate entry archive rejected
    std::string dup = "MUZAPP01";
    p9WriteU32BE(dup, 1);
    p9WriteU32BE(dup, 2);
    for (int i = 0; i < 2; ++i) {
        std::string nm = "app-manifest.json";
        p9WriteU32BE(dup, static_cast<std::uint32_t>(nm.size()));
        dup += nm;
        p9WriteU32BE(dup, 2);
        dup += "{}";
    }
    fs::path dupPath = proj / "dup.muzapp";
    p9WriteFile(dupPath, dup);
    MUZ_ASSERT(!muz::inspectAppPackage(dupPath.generic_string()).ok);

    // Unsafe resource path rejected during creation
    muz::AppPackageConfig badRes = cfg1;
    badRes.resources = {"../../etc/passwd"};
    MUZ_ASSERT(!muz::createAppPackage(badRes).ok);

    fs::remove_all(tmp);
}

MUZ_TEST(phase9_c_api_lifecycle_values_functions_and_isolation) {
    MUZ_ASSERT_EQ(muz_c_api_version_major(), 1u);
    MUZ_ASSERT_EQ(muz_c_api_version_minor(), 0u);
    MUZ_ASSERT_EQ(std::string(muz_c_api_version_string()), "1.0.0");
    MUZ_ASSERT_EQ(std::string(muz_version_string()), "0.9.4");
    MUZ_ASSERT_EQ(muz_bytecode_format_version(), 1u);
    MUZ_ASSERT_EQ(muz_ffi_version(), 1u);

    // Repeated init/cleanup
    for (int i = 0; i < 5; ++i) {
        muz_runtime_t* r = muz_runtime_create();
        MUZ_ASSERT(r != nullptr);
        MUZ_ASSERT_EQ(muz_runtime_eval_source(r, "let x = 21 * 2\nsay(x)\n", "loop.muz"), MUZ_OK);
        MUZ_ASSERT_CONTAINS(muz_runtime_last_stdout(r), "42");
        muz_runtime_destroy(r);
    }

    // Two independent isolated runtimes
    muz_runtime_t* rtA = muz_runtime_create();
    muz_runtime_t* rtB = muz_runtime_create();
    MUZ_ASSERT(rtA && rtB);

    MUZ_ASSERT_EQ(muz_runtime_eval_source(rtA,
        "let tag = \"A\"\n"
        "fn get_tag() -> string { return tag }\n"
        "fn add(a: int, b: int) -> int { return a + b }\n"
        "fn is_pos(x: int) -> bool { return x > 0 }\n"
        "fn half(x: float) -> float { return x / 2.0 }\n"
        "fn nothing() { }\n", "a.muz"), MUZ_OK);
    MUZ_ASSERT_EQ(muz_runtime_eval_source(rtB,
        "let tag = \"B\"\n"
        "fn get_tag() -> string { return tag }\n", "b.muz"), MUZ_OK);

    muz_value_t* resA = nullptr;
    muz_value_t* resB = nullptr;
    MUZ_ASSERT_EQ(muz_runtime_call_function(rtA, "get_tag", 0, nullptr, &resA), MUZ_OK);
    MUZ_ASSERT_EQ(muz_runtime_call_function(rtB, "get_tag", 0, nullptr, &resB), MUZ_OK);
    size_t lenA = 0, lenB = 0;
    const char* strA = muz_value_as_string(resA, &lenA);
    const char* strB = muz_value_as_string(resB, &lenB);
    MUZ_ASSERT_EQ(std::string(strA, lenA), "A");
    MUZ_ASSERT_EQ(std::string(strB, lenB), "B");
    muz_value_destroy(resA);
    muz_value_destroy(resB);

    // Typed calls: int, bool, float, null
    muz_value_t* a1 = muz_value_int(19);
    muz_value_t* a2 = muz_value_int(23);
    const muz_value_t* addArgs[2] = {a1, a2};
    muz_value_t* sum = nullptr;
    MUZ_ASSERT_EQ(muz_runtime_call_function(rtA, "add", 2, addArgs, &sum), MUZ_OK);
    MUZ_ASSERT_EQ(muz_value_kind(sum), MUZ_VAL_INT);
    MUZ_ASSERT_EQ(muz_value_as_int(sum), 42);
    muz_value_destroy(a1);
    muz_value_destroy(a2);
    muz_value_destroy(sum);

    muz_value_t* p1 = muz_value_int(5);
    const muz_value_t* posArgs[1] = {p1};
    muz_value_t* bRes = nullptr;
    MUZ_ASSERT_EQ(muz_runtime_call_function(rtA, "is_pos", 1, posArgs, &bRes), MUZ_OK);
    MUZ_ASSERT_EQ(muz_value_kind(bRes), MUZ_VAL_BOOL);
    MUZ_ASSERT_EQ(muz_value_as_bool(bRes), 1);
    muz_value_destroy(p1);
    muz_value_destroy(bRes);

    muz_value_t* f1 = muz_value_float(9.0);
    const muz_value_t* halfArgs[1] = {f1};
    muz_value_t* fRes = nullptr;
    MUZ_ASSERT_EQ(muz_runtime_call_function(rtA, "half", 1, halfArgs, &fRes), MUZ_OK);
    MUZ_ASSERT_EQ(muz_value_kind(fRes), MUZ_VAL_FLOAT);
    MUZ_ASSERT(muz_value_as_float(fRes) > 4.49 && muz_value_as_float(fRes) < 4.51);
    muz_value_destroy(f1);
    muz_value_destroy(fRes);

    muz_value_t* nRes = nullptr;
    MUZ_ASSERT_EQ(muz_runtime_call_function(rtA, "nothing", 0, nullptr, &nRes), MUZ_OK);
    MUZ_ASSERT_EQ(muz_value_kind(nRes), MUZ_VAL_NULL);
    muz_value_destroy(nRes);

    // Error handling
    MUZ_ASSERT(muz_runtime_eval_source(rtA, "let = broken", "err.muz") == MUZ_ERR_COMPILE);
    MUZ_ASSERT(std::strlen(muz_runtime_last_error(rtA)) > 0);
    MUZ_ASSERT(muz_runtime_peak_memory_bytes(rtA) > 0);

    // Compile, save, load, and execute bytecode file
    std::string tmp = p9MakeTemp("muz_p9_capi");
    std::string mbcPath = (fs::path(tmp) / "saved.mbc").generic_string();
    muz_bytecode_t* bc = nullptr;
    MUZ_ASSERT_EQ(muz_runtime_compile_source(rtA, "say(\"bc-c-api\")\n", "bc.muz", &bc), MUZ_OK);
    MUZ_ASSERT(muz_bytecode_size(bc) > 0);
    char errBuf[256] = {0};
    MUZ_ASSERT_EQ(muz_bytecode_save_file(bc, mbcPath.c_str(), errBuf, sizeof(errBuf)), MUZ_OK);
    muz_bytecode_destroy(bc);

    muz_bytecode_t* loaded = nullptr;
    MUZ_ASSERT_EQ(muz_runtime_load_bytecode_file(rtB, mbcPath.c_str(), &loaded), MUZ_OK);
    MUZ_ASSERT_EQ(muz_runtime_exec_bytecode(rtB, loaded), MUZ_OK);
    MUZ_ASSERT_CONTAINS(muz_runtime_last_stdout(rtB), "bc-c-api");
    muz_bytecode_destroy(loaded);

    // WASM sandboxed host shim: allows pure computation, denies fs/env access
    muz_bytecode_t* wasmGood = nullptr;
    MUZ_ASSERT_EQ(muz_runtime_compile_source(rtA, "say(6 * 7)\n", "w.muz", &wasmGood), MUZ_OK);
    muz_bytecode_save_file(wasmGood, mbcPath.c_str(), errBuf, sizeof(errBuf));
    muz_bytecode_destroy(wasmGood);
    std::string wBytes = p9ReadFile(mbcPath);
    char wOut[256] = {0}, wErr[256] = {0};
    MUZ_ASSERT_EQ(muz_wasm_run_bytecode(
        reinterpret_cast<const uint8_t*>(wBytes.data()), wBytes.size(),
        8 * 1024 * 1024, 100000, wOut, sizeof(wOut), wErr, sizeof(wErr)), MUZ_OK);
    MUZ_ASSERT_CONTAINS(std::string(wOut), "42");

    // WASM shim denies std/env reading
    muz_bytecode_t* wasmBad = nullptr;
    MUZ_ASSERT_EQ(muz_runtime_compile_source(rtA,
        "import \"std/env\" as env\nsay(env.get(\"HOME\"))\n", "wb.muz", &wasmBad), MUZ_OK);
    muz_bytecode_save_file(wasmBad, mbcPath.c_str(), errBuf, sizeof(errBuf));
    muz_bytecode_destroy(wasmBad);
    std::string wbBytes = p9ReadFile(mbcPath);
    MUZ_ASSERT(muz_wasm_run_bytecode(
        reinterpret_cast<const uint8_t*>(wbBytes.data()), wbBytes.size(),
        8 * 1024 * 1024, 100000, wOut, sizeof(wOut), wErr, sizeof(wErr)) != MUZ_OK);

    muz_runtime_destroy(rtA);
    muz_runtime_destroy(rtB);
    fs::remove_all(tmp);
}

MUZ_TEST(phase9_ffi_policy_validation_errors_and_plugin) {
    // 1. Default-deny: allowFfi=false blocks std/ffi calls
    auto reg = std::make_shared<muz::FfiRegistry>();
    std::string err;
    muz::FfiSignature sig;
    sig.name = "add2";
    sig.paramTypes = {muz::FfiType::Int, muz::FfiType::Int};
    sig.returnType = muz::FfiType::Int;
    MUZ_ASSERT(reg->registerFunction(sig, [](const std::vector<muz::Value>& args, muz::Value& out, std::string&) {
        out = muz::Value::makeInt(args[0].asInt() + args[1].asInt());
        return true;
    }, "", err));

    muz::FfiSignature throwSig;
    throwSig.name = "boom";
    throwSig.returnType = muz::FfiType::Any;
    MUZ_ASSERT(reg->registerFunction(throwSig, [](const std::vector<muz::Value>&, muz::Value&, std::string&) -> bool {
        throw std::runtime_error("native boom");
    }, "", err));

    muz::RuntimePolicy denyPolicy;
    std::string out, runErr;
    MUZ_ASSERT(runMuzWithFfi("import \"std/ffi\" as ffi\nsay(ffi.version())\nsay(ffi.is_allowed())\n",
                             denyPolicy, reg, out, runErr));
    MUZ_ASSERT_CONTAINS(out, "1\nfalse");
    MUZ_ASSERT(!runMuzWithFfi("import \"std/ffi\" as ffi\nsay(ffi.call(\"add2\", 1, 2))\n",
                              denyPolicy, reg, out, runErr));

    // 2. Strict sandbox denies FFI even if allowFfi is set
    muz::RuntimePolicy strictPolicy;
    strictPolicy.sandboxStrict = true;
    strictPolicy.allowFfi = true;
    MUZ_ASSERT(!runMuzWithFfi("import \"std/ffi\" as ffi\nsay(ffi.call(\"add2\", 1, 2))\n",
                              strictPolicy, reg, out, runErr));

    // 3. Enabled FFI executes typed call, checks arity/type, contains C++ exceptions
    muz::RuntimePolicy allowPolicy;
    allowPolicy.allowFfi = true;
    MUZ_ASSERT(runMuzWithFfi(
        "import \"std/ffi\" as ffi\n"
        "say(ffi.is_allowed())\n"
        "say(ffi.has(\"add2\"))\n"
        "say(len(ffi.list()))\n"
        "say(ffi.call(\"add2\", 20, 22))\n",
        allowPolicy, reg, out, runErr));
    MUZ_ASSERT_CONTAINS(out, "true\ntrue\n2\n42");

    // Wrong arity / type rejected
    MUZ_ASSERT(!runMuzWithFfi("import \"std/ffi\" as ffi\nffi.call(\"add2\", 1)\n", allowPolicy, reg, out, runErr));
    MUZ_ASSERT(!runMuzWithFfi("import \"std/ffi\" as ffi\nffi.call(\"add2\", \"x\", 2)\n", allowPolicy, reg, out, runErr));
    // C++ exception contained as MUZ error
    MUZ_ASSERT(!runMuzWithFfi("import \"std/ffi\" as ffi\nffi.call(\"boom\")\n", allowPolicy, reg, out, runErr));
    MUZ_ASSERT_CONTAINS(runErr, "native boom");

    // 4. C ABI native callback registration, error return, and runtime isolation
    muz_runtime_t* r1 = muz_runtime_create();
    muz_runtime_t* r2 = muz_runtime_create();
    MUZ_ASSERT_EQ(muz_runtime_register_native_fn(r1, "host_add", 2, 2, cCallbackAdd, nullptr), MUZ_OK);
    MUZ_ASSERT_EQ(muz_runtime_register_native_fn(r1, "host_fail", 0, 0, cCallbackFail, nullptr), MUZ_OK);
    // Default-deny before enabling
    MUZ_ASSERT(muz_runtime_eval_source(r1, "import \"std/ffi\" as ffi\nsay(ffi.call(\"host_add\", 3, 4))\n", "f.muz") != MUZ_OK);
    MUZ_ASSERT_EQ(muz_runtime_set_allow_ffi(r1, 1), MUZ_OK);
    MUZ_ASSERT_EQ(muz_runtime_eval_source(r1, "import \"std/ffi\" as ffi\nsay(ffi.call(\"host_add\", 30, 12))\n", "f.muz"), MUZ_OK);
    MUZ_ASSERT_CONTAINS(muz_runtime_last_stdout(r1), "42");
    MUZ_ASSERT(muz_runtime_eval_source(r1, "import \"std/ffi\" as ffi\nffi.call(\"host_fail\")\n", "f.muz") != MUZ_OK);
    MUZ_ASSERT_CONTAINS(muz_runtime_last_error(r1), "intentional host callback error");
    // r2 does NOT see r1's registered callback
    MUZ_ASSERT_EQ(muz_runtime_set_allow_ffi(r2, 1), MUZ_OK);
    MUZ_ASSERT_EQ(muz_runtime_eval_source(r2, "import \"std/ffi\" as ffi\nsay(ffi.has(\"host_add\"))\n", "f2.muz"), MUZ_OK);
    MUZ_ASSERT_CONTAINS(muz_runtime_last_stdout(r2), "false");

    // 5. Dynamic FFI plugin allowlist & real shared library loading
    std::string pluginPath = findFfiPluginPath();
    MUZ_ASSERT(fs::exists(pluginPath));
    // Non-allowlisted rejected
    MUZ_ASSERT_EQ(muz_runtime_load_ffi_library(r1, pluginPath.c_str()), MUZ_ERR_POLICY);
    // Missing allowlisted library rejected
    MUZ_ASSERT_EQ(muz_runtime_allow_ffi_library(r1, "/tmp/does_not_exist_muz.so"), MUZ_OK);
    MUZ_ASSERT(muz_runtime_load_ffi_library(r1, "/tmp/does_not_exist_muz.so") != MUZ_OK);
    // Real allowlisted plugin loads and executes
    MUZ_ASSERT_EQ(muz_runtime_allow_ffi_library(r1, pluginPath.c_str()), MUZ_OK);
    MUZ_ASSERT_EQ(muz_runtime_load_ffi_library(r1, pluginPath.c_str()), MUZ_OK);
    MUZ_ASSERT_EQ(muz_runtime_eval_source(r1, "import \"std/ffi\" as ffi\nsay(ffi.call(\"plugin_mul\", 6, 7))\n", "plug.muz"), MUZ_OK);
    MUZ_ASSERT_CONTAINS(muz_runtime_last_stdout(r1), "42");

    auto libInsp = muz::inspectNativeLibrary(pluginPath);
    MUZ_ASSERT(libInsp.ok);
    MUZ_ASSERT(libInsp.hasFfiPluginInit);
    MUZ_ASSERT_EQ(libInsp.sha256.size(), 64u);

    muz_runtime_destroy(r1);
    muz_runtime_destroy(r2);
}

MUZ_TEST(phase9_local_registry_publish_search_and_duplicate_reject) {
    std::string tmp = p9MakeTemp("muz_p9_reg");
    fs::path proj = fs::path(tmp) / "my_lib";
    fs::path regDir = fs::path(tmp) / "registry";
    fs::create_directories(regDir);
    p9WriteFile(proj / "muz.toml",
                "[package]\n"
                "name = \"phase9_sample_lib\"\n"
                "version = \"0.1.0\"\n"
                "description = \"Sample distributed library\"\n"
                "entry = \"src/lib.muz\"\n");
    p9WriteFile(proj / "src/lib.muz", "pub fn answer() -> int { return 42 }\n");

    std::string err;
    muz::PackageOptions opts;
    opts.projectDir = proj.generic_string();
    opts.registryDir = regDir.generic_string();
    MUZ_ASSERT(muz::initLocalRegistry(regDir.generic_string(), err));

    std::string integrity;
    MUZ_ASSERT(muz::registryPublish(proj.generic_string(), opts, integrity, err));
    MUZ_ASSERT(integrity.size() >= 64u);

    // Duplicate version publish rejected
    std::string dupIntegrity;
    MUZ_ASSERT(!muz::registryPublish(proj.generic_string(), opts, dupIntegrity, err));

    // Search finds published package
    std::vector<muz::RegistryPackageMeta> results;
    MUZ_ASSERT(muz::registrySearch("phase9_sample", opts, results, err));
    MUZ_ASSERT(!results.empty());
    MUZ_ASSERT_EQ(results[0].name, "phase9_sample_lib");
    MUZ_ASSERT_EQ(results[0].version, "0.1.0");

    fs::remove_all(tmp);
}

MUZ_TEST(phase91_muzapp_security_and_muzpkg_extraction) {
    std::string tmp = p9MakeTemp("muz_p91_pkg");
    fs::path proj = fs::path(tmp) / "app";
    p9WriteFile(proj / "muz.toml",
                "[package]\n"
                "name = \"p91_sec_app\"\n"
                "version = \"0.9.4\"\n"
                "entry = \"src/main.muz\"\n"
                "resources = [\"assets/info.txt\"]\n");
    p9WriteFile(proj / "src/main.muz", "say(\"p91-ok\")\n");
    p9WriteFile(proj / "assets/info.txt", "bundled-via-toml\n");

    // 1. muz.toml [package].resources auto-bundled and deduplicated
    muz::AppPackageConfig cfg;
    cfg.projectDir = proj.generic_string();
    cfg.outPath = (fs::path(tmp) / "app.muzapp").generic_string();
    cfg.resources = {"assets/info.txt"};
    auto pr = muz::createAppPackage(cfg);
    MUZ_ASSERT(pr.ok);
    MUZ_ASSERT_EQ(pr.manifest.resources.size(), 1u);
    MUZ_ASSERT_EQ(pr.manifest.resources[0], "resources/assets/info.txt");

    // Helpers to craft custom MUZAPP01 archives for negative verification tests
    auto writeU32 = [](std::string& out, std::uint32_t v) {
        out.push_back(static_cast<char>((v >> 24) & 0xFF));
        out.push_back(static_cast<char>((v >> 16) & 0xFF));
        out.push_back(static_cast<char>((v >> 8) & 0xFF));
        out.push_back(static_cast<char>(v & 0xFF));
    };
    auto buildArchive = [&](const std::vector<std::pair<std::string, std::string>>& items, const fs::path& dst) {
        std::string buf("MUZAPP01", 8);
        writeU32(buf, 1);
        writeU32(buf, static_cast<std::uint32_t>(items.size()));
        for (const auto& [k, v] : items) {
            writeU32(buf, static_cast<std::uint32_t>(k.size()));
            buf.append(k);
            writeU32(buf, static_cast<std::uint32_t>(v.size()));
            buf.append(v);
        }
        p9WriteFile(dst, buf);
    };

    // Valid minimal bytecode for crafting negative archives
    muz::MuzEngine eng;
    muz::DiagnosticEngine diag;
    auto art = eng.compile("say(1)\n", "t.muz", diag);
    MUZ_ASSERT(art.ok);
    std::vector<std::uint8_t> bcVec;
    std::string err;
    MUZ_ASSERT(muz::serializeBytecode(art.bytecode, bcVec, err));
    std::string validBc(reinterpret_cast<const char*>(bcVec.data()), bcVec.size());
    std::string validBcHash = muz::sha256Hex(validBc);

    // 2. Unhashed injected file rejected
    std::string manifestValid =
        std::string("{\"formatVersion\":1,\"name\":\"inj_app\",\"version\":\"1.0.0\",") +
        "\"entry\":\"src/main.muz\",\"runtimeRequirement\":\">=0.9.4\"," +
        "\"bytecodeFile\":\"app.mbc\",\"bytecodeSha256\":\"" + validBcHash + "\"," +
        "\"fileHashes\":{\"app.mbc\":\"" + validBcHash + "\"}}";
    fs::path injPath = fs::path(tmp) / "injected.muzapp";
    buildArchive({{"app-manifest.json", manifestValid}, {"app.mbc", validBc}, {"extra.bin", "evil"}}, injPath);
    MUZ_ASSERT(!muz::inspectAppPackage(injPath.generic_string()).ok);

    // 3. Corrupted bytecode payload (valid 12-byte header + matching SHA-256!) rejected
    std::string badBc = validBc.substr(0, 12) + std::string("GARBAGE_PAYLOAD");
    std::string badBcHash = muz::sha256Hex(badBc);
    std::string manifestBadBc =
        std::string("{\"formatVersion\":1,\"name\":\"badbc_app\",\"version\":\"1.0.0\",") +
        "\"entry\":\"src/main.muz\",\"runtimeRequirement\":\">=0.9.4\"," +
        "\"bytecodeFile\":\"app.mbc\",\"bytecodeSha256\":\"" + badBcHash + "\"," +
        "\"fileHashes\":{\"app.mbc\":\"" + badBcHash + "\"}}";
    fs::path badBcPath = fs::path(tmp) / "badbc.muzapp";
    buildArchive({{"app-manifest.json", manifestBadBc}, {"app.mbc", badBc}}, badBcPath);
    MUZ_ASSERT(!muz::inspectAppPackage(badBcPath.generic_string()).ok);

    // 4. runtimeRequirement mismatch rejected
    std::string manifestFuture =
        std::string("{\"formatVersion\":1,\"name\":\"fut_app\",\"version\":\"1.0.0\",") +
        "\"entry\":\"src/main.muz\",\"runtimeRequirement\":\">=99.0.0\"," +
        "\"bytecodeFile\":\"app.mbc\",\"bytecodeSha256\":\"" + validBcHash + "\"," +
        "\"fileHashes\":{\"app.mbc\":\"" + validBcHash + "\"}}";
    fs::path futPath = fs::path(tmp) / "future.muzapp";
    buildArchive({{"app-manifest.json", manifestFuture}, {"app.mbc", validBc}}, futPath);
    MUZ_ASSERT(!muz::inspectAppPackage(futPath.generic_string()).ok);

#if !defined(_WIN32)
    // 5. Symlinked resource file rejected during packaging
    std::string outsideSecret = (fs::path(tmp) / "outside.txt").generic_string();
    p9WriteFile(outsideSecret, "secret-data\n");
    std::error_code ec;
    fs::create_symlink(outsideSecret, proj / "assets/link.txt", ec);
    if (!ec) {
        muz::AppPackageConfig symCfg = cfg;
        symCfg.outPath = (fs::path(tmp) / "sym.muzapp").generic_string();
        symCfg.resources = {"assets/link.txt"};
        MUZ_ASSERT(!muz::createAppPackage(symCfg).ok);
    }
#endif

    // 6. Real Phase 7 .muzpkg (muzpkg-v1 JSON) inspect, verify, and extract
    fs::path libProj = fs::path(tmp) / "libproj";
    p9WriteFile(libProj / "muz.toml",
                "[package]\n"
                "name = \"p91_lib\"\n"
                "version = \"0.2.0\"\n"
                "entry = \"src/lib.muz\"\n");
    p9WriteFile(libProj / "src/lib.muz", "pub fn val() -> int { return 7 }\n");
    std::string archiveBytes, integrity;
    muz::PackageOptions popts;
    MUZ_ASSERT(muz::packPackageDirectory(libProj.generic_string(), archiveBytes, integrity, err, popts));
    fs::path muzpkgFile = fs::path(tmp) / "p91_lib-0.2.0.muzpkg";
    p9WriteFile(muzpkgFile, archiveBytes);
    auto pkgInsp = muz::inspectAppPackage(muzpkgFile.generic_string());
    MUZ_ASSERT(pkgInsp.ok);
    MUZ_ASSERT_EQ(pkgInsp.formatKind, "muzpkg");
    MUZ_ASSERT_EQ(pkgInsp.manifest.name, "p91_lib");
    fs::path extractDir = fs::path(tmp) / "extracted_pkg";
    MUZ_ASSERT(muz::extractAppPackage(muzpkgFile.generic_string(), extractDir.generic_string(), pkgInsp.sha256, err));
    MUZ_ASSERT(fs::exists(extractDir / "src/lib.muz"));

    fs::remove_all(tmp);
}

MUZ_TEST(phase91_ffi_sandbox_and_registry_hardening) {
    std::string tmp = p9MakeTemp("muz_p91_sec");

    // 1. sandboxStrict clears fsRoots in EnvironmentManager::toRuntimePolicy()
    muz::ExecutionEnvironment strictEnv = muz::makePresetEnvironment(muz::ExecutionProfileKind::Sandboxed);
    strictEnv.sandboxStrict = true;
    strictEnv.fsRoots = {tmp};
    muz::RuntimePolicy pol;
    std::string err;
    MUZ_ASSERT(muz::toRuntimePolicy(strictEnv, tmp, pol, err));
    MUZ_ASSERT(pol.fsRoots.empty());

    // 2. C API enforces sandboxStrict rejection for fs/env/ffi grants
    muz_runtime_t* rt = muz_runtime_create();
    MUZ_ASSERT_EQ(muz_runtime_set_sandbox_strict(rt, 1), MUZ_OK);
    MUZ_ASSERT_EQ(muz_runtime_add_fs_root(rt, tmp.c_str()), MUZ_ERR_POLICY);
    MUZ_ASSERT_EQ(muz_runtime_set_allow_env(rt, 1), MUZ_ERR_POLICY);
    MUZ_ASSERT_EQ(muz_runtime_allow_env_key(rt, "HOME"), MUZ_ERR_POLICY);
    MUZ_ASSERT_EQ(muz_runtime_set_env_override(rt, "K", "V"), MUZ_ERR_POLICY);
    std::string pluginPath = findFfiPluginPath();
    MUZ_ASSERT_EQ(muz_runtime_allow_ffi_library(rt, pluginPath.c_str()), MUZ_ERR_POLICY);
    muz_runtime_destroy(rt);

    // 3. inspectNativeLibrary rejects non-ELF fake shared library before dlopen
    fs::path fakeLib = fs::path(tmp) / "fake.so";
    p9WriteFile(fakeLib, "not an elf binary at all");
    auto badInsp = muz::inspectNativeLibrary(fakeLib.generic_string());
    MUZ_ASSERT(!badInsp.ok);

    // 4. Plugin duplicate load idempotency & policy re-check on invoke
    MUZ_ASSERT(fs::exists(pluginPath));
    muz_runtime_t* prt = muz_runtime_create();
    MUZ_ASSERT_EQ(muz_runtime_set_allow_ffi(prt, 1), MUZ_OK);
    MUZ_ASSERT_EQ(muz_runtime_allow_ffi_library(prt, pluginPath.c_str()), MUZ_OK);
    MUZ_ASSERT_EQ(muz_runtime_load_ffi_library(prt, pluginPath.c_str()), MUZ_OK);
    MUZ_ASSERT_EQ(muz_runtime_load_ffi_library(prt, pluginPath.c_str()), MUZ_OK); // idempotent second load
    MUZ_ASSERT_EQ(muz_runtime_eval_source(prt, "import \"std/ffi\" as ffi\nsay(ffi.call(\"plugin_mul\", 6, 7))\n", "idem.muz"), MUZ_OK);
    MUZ_ASSERT_CONTAINS(muz_runtime_last_stdout(prt), "42");
    MUZ_ASSERT_EQ(muz_runtime_set_allow_ffi(prt, 0), MUZ_OK);
    MUZ_ASSERT(muz_runtime_eval_source(prt, "import \"std/ffi\" as ffi\nsay(ffi.call(\"plugin_mul\", 6, 7))\n", "deny.muz") != MUZ_OK);
    muz_runtime_destroy(prt);

    // Tighten allowedFfiLibraries after registration: invoke must re-check sourceLibrary
    muz::FfiRegistry reg;
    muz::FfiSignature ps;
    ps.name = "plug_fn";
    ps.paramTypes = {muz::FfiType::Int};
    ps.returnType = muz::FfiType::Int;
    MUZ_ASSERT(reg.registerFunction(ps, [](const std::vector<muz::Value>& args, muz::Value& out, std::string&) {
        out = muz::Value::makeInt(args[0].asInt() * 2);
        return true;
    }, pluginPath, err));
    muz::RuntimePolicy allowPol;
    allowPol.allowFfi = true;
    allowPol.allowedFfiLibraries.push_back(pluginPath);
    std::vector<muz::Value> mulArgs = {muz::Value::makeInt(21)};
    muz::Value mulOut;
    MUZ_ASSERT(reg.invoke("plug_fn", mulArgs, allowPol, mulOut, err));
    MUZ_ASSERT_EQ(mulOut.asInt(), 42);
    muz::RuntimePolicy tightPol;
    tightPol.allowFfi = true;
    MUZ_ASSERT(!reg.invoke("plug_fn", mulArgs, tightPol, mulOut, err));

    // 5. Registry path-traversal version & wrong protocol rejected + atomic failure on path dep
    fs::path regDir = fs::path(tmp) / "reg";
    MUZ_ASSERT(muz::initLocalRegistry(regDir.generic_string(), err));
    p9WriteFile(regDir / "index.json",
                "{\"protocol\":\"muz-registry-v1\",\"packages\":{\"evil\":[\"../../etc/passwd\"]}}");
    muz::PackageOptions ropts;
    ropts.registryDir = regDir.generic_string();
    muz::RegistryPackageMeta meta;
    MUZ_ASSERT(!muz::registryGetPackageMeta("evil", "../../etc/passwd", ropts, meta, err));

    p9WriteFile(regDir / "index.json",
                "{\"protocol\":\"muz-registry-v99\",\"packages\":{}}");
    std::vector<muz::RegistryPackageMeta> found;
    MUZ_ASSERT(!muz::registrySearch("", ropts, found, err));

    // Valid registry refuses publishing package with path dependency without leaving orphan files
    fs::path cleanReg = fs::path(tmp) / "clean_reg";
    MUZ_ASSERT(muz::initLocalRegistry(cleanReg.generic_string(), err));
    fs::path badPkg = fs::path(tmp) / "bad_pub";
    p9WriteFile(badPkg / "muz.toml",
                "[package]\n"
                "name = \"bad_dep_pkg\"\n"
                "version = \"0.1.0\"\n"
                "entry = \"src/lib.muz\"\n"
                "[dependencies]\n"
                "local_dep = { path = \"../other\" }\n");
    p9WriteFile(badPkg / "src/lib.muz", "pub fn x() -> int { return 1 }\n");
    muz::PackageOptions pubOpts;
    pubOpts.projectDir = badPkg.generic_string();
    pubOpts.registryDir = cleanReg.generic_string();
    std::string outInt;
    MUZ_ASSERT(!muz::registryPublish(badPkg.generic_string(), pubOpts, outInt, err));
    MUZ_ASSERT(!fs::exists(cleanReg / "packages/bad_dep_pkg"));

    fs::remove_all(tmp);
}

void registerPhase9Tests() {
    // Registered via static MUZ_TEST initializers.
}
