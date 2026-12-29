#pragma once

#include "muz/semver.hpp"

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace muz {

struct DependencySpec {
    std::string name;
    std::string versionConstraint = "*";
    std::string path; // non-empty for local path dependencies
    bool isDev = false;
};

struct LintConfig {
    bool denyWarnings = false;
    std::vector<std::string> disabledRules;
};

struct PackageManifest {
    std::string name;
    std::string version = "0.1.0";
    std::string description;
    std::string license = "MIT";
    std::string entry = "src/main.muz";
    std::string kind = "app"; // app, lib, bin
    std::vector<std::string> authors;
    std::vector<std::string> owners;
    std::vector<std::string> resources;
    std::string registry; // local registry path or URL
    std::map<std::string, DependencySpec> dependencies;
    std::map<std::string, DependencySpec> devDependencies;
    LintConfig lint;
};

struct LockedPackage {
    std::string name;
    std::string version;
    std::string source;    // "path:...", "registry:...", "cache:..."
    std::string integrity; // "sha256:..."
    std::vector<std::string> dependencies;
    bool isDev = false;
};

struct Lockfile {
    std::string lockVersion = "1";
    std::map<std::string, LockedPackage> packages;
};

struct RegistryPackageMeta {
    std::string name;
    std::string version;
    std::string description;
    std::string license;
    std::vector<std::string> owners;
    std::string integrity;
    std::string archiveFile;
    std::map<std::string, std::string> dependencies;
};

struct PackageOptions {
    std::string projectDir = ".";
    std::string cacheDir;
    std::string registryDir; // local directory-based registry
    std::string authToken;   // optional; never written into manifests or logs
    bool offline = false;
    bool includeDev = true;
    bool allowScripts = false; // always refused; retained to assert rejection
    std::size_t maxArchiveFiles = 1024;
    std::size_t maxArchiveBytes = 32ULL * 1024ULL * 1024ULL;
};

bool isValidPackageName(const std::string& name) noexcept;
bool isSafeRelativeArchivePath(const std::string& relPath) noexcept;

bool parseManifest(const std::string& toml, PackageManifest& out, std::string& outError);
std::string serializeManifest(const PackageManifest& manifest);
bool loadManifestFile(const std::string& path, PackageManifest& out, std::string& outError);
bool saveManifestFile(const std::string& path, const PackageManifest& manifest, std::string& outError);

bool parseLockfile(const std::string& content, Lockfile& out, std::string& outError);
std::string serializeLockfile(const Lockfile& lock);
bool loadLockfile(const std::string& path, Lockfile& out, std::string& outError);
bool saveLockfile(const std::string& path, const Lockfile& lock, std::string& outError);

// Safe deterministic .muzpkg bundle format (pure C++20, no external tar/unzip, no scripts).
bool packPackageDirectory(const std::string& dir,
                          std::string& outArchive,
                          std::string& outIntegrity,
                          std::string& outError,
                          const PackageOptions& opts = {});
bool unpackPackageArchive(const std::string& archive,
                          const std::string& destDir,
                          const std::string& expectedIntegrity,
                          std::string& outError,
                          const PackageOptions& opts = {});

// Local development registry operations (honest file-based protocol; no fake public registry).
bool initLocalRegistry(const std::string& registryDir, std::string& outError);
bool registryPublish(const std::string& projectDir,
                     const PackageOptions& opts,
                     std::string& outIntegrity,
                     std::string& outError);
bool registrySearch(const std::string& query,
                    const PackageOptions& opts,
                    std::vector<RegistryPackageMeta>& outResults,
                    std::string& outError);
bool registryListVersions(const std::string& pkgName,
                          const PackageOptions& opts,
                          std::vector<RegistryPackageMeta>& outVersions,
                          std::string& outError);
bool registryGetPackageMeta(const std::string& pkgName,
                            const std::string& version,
                            const PackageOptions& opts,
                            RegistryPackageMeta& outMeta,
                            std::string& outError);

// Dependency resolution and lifecycle operations
bool resolveDependencies(const PackageManifest& manifest,
                         const PackageOptions& opts,
                         Lockfile& outLock,
                         std::string& outError);
bool installPackages(const PackageOptions& opts,
                     Lockfile& outLock,
                     std::string& outSummary,
                     std::string& outError);
bool addDependency(const std::string& name,
                   const std::string& constraintOrPath,
                   bool isPath,
                   bool isDev,
                   const PackageOptions& opts,
                   std::string& outError);
bool removeDependency(const std::string& name,
                      const PackageOptions& opts,
                      std::string& outError);
bool updateDependencies(const PackageOptions& opts,
                        Lockfile& outLock,
                        std::string& outError);

// Project scaffolding templates: "app", "lib", "bin", "multi", "test", "docs"
bool scaffoldProject(const std::string& targetDir,
                     const std::string& projectName,
                     const std::string& templateKind,
                     bool overwriteManifest,
                     std::string& outError);

std::string defaultCacheDir();
std::string computeInstalledModulesDir(const std::string& projectDir);

} // namespace muz
