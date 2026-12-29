#include "muz/repl.hpp"

#include "muz/common.hpp"
#include "muz/engine.hpp"
#include "muz/lexer.hpp"
#include "muz/parser.hpp"
#include "muz/semantic.hpp"

#include <cctype>
#include <sstream>

namespace muz {

namespace {

std::string trim(const std::string& s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool looksLikeStatement(const std::string& s) {
    const std::vector<std::string> prefixes = {
        "let ", "const ", "fn ", "async ", "struct ", "enum ", "interface ",
        "import ", "export ", "private ", "if ", "if(", "while ", "while(",
        "for ", "for(", "try ", "try{", "throw ", "return ", "say(", "print("
    };
    for (const auto& p : prefixes) {
        if (s.rfind(p, 0) == 0) return true;
    }
    if (s.back() == ';') return true;
    // Top-level assignment (single '=' not '==' / '!=' / '<=' / '>=' / '=>')
    int depth = 0;
    bool inStr = false;
    bool esc = false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (inStr) {
            if (esc) esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"') inStr = false;
            continue;
        }
        if (c == '"') { inStr = true; continue; }
        if (c == '(' || c == '[' || c == '{') { ++depth; continue; }
        if (c == ')' || c == ']' || c == '}') { if (depth > 0) --depth; continue; }
        if (depth == 0 && c == '=') {
            char prev = (i > 0) ? s[i - 1] : '\0';
            char next = (i + 1 < s.size()) ? s[i + 1] : '\0';
            if (prev != '=' && prev != '!' && prev != '<' && prev != '>' &&
                next != '=' && next != '>') {
                return true;
            }
        }
    }
    return false;
}

std::string joinUnits(const std::vector<std::string>& units) {
    std::ostringstream oss;
    for (const auto& u : units) {
        oss << u << "\n";
    }
    return oss.str();
}

std::string extractDeclaredName(const std::string& unit) {
    std::istringstream iss(unit);
    std::string kw, name;
    iss >> kw;
    if (kw == "async" || kw == "export" || kw == "private") {
        iss >> kw;
    }
    if (kw == "let" || kw == "const" || kw == "fn" ||
        kw == "struct" || kw == "enum" || kw == "interface") {
        iss >> name;
        std::size_t cut = name.find_first_of("(:={");
        if (cut != std::string::npos) name = name.substr(0, cut);
        if (!name.empty()) return kw + " " + name;
    }
    return "";
}

} // namespace

void ReplSession::reset() {
    committedUnits_.clear();
    counter_ = 0;
}

bool ReplSession::isInputComplete(const std::string& buffer) noexcept {
    int braces = 0;
    int parens = 0;
    int brackets = 0;
    bool inStr = false;
    bool esc = false;
    bool inLineComment = false;
    bool inBlockComment = false;

    for (std::size_t i = 0; i < buffer.size(); ++i) {
        char c = buffer[i];
        char next = (i + 1 < buffer.size()) ? buffer[i + 1] : '\0';
        if (inLineComment) {
            if (c == '\n') inLineComment = false;
            continue;
        }
        if (inBlockComment) {
            if (c == '*' && next == '/') { inBlockComment = false; ++i; }
            continue;
        }
        if (inStr) {
            if (esc) esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"') inStr = false;
            continue;
        }
        if (c == '/' && next == '/') { inLineComment = true; ++i; continue; }
        if (c == '/' && next == '*') { inBlockComment = true; ++i; continue; }
        if (c == '"') { inStr = true; continue; }
        if (c == '{') ++braces;
        else if (c == '}') --braces;
        else if (c == '(') ++parens;
        else if (c == ')') --parens;
        else if (c == '[') ++brackets;
        else if (c == ']') --brackets;
    }
    return !inStr && !inBlockComment && braces <= 0 && parens <= 0 && brackets <= 0;
}

ReplEvalResult ReplSession::eval(const std::string& rawInput) {
    ReplEvalResult res;
    std::string input = trim(rawInput);
    if (input.empty()) return res;

    if (input == ":quit" || input == ":exit" || input == ":q") {
        res.exitRequested = true;
        return res;
    }
    if (input == ":help" || input == ":h") {
        res.output =
            "MUZ " + std::string(MUZ_VERSION) + " Interactive REPL\n"
            "  :help, :h         Show this help\n"
            "  :reset            Reset session state\n"
            "  :vars             List declared variables/functions/types\n"
            "  :type <expr>      Inspect expression runtime type\n"
            "  :ast <code>       Print AST for snippet\n"
            "  :bytecode <code>  Print bytecode disassembly\n"
            "  :history          Show command history\n"
            "  :quit, :exit      Exit REPL\n";
        return res;
    }
    if (input == ":reset") {
        reset();
        res.output = "Session reset.\n";
        return res;
    }
    if (input == ":history") {
        std::ostringstream oss;
        for (std::size_t i = 0; i < history_.size(); ++i) {
            oss << "  " << (i + 1) << ": " << history_[i] << "\n";
        }
        res.output = oss.str();
        return res;
    }
    if (input == ":vars") {
        std::ostringstream oss;
        for (const auto& u : committedUnits_) {
            std::string decl = extractDeclaredName(u);
            if (!decl.empty()) oss << "  " << decl << "\n";
        }
        res.output = oss.str().empty() ? "  (no declarations)\n" : oss.str();
        return res;
    }

    history_.push_back(input);

    MuzEngine engine;
    engine.setPolicy(policy_);

    if (input.rfind(":ast ", 0) == 0) {
        std::string snippet = joinUnits(committedUnits_) + input.substr(5) + "\n";
        DiagnosticEngine diag;
        auto art = engine.compile(snippet, "<repl>", diag);
        if (diag.hasErrors()) {
            std::ostringstream es;
            diag.printAll(es);
            res.ok = false;
            res.error = es.str();
        } else {
            res.output = art.ast.dump() + "\n";
        }
        return res;
    }
    if (input.rfind(":bytecode ", 0) == 0) {
        std::string snippet = joinUnits(committedUnits_) + input.substr(10) + "\n";
        DiagnosticEngine diag;
        auto art = engine.compile(snippet, "<repl>", diag);
        if (diag.hasErrors()) {
            std::ostringstream es;
            diag.printAll(es);
            res.ok = false;
            res.error = es.str();
        } else {
            res.output = art.bytecode.disassemble();
        }
        return res;
    }

    std::string marker = "__muz_repl_mark_" + std::to_string(++counter_) + "__";
    std::string probeExpr;
    bool isTypeProbe = false;
    if (input.rfind(":type ", 0) == 0) {
        probeExpr = trim(input.substr(6));
        isTypeProbe = true;
    }

    std::ostringstream fullSrc;
    fullSrc << joinUnits(committedUnits_);
    fullSrc << "say(\"" << marker << "\")\n";

    bool isExpr = false;
    if (isTypeProbe) {
        fullSrc << "let __repl_t = (" << probeExpr << ")\n";
        fullSrc << "say(type(__repl_t))\n";
    } else if (!looksLikeStatement(input)) {
        isExpr = true;
        fullSrc << "let __repl_v = (" << input << ")\n";
        fullSrc << "say(type(__repl_v))\n";
        fullSrc << "say(__repl_v)\n";
    } else {
        fullSrc << input << "\n";
    }

    DiagnosticEngine diag;
    std::ostringstream out;
    std::istringstream emptyIn;
    int code = engine.run(fullSrc.str(), "<repl>", diag, out, emptyIn, 5000000);
    if (code != 0 || diag.hasErrors()) {
        std::ostringstream es;
        diag.printAll(es);
        res.ok = false;
        res.error = es.str();
        return res;
    }

    std::string rawOut = out.str();
    std::string tag = marker + "\n";
    std::size_t pos = rawOut.find(tag);
    std::string after = (pos != std::string::npos) ? rawOut.substr(pos + tag.size()) : rawOut;

    if (isTypeProbe) {
        res.valueType = trim(after);
        res.output = res.valueType + "\n";
        return res;
    }

    if (isExpr) {
        std::size_t nl = after.find('\n');
        if (nl != std::string::npos) {
            res.valueType = after.substr(0, nl);
            std::string valText = after.substr(nl + 1);
            res.output = valText;
        } else {
            res.output = after;
        }
        // Only commit side-effectful calls if they aren't pure expressions? Wait: re-running pure exprs is harmless
        // and keeps side effects like push(arr, 1) persistent!
        if (input.find('(') != std::string::npos) {
            committedUnits_.push_back(input);
        }
    } else {
        res.output = after;
        committedUnits_.push_back(input);
    }

    return res;
}

int ReplSession::runInteractive(std::istream& in, std::ostream& out) {
    out << "MUZ " << MUZ_VERSION << " Interactive REPL (type :help for commands, :quit to exit)\n";
    std::string buffer;
    std::string line;

    while (true) {
        out << (buffer.empty() ? "muz> " : "...> ");
        out.flush();
        if (!std::getline(in, line)) {
            out << "\n";
            break;
        }
        if (buffer.empty() && !line.empty() && line[0] == ':') {
            auto res = eval(line);
            if (!res.output.empty()) out << res.output;
            if (!res.error.empty()) out << res.error;
            if (res.exitRequested) break;
            continue;
        }
        buffer += line + "\n";
        if (!isInputComplete(buffer)) {
            continue;
        }
        auto res = eval(buffer);
        buffer.clear();
        if (!res.output.empty()) out << res.output;
        if (!res.error.empty()) out << res.error;
        if (res.exitRequested) break;
    }
    return 0;
}

} // namespace muz
