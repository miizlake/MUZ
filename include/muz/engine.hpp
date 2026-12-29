#pragma once

#include "muz/ast.hpp"
#include "muz/bytecode.hpp"
#include "muz/common.hpp"
#include "muz/runtime_env.hpp"
#include "muz/token.hpp"

#include <cstddef>
#include <iostream>
#include <string>
#include <vector>

namespace muz {

struct CompilationArtifacts {
    bool ok = false;
    std::vector<Token> tokens;
    Program ast;
    BytecodeProgram bytecode;
};

class MuzEngine {
public:
    void setPolicy(RuntimePolicy policy) { policy_ = std::move(policy); }
    const RuntimePolicy& policy() const noexcept { return policy_; }
    RuntimePolicy& mutablePolicy() noexcept { return policy_; }

    CompilationArtifacts check(const std::string& source,
                               const std::string& filename,
                               DiagnosticEngine& diagnostics) const;

    CompilationArtifacts compile(const std::string& source,
                                 const std::string& filename,
                                 DiagnosticEngine& diagnostics) const;

    int run(const std::string& source,
            const std::string& filename,
            DiagnosticEngine& diagnostics,
            std::ostream& out = std::cout,
            std::istream& in = std::cin,
            std::size_t maxSteps = 0,
            CompilationArtifacts* outArtifacts = nullptr,
            std::size_t maxCallDepth = 256,
            std::size_t maxMemoryBytes = 64ULL * 1024ULL * 1024ULL) const;

    CompilationArtifacts checkFile(const std::string& filepath,
                                   DiagnosticEngine& diagnostics) const;

    CompilationArtifacts compileFile(const std::string& filepath,
                                     DiagnosticEngine& diagnostics) const;

    int runFile(const std::string& filepath,
                DiagnosticEngine& diagnostics,
                std::ostream& out = std::cout,
                std::istream& in = std::cin,
                std::size_t maxSteps = 0,
                CompilationArtifacts* outArtifacts = nullptr,
                std::size_t maxCallDepth = 256,
                std::size_t maxMemoryBytes = 64ULL * 1024ULL * 1024ULL) const;

private:
    RuntimePolicy policy_;
};

} // namespace muz
