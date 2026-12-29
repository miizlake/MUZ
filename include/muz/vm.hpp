#pragma once

#include "muz/bytecode.hpp"
#include "muz/common.hpp"
#include "muz/runtime_env.hpp"
#include "muz/value.hpp"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <iostream>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace muz {

class Debugger;
struct DebugSnapshot;

class VirtualMachine {
public:
    static constexpr std::size_t kDefaultMaxCallDepth = 256;
    static constexpr std::size_t kDefaultMaxNativeCallDepth = 64;
    static constexpr std::size_t kDefaultMaxMemoryBytes = 64ULL * 1024ULL * 1024ULL;

    VirtualMachine(DiagnosticEngine& diagnostics,
                   std::ostream& out = std::cout,
                   std::istream& in = std::cin);
    ~VirtualMachine();

    void reset();
    void setMaxSteps(std::size_t maxSteps) noexcept { maxSteps_ = maxSteps; }
    void setMaxCallDepth(std::size_t maxCallDepth) noexcept { maxCallDepth_ = maxCallDepth; }
    std::size_t maxCallDepth() const noexcept { return maxCallDepth_; }

    void setMaxNativeCallDepth(std::size_t maxDepth) noexcept { maxNativeCallDepth_ = maxDepth; }
    std::size_t maxNativeCallDepth() const noexcept { return maxNativeCallDepth_; }

    void setMaxMemoryBytes(std::size_t maxBytes) noexcept { maxMemoryBytes_ = maxBytes; }
    std::size_t maxMemoryBytes() const noexcept { return maxMemoryBytes_; }
    std::size_t currentMemoryBytes() const noexcept { return currentMemoryBytes_; }
    std::size_t peakMemoryBytes() const noexcept { return peakMemoryBytes_; }
    std::size_t trackedArrayCount() const noexcept;
    std::size_t trackedDictCount() const noexcept;
    std::size_t trackedClosureCount() const noexcept;
    std::size_t trackedTupleCount() const noexcept;
    std::size_t trackedStructCount() const noexcept;
    std::size_t trackedGeneratorCount() const noexcept;
    std::size_t trackedTaskCount() const noexcept;
    std::size_t collectGarbage();

    std::size_t callDepth() const noexcept {
        return frames_.size() > 1 ? (frames_.size() - 1) : 0;
    }
    std::size_t stackSize() const noexcept { return stack_.size(); }

    bool execute(const BytecodeProgram& program);
    bool invokeGlobalFunction(const BytecodeProgram& program,
                              const std::string& name,
                              std::vector<Value> args,
                              Value& outResult,
                              std::string& outError);

    const std::vector<Value>& globals() const noexcept { return globals_; }
    const std::vector<StackFrameInfo>& lastStackTrace() const noexcept { return lastStackTrace_; }

    void setPolicy(RuntimePolicy policy) { runtime_.policy = std::move(policy); }
    const RuntimePolicy& policy() const noexcept { return runtime_.policy; }
    RuntimePolicy& mutablePolicy() noexcept { return runtime_.policy; }
    RuntimeState& runtimeState() noexcept { return runtime_; }
    const RuntimeState& runtimeState() const noexcept { return runtime_; }
    bool exitRequested() const noexcept { return runtime_.exitRequested; }
    int exitCode() const noexcept { return runtime_.exitCode; }
    void addFsRoot(std::string root) { runtime_.policy.fsRoots.push_back(std::move(root)); }
    void setAllowChdir(bool allow) noexcept { runtime_.policy.allowChdir = allow; }
    void setAllowEnv(bool allow) noexcept { runtime_.policy.allowEnv = allow; }
    void setMaxFileBytes(std::size_t maxBytes) noexcept { runtime_.policy.maxFileBytes = maxBytes; }
    void setMaxTasks(std::size_t maxTasks) noexcept { runtime_.policy.maxTasks = maxTasks; }
    void setMaxGeneratorDepth(std::size_t maxDepth) noexcept { runtime_.policy.maxGeneratorDepth = maxDepth; }

    void setDebugger(Debugger* debugger) noexcept { debugger_ = debugger; }
    Debugger* debugger() const noexcept { return debugger_; }

private:
    struct CallFrame {
        std::size_t functionIndex = 0;
        std::size_t ip = 0;
        std::size_t lastOpIp = 0;
        std::size_t stackBase = 0;
        ClosurePtr closure;
        std::vector<Value> locals;
        GeneratorPtr activeGenerator;
        TaskPtr activeTask;
    };

    struct TryHandler {
        std::size_t frameIndex = 0;
        std::uint32_t catchIp = 0;
        std::size_t stackSize = 0;
        std::size_t localCloseSlot = 0;
    };

    struct NativeCallState {
        const std::vector<Value>* args = nullptr;
        std::vector<ArrayPtr> tempArrays;
        std::vector<DictPtr> tempDicts;
        std::vector<ClosurePtr> tempClosures;
        std::vector<TuplePtr> tempTuples;
        std::vector<StructPtr> tempStructs;
        std::vector<BoundMethodPtr> tempBoundMethods;
        std::vector<GeneratorPtr> tempGenerators;
        std::vector<TaskPtr> tempTasks;
        std::deque<std::vector<Value>> pinnedLists;
    };

    void runtimeError(const SourceLocation& loc, const std::string& message);
    std::vector<StackFrameInfo> buildStackTrace() const;
    DebugSnapshot buildDebugSnapshot(const BytecodeProgram& program,
                                     const SourceLocation& loc,
                                     const std::string& reason,
                                     bool isException = false,
                                     const std::string& exceptionMsg = "") const;
    bool raiseException(const Value& thrown,
                        const SourceLocation& loc,
                        const std::string& uncaughtMessage);
    bool catchableError(const SourceLocation& loc, const std::string& message);

    SourceLocation currentLocation(const BytecodeProgram& program,
                                   const CallFrame& frame,
                                   std::size_t opIp) const;

    std::string memoryLimitMessage() const;
    std::size_t computeLiveMemoryBytes() const;
    bool ensureMemoryAvailable(std::size_t additionalBytes,
                               const SourceLocation& loc,
                               bool reportToDiagnostics = true);
    ArrayPtr allocateArray(std::size_t reserveCount,
                           const SourceLocation& loc,
                           bool reportToDiagnostics = true);
    TuplePtr allocateTuple(std::size_t reserveCount,
                           const SourceLocation& loc,
                           bool reportToDiagnostics = true);
    DictPtr allocateDict(const SourceLocation& loc,
                         bool reportToDiagnostics = true);
    ClosurePtr allocateClosure(std::size_t functionIndex,
                               std::size_t upvalueCount,
                               const SourceLocation& loc,
                               bool reportToDiagnostics = true);
    StructPtr allocateStruct(StructRuntimeInfoPtr info,
                             std::size_t fieldCount,
                             const SourceLocation& loc,
                             bool reportToDiagnostics = true);
    BoundMethodPtr allocateBoundMethod(Value receiver,
                                       ClosurePtr method,
                                       const SourceLocation& loc,
                                       bool reportToDiagnostics = true);
    GeneratorPtr allocateGenerator(ClosurePtr closure,
                                   std::size_t functionIndex,
                                   std::size_t localCount,
                                   const SourceLocation& loc,
                                   bool reportToDiagnostics = true);
    TaskPtr allocateTask(GeneratorPtr coro,
                         const SourceLocation& loc,
                         bool reportToDiagnostics = true);

    std::size_t liveNonTerminalTaskCount() const noexcept;
    void populateStructRuntimeInfos(const BytecodeProgram& program);
    StructRuntimeInfoPtr findStructRuntimeInfo(std::size_t typeId) const;
    bool valueMatchesTypeDesc(const BytecodeProgram& program,
                              const Value& val,
                              std::size_t typeDescIdx) const;
    bool valueMatchesTypeDescImpl(const BytecodeProgram& program,
                                  const Value& val,
                                  std::size_t typeDescIdx,
                                  int depth) const;
    std::string formatTypeDescName(const BytecodeProgram& program,
                                   std::size_t typeDescIdx) const;

    UpvaluePtr captureUpvalue(std::size_t frameIndex, std::size_t localSlot);
    void closeUpvalues(std::size_t frameIndex, std::size_t fromLocalSlot);
    void closeUpvaluesFromFrame(std::size_t fromFrameIndex);

    void suspendFrameToGenerator(std::size_t frameIndex, const GeneratorPtr& gen);
    // Returns: 1 = yielded value in outVal, 0 = completed with return in outVal, -1 = failed/error
    int stepGenerator(const BytecodeProgram& program,
                      const GeneratorPtr& gen,
                      const SourceLocation& loc,
                      bool hasInjectedResume,
                      const Value& injectedValue,
                      bool injectedIsError,
                      Value& outVal);
    void enqueueTask(const TaskPtr& task);
    void wakeTaskWaiters(const TaskPtr& task);
    void cancelTask(const TaskPtr& task);
    bool pumpTaskSchedulerUntil(const BytecodeProgram& program,
                                const TaskPtr& target,
                                const SourceLocation& loc);

    bool prepareFunctionLocals(const FunctionObject& targetFn,
                               std::vector<Value>& args,
                               std::vector<Value>& outLocals,
                               const SourceLocation& loc,
                               std::string& outErr,
                               bool& outFatal);

    bool runExecutionLoop(const BytecodeProgram& program, std::size_t minFrameCount);
    bool invokeCallableFromNative(const BytecodeProgram& program,
                                  const SourceLocation& loc,
                                  const Value& callee,
                                  std::vector<Value> args,
                                  Value& outResult,
                                  std::string& outErr,
                                  bool& outFatal);
    bool tryInvokeCallableFromNative(const BytecodeProgram& program,
                                     const SourceLocation& loc,
                                     const Value& callee,
                                     std::vector<Value> args,
                                     Value& outResult,
                                     std::string& outErr,
                                     bool& outFatal);

    Value pop();
    const Value& peek(std::size_t distance = 0) const;
    void push(Value val);

    bool execAdd(const Value& a, const Value& b, const SourceLocation& loc, Value& out);
    bool execSub(const Value& a, const Value& b, const SourceLocation& loc, Value& out);
    bool execMul(const Value& a, const Value& b, const SourceLocation& loc, Value& out);
    bool execDiv(const Value& a, const Value& b, const SourceLocation& loc, Value& out);
    bool execMod(const Value& a, const Value& b, const SourceLocation& loc, Value& out);
    bool execCompare(OpCode op, const Value& a, const Value& b, const SourceLocation& loc, Value& out);

    DiagnosticEngine& diagnostics_;
    std::ostream& out_;
    std::istream& in_;

    std::vector<Value> stack_;
    std::vector<Value> globals_;
    std::vector<CallFrame> frames_;
    std::vector<TryHandler> tryHandlers_;
    std::vector<UpvaluePtr> openUpvalues_;
    std::deque<NativeCallState> nativeCallStack_;
    std::deque<TaskPtr> readyTasks_;
    std::unordered_map<std::size_t, StructRuntimeInfoPtr> structInfos_;

    std::vector<std::weak_ptr<ArrayData>> trackedArrays_;
    std::vector<std::weak_ptr<DictData>> trackedDicts_;
    std::vector<std::weak_ptr<ClosureData>> trackedClosures_;
    std::vector<std::weak_ptr<TupleData>> trackedTuples_;
    std::vector<std::weak_ptr<StructData>> trackedStructs_;
    std::vector<std::weak_ptr<BoundMethodData>> trackedBoundMethods_;
    std::vector<std::weak_ptr<GeneratorData>> trackedGenerators_;
    std::vector<std::weak_ptr<TaskData>> trackedTasks_;

    bool halted_ = false;
    bool hadError_ = false;
    bool exceptionUnwound_ = false;
    bool generatorYielded_ = false;
    bool generatorFailed_ = false;
    Value generatorErrorValue_;
    std::string generatorErrorMessage_;
    Value lastReturnValue_;

    std::size_t exceptionBoundaryFrame_ = 0;
    std::size_t activeGeneratorDepth_ = 0;
    bool nativeExceptionCaught_ = false;
    std::size_t nativeExceptionBoundaryFrame_ = std::numeric_limits<std::size_t>::max();
    std::size_t nativeExceptionBoundaryStackSize_ = 0;
    Value nativeExceptionValue_;
    std::string nativeExceptionMessage_;

    std::size_t maxSteps_ = 0;
    std::size_t stepCount_ = 0;
    std::size_t maxCallDepth_ = kDefaultMaxCallDepth;
    std::size_t maxNativeCallDepth_ = kDefaultMaxNativeCallDepth;

    std::size_t maxMemoryBytes_ = kDefaultMaxMemoryBytes;
    std::size_t currentMemoryBytes_ = 0;
    std::size_t peakMemoryBytes_ = 0;
    std::size_t allocationCreditBytes_ = 0;
    std::size_t objectsCreatedSinceGc_ = 0;

    const BytecodeProgram* activeProgram_ = nullptr;
    std::vector<StackFrameInfo> lastStackTrace_;
    RuntimeState runtime_;
    Debugger* debugger_ = nullptr;
};

} // namespace muz
