#include "muz/vm.hpp"

#include "muz/debugger.hpp"
#include "muz/stdlib.hpp"
#include "muz/utf8.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <new>
#include <unordered_set>

namespace muz {

namespace {

bool checkedAdd(std::int64_t a, std::int64_t b, std::int64_t& out) noexcept {
    constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
    constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();
    if ((b > 0 && a > kMax - b) || (b < 0 && a < kMin - b)) {
        return false;
    }
    out = a + b;
    return true;
}

bool checkedSub(std::int64_t a, std::int64_t b, std::int64_t& out) noexcept {
    constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
    constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();
    if ((b < 0 && a > kMax + b) || (b > 0 && a < kMin + b)) {
        return false;
    }
    out = a - b;
    return true;
}

bool checkedMul(std::int64_t a, std::int64_t b, std::int64_t& out) noexcept {
    constexpr std::int64_t kMax = std::numeric_limits<std::int64_t>::max();
    constexpr std::int64_t kMin = std::numeric_limits<std::int64_t>::min();
    if (a == 0 || b == 0) {
        out = 0;
        return true;
    }
    if ((a == -1 && b == kMin) || (b == -1 && a == kMin)) {
        return false;
    }
    if (a > 0) {
        if ((b > 0 && a > kMax / b) || (b < 0 && b < kMin / a)) {
            return false;
        }
    } else {
        if ((b > 0 && a < kMin / b) || (b < 0 && a < kMax / b)) {
            return false;
        }
    }
    out = a * b;
    return true;
}

std::size_t satAdd(std::size_t a, std::size_t b) noexcept {
    constexpr std::size_t kMax = std::numeric_limits<std::size_t>::max();
    return (b > kMax - a) ? kMax : (a + b);
}

std::size_t satMul(std::size_t a, std::size_t b) noexcept {
    constexpr std::size_t kMax = std::numeric_limits<std::size_t>::max();
    if (a == 0 || b == 0) {
        return 0;
    }
    return (a > kMax / b) ? kMax : (a * b);
}

std::size_t valueListMemoryBytes(const std::vector<Value>& vec) noexcept {
    std::size_t total = satMul(vec.size(), sizeof(Value));
    for (const auto& v : vec) {
        if (v.isString()) {
            total = satAdd(total, v.asString().size());
        }
    }
    return total;
}

template <typename T>
std::size_t countLiveWeak(const std::vector<std::weak_ptr<T>>& list) noexcept {
    std::size_t live = 0;
    for (const auto& weak : list) {
        if (!weak.expired()) {
            ++live;
        }
    }
    return live;
}

} // namespace

VirtualMachine::VirtualMachine(DiagnosticEngine& diagnostics,
                               std::ostream& out,
                               std::istream& in)
    : diagnostics_(diagnostics), out_(out), in_(in) {}

VirtualMachine::~VirtualMachine() {
    reset();
}

void VirtualMachine::reset() {
    stack_.clear();
    globals_.clear();
    frames_.clear();
    tryHandlers_.clear();
    openUpvalues_.clear();
    nativeCallStack_.clear();
    readyTasks_.clear();
    structInfos_.clear();
    lastReturnValue_ = Value::makeNull();
    generatorErrorValue_ = Value::makeNull();
    generatorErrorMessage_.clear();

    collectGarbage();
    trackedArrays_.clear();
    trackedDicts_.clear();
    trackedClosures_.clear();
    trackedTuples_.clear();
    trackedStructs_.clear();
    trackedBoundMethods_.clear();
    trackedGenerators_.clear();
    trackedTasks_.clear();

    halted_ = false;
    hadError_ = false;
    exceptionUnwound_ = false;
    generatorYielded_ = false;
    generatorFailed_ = false;
    exceptionBoundaryFrame_ = 0;
    activeGeneratorDepth_ = 0;
    nativeExceptionCaught_ = false;
    nativeExceptionBoundaryFrame_ = std::numeric_limits<std::size_t>::max();
    nativeExceptionBoundaryStackSize_ = 0;
    nativeExceptionValue_ = Value::makeNull();
    nativeExceptionMessage_.clear();
    stepCount_ = 0;
    currentMemoryBytes_ = 0;
    peakMemoryBytes_ = 0;
    allocationCreditBytes_ = 0;
    objectsCreatedSinceGc_ = 0;
    activeProgram_ = nullptr;
    lastStackTrace_.clear();
    runtime_.resetExecutionFlags();
}

std::size_t VirtualMachine::trackedArrayCount() const noexcept {
    return countLiveWeak(trackedArrays_);
}

std::size_t VirtualMachine::trackedDictCount() const noexcept {
    return countLiveWeak(trackedDicts_);
}

std::size_t VirtualMachine::trackedClosureCount() const noexcept {
    return countLiveWeak(trackedClosures_);
}

std::size_t VirtualMachine::trackedTupleCount() const noexcept {
    return countLiveWeak(trackedTuples_);
}

std::size_t VirtualMachine::trackedStructCount() const noexcept {
    return countLiveWeak(trackedStructs_);
}

std::size_t VirtualMachine::trackedGeneratorCount() const noexcept {
    return countLiveWeak(trackedGenerators_);
}

std::size_t VirtualMachine::trackedTaskCount() const noexcept {
    return countLiveWeak(trackedTasks_);
}

std::string VirtualMachine::memoryLimitMessage() const {
    return "Memory allocation limit exceeded (limit: " + std::to_string(maxMemoryBytes_) + " bytes).";
}

std::size_t VirtualMachine::computeLiveMemoryBytes() const {
    std::size_t total = 0;

    auto addValueString = [&total](const Value& v) {
        if (v.isString()) {
            total = satAdd(total, v.asString().size());
        }
    };

    auto addContainerValues = [&total, &addValueString](const std::vector<Value>& vec) {
        total = satAdd(total, satMul(vec.size(), sizeof(Value)));
        for (const auto& v : vec) {
            addValueString(v);
        }
    };

    addContainerValues(stack_);
    addContainerValues(globals_);
    total = satAdd(total, satMul(tryHandlers_.size(), sizeof(TryHandler)));
    total = satAdd(total, satMul(frames_.size(), sizeof(CallFrame)));
    for (const auto& frame : frames_) {
        addContainerValues(frame.locals);
    }
    for (const auto& ncall : nativeCallStack_) {
        if (ncall.args) {
            addContainerValues(*ncall.args);
        }
        for (const auto& list : ncall.pinnedLists) {
            addContainerValues(list);
        }
    }
    addValueString(lastReturnValue_);
    addValueString(generatorErrorValue_);
    addValueString(nativeExceptionValue_);

    for (const auto& weak : trackedArrays_) {
        if (auto arr = weak.lock()) {
            total = satAdd(total, sizeof(ArrayData));
            total = satAdd(total, satMul(arr->capacity(), sizeof(Value)));
            for (const auto& elem : *arr) {
                addValueString(elem);
            }
        }
    }

    for (const auto& weak : trackedTuples_) {
        if (auto tup = weak.lock()) {
            total = satAdd(total, sizeof(TupleData));
            total = satAdd(total, satMul(tup->capacity(), sizeof(Value)));
            for (const auto& elem : *tup) {
                addValueString(elem);
            }
        }
    }

    for (const auto& weak : trackedStructs_) {
        if (auto st = weak.lock()) {
            total = satAdd(total, sizeof(StructData));
            total = satAdd(total, satMul(st->fields.capacity(), sizeof(Value)));
            for (const auto& fv : st->fields) {
                addValueString(fv);
            }
        }
    }

    for (const auto& weak : trackedBoundMethods_) {
        if (auto bm = weak.lock()) {
            total = satAdd(total, sizeof(BoundMethodData));
            addValueString(bm->receiver);
        }
    }

    for (const auto& weak : trackedDicts_) {
        if (auto dict = weak.lock()) {
            total = satAdd(total, sizeof(DictData));
            total = satAdd(total, satMul(dict->entries.capacity(), sizeof(std::pair<Value, Value>)));
            total = satAdd(total, satMul(dict->index.size(), sizeof(DictKey) + sizeof(std::size_t) + sizeof(void*)));
            total = satAdd(total, satMul(dict->index.bucket_count(), sizeof(void*)));
            for (const auto& [k, v] : dict->entries) {
                addValueString(k);
                addValueString(v);
            }
            for (const auto& [dk, _] : dict->index) {
                if (dk.kind == DictKey::Kind::String) {
                    total = satAdd(total, dk.strVal.size());
                }
            }
        }
    }

    std::unordered_set<const UpvalueData*> countedUpvalues;
    auto countUpvalue = [&](const UpvaluePtr& uv) {
        if (uv && countedUpvalues.insert(uv.get()).second) {
            total = satAdd(total, sizeof(UpvalueData));
            if (!uv->isOpen) {
                addValueString(uv->closed);
            }
        }
    };

    for (const auto& weak : trackedClosures_) {
        if (auto closure = weak.lock()) {
            total = satAdd(total, sizeof(ClosureData));
            total = satAdd(total, satMul(closure->upvalues.capacity(), sizeof(UpvaluePtr)));
            for (const auto& uv : closure->upvalues) {
                countUpvalue(uv);
            }
        }
    }
    for (const auto& uv : openUpvalues_) {
        countUpvalue(uv);
    }

    for (const auto& weak : trackedGenerators_) {
        if (auto gen = weak.lock()) {
            total = satAdd(total, sizeof(GeneratorData));
            addContainerValues(gen->locals);
            addContainerValues(gen->stack);
            total = satAdd(total, satMul(gen->tryHandlers.size(), sizeof(SavedTryHandler)));
            addValueString(gen->errorValue);
            total = satAdd(total, gen->errorMessage.size());
            for (const auto& uv : gen->openUpvalues) {
                countUpvalue(uv);
            }
        }
    }

    for (const auto& weak : trackedTasks_) {
        if (auto task = weak.lock()) {
            total = satAdd(total, sizeof(TaskData));
            addValueString(task->result);
            addValueString(task->errorValue);
            total = satAdd(total, task->errorMessage.size());
            total = satAdd(total, satMul(task->waiters.capacity(), sizeof(TaskPtr)));
        }
    }

    return total;
}

std::size_t VirtualMachine::collectGarbage() {
    std::unordered_set<const ArrayData*> markedArrays;
    std::unordered_set<const TupleData*> markedTuples;
    std::unordered_set<const DictData*> markedDicts;
    std::unordered_set<const ClosureData*> markedClosures;
    std::unordered_set<const StructData*> markedStructs;
    std::unordered_set<const BoundMethodData*> markedBoundMethods;
    std::unordered_set<const GeneratorData*> markedGenerators;
    std::unordered_set<const TaskData*> markedTasks;
    std::unordered_set<const UpvalueData*> markedUpvalues;

    std::vector<const ArrayData*> arrayQueue;
    std::vector<const TupleData*> tupleQueue;
    std::vector<const DictData*> dictQueue;
    std::vector<const ClosureData*> closureQueue;
    std::vector<const StructData*> structQueue;
    std::vector<const BoundMethodData*> bmQueue;
    std::vector<const GeneratorData*> genQueue;
    std::vector<const TaskData*> taskQueue;

    auto markArray = [&](const ArrayData* ptr) {
        if (ptr && markedArrays.insert(ptr).second) arrayQueue.push_back(ptr);
    };
    auto markTuple = [&](const TupleData* ptr) {
        if (ptr && markedTuples.insert(ptr).second) tupleQueue.push_back(ptr);
    };
    auto markDict = [&](const DictData* ptr) {
        if (ptr && markedDicts.insert(ptr).second) dictQueue.push_back(ptr);
    };
    auto markClosure = [&](const ClosureData* ptr) {
        if (ptr && markedClosures.insert(ptr).second) closureQueue.push_back(ptr);
    };
    auto markStruct = [&](const StructData* ptr) {
        if (ptr && markedStructs.insert(ptr).second) structQueue.push_back(ptr);
    };
    auto markBM = [&](const BoundMethodData* ptr) {
        if (ptr && markedBoundMethods.insert(ptr).second) bmQueue.push_back(ptr);
    };
    auto markGen = [&](const GeneratorData* ptr) {
        if (ptr && markedGenerators.insert(ptr).second) genQueue.push_back(ptr);
    };
    auto markTask = [&](const TaskData* ptr) {
        if (ptr && markedTasks.insert(ptr).second) taskQueue.push_back(ptr);
    };

    auto markValue = [&](const Value& v) {
        if (v.isArray() && v.asArray()) {
            markArray(v.asArray().get());
        } else if (v.isTuple() && v.asTuple()) {
            markTuple(v.asTuple().get());
        } else if (v.isDict() && v.asDict()) {
            markDict(v.asDict().get());
        } else if (v.isFunction() && v.asClosure()) {
            markClosure(v.asClosure().get());
        } else if (v.isStruct() && v.asStruct()) {
            markStruct(v.asStruct().get());
        } else if (v.isBoundMethod() && v.asBoundMethod()) {
            markBM(v.asBoundMethod().get());
        } else if (v.isGenerator() && v.asGenerator()) {
            markGen(v.asGenerator().get());
        } else if (v.isTask() && v.asTask()) {
            markTask(v.asTask().get());
        }
    };

    for (const auto& v : stack_) markValue(v);
    for (const auto& v : globals_) markValue(v);
    for (const auto& frame : frames_) {
        if (frame.closure) markClosure(frame.closure.get());
        if (frame.activeGenerator) markGen(frame.activeGenerator.get());
        if (frame.activeTask) markTask(frame.activeTask.get());
        for (const auto& v : frame.locals) markValue(v);
    }
    for (const auto& uv : openUpvalues_) {
        if (uv) {
            markedUpvalues.insert(uv.get());
            if (!uv->isOpen) markValue(uv->closed);
        }
    }
    for (const auto& task : readyTasks_) {
        if (task) markTask(task.get());
    }
    for (const auto& ncall : nativeCallStack_) {
        if (ncall.args) {
            for (const auto& v : *ncall.args) markValue(v);
        }
        for (const auto& list : ncall.pinnedLists) {
            for (const auto& v : list) markValue(v);
        }
        for (const auto& arr : ncall.tempArrays) markArray(arr.get());
        for (const auto& dict : ncall.tempDicts) markDict(dict.get());
        for (const auto& closure : ncall.tempClosures) markClosure(closure.get());
        for (const auto& tup : ncall.tempTuples) markTuple(tup.get());
        for (const auto& st : ncall.tempStructs) markStruct(st.get());
        for (const auto& bm : ncall.tempBoundMethods) markBM(bm.get());
        for (const auto& gen : ncall.tempGenerators) markGen(gen.get());
        for (const auto& task : ncall.tempTasks) markTask(task.get());
    }
    markValue(lastReturnValue_);
    markValue(generatorErrorValue_);

    while (!arrayQueue.empty() || !tupleQueue.empty() || !dictQueue.empty() ||
           !closureQueue.empty() || !structQueue.empty() || !bmQueue.empty() ||
           !genQueue.empty() || !taskQueue.empty()) {
        while (!arrayQueue.empty()) {
            const ArrayData* arr = arrayQueue.back();
            arrayQueue.pop_back();
            for (const auto& elem : *arr) markValue(elem);
        }
        while (!tupleQueue.empty()) {
            const TupleData* tup = tupleQueue.back();
            tupleQueue.pop_back();
            for (const auto& elem : *tup) markValue(elem);
        }
        while (!dictQueue.empty()) {
            const DictData* dict = dictQueue.back();
            dictQueue.pop_back();
            for (const auto& [k, v] : dict->entries) {
                markValue(k);
                markValue(v);
            }
        }
        while (!closureQueue.empty()) {
            const ClosureData* closure = closureQueue.back();
            closureQueue.pop_back();
            for (const auto& uv : closure->upvalues) {
                if (uv && markedUpvalues.insert(uv.get()).second && !uv->isOpen) {
                    markValue(uv->closed);
                }
            }
        }
        while (!structQueue.empty()) {
            const StructData* st = structQueue.back();
            structQueue.pop_back();
            for (const auto& fv : st->fields) markValue(fv);
        }
        while (!bmQueue.empty()) {
            const BoundMethodData* bm = bmQueue.back();
            bmQueue.pop_back();
            markValue(bm->receiver);
            if (bm->method) markClosure(bm->method.get());
        }
        while (!genQueue.empty()) {
            const GeneratorData* gen = genQueue.back();
            genQueue.pop_back();
            if (gen->closure) markClosure(gen->closure.get());
            for (const auto& lv : gen->locals) markValue(lv);
            for (const auto& sv : gen->stack) markValue(sv);
            markValue(gen->errorValue);
            for (const auto& uv : gen->openUpvalues) {
                if (uv && markedUpvalues.insert(uv.get()).second && !uv->isOpen) {
                    markValue(uv->closed);
                }
            }
        }
        while (!taskQueue.empty()) {
            const TaskData* task = taskQueue.back();
            taskQueue.pop_back();
            if (task->coro) markGen(task->coro.get());
            markValue(task->result);
            markValue(task->errorValue);
            if (task->waitingOn) markTask(task->waitingOn.get());
            for (const auto& w : task->waiters) {
                if (w) markTask(w.get());
            }
        }
    }

    auto sweep = [&](auto& tracked, const auto& marked, auto& dead) {
        using WeakT = typename std::decay_t<decltype(tracked)>::value_type;
        std::vector<WeakT> survivors;
        survivors.reserve(tracked.size());
        for (auto& weak : tracked) {
            if (auto ptr = weak.lock()) {
                if (marked.find(ptr.get()) != marked.end()) {
                    survivors.push_back(weak);
                } else {
                    dead.push_back(std::move(ptr));
                }
            }
        }
        tracked = std::move(survivors);
    };

    std::vector<ArrayPtr> deadArrays;
    std::vector<TuplePtr> deadTuples;
    std::vector<DictPtr> deadDicts;
    std::vector<ClosurePtr> deadClosures;
    std::vector<StructPtr> deadStructs;
    std::vector<BoundMethodPtr> deadBMs;
    std::vector<GeneratorPtr> deadGens;
    std::vector<TaskPtr> deadTasks;

    sweep(trackedArrays_, markedArrays, deadArrays);
    sweep(trackedTuples_, markedTuples, deadTuples);
    sweep(trackedDicts_, markedDicts, deadDicts);
    sweep(trackedClosures_, markedClosures, deadClosures);
    sweep(trackedStructs_, markedStructs, deadStructs);
    sweep(trackedBoundMethods_, markedBoundMethods, deadBMs);
    sweep(trackedGenerators_, markedGenerators, deadGens);
    sweep(trackedTasks_, markedTasks, deadTasks);

    std::size_t reclaimed = deadArrays.size() + deadTuples.size() + deadDicts.size() +
                            deadClosures.size() + deadStructs.size() + deadBMs.size() +
                            deadGens.size() + deadTasks.size();

    auto enqueueUnmarkedValue = [&](Value& v) {
        if (v.isArray() && v.asArray()) {
            if (markedArrays.find(v.asArray().get()) == markedArrays.end()) deadArrays.push_back(v.asArray());
            v = Value::makeNull();
        } else if (v.isTuple() && v.asTuple()) {
            if (markedTuples.find(v.asTuple().get()) == markedTuples.end()) deadTuples.push_back(v.asTuple());
            v = Value::makeNull();
        } else if (v.isDict() && v.asDict()) {
            if (markedDicts.find(v.asDict().get()) == markedDicts.end()) deadDicts.push_back(v.asDict());
            v = Value::makeNull();
        } else if (v.isFunction() && v.asClosure()) {
            if (markedClosures.find(v.asClosure().get()) == markedClosures.end()) deadClosures.push_back(v.asClosure());
            v = Value::makeNull();
        } else if (v.isStruct() && v.asStruct()) {
            if (markedStructs.find(v.asStruct().get()) == markedStructs.end()) deadStructs.push_back(v.asStruct());
            v = Value::makeNull();
        } else if (v.isBoundMethod() && v.asBoundMethod()) {
            if (markedBoundMethods.find(v.asBoundMethod().get()) == markedBoundMethods.end()) deadBMs.push_back(v.asBoundMethod());
            v = Value::makeNull();
        } else if (v.isGenerator() && v.asGenerator()) {
            if (markedGenerators.find(v.asGenerator().get()) == markedGenerators.end()) deadGens.push_back(v.asGenerator());
            v = Value::makeNull();
        } else if (v.isTask() && v.asTask()) {
            if (markedTasks.find(v.asTask().get()) == markedTasks.end()) deadTasks.push_back(v.asTask());
            v = Value::makeNull();
        }
    };

    while (!deadArrays.empty() || !deadTuples.empty() || !deadDicts.empty() ||
           !deadClosures.empty() || !deadStructs.empty() || !deadBMs.empty() ||
           !deadGens.empty() || !deadTasks.empty()) {
        while (!deadArrays.empty()) {
            ArrayPtr arr = std::move(deadArrays.back());
            deadArrays.pop_back();
            ArrayData elements;
            elements.swap(*arr);
            for (auto& elem : elements) enqueueUnmarkedValue(elem);
        }
        while (!deadTuples.empty()) {
            TuplePtr tup = std::move(deadTuples.back());
            deadTuples.pop_back();
            TupleData elements;
            elements.swap(*tup);
            for (auto& elem : elements) enqueueUnmarkedValue(elem);
        }
        while (!deadDicts.empty()) {
            DictPtr dict = std::move(deadDicts.back());
            deadDicts.pop_back();
            std::vector<std::pair<Value, Value>> entries;
            entries.swap(dict->entries);
            dict->index.clear();
            for (auto& [k, v] : entries) {
                enqueueUnmarkedValue(k);
                enqueueUnmarkedValue(v);
            }
        }
        while (!deadClosures.empty()) {
            ClosurePtr closure = std::move(deadClosures.back());
            deadClosures.pop_back();
            std::vector<UpvaluePtr> uvs;
            uvs.swap(closure->upvalues);
            for (auto& uv : uvs) {
                if (uv && markedUpvalues.find(uv.get()) == markedUpvalues.end()) {
                    enqueueUnmarkedValue(uv->closed);
                }
            }
        }
        while (!deadStructs.empty()) {
            StructPtr st = std::move(deadStructs.back());
            deadStructs.pop_back();
            std::vector<Value> fields;
            fields.swap(st->fields);
            for (auto& fv : fields) enqueueUnmarkedValue(fv);
        }
        while (!deadBMs.empty()) {
            BoundMethodPtr bm = std::move(deadBMs.back());
            deadBMs.pop_back();
            enqueueUnmarkedValue(bm->receiver);
            if (bm->method && markedClosures.find(bm->method.get()) == markedClosures.end()) {
                deadClosures.push_back(bm->method);
            }
            bm->method.reset();
        }
        while (!deadGens.empty()) {
            GeneratorPtr gen = std::move(deadGens.back());
            deadGens.pop_back();
            if (gen->closure && markedClosures.find(gen->closure.get()) == markedClosures.end()) {
                deadClosures.push_back(gen->closure);
            }
            gen->closure.reset();
            std::vector<Value> locals;
            locals.swap(gen->locals);
            for (auto& lv : locals) enqueueUnmarkedValue(lv);
            std::vector<Value> st;
            st.swap(gen->stack);
            for (auto& sv : st) enqueueUnmarkedValue(sv);
            enqueueUnmarkedValue(gen->errorValue);
            std::vector<UpvaluePtr> uvs;
            uvs.swap(gen->openUpvalues);
            for (auto& uv : uvs) {
                if (uv && markedUpvalues.find(uv.get()) == markedUpvalues.end()) {
                    enqueueUnmarkedValue(uv->closed);
                }
            }
        }
        while (!deadTasks.empty()) {
            TaskPtr task = std::move(deadTasks.back());
            deadTasks.pop_back();
            if (task->coro && markedGenerators.find(task->coro.get()) == markedGenerators.end()) {
                deadGens.push_back(task->coro);
            }
            task->coro.reset();
            enqueueUnmarkedValue(task->result);
            enqueueUnmarkedValue(task->errorValue);
            if (task->waitingOn && markedTasks.find(task->waitingOn.get()) == markedTasks.end()) {
                deadTasks.push_back(task->waitingOn);
            }
            task->waitingOn.reset();
            std::vector<TaskPtr> ws;
            ws.swap(task->waiters);
            for (auto& w : ws) {
                if (w && markedTasks.find(w.get()) == markedTasks.end()) {
                    deadTasks.push_back(w);
                }
            }
        }
    }

    allocationCreditBytes_ = 0;
    objectsCreatedSinceGc_ = 0;
    currentMemoryBytes_ = computeLiveMemoryBytes();
    if (currentMemoryBytes_ > peakMemoryBytes_) {
        peakMemoryBytes_ = currentMemoryBytes_;
    }
    return reclaimed;
}

bool VirtualMachine::ensureMemoryAvailable(std::size_t additionalBytes,
                                           const SourceLocation& loc,
                                           bool reportToDiagnostics) {
    constexpr std::size_t kGcCreditThresholdBytes = 1024ULL * 1024ULL;
    constexpr std::size_t kGcObjectThreshold = 4096;

    bool gcDue = (allocationCreditBytes_ >= kGcCreditThresholdBytes) ||
                 (objectsCreatedSinceGc_ >= kGcObjectThreshold);

    if (maxMemoryBytes_ == 0) {
        if (gcDue) collectGarbage();
        return true;
    }

    if (additionalBytes > maxMemoryBytes_) {
        if (reportToDiagnostics) runtimeError(loc, memoryLimitMessage());
        return false;
    }

    if (!gcDue &&
        currentMemoryBytes_ <= maxMemoryBytes_ &&
        allocationCreditBytes_ <= maxMemoryBytes_ - currentMemoryBytes_) {
        std::size_t approxNeeded = currentMemoryBytes_ + allocationCreditBytes_;
        if (additionalBytes <= maxMemoryBytes_ - approxNeeded && additionalBytes <= 4096) {
            return true;
        }
    }

    currentMemoryBytes_ = computeLiveMemoryBytes();
    allocationCreditBytes_ = 0;
    if (currentMemoryBytes_ > peakMemoryBytes_) {
        peakMemoryBytes_ = currentMemoryBytes_;
    }

    if (gcDue || currentMemoryBytes_ > maxMemoryBytes_ || additionalBytes > maxMemoryBytes_ - currentMemoryBytes_) {
        collectGarbage();
    }

    if (currentMemoryBytes_ > maxMemoryBytes_ || additionalBytes > maxMemoryBytes_ - currentMemoryBytes_) {
        if (reportToDiagnostics) runtimeError(loc, memoryLimitMessage());
        return false;
    }

    if (currentMemoryBytes_ + additionalBytes > peakMemoryBytes_) {
        peakMemoryBytes_ = currentMemoryBytes_ + additionalBytes;
    }
    return true;
}

ArrayPtr VirtualMachine::allocateArray(std::size_t reserveCount,
                                       const SourceLocation& loc,
                                       bool reportToDiagnostics) {
    if (reserveCount > (std::numeric_limits<std::size_t>::max() - sizeof(ArrayData)) / sizeof(Value)) {
        if (reportToDiagnostics) runtimeError(loc, memoryLimitMessage());
        return nullptr;
    }
    std::size_t needed = sizeof(ArrayData) + reserveCount * sizeof(Value);
    if (!ensureMemoryAvailable(needed, loc, reportToDiagnostics)) return nullptr;

    try {
        auto arr = std::make_shared<ArrayData>();
        if (reserveCount > 0) arr->reserve(reserveCount);
        trackedArrays_.push_back(arr);
        if (!nativeCallStack_.empty()) nativeCallStack_.back().tempArrays.push_back(arr);
        allocationCreditBytes_ = satAdd(allocationCreditBytes_, needed);
        ++objectsCreatedSinceGc_;
        return arr;
    } catch (const std::bad_alloc&) {
        if (reportToDiagnostics) runtimeError(loc, "Out of memory (allocation failed).");
        return nullptr;
    }
}

TuplePtr VirtualMachine::allocateTuple(std::size_t reserveCount,
                                       const SourceLocation& loc,
                                       bool reportToDiagnostics) {
    if (reserveCount > (std::numeric_limits<std::size_t>::max() - sizeof(TupleData)) / sizeof(Value)) {
        if (reportToDiagnostics) runtimeError(loc, memoryLimitMessage());
        return nullptr;
    }
    std::size_t needed = sizeof(TupleData) + reserveCount * sizeof(Value);
    if (!ensureMemoryAvailable(needed, loc, reportToDiagnostics)) return nullptr;

    try {
        auto tup = std::make_shared<TupleData>();
        if (reserveCount > 0) tup->reserve(reserveCount);
        trackedTuples_.push_back(tup);
        if (!nativeCallStack_.empty()) nativeCallStack_.back().tempTuples.push_back(tup);
        allocationCreditBytes_ = satAdd(allocationCreditBytes_, needed);
        ++objectsCreatedSinceGc_;
        return tup;
    } catch (const std::bad_alloc&) {
        if (reportToDiagnostics) runtimeError(loc, "Out of memory (allocation failed).");
        return nullptr;
    }
}

DictPtr VirtualMachine::allocateDict(const SourceLocation& loc,
                                     bool reportToDiagnostics) {
    std::size_t needed = sizeof(DictData);
    if (!ensureMemoryAvailable(needed, loc, reportToDiagnostics)) return nullptr;

    try {
        auto dict = std::make_shared<DictData>();
        trackedDicts_.push_back(dict);
        if (!nativeCallStack_.empty()) nativeCallStack_.back().tempDicts.push_back(dict);
        allocationCreditBytes_ = satAdd(allocationCreditBytes_, needed);
        ++objectsCreatedSinceGc_;
        return dict;
    } catch (const std::bad_alloc&) {
        if (reportToDiagnostics) runtimeError(loc, "Out of memory (allocation failed).");
        return nullptr;
    }
}

ClosurePtr VirtualMachine::allocateClosure(std::size_t functionIndex,
                                           std::size_t upvalueCount,
                                           const SourceLocation& loc,
                                           bool reportToDiagnostics) {
    std::size_t needed = satAdd(sizeof(ClosureData),
                                satMul(upvalueCount, satAdd(sizeof(UpvaluePtr), sizeof(UpvalueData))));
    if (!ensureMemoryAvailable(needed, loc, reportToDiagnostics)) return nullptr;

    try {
        auto closure = std::make_shared<ClosureData>();
        closure->functionIndex = functionIndex;
        closure->upvalues.reserve(upvalueCount);
        trackedClosures_.push_back(closure);
        if (!nativeCallStack_.empty()) nativeCallStack_.back().tempClosures.push_back(closure);
        allocationCreditBytes_ = satAdd(allocationCreditBytes_, needed);
        ++objectsCreatedSinceGc_;
        return closure;
    } catch (const std::bad_alloc&) {
        if (reportToDiagnostics) runtimeError(loc, "Out of memory (allocation failed).");
        return nullptr;
    }
}

StructPtr VirtualMachine::allocateStruct(StructRuntimeInfoPtr info,
                                         std::size_t fieldCount,
                                         const SourceLocation& loc,
                                         bool reportToDiagnostics) {
    std::size_t needed = satAdd(sizeof(StructData), satMul(fieldCount, sizeof(Value)));
    if (!ensureMemoryAvailable(needed, loc, reportToDiagnostics)) return nullptr;

    try {
        auto st = std::make_shared<StructData>();
        st->info = std::move(info);
        st->fields.resize(fieldCount, Value::makeNull());
        trackedStructs_.push_back(st);
        if (!nativeCallStack_.empty()) nativeCallStack_.back().tempStructs.push_back(st);
        allocationCreditBytes_ = satAdd(allocationCreditBytes_, needed);
        ++objectsCreatedSinceGc_;
        return st;
    } catch (const std::bad_alloc&) {
        if (reportToDiagnostics) runtimeError(loc, "Out of memory (allocation failed).");
        return nullptr;
    }
}

BoundMethodPtr VirtualMachine::allocateBoundMethod(Value receiver,
                                                   ClosurePtr method,
                                                   const SourceLocation& loc,
                                                   bool reportToDiagnostics) {
    std::size_t needed = sizeof(BoundMethodData);
    if (!ensureMemoryAvailable(needed, loc, reportToDiagnostics)) return nullptr;

    try {
        auto bm = std::make_shared<BoundMethodData>();
        bm->receiver = std::move(receiver);
        bm->method = std::move(method);
        trackedBoundMethods_.push_back(bm);
        if (!nativeCallStack_.empty()) nativeCallStack_.back().tempBoundMethods.push_back(bm);
        allocationCreditBytes_ = satAdd(allocationCreditBytes_, needed);
        ++objectsCreatedSinceGc_;
        return bm;
    } catch (const std::bad_alloc&) {
        if (reportToDiagnostics) runtimeError(loc, "Out of memory (allocation failed).");
        return nullptr;
    }
}

GeneratorPtr VirtualMachine::allocateGenerator(ClosurePtr closure,
                                               std::size_t functionIndex,
                                               std::size_t localCount,
                                               const SourceLocation& loc,
                                               bool reportToDiagnostics) {
    std::size_t needed = satAdd(sizeof(GeneratorData), satMul(localCount, sizeof(Value)));
    if (!ensureMemoryAvailable(needed, loc, reportToDiagnostics)) return nullptr;

    try {
        auto gen = std::make_shared<GeneratorData>();
        gen->state = GeneratorState::Created;
        gen->closure = std::move(closure);
        gen->functionIndex = functionIndex;
        gen->locals.resize(localCount, Value::makeNull());
        trackedGenerators_.push_back(gen);
        if (!nativeCallStack_.empty()) nativeCallStack_.back().tempGenerators.push_back(gen);
        allocationCreditBytes_ = satAdd(allocationCreditBytes_, needed);
        ++objectsCreatedSinceGc_;
        return gen;
    } catch (const std::bad_alloc&) {
        if (reportToDiagnostics) runtimeError(loc, "Out of memory (allocation failed).");
        return nullptr;
    }
}

TaskPtr VirtualMachine::allocateTask(GeneratorPtr coro,
                                     const SourceLocation& loc,
                                     bool reportToDiagnostics) {
    std::size_t needed = sizeof(TaskData);
    if (!ensureMemoryAvailable(needed, loc, reportToDiagnostics)) return nullptr;

    try {
        auto task = std::make_shared<TaskData>();
        task->state = TaskState::Pending;
        task->coro = std::move(coro);
        trackedTasks_.push_back(task);
        if (!nativeCallStack_.empty()) nativeCallStack_.back().tempTasks.push_back(task);
        allocationCreditBytes_ = satAdd(allocationCreditBytes_, needed);
        ++objectsCreatedSinceGc_;
        return task;
    } catch (const std::bad_alloc&) {
        if (reportToDiagnostics) runtimeError(loc, "Out of memory (allocation failed).");
        return nullptr;
    }
}

std::size_t VirtualMachine::liveNonTerminalTaskCount() const noexcept {
    std::size_t count = 0;
    for (const auto& weak : trackedTasks_) {
        if (auto t = weak.lock()) {
            if (t->state == TaskState::Pending || t->state == TaskState::Running) {
                ++count;
            }
        }
    }
    return count;
}

void VirtualMachine::populateStructRuntimeInfos(const BytecodeProgram& program) {
    structInfos_.clear();
    for (const auto& sm : program.structs) {
        auto info = std::make_shared<StructRuntimeInfo>();
        info->typeId = sm.typeId;
        info->name = sm.name;
        info->fieldNames = sm.fieldNames;
        info->interfaceIds = sm.interfaceIds;
        for (std::size_t i = 0; i < sm.fieldNames.size(); ++i) {
            info->fieldIndex[sm.fieldNames[i]] = i;
        }
        for (const auto& [mName, fnIdx] : sm.methods) {
            info->methodFnIndices[mName] = fnIdx;
        }
        structInfos_[sm.typeId] = std::move(info);
    }
}

StructRuntimeInfoPtr VirtualMachine::findStructRuntimeInfo(std::size_t typeId) const {
    auto it = structInfos_.find(typeId);
    return it == structInfos_.end() ? nullptr : it->second;
}

std::string VirtualMachine::formatTypeDescName(const BytecodeProgram& program,
                                               std::size_t typeDescIdx) const {
    if (typeDescIdx >= program.types.size()) return "<unknown>";
    const auto& desc = program.types[typeDescIdx];
    return desc.displayName.empty() ? typeKindName(desc.kind) : desc.displayName;
}

bool VirtualMachine::valueMatchesTypeDesc(const BytecodeProgram& program,
                                          const Value& val,
                                          std::size_t typeDescIdx) const {
    return valueMatchesTypeDescImpl(program, val, typeDescIdx, 0);
}

bool VirtualMachine::valueMatchesTypeDescImpl(const BytecodeProgram& program,
                                              const Value& val,
                                              std::size_t typeDescIdx,
                                              int depth) const {
    if (depth > 64 || typeDescIdx >= program.types.size()) return false;
    const RuntimeTypeDesc& desc = program.types[typeDescIdx];

    switch (desc.kind) {
        case TypeKind::Any:
        case TypeKind::Unknown:
            return true;
        case TypeKind::Never:
            return false;
        case TypeKind::Void:
        case TypeKind::Null:
            return val.isNull();
        case TypeKind::Bool:
            return val.isBool();
        case TypeKind::Int:
            return val.isInt();
        case TypeKind::Float:
            return val.isFloat();
        case TypeKind::String:
            return val.isString();
        case TypeKind::Range:
            return val.isRange();
        case TypeKind::Function:
            return val.isCallable();
        case TypeKind::Generator:
            return val.isGenerator();
        case TypeKind::Task:
            return val.isTask();
        case TypeKind::Optional:
            if (val.isNull()) return true;
            if (desc.childTypeIds.empty()) return true;
            return valueMatchesTypeDescImpl(program, val, desc.childTypeIds[0], depth + 1);
        case TypeKind::Array:
            if (!val.isArray() || !val.asArray()) return false;
            if (desc.childTypeIds.empty()) return true;
            for (const auto& elem : *val.asArray()) {
                if (!valueMatchesTypeDescImpl(program, elem, desc.childTypeIds[0], depth + 1)) {
                    return false;
                }
            }
            return true;
        case TypeKind::Dict:
            if (!val.isDict() || !val.asDict()) return false;
            if (desc.childTypeIds.size() < 2) return true;
            for (const auto& [k, v] : val.asDict()->entries) {
                if (!valueMatchesTypeDescImpl(program, k, desc.childTypeIds[0], depth + 1) ||
                    !valueMatchesTypeDescImpl(program, v, desc.childTypeIds[1], depth + 1)) {
                    return false;
                }
            }
            return true;
        case TypeKind::Tuple:
            if (!val.isTuple() || !val.asTuple()) return false;
            if (val.asTuple()->size() != desc.childTypeIds.size()) return false;
            for (std::size_t i = 0; i < desc.childTypeIds.size(); ++i) {
                if (!valueMatchesTypeDescImpl(program, (*val.asTuple())[i], desc.childTypeIds[i], depth + 1)) {
                    return false;
                }
            }
            return true;
        case TypeKind::Struct:
            return val.isStruct() && val.asStruct() && val.asStruct()->info &&
                   val.asStruct()->info->typeId == desc.nominalId;
        case TypeKind::Enum:
            return val.isEnum() && val.asEnum().typeId == desc.nominalId;
        case TypeKind::Interface: {
            if (!val.isStruct() || !val.asStruct() || !val.asStruct()->info) return false;
            const auto& info = *val.asStruct()->info;
            for (std::size_t ifaceId : info.interfaceIds) {
                if (ifaceId == desc.nominalId) return true;
            }
            // Structural fallback check against recorded interface method names
            for (const auto& im : program.interfaces) {
                if (im.typeId == desc.nominalId) {
                    for (const auto& mName : im.methodNames) {
                        if (info.methodFnIndices.find(mName) == info.methodFnIndices.end()) {
                            return false;
                        }
                    }
                    return true;
                }
            }
            return false;
        }
    }
    return false;
}

UpvaluePtr VirtualMachine::captureUpvalue(std::size_t frameIndex, std::size_t localSlot) {
    for (const auto& uv : openUpvalues_) {
        if (uv && uv->isOpen && uv->frameIndex == frameIndex && uv->localSlot == localSlot) {
            return uv;
        }
    }
    auto uv = std::make_shared<UpvalueData>();
    uv->isOpen = true;
    uv->frameIndex = frameIndex;
    uv->localSlot = localSlot;
    openUpvalues_.push_back(uv);
    return uv;
}

void VirtualMachine::closeUpvalues(std::size_t frameIndex, std::size_t fromLocalSlot) {
    auto it = openUpvalues_.begin();
    while (it != openUpvalues_.end()) {
        UpvaluePtr& uv = *it;
        if (!uv || !uv->isOpen) {
            it = openUpvalues_.erase(it);
            continue;
        }
        if (uv->frameIndex == frameIndex && uv->localSlot >= fromLocalSlot) {
            if (frameIndex < frames_.size() && uv->localSlot < frames_[frameIndex].locals.size()) {
                uv->closed = frames_[frameIndex].locals[uv->localSlot];
            }
            uv->isOpen = false;
            it = openUpvalues_.erase(it);
        } else {
            ++it;
        }
    }
}

void VirtualMachine::closeUpvaluesFromFrame(std::size_t fromFrameIndex) {
    auto it = openUpvalues_.begin();
    while (it != openUpvalues_.end()) {
        UpvaluePtr& uv = *it;
        if (!uv || !uv->isOpen) {
            it = openUpvalues_.erase(it);
            continue;
        }
        if (uv->frameIndex >= fromFrameIndex) {
            if (uv->frameIndex < frames_.size() && uv->localSlot < frames_[uv->frameIndex].locals.size()) {
                uv->closed = frames_[uv->frameIndex].locals[uv->localSlot];
            }
            uv->isOpen = false;
            it = openUpvalues_.erase(it);
        } else {
            ++it;
        }
    }
}

void VirtualMachine::suspendFrameToGenerator(std::size_t frameIndex, const GeneratorPtr& gen) {
    CallFrame& frame = frames_[frameIndex];
    gen->ip = frame.ip;
    gen->lastOpIp = frame.lastOpIp;
    gen->locals = std::move(frame.locals);

    gen->stack.clear();
    if (frame.stackBase < stack_.size()) {
        gen->stack.reserve(stack_.size() - frame.stackBase);
        for (std::size_t i = frame.stackBase; i < stack_.size(); ++i) {
            gen->stack.push_back(std::move(stack_[i]));
        }
        stack_.resize(frame.stackBase);
    }

    // Snapshot any open upvalues belonging to this suspended frame into gen->openUpvalues
    // and close them to uv->closed so escaping closures can still read/write safely while suspended.
    gen->openUpvalues.clear();
    auto uvIt = openUpvalues_.begin();
    while (uvIt != openUpvalues_.end()) {
        UpvaluePtr& uv = *uvIt;
        if (!uv || !uv->isOpen) {
            uvIt = openUpvalues_.erase(uvIt);
            continue;
        }
        if (uv->frameIndex == frameIndex) {
            if (uv->localSlot < gen->locals.size()) {
                uv->closed = gen->locals[uv->localSlot];
            }
            uv->isOpen = false;
            gen->openUpvalues.push_back(uv);
            uvIt = openUpvalues_.erase(uvIt);
        } else {
            ++uvIt;
        }
    }

    gen->tryHandlers.clear();
    auto thIt = tryHandlers_.begin();
    while (thIt != tryHandlers_.end()) {
        if (thIt->frameIndex == frameIndex) {
            gen->tryHandlers.push_back(SavedTryHandler{
                thIt->catchIp,
                thIt->stackSize >= frame.stackBase ? (thIt->stackSize - frame.stackBase) : 0,
                thIt->localCloseSlot
            });
            thIt = tryHandlers_.erase(thIt);
        } else {
            ++thIt;
        }
    }

    gen->state = GeneratorState::Suspended;
}

int VirtualMachine::stepGenerator(const BytecodeProgram& program,
                                  const GeneratorPtr& gen,
                                  const SourceLocation& loc,
                                  bool hasInjectedResume,
                                  const Value& injectedValue,
                                  bool injectedIsError,
                                  Value& outVal) {
    if (!gen) {
        generatorErrorValue_ = Value::makeString("Invalid generator object.");
        generatorErrorMessage_ = "Invalid generator object.";
        return -1;
    }
    if (gen->state == GeneratorState::Completed) {
        outVal = Value::makeNull();
        return 0;
    }
    if (gen->state == GeneratorState::Failed) {
        generatorErrorValue_ = gen->errorValue;
        generatorErrorMessage_ = gen->errorMessage;
        return -1;
    }
    if (gen->state == GeneratorState::Running) {
        generatorErrorValue_ = Value::makeString("Cannot resume an already running generator.");
        generatorErrorMessage_ = "Cannot resume an already running generator.";
        return -1;
    }
    if (runtime_.policy.maxGeneratorDepth > 0 && activeGeneratorDepth_ >= runtime_.policy.maxGeneratorDepth) {
        generatorErrorMessage_ = "Maximum generator recursion depth exceeded (limit: " +
                                 std::to_string(runtime_.policy.maxGeneratorDepth) + ").";
        generatorErrorValue_ = Value::makeString(generatorErrorMessage_);
        return -1;
    }
    if (frames_.size() >= maxCallDepth_ + 1) {
        generatorErrorMessage_ = "Maximum function call depth exceeded (limit: " +
                                 std::to_string(maxCallDepth_) + ").";
        generatorErrorValue_ = Value::makeString(generatorErrorMessage_);
        return -1;
    }
    if (gen->functionIndex >= program.functions.size()) {
        generatorErrorMessage_ = "Invalid generator function index.";
        generatorErrorValue_ = Value::makeString(generatorErrorMessage_);
        return -1;
    }

    std::size_t minFrameCount = frames_.size();
    std::size_t savedBoundary = exceptionBoundaryFrame_;
    exceptionBoundaryFrame_ = minFrameCount;

    CallFrame genFrame;
    genFrame.functionIndex = gen->functionIndex;
    genFrame.ip = gen->ip;
    genFrame.lastOpIp = gen->lastOpIp;
    genFrame.stackBase = stack_.size();
    genFrame.closure = gen->closure;
    genFrame.locals = std::move(gen->locals);
    genFrame.activeGenerator = gen;
    if (!frames_.empty() && frames_.back().activeTask) {
        // Not inherited; tasks attach their own activeTask below via helper or caller.
    }

    // Check if any tracked task owns this coroutine
    for (const auto& weakTask : trackedTasks_) {
        if (auto t = weakTask.lock()) {
            if (t->coro == gen) {
                genFrame.activeTask = t;
                break;
            }
        }
    }

    for (auto& sv : gen->stack) {
        stack_.push_back(std::move(sv));
    }
    gen->stack.clear();

    // Re-open any saved upvalues so closures and generator locals share state while running.
    for (auto& uv : gen->openUpvalues) {
        if (uv && uv->localSlot < genFrame.locals.size()) {
            genFrame.locals[uv->localSlot] = uv->closed;
            uv->isOpen = true;
            uv->frameIndex = minFrameCount;
            openUpvalues_.push_back(uv);
        }
    }
    gen->openUpvalues.clear();

    for (const auto& sh : gen->tryHandlers) {
        tryHandlers_.push_back(TryHandler{
            minFrameCount,
            sh.catchIp,
            genFrame.stackBase + sh.stackSize,
            sh.localCloseSlot
        });
    }
    gen->tryHandlers.clear();

    const bool wasSuspended = (gen->state == GeneratorState::Suspended);
    gen->state = GeneratorState::Running;
    frames_.push_back(std::move(genFrame));

    generatorYielded_ = false;
    generatorFailed_ = false;
    ++activeGeneratorDepth_;

    if (hasInjectedResume) {
        if (injectedIsError) {
            if (!raiseException(injectedValue, loc, "Uncaught exception: " + injectedValue.toString())) {
                // Exception escaped generator frame boundary
                --activeGeneratorDepth_;
                exceptionBoundaryFrame_ = savedBoundary;
                gen->state = GeneratorState::Failed;
                gen->hasError = true;
                gen->errorValue = injectedValue;
                gen->errorMessage = injectedValue.toString();
                generatorErrorValue_ = injectedValue;
                generatorErrorMessage_ = gen->errorMessage;
                return -1;
            }
        } else {
            push(injectedValue);
        }
    } else if (wasSuspended) {
        push(Value::makeNull());
    }

    bool ok = runExecutionLoop(program, minFrameCount);
    --activeGeneratorDepth_;
    exceptionBoundaryFrame_ = savedBoundary;

    if (generatorYielded_) {
        generatorYielded_ = false;
        outVal = std::move(lastReturnValue_);
        lastReturnValue_ = Value::makeNull();
        return 1;
    }
    if (generatorFailed_) {
        generatorFailed_ = false;
        return -1;
    }
    if (!ok || halted_) {
        return -1;
    }
    outVal = std::move(lastReturnValue_);
    lastReturnValue_ = Value::makeNull();
    gen->state = GeneratorState::Completed;
    return 0;
}

void VirtualMachine::enqueueTask(const TaskPtr& task) {
    if (!task || task->queued) return;
    if (task->state == TaskState::Completed ||
        task->state == TaskState::Failed ||
        task->state == TaskState::Cancelled) {
        return;
    }
    task->queued = true;
    readyTasks_.push_back(task);
}

void VirtualMachine::wakeTaskWaiters(const TaskPtr& task) {
    if (!task) return;
    std::vector<TaskPtr> waiters;
    waiters.swap(task->waiters);
    for (auto& w : waiters) {
        if (w && w->state != TaskState::Completed &&
            w->state != TaskState::Failed &&
            w->state != TaskState::Cancelled) {
            enqueueTask(w);
        }
    }
}

void VirtualMachine::cancelTask(const TaskPtr& task) {
    if (!task) return;
    if (task->state == TaskState::Completed ||
        task->state == TaskState::Failed ||
        task->state == TaskState::Cancelled) {
        return;
    }
    task->state = TaskState::Cancelled;
    task->errorMessage = "Task was cancelled.";
    task->errorValue = Value::makeString(task->errorMessage);
    task->waitingOn.reset();
    if (task->coro) {
        task->coro->state = GeneratorState::Failed;
        task->coro->hasError = true;
        task->coro->errorValue = task->errorValue;
        task->coro->errorMessage = task->errorMessage;
    }
    wakeTaskWaiters(task);
}

bool VirtualMachine::pumpTaskSchedulerUntil(const BytecodeProgram& program,
                                            const TaskPtr& target,
                                            const SourceLocation& loc) {
    if (!target) return true;
    std::size_t guardSteps = 0;
    while (target->state == TaskState::Pending || target->state == TaskState::Running) {
        if (halted_) return false;
        if (readyTasks_.empty()) {
            target->state = TaskState::Failed;
            target->errorMessage = "Deadlock detected: no runnable tasks remain.";
            target->errorValue = Value::makeString(target->errorMessage);
            return true;
        }
        if (maxSteps_ > 0 && ++guardSteps > maxSteps_) {
            runtimeError(loc, "Execution limit exceeded in async scheduler.");
            return false;
        }

        TaskPtr next = std::move(readyTasks_.front());
        readyTasks_.pop_front();
        next->queued = false;

        if (next->state == TaskState::Completed ||
            next->state == TaskState::Failed ||
            next->state == TaskState::Cancelled) {
            continue;
        }

        bool hasResume = false;
        Value resumeVal = Value::makeNull();
        bool resumeIsErr = false;

        if (next->waitingOn) {
            TaskPtr dep = next->waitingOn;
            if (dep->state == TaskState::Pending || dep->state == TaskState::Running) {
                // Ensure dependency is queued and wait again.
                if (!dep->queued) enqueueTask(dep);
                continue;
            }
            hasResume = true;
            if (dep->state == TaskState::Completed) {
                resumeVal = dep->result;
            } else if (dep->state == TaskState::Failed) {
                resumeVal = dep->errorValue;
                resumeIsErr = true;
            } else {
                resumeVal = Value::makeString(dep->errorMessage.empty() ? "Task was cancelled." : dep->errorMessage);
                resumeIsErr = true;
            }
            next->waitingOn.reset();
        }

        next->state = TaskState::Running;
        Value stepOut;
        int rc = stepGenerator(program, next->coro, loc, hasResume, resumeVal, resumeIsErr, stepOut);

        if (next->state == TaskState::Cancelled) {
            wakeTaskWaiters(next);
            continue;
        }

        if (rc == 0) {
            next->state = TaskState::Completed;
            next->result = std::move(stepOut);
            wakeTaskWaiters(next);
        } else if (rc < 0) {
            if (hadError_) return false;
            next->state = TaskState::Failed;
            next->errorValue = generatorErrorValue_;
            next->errorMessage = generatorErrorMessage_;
            wakeTaskWaiters(next);
        } else {
            // Suspended
            if (!next->waitingOn) {
                next->state = TaskState::Pending;
                enqueueTask(next);
            } else {
                next->state = TaskState::Pending;
            }
        }
    }
    return true;
}

bool VirtualMachine::prepareFunctionLocals(const FunctionObject& targetFn,
                                           std::vector<Value>& args,
                                           std::vector<Value>& outLocals,
                                           const SourceLocation& loc,
                                           std::string& outErr,
                                           bool& outFatal) {
    outErr.clear();
    outFatal = false;

    if (targetFn.isVariadic) {
        if (args.size() < targetFn.minArity) {
            outErr = "Function '" + targetFn.name + "' expects at least " +
                     std::to_string(targetFn.minArity) + " argument(s), got " +
                     std::to_string(args.size()) + ".";
            return false;
        }
        std::size_t fixedCount = targetFn.arity > 0 ? (targetFn.arity - 1) : 0;
        outLocals.assign(targetFn.localCount, Value::makeNull());
        for (std::size_t i = 0; i < fixedCount; ++i) {
            if (i < args.size()) {
                outLocals[i] = std::move(args[i]);
            } else {
                outLocals[i] = Value::makeUnset();
            }
        }
        std::size_t extraCount = args.size() > fixedCount ? (args.size() - fixedCount) : 0;
        ArrayPtr rest = allocateArray(extraCount, loc, false);
        if (!rest) {
            outErr = hadError_ ? "Out of memory (allocation failed)." : memoryLimitMessage();
            outFatal = true;
            return false;
        }
        rest->resize(extraCount);
        for (std::size_t i = 0; i < extraCount; ++i) {
            (*rest)[i] = std::move(args[fixedCount + i]);
        }
        if (targetFn.variadicSlot < outLocals.size()) {
            outLocals[targetFn.variadicSlot] = Value::makeArray(std::move(rest));
        }
        return true;
    }

    if (args.size() < targetFn.minArity || args.size() > targetFn.arity) {
        if (targetFn.minArity == targetFn.arity) {
            outErr = "Function '" + targetFn.name + "' expects " +
                     std::to_string(targetFn.arity) + " argument(s), got " +
                     std::to_string(args.size()) + ".";
        } else {
            outErr = "Function '" + targetFn.name + "' expects between " +
                     std::to_string(targetFn.minArity) + " and " +
                     std::to_string(targetFn.arity) + " argument(s), got " +
                     std::to_string(args.size()) + ".";
        }
        return false;
    }

    outLocals.assign(targetFn.localCount, Value::makeNull());
    for (std::size_t i = 0; i < targetFn.arity; ++i) {
        if (i < args.size()) {
            outLocals[i] = std::move(args[i]);
        } else {
            outLocals[i] = Value::makeUnset();
        }
    }
    return true;
}

std::vector<StackFrameInfo> VirtualMachine::buildStackTrace() const {
    std::vector<StackFrameInfo> trace;
    if (!activeProgram_ || frames_.empty()) return trace;

    constexpr std::size_t kMaxDisplayed = 64;
    constexpr std::size_t kHeadFrames = 32;
    constexpr std::size_t kTailFrames = 16;

    auto makeFrameInfo = [this](const CallFrame& frame) -> StackFrameInfo {
        std::string name = "<unknown>";
        SourceLocation loc;
        if (frame.functionIndex < activeProgram_->functions.size()) {
            const auto& fn = activeProgram_->functions[frame.functionIndex];
            name = fn.name.empty() ? "<fn>" : fn.name;
            loc = currentLocation(*activeProgram_, frame, frame.lastOpIp);
        }
        return StackFrameInfo{std::move(name), std::move(loc)};
    };

    const std::size_t total = frames_.size();
    if (total <= kMaxDisplayed) {
        trace.reserve(total);
        for (std::size_t i = total; i > 0; --i) {
            trace.push_back(makeFrameInfo(frames_[i - 1]));
        }
    } else {
        trace.reserve(kHeadFrames + 1 + kTailFrames);
        for (std::size_t i = 0; i < kHeadFrames; ++i) {
            trace.push_back(makeFrameInfo(frames_[total - 1 - i]));
        }
        std::size_t omitted = total - kHeadFrames - kTailFrames;
        trace.push_back(StackFrameInfo{"...", SourceLocation{"", omitted, 0}});
        for (std::size_t i = kTailFrames; i > 0; --i) {
            trace.push_back(makeFrameInfo(frames_[i - 1]));
        }
    }
    return trace;
}

void VirtualMachine::runtimeError(const SourceLocation& loc, const std::string& message) {
    try {
        lastStackTrace_ = buildStackTrace();
    } catch (const std::bad_alloc&) {
        lastStackTrace_.clear();
    }
    diagnostics_.reportRuntime(loc, message, lastStackTrace_);
    hadError_ = true;
    halted_ = true;
}

DebugSnapshot VirtualMachine::buildDebugSnapshot(const BytecodeProgram& program,
                                                 const SourceLocation& loc,
                                                 const std::string& reason,
                                                 bool isException,
                                                 const std::string& exceptionMsg) const {
    DebugSnapshot snap;
    snap.location = loc;
    snap.callDepth = callDepth();
    snap.stopReason = reason;
    snap.isException = isException;
    snap.exceptionMessage = exceptionMsg;
    snap.callStack = buildStackTrace();
    if (!frames_.empty()) {
        const CallFrame& cur = frames_.back();
        const FunctionObject* fnMeta = (cur.functionIndex < program.functions.size())
            ? &program.functions[cur.functionIndex]
            : nullptr;
        if (fnMeta) {
            snap.functionName = fnMeta->name;
        }
        for (std::size_t i = 0; i < cur.locals.size(); ++i) {
            if (cur.locals[i].isUnset()) continue;
            std::string varName = (fnMeta && i < fnMeta->localNames.size() && !fnMeta->localNames[i].empty())
                ? fnMeta->localNames[i]
                : ("local[" + std::to_string(i) + "]");
            snap.locals.emplace_back(std::move(varName), cur.locals[i].inspect());
        }
    }
    for (std::size_t i = 0; i < globals_.size(); ++i) {
        if (globals_[i].isNull() || globals_[i].isUnset()) continue;
        std::string gName = (i < program.globalNames.size() && !program.globalNames[i].empty())
            ? program.globalNames[i]
            : ("global[" + std::to_string(i) + "]");
        snap.globals.emplace_back(std::move(gName), globals_[i].inspect());
    }
    for (std::size_t i = 0; i < stack_.size(); ++i) {
        snap.operandStack.push_back(stack_[i].inspect());
    }
    std::size_t gid = 0;
    for (const auto& wg : trackedGenerators_) {
        if (auto g = wg.lock()) {
            std::string st = "created";
            switch (g->state) {
                case GeneratorState::Created: st = "created"; break;
                case GeneratorState::Running: st = "running"; break;
                case GeneratorState::Suspended: st = "suspended"; break;
                case GeneratorState::Completed: st = "completed"; break;
                case GeneratorState::Failed: st = "failed"; break;
            }
            snap.generators.push_back(DebugGeneratorInfo{gid++, st, g->ip, g->locals.size()});
        }
    }
    std::size_t tid = 0;
    for (const auto& wt : trackedTasks_) {
        if (auto t = wt.lock()) {
            std::string st = "pending";
            switch (t->state) {
                case TaskState::Pending: st = "pending"; break;
                case TaskState::Running: st = "running"; break;
                case TaskState::Completed: st = "completed"; break;
                case TaskState::Failed: st = "failed"; break;
                case TaskState::Cancelled: st = "cancelled"; break;
            }
            snap.tasks.push_back(DebugTaskInfo{tid++, st, t->waiters.size(), t->state == TaskState::Failed});
        }
    }
    return snap;
}

bool VirtualMachine::raiseException(const Value& thrown,
                                    const SourceLocation& loc,
                                    const std::string& uncaughtMessage) {
    if (debugger_ && debugger_->stopOnException() && activeProgram_) {
        DebugSnapshot snap = buildDebugSnapshot(*activeProgram_, loc, "exception", true, thrown.toString());
        if (!debugger_->handlePause(snap)) {
            hadError_ = true;
            halted_ = true;
            return false;
        }
    }
    std::size_t minTryFrame = exceptionBoundaryFrame_;
    if (nativeExceptionBoundaryFrame_ != std::numeric_limits<std::size_t>::max() &&
        nativeExceptionBoundaryFrame_ > minTryFrame) {
        minTryFrame = nativeExceptionBoundaryFrame_;
    }
    if (!tryHandlers_.empty() && tryHandlers_.back().frameIndex >= minTryFrame) {
        TryHandler handler = tryHandlers_.back();
        tryHandlers_.pop_back();
        if (handler.frameIndex < frames_.size()) {
            closeUpvaluesFromFrame(handler.frameIndex + 1);
            closeUpvalues(handler.frameIndex, handler.localCloseSlot);
            frames_.resize(handler.frameIndex + 1);
            if (handler.stackSize <= stack_.size()) {
                stack_.resize(handler.stackSize);
            }
            stack_.push_back(thrown);
            frames_.back().ip = handler.catchIp;
            exceptionUnwound_ = true;
            return true;
        }
    }
    std::size_t nativeBound = (nativeExceptionBoundaryFrame_ == std::numeric_limits<std::size_t>::max())
        ? 0
        : nativeExceptionBoundaryFrame_;
    if (exceptionBoundaryFrame_ > 0 && exceptionBoundaryFrame_ < frames_.size() &&
        exceptionBoundaryFrame_ >= nativeBound) {
        // Exception escaped a generator / async task frame boundary cleanly!
        CallFrame& genFrame = frames_[exceptionBoundaryFrame_];
        GeneratorPtr gen = genFrame.activeGenerator;
        std::size_t base = genFrame.stackBase;
        closeUpvaluesFromFrame(exceptionBoundaryFrame_);
        while (!tryHandlers_.empty() && tryHandlers_.back().frameIndex >= exceptionBoundaryFrame_) {
            tryHandlers_.pop_back();
        }
        frames_.resize(exceptionBoundaryFrame_);
        stack_.resize(base);
        if (gen) {
            gen->state = GeneratorState::Failed;
            gen->hasError = true;
            gen->errorValue = thrown;
            gen->errorMessage = thrown.toString();
        }
        generatorFailed_ = true;
        generatorErrorValue_ = thrown;
        generatorErrorMessage_ = thrown.toString();
        return true;
    }
    if (nativeExceptionBoundaryFrame_ != std::numeric_limits<std::size_t>::max() &&
        nativeExceptionBoundaryFrame_ <= frames_.size()) {
        closeUpvaluesFromFrame(nativeExceptionBoundaryFrame_);
        while (!tryHandlers_.empty() && tryHandlers_.back().frameIndex >= nativeExceptionBoundaryFrame_) {
            tryHandlers_.pop_back();
        }
        frames_.resize(nativeExceptionBoundaryFrame_);
        if (nativeExceptionBoundaryStackSize_ <= stack_.size()) {
            stack_.resize(nativeExceptionBoundaryStackSize_);
        }
        nativeExceptionCaught_ = true;
        nativeExceptionValue_ = thrown;
        nativeExceptionMessage_ = uncaughtMessage;
        exceptionUnwound_ = true;
        return true;
    }
    runtimeError(loc, uncaughtMessage);
    return false;
}

bool VirtualMachine::catchableError(const SourceLocation& loc, const std::string& message) {
    return raiseException(Value::makeString(message), loc, message);
}

SourceLocation VirtualMachine::currentLocation(const BytecodeProgram& program,
                                               const CallFrame& frame,
                                               std::size_t opIp) const {
    const auto& locs = program.functions[frame.functionIndex].chunk.locations;
    if (opIp < locs.size()) {
        return locs[opIp];
    }
    return SourceLocation{};
}

Value VirtualMachine::pop() {
    Value v = std::move(stack_.back());
    stack_.pop_back();
    return v;
}

const Value& VirtualMachine::peek(std::size_t distance) const {
    return stack_[stack_.size() - 1 - distance];
}

void VirtualMachine::push(Value val) {
    stack_.push_back(std::move(val));
}

bool VirtualMachine::execAdd(const Value& a, const Value& b, const SourceLocation& loc, Value& out) {
    if (a.isString() || b.isString()) {
        std::string sa = a.isString() ? a.asString() : a.toString();
        std::string sb = b.isString() ? b.asString() : b.toString();
        if (sa.size() > std::numeric_limits<std::size_t>::max() - sb.size()) {
            runtimeError(loc, "String concatenation exceeds maximum size.");
            return false;
        }
        std::size_t needed = sa.size() + sb.size();
        if (!ensureMemoryAvailable(needed, loc)) return false;
        try {
            std::string combined;
            combined.reserve(needed);
            combined.append(sa);
            combined.append(sb);
            allocationCreditBytes_ = satAdd(allocationCreditBytes_, needed);
            out = Value::makeString(std::move(combined));
            return true;
        } catch (const std::bad_alloc&) {
            runtimeError(loc, "Out of memory (allocation failed).");
            return false;
        }
    }
    if (a.isInt() && b.isInt()) {
        std::int64_t res = 0;
        if (!checkedAdd(a.asInt(), b.asInt(), res)) {
            catchableError(loc, "Integer overflow on '+'.");
            return false;
        }
        out = Value::makeInt(res);
        return true;
    }
    if (a.isNumber() && b.isNumber()) {
        out = Value::makeFloat(a.asNumber() + b.asNumber());
        return true;
    }
    catchableError(loc, "Unsupported operand types for '+': '" + a.typeName() + "' and '" + b.typeName() + "'.");
    return false;
}

bool VirtualMachine::execSub(const Value& a, const Value& b, const SourceLocation& loc, Value& out) {
    if (a.isInt() && b.isInt()) {
        std::int64_t res = 0;
        if (!checkedSub(a.asInt(), b.asInt(), res)) {
            catchableError(loc, "Integer overflow on '-'.");
            return false;
        }
        out = Value::makeInt(res);
        return true;
    }
    if (a.isNumber() && b.isNumber()) {
        out = Value::makeFloat(a.asNumber() - b.asNumber());
        return true;
    }
    catchableError(loc, "Unsupported operand types for '-': '" + a.typeName() + "' and '" + b.typeName() + "'.");
    return false;
}

bool VirtualMachine::execMul(const Value& a, const Value& b, const SourceLocation& loc, Value& out) {
    if (a.isInt() && b.isInt()) {
        std::int64_t res = 0;
        if (!checkedMul(a.asInt(), b.asInt(), res)) {
            catchableError(loc, "Integer overflow on '*'.");
            return false;
        }
        out = Value::makeInt(res);
        return true;
    }
    if (a.isNumber() && b.isNumber()) {
        out = Value::makeFloat(a.asNumber() * b.asNumber());
        return true;
    }
    catchableError(loc, "Unsupported operand types for '*': '" + a.typeName() + "' and '" + b.typeName() + "'.");
    return false;
}

bool VirtualMachine::execDiv(const Value& a, const Value& b, const SourceLocation& loc, Value& out) {
    if (!a.isNumber() || !b.isNumber()) {
        catchableError(loc, "Unsupported operand types for '/': '" + a.typeName() + "' and '" + b.typeName() + "'.");
        return false;
    }
    if (a.isInt() && b.isInt()) {
        if (b.asInt() == 0) {
            catchableError(loc, "Division by zero.");
            return false;
        }
        if (a.asInt() == std::numeric_limits<std::int64_t>::min() && b.asInt() == -1) {
            catchableError(loc, "Integer division overflow.");
            return false;
        }
        out = Value::makeInt(a.asInt() / b.asInt());
        return true;
    }
    double denom = b.asNumber();
    if (denom == 0.0) {
        catchableError(loc, "Division by zero.");
        return false;
    }
    out = Value::makeFloat(a.asNumber() / denom);
    return true;
}

bool VirtualMachine::execMod(const Value& a, const Value& b, const SourceLocation& loc, Value& out) {
    if (!a.isNumber() || !b.isNumber()) {
        catchableError(loc, "Unsupported operand types for '%': '" + a.typeName() + "' and '" + b.typeName() + "'.");
        return false;
    }
    if (a.isInt() && b.isInt()) {
        if (b.asInt() == 0) {
            catchableError(loc, "Modulo by zero.");
            return false;
        }
        if (a.asInt() == std::numeric_limits<std::int64_t>::min() && b.asInt() == -1) {
            catchableError(loc, "Integer modulo overflow.");
            return false;
        }
        out = Value::makeInt(a.asInt() % b.asInt());
        return true;
    }
    double denom = b.asNumber();
    if (denom == 0.0) {
        catchableError(loc, "Modulo by zero.");
        return false;
    }
    out = Value::makeFloat(std::fmod(a.asNumber(), denom));
    return true;
}

bool VirtualMachine::execCompare(OpCode op, const Value& a, const Value& b, const SourceLocation& loc, Value& out) {
    if (a.isNumber() && b.isNumber()) {
        bool res = false;
        if (a.isInt() && b.isInt()) {
            std::int64_t x = a.asInt(), y = b.asInt();
            switch (op) {
                case OpCode::Less:         res = x < y; break;
                case OpCode::LessEqual:    res = x <= y; break;
                case OpCode::Greater:      res = x > y; break;
                case OpCode::GreaterEqual: res = x >= y; break;
                default: break;
            }
        } else if (a.isFloat() && b.isFloat()) {
            double x = a.asFloat(), y = b.asFloat();
            switch (op) {
                case OpCode::Less:         res = x < y; break;
                case OpCode::LessEqual:    res = x <= y; break;
                case OpCode::Greater:      res = x > y; break;
                case OpCode::GreaterEqual: res = x >= y; break;
                default: break;
            }
        } else {
            int order = 0;
            bool ordered = a.isInt()
                ? exactCompareIntDouble(a.asInt(), b.asFloat(), order)
                : exactCompareIntDouble(b.asInt(), a.asFloat(), order);
            if (ordered) {
                if (!a.isInt()) order = -order;
                switch (op) {
                    case OpCode::Less:         res = order < 0; break;
                    case OpCode::LessEqual:    res = order <= 0; break;
                    case OpCode::Greater:      res = order > 0; break;
                    case OpCode::GreaterEqual: res = order >= 0; break;
                    default: break;
                }
            }
        }
        out = Value::makeBool(res);
        return true;
    }
    if (a.isString() && b.isString()) {
        const auto& x = a.asString(), &y = b.asString();
        bool res = false;
        switch (op) {
            case OpCode::Less:         res = x < y; break;
            case OpCode::LessEqual:    res = x <= y; break;
            case OpCode::Greater:      res = x > y; break;
            case OpCode::GreaterEqual: res = x >= y; break;
            default: break;
        }
        out = Value::makeBool(res);
        return true;
    }
    catchableError(loc, "Cannot compare values of type '" + a.typeName() + "' and '" + b.typeName() + "'.");
    return false;
}

bool VirtualMachine::invokeCallableFromNative(const BytecodeProgram& program,
                                              const SourceLocation& loc,
                                              const Value& callee,
                                              std::vector<Value> args,
                                              Value& outResult,
                                              std::string& outErr,
                                              bool& outFatal) {
    outErr.clear();
    outFatal = false;

    if (callee.isBoundMethod()) {
        const auto& bm = callee.asBoundMethod();
        if (!bm || !bm->method) {
            outErr = "Invalid bound method.";
            outFatal = true;
            return false;
        }
        args.insert(args.begin(), bm->receiver);
        return invokeCallableFromNative(program, loc, Value::makeClosure(bm->method), std::move(args), outResult, outErr, outFatal);
    }

    if (callee.isNative()) {
        if (nativeCallStack_.size() >= maxNativeCallDepth_) {
            outErr = "Maximum higher-order callback depth exceeded (limit: " +
                     std::to_string(maxNativeCallDepth_) + ").";
            outFatal = true;
            return false;
        }
        std::size_t builtinIdx = callee.asNativeIndex();
        const auto& list = StdLib::builtins();
        if (builtinIdx >= list.size()) {
            outErr = "Invalid built-in function index.";
            return false;
        }
        const auto& spec = list[builtinIdx];
        if (args.size() < spec.minArgs || args.size() > spec.maxArgs) {
            outErr = "Built-in '" + spec.name + "' called with invalid argument count (" +
                     std::to_string(args.size()) + ").";
            return false;
        }
        struct NativeStackGuard {
            std::deque<NativeCallState>& stack;
            explicit NativeStackGuard(std::deque<NativeCallState>& s, const std::vector<Value>* a)
                : stack(s) {
                stack.push_back(NativeCallState{a, {}, {}, {}, {}, {}, {}, {}, {}, {}});
            }
            ~NativeStackGuard() noexcept { stack.pop_back(); }
        };
        NativeContext ctx{
            out_,
            in_,
            "",
            false,
            [this, &loc, &ctx](std::size_t reserveCount) -> ArrayPtr {
                ArrayPtr arr = allocateArray(reserveCount, loc, false);
                if (!arr) ctx.setError(hadError_ ? "Out of memory (allocation failed)." : memoryLimitMessage(), true);
                return arr;
            },
            [this, &loc, &ctx]() -> DictPtr {
                DictPtr dict = allocateDict(loc, false);
                if (!dict) ctx.setError(hadError_ ? "Out of memory (allocation failed)." : memoryLimitMessage(), true);
                return dict;
            },
            [this, &loc, &ctx](std::size_t additionalBytes) -> bool {
                if (!ensureMemoryAvailable(additionalBytes, loc, false)) {
                    ctx.setError(memoryLimitMessage(), true);
                    return false;
                }
                allocationCreditBytes_ = satAdd(allocationCreditBytes_, additionalBytes);
                return true;
            },
            [this, &program, &loc, &ctx](const Value& subCallee,
                                         std::vector<Value> subArgs,
                                         Value& subOut) -> bool {
                std::string subErr;
                bool subFatal = false;
                if (!invokeCallableFromNative(program, loc, subCallee, std::move(subArgs), subOut, subErr, subFatal)) {
                    if (!subErr.empty()) ctx.setError(std::move(subErr), subFatal);
                    return false;
                }
                return true;
            },
            [this, &program, &loc](const Value& subCallee,
                                   std::vector<Value> subArgs,
                                   Value& subOut,
                                   std::string& subErr,
                                   bool& subFatal) -> bool {
                return tryInvokeCallableFromNative(program, loc, subCallee, std::move(subArgs), subOut, subErr, subFatal);
            },
            [&program](const Value& subCallee, std::size_t& outMin, std::size_t& outMax) -> bool {
                if (subCallee.isNative()) {
                    const auto& bList = StdLib::builtins();
                    std::size_t idx = subCallee.asNativeIndex();
                    if (idx >= bList.size()) return false;
                    outMin = bList[idx].minArgs;
                    outMax = bList[idx].maxArgs;
                    return true;
                }
                if (subCallee.isFunction()) {
                    std::size_t fnIdx = subCallee.asFunctionIndex();
                    if (fnIdx >= program.functions.size()) return false;
                    const auto& fn = program.functions[fnIdx];
                    outMin = fn.minArity;
                    outMax = fn.isVariadic ? StdLib::kVariadic : fn.arity;
                    return true;
                }
                if (subCallee.isBoundMethod() && subCallee.asBoundMethod() && subCallee.asBoundMethod()->method) {
                    std::size_t fnIdx = subCallee.asBoundMethod()->method->functionIndex;
                    if (fnIdx >= program.functions.size()) return false;
                    const auto& fn = program.functions[fnIdx];
                    outMin = fn.minArity > 0 ? (fn.minArity - 1) : 0;
                    outMax = fn.isVariadic ? StdLib::kVariadic : (fn.arity > 0 ? fn.arity - 1 : 0);
                    return true;
                }
                return false;
            },
            [this, &loc, &ctx](std::vector<Value> vals) -> const std::vector<Value>& {
                static const std::vector<Value> kEmpty;
                std::size_t pinBytes = valueListMemoryBytes(vals);
                if (!ensureMemoryAvailable(pinBytes, loc, false)) {
                    ctx.setError(memoryLimitMessage(), true);
                    return kEmpty;
                }
                allocationCreditBytes_ = satAdd(allocationCreditBytes_, pinBytes);
                nativeCallStack_.back().pinnedLists.push_back(std::move(vals));
                return nativeCallStack_.back().pinnedLists.back();
            },
            &runtime_,
            [this](int code) {
                runtime_.exitRequested = true;
                runtime_.exitCode = code;
                halted_ = true;
            },
            [this, &program, &loc](const GeneratorPtr& gen, Value& stepOut, std::string& stepErr, bool& stepFatal) -> int {
                int rc = stepGenerator(program, gen, loc, false, Value::makeNull(), false, stepOut);
                if (rc < 0) {
                    stepErr = generatorErrorMessage_;
                    stepFatal = hadError_;
                }
                return rc;
            },
            [this, &program, &loc](const TaskPtr& task, Value& waitOut, std::string& waitErr, bool& waitFatal) -> bool {
                if (!pumpTaskSchedulerUntil(program, task, loc)) {
                    waitErr = "Async scheduler error.";
                    waitFatal = true;
                    return false;
                }
                if (task->state == TaskState::Completed) {
                    waitOut = task->result;
                    return true;
                }
                waitErr = task->errorMessage.empty() ? "Task failed." : task->errorMessage;
                waitFatal = false;
                return false;
            },
            [this](const TaskPtr& task) { cancelTask(task); },
            {}
        };

        {
            NativeStackGuard guard(nativeCallStack_, &args);
            try {
                outResult = spec.fn(args, ctx);
            } catch (const std::bad_alloc&) {
                ctx.setError("Out of memory (allocation failed).", true);
            }
        }

        if (halted_) {
            outFatal = true;
            return false;
        }
        if (exceptionUnwound_) return false;
        if (ctx.hasError()) {
            outErr = std::move(ctx.errorMessage);
            outFatal = ctx.fatalError;
            return false;
        }
        return true;
    }

    if (callee.isFunction()) {
        if (nativeCallStack_.size() > maxNativeCallDepth_) {
            outErr = "Maximum higher-order callback depth exceeded (limit: " +
                     std::to_string(maxNativeCallDepth_) + ").";
            outFatal = true;
            return false;
        }
        const ClosurePtr& closure = callee.asClosure();
        if (!closure || closure->functionIndex >= program.functions.size()) {
            outErr = "Invalid function index.";
            outFatal = true;
            return false;
        }
        const FunctionObject& targetFn = program.functions[closure->functionIndex];
        std::vector<Value> locals;
        if (!prepareFunctionLocals(targetFn, args, locals, loc, outErr, outFatal)) {
            return false;
        }

        if (targetFn.isGenerator) {
            GeneratorPtr gen = allocateGenerator(closure, closure->functionIndex, targetFn.localCount, loc, false);
            if (!gen) {
                outErr = memoryLimitMessage();
                outFatal = true;
                return false;
            }
            gen->locals = std::move(locals);
            outResult = Value::makeGenerator(std::move(gen));
            return true;
        }
        if (targetFn.isAsync) {
            if (runtime_.policy.maxTasks > 0 && liveNonTerminalTaskCount() >= runtime_.policy.maxTasks) {
                outErr = "Maximum concurrent task limit exceeded (limit: " +
                         std::to_string(runtime_.policy.maxTasks) + ").";
                return false;
            }
            GeneratorPtr coro = allocateGenerator(closure, closure->functionIndex, targetFn.localCount, loc, false);
            if (!coro) {
                outErr = memoryLimitMessage();
                outFatal = true;
                return false;
            }
            coro->locals = std::move(locals);
            TaskPtr task = allocateTask(std::move(coro), loc, false);
            if (!task) {
                outErr = memoryLimitMessage();
                outFatal = true;
                return false;
            }
            enqueueTask(task);
            outResult = Value::makeTask(std::move(task));
            return true;
        }

        std::size_t currentDepth = frames_.empty() ? 0 : (frames_.size() - 1);
        if (currentDepth >= maxCallDepth_) {
            outErr = "Maximum function call depth exceeded (limit: " +
                     std::to_string(maxCallDepth_) + ").";
            outFatal = true;
            return false;
        }
        std::size_t frameBytes = satAdd(sizeof(CallFrame), satMul(targetFn.localCount, sizeof(Value)));
        if (!ensureMemoryAvailable(frameBytes, loc, false)) {
            outErr = memoryLimitMessage();
            outFatal = true;
            return false;
        }
        allocationCreditBytes_ = satAdd(allocationCreditBytes_, frameBytes);

        std::size_t minFrameCount = frames_.size();
        CallFrame nextFrame;
        nextFrame.functionIndex = closure->functionIndex;
        nextFrame.ip = 0;
        nextFrame.stackBase = stack_.size();
        nextFrame.closure = closure;
        nextFrame.locals = std::move(locals);
        frames_.push_back(std::move(nextFrame));

        bool ok = runExecutionLoop(program, minFrameCount);
        if (!ok || halted_) {
            outFatal = hadError_;
            return false;
        }
        if (exceptionUnwound_ && frames_.size() <= minFrameCount) {
            return false;
        }
        outResult = std::move(lastReturnValue_);
        lastReturnValue_ = Value::makeNull();
        return true;
    }

    outErr = "Value of type '" + callee.typeName() + "' is not callable.";
    return false;
}

bool VirtualMachine::tryInvokeCallableFromNative(const BytecodeProgram& program,
                                                 const SourceLocation& loc,
                                                 const Value& callee,
                                                 std::vector<Value> args,
                                                 Value& outResult,
                                                 std::string& outErr,
                                                 bool& outFatal) {
    bool prevCaught = nativeExceptionCaught_;
    std::size_t prevBoundaryFrame = nativeExceptionBoundaryFrame_;
    std::size_t prevBoundaryStack = nativeExceptionBoundaryStackSize_;
    Value prevVal = std::move(nativeExceptionValue_);
    std::string prevMsg = std::move(nativeExceptionMessage_);
    bool prevUnwound = exceptionUnwound_;

    nativeExceptionCaught_ = false;
    nativeExceptionBoundaryFrame_ = frames_.size();
    nativeExceptionBoundaryStackSize_ = stack_.size();
    nativeExceptionValue_ = Value::makeNull();
    nativeExceptionMessage_.clear();

    bool ok = invokeCallableFromNative(program, loc, callee, std::move(args), outResult, outErr, outFatal);

    if (nativeExceptionCaught_) {
        std::string msg = nativeExceptionValue_.toString();
        if (msg.empty()) msg = nativeExceptionMessage_;
        outErr = std::move(msg);
        outFatal = hadError_;
        exceptionUnwound_ = prevUnwound;
        ok = false;
    }

    nativeExceptionCaught_ = prevCaught;
    nativeExceptionBoundaryFrame_ = prevBoundaryFrame;
    nativeExceptionBoundaryStackSize_ = prevBoundaryStack;
    nativeExceptionValue_ = std::move(prevVal);
    nativeExceptionMessage_ = std::move(prevMsg);
    return ok;
}

bool VirtualMachine::runExecutionLoop(const BytecodeProgram& program, std::size_t minFrameCount) {
    while (!halted_ && frames_.size() > minFrameCount) {
        if (generatorFailed_) {
            return true;
        }
        exceptionUnwound_ = false;
        if (maxSteps_ > 0 && ++stepCount_ > maxSteps_) {
            const auto& frame = frames_.back();
            runtimeError(currentLocation(program, frame, frame.ip),
                         "Execution limit exceeded (possible infinite loop).");
            break;
        }

        CallFrame& frame = frames_.back();
        const FunctionObject& fn = program.functions[frame.functionIndex];
        const Chunk& chunk = fn.chunk;

        if (frame.ip >= chunk.code.size()) {
            std::size_t closingFrameIdx = frames_.size() - 1;
            GeneratorPtr activeGen = frame.activeGenerator;
            closeUpvalues(closingFrameIdx, 0);
            while (!tryHandlers_.empty() && tryHandlers_.back().frameIndex >= closingFrameIdx) {
                tryHandlers_.pop_back();
            }
            if (frames_.size() == 1) {
                frames_.pop_back();
                break;
            }
            stack_.resize(frame.stackBase);
            frames_.pop_back();
            if (activeGen) {
                activeGen->state = GeneratorState::Completed;
            }
            if (frames_.size() == minFrameCount && minFrameCount > 0) {
                lastReturnValue_ = Value::makeNull();
                break;
            }
            stack_.push_back(Value::makeNull());
            continue;
        }

        std::size_t opIp = frame.ip;
        frame.lastOpIp = opIp;
        if (debugger_) {
            SourceLocation dbgLoc = currentLocation(program, frame, opIp);
            std::vector<std::pair<std::string, std::string>> dbgLocals;
            std::vector<std::pair<std::string, std::string>> dbgGlobals;
            std::string reason;
            if (!debugger_->breakpoints().empty()) {
                for (std::size_t i = 0; i < frame.locals.size(); ++i) {
                    if (!frame.locals[i].isUnset()) {
                        dbgLocals.emplace_back("local[" + std::to_string(i) + "]", frame.locals[i].inspect());
                    }
                }
                for (std::size_t i = 0; i < globals_.size(); ++i) {
                    if (!globals_[i].isNull() && !globals_[i].isUnset()) {
                        dbgGlobals.emplace_back("global[" + std::to_string(i) + "]", globals_[i].inspect());
                    }
                }
            }
            if (debugger_->shouldPauseAt(dbgLoc, callDepth(), dbgLocals, dbgGlobals, reason)) {
                DebugSnapshot snap = buildDebugSnapshot(program, dbgLoc, reason);
                if (!debugger_->handlePause(snap)) {
                    halted_ = true;
                    break;
                }
            }
        }
        std::uint8_t rawOp = chunk.code[frame.ip++];
        if (!isValidOpCode(rawOp)) {
            runtimeError(currentLocation(program, frame, opIp),
                         "Invalid bytecode opcode " + std::to_string(static_cast<unsigned>(rawOp)) + ".");
            break;
        }
        OpCode op = static_cast<OpCode>(rawOp);

        switch (op) {
            case OpCode::PushConst: {
                std::uint32_t idx = 0;
                if (!chunk.readU32Checked(frame.ip, idx)) {
                    runtimeError(currentLocation(program, frame, opIp), "Truncated operand on PUSH_CONST.");
                    break;
                }
                frame.ip += 4;
                if (idx >= chunk.constants.size()) {
                    runtimeError(currentLocation(program, frame, opIp), "Invalid constant pool index.");
                    break;
                }
                push(chunk.constants[idx]);
                break;
            }
            case OpCode::PushNull: push(Value::makeNull()); break;
            case OpCode::PushTrue: push(Value::makeBool(true)); break;
            case OpCode::PushFalse: push(Value::makeBool(false)); break;
            case OpCode::Pop:
                if (stack_.empty()) {
                    runtimeError(currentLocation(program, frame, opIp), "Stack underflow on POP.");
                    break;
                }
                stack_.pop_back();
                break;
            case OpCode::Dup:
                if (stack_.empty()) {
                    runtimeError(currentLocation(program, frame, opIp), "Stack underflow on DUP.");
                    break;
                }
                push(peek(0));
                break;
            case OpCode::Dup2:
                if (stack_.size() < 2) {
                    runtimeError(currentLocation(program, frame, opIp), "Stack underflow on DUP2.");
                    break;
                }
                {
                    Value a = peek(1);
                    Value b = peek(0);
                    push(std::move(a));
                    push(std::move(b));
                }
                break;
            case OpCode::LoadLocal: {
                std::uint32_t slot = 0;
                if (!chunk.readU32Checked(frame.ip, slot)) {
                    runtimeError(currentLocation(program, frame, opIp), "Truncated operand on LOAD_LOCAL.");
                    break;
                }
                frame.ip += 4;
                if (slot >= frame.locals.size()) {
                    runtimeError(currentLocation(program, frame, opIp), "Local variable slot out of range.");
                    break;
                }
                push(frame.locals[slot]);
                break;
            }
            case OpCode::StoreLocal: {
                std::uint32_t slot = 0;
                if (!chunk.readU32Checked(frame.ip, slot)) {
                    runtimeError(currentLocation(program, frame, opIp), "Truncated operand on STORE_LOCAL.");
                    break;
                }
                frame.ip += 4;
                if (stack_.empty() || slot >= frame.locals.size()) {
                    runtimeError(currentLocation(program, frame, opIp), "Invalid local variable assignment.");
                    break;
                }
                frame.locals[slot] = peek(0);
                break;
            }
            case OpCode::LoadGlobal: {
                std::uint32_t slot = 0;
                if (!chunk.readU32Checked(frame.ip, slot)) {
                    runtimeError(currentLocation(program, frame, opIp), "Truncated operand on LOAD_GLOBAL.");
                    break;
                }
                frame.ip += 4;
                if (slot >= globals_.size()) {
                    runtimeError(currentLocation(program, frame, opIp), "Global variable slot out of range.");
                    break;
                }
                push(globals_[slot]);
                break;
            }
            case OpCode::StoreGlobal: {
                std::uint32_t slot = 0;
                if (!chunk.readU32Checked(frame.ip, slot)) {
                    runtimeError(currentLocation(program, frame, opIp), "Truncated operand on STORE_GLOBAL.");
                    break;
                }
                frame.ip += 4;
                if (stack_.empty() || slot >= globals_.size()) {
                    runtimeError(currentLocation(program, frame, opIp), "Invalid global variable assignment.");
                    break;
                }
                globals_[slot] = peek(0);
                break;
            }
            case OpCode::LoadBuiltin: {
                std::uint32_t idx = 0;
                if (!chunk.readU32Checked(frame.ip, idx)) {
                    runtimeError(currentLocation(program, frame, opIp), "Truncated operand on LOAD_BUILTIN.");
                    break;
                }
                frame.ip += 4;
                if (idx >= StdLib::builtins().size()) {
                    runtimeError(currentLocation(program, frame, opIp), "Built-in function index out of range.");
                    break;
                }
                push(Value::makeNative(idx));
                break;
            }
            case OpCode::LoadUpvalue: {
                std::uint32_t idx = 0;
                if (!chunk.readU32Checked(frame.ip, idx)) {
                    runtimeError(currentLocation(program, frame, opIp), "Truncated operand on LOAD_UPVALUE.");
                    break;
                }
                frame.ip += 4;
                if (!frame.closure || idx >= frame.closure->upvalues.size()) {
                    runtimeError(currentLocation(program, frame, opIp), "Upvalue slot out of range.");
                    break;
                }
                const UpvaluePtr& uv = frame.closure->upvalues[idx];
                if (uv->isOpen) {
                    if (uv->frameIndex >= frames_.size() || uv->localSlot >= frames_[uv->frameIndex].locals.size()) {
                        runtimeError(currentLocation(program, frame, opIp), "Corrupt open upvalue reference.");
                        break;
                    }
                    push(frames_[uv->frameIndex].locals[uv->localSlot]);
                } else {
                    push(uv->closed);
                }
                break;
            }
            case OpCode::StoreUpvalue: {
                std::uint32_t idx = 0;
                if (!chunk.readU32Checked(frame.ip, idx)) {
                    runtimeError(currentLocation(program, frame, opIp), "Truncated operand on STORE_UPVALUE.");
                    break;
                }
                frame.ip += 4;
                if (stack_.empty() || !frame.closure || idx >= frame.closure->upvalues.size()) {
                    runtimeError(currentLocation(program, frame, opIp), "Invalid upvalue assignment.");
                    break;
                }
                const UpvaluePtr& uv = frame.closure->upvalues[idx];
                if (uv->isOpen) {
                    if (uv->frameIndex >= frames_.size() || uv->localSlot >= frames_[uv->frameIndex].locals.size()) {
                        runtimeError(currentLocation(program, frame, opIp), "Corrupt open upvalue reference.");
                        break;
                    }
                    frames_[uv->frameIndex].locals[uv->localSlot] = peek(0);
                } else {
                    uv->closed = peek(0);
                }
                break;
            }
            case OpCode::CloseUpvalues: {
                std::uint32_t startSlot = 0;
                if (!chunk.readU32Checked(frame.ip, startSlot)) {
                    runtimeError(currentLocation(program, frame, opIp), "Truncated operand on CLOSE_UPVALUES.");
                    break;
                }
                frame.ip += 4;
                closeUpvalues(frames_.size() - 1, startSlot);
                break;
            }
            case OpCode::Add: {
                if (stack_.size() < 2) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on '+'."); break; }
                Value b = pop(), a = pop(), res;
                if (execAdd(a, b, currentLocation(program, frame, opIp), res)) push(std::move(res));
                break;
            }
            case OpCode::Sub: {
                if (stack_.size() < 2) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on '-'."); break; }
                Value b = pop(), a = pop(), res;
                if (execSub(a, b, currentLocation(program, frame, opIp), res)) push(std::move(res));
                break;
            }
            case OpCode::Mul: {
                if (stack_.size() < 2) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on '*'."); break; }
                Value b = pop(), a = pop(), res;
                if (execMul(a, b, currentLocation(program, frame, opIp), res)) push(std::move(res));
                break;
            }
            case OpCode::Div: {
                if (stack_.size() < 2) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on '/'."); break; }
                Value b = pop(), a = pop(), res;
                if (execDiv(a, b, currentLocation(program, frame, opIp), res)) push(std::move(res));
                break;
            }
            case OpCode::Mod: {
                if (stack_.size() < 2) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on '%'."); break; }
                Value b = pop(), a = pop(), res;
                if (execMod(a, b, currentLocation(program, frame, opIp), res)) push(std::move(res));
                break;
            }
            case OpCode::Negate: {
                if (stack_.empty()) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on unary '-'."); break; }
                Value v = pop();
                if (v.isInt()) {
                    if (v.asInt() == std::numeric_limits<std::int64_t>::min()) {
                        catchableError(currentLocation(program, frame, opIp), "Integer negation overflow.");
                        break;
                    }
                    push(Value::makeInt(-v.asInt()));
                } else if (v.isFloat()) {
                    push(Value::makeFloat(-v.asFloat()));
                } else {
                    catchableError(currentLocation(program, frame, opIp),
                                   "Operand of unary '-' must be a number, got '" + v.typeName() + "'.");
                }
                break;
            }
            case OpCode::Not: {
                if (stack_.empty()) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on '!'."); break; }
                Value v = pop();
                push(Value::makeBool(!v.isTruthy()));
                break;
            }
            case OpCode::Equal: {
                if (stack_.size() < 2) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on '=='."); break; }
                Value b = pop(), a = pop();
                push(Value::makeBool(a.equals(b)));
                break;
            }
            case OpCode::NotEqual: {
                if (stack_.size() < 2) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on '!='."); break; }
                Value b = pop(), a = pop();
                push(Value::makeBool(!a.equals(b)));
                break;
            }
            case OpCode::Less:
            case OpCode::LessEqual:
            case OpCode::Greater:
            case OpCode::GreaterEqual: {
                if (stack_.size() < 2) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on comparison."); break; }
                Value b = pop(), a = pop(), res;
                if (execCompare(op, a, b, currentLocation(program, frame, opIp), res)) push(std::move(res));
                break;
            }
            case OpCode::BuildArray: {
                std::uint32_t count = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, count)) { runtimeError(loc, "Truncated operand on BUILD_ARRAY."); break; }
                frame.ip += 4;
                if (stack_.size() < count) { runtimeError(loc, "Stack underflow building array."); break; }
                ArrayPtr arr = allocateArray(count, loc);
                if (!arr) break;
                arr->resize(count);
                for (std::uint32_t i = count; i > 0; --i) (*arr)[i - 1] = pop();
                push(Value::makeArray(std::move(arr)));
                break;
            }
            case OpCode::BuildTuple: {
                std::uint32_t count = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, count)) { runtimeError(loc, "Truncated operand on BUILD_TUPLE."); break; }
                frame.ip += 4;
                if (stack_.size() < count) { runtimeError(loc, "Stack underflow building tuple."); break; }
                TuplePtr tup = allocateTuple(count, loc);
                if (!tup) break;
                tup->resize(count);
                for (std::uint32_t i = count; i > 0; --i) (*tup)[i - 1] = pop();
                push(Value::makeTuple(std::move(tup)));
                break;
            }
            case OpCode::BuildStruct: {
                std::uint32_t typeId = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, typeId)) { runtimeError(loc, "Truncated operand on BUILD_STRUCT."); break; }
                frame.ip += 4;
                StructRuntimeInfoPtr info = findStructRuntimeInfo(typeId);
                if (!info) { runtimeError(loc, "Unknown struct type id " + std::to_string(typeId) + "."); break; }
                std::size_t fieldCount = info->fieldNames.size();
                if (stack_.size() < fieldCount) { runtimeError(loc, "Stack underflow building struct."); break; }
                StructPtr st = allocateStruct(info, fieldCount, loc);
                if (!st) break;
                for (std::size_t i = fieldCount; i > 0; --i) st->fields[i - 1] = pop();
                push(Value::makeStruct(std::move(st)));
                break;
            }
            case OpCode::LoadField: {
                std::uint32_t nameIdx = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, nameIdx)) { runtimeError(loc, "Truncated operand on LOAD_FIELD."); break; }
                frame.ip += 4;
                if (nameIdx >= chunk.constants.size() || !chunk.constants[nameIdx].isString()) {
                    runtimeError(loc, "Invalid field name constant.");
                    break;
                }
                if (stack_.empty()) { runtimeError(loc, "Stack underflow on LOAD_FIELD."); break; }
                const std::string& fieldName = chunk.constants[nameIdx].asString();
                Value target = pop();
                if (target.isStruct() && target.asStruct() && target.asStruct()->info) {
                    const auto& info = *target.asStruct()->info;
                    auto fit = info.fieldIndex.find(fieldName);
                    if (fit != info.fieldIndex.end() && fit->second < target.asStruct()->fields.size()) {
                        push(target.asStruct()->fields[fit->second]);
                        break;
                    }
                    auto mit = info.methodFnIndices.find(fieldName);
                    if (mit != info.methodFnIndices.end()) {
                        ClosurePtr methodClosure = allocateClosure(mit->second, 0, loc);
                        if (!methodClosure) break;
                        BoundMethodPtr bm = allocateBoundMethod(std::move(target), std::move(methodClosure), loc);
                        if (!bm) break;
                        push(Value::makeBoundMethod(std::move(bm)));
                        break;
                    }
                    catchableError(loc, "Struct '" + info.name + "' has no field or method '" + fieldName + "'.");
                    break;
                }
                if (target.isDict() && target.asDict()) {
                    DictKey dk;
                    std::string err;
                    DictKey::fromValue(Value::makeString(fieldName), dk, err);
                    const Value* found = target.asDict()->find(dk);
                    if (!found) {
                        catchableError(loc, "Key '" + fieldName + "' not found in dictionary.");
                        break;
                    }
                    push(*found);
                    break;
                }
                catchableError(loc, "Cannot access field '" + fieldName + "' on value of type '" + target.typeName() + "'.");
                break;
            }
            case OpCode::StoreField: {
                std::uint32_t nameIdx = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, nameIdx)) { runtimeError(loc, "Truncated operand on STORE_FIELD."); break; }
                frame.ip += 4;
                if (nameIdx >= chunk.constants.size() || !chunk.constants[nameIdx].isString()) {
                    runtimeError(loc, "Invalid field name constant.");
                    break;
                }
                if (stack_.size() < 2) { runtimeError(loc, "Stack underflow on STORE_FIELD."); break; }
                const std::string& fieldName = chunk.constants[nameIdx].asString();
                Value val = pop();
                Value target = pop();
                if (target.isStruct() && target.asStruct() && target.asStruct()->info) {
                    const auto& info = *target.asStruct()->info;
                    auto fit = info.fieldIndex.find(fieldName);
                    if (fit == info.fieldIndex.end() || fit->second >= target.asStruct()->fields.size()) {
                        catchableError(loc, "Struct '" + info.name + "' has no mutable field '" + fieldName + "'.");
                        break;
                    }
                    target.asStruct()->fields[fit->second] = val;
                    push(std::move(val));
                    break;
                }
                if (target.isDict() && target.asDict()) {
                    DictKey dk;
                    std::string err;
                    Value keyVal = Value::makeString(fieldName);
                    DictKey::fromValue(keyVal, dk, err);
                    auto& dict = *target.asDict();
                    if (!dict.contains(dk)) {
                        std::size_t addBytes = satAdd(
                            sizeof(std::pair<Value, Value>) + sizeof(DictKey) + sizeof(std::size_t) + sizeof(void*),
                            fieldName.size());
                        if (!ensureMemoryAvailable(addBytes, loc)) break;
                        allocationCreditBytes_ = satAdd(allocationCreditBytes_, addBytes);
                    }
                    dict.set(dk, std::move(keyVal), val);
                    push(std::move(val));
                    break;
                }
                catchableError(loc, "Cannot assign field '" + fieldName + "' on value of type '" + target.typeName() + "'.");
                break;
            }
            case OpCode::MakeEnum: {
                std::uint32_t enumTypeId = 0, variantIdx = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, enumTypeId) ||
                    !chunk.readU32Checked(frame.ip + 4, variantIdx)) {
                    runtimeError(loc, "Truncated operand on MAKE_ENUM.");
                    break;
                }
                frame.ip += 8;
                const EnumMeta* em = program.findEnumMeta(enumTypeId);
                EnumValueData ev;
                ev.typeId = enumTypeId;
                ev.variantIndex = variantIdx;
                if (em) {
                    ev.typeName = em->name;
                    if (variantIdx < em->variantNames.size()) ev.variantName = em->variantNames[variantIdx];
                }
                push(Value::makeEnum(std::move(ev)));
                break;
            }
            case OpCode::CheckType: {
                std::uint32_t descIdx = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, descIdx)) { runtimeError(loc, "Truncated operand on CHECK_TYPE."); break; }
                frame.ip += 4;
                if (stack_.empty()) { runtimeError(loc, "Stack underflow on CHECK_TYPE."); break; }
                if (descIdx >= program.types.size()) { runtimeError(loc, "Invalid type descriptor index."); break; }
                const Value& v = peek(0);
                const auto& desc = program.types[descIdx];
                bool ok = valueMatchesTypeDesc(program, v, descIdx) || (desc.kind == TypeKind::Float && v.isInt());
                if (!ok) {
                    catchableError(loc, "Runtime type error: expected '" +
                                        formatTypeDescName(program, descIdx) +
                                        "', got '" + v.typeName() + "'.");
                }
                break;
            }
            case OpCode::IsType: {
                std::uint32_t descIdx = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, descIdx)) { runtimeError(loc, "Truncated operand on IS_TYPE."); break; }
                frame.ip += 4;
                if (stack_.empty()) { runtimeError(loc, "Stack underflow on IS_TYPE."); break; }
                if (descIdx >= program.types.size()) { runtimeError(loc, "Invalid type descriptor index."); break; }
                Value v = pop();
                push(Value::makeBool(valueMatchesTypeDesc(program, v, descIdx)));
                break;
            }
            case OpCode::CastType: {
                std::uint32_t descIdx = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, descIdx)) { runtimeError(loc, "Truncated operand on CAST_TYPE."); break; }
                frame.ip += 4;
                if (stack_.empty()) { runtimeError(loc, "Stack underflow on CAST_TYPE."); break; }
                if (descIdx >= program.types.size()) { runtimeError(loc, "Invalid type descriptor index."); break; }
                const auto& desc = program.types[descIdx];
                Value v = pop();
                if (desc.kind == TypeKind::Float && v.isInt()) {
                    push(Value::makeFloat(static_cast<double>(v.asInt())));
                    break;
                }
                if (desc.kind == TypeKind::Int && v.isFloat()) {
                    double d = v.asFloat();
                    if (!std::isfinite(d) || d < static_cast<double>(std::numeric_limits<std::int64_t>::min()) ||
                        d >= static_cast<double>(std::numeric_limits<std::int64_t>::max())) {
                        catchableError(loc, "Cannot cast float value out of int range.");
                        break;
                    }
                    push(Value::makeInt(static_cast<std::int64_t>(d)));
                    break;
                }
                if (valueMatchesTypeDesc(program, v, descIdx)) {
                    push(std::move(v));
                    break;
                }
                catchableError(loc, "Cast failed: cannot cast value of type '" + v.typeName() +
                                    "' to '" + formatTypeDescName(program, descIdx) + "'.");
                break;
            }
            case OpCode::JumpIfNull: {
                std::uint32_t targetIp = 0;
                if (!chunk.readU32Checked(frame.ip, targetIp) || targetIp >= chunk.code.size()) {
                    runtimeError(currentLocation(program, frame, opIp), "Invalid jump target on JUMP_IF_NULL.");
                    break;
                }
                frame.ip += 4;
                if (stack_.empty()) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on JUMP_IF_NULL."); break; }
                if (peek(0).isNull()) frame.ip = targetIp;
                break;
            }
            case OpCode::JumpIfNotNull: {
                std::uint32_t targetIp = 0;
                if (!chunk.readU32Checked(frame.ip, targetIp) || targetIp >= chunk.code.size()) {
                    runtimeError(currentLocation(program, frame, opIp), "Invalid jump target on JUMP_IF_NOT_NULL.");
                    break;
                }
                frame.ip += 4;
                if (stack_.empty()) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on JUMP_IF_NOT_NULL."); break; }
                if (!peek(0).isNull()) frame.ip = targetIp;
                break;
            }
            case OpCode::JumpIfNotUnset: {
                std::uint32_t slot = 0, targetIp = 0;
                if (!chunk.readU32Checked(frame.ip, slot) ||
                    !chunk.readU32Checked(frame.ip + 4, targetIp) ||
                    targetIp >= chunk.code.size()) {
                    runtimeError(currentLocation(program, frame, opIp), "Invalid operand on JUMP_IF_NOT_UNSET.");
                    break;
                }
                frame.ip += 8;
                if (slot >= frame.locals.size()) {
                    runtimeError(currentLocation(program, frame, opIp), "Local slot out of range on JUMP_IF_NOT_UNSET.");
                    break;
                }
                if (!frame.locals[slot].isUnset()) {
                    frame.ip = targetIp;
                }
                break;
            }
            case OpCode::BuildRange: {
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (stack_.size() < 2) { runtimeError(loc, "Stack underflow on BUILD_RANGE."); break; }
                Value endVal = pop(), startVal = pop();
                if (!startVal.isInt() || !endVal.isInt()) {
                    catchableError(loc, "Range bounds must be integers.");
                    break;
                }
                push(Value::makeRange(startVal.asInt(), endVal.asInt()));
                break;
            }
            case OpCode::Yield: {
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (stack_.empty()) { runtimeError(loc, "Stack underflow on YIELD."); break; }
                if (!frame.activeGenerator) {
                    runtimeError(loc, "Cannot execute YIELD outside of a generator function.");
                    break;
                }
                Value yielded = pop();
                std::size_t frameIdx = frames_.size() - 1;
                GeneratorPtr gen = frame.activeGenerator;
                suspendFrameToGenerator(frameIdx, gen);
                frames_.pop_back();
                lastReturnValue_ = std::move(yielded);
                generatorYielded_ = true;
                return true;
            }
            case OpCode::Await: {
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (stack_.empty()) { runtimeError(loc, "Stack underflow on AWAIT."); break; }
                Value awaited = pop();
                if (!awaited.isTask() || !awaited.asTask()) {
                    push(std::move(awaited));
                    break;
                }
                TaskPtr target = awaited.asTask();
                if (target->state == TaskState::Completed) {
                    push(target->result);
                    break;
                }
                if (target->state == TaskState::Failed) {
                    raiseException(target->errorValue, loc,
                                   target->errorMessage.empty() ? "Task failed." : target->errorMessage);
                    break;
                }
                if (target->state == TaskState::Cancelled) {
                    catchableError(loc, target->errorMessage.empty() ? "Task was cancelled." : target->errorMessage);
                    break;
                }
                if (frame.activeTask && frame.activeGenerator) {
                    if (target == frame.activeTask) {
                        catchableError(loc, "Task cannot await itself (deadlock).");
                        break;
                    }
                    std::size_t frameIdx = frames_.size() - 1;
                    TaskPtr currentTask = frame.activeTask;
                    GeneratorPtr currentCoro = frame.activeGenerator;
                    currentTask->waitingOn = target;
                    target->waiters.push_back(currentTask);
                    suspendFrameToGenerator(frameIdx, currentCoro);
                    frames_.pop_back();
                    generatorYielded_ = true;
                    return true;
                }
                if (!pumpTaskSchedulerUntil(program, target, loc)) {
                    break;
                }
                if (target->state == TaskState::Completed) {
                    push(target->result);
                } else if (target->state == TaskState::Failed) {
                    raiseException(target->errorValue, loc,
                                   target->errorMessage.empty() ? "Task failed." : target->errorMessage);
                } else {
                    catchableError(loc, target->errorMessage.empty() ? "Task was cancelled." : target->errorMessage);
                }
                break;
            }
            case OpCode::IterStep: {
                std::uint32_t iterSlot = 0, idxSlot = 0, outSlot = 0, doneIp = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, iterSlot) ||
                    !chunk.readU32Checked(frame.ip + 4, idxSlot) ||
                    !chunk.readU32Checked(frame.ip + 8, outSlot) ||
                    !chunk.readU32Checked(frame.ip + 12, doneIp) ||
                    doneIp >= chunk.code.size()) {
                    runtimeError(loc, "Invalid operand on ITER_STEP.");
                    break;
                }
                frame.ip += 16;
                if (iterSlot >= frame.locals.size() || idxSlot >= frame.locals.size() || outSlot >= frame.locals.size()) {
                    runtimeError(loc, "Local slot out of range on ITER_STEP.");
                    break;
                }
                Value iterVal = frame.locals[iterSlot];
                std::int64_t idx = frame.locals[idxSlot].isInt() ? frame.locals[idxSlot].asInt() : 0;

                if (iterVal.isArray() && iterVal.asArray()) {
                    const auto& vec = *iterVal.asArray();
                    if (idx < 0 || static_cast<std::size_t>(idx) >= vec.size()) {
                        frame.ip = doneIp;
                    } else {
                        frame.locals[outSlot] = vec[static_cast<std::size_t>(idx)];
                        frame.locals[idxSlot] = Value::makeInt(idx + 1);
                    }
                } else if (iterVal.isTuple() && iterVal.asTuple()) {
                    const auto& vec = *iterVal.asTuple();
                    if (idx < 0 || static_cast<std::size_t>(idx) >= vec.size()) {
                        frame.ip = doneIp;
                    } else {
                        frame.locals[outSlot] = vec[static_cast<std::size_t>(idx)];
                        frame.locals[idxSlot] = Value::makeInt(idx + 1);
                    }
                } else if (iterVal.isString()) {
                    const auto& s = iterVal.asString();
                    std::size_t byteStart = 0, byteLen = 0;
                    if (idx < 0 || !utf8CodepointSpanAt(s, static_cast<std::size_t>(idx), byteStart, byteLen)) {
                        frame.ip = doneIp;
                    } else {
                        frame.locals[outSlot] = Value::makeString(s.substr(byteStart, byteLen));
                        frame.locals[idxSlot] = Value::makeInt(idx + 1);
                    }
                } else if (iterVal.isDict() && iterVal.asDict()) {
                    const auto& entries = iterVal.asDict()->entries;
                    if (idx < 0 || static_cast<std::size_t>(idx) >= entries.size()) {
                        frame.ip = doneIp;
                    } else {
                        frame.locals[outSlot] = entries[static_cast<std::size_t>(idx)].first;
                        frame.locals[idxSlot] = Value::makeInt(idx + 1);
                    }
                } else if (iterVal.isRange()) {
                    const auto r = iterVal.asRange();
                    std::int64_t current = 0;
                    if (!checkedAdd(r.start, idx, current) || current >= r.end) {
                        frame.ip = doneIp;
                    } else {
                        frame.locals[outSlot] = Value::makeInt(current);
                        frame.locals[idxSlot] = Value::makeInt(idx + 1);
                    }
                } else if (iterVal.isGenerator() && iterVal.asGenerator()) {
                    Value yielded;
                    int rc = stepGenerator(program, iterVal.asGenerator(), loc, false, Value::makeNull(), false, yielded);
                    if (rc == 1) {
                        frames_.back().locals[outSlot] = std::move(yielded);
                    } else if (rc == 0) {
                        frames_.back().ip = doneIp;
                    } else if (!hadError_) {
                        raiseException(generatorErrorValue_, loc, generatorErrorMessage_);
                    }
                } else {
                    catchableError(loc, "'for ... in' expects an array, tuple, string, dict, range, or generator, got '" +
                                        iterVal.typeName() + "'.");
                }
                break;
            }
            case OpCode::UnpackTuple: {
                std::uint32_t expectedLen = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, expectedLen)) { runtimeError(loc, "Truncated operand on UNPACK_TUPLE."); break; }
                frame.ip += 4;
                if (stack_.empty()) { runtimeError(loc, "Stack underflow on UNPACK_TUPLE."); break; }
                const Value& v = peek(0);
                std::size_t actual = 0;
                if (v.isTuple() && v.asTuple()) actual = v.asTuple()->size();
                else if (v.isArray() && v.asArray()) actual = v.asArray()->size();
                else { catchableError(loc, "Cannot unpack value of type '" + v.typeName() + "' as tuple."); break; }
                if (actual != expectedLen) {
                    catchableError(loc, "Tuple destructuring length mismatch: expected " +
                                        std::to_string(expectedLen) + ", got " + std::to_string(actual) + ".");
                }
                break;
            }
            case OpCode::UnpackArray: {
                std::uint32_t expectedLen = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, expectedLen)) { runtimeError(loc, "Truncated operand on UNPACK_ARRAY."); break; }
                frame.ip += 4;
                if (stack_.empty()) { runtimeError(loc, "Stack underflow on UNPACK_ARRAY."); break; }
                const Value& v = peek(0);
                std::size_t actual = 0;
                if (v.isArray() && v.asArray()) actual = v.asArray()->size();
                else if (v.isTuple() && v.asTuple()) actual = v.asTuple()->size();
                else { catchableError(loc, "Cannot unpack value of type '" + v.typeName() + "' as array."); break; }
                if (actual != expectedLen) {
                    catchableError(loc, "Array destructuring length mismatch: expected " +
                                        std::to_string(expectedLen) + ", got " + std::to_string(actual) + ".");
                }
                break;
            }
            case OpCode::UnpackCheckStruct: {
                std::uint32_t typeId = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, typeId)) { runtimeError(loc, "Truncated operand on UNPACK_CHECK_STRUCT."); break; }
                frame.ip += 4;
                if (stack_.empty()) { runtimeError(loc, "Stack underflow on UNPACK_CHECK_STRUCT."); break; }
                const Value& v = peek(0);
                if (!v.isStruct() || !v.asStruct() || !v.asStruct()->info ||
                    v.asStruct()->info->typeId != typeId) {
                    catchableError(loc, "Struct destructuring type mismatch (got '" + v.typeName() + "').");
                }
                break;
            }
            case OpCode::MatchEnum: {
                std::uint32_t enumTypeId = 0, variantIdx = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, enumTypeId) ||
                    !chunk.readU32Checked(frame.ip + 4, variantIdx)) {
                    runtimeError(loc, "Truncated operand on MATCH_ENUM.");
                    break;
                }
                frame.ip += 8;
                if (stack_.empty()) { runtimeError(loc, "Stack underflow on MATCH_ENUM."); break; }
                const Value& v = peek(0);
                push(Value::makeBool(v.isEnum() && v.asEnum().typeId == enumTypeId && v.asEnum().variantIndex == variantIdx));
                break;
            }
            case OpCode::MatchStruct: {
                std::uint32_t typeId = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, typeId)) { runtimeError(loc, "Truncated operand on MATCH_STRUCT."); break; }
                frame.ip += 4;
                if (stack_.empty()) { runtimeError(loc, "Stack underflow on MATCH_STRUCT."); break; }
                const Value& v = peek(0);
                push(Value::makeBool(v.isStruct() && v.asStruct() && v.asStruct()->info && v.asStruct()->info->typeId == typeId));
                break;
            }
            case OpCode::MatchTupleLen: {
                std::uint32_t expected = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, expected)) { runtimeError(loc, "Truncated operand on MATCH_TUPLE_LEN."); break; }
                frame.ip += 4;
                if (stack_.empty()) { runtimeError(loc, "Stack underflow on MATCH_TUPLE_LEN."); break; }
                const Value& v = peek(0);
                push(Value::makeBool(v.isTuple() && v.asTuple() && v.asTuple()->size() == expected));
                break;
            }
            case OpCode::MatchArrayLen: {
                std::uint32_t expected = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, expected)) { runtimeError(loc, "Truncated operand on MATCH_ARRAY_LEN."); break; }
                frame.ip += 4;
                if (stack_.empty()) { runtimeError(loc, "Stack underflow on MATCH_ARRAY_LEN."); break; }
                const Value& v = peek(0);
                push(Value::makeBool(v.isArray() && v.asArray() && v.asArray()->size() == expected));
                break;
            }
            case OpCode::MatchDictHasKey: {
                std::uint32_t keyIdx = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, keyIdx)) { runtimeError(loc, "Truncated operand on MATCH_DICT_HAS_KEY."); break; }
                frame.ip += 4;
                if (stack_.empty()) { runtimeError(loc, "Stack underflow on MATCH_DICT_HAS_KEY."); break; }
                if (keyIdx >= chunk.constants.size()) { runtimeError(loc, "Invalid key constant index."); break; }
                const Value& v = peek(0);
                if (!v.isDict() || !v.asDict()) {
                    push(Value::makeBool(false));
                    break;
                }
                DictKey dk;
                std::string err;
                if (!DictKey::fromValue(chunk.constants[keyIdx], dk, err)) {
                    push(Value::makeBool(false));
                    break;
                }
                push(Value::makeBool(v.asDict()->contains(dk)));
                break;
            }
            case OpCode::TupleGet: {
                std::uint32_t idx = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, idx)) { runtimeError(loc, "Truncated operand on TUPLE_GET."); break; }
                frame.ip += 4;
                if (stack_.empty()) { runtimeError(loc, "Stack underflow on TUPLE_GET."); break; }
                Value target = pop();
                if (target.isTuple() && target.asTuple()) {
                    const auto& vec = *target.asTuple();
                    if (idx >= vec.size()) {
                        catchableError(loc, "Tuple index " + std::to_string(idx) + " out of bounds.");
                        break;
                    }
                    push(vec[idx]);
                } else if (target.isArray() && target.asArray()) {
                    const auto& vec = *target.asArray();
                    if (idx >= vec.size()) {
                        catchableError(loc, "Array index " + std::to_string(idx) + " out of bounds.");
                        break;
                    }
                    push(vec[idx]);
                } else {
                    catchableError(loc, "Cannot index value of type '" + target.typeName() + "' as tuple.");
                }
                break;
            }
            case OpCode::BuildDict: {
                std::uint32_t count = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, count)) { runtimeError(loc, "Truncated operand on BUILD_DICT."); break; }
                frame.ip += 4;
                if (stack_.size() < satMul(count, 2)) { runtimeError(loc, "Stack underflow building dictionary."); break; }
                constexpr std::size_t kPerEntryMeta =
                    sizeof(std::pair<Value, Value>) + sizeof(DictKey) + sizeof(std::size_t) + sizeof(void*);
                std::size_t entryBytes = satMul(count, kPerEntryMeta);
                for (std::uint32_t i = 0; i < count; ++i) {
                    const Value& k = stack_[stack_.size() - 2 * static_cast<std::size_t>(i) - 2];
                    if (k.isString()) entryBytes = satAdd(entryBytes, k.asString().size());
                }
                if (!ensureMemoryAvailable(satAdd(sizeof(DictData), entryBytes), loc)) break;
                DictPtr dict = allocateDict(loc);
                if (!dict) break;
                std::vector<std::pair<Value, Value>> pairs(count);
                for (std::uint32_t i = count; i > 0; --i) {
                    pairs[i - 1].second = pop();
                    pairs[i - 1].first = pop();
                }
                for (auto& [k, v] : pairs) {
                    DictKey dk;
                    std::string keyErr;
                    if (!DictKey::fromValue(k, dk, keyErr)) {
                        catchableError(loc, keyErr);
                        dict.reset();
                        break;
                    }
                    dict->set(dk, std::move(k), std::move(v));
                }
                if (dict) {
                    allocationCreditBytes_ = satAdd(allocationCreditBytes_, entryBytes);
                    push(Value::makeDict(std::move(dict)));
                }
                break;
            }
            case OpCode::IndexGet: {
                if (stack_.size() < 2) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on indexing."); break; }
                Value idxVal = pop(), target = pop();
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (target.isArray()) {
                    if (!idxVal.isInt()) { catchableError(loc, "Index must be an integer, got '" + idxVal.typeName() + "'."); break; }
                    std::int64_t idx = idxVal.asInt();
                    const auto& vec = *target.asArray();
                    if (idx < 0 || static_cast<std::size_t>(idx) >= vec.size()) {
                        catchableError(loc, "Array index " + std::to_string(idx) + " out of bounds for array of length " + std::to_string(vec.size()) + ".");
                        break;
                    }
                    push(vec[static_cast<std::size_t>(idx)]);
                } else if (target.isTuple()) {
                    if (!idxVal.isInt()) { catchableError(loc, "Tuple index must be an integer, got '" + idxVal.typeName() + "'."); break; }
                    std::int64_t idx = idxVal.asInt();
                    const auto& vec = *target.asTuple();
                    if (idx < 0 || static_cast<std::size_t>(idx) >= vec.size()) {
                        catchableError(loc, "Tuple index " + std::to_string(idx) + " out of bounds for tuple of length " + std::to_string(vec.size()) + ".");
                        break;
                    }
                    push(vec[static_cast<std::size_t>(idx)]);
                } else if (target.isString()) {
                    if (!idxVal.isInt()) { catchableError(loc, "Index must be an integer, got '" + idxVal.typeName() + "'."); break; }
                    std::int64_t idx = idxVal.asInt();
                    const auto& s = target.asString();
                    std::size_t cpLen = utf8CodepointLength(s), byteStart = 0, byteLen = 0;
                    if (idx < 0 || static_cast<std::size_t>(idx) >= cpLen ||
                        !utf8CodepointSpanAt(s, static_cast<std::size_t>(idx), byteStart, byteLen)) {
                        catchableError(loc, "String index " + std::to_string(idx) + " out of bounds for string of length " + std::to_string(cpLen) + ".");
                        break;
                    }
                    push(Value::makeString(s.substr(byteStart, byteLen)));
                } else if (target.isDict()) {
                    DictKey dk;
                    std::string keyErr;
                    if (!DictKey::fromValue(idxVal, dk, keyErr)) { catchableError(loc, keyErr); break; }
                    const Value* found = target.asDict()->find(dk);
                    if (!found) { catchableError(loc, "Key '" + idxVal.toString() + "' not found in dictionary."); break; }
                    push(*found);
                } else {
                    catchableError(loc, "Cannot index value of type '" + target.typeName() + "'.");
                }
                break;
            }
            case OpCode::IndexSet: {
                if (stack_.size() < 3) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on index assignment."); break; }
                Value val = pop(), idxVal = pop(), target = pop();
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (target.isArray()) {
                    if (!idxVal.isInt()) { catchableError(loc, "Array index must be an integer, got '" + idxVal.typeName() + "'."); break; }
                    std::int64_t idx = idxVal.asInt();
                    auto& vec = *target.asArray();
                    if (idx < 0 || static_cast<std::size_t>(idx) >= vec.size()) {
                        catchableError(loc, "Array index " + std::to_string(idx) + " out of bounds for array of length " + std::to_string(vec.size()) + ".");
                        break;
                    }
                    vec[static_cast<std::size_t>(idx)] = val;
                    push(std::move(val));
                } else if (target.isDict()) {
                    DictKey dk;
                    std::string keyErr;
                    if (!DictKey::fromValue(idxVal, dk, keyErr)) { catchableError(loc, keyErr); break; }
                    auto& dict = *target.asDict();
                    if (!dict.contains(dk)) {
                        std::size_t keyStrBytes = idxVal.isString() ? idxVal.asString().size() : 0;
                        std::size_t addBytes = satAdd(
                            sizeof(std::pair<Value, Value>) + sizeof(DictKey) + sizeof(std::size_t) + sizeof(void*),
                            keyStrBytes);
                        if (!ensureMemoryAvailable(addBytes, loc)) break;
                        allocationCreditBytes_ = satAdd(allocationCreditBytes_, addBytes);
                    }
                    dict.set(dk, std::move(idxVal), val);
                    push(std::move(val));
                } else {
                    catchableError(loc, "Cannot assign by index to value of type '" + target.typeName() + "'.");
                }
                break;
            }
            case OpCode::IterLen: {
                if (stack_.empty()) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on iterator."); break; }
                Value target = pop();
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (target.isArray()) push(Value::makeInt(static_cast<std::int64_t>(target.asArray()->size())));
                else if (target.isTuple()) push(Value::makeInt(static_cast<std::int64_t>(target.asTuple()->size())));
                else if (target.isString()) push(Value::makeInt(static_cast<std::int64_t>(utf8CodepointLength(target.asString()))));
                else if (target.isDict()) push(Value::makeInt(static_cast<std::int64_t>(target.asDict()->entries.size())));
                else catchableError(loc, "'for ... in' expects an array, tuple, string, or dict, got '" + target.typeName() + "'.");
                break;
            }
            case OpCode::IterGet: {
                if (stack_.size() < 2) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on ITER_GET."); break; }
                Value idxVal = pop(), target = pop();
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!idxVal.isInt()) { runtimeError(loc, "Iterator index must be an integer."); break; }
                std::int64_t idx = idxVal.asInt();
                if (target.isArray()) {
                    const auto& vec = *target.asArray();
                    if (idx < 0 || static_cast<std::size_t>(idx) >= vec.size()) { catchableError(loc, "Iterator index out of bounds."); break; }
                    push(vec[static_cast<std::size_t>(idx)]);
                } else if (target.isTuple()) {
                    const auto& vec = *target.asTuple();
                    if (idx < 0 || static_cast<std::size_t>(idx) >= vec.size()) { catchableError(loc, "Iterator tuple index out of bounds."); break; }
                    push(vec[static_cast<std::size_t>(idx)]);
                } else if (target.isString()) {
                    const auto& s = target.asString();
                    std::size_t byteStart = 0, byteLen = 0;
                    if (idx < 0 || !utf8CodepointSpanAt(s, static_cast<std::size_t>(idx), byteStart, byteLen)) {
                        catchableError(loc, "Iterator string index out of bounds.");
                        break;
                    }
                    push(Value::makeString(s.substr(byteStart, byteLen)));
                } else if (target.isDict()) {
                    const auto& entries = target.asDict()->entries;
                    if (idx < 0 || static_cast<std::size_t>(idx) >= entries.size()) { catchableError(loc, "Iterator dictionary index out of bounds."); break; }
                    push(entries[static_cast<std::size_t>(idx)].first);
                } else {
                    catchableError(loc, "'for ... in' expects an array, tuple, string, or dict.");
                }
                break;
            }
            case OpCode::Closure: {
                std::uint32_t fnIdx = 0, upCount = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, fnIdx) || !chunk.readU32Checked(frame.ip + 4, upCount)) {
                    runtimeError(loc, "Truncated operand on CLOSURE.");
                    break;
                }
                frame.ip += 8;
                if (fnIdx >= program.functions.size()) { runtimeError(loc, "Invalid function index in CLOSURE."); break; }
                if (upCount > (chunk.code.size() - frame.ip) / 5) {
                    runtimeError(loc, "Truncated upvalue descriptor list in CLOSURE.");
                    break;
                }
                ClosurePtr closure = allocateClosure(fnIdx, upCount, loc);
                if (!closure) break;
                std::size_t curFrameIdx = frames_.size() - 1;
                bool ok = true;
                for (std::uint32_t i = 0; i < upCount; ++i) {
                    std::uint8_t isLocal = chunk.code[frame.ip++];
                    std::uint32_t slot = 0;
                    chunk.readU32Checked(frame.ip, slot);
                    frame.ip += 4;
                    if (isLocal != 0) {
                        if (slot >= frames_[curFrameIdx].locals.size()) {
                            runtimeError(loc, "Local upvalue capture slot out of range.");
                            ok = false;
                            break;
                        }
                        closure->upvalues.push_back(captureUpvalue(curFrameIdx, slot));
                    } else {
                        if (!frames_[curFrameIdx].closure || slot >= frames_[curFrameIdx].closure->upvalues.size()) {
                            runtimeError(loc, "Parent upvalue capture slot out of range.");
                            ok = false;
                            break;
                        }
                        closure->upvalues.push_back(frames_[curFrameIdx].closure->upvalues[slot]);
                    }
                }
                if (ok) push(Value::makeClosure(std::move(closure)));
                break;
            }
            case OpCode::Jump: {
                std::uint32_t targetIp = 0;
                if (!chunk.readU32Checked(frame.ip, targetIp) || targetIp >= chunk.code.size()) {
                    runtimeError(currentLocation(program, frame, opIp), "Invalid jump target on JUMP.");
                    break;
                }
                frame.ip = targetIp;
                break;
            }
            case OpCode::JumpIfFalse: {
                std::uint32_t targetIp = 0;
                if (!chunk.readU32Checked(frame.ip, targetIp) || targetIp >= chunk.code.size()) {
                    runtimeError(currentLocation(program, frame, opIp), "Invalid jump target on JUMP_IF_FALSE.");
                    break;
                }
                frame.ip += 4;
                if (stack_.empty()) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on JUMP_IF_FALSE."); break; }
                Value cond = pop();
                if (!cond.isTruthy()) frame.ip = targetIp;
                break;
            }
            case OpCode::JumpIfTrue: {
                std::uint32_t targetIp = 0;
                if (!chunk.readU32Checked(frame.ip, targetIp) || targetIp >= chunk.code.size()) {
                    runtimeError(currentLocation(program, frame, opIp), "Invalid jump target on JUMP_IF_TRUE.");
                    break;
                }
                frame.ip += 4;
                if (stack_.empty()) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on JUMP_IF_TRUE."); break; }
                Value cond = pop();
                if (cond.isTruthy()) frame.ip = targetIp;
                break;
            }
            case OpCode::PushTry: {
                std::uint32_t catchIp = 0, closeSlot = 0;
                if (!chunk.readU32Checked(frame.ip, catchIp) ||
                    !chunk.readU32Checked(frame.ip + 4, closeSlot) ||
                    catchIp >= chunk.code.size()) {
                    runtimeError(currentLocation(program, frame, opIp), "Invalid operand on PUSH_TRY.");
                    break;
                }
                frame.ip += 8;
                tryHandlers_.push_back(TryHandler{frames_.size() - 1, catchIp, stack_.size(), closeSlot});
                break;
            }
            case OpCode::PopTry:
                if (!tryHandlers_.empty() && tryHandlers_.back().frameIndex == frames_.size() - 1) {
                    tryHandlers_.pop_back();
                }
                break;
            case OpCode::Throw: {
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (stack_.empty()) { runtimeError(loc, "Stack underflow on THROW."); break; }
                Value thrown = pop();
                raiseException(thrown, loc, "Uncaught exception: " + thrown.toString());
                break;
            }
            case OpCode::Call: {
                std::uint32_t argc = 0;
                SourceLocation loc = currentLocation(program, frame, opIp);
                if (!chunk.readU32Checked(frame.ip, argc)) { runtimeError(loc, "Truncated operand on CALL."); break; }
                frame.ip += 4;
                if (stack_.size() < satAdd(argc, 1)) { runtimeError(loc, "Stack underflow during function call."); break; }

                std::vector<Value> args(argc);
                for (std::uint32_t i = argc; i > 0; --i) args[i - 1] = pop();
                Value callee = pop();

                if (callee.isBoundMethod()) {
                    const auto& bm = callee.asBoundMethod();
                    if (!bm || !bm->method) { runtimeError(loc, "Invalid bound method."); break; }
                    args.insert(args.begin(), bm->receiver);
                    callee = Value::makeClosure(bm->method);
                    argc = static_cast<std::uint32_t>(args.size());
                }

                if (callee.isNative()) {
                    std::size_t builtinIdx = callee.asNativeIndex();
                    const auto& list = StdLib::builtins();
                    if (builtinIdx >= list.size()) { runtimeError(loc, "Invalid built-in function index."); break; }
                    const auto& spec = list[builtinIdx];
                    if (argc < spec.minArgs || argc > spec.maxArgs) {
                        catchableError(loc, "Built-in '" + spec.name + "' called with invalid argument count (" + std::to_string(argc) + ").");
                        break;
                    }
                    struct NativeStackGuard {
                        std::deque<NativeCallState>& stack;
                        explicit NativeStackGuard(std::deque<NativeCallState>& s, const std::vector<Value>* a)
                            : stack(s) {
                            stack.push_back(NativeCallState{a, {}, {}, {}, {}, {}, {}, {}, {}, {}});
                        }
                        ~NativeStackGuard() noexcept { stack.pop_back(); }
                    };
                    NativeContext ctx{
                        out_, in_, "", false,
                        [this, &loc, &ctx](std::size_t reserveCount) -> ArrayPtr {
                            ArrayPtr arr = allocateArray(reserveCount, loc, false);
                            if (!arr) ctx.setError(hadError_ ? "Out of memory (allocation failed)." : memoryLimitMessage(), true);
                            return arr;
                        },
                        [this, &loc, &ctx]() -> DictPtr {
                            DictPtr dict = allocateDict(loc, false);
                            if (!dict) ctx.setError(hadError_ ? "Out of memory (allocation failed)." : memoryLimitMessage(), true);
                            return dict;
                        },
                        [this, &loc, &ctx](std::size_t additionalBytes) -> bool {
                            if (!ensureMemoryAvailable(additionalBytes, loc, false)) {
                                ctx.setError(memoryLimitMessage(), true);
                                return false;
                            }
                            allocationCreditBytes_ = satAdd(allocationCreditBytes_, additionalBytes);
                            return true;
                        },
                        [this, &program, &loc, &ctx](const Value& subCallee, std::vector<Value> subArgs, Value& subOut) -> bool {
                            std::string subErr;
                            bool subFatal = false;
                            if (!invokeCallableFromNative(program, loc, subCallee, std::move(subArgs), subOut, subErr, subFatal)) {
                                if (!subErr.empty()) ctx.setError(std::move(subErr), subFatal);
                                return false;
                            }
                            return true;
                        },
                        [this, &program, &loc](const Value& subCallee,
                                               std::vector<Value> subArgs,
                                               Value& subOut,
                                               std::string& subErr,
                                               bool& subFatal) -> bool {
                            return tryInvokeCallableFromNative(program, loc, subCallee, std::move(subArgs), subOut, subErr, subFatal);
                        },
                        [&program](const Value& subCallee, std::size_t& outMin, std::size_t& outMax) -> bool {
                            if (subCallee.isNative()) {
                                const auto& bList = StdLib::builtins();
                                std::size_t idx = subCallee.asNativeIndex();
                                if (idx >= bList.size()) return false;
                                outMin = bList[idx].minArgs;
                                outMax = bList[idx].maxArgs;
                                return true;
                            }
                            if (subCallee.isFunction()) {
                                std::size_t fnIdx = subCallee.asFunctionIndex();
                                if (fnIdx >= program.functions.size()) return false;
                                const auto& tfn = program.functions[fnIdx];
                                outMin = tfn.minArity;
                                outMax = tfn.isVariadic ? StdLib::kVariadic : tfn.arity;
                                return true;
                            }
                            if (subCallee.isBoundMethod() && subCallee.asBoundMethod() && subCallee.asBoundMethod()->method) {
                                std::size_t fnIdx = subCallee.asBoundMethod()->method->functionIndex;
                                if (fnIdx >= program.functions.size()) return false;
                                const auto& tfn = program.functions[fnIdx];
                                outMin = tfn.minArity > 0 ? (tfn.minArity - 1) : 0;
                                outMax = tfn.isVariadic ? StdLib::kVariadic : (tfn.arity > 0 ? tfn.arity - 1 : 0);
                                return true;
                            }
                            return false;
                        },
                        [this, &loc, &ctx](std::vector<Value> vals) -> const std::vector<Value>& {
                            static const std::vector<Value> kEmpty;
                            std::size_t pinBytes = valueListMemoryBytes(vals);
                            if (!ensureMemoryAvailable(pinBytes, loc, false)) {
                                ctx.setError(memoryLimitMessage(), true);
                                return kEmpty;
                            }
                            allocationCreditBytes_ = satAdd(allocationCreditBytes_, pinBytes);
                            nativeCallStack_.back().pinnedLists.push_back(std::move(vals));
                            return nativeCallStack_.back().pinnedLists.back();
                        },
                        &runtime_,
                        [this](int code) {
                            runtime_.exitRequested = true;
                            runtime_.exitCode = code;
                            halted_ = true;
                        },
                        [this, &program, &loc](const GeneratorPtr& gen, Value& stepOut, std::string& stepErr, bool& stepFatal) -> int {
                            int rc = stepGenerator(program, gen, loc, false, Value::makeNull(), false, stepOut);
                            if (rc < 0) {
                                stepErr = generatorErrorMessage_;
                                stepFatal = hadError_;
                            }
                            return rc;
                        },
                        [this, &program, &loc](const TaskPtr& task, Value& waitOut, std::string& waitErr, bool& waitFatal) -> bool {
                            if (!pumpTaskSchedulerUntil(program, task, loc)) {
                                waitErr = "Async scheduler error.";
                                waitFatal = true;
                                return false;
                            }
                            if (task->state == TaskState::Completed) {
                                waitOut = task->result;
                                return true;
                            }
                            waitErr = task->errorMessage.empty() ? "Task failed." : task->errorMessage;
                            waitFatal = false;
                            return false;
                        },
                        [this](const TaskPtr& task) { cancelTask(task); },
                        {}
                    };
                    Value result;
                    {
                        NativeStackGuard guard(nativeCallStack_, &args);
                        try {
                            result = spec.fn(args, ctx);
                        } catch (const std::bad_alloc&) {
                            ctx.setError("Out of memory (allocation failed).", true);
                        }
                    }

                    if (halted_) break;
                    if (exceptionUnwound_) {
                        if (frames_.size() > minFrameCount) exceptionUnwound_ = false;
                        break;
                    }
                    if (ctx.hasError()) {
                        if (ctx.fatalError) {
                            runtimeError(loc, ctx.errorMessage);
                        } else {
                            catchableError(loc, ctx.errorMessage);
                            if (frames_.size() > minFrameCount) exceptionUnwound_ = false;
                        }
                        break;
                    }
                    push(std::move(result));
                } else if (callee.isFunction()) {
                    const ClosurePtr& closure = callee.asClosure();
                    if (!closure || closure->functionIndex >= program.functions.size()) {
                        runtimeError(loc, "Invalid function index.");
                        break;
                    }
                    std::size_t fnIndex = closure->functionIndex;
                    const FunctionObject& targetFn = program.functions[fnIndex];
                    std::vector<Value> locals;
                    std::string arityErr;
                    bool arityFatal = false;
                    if (!prepareFunctionLocals(targetFn, args, locals, loc, arityErr, arityFatal)) {
                        if (arityFatal) runtimeError(loc, arityErr);
                        else catchableError(loc, arityErr);
                        break;
                    }

                    if (targetFn.isGenerator) {
                        GeneratorPtr gen = allocateGenerator(closure, fnIndex, targetFn.localCount, loc);
                        if (!gen) break;
                        gen->locals = std::move(locals);
                        push(Value::makeGenerator(std::move(gen)));
                        break;
                    }
                    if (targetFn.isAsync) {
                        if (runtime_.policy.maxTasks > 0 && liveNonTerminalTaskCount() >= runtime_.policy.maxTasks) {
                            catchableError(loc, "Maximum concurrent task limit exceeded (limit: " +
                                                std::to_string(runtime_.policy.maxTasks) + ").");
                            break;
                        }
                        GeneratorPtr coro = allocateGenerator(closure, fnIndex, targetFn.localCount, loc);
                        if (!coro) break;
                        coro->locals = std::move(locals);
                        TaskPtr task = allocateTask(std::move(coro), loc);
                        if (!task) break;
                        enqueueTask(task);
                        push(Value::makeTask(std::move(task)));
                        break;
                    }

                    std::size_t currentDepth = frames_.empty() ? 0 : (frames_.size() - 1);
                    if (currentDepth >= maxCallDepth_) {
                        runtimeError(loc, "Maximum function call depth exceeded (limit: " +
                                          std::to_string(maxCallDepth_) + ").");
                        break;
                    }
                    std::size_t frameBytes = satAdd(sizeof(CallFrame), satMul(targetFn.localCount, sizeof(Value)));
                    if (!ensureMemoryAvailable(frameBytes, loc)) break;
                    allocationCreditBytes_ = satAdd(allocationCreditBytes_, frameBytes);

                    CallFrame nextFrame;
                    nextFrame.functionIndex = fnIndex;
                    nextFrame.ip = 0;
                    nextFrame.stackBase = stack_.size();
                    nextFrame.closure = closure;
                    nextFrame.locals = std::move(locals);
                    frames_.push_back(std::move(nextFrame));
                } else {
                    catchableError(loc, "Value of type '" + callee.typeName() + "' is not callable.");
                }
                break;
            }
            case OpCode::Return: {
                if (stack_.empty()) { runtimeError(currentLocation(program, frame, opIp), "Stack underflow on RETURN."); break; }
                Value retVal = pop();
                std::size_t closingFrameIdx = frames_.size() - 1;
                GeneratorPtr activeGen = frame.activeGenerator;
                closeUpvalues(closingFrameIdx, 0);
                while (!tryHandlers_.empty() && tryHandlers_.back().frameIndex >= closingFrameIdx) {
                    tryHandlers_.pop_back();
                }
                std::size_t base = frame.stackBase;
                frames_.pop_back();
                stack_.resize(base);
                if (activeGen) {
                    activeGen->state = GeneratorState::Completed;
                }
                if (frames_.empty()) {
                    halted_ = true;
                } else if (frames_.size() == minFrameCount && minFrameCount > 0) {
                    lastReturnValue_ = std::move(retVal);
                    return true;
                } else {
                    push(std::move(retVal));
                }
                break;
            }
            case OpCode::Halt:
                closeUpvaluesFromFrame(0);
                tryHandlers_.clear();
                halted_ = true;
                frames_.clear();
                break;
            default:
                runtimeError(currentLocation(program, frame, opIp), "Unhandled bytecode opcode.");
                break;
        }
    }

    return !hadError_;
}

bool VirtualMachine::execute(const BytecodeProgram& program) {
    reset();
    if (program.functions.empty()) return true;

    std::string validationErr;
    if (!validateBytecode(program, StdLib::builtins().size(), validationErr)) {
        runtimeError(SourceLocation{"<bytecode>", 1, 1}, validationErr);
        return false;
    }

    struct ActiveProgramGuard {
        const BytecodeProgram*& slot;
        explicit ActiveProgramGuard(const BytecodeProgram*& s, const BytecodeProgram& p) : slot(s) {
            slot = &p;
        }
        ~ActiveProgramGuard() noexcept { slot = nullptr; }
    } programGuard(activeProgram_, program);

    try {
        populateStructRuntimeInfos(program);
        globals_.resize(program.globalCount, Value::makeNull());

        CallFrame entry;
        entry.functionIndex = 0;
        entry.ip = 0;
        entry.lastOpIp = 0;
        entry.stackBase = 0;
        entry.locals.resize(program.functions[0].localCount, Value::makeNull());
        frames_.push_back(std::move(entry));

        runExecutionLoop(program, 0);
    } catch (const std::bad_alloc&) {
        if (!hadError_) runtimeError(SourceLocation{}, "Out of memory (allocation failed).");
    }

    try {
        closeUpvaluesFromFrame(0);
    } catch (const std::bad_alloc&) {}
    tryHandlers_.clear();
    openUpvalues_.clear();
    frames_.clear();
    stack_.clear();
    nativeCallStack_.clear();
    readyTasks_.clear();
    structInfos_.clear();
    lastReturnValue_ = Value::makeNull();
    generatorErrorValue_ = Value::makeNull();
    generatorErrorMessage_.clear();
    exceptionUnwound_ = false;
    try {
        collectGarbage();
    } catch (const std::bad_alloc&) {}

    return !hadError_;
}

bool VirtualMachine::invokeGlobalFunction(const BytecodeProgram& program,
                                          const std::string& name,
                                          std::vector<Value> args,
                                          Value& outResult,
                                          std::string& outError) {
    outResult = Value::makeNull();
    outError.clear();
    if (program.functions.empty()) {
        outError = "No compiled bytecode program loaded.";
        return false;
    }
    if (globals_.size() < program.globalCount) {
        outError = "Runtime globals are not initialized; execute the program before calling functions.";
        return false;
    }
    std::size_t slot = program.globalNames.size();
    for (std::size_t i = 0; i < program.globalNames.size(); ++i) {
        if (program.globalNames[i] == name) {
            slot = i;
            break;
        }
    }
    if (slot >= program.globalNames.size() || slot >= globals_.size()) {
        outError = "Global function '" + name + "' not found.";
        return false;
    }
    const Value& callee = globals_[slot];
    if (!callee.isCallable()) {
        outError = "Global symbol '" + name + "' is not callable (type: " + callee.typeName() + ").";
        return false;
    }

    struct ActiveProgramGuard {
        const BytecodeProgram*& slot;
        explicit ActiveProgramGuard(const BytecodeProgram*& s, const BytecodeProgram& p) : slot(s) {
            slot = &p;
        }
        ~ActiveProgramGuard() noexcept { slot = nullptr; }
    } programGuard(activeProgram_, program);

    hadError_ = false;
    halted_ = false;
    exceptionUnwound_ = false;
    stepCount_ = 0;
    tryHandlers_.clear();
    frames_.clear();
    stack_.clear();
    lastReturnValue_ = Value::makeNull();
    populateStructRuntimeInfos(program);

    // Push a sentinel host frame so minFrameCount > 0 and returning from the
    // invoked MUZ function captures lastReturnValue_ without triggering <script> halt.
    CallFrame sentinelFrame;
    sentinelFrame.functionIndex = 0;
    sentinelFrame.ip = 0;
    sentinelFrame.lastOpIp = 0;
    sentinelFrame.stackBase = 0;
    frames_.push_back(std::move(sentinelFrame));

    bool fatal = false;
    bool ok = invokeCallableFromNative(program, SourceLocation{"<c-api>", 1, 1}, callee,
                                       std::move(args), outResult, outError, fatal);
    try { closeUpvaluesFromFrame(0); } catch (const std::bad_alloc&) {}
    tryHandlers_.clear();
    openUpvalues_.clear();
    frames_.clear();
    stack_.clear();
    structInfos_.clear();
    try { collectGarbage(); } catch (const std::bad_alloc&) {}
    if (!ok && outError.empty()) {
        outError = "Invocation of function '" + name + "' failed.";
    }
    return ok;
}

} // namespace muz
