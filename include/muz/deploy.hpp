#pragma once

#include "muz/env_manager.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace muz {

struct AppBuildConfig {
    std::string projectDir = ".";
    std::string envName = "production";
    std::string targetId;          // empty = host target
    std::string outDir = "dist";
    std::string mode = "bytecode"; // "bytecode", "launcher", "executable"
    bool release = true;
    bool includePackage = false;
    std::string entryOverride;     // optional explicit entry .muz file
};

struct AppBuildResult {
    bool ok = false;
    std::string projectName;
    std::string version;
    std::string targetId;
    std::string mode;
    std::string buildProfile; // "release" or "debug"
    std::string environment;
    std::string entryFile;
    std::string bytecodePath;
    std::string launcherPath;
    std::string wasmPath;
    std::string manifestPath;
    std::string packagePath;
    std::string bytecodeSha256; // 64-hex (no duplicate prefix)
    std::string launcherSha256;
    std::string wasmSha256;
    std::size_t bytecodeBytes = 0;
    std::size_t launcherBytes = 0;
    std::size_t wasmBytes = 0;
    bool usesWasi = false;
    std::size_t functionCount = 0;
    std::size_t globalCount = 0;
    std::size_t moduleCount = 0;
    double durationMs = 0.0;
    std::vector<std::string> warnings;
    std::string error;
};

struct AppPackagePermissions {
    std::vector<std::string> fsRoots;
    bool allowEnv = false;
    std::vector<std::string> allowedEnvKeys;
    bool allowChdir = false;
    bool allowFfi = false;
    std::vector<std::string> allowedFfiLibraries;
    bool sandboxStrict = false;
    std::size_t maxMemoryBytes = 32ULL * 1024ULL * 1024ULL;
    std::size_t maxSteps = 10000000ULL;
    std::size_t maxCallDepth = 256;
    std::size_t maxFileBytes = 4ULL * 1024ULL * 1024ULL;
};

struct AppPackageManifest {
    std::uint32_t formatVersion = 1;
    std::string name;
    std::string version;
    std::string description;
    std::string entry = "src/main.muz";
    std::string targetPlatform;
    std::string runtimeRequirement = ">=0.9.4";
    std::string buildProfile = "release";
    bool portable = false;
    std::string environment = "production";
    std::string bytecodeFile = "app.mbc";
    std::string bytecodeSha256;
    std::string launcherFile;
    std::string launcherSha256;
    std::map<std::string, std::string> dependencies;
    std::vector<std::string> resources;
    AppPackagePermissions permissions;
    std::map<std::string, std::string> fileHashes; // relPath -> 64-hex sha256
};

struct AppPackageConfig {
    std::string projectDir = ".";
    std::string envName = "production";
    std::string targetId;
    std::string outPath;
    bool release = true;
    bool portable = false;
    std::vector<std::string> resources;
    std::size_t maxFiles = 512;
    std::size_t maxTotalBytes = 64ULL * 1024ULL * 1024ULL;
};

struct AppPackageResult {
    bool ok = false;
    std::string packagePath;
    std::string sha256; // 64-hex
    std::size_t sizeBytes = 0;
    std::size_t fileCount = 0;
    double durationMs = 0.0;
    AppPackageManifest manifest;
    std::vector<std::string> warnings;
    std::string error;
};

struct AppPackageInspection {
    bool ok = false;
    std::string packagePath;
    std::string formatKind; // "muzapp" or "muzpkg"
    std::uint32_t formatVersion = 0;
    std::size_t sizeBytes = 0;
    std::string sha256;
    std::size_t fileCount = 0;
    std::vector<std::string> files;
    AppPackageManifest manifest;
    std::string error;
};

// Build validated bytecode and/or self-contained native C++20 launcher embedding the bytecode + policy.
AppBuildResult buildApplication(const AppBuildConfig& cfg);

// Versioned deterministic .muzapp archive format (pure C++20, SHA-256 verified, traversal-safe, zero scripts).
AppPackageResult createAppPackage(const AppPackageConfig& cfg);
AppPackageInspection inspectAppPackage(const std::string& packagePath);
bool verifyAppPackage(const std::string& packagePath,
                      const std::string& expectedSha256,
                      AppPackageInspection& outInspection,
                      std::string& outError);
bool extractAppPackage(const std::string& packagePath,
                       const std::string& destDir,
                       const std::string& expectedSha256,
                       std::string& outError,
                       std::size_t maxFiles = 512,
                       std::size_t maxTotalBytes = 64ULL * 1024ULL * 1024ULL);

// JSON serializers
std::string appBuildResultToJson(const AppBuildResult& res);
std::string appPackageManifestToJson(const AppPackageManifest& m);
std::string appPackageResultToJson(const AppPackageResult& res);
std::string appPackageInspectionToJson(const AppPackageInspection& insp);

// Generate C / C++ embedding starter code
std::string generateEmbeddingExample(const std::string& lang);

} // namespace muz
