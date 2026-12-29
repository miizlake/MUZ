#pragma once

#include "muz/common.hpp"
#include "muz/pkg.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace muz {

// ---- Documentation Generator (muz doc) ----

struct DocParam {
    std::string name;
    std::string type;
    std::string description;
};

struct DocSymbol {
    std::string kind; // "fn", "struct", "enum", "interface", "const", "let"
    std::string name;
    std::string signature;
    std::string summary;
    std::string returnType;
    std::string returnDesc;
    std::string visibility; // "export", "private", ""
    std::size_t line = 1;
    std::vector<DocParam> params;
    std::vector<std::string> examples;
    std::vector<std::string> members; // struct fields/methods, enum variants, interface methods
};

struct ModuleDoc {
    std::string filename;
    std::string moduleSummary;
    std::vector<DocSymbol> symbols;
};

ModuleDoc generateModuleDoc(const std::string& source, const std::string& filename);
std::string renderDocMarkdown(const std::vector<ModuleDoc>& modules);
std::string renderDocHtml(const std::vector<ModuleDoc>& modules, const std::string& title = "MUZ Documentation");

// ---- Code Formatter (muz fmt) ----

struct FormatResult {
    bool ok = true;
    bool changed = false;
    std::string formatted;
    std::string error;
};

FormatResult formatSource(const std::string& source,
                          const std::string& filename = "<input>",
                          std::size_t indentWidth = 4);

// ---- Linter & Static Quality Analyzer (muz lint) ----

enum class LintSeverity {
    Info,
    Warning,
    Error
};

struct LintIssue {
    std::string ruleId;
    LintSeverity severity = LintSeverity::Warning;
    SourceLocation location;
    std::string message;
    std::string suggestion;
};

std::string lintSeverityName(LintSeverity s);
std::vector<LintIssue> lintSource(const std::string& source,
                                  const std::string& filename,
                                  const LintConfig& config = {});
std::string formatLintText(const std::vector<LintIssue>& issues);
std::string formatLintJson(const std::vector<LintIssue>& issues);

// ---- Native MUZ Testing Framework Runner (muz test) ----

struct MuzTestCaseResult {
    std::string file;
    std::string suite;
    std::string name;
    std::string status; // "pass", "fail", "skip"
    std::string message;
    double durationMs = 0.0;
};

struct MuzTestReport {
    std::size_t passed = 0;
    std::size_t failed = 0;
    std::size_t skipped = 0;
    double totalMs = 0.0;
    std::vector<MuzTestCaseResult> results;
    std::string rawError;
};

std::vector<std::string> discoverMuzTestFiles(const std::string& path);
MuzTestReport runMuzTests(const std::vector<std::string>& files,
                          const std::string& filter = "",
                          const std::vector<std::string>& modulePaths = {});
std::string formatTestReportText(const MuzTestReport& report);
std::string formatTestReportJson(const MuzTestReport& report);

} // namespace muz
