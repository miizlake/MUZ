#include "muz/debugger.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <sstream>

namespace muz {

namespace {

std::string trimCopy(const std::string& s) {
    std::size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    std::size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool lookupVarValue(const std::string& name,
                    const std::vector<std::pair<std::string, std::string>>& locals,
                    const std::vector<std::pair<std::string, std::string>>& globals,
                    std::string& outVal) {
    for (const auto& [k, v] : locals) {
        if (k == name) {
            outVal = v;
            return true;
        }
    }
    for (const auto& [k, v] : globals) {
        if (k == name) {
            outVal = v;
            return true;
        }
    }
    return false;
}

bool tryParseNumber(const std::string& s, double& out) {
    if (s.empty()) return false;
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end == s.c_str() + s.size();
}

std::string stripQuotes(const std::string& s) {
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
        return s.substr(1, s.size() - 2);
    }
    return s;
}

bool matchesFile(const std::string& pattern, const std::string& actual) {
    if (pattern.empty()) return true;
    if (pattern == actual) return true;
    std::string pBase = std::filesystem::path(pattern).filename().generic_string();
    std::string aBase = std::filesystem::path(actual).filename().generic_string();
    return pBase == aBase;
}

} // namespace

std::size_t Debugger::addBreakpoint(const std::string& filename,
                                    std::size_t line,
                                    const std::string& condition) {
    Breakpoint bp;
    bp.id = nextBreakpointId_++;
    bp.filename = filename;
    bp.line = line;
    bp.condition = trimCopy(condition);
    bp.enabled = true;
    breakpoints_.push_back(std::move(bp));
    return breakpoints_.back().id;
}

bool Debugger::removeBreakpoint(std::size_t id) {
    auto it = std::find_if(breakpoints_.begin(), breakpoints_.end(),
                           [id](const Breakpoint& bp) { return bp.id == id; });
    if (it == breakpoints_.end()) return false;
    breakpoints_.erase(it);
    return true;
}

void Debugger::clearBreakpoints() {
    breakpoints_.clear();
}

void Debugger::setAction(DebugAction action, std::size_t currentDepth) noexcept {
    switch (action) {
        case DebugAction::Continue:
            mode_ = Mode::Running;
            break;
        case DebugAction::StepInto:
            mode_ = Mode::StepInto;
            break;
        case DebugAction::StepOver:
            mode_ = Mode::StepOver;
            targetDepth_ = currentDepth;
            break;
        case DebugAction::StepOut:
            mode_ = Mode::StepOut;
            targetDepth_ = currentDepth;
            break;
        case DebugAction::Stop:
            mode_ = Mode::Running;
            break;
    }
}

void Debugger::setSourceText(std::string filename, std::string source) {
    sourceFilename_ = std::move(filename);
    sourceText_ = std::move(source);
}

bool Debugger::evaluateSimpleCondition(
    const std::string& expr,
    const std::vector<std::pair<std::string, std::string>>& locals,
    const std::vector<std::pair<std::string, std::string>>& globals) {
    std::string cond = trimCopy(expr);
    if (cond.empty()) return true;

    const std::vector<std::string> ops = {"==", "!=", "<=", ">=", "<", ">"};
    for (const auto& op : ops) {
        std::size_t pos = cond.find(op);
        if (pos == std::string::npos) continue;
        std::string lhs = trimCopy(cond.substr(0, pos));
        std::string rhs = trimCopy(cond.substr(pos + op.size()));
        std::string lVal = lhs;
        std::string rVal = rhs;
        std::string found;
        if (lookupVarValue(lhs, locals, globals, found)) lVal = found;
        if (lookupVarValue(rhs, locals, globals, found)) rVal = found;

        double ln = 0.0, rn = 0.0;
        if (tryParseNumber(lVal, ln) && tryParseNumber(rVal, rn)) {
            if (op == "==") return ln == rn;
            if (op == "!=") return ln != rn;
            if (op == "<=") return ln <= rn;
            if (op == ">=") return ln >= rn;
            if (op == "<") return ln < rn;
            if (op == ">") return ln > rn;
        }
        std::string ls = stripQuotes(lVal);
        std::string rs = stripQuotes(rVal);
        if (op == "==") return ls == rs;
        if (op == "!=") return ls != rs;
        if (op == "<=") return ls <= rs;
        if (op == ">=") return ls >= rs;
        if (op == "<") return ls < rs;
        if (op == ">") return ls > rs;
    }

    std::string v;
    if (lookupVarValue(cond, locals, globals, v)) {
        return v != "false" && v != "null" && v != "0" && v != "0.0" && v != "\"\"" && !v.empty();
    }
    return cond == "true";
}

bool Debugger::shouldPauseAt(const SourceLocation& loc,
                             std::size_t callDepth,
                             const std::vector<std::pair<std::string, std::string>>& locals,
                             const std::vector<std::pair<std::string, std::string>>& globals,
                             std::string& outReason) {
    if (pauseRequested_) {
        pauseRequested_ = false;
        lastStopFile_ = loc.filename;
        lastStopLine_ = loc.line;
        outReason = "pause";
        return true;
    }

    // Check line breakpoints (fire once per line visit)
    for (const auto& bp : breakpoints_) {
        if (!bp.enabled || bp.line != loc.line) continue;
        if (!matchesFile(bp.filename, loc.filename)) continue;
        if (lastStopLine_ == loc.line && lastStopFile_ == loc.filename) continue;
        if (!bp.condition.empty() && !evaluateSimpleCondition(bp.condition, locals, globals)) {
            continue;
        }
        lastStopFile_ = loc.filename;
        lastStopLine_ = loc.line;
        outReason = "breakpoint #" + std::to_string(bp.id);
        return true;
    }

    if (mode_ == Mode::Running) {
        if (lastStopLine_ != loc.line || lastStopFile_ != loc.filename) {
            lastStopLine_ = 0;
        }
        return false;
    }

    if (lastStopLine_ == loc.line && lastStopFile_ == loc.filename) {
        return false;
    }

    bool hit = false;
    if (mode_ == Mode::StepInto) {
        hit = true;
    } else if (mode_ == Mode::StepOver) {
        hit = (callDepth <= targetDepth_);
    } else if (mode_ == Mode::StepOut) {
        hit = (callDepth < targetDepth_);
    }
    if (hit) {
        lastStopFile_ = loc.filename;
        lastStopLine_ = loc.line;
        outReason = "step";
    }
    return hit;
}

bool Debugger::handlePause(const DebugSnapshot& snapshot) {
    if (!onPause_) return true;
    DebugAction action = onPause_(snapshot);
    setAction(action, snapshot.callDepth);
    return action != DebugAction::Stop;
}

std::string Debugger::formatSnapshot(const DebugSnapshot& snap, const std::string& sourceText) {
    std::ostringstream oss;
    oss << "[debug] Stopped (" << snap.stopReason << ") at "
        << snap.location.filename << ":" << snap.location.line << ":" << snap.location.column
        << " in " << (snap.functionName.empty() ? "<script>" : snap.functionName) << "\n";
    if (!sourceText.empty()) {
        std::string line = extractSourceLine(sourceText, snap.location.line);
        if (!line.empty()) {
            oss << "  " << snap.location.line << " | " << line << "\n";
        }
    }
    if (snap.isException) {
        oss << "  Exception: " << snap.exceptionMessage << "\n";
    }
    return oss.str();
}

void Debugger::addWatch(const std::string& expr) {
    std::string trimmed = trimCopy(expr);
    if (trimmed.empty()) return;
    if (std::find(watches_.begin(), watches_.end(), trimmed) == watches_.end()) {
        watches_.push_back(std::move(trimmed));
    }
}

bool Debugger::removeWatch(const std::string& expr) {
    std::string trimmed = trimCopy(expr);
    auto it = std::find(watches_.begin(), watches_.end(), trimmed);
    if (it == watches_.end()) return false;
    watches_.erase(it);
    return true;
}

void Debugger::clearWatches() {
    watches_.clear();
}

std::string Debugger::evaluateWatch(const std::string& expr, const DebugSnapshot& snapshot) {
    std::string trimmed = trimCopy(expr);
    if (trimmed.empty()) return "<empty>";

    std::string found;
    if (lookupVarValue(trimmed, snapshot.locals, snapshot.globals, found)) {
        return found;
    }

    // Support simple comparison expressions over locals/globals (e.g. "x == 5", "i < 10")
    const std::vector<std::string> cmpOps = {"==", "!=", "<=", ">=", "<", ">"};
    for (const auto& op : cmpOps) {
        if (trimmed.find(op) != std::string::npos) {
            return evaluateSimpleCondition(trimmed, snapshot.locals, snapshot.globals) ? "true" : "false";
        }
    }

    // Support simple arithmetic +, -, *, / over two operands
    const std::vector<char> arithOps = {'+', '-', '*', '/'};
    for (char op : arithOps) {
        std::size_t pos = trimmed.find(op, 1);
        if (pos == std::string::npos) continue;
        std::string lhs = trimCopy(trimmed.substr(0, pos));
        std::string rhs = trimCopy(trimmed.substr(pos + 1));
        std::string lVal = lhs;
        std::string rVal = rhs;
        if (lookupVarValue(lhs, snapshot.locals, snapshot.globals, found)) lVal = found;
        if (lookupVarValue(rhs, snapshot.locals, snapshot.globals, found)) rVal = found;
        double ln = 0.0, rn = 0.0;
        if (tryParseNumber(lVal, ln) && tryParseNumber(rVal, rn)) {
            double res = 0.0;
            if (op == '+') res = ln + rn;
            else if (op == '-') res = ln - rn;
            else if (op == '*') res = ln * rn;
            else if (op == '/') {
                if (rn == 0.0) return "<division by zero>";
                res = ln / rn;
            }
            std::ostringstream oss;
            oss << res;
            return oss.str();
        }
    }

    return "<undefined>";
}

namespace {

std::string jsonEscape(const std::string& s) {
    std::ostringstream oss;
    oss << '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': oss << "\\\""; break;
            case '\\': oss << "\\\\"; break;
            case '\b': oss << "\\b"; break;
            case '\f': oss << "\\f"; break;
            case '\n': oss << "\\n"; break;
            case '\r': oss << "\\r"; break;
            case '\t': oss << "\\t"; break;
            default:
                if (c < 0x20) {
                    static const char* hex = "0123456789abcdef";
                    oss << "\\u00" << hex[(c >> 4) & 0xF] << hex[c & 0xF];
                } else {
                    oss << static_cast<char>(c);
                }
                break;
        }
    }
    oss << '"';
    return oss.str();
}

} // namespace

std::string Debugger::snapshotToJson(const DebugSnapshot& snap) const {
    std::ostringstream oss;
    oss << "{";
    oss << "\"event\":\"paused\",";
    oss << "\"stopReason\":" << jsonEscape(snap.stopReason) << ",";
    oss << "\"functionName\":" << jsonEscape(snap.functionName.empty() ? "<script>" : snap.functionName) << ",";
    oss << "\"callDepth\":" << snap.callDepth << ",";
    oss << "\"isException\":" << (snap.isException ? "true" : "false") << ",";
    oss << "\"exceptionMessage\":" << jsonEscape(snap.exceptionMessage) << ",";
    oss << "\"location\":{"
        << "\"file\":" << jsonEscape(snap.location.filename) << ","
        << "\"line\":" << snap.location.line << ","
        << "\"column\":" << snap.location.column
        << "},";

    oss << "\"callStack\":[";
    for (std::size_t i = 0; i < snap.callStack.size(); ++i) {
        if (i > 0) oss << ",";
        const auto& f = snap.callStack[i];
        oss << "{\"function\":" << jsonEscape(f.functionName.empty() ? "<script>" : f.functionName)
            << ",\"file\":" << jsonEscape(f.location.filename)
            << ",\"line\":" << f.location.line
            << ",\"column\":" << f.location.column << "}";
    }
    oss << "],";

    oss << "\"locals\":[";
    for (std::size_t i = 0; i < snap.locals.size(); ++i) {
        if (i > 0) oss << ",";
        oss << "{\"name\":" << jsonEscape(snap.locals[i].first)
            << ",\"value\":" << jsonEscape(snap.locals[i].second) << "}";
    }
    oss << "],";

    oss << "\"globals\":[";
    for (std::size_t i = 0; i < snap.globals.size(); ++i) {
        if (i > 0) oss << ",";
        oss << "{\"name\":" << jsonEscape(snap.globals[i].first)
            << ",\"value\":" << jsonEscape(snap.globals[i].second) << "}";
    }
    oss << "],";

    oss << "\"operandStack\":[";
    for (std::size_t i = 0; i < snap.operandStack.size(); ++i) {
        if (i > 0) oss << ",";
        oss << jsonEscape(snap.operandStack[i]);
    }
    oss << "],";

    oss << "\"generators\":[";
    for (std::size_t i = 0; i < snap.generators.size(); ++i) {
        if (i > 0) oss << ",";
        const auto& g = snap.generators[i];
        oss << "{\"id\":" << g.id
            << ",\"state\":" << jsonEscape(g.state)
            << ",\"ip\":" << g.frameIp
            << ",\"localCount\":" << g.localCount << "}";
    }
    oss << "],";

    oss << "\"tasks\":[";
    for (std::size_t i = 0; i < snap.tasks.size(); ++i) {
        if (i > 0) oss << ",";
        const auto& t = snap.tasks[i];
        oss << "{\"id\":" << t.id
            << ",\"state\":" << jsonEscape(t.state)
            << ",\"waiters\":" << t.waiters
            << ",\"hasError\":" << (t.hasError ? "true" : "false") << "}";
    }
    oss << "],";

    oss << "\"watches\":[";
    for (std::size_t i = 0; i < watches_.size(); ++i) {
        if (i > 0) oss << ",";
        oss << "{\"expr\":" << jsonEscape(watches_[i])
            << ",\"value\":" << jsonEscape(evaluateWatch(watches_[i], snap)) << "}";
    }
    oss << "],";

    oss << "\"breakpoints\":[";
    for (std::size_t i = 0; i < breakpoints_.size(); ++i) {
        if (i > 0) oss << ",";
        const auto& bp = breakpoints_[i];
        oss << "{\"id\":" << bp.id
            << ",\"file\":" << jsonEscape(bp.filename)
            << ",\"line\":" << bp.line
            << ",\"condition\":" << jsonEscape(bp.condition)
            << ",\"enabled\":" << (bp.enabled ? "true" : "false") << "}";
    }
    oss << "]";

    oss << "}";
    return oss.str();
}

void Debugger::attachJsonProtocol(std::istream& in,
                                  std::ostream& out,
                                  std::ostringstream* capturedProgramOut,
                                  std::ostringstream* capturedProgramErr) {
    setPauseCallback([this, &in, &out, capturedProgramOut, capturedProgramErr](const DebugSnapshot& snap) -> DebugAction {
        auto flushCaptured = [&]() {
            if (capturedProgramOut) {
                std::string s = capturedProgramOut->str();
                if (!s.empty()) {
                    capturedProgramOut->str("");
                    capturedProgramOut->clear();
                    out << "{\"event\":\"output\",\"stream\":\"stdout\",\"text\":" << jsonEscape(s) << "}\n";
                }
            }
            if (capturedProgramErr) {
                std::string s = capturedProgramErr->str();
                if (!s.empty()) {
                    capturedProgramErr->str("");
                    capturedProgramErr->clear();
                    out << "{\"event\":\"output\",\"stream\":\"stderr\",\"text\":" << jsonEscape(s) << "}\n";
                }
            }
        };

        flushCaptured();
        out << snapshotToJson(snap) << "\n";
        out.flush();

        std::string line;
        while (std::getline(in, line)) {
            std::string cmd = trimCopy(line);
            if (cmd.empty()) continue;

            std::istringstream iss(cmd);
            std::string verb;
            iss >> verb;

            if (verb == "c" || verb == "continue") {
                return DebugAction::Continue;
            } else if (verb == "s" || verb == "step" || verb == "si") {
                return DebugAction::StepInto;
            } else if (verb == "n" || verb == "next" || verb == "over") {
                return DebugAction::StepOver;
            } else if (verb == "o" || verb == "out" || verb == "finish") {
                return DebugAction::StepOut;
            } else if (verb == "q" || verb == "quit" || verb == "stop") {
                return DebugAction::Stop;
            } else if (verb == "watch") {
                std::string rest;
                std::getline(iss, rest);
                rest = trimCopy(rest);
                addWatch(rest);
                out << snapshotToJson(snap) << "\n";
                out.flush();
            } else if (verb == "unwatch") {
                std::string rest;
                std::getline(iss, rest);
                removeWatch(rest);
                out << snapshotToJson(snap) << "\n";
                out.flush();
            } else if (verb == "eval") {
                std::string rest;
                std::getline(iss, rest);
                rest = trimCopy(rest);
                out << "{\"event\":\"eval\",\"expr\":" << jsonEscape(rest)
                    << ",\"value\":" << jsonEscape(evaluateWatch(rest, snap)) << "}\n";
                out.flush();
            } else if (verb == "b" || verb == "break") {
                std::string arg;
                iss >> arg;
                std::string file;
                std::size_t lineNo = 0;
                std::size_t colon = arg.rfind(':');
                if (colon != std::string::npos) {
                    file = arg.substr(0, colon);
                    lineNo = static_cast<std::size_t>(std::strtoull(arg.substr(colon + 1).c_str(), nullptr, 10));
                } else {
                    lineNo = static_cast<std::size_t>(std::strtoull(arg.c_str(), nullptr, 10));
                }
                std::string cond;
                std::getline(iss, cond);
                cond = trimCopy(cond);
                if (cond.rfind("if ", 0) == 0) cond = trimCopy(cond.substr(3));
                if (lineNo > 0) {
                    addBreakpoint(file, lineNo, cond);
                }
                out << snapshotToJson(snap) << "\n";
                out.flush();
            } else if (verb == "del" || verb == "delete") {
                std::size_t id = 0;
                iss >> id;
                removeBreakpoint(id);
                out << snapshotToJson(snap) << "\n";
                out.flush();
            } else if (verb == "clear") {
                clearBreakpoints();
                out << snapshotToJson(snap) << "\n";
                out.flush();
            } else if (verb == "snapshot") {
                out << snapshotToJson(snap) << "\n";
                out.flush();
            } else {
                out << "{\"event\":\"error\",\"message\":" << jsonEscape("Unknown command: " + verb) << "}\n";
                out.flush();
            }
        }
        return DebugAction::Stop;
    });
}

void Debugger::attachInteractiveCli(std::istream& in, std::ostream& out) {
    setPauseCallback([this, &in, &out](const DebugSnapshot& snap) -> DebugAction {
        std::string src = matchesFile(sourceFilename_, snap.location.filename) ? sourceText_ : "";
        out << formatSnapshot(snap, src);
        out.flush();

        std::string line;
        while (true) {
            out << "(muz-debug) ";
            out.flush();
            if (!std::getline(in, line)) {
                return DebugAction::Continue;
            }
            std::string cmd = trimCopy(line);
            if (cmd.empty()) continue;

            std::istringstream iss(cmd);
            std::string verb;
            iss >> verb;

            if (verb == "c" || verb == "continue") {
                return DebugAction::Continue;
            } else if (verb == "s" || verb == "step" || verb == "si") {
                return DebugAction::StepInto;
            } else if (verb == "n" || verb == "next" || verb == "over") {
                return DebugAction::StepOver;
            } else if (verb == "o" || verb == "out" || verb == "finish") {
                return DebugAction::StepOut;
            } else if (verb == "q" || verb == "quit" || verb == "stop") {
                return DebugAction::Stop;
            } else if (verb == "bt" || verb == "stack" || verb == "where") {
                out << "Call stack (" << snap.callStack.size() << " frame(s)):\n";
                for (std::size_t i = 0; i < snap.callStack.size(); ++i) {
                    const auto& f = snap.callStack[i];
                    out << "  #" << i << " " << (f.functionName.empty() ? "<script>" : f.functionName)
                        << " at " << f.location.filename << ":" << f.location.line << ":" << f.location.column << "\n";
                }
            } else if (verb == "locals" || verb == "l") {
                if (snap.locals.empty()) out << "  (no locals)\n";
                for (const auto& [k, v] : snap.locals) out << "  " << k << " = " << v << "\n";
            } else if (verb == "globals" || verb == "g") {
                if (snap.globals.empty()) out << "  (no globals)\n";
                for (const auto& [k, v] : snap.globals) out << "  " << k << " = " << v << "\n";
            } else if (verb == "watch" || verb == "w") {
                std::string rest;
                std::getline(iss, rest);
                rest = trimCopy(rest);
                if (rest.empty()) {
                    if (watches_.empty()) out << "  (no watches)\n";
                    for (const auto& w : watches_) {
                        out << "  " << w << " = " << evaluateWatch(w, snap) << "\n";
                    }
                } else {
                    addWatch(rest);
                    out << "  " << rest << " = " << evaluateWatch(rest, snap) << "\n";
                }
            } else if (verb == "unwatch") {
                std::string rest;
                std::getline(iss, rest);
                if (removeWatch(rest)) out << "  Removed watch.\n";
                else out << "  Watch not found.\n";
            } else if (verb == "p" || verb == "print" || verb == "eval") {
                std::string rest;
                std::getline(iss, rest);
                out << "  " << evaluateWatch(rest, snap) << "\n";
            } else if (verb == "gens" || verb == "generators") {
                if (snap.generators.empty()) out << "  (no active generators)\n";
                for (const auto& g : snap.generators) {
                    out << "  gen#" << g.id << " state=" << g.state
                        << " ip=" << g.frameIp << " locals=" << g.localCount << "\n";
                }
            } else if (verb == "tasks") {
                if (snap.tasks.empty()) out << "  (no active tasks)\n";
                for (const auto& t : snap.tasks) {
                    out << "  task#" << t.id << " state=" << t.state
                        << " waiters=" << t.waiters << (t.hasError ? " [error]" : "") << "\n";
                }
            } else if (verb == "exc" || verb == "exception") {
                if (snap.isException) out << "  Exception: " << snap.exceptionMessage << "\n";
                else out << "  (no active exception)\n";
            } else if (verb == "b" || verb == "break") {
                std::string arg;
                iss >> arg;
                if (arg.empty()) {
                    for (const auto& bp : breakpoints_) {
                        out << "  #" << bp.id << " "
                            << (bp.filename.empty() ? "*" : bp.filename) << ":" << bp.line
                            << (bp.condition.empty() ? "" : (" if " + bp.condition)) << "\n";
                    }
                } else {
                    std::string file;
                    std::size_t lineNo = 0;
                    std::size_t colon = arg.rfind(':');
                    if (colon != std::string::npos) {
                        file = arg.substr(0, colon);
                        lineNo = static_cast<std::size_t>(std::strtoull(arg.substr(colon + 1).c_str(), nullptr, 10));
                    } else {
                        lineNo = static_cast<std::size_t>(std::strtoull(arg.c_str(), nullptr, 10));
                    }
                    std::string cond;
                    std::getline(iss, cond);
                    cond = trimCopy(cond);
                    if (cond.rfind("if ", 0) == 0) cond = trimCopy(cond.substr(3));
                    if (lineNo == 0) {
                        out << "  Invalid breakpoint line. Use: break [file:]<line> [if <cond>]\n";
                    } else {
                        std::size_t id = addBreakpoint(file, lineNo, cond);
                        out << "  Breakpoint #" << id << " set at "
                            << (file.empty() ? "*" : file) << ":" << lineNo << "\n";
                    }
                }
            } else if (verb == "del" || verb == "delete") {
                std::size_t id = 0;
                iss >> id;
                if (removeBreakpoint(id)) out << "  Deleted breakpoint #" << id << "\n";
                else out << "  Breakpoint #" << id << " not found.\n";
            } else if (verb == "help" || verb == "h") {
                out << "Commands: continue(c), step(s), next(n), out(o), break(b) [file:]line [if cond], "
                    << "delete(del) id, watch(w) expr, unwatch expr, print(p) expr, stack(bt), locals(l), globals(g), "
                    << "generators(gens), tasks, exception(exc), quit(q)\n";
            } else {
                out << "  Unknown debugger command '" << verb << "'. Type 'help'.\n";
            }
        }
    });
}

} // namespace muz
