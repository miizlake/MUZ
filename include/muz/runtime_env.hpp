#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

namespace muz {

class FfiRegistry;

struct RuntimePolicy {
    // Module loading
    std::vector<std::string> moduleRoots;
    std::vector<std::string> moduleSearchPaths;
    std::size_t maxModuleBytes = 4ULL * 1024ULL * 1024ULL;
    std::size_t maxModules = 256;
    std::size_t maxImportDepth = 64;
    bool traceModules = false;

    // Filesystem sandbox (empty fsRoots = NO filesystem access permitted by default)
    std::vector<std::string> fsRoots;
    std::size_t maxFileBytes = 16ULL * 1024ULL * 1024ULL;

    // JSON limits
    std::size_t maxJsonDepth = 64;
    std::size_t maxJsonBytes = 4ULL * 1024ULL * 1024ULL;

    // Regex limits
    std::size_t maxRegexPatternLen = 1024;
    std::size_t maxRegexInputLen = 262144;

    // Environment & process controls
    bool allowEnv = true;
    bool allowChdir = false;
    std::vector<std::string> allowedEnvKeys; // If non-empty, restricts host getenv to explicit keys
    std::unordered_map<std::string, std::string> envOverrides;
    std::string executableName = "muz";
    std::vector<std::string> scriptArgs;

    // Async / generator limits (MUZ 0.4.0)
    std::size_t maxTasks = 1024;
    std::size_t maxGeneratorDepth = 64;

    // Native interoperability & FFI policy (MUZ 0.9.0 — default-deny)
    bool sandboxStrict = false;
    bool allowFfi = false;
    std::vector<std::string> allowedFfiLibraries;

    // Helpers
    void addFsRoot(std::string dir) { fsRoots.push_back(std::move(dir)); }
    void addModuleRoot(std::string dir) { moduleRoots.push_back(std::move(dir)); }
    void addModuleSearchPath(std::string dir) { moduleSearchPaths.push_back(std::move(dir)); }
    void allowEnvKey(std::string key) { allowedEnvKeys.push_back(std::move(key)); }
    void allowFfiLibrary(std::string libPath) { allowedFfiLibraries.push_back(std::move(libPath)); }
    void setEnvOverride(std::string key, std::string value) { envOverrides[std::move(key)] = std::move(value); }
};

struct RuntimeState {
    RuntimePolicy policy;
    std::mt19937_64 rng{0x9E3779B97F4A7C15ULL};
    bool exitRequested = false;
    int exitCode = 0;
    std::shared_ptr<FfiRegistry> ffi;
    void* cRuntimeOpaque = nullptr;

    void resetExecutionFlags() noexcept {
        exitRequested = false;
        exitCode = 0;
    }
};

} // namespace muz
