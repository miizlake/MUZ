#include "muz/devtools.hpp"

#include "muz/ast.hpp"
#include "muz/engine.hpp"
#include "muz/json.hpp"
#include "muz/lexer.hpp"
#include "muz/module.hpp"
#include "muz/parser.hpp"
#include "muz/semantic.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace muz {

namespace fs = std::filesystem;

namespace {

std::string trim(const std::string& s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string htmlEscape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&': out += "&amp;"; break;
            case '<': out += "&lt;"; break;
            case '>': out += "&gt;"; break;
            case '"': out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default: out.push_back(c); break;
        }
    }
    return out;
}

std::string slugify(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (std::isalnum(static_cast<unsigned char>(c))) {
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        } else if (c == '_' || c == '-' || c == ' ' || c == '.') {
            out.push_back('-');
        }
    }
    return out;
}

std::vector<std::string> splitLines(const std::string& s) {
    std::vector<std::string> lines;
    std::istringstream iss(s);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    return lines;
}

std::set<std::string> parseSuppressedRulesForLine(const std::vector<std::string>& lines, std::size_t lineNo) {
    std::set<std::string> suppressed;
    auto scan = [&](std::size_t idx) {
        if (idx >= lines.size()) return;
        const std::string& ln = lines[idx];
        std::size_t pos = ln.find("muz-lint: ignore");
        if (pos == std::string::npos) return;
        std::string rest = trim(ln.substr(pos + 16));
        std::istringstream iss(rest);
        std::string rule;
        while (iss >> rule) {
            while (!rule.empty() && (rule.back() == ',' || rule.back() == ';')) rule.pop_back();
            if (!rule.empty()) suppressed.insert(rule);
        }
    };
    if (lineNo >= 1) scan(lineNo - 1);
    if (lineNo >= 2) scan(lineNo - 2);
    return suppressed;
}

bool isRuleDisabled(const std::string& ruleId, const LintConfig& cfg) {
    for (const auto& r : cfg.disabledRules) {
        if (r == ruleId || r == "all") return true;
    }
    return false;
}

void parseDocCommentLines(const std::vector<std::string>& rawDoc, DocSymbol& sym) {
    std::ostringstream summary;
    bool inExample = false;
    std::ostringstream exampleBuf;

    for (const auto& raw : rawDoc) {
        std::string line = trim(raw);
        if (line.rfind("@param ", 0) == 0) {
            std::istringstream iss(line.substr(7));
            std::string pname;
            iss >> pname;
            std::string pdesc;
            std::getline(iss, pdesc);
            sym.params.push_back(DocParam{pname, "", trim(pdesc)});
        } else if (line.rfind("@return ", 0) == 0) {
            sym.returnDesc = trim(line.substr(8));
        } else if (line.rfind("@example", 0) == 0) {
            if (inExample && !exampleBuf.str().empty()) {
                sym.examples.push_back(exampleBuf.str());
                exampleBuf.str("");
                exampleBuf.clear();
            }
            inExample = true;
            std::string rest = trim(line.substr(8));
            if (!rest.empty()) exampleBuf << rest << "\n";
        } else if (inExample) {
            exampleBuf << raw << "\n";
        } else if (!line.empty()) {
            if (summary.tellp() > 0) summary << " ";
            summary << line;
        }
    }
    if (inExample && !exampleBuf.str().empty()) {
        sym.examples.push_back(exampleBuf.str());
    }
    sym.summary = summary.str();
}

std::vector<std::string> collectLeadingDoc(const std::vector<std::string>& lines, std::size_t declLine1Based) {
    std::vector<std::string> rev;
    if (declLine1Based < 2) return rev;
    std::size_t idx = declLine1Based - 2;
    while (true) {
        std::string t = trim(lines[idx]);
        if (t.rfind("///", 0) == 0) {
            std::string body = t.substr(3);
            if (!body.empty() && body[0] == ' ') body.erase(0, 1);
            rev.push_back(body);
        } else {
            break;
        }
        if (idx == 0) break;
        --idx;
    }
    std::reverse(rev.begin(), rev.end());
    return rev;
}

DictKey makeStrKey(const std::string& k) {
    DictKey dk;
    dk.kind = DictKey::Kind::String;
    dk.strVal = k;
    return dk;
}

std::string formatTypeAnnot(const TypeAnnotation* ta) {
    if (!ta) return "";
    if (ta->kind == TypeAnnotKind::Optional && ta->inner) {
        return formatTypeAnnot(ta->inner.get()) + "?";
    }
    if (ta->kind == TypeAnnotKind::Tuple) {
        std::ostringstream oss;
        oss << "(";
        for (std::size_t i = 0; i < ta->args.size(); ++i) {
            if (i > 0) oss << ", ";
            oss << formatTypeAnnot(ta->args[i].get());
        }
        oss << ")";
        return oss.str();
    }
    if (ta->kind == TypeAnnotKind::Function) {
        std::ostringstream oss;
        oss << "fn(";
        for (std::size_t i = 0; i < ta->args.size(); ++i) {
            if (i > 0) oss << ", ";
            oss << formatTypeAnnot(ta->args[i].get());
        }
        oss << ")";
        if (ta->returnType) oss << " -> " << formatTypeAnnot(ta->returnType.get());
        return oss.str();
    }
    if (ta->args.empty()) return ta->name;
    std::ostringstream oss;
    oss << ta->name << "<";
    for (std::size_t i = 0; i < ta->args.size(); ++i) {
        if (i > 0) oss << ", ";
        oss << formatTypeAnnot(ta->args[i].get());
    }
    oss << ">";
    return oss.str();
}

std::string visibilityText(Visibility v) {
    switch (v) {
        case Visibility::Export: return "export";
        case Visibility::Private: return "private";
        default: return "";
    }
}

} // namespace

// ============================================================================
// Documentation Generator (muz doc)
// ============================================================================

ModuleDoc generateModuleDoc(const std::string& source, const std::string& filename) {
    ModuleDoc mod;
    mod.filename = filename;
    auto lines = splitLines(source);

    // Module-level leading //! or /// comment block at top of file
    std::ostringstream modSum;
    for (const auto& ln : lines) {
        std::string t = trim(ln);
        if (t.rfind("//!", 0) == 0) {
            std::string body = t.substr(3);
            if (!body.empty() && body[0] == ' ') body.erase(0, 1);
            if (modSum.tellp() > 0) modSum << " ";
            modSum << body;
        } else if (!t.empty()) {
            break;
        }
    }
    mod.moduleSummary = modSum.str();

    DiagnosticEngine diag;
    Lexer lexer(source, filename, diag);
    auto tokens = lexer.tokenize();
    Parser parser(tokens, diag);
    Program ast = parser.parse();

    for (const auto& stmtPtr : ast.statements) {
        if (!stmtPtr) continue;
        if (auto* fn = dynamic_cast<FnDeclStmt*>(stmtPtr.get())) {
            DocSymbol sym;
            sym.kind = fn->isAsync ? "async fn" : "fn";
            sym.name = fn->name;
            sym.line = fn->location.line;
            sym.visibility = visibilityText(fn->visibility);
            parseDocCommentLines(collectLeadingDoc(lines, fn->location.line), sym);

            std::ostringstream sig;
            if (!sym.visibility.empty()) sig << sym.visibility << " ";
            if (fn->isAsync) sig << "async ";
            sig << "fn " << fn->name << "(";
            for (std::size_t i = 0; i < fn->paramDecls.size(); ++i) {
                if (i > 0) sig << ", ";
                if (fn->paramDecls[i].isVariadic) sig << "...";
                sig << fn->paramDecls[i].name;
                std::string pt = formatTypeAnnot(fn->paramDecls[i].typeAnnot.get());
                if (!pt.empty()) sig << ": " << pt;
                // Attach type to matching @param if present, else add it
                bool matched = false;
                for (auto& dp : sym.params) {
                    if (dp.name == fn->paramDecls[i].name) {
                        dp.type = pt;
                        matched = true;
                        break;
                    }
                }
                if (!matched) {
                    sym.params.push_back(DocParam{fn->paramDecls[i].name, pt, ""});
                }
            }
            sig << ")";
            sym.returnType = formatTypeAnnot(fn->returnTypeAnnot.get());
            if (!sym.returnType.empty()) sig << " -> " << sym.returnType;
            sym.signature = sig.str();
            mod.symbols.push_back(std::move(sym));
        } else if (auto* st = dynamic_cast<StructDeclStmt*>(stmtPtr.get())) {
            DocSymbol sym;
            sym.kind = "struct";
            sym.name = st->name;
            sym.line = st->location.line;
            sym.visibility = visibilityText(st->visibility);
            parseDocCommentLines(collectLeadingDoc(lines, st->location.line), sym);
            std::ostringstream sig;
            if (!sym.visibility.empty()) sig << sym.visibility << " ";
            sig << "struct " << st->name;
            if (!st->interfaces.empty()) {
                sig << " : ";
                for (std::size_t i = 0; i < st->interfaces.size(); ++i) {
                    if (i > 0) sig << ", ";
                    sig << st->interfaces[i];
                }
            }
            sym.signature = sig.str();
            for (const auto& f : st->fields) {
                std::string ft = formatTypeAnnot(f.typeAnnot.get());
                sym.members.push_back("field " + f.name + (ft.empty() ? "" : (": " + ft)));
            }
            for (const auto& m : st->methods) {
                if (!m) continue;
                std::string rt = formatTypeAnnot(m->returnTypeAnnot.get());
                sym.members.push_back("fn " + m->name + "(...)" + (rt.empty() ? "" : (" -> " + rt)));
            }
            mod.symbols.push_back(std::move(sym));
        } else if (auto* en = dynamic_cast<EnumDeclStmt*>(stmtPtr.get())) {
            DocSymbol sym;
            sym.kind = "enum";
            sym.name = en->name;
            sym.line = en->location.line;
            sym.visibility = visibilityText(en->visibility);
            parseDocCommentLines(collectLeadingDoc(lines, en->location.line), sym);
            sym.signature = (sym.visibility.empty() ? "" : sym.visibility + " ") + "enum " + en->name;
            for (const auto& v : en->variants) sym.members.push_back(v.name);
            mod.symbols.push_back(std::move(sym));
        } else if (auto* iface = dynamic_cast<InterfaceDeclStmt*>(stmtPtr.get())) {
            DocSymbol sym;
            sym.kind = "interface";
            sym.name = iface->name;
            sym.line = iface->location.line;
            sym.visibility = visibilityText(iface->visibility);
            parseDocCommentLines(collectLeadingDoc(lines, iface->location.line), sym);
            sym.signature = (sym.visibility.empty() ? "" : sym.visibility + " ") + "interface " + iface->name;
            for (const auto& m : iface->methods) {
                std::string rt = formatTypeAnnot(m.returnTypeAnnot.get());
                sym.members.push_back("fn " + m.name + "(...)" + (rt.empty() ? "" : (" -> " + rt)));
            }
            mod.symbols.push_back(std::move(sym));
        } else if (auto* vs = dynamic_cast<VarDeclStmt*>(stmtPtr.get())) {
            if (vs->visibility == Visibility::Export || !collectLeadingDoc(lines, vs->location.line).empty()) {
                DocSymbol sym;
                sym.kind = vs->isConst ? "const" : "let";
                sym.name = vs->name;
                sym.line = vs->location.line;
                sym.visibility = visibilityText(vs->visibility);
                parseDocCommentLines(collectLeadingDoc(lines, vs->location.line), sym);
                std::string vt = formatTypeAnnot(vs->typeAnnot.get());
                sym.signature = (sym.visibility.empty() ? "" : sym.visibility + " ") +
                                sym.kind + " " + vs->name + (vt.empty() ? "" : (": " + vt));
                mod.symbols.push_back(std::move(sym));
            }
        }
    }
    return mod;
}

std::string renderDocMarkdown(const std::vector<ModuleDoc>& modules) {
    std::ostringstream oss;
    oss << "# MUZ API Documentation\n\n";
    if (modules.size() > 1) {
        oss << "## Modules\n\n";
        for (const auto& m : modules) {
            oss << "- [" << m.filename << "](#" << slugify(m.filename) << ")\n";
        }
        oss << "\n";
    }
    for (const auto& m : modules) {
        oss << "## `" << m.filename << "`\n\n";
        if (!m.moduleSummary.empty()) oss << m.moduleSummary << "\n\n";
        if (m.symbols.empty()) {
            oss << "_No documented symbols._\n\n";
            continue;
        }
        for (const auto& s : m.symbols) {
            oss << "### `" << s.kind << " " << s.name << "`\n\n";
            oss << "```muz\n" << s.signature << "\n```\n\n";
            if (!s.summary.empty()) oss << s.summary << "\n\n";
            if (!s.params.empty()) {
                oss << "**Parameters:**\n";
                for (const auto& p : s.params) {
                    oss << "- `" << p.name << "`";
                    if (!p.type.empty()) oss << " (`" << p.type << "`)";
                    if (!p.description.empty()) oss << " — " << p.description;
                    oss << "\n";
                }
                oss << "\n";
            }
            if (!s.returnType.empty() || !s.returnDesc.empty()) {
                oss << "**Returns:** ";
                if (!s.returnType.empty()) oss << "`" << s.returnType << "` ";
                oss << s.returnDesc << "\n\n";
            }
            if (!s.members.empty()) {
                oss << "**Members:**\n";
                for (const auto& mem : s.members) oss << "- `" << mem << "`\n";
                oss << "\n";
            }
            for (const auto& ex : s.examples) {
                oss << "**Example:**\n```muz\n" << ex << "```\n\n";
            }
        }
    }
    return oss.str();
}

std::string renderDocHtml(const std::vector<ModuleDoc>& modules, const std::string& title) {
    std::ostringstream oss;
    oss << "<!DOCTYPE html><html lang=\"en\"><head><meta charset=\"utf-8\">"
        << "<title>" << htmlEscape(title) << "</title>"
        << "<style>body{font-family:system-ui,sans-serif;max-width:900px;margin:2rem auto;padding:0 1rem;color:#111;line-height:1.5}"
        << "pre{background:#f4f4f5;padding:.75rem;border-radius:6px;overflow-x:auto}"
        << "code{font-family:ui-monospace,monospace;font-size:.9em}"
        << ".sym{border-top:1px solid #e4e4e7;padding-top:1rem;margin-top:1.5rem}</style>"
        << "</head><body><h1>" << htmlEscape(title) << "</h1>";
    for (const auto& m : modules) {
        oss << "<section id=\"" << htmlEscape(slugify(m.filename)) << "\">"
            << "<h2>" << htmlEscape(m.filename) << "</h2>";
        if (!m.moduleSummary.empty()) {
            oss << "<p>" << htmlEscape(m.moduleSummary) << "</p>";
        }
        for (const auto& s : m.symbols) {
            oss << "<div class=\"sym\" id=\"" << htmlEscape(slugify(m.filename + "-" + s.name)) << "\">"
                << "<h3>" << htmlEscape(s.kind + " " + s.name) << "</h3>"
                << "<pre><code>" << htmlEscape(s.signature) << "</code></pre>";
            if (!s.summary.empty()) oss << "<p>" << htmlEscape(s.summary) << "</p>";
            if (!s.params.empty()) {
                oss << "<h4>Parameters</h4><ul>";
                for (const auto& p : s.params) {
                    oss << "<li><code>" << htmlEscape(p.name) << "</code>";
                    if (!p.type.empty()) oss << " (<code>" << htmlEscape(p.type) << "</code>)";
                    if (!p.description.empty()) oss << " &mdash; " << htmlEscape(p.description);
                    oss << "</li>";
                }
                oss << "</ul>";
            }
            if (!s.members.empty()) {
                oss << "<h4>Members</h4><ul>";
                for (const auto& mem : s.members) {
                    oss << "<li><code>" << htmlEscape(mem) << "</code></li>";
                }
                oss << "</ul>";
            }
            for (const auto& ex : s.examples) {
                oss << "<h4>Example</h4><pre><code>" << htmlEscape(ex) << "</code></pre>";
            }
            oss << "</div>";
        }
        oss << "</section>";
    }
    oss << "</body></html>\n";
    return oss.str();
}

// ============================================================================
// Code Formatter (muz fmt)
// ============================================================================

FormatResult formatSource(const std::string& source,
                          const std::string& filename,
                          std::size_t indentWidth) {
    FormatResult res;
    DiagnosticEngine preDiag;
    Lexer preLex(source, filename, preDiag);
    auto origTokens = preLex.tokenize();
    if (preDiag.hasErrors()) {
        res.ok = false;
        std::ostringstream es;
        preDiag.printAll(es);
        res.error = es.str();
        return res;
    }

    auto lines = splitLines(source);
    std::ostringstream out;
    std::size_t indent = 0;
    bool prevBlank = true;

    auto emitIndent = [&](std::size_t level) {
        for (std::size_t i = 0; i < level * indentWidth; ++i) out << ' ';
    };

    auto normalizeLine = [](const std::string& rawLine) -> std::string {
        // Normalize spacing outside string literals and comments
        std::string outLine;
        bool inStr = false;
        bool esc = false;
        for (std::size_t i = 0; i < rawLine.size(); ++i) {
            char c = rawLine[i];
            char next = (i + 1 < rawLine.size()) ? rawLine[i + 1] : '\0';
            if (inStr) {
                outLine.push_back(c);
                if (esc) esc = false;
                else if (c == '\\') esc = true;
                else if (c == '"') inStr = false;
                continue;
            }
            if (c == '"') {
                inStr = true;
                outLine.push_back(c);
                continue;
            }
            if (c == '/' && next == '/') {
                if (!outLine.empty() && outLine.back() != ' ') outLine.push_back(' ');
                outLine += rawLine.substr(i);
                break;
            }
            if (c == '/' && next == '*') {
                std::size_t end = rawLine.find("*/", i + 2);
                if (end != std::string::npos) {
                    outLine += rawLine.substr(i, end + 2 - i);
                    i = end + 1;
                    continue;
                }
                outLine += rawLine.substr(i);
                break;
            }
            if (c == ' ' || c == '\t') {
                if (!outLine.empty() && outLine.back() != ' ') outLine.push_back(' ');
                continue;
            }
            if (c == ',') {
                while (!outLine.empty() && outLine.back() == ' ') outLine.pop_back();
                outLine.push_back(',');
                if (next != '\0' && next != ')' && next != ']' && next != '}' && next != ' ') {
                    outLine.push_back(' ');
                }
                continue;
            }
            if (c == ';' ) {
                while (!outLine.empty() && outLine.back() == ' ') outLine.pop_back();
                outLine.push_back(';');
                if (next != '\0' && next != ' ') outLine.push_back(' ');
                continue;
            }
            if (c == '{') {
                char prev = outLine.empty() ? '\0' : outLine.back();
                if (!outLine.empty() && prev != ' ' && prev != '(' && prev != '[' && prev != '{') {
                    outLine.push_back(' ');
                }
                outLine.push_back('{');
                continue;
            }
            if (c == '}') {
                outLine.push_back('}');
                continue;
            }
            if (c == '(' || c == '[') {
                outLine.push_back(c);
                continue;
            }
            if (c == ')' || c == ']') {
                while (!outLine.empty() && outLine.back() == ' ') outLine.pop_back();
                outLine.push_back(c);
                continue;
            }
            outLine.push_back(c);
        }
        return trim(outLine);
    };

    auto countBraceDelta = [](const std::string& line, int& outLeadingClose, int& outTotalDelta) {
        outLeadingClose = 0;
        outTotalDelta = 0;
        bool seenNonClose = false;
        bool inStr = false;
        bool esc = false;
        for (std::size_t i = 0; i < line.size(); ++i) {
            char c = line[i];
            char next = (i + 1 < line.size()) ? line[i + 1] : '\0';
            if (inStr) {
                if (esc) esc = false;
                else if (c == '\\') esc = true;
                else if (c == '"') inStr = false;
                continue;
            }
            if (c == '"') { inStr = true; seenNonClose = true; continue; }
            if (c == '/' && next == '/') break;
            if (c == '/' && next == '*') {
                std::size_t end = line.find("*/", i + 2);
                if (end == std::string::npos) break;
                i = end + 1;
                continue;
            }
            if (c == '}' && !seenNonClose) {
                ++outLeadingClose;
                --outTotalDelta;
            } else if (c == '{') {
                seenNonClose = true;
                ++outTotalDelta;
            } else if (c == '}') {
                seenNonClose = true;
                --outTotalDelta;
            } else if (!std::isspace(static_cast<unsigned char>(c))) {
                seenNonClose = true;
            }
        }
    };

    for (const auto& raw : lines) {
        std::string t = trim(raw);
        if (t.empty()) {
            if (!prevBlank) {
                out << "\n";
                prevBlank = true;
            }
            continue;
        }
        prevBlank = false;
        int leadClose = 0;
        int delta = 0;
        countBraceDelta(t, leadClose, delta);
        std::size_t lineIndent = (indent >= static_cast<std::size_t>(leadClose))
            ? (indent - static_cast<std::size_t>(leadClose))
            : 0;
        emitIndent(lineIndent);
        out << normalizeLine(t) << "\n";
        int nextIndent = static_cast<int>(indent) + delta;
        indent = nextIndent > 0 ? static_cast<std::size_t>(nextIndent) : 0;
    }

    res.formatted = out.str();

    // Trim trailing extra blank lines to a single trailing newline
    while (res.formatted.size() >= 2 &&
           res.formatted[res.formatted.size() - 1] == '\n' &&
           res.formatted[res.formatted.size() - 2] == '\n') {
        res.formatted.pop_back();
    }

    // Verify meaning preservation: non-comment token sequence must match identically.
    DiagnosticEngine postDiag;
    Lexer postLex(res.formatted, filename, postDiag);
    auto newTokens = postLex.tokenize();
    bool sameMeaning = !postDiag.hasErrors() && (origTokens.size() == newTokens.size());
    if (sameMeaning) {
        for (std::size_t i = 0; i < origTokens.size(); ++i) {
            if (origTokens[i].type != newTokens[i].type || origTokens[i].lexeme != newTokens[i].lexeme) {
                sameMeaning = false;
                break;
            }
        }
    }
    if (!sameMeaning) {
        res.ok = false;
        res.error = "Formatter safety check failed: formatted token stream diverged from original.";
        res.formatted = source;
        return res;
    }

    res.changed = (res.formatted != source);
    return res;
}

// ============================================================================
// Linter & Static Quality Analyzer (muz lint)
// ============================================================================

std::string lintSeverityName(LintSeverity s) {
    switch (s) {
        case LintSeverity::Info: return "info";
        case LintSeverity::Warning: return "warning";
        case LintSeverity::Error: return "error";
    }
    return "warning";
}

std::vector<LintIssue> lintSource(const std::string& source,
                                  const std::string& filename,
                                  const LintConfig& config) {
    std::vector<LintIssue> issues;
    auto lines = splitLines(source);

    auto addIssue = [&](const std::string& rule,
                        LintSeverity sev,
                        const SourceLocation& loc,
                        std::string msg,
                        std::string suggestion = "") {
        if (isRuleDisabled(rule, config)) return;
        auto sup = parseSuppressedRulesForLine(lines, loc.line);
        if (sup.count(rule) || sup.count("all")) return;
        issues.push_back(LintIssue{rule, sev, loc, std::move(msg), std::move(suggestion)});
    };

    DiagnosticEngine diag;
    Lexer lexer(source, filename, diag);
    auto tokens = lexer.tokenize();
    Parser parser(tokens, diag);
    Program ast = parser.parse();
    if (diag.hasErrors()) {
        for (const auto& d : diag.diagnostics()) {
            addIssue("syntax-error", LintSeverity::Error, d.location, d.message);
        }
        return issues;
    }

    // Track identifier usages across AST via token scan for accurate unused-var / unused-import checks
    std::map<std::string, std::size_t> identOccurrences;
    for (const auto& tok : tokens) {
        if (tok.type == TokenType::Identifier) {
            identOccurrences[tok.lexeme]++;
        }
    }

    std::set<std::string> topLevelDecls;

    auto checkExpr = [&](auto& self, Expr* e) -> void {
        if (!e) return;
        if (auto* bin = dynamic_cast<BinaryExpr*>(e)) {
            if (bin->op == BinaryOp::Eq || bin->op == BinaryOp::Neq) {
                auto* li = dynamic_cast<IdentifierExpr*>(bin->left.get());
                auto* ri = dynamic_cast<IdentifierExpr*>(bin->right.get());
                if (li && ri && li->name == ri->name) {
                    addIssue("suspicious-expr", LintSeverity::Warning, bin->location,
                             "Self-comparison '" + li->name + "' with itself is always constant.");
                }
            }
            self(self, bin->left.get());
            self(self, bin->right.get());
        } else if (auto* nc = dynamic_cast<NullCoalesceExpr*>(e)) {
            if (auto* lit = dynamic_cast<LiteralExpr*>(nc->left.get())) {
                if (lit->kind != LiteralKind::Null) {
                    addIssue("suspicious-null", LintSeverity::Warning, nc->location,
                             "Left side of null-coalescing operator is a non-null literal; fallback is unreachable.");
                }
            }
            self(self, nc->left.get());
            self(self, nc->right.get());
        } else if (auto* asExpr = dynamic_cast<CastExpr*>(e)) {
            if (auto* lit = dynamic_cast<LiteralExpr*>(asExpr->target.get())) {
                if (lit->kind == LiteralKind::String && asExpr->typeAnnot && asExpr->typeAnnot->name == "int") {
                    addIssue("unsafe-cast", LintSeverity::Warning, asExpr->location,
                             "Casting string literal to 'int' will fail at runtime.");
                }
            }
            self(self, asExpr->target.get());
        } else if (auto* call = dynamic_cast<CallExpr*>(e)) {
            self(self, call->callee.get());
            for (const auto& a : call->args) self(self, a.get());
        } else if (auto* un = dynamic_cast<UnaryExpr*>(e)) {
            self(self, un->operand.get());
        } else if (auto* asgn = dynamic_cast<AssignExpr*>(e)) {
            self(self, asgn->value.get());
        } else if (auto* idx = dynamic_cast<IndexExpr*>(e)) {
            self(self, idx->target.get());
            self(self, idx->index.get());
        } else if (auto* om = dynamic_cast<OptionalChainExpr*>(e)) {
            self(self, om->target.get());
            self(self, om->index.get());
            for (const auto& a : om->args) self(self, a.get());
        } else if (auto* arr = dynamic_cast<ArrayExpr*>(e)) {
            for (const auto& el : arr->elements) self(self, el.get());
        } else if (auto* tup = dynamic_cast<TupleExpr*>(e)) {
            for (const auto& el : tup->elements) self(self, el.get());
        } else if (auto* dict = dynamic_cast<DictExpr*>(e)) {
            for (const auto& ent : dict->entries) {
                self(self, ent.key.get());
                self(self, ent.value.get());
            }
        } else if (auto* m = dynamic_cast<MatchExpr*>(e)) {
            self(self, m->subject.get());
            for (const auto& arm : m->arms) {
                if (arm.guard) self(self, arm.guard.get());
                if (arm.bodyExpr) self(self, arm.bodyExpr.get());
            }
        }
    };

    auto checkStmts = [&](auto& self, const std::vector<std::unique_ptr<Stmt>>& stmts, bool isTopLevel) -> void {
        bool terminated = false;
        for (const auto& sp : stmts) {
            if (!sp) continue;
            if (terminated) {
                addIssue("unreachable-code", LintSeverity::Warning, sp->location,
                         "Statement is unreachable after previous return/throw/break/continue.");
                terminated = false; // report once per dead block
            }

            if (auto* imp = dynamic_cast<ImportStmt*>(sp.get())) {
                if (!imp->namespaceAlias.empty()) {
                    if (identOccurrences[imp->namespaceAlias] <= 1) {
                        addIssue("unused-import", LintSeverity::Warning, imp->location,
                                 "Imported module alias '" + imp->namespaceAlias + "' is never used.");
                    }
                }
                for (const auto& spec : imp->items) {
                    const std::string& local = spec.alias.empty() ? spec.name : spec.alias;
                    if (!local.empty() && local[0] != '_' && identOccurrences[local] <= 1) {
                        addIssue("unused-import", LintSeverity::Warning, imp->location,
                                 "Imported symbol '" + local + "' is never used.");
                    }
                }
            } else if (auto* vd = dynamic_cast<VarDeclStmt*>(sp.get())) {
                if (isTopLevel) {
                    if (!topLevelDecls.insert(vd->name).second) {
                        addIssue("duplicate-decl", LintSeverity::Warning, vd->location,
                                 "Duplicate top-level declaration '" + vd->name + "'.");
                    }
                }
                if (!vd->name.empty() && vd->name[0] != '_' &&
                    vd->visibility != Visibility::Export &&
                    identOccurrences[vd->name] <= 1) {
                    addIssue("unused-variable", LintSeverity::Warning, vd->location,
                             "Variable '" + vd->name + "' is declared but never used.",
                             "Prefix with '_' or remove it.");
                }
                checkExpr(checkExpr, vd->initializer.get());
            } else if (auto* fn = dynamic_cast<FnDeclStmt*>(sp.get())) {
                if (isTopLevel) {
                    if (!topLevelDecls.insert(fn->name).second) {
                        addIssue("duplicate-decl", LintSeverity::Warning, fn->location,
                                 "Duplicate top-level declaration '" + fn->name + "'.");
                    }
                }
                if (fn->visibility == Visibility::Private && identOccurrences[fn->name] <= 1) {
                    addIssue("unused-fn", LintSeverity::Info, fn->location,
                             "Private function '" + fn->name + "' is never called.");
                }
                if (fn->body) self(self, fn->body->statements, false);
            } else if (auto* ifs = dynamic_cast<IfStmt*>(sp.get())) {
                if (auto* lit = dynamic_cast<LiteralExpr*>(ifs->condition.get())) {
                    if (lit->kind == LiteralKind::Bool) {
                        addIssue("suspicious-expr", LintSeverity::Warning, ifs->location,
                                 std::string("Condition is always ") + (lit->boolValue ? "true" : "false") + ".");
                    }
                }
                checkExpr(checkExpr, ifs->condition.get());
                if (ifs->thenBranch) {
                    if (auto* b = dynamic_cast<BlockStmt*>(ifs->thenBranch.get())) {
                        self(self, b->statements, false);
                    }
                }
                if (ifs->elseBranch) {
                    if (auto* b = dynamic_cast<BlockStmt*>(ifs->elseBranch.get())) {
                        self(self, b->statements, false);
                    }
                }
            } else if (auto* ws = dynamic_cast<WhileStmt*>(sp.get())) {
                checkExpr(checkExpr, ws->condition.get());
                if (ws->body) self(self, ws->body->statements, false);
            } else if (auto* fs = dynamic_cast<ForStmt*>(sp.get())) {
                checkExpr(checkExpr, fs->condition.get());
                checkExpr(checkExpr, fs->increment.get());
                if (fs->body) self(self, fs->body->statements, false);
            } else if (auto* fin = dynamic_cast<ForInStmt*>(sp.get())) {
                checkExpr(checkExpr, fin->iterable.get());
                if (fin->body) self(self, fin->body->statements, false);
            } else if (auto* ts = dynamic_cast<TryStmt*>(sp.get())) {
                if (ts->tryBlock) self(self, ts->tryBlock->statements, false);
                if (ts->catchBlock) {
                    if (ts->catchBlock->statements.empty()) {
                        addIssue("empty-catch", LintSeverity::Warning, ts->catchBlock->location,
                                 "Empty catch block silently swallows exceptions.");
                    }
                    self(self, ts->catchBlock->statements, false);
                }
            } else if (auto* blk = dynamic_cast<BlockStmt*>(sp.get())) {
                self(self, blk->statements, false);
            } else if (auto* ret = dynamic_cast<ReturnStmt*>(sp.get())) {
                checkExpr(checkExpr, ret->value.get());
                terminated = true;
            } else if (auto* thr = dynamic_cast<ThrowStmt*>(sp.get())) {
                checkExpr(checkExpr, thr->value.get());
                terminated = true;
            } else if (dynamic_cast<BreakStmt*>(sp.get()) || dynamic_cast<ContinueStmt*>(sp.get())) {
                terminated = true;
            } else if (auto* es = dynamic_cast<ExprStmt*>(sp.get())) {
                checkExpr(checkExpr, es->expression.get());
            }
        }
    };

    checkStmts(checkStmts, ast.statements, true);

    // Run semantic analysis for gradual-type / undefined-var checks as well
    if (filename.find("std/") != 0) {
        std::error_code fec;
        fs::path filePath(filename);
        fs::path parentDir = filePath.parent_path();
        if (!parentDir.empty() && fs::is_directory(parentDir, fec)) {
            RuntimePolicy policy;
            fs::path projRoot = fs::weakly_canonical(parentDir, fec);
            if (projRoot.empty()) projRoot = parentDir;
            for (fs::path cur = projRoot; !cur.empty(); cur = cur.parent_path()) {
                std::error_code mec;
                if (fs::exists(cur / "muz.toml", mec)) {
                    projRoot = cur;
                    break;
                }
                if (cur == cur.parent_path()) break;
            }
            policy.addModuleRoot(projRoot.generic_string());
            policy.addModuleSearchPath(projRoot.generic_string());
            if (fs::is_directory(projRoot / "muz_modules", fec)) {
                policy.addModuleRoot((projRoot / "muz_modules").generic_string());
                policy.addModuleSearchPath((projRoot / "muz_modules").generic_string());
            }
            DiagnosticEngine modDiag;
            ModuleLoader loader(policy, modDiag);
            loader.loadSourceAndCheck(source, filename, parentDir.string());
            for (const auto& d : modDiag.diagnostics()) {
                addIssue("semantic", LintSeverity::Error, d.location, d.message);
            }
        } else {
            std::set<std::string> importedNames;
            for (const auto& sp : ast.statements) {
                if (auto* imp = dynamic_cast<ImportStmt*>(sp.get())) {
                    if (imp->modulePath.rfind("std/", 0) == 0) continue;
                    if (!imp->namespaceAlias.empty()) importedNames.insert(imp->namespaceAlias);
                    for (const auto& it : imp->items) {
                        importedNames.insert(it.alias.empty() ? it.name : it.alias);
                    }
                }
            }
            DiagnosticEngine semDiag;
            SemanticAnalyzer sema(semDiag);
            sema.analyze(ast);
            for (const auto& d : semDiag.diagnostics()) {
                if (d.message.find("Cannot resolve") != std::string::npos ||
                    d.message.find("Relative import") != std::string::npos) {
                    continue;
                }
                bool fromUnresolvedImport = false;
                for (const auto& sym : importedNames) {
                    if (d.message == ("Undefined variable '" + sym + "'.") ||
                        d.message == ("Undefined function '" + sym + "'.")) {
                        fromUnresolvedImport = true;
                        break;
                    }
                }
                if (fromUnresolvedImport) continue;
                addIssue("semantic", LintSeverity::Error, d.location, d.message);
            }
        }
    }

    return issues;
}

std::string formatLintText(const std::vector<LintIssue>& issues) {
    if (issues.empty()) return "No lint issues found.\n";
    std::ostringstream oss;
    for (const auto& i : issues) {
        oss << i.location.filename << ":" << i.location.line << ":" << i.location.column
            << ": " << lintSeverityName(i.severity) << " [" << i.ruleId << "]: " << i.message;
        if (!i.suggestion.empty()) oss << " (" << i.suggestion << ")";
        oss << "\n";
    }
    return oss.str();
}

std::string formatLintJson(const std::vector<LintIssue>& issues) {
    auto arr = std::make_shared<ArrayData>();
    for (const auto& i : issues) {
        auto d = std::make_shared<DictData>();
        d->set(makeStrKey("rule"), Value::makeString("rule"), Value::makeString(i.ruleId));
        d->set(makeStrKey("severity"), Value::makeString("severity"), Value::makeString(lintSeverityName(i.severity)));
        d->set(makeStrKey("file"), Value::makeString("file"), Value::makeString(i.location.filename));
        d->set(makeStrKey("line"), Value::makeString("line"), Value::makeInt(static_cast<std::int64_t>(i.location.line)));
        d->set(makeStrKey("column"), Value::makeString("column"), Value::makeInt(static_cast<std::int64_t>(i.location.column)));
        d->set(makeStrKey("message"), Value::makeString("message"), Value::makeString(i.message));
        d->set(makeStrKey("suggestion"), Value::makeString("suggestion"), Value::makeString(i.suggestion));
        arr->push_back(Value::makeDict(d));
    }
    std::string out, err;
    stringifyJson(Value::makeArray(arr), out, err, true, 2);
    return out + "\n";
}

// ============================================================================
// Native MUZ Testing Framework Runner (muz test)
// ============================================================================

std::vector<std::string> discoverMuzTestFiles(const std::string& path) {
    std::vector<std::string> files;
    std::error_code ec;
    fs::path p(path);
    if (!fs::exists(p, ec)) return files;
    if (fs::is_regular_file(p, ec)) {
        if (p.extension() == ".muz") files.push_back(p.generic_string());
        return files;
    }
    for (auto it = fs::recursive_directory_iterator(p, ec); it != fs::recursive_directory_iterator(); ++it) {
        std::string fname = it->path().filename().string();
        if (it->is_directory(ec)) {
            if (fname == "muz_modules" || fname == ".git" || fname == "build" ||
                fname == "build_asan" || fname == "node_modules" || fname == "dist") {
                it.disable_recursion_pending();
            }
            continue;
        }
        if (!it->is_regular_file(ec)) continue;
        if (it->path().extension() != ".muz") continue;
        std::string rel = it->path().generic_string();
        bool inTestsDir = rel.find("/tests/") != std::string::npos || rel.rfind("tests/", 0) == 0;
        bool isTestFile = (fname.rfind("test_", 0) == 0) ||
                          (fname.size() >= 9 && fname.compare(fname.size() - 9, 9, "_test.muz") == 0);
        if (inTestsDir || isTestFile) {
            files.push_back(it->path().generic_string());
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

MuzTestReport runMuzTests(const std::vector<std::string>& files,
                          const std::string& filter,
                          const std::vector<std::string>& modulePaths) {
    MuzTestReport report;
    auto tAll0 = std::chrono::steady_clock::now();

    for (const auto& file : files) {
        MuzEngine engine;
        RuntimePolicy policy;
        policy.moduleSearchPaths = modulePaths;
        std::error_code wec;
        fs::path fileDir = fs::weakly_canonical(fs::path(file), wec);
        if (fileDir.empty()) fileDir = fs::path(file);
        fileDir = fileDir.parent_path();
        if (!fileDir.empty()) {
            fs::path projRoot = fileDir;
            for (fs::path cur = fileDir; !cur.empty(); cur = cur.parent_path()) {
                std::error_code fec;
                if (fs::exists(cur / "muz.toml", fec)) {
                    projRoot = cur;
                    break;
                }
                if (cur.filename() == "tests" && cur.has_parent_path()) {
                    projRoot = cur.parent_path();
                    break;
                }
                if (cur == cur.parent_path()) break;
            }
            policy.addModuleRoot(projRoot.generic_string());
            policy.addModuleSearchPath(projRoot.generic_string());
            std::error_code mec;
            if (fs::is_directory(projRoot / "muz_modules", mec)) {
                policy.addModuleRoot((projRoot / "muz_modules").generic_string());
                policy.addModuleSearchPath((projRoot / "muz_modules").generic_string());
            }
        }
        engine.setPolicy(policy);
        DiagnosticEngine diag;
        std::ostringstream out;
        std::istringstream emptyIn;
        int code = engine.runFile(file, diag, out, emptyIn, 10000000);

        std::string stdoutText = out.str();
        std::istringstream lines(stdoutText);
        std::string line;
        bool sawResult = false;
        while (std::getline(lines, line)) {
            if (line.rfind("__MUZ_TEST_PASS__\t", 0) == 0) {
                std::istringstream ps(line.substr(18));
                std::string suite, name, msStr;
                std::getline(ps, suite, '\t');
                std::getline(ps, name, '\t');
                std::getline(ps, msStr, '\t');
                std::string full = suite + "::" + name;
                if (!filter.empty() && full.find(filter) == std::string::npos && file.find(filter) == std::string::npos) {
                    continue;
                }
                sawResult = true;
                MuzTestCaseResult r{file, suite, name, "pass", "", std::strtod(msStr.c_str(), nullptr)};
                report.passed++;
                report.results.push_back(std::move(r));
            } else if (line.rfind("__MUZ_TEST_FAIL__\t", 0) == 0) {
                std::istringstream ps(line.substr(18));
                std::string suite, name, msStr, msg;
                std::getline(ps, suite, '\t');
                std::getline(ps, name, '\t');
                std::getline(ps, msStr, '\t');
                std::getline(ps, msg);
                std::string full = suite + "::" + name;
                if (!filter.empty() && full.find(filter) == std::string::npos && file.find(filter) == std::string::npos) {
                    continue;
                }
                sawResult = true;
                MuzTestCaseResult r{file, suite, name, "fail", msg, std::strtod(msStr.c_str(), nullptr)};
                report.failed++;
                report.results.push_back(std::move(r));
            } else if (line.rfind("__MUZ_TEST_SKIP__\t", 0) == 0) {
                std::istringstream ps(line.substr(18));
                std::string suite, name, reason;
                std::getline(ps, suite, '\t');
                std::getline(ps, name, '\t');
                std::getline(ps, reason);
                sawResult = true;
                MuzTestCaseResult r{file, suite, name, "skip", reason, 0.0};
                report.skipped++;
                report.results.push_back(std::move(r));
            }
        }

        if (code != 0 || diag.hasErrors()) {
            std::ostringstream es;
            diag.printAll(es);
            if (!sawResult || !es.str().empty()) {
                MuzTestCaseResult r{file, "runtime", file, "fail", es.str().empty() ? ("Exit code " + std::to_string(code)) : trim(es.str()), 0.0};
                report.failed++;
                report.results.push_back(std::move(r));
            }
        }
    }

    auto tAll1 = std::chrono::steady_clock::now();
    report.totalMs = std::chrono::duration<double, std::milli>(tAll1 - tAll0).count();
    return report;
}

std::string formatTestReportText(const MuzTestReport& report) {
    std::ostringstream oss;
    for (const auto& r : report.results) {
        if (r.status == "pass") {
            oss << "[PASS] " << r.suite << "::" << r.name << " (" << r.file << ")\n";
        } else if (r.status == "skip") {
            oss << "[SKIP] " << r.suite << "::" << r.name << " — " << r.message << "\n";
        } else {
            oss << "[FAIL] " << r.suite << "::" << r.name << " -> " << r.message << "\n";
        }
    }
    oss << "\nMUZ Test Results: " << report.passed << " passed, "
        << report.failed << " failed, " << report.skipped << " skipped\n";
    return oss.str();
}

std::string formatTestReportJson(const MuzTestReport& report) {
    auto root = std::make_shared<DictData>();
    root->set(makeStrKey("passed"), Value::makeString("passed"), Value::makeInt(static_cast<std::int64_t>(report.passed)));
    root->set(makeStrKey("failed"), Value::makeString("failed"), Value::makeInt(static_cast<std::int64_t>(report.failed)));
    root->set(makeStrKey("skipped"), Value::makeString("skipped"), Value::makeInt(static_cast<std::int64_t>(report.skipped)));
    root->set(makeStrKey("durationMs"), Value::makeString("durationMs"), Value::makeFloat(report.totalMs));
    auto arr = std::make_shared<ArrayData>();
    for (const auto& r : report.results) {
        auto d = std::make_shared<DictData>();
        d->set(makeStrKey("file"), Value::makeString("file"), Value::makeString(r.file));
        d->set(makeStrKey("suite"), Value::makeString("suite"), Value::makeString(r.suite));
        d->set(makeStrKey("name"), Value::makeString("name"), Value::makeString(r.name));
        d->set(makeStrKey("status"), Value::makeString("status"), Value::makeString(r.status));
        d->set(makeStrKey("message"), Value::makeString("message"), Value::makeString(r.message));
        d->set(makeStrKey("durationMs"), Value::makeString("durationMs"), Value::makeFloat(r.durationMs));
        arr->push_back(Value::makeDict(d));
    }
    root->set(makeStrKey("results"), Value::makeString("results"), Value::makeArray(arr));
    std::string out, err;
    stringifyJson(Value::makeDict(root), out, err, true, 2);
    return out + "\n";
}

} // namespace muz
