#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace muz {

struct SelfhostStageResult {
    std::size_t stage = 0; // 1 = C++ compiles selfhost -> stage1.mbc, 2 = stage1 VM -> stage2.mbc, 3 = stage2 VM -> stage3.mbc
    bool ok = false;
    std::size_t bytecodeBytes = 0;
    std::string sha256;
    double durationMs = 0.0;
    std::string outputPath;
    std::string error;
};

struct SelfhostBootstrapConfig {
    std::string entryFile = "selfhost/muzc/main.muz";
    std::vector<std::string> modulePaths = {"selfhost/muzc"};
    std::string workDir = "build/selfhost";
    std::size_t maxSteps = 0; // 0 = unlimited for bootstrap compiler passes
    std::size_t maxMemoryBytes = 256ULL * 1024ULL * 1024ULL;
};

struct SelfhostBootstrapReport {
    bool ok = false;
    bool fixpointReached = false;
    SelfhostStageResult stage1;
    SelfhostStageResult stage2;
    SelfhostStageResult stage3;
    std::string error;
};

struct SelfhostCompileResult {
    bool ok = false;
    std::string inputPath;
    std::string outputPath;
    std::string sha256;
    std::size_t bytecodeBytes = 0;
    double durationMs = 0.0;
    std::string compilerStdout;
    std::string compilerStderr;
    std::string error;
};

struct SelfhostDiffCaseResult {
    std::string name;
    std::string kind; // "compile-run", "compile-reject", "runtime-error"
    bool ok = false;
    int cppExitCode = -1;
    int selfhostExitCode = -1;
    std::string cppOutput;
    std::string selfhostOutput;
    std::string diffNote;
};

struct SelfhostDiffReport {
    bool ok = false;
    std::size_t total = 0;
    std::size_t passed = 0;
    std::size_t failed = 0;
    std::vector<SelfhostDiffCaseResult> cases;
    std::string error;
};

struct SelfhostIndependenceReport {
    bool ok = false;
    std::size_t filesScanned = 0;
    bool bytecodeChecked = false;
    std::string bytecodePath;
    std::size_t bytecodeFunctions = 0;
    std::vector<std::string> bytecodeBuiltinsUsed;
    std::vector<std::string> findings;
    std::vector<std::string> allowedNativeDeps;
};

SelfhostBootstrapReport runSelfhostBootstrap(const SelfhostBootstrapConfig& config = {});

SelfhostIndependenceReport verifySelfhostIndependence(const std::string& selfhostDir = "selfhost/muzc",
                                                      const std::string& bytecodePath = "");

SelfhostCompileResult compileWithSelfhostBytecode(const std::string& compilerBytecodePath,
                                                  const std::string& inputMuzPath,
                                                  const std::string& outputBytecodePath,
                                                  const std::vector<std::string>& modulePaths = {},
                                                  const std::vector<std::string>& extraArgs = {},
                                                  std::size_t maxMemoryBytes = 256ULL * 1024ULL * 1024ULL);

SelfhostDiffReport runSelfhostDifferentialSuite(const std::string& stage2BytecodePath,
                                                const std::string& tempDir = "build/selfhost/diff");

std::string selfhostBootstrapReportToJson(const SelfhostBootstrapReport& report);
std::string selfhostIndependenceReportToJson(const SelfhostIndependenceReport& report);
std::string selfhostCompileResultToJson(const SelfhostCompileResult& result);
std::string selfhostDiffReportToJson(const SelfhostDiffReport& report);

} // namespace muz
