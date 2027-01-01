#include "muz/platform.hpp"

#include "muz/json.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#elif defined(__APPLE__)
#  include <dlfcn.h>
#  include <mach-o/dyld.h>
#  include <sys/wait.h>
#  include <unistd.h>
#elif defined(__EMSCRIPTEN__) || defined(__wasi__)
#  include <unistd.h>
#else
#  include <dlfcn.h>
#  include <sys/wait.h>
#  include <unistd.h>
#  if defined(__GLIBC__)
#    include <gnu/libc-version.h>
#  endif
#endif

namespace fs = std::filesystem;

namespace muz {

namespace {

bool isLittleEndianHost() noexcept {
    std::uint16_t v = 1;
    std::uint8_t b = 0;
    std::memcpy(&b, &v, 1);
    return b == 1;
}

std::string trimLine(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) {
        s.pop_back();
    }
    std::size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t')) ++start;
    return s.substr(start);
}

std::string readOsReleasePrettyName() {
    std::ifstream ifs("/etc/os-release");
    if (!ifs) return "";
    std::string line;
    while (std::getline(ifs, line)) {
        if (line.rfind("PRETTY_NAME=", 0) == 0) {
            std::string val = line.substr(12);
            if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
                val = val.substr(1, val.size() - 2);
            }
            return trimLine(val);
        }
    }
    return "";
}

std::string probeCommandVersion(const std::string& exePath) {
    if (exePath.empty()) return "";
#if defined(_WIN32)
    return "available";
#elif defined(__EMSCRIPTEN__) || defined(__wasi__)
    return "available";
#else
    if (exePath.find('\0') != std::string::npos) return "";
    int pipeFds[2] = {-1, -1};
    if (::pipe(pipeFds) != 0) return "";
    pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pipeFds[0]);
        ::close(pipeFds[1]);
        return "";
    }
    if (pid == 0) {
        ::close(pipeFds[0]);
        ::dup2(pipeFds[1], STDOUT_FILENO);
        ::close(pipeFds[1]);
        // Silence stderr by opening /dev/null if available
        FILE* devNull = std::fopen("/dev/null", "w");
        if (devNull) {
            ::dup2(fileno(devNull), STDERR_FILENO);
            std::fclose(devNull);
        }
        char* const argv[] = {
            const_cast<char*>(exePath.c_str()),
            const_cast<char*>("--version"),
            nullptr
        };
        ::execv(exePath.c_str(), argv);
        ::_exit(127);
    }
    ::close(pipeFds[1]);
    std::string raw;
    std::array<char, 256> buf{};
    ssize_t n = 0;
    while ((n = ::read(pipeFds[0], buf.data(), buf.size())) > 0 && raw.size() < 4096) {
        raw.append(buf.data(), static_cast<std::size_t>(n));
        if (raw.find('\n') != std::string::npos) break;
    }
    ::close(pipeFds[0]);
    int status = 0;
    ::waitpid(pid, &status, 0);
    std::size_t nl = raw.find('\n');
    std::string firstLine = (nl == std::string::npos) ? raw : raw.substr(0, nl);
    return trimLine(firstLine);
#endif
}

DictKey strKey(const std::string& k) {
    DictKey dk;
    dk.kind = DictKey::Kind::String;
    dk.strVal = k;
    return dk;
}
std::shared_ptr<DictData> makeJsonObj() { return std::make_shared<DictData>(); }
void jStr(const std::shared_ptr<DictData>& d, const std::string& k, const std::string& v) {
    d->set(strKey(k), Value::makeString(k), Value::makeString(v));
}
void jBool(const std::shared_ptr<DictData>& d, const std::string& k, bool v) {
    d->set(strKey(k), Value::makeString(k), Value::makeBool(v));
}
void jInt(const std::shared_ptr<DictData>& d, const std::string& k, std::int64_t v) {
    d->set(strKey(k), Value::makeString(k), Value::makeInt(v));
}
std::string toJsonStr(const Value& v) {
    std::string out, err;
    if (!stringifyJson(v, out, err, false, 2, JsonLimits{32, 1024 * 1024})) return "{}";
    return out;
}

} // namespace

HostPlatformInfo detectHostPlatform() {
    HostPlatformInfo info;
    info.isLittleEndian = isLittleEndianHost();
    info.pointerBits = static_cast<std::uint32_t>(sizeof(void*) * 8);

#if defined(__ANDROID__)
    info.os = HostOs::Android;
    info.osName = "android";
    info.isPosix = true;
    info.exeSuffix = "";
    info.sharedLibPrefix = "lib";
    info.sharedLibSuffix = ".so";
    info.staticLibPrefix = "lib";
    info.staticLibSuffix = ".a";
    info.pathSeparator = '/';
    const char* tv = std::getenv("TERMUX_VERSION");
    const char* pfx = std::getenv("PREFIX");
    if ((tv && *tv) || (pfx && std::string(pfx).find("com.termux") != std::string::npos)) {
        info.isTermux = true;
        info.osDetail = tv && *tv ? ("Termux " + std::string(tv)) : "Termux";
        info.defaultInstallPrefix = (pfx && *pfx) ? std::string(pfx) : "/data/data/com.termux/files/usr";
    } else {
        info.osDetail = "Android NDK/Bionic";
        info.defaultInstallPrefix = "/data/local/tmp/muz";
    }
#elif defined(_WIN32)
    info.os = HostOs::Windows;
    info.osName = "windows";
    info.isPosix = false;
    info.exeSuffix = ".exe";
    info.sharedLibPrefix = "";
    info.sharedLibSuffix = ".dll";
    info.staticLibPrefix = "";
    info.staticLibSuffix = ".lib";
    info.pathSeparator = '\\';
    info.osDetail = "Windows";
    info.defaultInstallPrefix = "C:\\Program Files\\MUZ";
#elif defined(__APPLE__)
    info.os = HostOs::MacOS;
    info.osName = "macos";
    info.isPosix = true;
    info.exeSuffix = "";
    info.sharedLibPrefix = "lib";
    info.sharedLibSuffix = ".dylib";
    info.staticLibPrefix = "lib";
    info.staticLibSuffix = ".a";
    info.pathSeparator = '/';
    info.osDetail = "macOS";
    info.defaultInstallPrefix = "/usr/local";
#elif defined(__EMSCRIPTEN__) || defined(__wasi__)
    info.os = HostOs::Wasm;
#  if defined(__wasi__)
    info.osName = "wasi";
    info.osDetail = "WebAssembly (WASI)";
#  else
    info.osName = "wasm";
    info.osDetail = "WebAssembly (Emscripten)";
#  endif
    info.isPosix = false;
    info.exeSuffix = ".wasm";
    info.sharedLibPrefix = "";
    info.sharedLibSuffix = ".wasm";
    info.staticLibPrefix = "lib";
    info.staticLibSuffix = ".a";
    info.pathSeparator = '/';
    info.defaultInstallPrefix = "/";
#elif defined(__linux__)
    info.os = HostOs::Linux;
    info.osName = "linux";
    info.isPosix = true;
    info.exeSuffix = "";
    info.sharedLibPrefix = "lib";
    info.sharedLibSuffix = ".so";
    info.staticLibPrefix = "lib";
    info.staticLibSuffix = ".a";
    info.pathSeparator = '/';
    std::string pretty = readOsReleasePrettyName();
#  if defined(__GLIBC__)
    std::string glibc = std::string("glibc ") + gnu_get_libc_version();
    info.osDetail = pretty.empty() ? glibc : (pretty + " (" + glibc + ")");
#  else
    info.osDetail = pretty.empty() ? "Linux" : pretty;
#  endif
    const char* tv = std::getenv("TERMUX_VERSION");
    const char* pfx = std::getenv("PREFIX");
    if ((tv && *tv) || (pfx && std::string(pfx).find("com.termux") != std::string::npos)) {
        info.isTermux = true;
        info.defaultInstallPrefix = (pfx && *pfx) ? std::string(pfx) : "/data/data/com.termux/files/usr";
    } else {
        info.defaultInstallPrefix = "/usr/local";
    }
#else
    info.os = HostOs::Unknown;
    info.osName = "unknown";
    info.osDetail = "Unknown OS";
    info.defaultInstallPrefix = "/usr/local";
#endif

#if defined(__wasm32__) || defined(__EMSCRIPTEN__) || defined(__wasi__)
    info.arch = HostArch::Wasm32;
    info.archName = "wasm32";
#elif defined(__aarch64__) || defined(_M_ARM64)
    info.arch = HostArch::Arm64;
    info.archName = "arm64";
#elif defined(__x86_64__) || defined(_M_X64)
    info.arch = HostArch::X86_64;
    info.archName = "x86_64";
#else
    info.arch = HostArch::Unknown;
    info.archName = "unknown";
#endif

    if (info.os == HostOs::Wasm) {
#if defined(__wasi__)
        info.targetId = "wasm32-wasi";
#else
        info.targetId = "wasm32";
#endif
    } else {
        info.targetId = info.osName + "-" + info.archName;
    }

#if defined(__clang__)
    info.compilerName = "clang++";
    info.compilerVersion = __clang_version__;
#elif defined(_MSC_VER)
    info.compilerName = "msvc";
    info.compilerVersion = std::to_string(_MSC_VER);
#elif defined(__GNUC__)
    info.compilerName = "g++";
    info.compilerVersion = __VERSION__;
#else
    info.compilerName = "unknown";
    info.compilerVersion = "unknown";
#endif

    return info;
}

std::string findExecutableInPath(const std::string& name) {
    if (name.empty()) return "";
    const char* pathEnv = std::getenv("PATH");
    if (!pathEnv || !*pathEnv) return "";
#if defined(_WIN32)
    constexpr char kSep = ';';
#else
    constexpr char kSep = ':';
#endif
    std::string pathStr(pathEnv);
    std::size_t pos = 0;
    std::error_code ec;
    while (pos <= pathStr.size()) {
        std::size_t next = pathStr.find(kSep, pos);
        std::string dir = (next == std::string::npos) ? pathStr.substr(pos) : pathStr.substr(pos, next - pos);
#if defined(_WIN32)
        while (!dir.empty() && (dir.front() == ' ' || dir.front() == '\t')) dir.erase(dir.begin());
        while (!dir.empty() && (dir.back() == ' ' || dir.back() == '\t')) dir.pop_back();
        if (dir.size() >= 2 && dir.front() == '"' && dir.back() == '"') {
            dir = dir.substr(1, dir.size() - 2);
        }
#endif
        if (!dir.empty()) {
            fs::path cand = fs::path(dir) / name;
            if (fs::exists(cand, ec) && fs::is_regular_file(cand, ec)) {
#if defined(_WIN32)
                return cand.generic_string();
#elif defined(__wasi__)
                return cand.generic_string();
#else
                if (::access(cand.c_str(), X_OK) == 0) {
                    return cand.generic_string();
                }
#endif
            }
#if defined(_WIN32)
            if (cand.extension().empty()) {
                for (const char* ext : {".exe", ".cmd", ".bat"}) {
                    fs::path withExt = fs::path(dir) / (name + ext);
                    ec.clear();
                    if (fs::exists(withExt, ec) && fs::is_regular_file(withExt, ec)) {
                        return withExt.generic_string();
                    }
                }
            }
#endif
        }
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    return "";
}

std::vector<ToolchainInfo> detectAvailableToolchains() {
    const std::vector<std::string> candidates = {
        "g++",
        "gcc",
        "clang++",
        "cl",
        "cmake",
        "ar",
        "x86_64-linux-gnu-g++",
        "aarch64-linux-gnu-g++",
        "x86_64-w64-mingw32-g++",
        "aarch64-w64-mingw32-g++",
        "aarch64-linux-android-clang++",
        "em++",
        "emcc",
        "rustc",
        "node",
        "python3"
    };
    std::vector<ToolchainInfo> out;
    out.reserve(candidates.size());
    for (const auto& name : candidates) {
        ToolchainInfo t;
        t.name = name;
        t.path = findExecutableInPath(name);
        t.available = !t.path.empty();
        if (t.available && (name == "g++" || name == "gcc" || name == "clang++" || name == "cmake" ||
                            name == "node" || name == "python3" || name == "em++" ||
                            name == "x86_64-linux-gnu-g++" || name == "aarch64-linux-gnu-g++" ||
                            name == "x86_64-w64-mingw32-g++" || name == "aarch64-linux-android-clang++")) {
            t.version = probeCommandVersion(t.path);
        }
        out.push_back(std::move(t));
    }
    return out;
}

std::vector<TargetSpec> listSupportedTargets() {
    const HostPlatformInfo host = detectHostPlatform();
    const std::string gpp = findExecutableInPath("g++");
    const std::string clangpp = findExecutableInPath("clang++");
    const std::string msvcCl =
#if defined(_WIN32)
        findExecutableInPath("cl");
#else
        "";
#endif
    const std::string nativeCpp = !gpp.empty() ? gpp : (!clangpp.empty() ? clangpp : msvcCl);
    const std::string arm64Linux = findExecutableInPath("aarch64-linux-gnu-g++");
    const std::string mingwX64 = findExecutableInPath("x86_64-w64-mingw32-g++");
    const std::string mingwArm = findExecutableInPath("aarch64-w64-mingw32-g++");
    const std::string ndkArm64 = findExecutableInPath("aarch64-linux-android-clang++");
    const std::string empp = findExecutableInPath("em++");

    std::vector<TargetSpec> targets;

    auto add = [&](TargetSpec s) {
        s.testedOnHost = (s.id == host.targetId);
        targets.push_back(std::move(s));
    };

    // Linux x86_64
    {
        TargetSpec s;
        s.id = "linux-x86_64";
        s.displayName = "Linux (x86_64)";
        s.osName = "linux";
        s.archName = "x86_64";
        s.exeSuffix = "";
        s.sharedLibSuffix = ".so";
        s.backendKind = "bytecode+launcher";
        s.requiredToolchain = "g++ or clang++";
        if (host.targetId == s.id && !nativeCpp.empty()) {
            s.available = true;
            s.buildMode = "native";
            s.resolvedToolchainPath = nativeCpp;
            s.notes = "Native host target verified on " + host.osDetail + ".";
        } else {
            s.available = false;
            s.buildMode = "unavailable";
            s.notes = "Requires Linux x86_64 host or x86_64-linux-gnu-g++ cross-toolchain.";
        }
        add(std::move(s));
    }

    // Linux ARM64
    {
        TargetSpec s;
        s.id = "linux-arm64";
        s.displayName = "Linux (ARM64 / aarch64)";
        s.osName = "linux";
        s.archName = "arm64";
        s.exeSuffix = "";
        s.sharedLibSuffix = ".so";
        s.backendKind = "bytecode+launcher";
        s.requiredToolchain = "aarch64-linux-gnu-g++";
        if (host.targetId == s.id && !nativeCpp.empty()) {
            s.available = true;
            s.buildMode = "native";
            s.resolvedToolchainPath = nativeCpp;
            s.notes = "Native host ARM64 build.";
        } else if (!arm64Linux.empty()) {
            s.available = true;
            s.buildMode = "cross";
            s.resolvedToolchainPath = arm64Linux;
            s.notes = "Cross-compilation toolchain detected; runtime execution NOT tested on this host.";
        } else {
            s.available = false;
            s.buildMode = "unavailable";
            s.notes = "Toolchain 'aarch64-linux-gnu-g++' not installed on this host.";
        }
        add(std::move(s));
    }

    // Windows x86_64
    {
        TargetSpec s;
        s.id = "windows-x86_64";
        s.displayName = "Windows 10/11 (x86_64)";
        s.osName = "windows";
        s.archName = "x86_64";
        s.exeSuffix = ".exe";
        s.sharedLibSuffix = ".dll";
        s.backendKind = "bytecode+launcher";
        s.requiredToolchain = "x86_64-w64-mingw32-g++ or MSVC";
        if (host.targetId == s.id && !nativeCpp.empty()) {
            s.available = true;
            s.buildMode = "native";
            s.resolvedToolchainPath = nativeCpp;
            s.notes = "Native Windows build.";
        } else if (!mingwX64.empty()) {
            s.available = true;
            s.buildMode = "cross";
            s.resolvedToolchainPath = mingwX64;
            s.notes = "MinGW-w64 cross-toolchain detected; runtime execution NOT tested on this host.";
        } else {
            s.available = false;
            s.buildMode = "unavailable";
            s.notes = "Toolchain 'x86_64-w64-mingw32-g++' (or Windows MSVC host) not available.";
        }
        add(std::move(s));
    }

    // Windows ARM64
    {
        TargetSpec s;
        s.id = "windows-arm64";
        s.displayName = "Windows 11 (ARM64)";
        s.osName = "windows";
        s.archName = "arm64";
        s.exeSuffix = ".exe";
        s.sharedLibSuffix = ".dll";
        s.backendKind = "bytecode+launcher";
        s.requiredToolchain = "aarch64-w64-mingw32-g++ or MSVC ARM64";
        if (host.targetId == s.id && !nativeCpp.empty()) {
            s.available = true;
            s.buildMode = "native";
            s.resolvedToolchainPath = nativeCpp;
            s.notes = "Native Windows ARM64 build.";
        } else if (!mingwArm.empty()) {
            s.available = true;
            s.buildMode = "cross";
            s.resolvedToolchainPath = mingwArm;
            s.notes = "Cross-toolchain detected; runtime execution NOT tested on this host.";
        } else {
            s.available = false;
            s.buildMode = "unavailable";
            s.notes = "Toolchain 'aarch64-w64-mingw32-g++' (or Windows ARM64 MSVC) not available.";
        }
        add(std::move(s));
    }

    // macOS ARM64
    {
        TargetSpec s;
        s.id = "macos-arm64";
        s.displayName = "macOS Apple Silicon (ARM64)";
        s.osName = "macos";
        s.archName = "arm64";
        s.exeSuffix = "";
        s.sharedLibSuffix = ".dylib";
        s.backendKind = "bytecode+launcher";
        s.requiredToolchain = "macOS Xcode clang++ (arm64-apple-darwin)";
        if (host.targetId == s.id && !nativeCpp.empty()) {
            s.available = true;
            s.buildMode = "native";
            s.resolvedToolchainPath = nativeCpp;
            s.notes = "Native macOS Apple Silicon build.";
        } else {
            s.available = false;
            s.buildMode = "unavailable";
            s.notes = "Requires macOS Apple Silicon host with Xcode command-line tools or osxcross SDK.";
        }
        add(std::move(s));
    }

    // macOS x86_64
    {
        TargetSpec s;
        s.id = "macos-x86_64";
        s.displayName = "macOS Intel (x86_64)";
        s.osName = "macos";
        s.archName = "x86_64";
        s.exeSuffix = "";
        s.sharedLibSuffix = ".dylib";
        s.backendKind = "bytecode+launcher";
        s.requiredToolchain = "macOS Xcode clang++ (x86_64-apple-darwin)";
        if (host.targetId == s.id && !nativeCpp.empty()) {
            s.available = true;
            s.buildMode = "native";
            s.resolvedToolchainPath = nativeCpp;
            s.notes = "Native macOS Intel build.";
        } else {
            s.available = false;
            s.buildMode = "unavailable";
            s.notes = "Requires macOS host with Xcode command-line tools or osxcross SDK.";
        }
        add(std::move(s));
    }

    // Android ARM64 / Termux
    {
        TargetSpec s;
        s.id = "android-arm64";
        s.displayName = "Android ARM64 / Termux";
        s.osName = "android";
        s.archName = "arm64";
        s.exeSuffix = "";
        s.sharedLibSuffix = ".so";
        s.backendKind = "bytecode+launcher";
        s.requiredToolchain = "aarch64-linux-android-clang++ (NDK) or Termux clang++";
        if (host.targetId == s.id && !nativeCpp.empty()) {
            s.available = true;
            s.buildMode = "native";
            s.resolvedToolchainPath = nativeCpp;
            s.notes = "Native Android/Termux build (no root required).";
        } else if (!ndkArm64.empty()) {
            s.available = true;
            s.buildMode = "cross";
            s.resolvedToolchainPath = ndkArm64;
            s.notes = "Android NDK toolchain detected; device execution NOT tested on this host.";
        } else {
            s.available = false;
            s.buildMode = "unavailable";
            s.notes = "Requires Android NDK ('aarch64-linux-android-clang++') or Termux ARM64 environment (no root required).";
        }
        add(std::move(s));
    }

    // WebAssembly (standalone wasm32 MVP v1 — genuine .wasm output)
    {
        TargetSpec s;
        s.id = "wasm32";
        s.displayName = "WebAssembly (wasm32 standalone .wasm)";
        s.osName = "wasm";
        s.archName = "wasm32";
        s.exeSuffix = ".wasm";
        s.sharedLibSuffix = ".wasm";
        s.backendKind = "native-wasm";
        s.requiredToolchain = "built-in MUZ C++20 WASM backend (optional: node/wasmtime to execute)";
        s.available = true;
        s.buildMode = "native";
        s.resolvedToolchainPath = "built-in:muz-wasm-mvp-v1";
        std::string nodeBin = findExecutableInPath("node");
        if (!nodeBin.empty()) {
            s.testedOnHost = true;
            s.notes = "Built-in pure-C++20 MUZ->.wasm MVP v1 compiler (no Emscripten required). Executed via Node.js native WebAssembly engine.";
        } else {
            s.testedOnHost = false;
            s.notes = "Built-in pure-C++20 MUZ->.wasm MVP v1 compiler available; install Node.js/wasmtime to execute emitted .wasm binaries.";
        }
        add(std::move(s));
    }

    // WebAssembly WASI (wasm32-wasi — genuine .wasm with wasi_snapshot_preview1)
    {
        TargetSpec s;
        s.id = "wasm32-wasi";
        s.displayName = "WebAssembly WASI (wasm32-wasi .wasm)";
        s.osName = "wasi";
        s.archName = "wasm32";
        s.exeSuffix = ".wasm";
        s.sharedLibSuffix = ".wasm";
        s.backendKind = "native-wasm-wasi";
        s.requiredToolchain = "built-in MUZ C++20 WASM backend + node:wasi (or wasmtime)";
        s.available = true;
        s.buildMode = "native";
        std::string nodeBin = findExecutableInPath("node");
        s.resolvedToolchainPath = nodeBin.empty() ? "built-in:muz-wasm-mvp-v1" : ("built-in:muz-wasm-mvp-v1+" + nodeBin);
        if (!nodeBin.empty()) {
            s.testedOnHost = true;
            s.notes = "Built-in pure-C++20 MUZ->WASI (.wasm, fd_write/proc_exit) executed on isolated Node.js node:wasi (zero preopens, zero env)." +
                      (empp.empty() ? std::string(" Note: full C++20 VM compilation to WASM requires Emscripten/WASI-SDK (not installed).") : std::string(""));
        } else {
            s.testedOnHost = false;
            s.notes = "Built-in pure-C++20 MUZ->WASI (.wasm) compiler available; no host WASI runner found.";
        }
        add(std::move(s));
    }

    return targets;
}

bool findTargetSpec(const std::string& targetId, TargetSpec& outSpec) {
    auto list = listSupportedTargets();
    for (const auto& t : list) {
        if (t.id == targetId) {
            outSpec = t;
            return true;
        }
    }
    return false;
}

bool isKnownTargetId(const std::string& targetId) {
    TargetSpec dummy;
    return findTargetSpec(targetId, dummy);
}

std::string normalizePlatformPath(const std::string& rawPath) {
    if (rawPath.empty()) return "";
    std::string p = rawPath;
    for (char& c : p) {
        if (c == '\\') c = '/';
    }
    std::error_code ec;
    fs::path norm = fs::path(p).lexically_normal();
    return norm.generic_string();
}

std::string currentExecutablePath() {
#if defined(_WIN32)
    std::string buf(1024, '\0');
    DWORD len = GetModuleFileNameA(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    if (len == 0) return "";
    buf.resize(len);
    return normalizePlatformPath(buf);
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    if (size == 0) return "";
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) != 0) return "";
    return normalizePlatformPath(buf.c_str());
#elif defined(__linux__)
    std::array<char, 4096> buf{};
    ssize_t len = ::readlink("/proc/self/exe", buf.data(), buf.size() - 1);
    if (len <= 0) return "";
    buf[static_cast<std::size_t>(len)] = '\0';
    return std::string(buf.data());
#else
    return "";
#endif
}

std::string currentExecutableDir() {
    std::string exe = currentExecutablePath();
    if (exe.empty()) return "";
    return fs::path(exe).parent_path().generic_string();
}

bool createSafeTempDirectory(const std::string& prefix, std::string& outDir, std::string& outError) {
    outDir.clear();
    outError.clear();
    std::error_code ec;
    fs::path base = fs::temp_directory_path(ec);
    if (ec) {
        outError = "Failed to locate temporary directory: " + ec.message();
        return false;
    }
    auto now = std::chrono::steady_clock::now().time_since_epoch().count();
#if defined(_WIN32)
    unsigned long pid = static_cast<unsigned long>(GetCurrentProcessId());
#elif defined(__wasi__)
    // WASI does not provide a process ID.
    constexpr unsigned long pid = 0;
#else
    unsigned long pid = static_cast<unsigned long>(::getpid());
#endif
    for (int attempt = 0; attempt < 32; ++attempt) {
        std::string name = prefix + "_" + std::to_string(pid) + "_" + std::to_string(now + attempt);
        fs::path cand = base / name;
        if (fs::create_directory(cand, ec)) {
#if !defined(_WIN32) && !defined(__EMSCRIPTEN__) && !defined(__wasi__)
            fs::permissions(cand, fs::perms::owner_all, fs::perm_options::replace, ec);
#endif
            outDir = cand.generic_string();
            return true;
        }
        ec.clear();
    }
    outError = "Failed to create unique temporary directory under '" + base.generic_string() + "'.";
    return false;
}

DynamicLibrary::~DynamicLibrary() {
    close();
}

DynamicLibrary::DynamicLibrary(DynamicLibrary&& other) noexcept
    : handle_(other.handle_), path_(std::move(other.path_)) {
    other.handle_ = nullptr;
}

DynamicLibrary& DynamicLibrary::operator=(DynamicLibrary&& other) noexcept {
    if (this != &other) {
        close();
        handle_ = other.handle_;
        path_ = std::move(other.path_);
        other.handle_ = nullptr;
    }
    return *this;
}

bool DynamicLibrary::isSupportedOnHost() noexcept {
#if defined(__EMSCRIPTEN__) || defined(__wasi__)
    return false;
#else
    return true;
#endif
}

bool DynamicLibrary::open(const std::string& path, std::string& outError) {
    outError.clear();
    close();
    if (path.empty()) {
        outError = "Dynamic library path must not be empty.";
        return false;
    }
#if defined(_WIN32)
    HMODULE h = LoadLibraryA(path.c_str());
    if (!h) {
        outError = "LoadLibraryA failed for '" + path + "' (error code " + std::to_string(GetLastError()) + ").";
        return false;
    }
    handle_ = reinterpret_cast<void*>(h);
    path_ = path;
    return true;
#elif defined(__EMSCRIPTEN__) || defined(__wasi__)
    outError = "Dynamic native library loading is disabled on WebAssembly.";
    return false;
#else
    dlerror(); // clear previous error
    void* h = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!h) {
        const char* err = dlerror();
        outError = "dlopen failed for '" + path + "': " + (err ? err : "unknown error");
        return false;
    }
    handle_ = h;
    path_ = path;
    return true;
#endif
}

void DynamicLibrary::close() noexcept {
    if (!handle_) return;
#if defined(_WIN32)
    FreeLibrary(reinterpret_cast<HMODULE>(handle_));
#elif !defined(__EMSCRIPTEN__) && !defined(__wasi__)
    dlclose(handle_);
#endif
    handle_ = nullptr;
    path_.clear();
}

void* DynamicLibrary::symbol(const std::string& symbolName, std::string& outError) const {
    outError.clear();
    if (!handle_) {
        outError = "Dynamic library is not loaded.";
        return nullptr;
    }
    if (symbolName.empty()) {
        outError = "Symbol name must not be empty.";
        return nullptr;
    }
#if defined(_WIN32)
    FARPROC sym = GetProcAddress(reinterpret_cast<HMODULE>(handle_), symbolName.c_str());
    if (!sym) {
        outError = "Symbol '" + symbolName + "' not found in '" + path_ + "'.";
        return nullptr;
    }
    return reinterpret_cast<void*>(sym);
#elif defined(__EMSCRIPTEN__) || defined(__wasi__)
    outError = "Dynamic symbol lookup is not supported on WebAssembly.";
    return nullptr;
#else
    dlerror();
    void* sym = dlsym(handle_, symbolName.c_str());
    const char* err = dlerror();
    if (!sym || err) {
        outError = "Symbol '" + symbolName + "' not found in '" + path_ + "'" +
                   (err ? (std::string(": ") + err) : ".");
        return nullptr;
    }
    return sym;
#endif
}

std::string hostPlatformInfoToJson(const HostPlatformInfo& info) {
    auto d = makeJsonObj();
    jStr(d, "targetId", info.targetId);
    jStr(d, "osName", info.osName);
    jStr(d, "archName", info.archName);
    jStr(d, "osDetail", info.osDetail);
    jBool(d, "isTermux", info.isTermux);
    jBool(d, "isPosix", info.isPosix);
    jBool(d, "isLittleEndian", info.isLittleEndian);
    jInt(d, "pointerBits", static_cast<std::int64_t>(info.pointerBits));
    jStr(d, "exeSuffix", info.exeSuffix);
    jStr(d, "sharedLibPrefix", info.sharedLibPrefix);
    jStr(d, "sharedLibSuffix", info.sharedLibSuffix);
    jStr(d, "staticLibPrefix", info.staticLibPrefix);
    jStr(d, "staticLibSuffix", info.staticLibSuffix);
    jStr(d, "compilerName", info.compilerName);
    jStr(d, "compilerVersion", info.compilerVersion);
    jStr(d, "defaultInstallPrefix", info.defaultInstallPrefix);
    return toJsonStr(Value::makeDict(d));
}

std::string toolchainsToJson(const std::vector<ToolchainInfo>& tools) {
    auto arr = std::make_shared<ArrayData>();
    for (const auto& t : tools) {
        auto d = makeJsonObj();
        jStr(d, "name", t.name);
        jStr(d, "path", t.path);
        jStr(d, "version", t.version);
        jBool(d, "available", t.available);
        arr->push_back(Value::makeDict(d));
    }
    return toJsonStr(Value::makeArray(arr));
}

std::string targetsToJson(const std::vector<TargetSpec>& targets) {
    auto arr = std::make_shared<ArrayData>();
    for (const auto& t : targets) {
        auto d = makeJsonObj();
        jStr(d, "id", t.id);
        jStr(d, "displayName", t.displayName);
        jStr(d, "osName", t.osName);
        jStr(d, "archName", t.archName);
        jStr(d, "exeSuffix", t.exeSuffix);
        jStr(d, "sharedLibSuffix", t.sharedLibSuffix);
        jStr(d, "backendKind", t.backendKind);
        jStr(d, "buildMode", t.buildMode);
        jBool(d, "available", t.available);
        jBool(d, "testedOnHost", t.testedOnHost);
        jStr(d, "requiredToolchain", t.requiredToolchain);
        jStr(d, "resolvedToolchainPath", t.resolvedToolchainPath);
        jStr(d, "notes", t.notes);
        arr->push_back(Value::makeDict(d));
    }
    return toJsonStr(Value::makeArray(arr));
}

} // namespace muz
