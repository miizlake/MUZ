#include "muz/lsp.hpp"

#include "muz/common.hpp"
#include "muz/devtools.hpp"
#include "muz/json.hpp"
#include "muz/lexer.hpp"
#include "muz/parser.hpp"
#include "muz/semantic.hpp"
#include "muz/stdlib.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <limits>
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

DictKey makeStrKey(const std::string& k) {
    DictKey dk;
    dk.kind = DictKey::Kind::String;
    dk.strVal = k;
    return dk;
}

bool dictGet(const DictPtr& d, const std::string& k, Value& out) {
    if (!d) return false;
    const Value* found = d->find(makeStrKey(k));
    if (!found) return false;
    out = *found;
    return true;
}

std::string dictStr(const DictPtr& d, const std::string& k, const std::string& fb = "") {
    Value v;
    if (dictGet(d, k, v) && v.isString()) return v.asString();
    return fb;
}

std::int64_t dictInt(const DictPtr& d, const std::string& k, std::int64_t fb = 0) {
    Value v;
    if (dictGet(d, k, v) && v.isInt()) return v.asInt();
    return fb;
}

DictPtr dictObj(const DictPtr& d, const std::string& k) {
    Value v;
    if (dictGet(d, k, v) && v.isDict()) return v.asDict();
    return nullptr;
}

ArrayPtr dictArr(const DictPtr& d, const std::string& k) {
    Value v;
    if (dictGet(d, k, v) && v.isArray()) return v.asArray();
    return nullptr;
}

void setStr(const DictPtr& d, const std::string& k, const std::string& v) {
    d->set(makeStrKey(k), Value::makeString(k), Value::makeString(v));
}

void setInt(const DictPtr& d, const std::string& k, std::int64_t v) {
    d->set(makeStrKey(k), Value::makeString(k), Value::makeInt(v));
}

void setBool(const DictPtr& d, const std::string& k, bool v) {
    d->set(makeStrKey(k), Value::makeString(k), Value::makeBool(v));
}

void setObj(const DictPtr& d, const std::string& k, const DictPtr& v) {
    d->set(makeStrKey(k), Value::makeString(k), v ? Value::makeDict(v) : Value::makeNull());
}

void setArr(const DictPtr& d, const std::string& k, const ArrayPtr& v) {
    d->set(makeStrKey(k), Value::makeString(k), Value::makeArray(v));
}

DictPtr makeRange(std::size_t line1, std::size_t col1, std::size_t len = 1) {
    auto r = std::make_shared<DictData>();
    auto s = std::make_shared<DictData>();
    auto e = std::make_shared<DictData>();
    std::int64_t l0 = line1 > 0 ? static_cast<std::int64_t>(line1 - 1) : 0;
    std::int64_t c0 = col1 > 0 ? static_cast<std::int64_t>(col1 - 1) : 0;
    setInt(s, "line", l0);
    setInt(s, "character", c0);
    setInt(e, "line", l0);
    setInt(e, "character", c0 + static_cast<std::int64_t>(len > 0 ? len : 1));
    setObj(r, "start", s);
    setObj(r, "end", e);
    return r;
}

std::string wordAt(const std::string& text, std::size_t line0, std::size_t char0) {
    std::istringstream iss(text);
    std::string line;
    for (std::size_t i = 0; i <= line0; ++i) {
        if (!std::getline(iss, line)) return "";
    }
    if (char0 > line.size()) return "";
    auto isWord = [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '_';
    };
    std::size_t start = char0;
    while (start > 0 && isWord(line[start - 1])) --start;
    std::size_t end = char0;
    while (end < line.size() && isWord(line[end])) ++end;
    return line.substr(start, end - start);
}

std::string serialize(const DictPtr& d) {
    std::string out, err;
    stringifyJson(Value::makeDict(d), out, err, false, 2);
    return out;
}

std::string makeJsonRpcResponse(const Value& idVal, const Value& result) {
    auto r = std::make_shared<DictData>();
    setStr(r, "jsonrpc", "2.0");
    r->set(makeStrKey("id"), Value::makeString("id"), idVal);
    r->set(makeStrKey("result"), Value::makeString("result"), result);
    return serialize(r);
}

std::string makeJsonRpcError(const Value& idVal, int code, const std::string& msg) {
    auto r = std::make_shared<DictData>();
    setStr(r, "jsonrpc", "2.0");
    r->set(makeStrKey("id"), Value::makeString("id"), idVal);
    auto err = std::make_shared<DictData>();
    setInt(err, "code", code);
    setStr(err, "message", msg);
    setObj(r, "error", err);
    return serialize(r);
}

std::vector<Token> tokenizeSafe(const std::string& text, const std::string& file) {
    DiagnosticEngine d;
    Lexer lex(text, file, d);
    return lex.tokenize();
}

const std::vector<std::string>& muzKeywords() {
    static const std::vector<std::string> kws = {
        "let", "const", "fn", "return", "if", "else", "while", "for", "in",
        "break", "continue", "true", "false", "null", "try", "catch", "throw",
        "import", "export", "private", "from", "as", "is", "struct", "enum",
        "interface", "match", "yield", "async", "await", "int", "float",
        "string", "bool", "void", "any", "unknown", "array", "dict", "range",
        "generator", "task"
    };
    return kws;
}

} // namespace

std::string LspServer::uriToFilename(const std::string& uri) const {
    if (uri.rfind("file://", 0) == 0) return uri.substr(7);
    return uri;
}

std::string LspServer::makeDiagnosticsNotification(const std::string& uri, const std::string& text) const {
    std::string fname = uriToFilename(uri);
    auto diagsArr = std::make_shared<ArrayData>();

    // Never execute user code — static lexer/parser/lint only!
    auto issues = lintSource(text, fname);
    for (const auto& issue : issues) {
        auto d = std::make_shared<DictData>();
        setObj(d, "range", makeRange(issue.location.line, issue.location.column, 1));
        int sev = 2; // Warning
        if (issue.severity == LintSeverity::Error) sev = 1;
        else if (issue.severity == LintSeverity::Info) sev = 3;
        setInt(d, "severity", sev);
        setStr(d, "code", issue.ruleId);
        setStr(d, "source", "muz");
        setStr(d, "message", issue.message);
        diagsArr->push_back(Value::makeDict(d));
    }

    auto params = std::make_shared<DictData>();
    setStr(params, "uri", uri);
    setArr(params, "diagnostics", diagsArr);

    auto notif = std::make_shared<DictData>();
    setStr(notif, "jsonrpc", "2.0");
    setStr(notif, "method", "textDocument/publishDiagnostics");
    setObj(notif, "params", params);
    return serialize(notif);
}

std::string LspServer::handleMessage(const std::string& jsonBody, std::vector<std::string>& outNotifications) {
    if (jsonBody.size() > kMaxMessageBytes) {
        return makeJsonRpcError(Value::makeNull(), -32600, "Message exceeds maximum allowed size.");
    }
    Value root;
    std::string parseErr;
    if (!parseJson(jsonBody, root, parseErr, JsonLimits{64, kMaxMessageBytes})) {
        return makeJsonRpcError(Value::makeNull(), -32700, "Parse error: " + parseErr);
    }
    if (!root.isDict() || !root.asDict()) {
        return makeJsonRpcError(Value::makeNull(), -32600, "Invalid Request: expected JSON object.");
    }
    DictPtr req = root.asDict();
    std::string method = dictStr(req, "method");
    if (method.empty()) {
        return makeJsonRpcError(Value::makeNull(), -32600, "Invalid Request: missing 'method'.");
    }

    Value idVal = Value::makeNull();
    bool hasId = dictGet(req, "id", idVal);
    DictPtr params = dictObj(req, "params");

    if (method == "initialize") {
        initialized_ = true;
        auto res = std::make_shared<DictData>();
        auto caps = std::make_shared<DictData>();
        setInt(caps, "textDocumentSync", 1); // Full document sync
        setBool(caps, "hoverProvider", true);
        setBool(caps, "definitionProvider", true);
        setBool(caps, "referencesProvider", true);
        setBool(caps, "documentSymbolProvider", true);
        setBool(caps, "workspaceSymbolProvider", true);
        setBool(caps, "renameProvider", true);
        setBool(caps, "documentFormattingProvider", true);
        setBool(caps, "codeActionProvider", true);
        auto comp = std::make_shared<DictData>();
        auto triggers = std::make_shared<ArrayData>();
        triggers->push_back(Value::makeString("."));
        setArr(comp, "triggerCharacters", triggers);
        setObj(caps, "completionProvider", comp);
        auto sigHelp = std::make_shared<DictData>();
        auto sigTrig = std::make_shared<ArrayData>();
        sigTrig->push_back(Value::makeString("("));
        sigTrig->push_back(Value::makeString(","));
        setArr(sigHelp, "triggerCharacters", sigTrig);
        setObj(caps, "signatureHelpProvider", sigHelp);
        setObj(res, "capabilities", caps);
        auto info = std::make_shared<DictData>();
        setStr(info, "name", "muz-lsp");
        setStr(info, "version", MUZ_VERSION);
        setObj(res, "serverInfo", info);
        return makeJsonRpcResponse(idVal, Value::makeDict(res));
    }

    if (method == "initialized" || method == "workspace/didChangeConfiguration") {
        return "";
    }

    if (method == "shutdown") {
        shutdownRequested_ = true;
        return makeJsonRpcResponse(idVal, Value::makeNull());
    }

    if (method == "exit") {
        exitRequested_ = true;
        return "";
    }

    if (method == "textDocument/didOpen" && params) {
        DictPtr td = dictObj(params, "textDocument");
        if (td) {
            std::string uri = dictStr(td, "uri");
            std::string text = dictStr(td, "text");
            int ver = static_cast<int>(dictInt(td, "version", 0));
            docs_[uri] = DocEntry{uri, text, ver};
            outNotifications.push_back(makeDiagnosticsNotification(uri, text));
        }
        return "";
    }

    if (method == "textDocument/didChange" && params) {
        DictPtr td = dictObj(params, "textDocument");
        ArrayPtr changes = dictArr(params, "contentChanges");
        if (td && changes && !changes->empty()) {
            std::string uri = dictStr(td, "uri");
            auto& entry = docs_[uri];
            entry.uri = uri;
            entry.version = static_cast<int>(dictInt(td, "version", entry.version + 1));
            const auto& last = changes->back();
            if (last.isDict()) entry.text = dictStr(last.asDict(), "text", entry.text);
            outNotifications.push_back(makeDiagnosticsNotification(uri, entry.text));
        }
        return "";
    }

    if (method == "textDocument/didClose" && params) {
        DictPtr td = dictObj(params, "textDocument");
        if (td) docs_.erase(dictStr(td, "uri"));
        return "";
    }

    if (method == "textDocument/didSave") {
        return "";
    }

    auto getDocText = [&](std::string& outUri, std::string& outText) -> bool {
        if (!params) return false;
        DictPtr td = dictObj(params, "textDocument");
        if (!td) return false;
        outUri = dictStr(td, "uri");
        auto it = docs_.find(outUri);
        if (it == docs_.end()) return false;
        outText = it->second.text;
        return true;
    };

    if (method == "textDocument/hover") {
        std::string uri, text;
        if (!getDocText(uri, text)) return makeJsonRpcResponse(idVal, Value::makeNull());
        DictPtr pos = dictObj(params, "position");
        std::size_t l0 = pos ? static_cast<std::size_t>(std::max<std::int64_t>(0, dictInt(pos, "line"))) : 0;
        std::size_t c0 = pos ? static_cast<std::size_t>(std::max<std::int64_t>(0, dictInt(pos, "character"))) : 0;
        std::string word = wordAt(text, l0, c0);
        if (word.empty()) return makeJsonRpcResponse(idVal, Value::makeNull());

        std::string hoverText;
        ModuleDoc doc = generateModuleDoc(text, uriToFilename(uri));
        for (const auto& s : doc.symbols) {
            if (s.name == word) {
                hoverText = "```muz\n" + s.signature + "\n```";
                if (!s.summary.empty()) hoverText += "\n\n" + s.summary;
                break;
            }
        }
        if (hoverText.empty()) {
            const auto& kws = muzKeywords();
            if (std::find(kws.begin(), kws.end(), word) != kws.end()) {
                hoverText = "MUZ keyword/type `" + word + "`";
            }
        }
        if (hoverText.empty()) return makeJsonRpcResponse(idVal, Value::makeNull());
        auto res = std::make_shared<DictData>();
        auto contents = std::make_shared<DictData>();
        setStr(contents, "kind", "markdown");
        setStr(contents, "value", hoverText);
        setObj(res, "contents", contents);
        return makeJsonRpcResponse(idVal, Value::makeDict(res));
    }

    if (method == "textDocument/completion") {
        std::string uri, text;
        getDocText(uri, text);
        auto items = std::make_shared<ArrayData>();
        auto addItem = [&](const std::string& label, int kind, const std::string& detail = "") {
            auto it = std::make_shared<DictData>();
            setStr(it, "label", label);
            setInt(it, "kind", kind);
            if (!detail.empty()) setStr(it, "detail", detail);
            items->push_back(Value::makeDict(it));
        };
        for (const auto& kw : muzKeywords()) addItem(kw, 14, "keyword");
        const auto& builtins = StdLib::builtins();
        const std::size_t globalCount = StdLib::globalBuiltinCount();
        for (std::size_t i = 0; i < globalCount && i < builtins.size(); ++i) {
            addItem(builtins[i].name, 3, "builtin");
        }
        if (!text.empty()) {
            ModuleDoc doc = generateModuleDoc(text, uriToFilename(uri));
            for (const auto& s : doc.symbols) {
                int kind = (s.kind == "struct" || s.kind == "interface") ? 22 : (s.kind == "enum" ? 13 : 3);
                addItem(s.name, kind, s.signature);
            }
        }
        return makeJsonRpcResponse(idVal, Value::makeArray(items));
    }

    if (method == "textDocument/documentSymbol") {
        std::string uri, text;
        if (!getDocText(uri, text)) return makeJsonRpcResponse(idVal, Value::makeArray(std::make_shared<ArrayData>()));
        ModuleDoc doc = generateModuleDoc(text, uriToFilename(uri));
        auto arr = std::make_shared<ArrayData>();
        for (const auto& s : doc.symbols) {
            auto sym = std::make_shared<DictData>();
            setStr(sym, "name", s.name);
            int kind = 12; // Function
            if (s.kind == "struct") kind = 23;
            else if (s.kind == "enum") kind = 10;
            else if (s.kind == "interface") kind = 11;
            else if (s.kind == "const") kind = 14;
            else if (s.kind == "let") kind = 13;
            setInt(sym, "kind", kind);
            auto range = makeRange(s.line, 1, s.name.size());
            setObj(sym, "range", range);
            setObj(sym, "selectionRange", range);
            arr->push_back(Value::makeDict(sym));
        }
        return makeJsonRpcResponse(idVal, Value::makeArray(arr));
    }

    if (method == "workspace/symbol") {
        std::string query = params ? dictStr(params, "query") : "";
        auto arr = std::make_shared<ArrayData>();
        for (const auto& [uri, entry] : docs_) {
            ModuleDoc doc = generateModuleDoc(entry.text, uriToFilename(uri));
            for (const auto& s : doc.symbols) {
                if (!query.empty() && s.name.find(query) == std::string::npos) continue;
                auto sym = std::make_shared<DictData>();
                setStr(sym, "name", s.name);
                setInt(sym, "kind", s.kind == "struct" ? 23 : 12);
                auto loc = std::make_shared<DictData>();
                setStr(loc, "uri", uri);
                setObj(loc, "range", makeRange(s.line, 1, s.name.size()));
                setObj(sym, "location", loc);
                arr->push_back(Value::makeDict(sym));
            }
        }
        return makeJsonRpcResponse(idVal, Value::makeArray(arr));
    }

    if (method == "textDocument/definition") {
        std::string uri, text;
        if (!getDocText(uri, text)) return makeJsonRpcResponse(idVal, Value::makeNull());
        DictPtr pos = dictObj(params, "position");
        std::size_t l0 = pos ? static_cast<std::size_t>(std::max<std::int64_t>(0, dictInt(pos, "line"))) : 0;
        std::size_t c0 = pos ? static_cast<std::size_t>(std::max<std::int64_t>(0, dictInt(pos, "character"))) : 0;
        std::string word = wordAt(text, l0, c0);
        ModuleDoc doc = generateModuleDoc(text, uriToFilename(uri));
        for (const auto& s : doc.symbols) {
            if (s.name == word) {
                auto loc = std::make_shared<DictData>();
                setStr(loc, "uri", uri);
                setObj(loc, "range", makeRange(s.line, 1, s.name.size()));
                return makeJsonRpcResponse(idVal, Value::makeDict(loc));
            }
        }
        return makeJsonRpcResponse(idVal, Value::makeNull());
    }

    if (method == "textDocument/references") {
        std::string uri, text;
        if (!getDocText(uri, text)) return makeJsonRpcResponse(idVal, Value::makeArray(std::make_shared<ArrayData>()));
        DictPtr pos = dictObj(params, "position");
        std::size_t l0 = pos ? static_cast<std::size_t>(std::max<std::int64_t>(0, dictInt(pos, "line"))) : 0;
        std::size_t c0 = pos ? static_cast<std::size_t>(std::max<std::int64_t>(0, dictInt(pos, "character"))) : 0;
        std::string word = wordAt(text, l0, c0);
        auto arr = std::make_shared<ArrayData>();
        if (!word.empty()) {
            for (const auto& tok : tokenizeSafe(text, uriToFilename(uri))) {
                if (tok.type == TokenType::Identifier && tok.lexeme == word) {
                    auto loc = std::make_shared<DictData>();
                    setStr(loc, "uri", uri);
                    setObj(loc, "range", makeRange(tok.location.line, tok.location.column, word.size()));
                    arr->push_back(Value::makeDict(loc));
                }
            }
        }
        return makeJsonRpcResponse(idVal, Value::makeArray(arr));
    }

    if (method == "textDocument/rename") {
        std::string uri, text;
        if (!getDocText(uri, text)) return makeJsonRpcResponse(idVal, Value::makeNull());
        DictPtr pos = dictObj(params, "position");
        std::string newName = params ? dictStr(params, "newName") : "";
        if (newName.empty()) return makeJsonRpcError(idVal, -32602, "newName must not be empty.");
        std::size_t l0 = pos ? static_cast<std::size_t>(std::max<std::int64_t>(0, dictInt(pos, "line"))) : 0;
        std::size_t c0 = pos ? static_cast<std::size_t>(std::max<std::int64_t>(0, dictInt(pos, "character"))) : 0;
        std::string oldName = wordAt(text, l0, c0);
        if (oldName.empty()) return makeJsonRpcResponse(idVal, Value::makeNull());
        auto edits = std::make_shared<ArrayData>();
        for (const auto& tok : tokenizeSafe(text, uriToFilename(uri))) {
            if (tok.type == TokenType::Identifier && tok.lexeme == oldName) {
                auto te = std::make_shared<DictData>();
                setObj(te, "range", makeRange(tok.location.line, tok.location.column, oldName.size()));
                setStr(te, "newText", newName);
                edits->push_back(Value::makeDict(te));
            }
        }
        auto changes = std::make_shared<DictData>();
        setArr(changes, uri, edits);
        auto edit = std::make_shared<DictData>();
        setObj(edit, "changes", changes);
        return makeJsonRpcResponse(idVal, Value::makeDict(edit));
    }

    if (method == "textDocument/signatureHelp") {
        std::string uri, text;
        if (!getDocText(uri, text)) return makeJsonRpcResponse(idVal, Value::makeNull());
        DictPtr pos = dictObj(params, "position");
        std::size_t l0 = pos ? static_cast<std::size_t>(std::max<std::int64_t>(0, dictInt(pos, "line"))) : 0;
        std::size_t c0 = pos ? static_cast<std::size_t>(std::max<std::int64_t>(0, dictInt(pos, "character"))) : 0;
        std::istringstream iss(text);
        std::string line;
        for (std::size_t i = 0; i <= l0; ++i) std::getline(iss, line);
        std::size_t paren = line.rfind('(', std::min(c0, line.size()));
        if (paren == std::string::npos) return makeJsonRpcResponse(idVal, Value::makeNull());
        std::string fnName = wordAt(text, l0, paren);
        ModuleDoc doc = generateModuleDoc(text, uriToFilename(uri));
        for (const auto& s : doc.symbols) {
            if (s.name == fnName) {
                auto sigs = std::make_shared<ArrayData>();
                auto si = std::make_shared<DictData>();
                setStr(si, "label", s.signature);
                if (!s.summary.empty()) setStr(si, "documentation", s.summary);
                sigs->push_back(Value::makeDict(si));
                auto res = std::make_shared<DictData>();
                setArr(res, "signatures", sigs);
                setInt(res, "activeSignature", 0);
                setInt(res, "activeParameter", 0);
                return makeJsonRpcResponse(idVal, Value::makeDict(res));
            }
        }
        return makeJsonRpcResponse(idVal, Value::makeNull());
    }

    if (method == "textDocument/formatting") {
        std::string uri, text;
        if (!getDocText(uri, text)) return makeJsonRpcResponse(idVal, Value::makeArray(std::make_shared<ArrayData>()));
        FormatResult fr = formatSource(text, uriToFilename(uri));
        auto arr = std::make_shared<ArrayData>();
        if (fr.ok && fr.changed) {
            std::size_t lines = static_cast<std::size_t>(std::count(text.begin(), text.end(), '\n')) + 1;
            auto te = std::make_shared<DictData>();
            auto r = std::make_shared<DictData>();
            auto s = std::make_shared<DictData>();
            auto e = std::make_shared<DictData>();
            setInt(s, "line", 0);
            setInt(s, "character", 0);
            setInt(e, "line", static_cast<std::int64_t>(lines));
            setInt(e, "character", 0);
            setObj(r, "start", s);
            setObj(r, "end", e);
            setObj(te, "range", r);
            setStr(te, "newText", fr.formatted);
            arr->push_back(Value::makeDict(te));
        }
        return makeJsonRpcResponse(idVal, Value::makeArray(arr));
    }

    if (method == "textDocument/codeAction") {
        std::string uri, text;
        if (!getDocText(uri, text)) return makeJsonRpcResponse(idVal, Value::makeArray(std::make_shared<ArrayData>()));
        auto actions = std::make_shared<ArrayData>();
        auto issues = lintSource(text, uriToFilename(uri));
        for (const auto& iss : issues) {
            if (iss.ruleId == "unused-variable" || iss.ruleId == "empty-catch") {
                auto act = std::make_shared<DictData>();
                setStr(act, "title", "Suppress lint rule '" + iss.ruleId + "'");
                setStr(act, "kind", "quickfix");
                auto te = std::make_shared<DictData>();
                setObj(te, "range", makeRange(iss.location.line, 1, 0));
                setStr(te, "newText", "// muz-lint: ignore " + iss.ruleId + "\n");
                auto edits = std::make_shared<ArrayData>();
                edits->push_back(Value::makeDict(te));
                auto changes = std::make_shared<DictData>();
                setArr(changes, uri, edits);
                auto we = std::make_shared<DictData>();
                setObj(we, "changes", changes);
                setObj(act, "edit", we);
                actions->push_back(Value::makeDict(act));
            }
        }
        return makeJsonRpcResponse(idVal, Value::makeArray(actions));
    }

    if (hasId) {
        return makeJsonRpcError(idVal, -32601, "Method not found: " + method);
    }
    return "";
}

bool LspServer::readFramedMessage(std::istream& in, std::string& outBody, std::string& outError) {
    std::string line;
    std::size_t contentLength = 0;
    bool hasLength = false;

    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) break;
        std::string lower = line;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (lower.rfind("content-length:", 0) == 0) {
            std::string val = trim(line.substr(15));
            if (val.empty()) {
                outError = "Empty Content-Length header.";
                return false;
            }
            std::size_t parsed = 0;
            constexpr std::size_t kMax = std::numeric_limits<std::size_t>::max();
            for (char c : val) {
                if (c < '0' || c > '9') {
                    outError = "Invalid Content-Length header.";
                    return false;
                }
                std::size_t d = static_cast<std::size_t>(c - '0');
                if (parsed > (kMax - d) / 10) {
                    outError = "Content-Length overflow.";
                    return false;
                }
                parsed = parsed * 10 + d;
            }
            if (parsed > kMaxMessageBytes) {
                outError = "Content-Length exceeds maximum allowed size.";
                return false;
            }
            contentLength = parsed;
            hasLength = true;
        }
    }

    if (!hasLength) {
        if (in.eof()) return false;
        outError = "Missing Content-Length header.";
        return false;
    }

    outBody.assign(contentLength, '\0');
    if (contentLength > 0) {
        in.read(outBody.data(), static_cast<std::streamsize>(contentLength));
        if (static_cast<std::size_t>(in.gcount()) != contentLength) {
            outError = "Truncated JSON-RPC message body.";
            return false;
        }
    }
    return true;
}

void LspServer::writeFramedMessage(std::ostream& out, const std::string& body) {
    out << "Content-Length: " << body.size() << "\r\n\r\n" << body;
    out.flush();
}

int LspServer::runStdio(std::istream& in, std::ostream& out) {
    while (!exitRequested_) {
        std::string body;
        std::string err;
        if (!readFramedMessage(in, body, err)) {
            if (!err.empty()) {
                writeFramedMessage(out, makeJsonRpcError(Value::makeNull(), -32700, err));
            }
            break;
        }
        std::vector<std::string> notifications;
        std::string resp = handleMessage(body, notifications);
        if (!resp.empty()) {
            writeFramedMessage(out, resp);
        }
        for (const auto& n : notifications) {
            writeFramedMessage(out, n);
        }
    }
    return shutdownRequested_ ? 0 : 1;
}

} // namespace muz
