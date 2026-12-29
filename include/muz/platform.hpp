#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace muz {

enum class HostOs {
    Linux,
    Windows,
    MacOS,
    Android,
    Wasm,
    Unknown
};

enum class HostArch {
    X86_64,
    Arm64,
    Wasm32,
    Unknown
};

struct HostPlatformInfo {
    std::string targetId;        // e.g. "linux-x86_64"
    HostOs os = HostOs::Unknown;
    std::string osName;          // "linux", "windows", "macos", "android", "wasm"
    HostArch arch = HostArch::Unknown;
    std::string archName;        // "x86_64", "arm64", "wasm32"
    std::string osDetail;        // e.g. "Debian 12 / glibc 2.36" or "Termux"
    bool isTermux = false;
    bool isPosix = false;
    bool isLittleEndian = true;
    std::uint32_t pointerBits = 64;
    std::string exeSuffix;       // "" or ".exe"
    std::string sharedLibPrefix; // "lib" or ""
    std::string sharedLibSuffix; // ".so", ".dylib", ".dll", ".wasm"
    std::string staticLibPrefix; // "lib" or ""
    std::string staticLibSuffix; // ".a", ".lib"
    char pathSeparator = '/';
    std::string compilerName;    // e.g. "g++", "clang++", "msvc"
    std::string compilerVersion;
    std::string defaultInstallPrefix;
};

struct ToolchainInfo {
    std::string name;
    std::string path;
    std::string version;
    bool available = false;
};

struct TargetSpec {
    std::string id;               // e.g. "linux-x86_64"
    std::string displayName;
    std::string osName;
    std::string archName;
    std::string exeSuffix;
    std::string sharedLibSuffix;
    std::string backendKind;      // "bytecode+launcher", "wasm-host", "bytecode-only"
    std::string buildMode;        // "native", "cross", "unavailable"
    bool available = false;
    bool testedOnHost = false;
    std::string requiredToolchain;
    std::string resolvedToolchainPath;
    std::string notes;
};

// Host detection & target registry
HostPlatformInfo detectHostPlatform();
std::vector<ToolchainInfo> detectAvailableToolchains();
std::vector<TargetSpec> listSupportedTargets();
bool findTargetSpec(const std::string& targetId, TargetSpec& outSpec);
bool isKnownTargetId(const std::string& targetId);

// Cross-platform filesystem & path helpers
std::string normalizePlatformPath(const std::string& rawPath);
std::string findExecutableInPath(const std::string& name);
std::string currentExecutablePath();
std::string currentExecutableDir();
bool createSafeTempDirectory(const std::string& prefix, std::string& outDir, std::string& outError);

// Safe RAII cross-platform dynamic library wrapper
// Uses dlopen/dlsym/dlclose on POSIX (Linux/macOS/Android) and LoadLibraryA/GetProcAddress/FreeLibrary on Windows.
class DynamicLibrary {
public:
    DynamicLibrary() = default;
    ~DynamicLibrary();

    DynamicLibrary(const DynamicLibrary&) = delete;
    DynamicLibrary& operator=(const DynamicLibrary&) = delete;

    DynamicLibrary(DynamicLibrary&& other) noexcept;
    DynamicLibrary& operator=(DynamicLibrary&& other) noexcept;

    bool open(const std::string& path, std::string& outError);
    void close() noexcept;
    bool isOpen() const noexcept { return handle_ != nullptr; }
    const std::string& path() const noexcept { return path_; }

    void* symbol(const std::string& symbolName, std::string& outError) const;

    static bool isSupportedOnHost() noexcept;

private:
    void* handle_ = nullptr;
    std::string path_;
};

// JSON serialization helpers
std::string hostPlatformInfoToJson(const HostPlatformInfo& info);
std::string toolchainsToJson(const std::vector<ToolchainInfo>& tools);
std::string targetsToJson(const std::vector<TargetSpec>& targets);

} // namespace muz
