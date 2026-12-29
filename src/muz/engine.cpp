#include "muz/engine.hpp"

#include "muz/compiler.hpp"
#include "muz/lexer.hpp"
#include "muz/module.hpp"
#include "muz/parser.hpp"
#include "muz/semantic.hpp"
#include "muz/vm.hpp"

#include <new>

namespace muz {

namespace {

CompilationArtifacts toArtifacts(ModuleProjectResult& res) {
    CompilationArtifacts artifacts;
    artifacts.ok = res.ok;
    if (!res.modules.empty()) {
        auto& entry = res.modules.back();
        artifacts.tokens = std::move(entry->tokens);
        artifacts.ast = std::move(entry->ast);
    }
    artifacts.bytecode = std::move(res.bytecode);
    return artifacts;
}

} // namespace

CompilationArtifacts MuzEngine::check(const std::string& source,
                                      const std::string& filename,
                                      DiagnosticEngine& diagnostics) const {
    ModuleLoader loader(policy_, diagnostics);
    ModuleProjectResult res = loader.loadSourceAndCheck(source, filename);
    return toArtifacts(res);
}

CompilationArtifacts MuzEngine::compile(const std::string& source,
                                        const std::string& filename,
                                        DiagnosticEngine& diagnostics) const {
    ModuleLoader loader(policy_, diagnostics);
    ModuleProjectResult res = loader.loadSourceAndCompile(source, filename);
    return toArtifacts(res);
}

int MuzEngine::run(const std::string& source,
                   const std::string& filename,
                   DiagnosticEngine& diagnostics,
                   std::ostream& out,
                   std::istream& in,
                   std::size_t maxSteps,
                   CompilationArtifacts* outArtifacts,
                   std::size_t maxCallDepth,
                   std::size_t maxMemoryBytes) const {
    CompilationArtifacts artifacts = compile(source, filename, diagnostics);
    if (!artifacts.ok) {
        if (outArtifacts) {
            *outArtifacts = std::move(artifacts);
        }
        return 2;
    }

    bool ok = false;
    bool exitRequested = false;
    int exitCode = 0;
    try {
        VirtualMachine vm(diagnostics, out, in);
        vm.setPolicy(policy_);
        if (maxSteps > 0) {
            vm.setMaxSteps(maxSteps);
        }
        vm.setMaxCallDepth(maxCallDepth);
        vm.setMaxMemoryBytes(maxMemoryBytes);
        ok = vm.execute(artifacts.bytecode);
        exitRequested = vm.exitRequested();
        exitCode = vm.exitCode();
    } catch (const std::bad_alloc&) {
        diagnostics.reportRuntime(SourceLocation{filename, 1, 1},
                                  "Out of memory (allocation failed).");
        ok = false;
    }

    if (outArtifacts) {
        *outArtifacts = std::move(artifacts);
    }
    if (exitRequested) {
        return exitCode;
    }
    return ok ? 0 : 3;
}

CompilationArtifacts MuzEngine::checkFile(const std::string& filepath,
                                          DiagnosticEngine& diagnostics) const {
    ModuleLoader loader(policy_, diagnostics);
    ModuleProjectResult res = loader.loadAndCheck(filepath);
    return toArtifacts(res);
}

CompilationArtifacts MuzEngine::compileFile(const std::string& filepath,
                                            DiagnosticEngine& diagnostics) const {
    ModuleLoader loader(policy_, diagnostics);
    ModuleProjectResult res = loader.loadAndCompile(filepath);
    return toArtifacts(res);
}

int MuzEngine::runFile(const std::string& filepath,
                       DiagnosticEngine& diagnostics,
                       std::ostream& out,
                       std::istream& in,
                       std::size_t maxSteps,
                       CompilationArtifacts* outArtifacts,
                       std::size_t maxCallDepth,
                       std::size_t maxMemoryBytes) const {
    CompilationArtifacts artifacts = compileFile(filepath, diagnostics);
    if (!artifacts.ok) {
        if (outArtifacts) {
            *outArtifacts = std::move(artifacts);
        }
        return 2;
    }

    bool ok = false;
    bool exitRequested = false;
    int exitCode = 0;
    try {
        VirtualMachine vm(diagnostics, out, in);
        vm.setPolicy(policy_);
        if (maxSteps > 0) {
            vm.setMaxSteps(maxSteps);
        }
        vm.setMaxCallDepth(maxCallDepth);
        vm.setMaxMemoryBytes(maxMemoryBytes);
        ok = vm.execute(artifacts.bytecode);
        exitRequested = vm.exitRequested();
        exitCode = vm.exitCode();
    } catch (const std::bad_alloc&) {
        diagnostics.reportRuntime(SourceLocation{filepath, 1, 1},
                                  "Out of memory (allocation failed).");
        ok = false;
    }

    if (outArtifacts) {
        *outArtifacts = std::move(artifacts);
    }
    if (exitRequested) {
        return exitCode;
    }
    return ok ? 0 : 3;
}

} // namespace muz
