#pragma once

#include "muz/common.hpp"
#include "muz/value.hpp"

#include <cstddef>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

namespace muz {

struct Breakpoint {
    std::size_t id = 0;
    std::string filename; // empty matches any file
    std::size_t line = 0;
    std::string condition; // optional simple condition (e.g. "x == 5", "i > 3")
    bool enabled = true;
};

struct DebugGeneratorInfo {
    std::size_t id = 0;
    std::string state;
    std::size_t frameIp = 0;
    std::size_t localCount = 0;
};

struct DebugTaskInfo {
    std::size_t id = 0;
    std::string state;
    std::size_t waiters = 0;
    bool hasError = false;
};

struct DebugSnapshot {
    SourceLocation location;
    std::string functionName;
    std::size_t callDepth = 0;
    std::string stopReason; // "breakpoint", "step", "pause", "exception"
    bool isException = false;
    std::string exceptionMessage;
    std::vector<StackFrameInfo> callStack;
    std::vector<std::pair<std::string, std::string>> locals;
    std::vector<std::pair<std::string, std::string>> globals;
    std::vector<std::string> operandStack;
    std::vector<DebugGeneratorInfo> generators;
    std::vector<DebugTaskInfo> tasks;
};

enum class DebugAction {
    Continue,
    StepInto,
    StepOver,
    StepOut,
    Stop
};

class Debugger {
public:
    using PauseCallback = std::function<DebugAction(const DebugSnapshot&)>;

    Debugger() = default;

    std::size_t addBreakpoint(const std::string& filename,
                              std::size_t line,
                              const std::string& condition = "");
    bool removeBreakpoint(std::size_t id);
    void clearBreakpoints();
    const std::vector<Breakpoint>& breakpoints() const noexcept { return breakpoints_; }

    void requestPause() noexcept { pauseRequested_ = true; }
    void setStopOnException(bool enable) noexcept { stopOnException_ = enable; }
    bool stopOnException() const noexcept { return stopOnException_; }

    void startStepping() noexcept { mode_ = Mode::StepInto; lastStopLine_ = 0; }
    void setAction(DebugAction action, std::size_t currentDepth) noexcept;

    void setPauseCallback(PauseCallback cb) { onPause_ = std::move(cb); }
    void setSourceText(std::string filename, std::string source);

    // Invoked by VirtualMachine before executing an instruction.
    // Returns false to request clean stop.
    bool shouldPauseAt(const SourceLocation& loc,
                       std::size_t callDepth,
                       const std::vector<std::pair<std::string, std::string>>& locals,
                       const std::vector<std::pair<std::string, std::string>>& globals,
                       std::string& outReason);
    bool handlePause(const DebugSnapshot& snapshot);

    // Watches
    void addWatch(const std::string& expr);
    bool removeWatch(const std::string& expr);
    void clearWatches();
    const std::vector<std::string>& watches() const noexcept { return watches_; }
    static std::string evaluateWatch(const std::string& expr, const DebugSnapshot& snapshot);

    // Interactive CLI & JSON protocol command loops bound to std::istream/std::ostream.
    void attachInteractiveCli(std::istream& in, std::ostream& out);
    void attachJsonProtocol(std::istream& in,
                            std::ostream& out,
                            std::ostringstream* capturedProgramOut = nullptr,
                            std::ostringstream* capturedProgramErr = nullptr);

    static bool evaluateSimpleCondition(
        const std::string& expr,
        const std::vector<std::pair<std::string, std::string>>& locals,
        const std::vector<std::pair<std::string, std::string>>& globals);

    static std::string formatSnapshot(const DebugSnapshot& snap, const std::string& sourceText = "");
    std::string snapshotToJson(const DebugSnapshot& snap) const;

private:
    enum class Mode {
        Running,
        StepInto,
        StepOver,
        StepOut
    };

    std::vector<Breakpoint> breakpoints_;
    std::vector<std::string> watches_;
    std::size_t nextBreakpointId_ = 1;
    bool pauseRequested_ = false;
    bool stopOnException_ = false;
    Mode mode_ = Mode::Running;
    std::size_t targetDepth_ = 0;
    std::string lastStopFile_;
    std::size_t lastStopLine_ = 0;
    PauseCallback onPause_;
    std::string sourceFilename_;
    std::string sourceText_;
};

} // namespace muz
