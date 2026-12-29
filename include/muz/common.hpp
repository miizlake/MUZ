#pragma once

#include <cstddef>
#include <ostream>
#include <string>
#include <vector>

namespace muz {

inline constexpr const char* MUZ_VERSION = "0.9.4";
inline constexpr const char* MUZ_FILE_EXTENSION = ".muz";

enum class ErrorCategory {
    Lexical,
    Syntax,
    Semantic,
    Runtime
};

std::string categoryName(ErrorCategory category);

struct SourceLocation {
    std::string filename = "<input>";
    std::size_t line = 1;
    std::size_t column = 1;
};

struct StackFrameInfo {
    std::string functionName;
    SourceLocation location;
};

struct Diagnostic {
    ErrorCategory category;
    SourceLocation location;
    std::string message;
    std::vector<StackFrameInfo> stackTrace;

    std::string format() const;
    std::string formatWithSnippet(const std::string& source) const;
};

class DiagnosticEngine {
public:
    void report(ErrorCategory category, const SourceLocation& loc, std::string message);
    void reportLexical(const SourceLocation& loc, std::string message);
    void reportSyntax(const SourceLocation& loc, std::string message);
    void reportSemantic(const SourceLocation& loc, std::string message);
    void reportRuntime(const SourceLocation& loc, std::string message);
    void reportRuntime(const SourceLocation& loc,
                       std::string message,
                       std::vector<StackFrameInfo> stackTrace);

    bool hasErrors() const noexcept { return !diagnostics_.empty(); }
    std::size_t count() const noexcept { return diagnostics_.size(); }
    const std::vector<Diagnostic>& diagnostics() const noexcept { return diagnostics_; }

    void clear() noexcept { diagnostics_.clear(); }

    void printAll(std::ostream& out, const std::string& source = "") const;

private:
    std::vector<Diagnostic> diagnostics_;
};

std::string extractSourceLine(const std::string& source, std::size_t targetLine);

} // namespace muz
