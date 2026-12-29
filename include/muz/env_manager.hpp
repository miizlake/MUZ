#pragma once

#include "muz/runtime_env.hpp"

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace muz {

enum class ExecutionProfileKind {
    Development,
    Testing,
    Debugging,
    Production,
    Sandboxed,
    SelfhostDev
};

std::string executionProfileName(ExecutionProfileKind kind);
bool parseExecutionProfileKind(const std::string& name, ExecutionProfileKind& outKind);

struct ExecutionEnvironment {
    std::string name = "development";
    ExecutionProfileKind profile = ExecutionProfileKind::Development;
    std::string description;
    std::string workingDir = ".";
    std::string entryFile = "src/main.muz";
    std::vector<std::string> modulePaths;
    std::vector<std::string> fsRoots;
    std::vector<std::string> scriptArgs;

    bool allowEnv = true;
    bool allowChdir = false;
    std::vector<std::string> allowedEnvKeys;
    std::map<std::string, std::string> envVars;

    std::size_t maxMemoryBytes = 64ULL * 1024ULL * 1024ULL;
    std::size_t maxSteps = 20000000ULL;
    std::size_t maxCallDepth = 256;
    std::size_t maxFileBytes = 16ULL * 1024ULL * 1024ULL;
    std::size_t maxJsonDepth = 64;
    std::size_t maxJsonBytes = 4ULL * 1024ULL * 1024ULL;
    std::size_t maxRegexPatternLen = 1024;
    std::size_t maxRegexInputLen = 262144;
    std::size_t maxTasks = 1024;
    std::size_t maxGeneratorDepth = 64;

    bool sandboxStrict = false;
    bool traceModules = false;
    bool isPreset = false;
};

struct EnvironmentDiagnostic {
    std::string severity; // "error", "warning", "info"
    std::string field;
    std::string message;
};

struct EffectivePermissions {
    std::string envName;
    std::string profile;
    std::string resolvedWorkingDir;
    std::vector<std::string> effectiveFsRoots;
    std::vector<std::string> effectiveModulePaths;
    std::string envAccessMode; // "disabled", "allowlist+overrides", "host-unrestricted"
    std::vector<std::string> exposedEnvKeys;
    bool allowChdir = false;
    bool sandboxStrict = false;
    std::size_t maxMemoryBytes = 0;
    std::size_t maxSteps = 0;
    std::size_t maxCallDepth = 0;
    std::size_t maxFileBytes = 0;
    std::size_t maxJsonDepth = 0;
    std::size_t maxJsonBytes = 0;
    std::size_t maxRegexPatternLen = 0;
    std::size_t maxRegexInputLen = 0;
    std::size_t maxTasks = 0;
    std::size_t maxGeneratorDepth = 0;
};

struct EnvironmentStore {
    std::string activeEnvironment = "development";
    std::vector<ExecutionEnvironment> environments;
};

struct BuildReport {
    bool ok = false;
    std::string projectName;
    std::string version;
    std::string environment;
    std::string entryFile;
    std::string artifactBytecodePath;
    std::string artifactPackagePath;
    std::string buildManifestPath;
    std::string bytecodeSha256;
    std::string packageSha256;
    std::string hostPlatform; // Honest tested host target e.g. "linux-x86_64"
    std::size_t functionCount = 0;
    std::size_t globalCount = 0;
    std::size_t moduleCount = 0;
    std::size_t bytecodeBytes = 0;
    std::vector<std::string> warnings;
    std::string error;
};

ExecutionEnvironment makePresetEnvironment(ExecutionProfileKind kind);
EnvironmentStore makeDefaultEnvironmentStore();

bool loadEnvironmentStore(const std::string& projectDir,
                          EnvironmentStore& outStore,
                          std::string& outError);
bool saveEnvironmentStore(const std::string& projectDir,
                          const EnvironmentStore& store,
                          std::string& outError);

const ExecutionEnvironment* findEnvironment(const EnvironmentStore& store, const std::string& name);
bool upsertEnvironment(EnvironmentStore& store,
                       const ExecutionEnvironment& env,
                       std::string& outError);
bool deleteEnvironment(EnvironmentStore& store,
                       const std::string& name,
                       std::string& outError);
bool selectActiveEnvironment(EnvironmentStore& store,
                             const std::string& name,
                             std::string& outError);

std::vector<EnvironmentDiagnostic> validateEnvironment(const ExecutionEnvironment& env,
                                                       const std::string& projectDir);
EffectivePermissions inspectEffectivePermissions(const ExecutionEnvironment& env,
                                                 const std::string& projectDir);
bool toRuntimePolicy(const ExecutionEnvironment& env,
                     const std::string& projectDir,
                     RuntimePolicy& outPolicy,
                     std::string& outError);

std::string environmentStoreToJson(const EnvironmentStore& store, const std::string& projectDir);
bool parseEnvironmentFromJsonString(const std::string& jsonText,
                                    ExecutionEnvironment& outEnv,
                                    std::string& outError);
std::string effectivePermissionsToJson(const EffectivePermissions& perms);
std::string environmentDiagnosticsToJson(const std::vector<EnvironmentDiagnostic>& diags);

std::string detectHostPlatformId();

BuildReport buildProject(const std::string& projectDir,
                         const std::string& envName = "production",
                         const std::string& outDir = "dist",
                         bool includePackage = true);
std::string buildReportToJson(const BuildReport& report);

} // namespace muz
