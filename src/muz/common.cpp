#include "muz/common.hpp"

#include <sstream>

namespace muz {

std::string categoryName(ErrorCategory category) {
    switch (category) {
        case ErrorCategory::Lexical:  return "Lexical Error";
        case ErrorCategory::Syntax:   return "Syntax Error";
        case ErrorCategory::Semantic: return "Semantic Error";
        case ErrorCategory::Runtime:  return "Runtime Error";
    }
    return "Error";
}

namespace {

void appendStackTrace(std::ostringstream& oss, const std::vector<StackFrameInfo>& frames) {
    if (frames.empty()) {
        return;
    }
    oss << "\nStack trace:";
    for (const auto& frame : frames) {
        if (frame.functionName == "...") {
            oss << "\n  ... (" << frame.location.line << " frame(s) omitted) ...";
            continue;
        }
        oss << "\n  at " << frame.functionName << " ("
            << frame.location.filename << ":"
            << frame.location.line << ":"
            << frame.location.column << ")";
    }
}

} // namespace

std::string Diagnostic::format() const {
    std::ostringstream oss;
    oss << location.filename << ":" << location.line << ":" << location.column
        << ": " << categoryName(category) << ": " << message;
    appendStackTrace(oss, stackTrace);
    return oss.str();
}

std::string extractSourceLine(const std::string& source, std::size_t targetLine) {
    if (targetLine == 0 || source.empty()) {
        return "";
    }
    std::size_t currentLine = 1;
    std::size_t start = 0;
    const std::size_t n = source.size();
    while (start < n && currentLine < targetLine) {
        if (source[start] == '\n') {
            ++currentLine;
        }
        ++start;
    }
    if (currentLine != targetLine || start > n) {
        return "";
    }
    std::size_t end = start;
    while (end < n && source[end] != '\n' && source[end] != '\r') {
        ++end;
    }
    return source.substr(start, end - start);
}

std::string Diagnostic::formatWithSnippet(const std::string& source) const {
    std::ostringstream oss;
    oss << location.filename << ":" << location.line << ":" << location.column
        << ": " << categoryName(category) << ": " << message;
    if (!source.empty() && location.line > 0) {
        std::string lineText = extractSourceLine(source, location.line);
        if (!lineText.empty()) {
            oss << "\n  " << lineText << "\n  ";
            std::size_t col = location.column > 0 ? location.column - 1 : 0;
            for (std::size_t i = 0; i < col && i < lineText.size(); ++i) {
                oss << (lineText[i] == '\t' ? '\t' : ' ');
            }
            oss << "^";
        }
    }
    appendStackTrace(oss, stackTrace);
    return oss.str();
}

void DiagnosticEngine::report(ErrorCategory category, const SourceLocation& loc, std::string message) {
    diagnostics_.push_back(Diagnostic{category, loc, std::move(message), {}});
}

void DiagnosticEngine::reportLexical(const SourceLocation& loc, std::string message) {
    report(ErrorCategory::Lexical, loc, std::move(message));
}

void DiagnosticEngine::reportSyntax(const SourceLocation& loc, std::string message) {
    report(ErrorCategory::Syntax, loc, std::move(message));
}

void DiagnosticEngine::reportSemantic(const SourceLocation& loc, std::string message) {
    report(ErrorCategory::Semantic, loc, std::move(message));
}

void DiagnosticEngine::reportRuntime(const SourceLocation& loc, std::string message) {
    report(ErrorCategory::Runtime, loc, std::move(message));
}

void DiagnosticEngine::reportRuntime(const SourceLocation& loc,
                                     std::string message,
                                     std::vector<StackFrameInfo> stackTrace) {
    diagnostics_.push_back(Diagnostic{ErrorCategory::Runtime, loc, std::move(message), std::move(stackTrace)});
}

void DiagnosticEngine::printAll(std::ostream& out, const std::string& source) const {
    for (const auto& diag : diagnostics_) {
        if (source.empty()) {
            out << diag.format() << '\n';
        } else {
            out << diag.formatWithSnippet(source) << '\n';
        }
    }
}

} // namespace muz
