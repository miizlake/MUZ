#pragma once

#include "muz/runtime_env.hpp"
#include "muz/value.hpp"

#include <cstddef>
#include <deque>
#include <functional>
#include <istream>
#include <limits>
#include <ostream>
#include <string>
#include <vector>

namespace muz {

struct NativeContext {
    std::ostream& out;
    std::istream& in;
    std::string errorMessage;
    bool fatalError = false;
    std::function<ArrayPtr(std::size_t)> allocateArrayFn;
    std::function<DictPtr()> allocateDictFn;
    std::function<bool(std::size_t)> checkMemoryFn;
    std::function<bool(const Value& callee, std::vector<Value> args, Value& outResult)> invokeCallableFn;
    std::function<bool(const Value& callee, std::vector<Value> args, Value& outResult, std::string& outErr, bool& outFatal)> tryInvokeCallableFn;
    std::function<bool(const Value& callee, std::size_t& outMinArgs, std::size_t& outMaxArgs)> callableArityFn;
    std::function<const std::vector<Value>&(std::vector<Value>)> pinValuesFn;
    RuntimeState* runtime = nullptr;
    std::function<void(int)> requestExitFn;
    std::function<int(const GeneratorPtr& gen, Value& outVal, std::string& outErr, bool& outFatal)> stepGeneratorFn;
    std::function<bool(const TaskPtr& task, Value& outVal, std::string& outErr, bool& outFatal)> awaitTaskFn;
    std::function<void(const TaskPtr& task)> cancelTaskFn;
    std::deque<std::vector<Value>> pinnedFallback_;

    void setError(std::string msg, bool fatal = false) {
        errorMessage = std::move(msg);
        fatalError = fatal;
    }
    bool hasError() const noexcept {
        return !errorMessage.empty();
    }
    ArrayPtr makeArray(std::size_t reserveCount = 0) {
        if (allocateArrayFn) {
            return allocateArrayFn(reserveCount);
        }
        auto arr = std::make_shared<ArrayData>();
        arr->reserve(reserveCount);
        return arr;
    }
    DictPtr makeDict() {
        if (allocateDictFn) {
            return allocateDictFn();
        }
        return std::make_shared<DictData>();
    }
    bool checkMemory(std::size_t additionalBytes) {
        if (checkMemoryFn) {
            return checkMemoryFn(additionalBytes);
        }
        return true;
    }
    bool callValue(const Value& callee, std::vector<Value> args, Value& outResult) {
        if (invokeCallableFn) {
            return invokeCallableFn(callee, std::move(args), outResult);
        }
        setError("Callable invocation is not supported in this context.");
        return false;
    }
    bool tryCallValue(const Value& callee,
                      std::vector<Value> args,
                      Value& outResult,
                      std::string& outErr,
                      bool& outFatal) {
        if (tryInvokeCallableFn) {
            return tryInvokeCallableFn(callee, std::move(args), outResult, outErr, outFatal);
        }
        std::string savedErr = std::move(errorMessage);
        bool savedFatal = fatalError;
        errorMessage.clear();
        fatalError = false;
        bool ok = callValue(callee, std::move(args), outResult);
        outErr = std::move(errorMessage);
        outFatal = fatalError;
        errorMessage = std::move(savedErr);
        fatalError = savedFatal;
        return ok;
    }
    bool getCallableArity(const Value& callee, std::size_t& outMinArgs, std::size_t& outMaxArgs) const {
        if (callableArityFn) {
            return callableArityFn(callee, outMinArgs, outMaxArgs);
        }
        return false;
    }
    const std::vector<Value>& pinValues(std::vector<Value> values) {
        if (pinValuesFn) {
            return pinValuesFn(std::move(values));
        }
        pinnedFallback_.push_back(std::move(values));
        return pinnedFallback_.back();
    }
    void requestExit(int code) {
        if (requestExitFn) {
            requestExitFn(code);
        } else if (runtime) {
            runtime->exitRequested = true;
            runtime->exitCode = code;
        }
    }
};

using NativeFn = std::function<Value(const std::vector<Value>& args, NativeContext& ctx)>;

struct BuiltinSpec {
    std::string name;
    std::size_t minArgs = 0;
    std::size_t maxArgs = 0;
    NativeFn fn;
};

struct StdModuleMember {
    std::string name;
    bool isConstant = false;
    Value constantValue;
    std::size_t builtinIndex = 0;
    std::size_t minArgs = 0;
    std::size_t maxArgs = 0;
};

struct StdModuleSpec {
    std::string name; // e.g. "std/fs", "std/json", "std/math"
    std::vector<StdModuleMember> members;
};

class StdLib {
public:
    static constexpr std::size_t kVariadic = std::numeric_limits<std::size_t>::max();

    // Global builtins + module-only native functions (indexed uniformly by LoadBuiltin).
    static const std::vector<BuiltinSpec>& builtins();
    // Number of builtins exposed automatically in global scope (preserves clean global namespace).
    static std::size_t globalBuiltinCount();
    static int findBuiltinIndex(const std::string& name);

    // Virtual built-in standard library modules (e.g. "std/fs", "std/json", ...).
    static const std::vector<StdModuleSpec>& stdModules();
    static const StdModuleSpec* findStdModule(const std::string& name);
};

// Implemented in stdlib_ext.cpp
void appendExtendedStdLib(std::vector<BuiltinSpec>& outBuiltins,
                          std::vector<StdModuleSpec>& outModules,
                          std::size_t globalCount);

} // namespace muz
