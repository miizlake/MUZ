#pragma once

#include "muz/ast.hpp"
#include "muz/bytecode.hpp"
#include "muz/common.hpp"
#include "muz/runtime_env.hpp"
#include "muz/semantic.hpp"
#include "muz/token.hpp"

#include <cstddef>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace muz {

struct LoadedModule {
    std::string moduleId;    // Canonical absolute path (or virtual "std/...")
    std::string displayName; // Human-friendly path for diagnostics & stack traces
    std::string source;
    std::vector<Token> tokens;
    Program ast;
    ModuleInterface iface;
    bool isEntry = false;
    bool isAnalyzed = false;
};

struct ModuleProjectResult {
    bool ok = false;
    std::string entryModuleId;
    std::vector<std::unique_ptr<LoadedModule>> modules; // Topological post-order; entry last
    std::vector<Token> entryTokens;
    Program entryAst;
    BytecodeProgram bytecode;
    std::size_t totalGlobalCount = 0;
    std::size_t totalFunctionCount = 1;
};

class ModuleLoader {
public:
    ModuleLoader(const RuntimePolicy& policy,
                 DiagnosticEngine& diagnostics,
                 std::ostream& traceOut = std::cerr);

    ModuleProjectResult loadAndCheck(const std::string& entryPath);
    ModuleProjectResult loadAndCompile(const std::string& entryPath);

    // Helper for compiling an in-memory source string with optional filesystem base dir.
    // Virtual "std/*" modules are always allowed; file imports require authorized roots.
    ModuleProjectResult loadSourceAndCheck(const std::string& source,
                                           const std::string& displayName,
                                           const std::string& baseDir = "");
    ModuleProjectResult loadSourceAndCompile(const std::string& source,
                                             const std::string& displayName,
                                             const std::string& baseDir = "");

private:
    enum class VisitState {
        Visiting,
        Visited
    };

    bool hasInvalidPathChars(const std::string& path) const noexcept;
    bool isInsideAuthorizedRoots(const std::string& canonicalPath) const;
    bool readModuleFile(const std::string& path, std::string& outSource, std::string& outError) const;
    std::string makeDisplayName(const std::string& canonicalPath) const;
    bool resolveFilePath(const std::string& importPath,
                         const std::string& importingDir,
                         const SourceLocation& loc,
                         std::string& outCanonicalPath,
                         std::string& outError) const;

    const ModuleInterface* getOrCreateStdInterface(const std::string& stdName);
    LoadedModule* loadAndAnalyzeRecursive(const std::string& canonicalPath,
                                          bool isEntry,
                                          const SourceLocation& importLoc,
                                          std::size_t depth);
    LoadedModule* analyzeLoadedModule(std::unique_ptr<LoadedModule> mod,
                                      const std::string& moduleDir,
                                      std::size_t depth);
    void compileLinkedResult(ModuleProjectResult& result);

    RuntimePolicy policy_;
    DiagnosticEngine& diagnostics_;
    std::ostream& traceOut_;

    std::vector<std::string> authorizedRoots_;
    std::size_t nextGlobalSlot_ = 0;
    std::size_t nextFunctionIndex_ = 1; // 0 reserved for entry <script>
    std::size_t nextTypeId_ = 1;        // 0 reserved as none

    std::unordered_map<std::string, VisitState> visitStates_;
    std::vector<std::string> activeStack_;
    std::unordered_map<std::string, LoadedModule*> moduleById_;
    std::vector<std::unique_ptr<LoadedModule>> orderedModules_;

    std::unordered_map<std::string, ModuleInterface> stdInterfaces_;
    std::unordered_map<std::string, std::size_t> stdNamespaceSlots_;
    std::vector<std::string> usedStdModules_;
};

} // namespace muz
