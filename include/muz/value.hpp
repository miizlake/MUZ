#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace muz {

struct Value;
struct DictData;
struct ClosureData;
struct UpvalueData;
struct StructData;
struct StructRuntimeInfo;
struct BoundMethodData;
struct GeneratorData;
struct TaskData;

using ArrayData = std::vector<Value>;
using TupleData = std::vector<Value>;
using ArrayPtr = std::shared_ptr<ArrayData>;
using TuplePtr = std::shared_ptr<TupleData>;
using DictPtr = std::shared_ptr<DictData>;
using ClosurePtr = std::shared_ptr<ClosureData>;
using UpvaluePtr = std::shared_ptr<UpvalueData>;
using StructPtr = std::shared_ptr<StructData>;
using StructRuntimeInfoPtr = std::shared_ptr<const StructRuntimeInfo>;
using BoundMethodPtr = std::shared_ptr<BoundMethodData>;
using GeneratorPtr = std::shared_ptr<GeneratorData>;
using TaskPtr = std::shared_ptr<TaskData>;

enum class ValueType {
    Null,
    Bool,
    Int,
    Float,
    String,
    Array,
    Dict,
    Function,
    NativeFunction,
    Tuple,
    Struct,
    EnumValue,
    BoundMethod,
    Range,
    Generator,
    Task,
    Unset // internal sentinel for omitted optional/default parameters
};

struct NativeFnRef {
    std::size_t index = 0;
};

struct EnumValueData {
    std::size_t typeId = 0;
    std::size_t variantIndex = 0;
    std::string typeName;
    std::string variantName;
};

struct RangeValueData {
    std::int64_t start = 0;
    std::int64_t end = 0;
};

struct UnsetTag {};

struct TupleBox {
    TuplePtr ptr;
};

struct Value {
    ValueType type = ValueType::Null;
    std::variant<
        std::monostate,
        bool,
        std::int64_t,
        double,
        std::string,
        ArrayPtr,
        DictPtr,
        ClosurePtr,
        NativeFnRef,
        TupleBox,
        StructPtr,
        EnumValueData,
        BoundMethodPtr,
        RangeValueData,
        GeneratorPtr,
        TaskPtr,
        UnsetTag
    > data;

    Value() = default;

    static Value makeNull() { return Value{}; }
    static Value makeUnset();
    static Value makeBool(bool b);
    static Value makeInt(std::int64_t i);
    static Value makeFloat(double d);
    static Value makeString(std::string s);
    static Value makeArray(ArrayPtr arr);
    static Value makeTuple(TuplePtr tuple);
    static Value makeDict(DictPtr dict);
    static Value makeClosure(ClosurePtr closure);
    static Value makeFunction(std::size_t fnIndex);
    static Value makeNative(std::size_t nativeIndex);
    static Value makeStruct(StructPtr obj);
    static Value makeEnum(EnumValueData ev);
    static Value makeBoundMethod(BoundMethodPtr bm);
    static Value makeRange(std::int64_t start, std::int64_t end);
    static Value makeGenerator(GeneratorPtr gen);
    static Value makeTask(TaskPtr task);

    bool isNull() const noexcept { return type == ValueType::Null; }
    bool isUnset() const noexcept { return type == ValueType::Unset; }
    bool isBool() const noexcept { return type == ValueType::Bool; }
    bool isInt() const noexcept { return type == ValueType::Int; }
    bool isFloat() const noexcept { return type == ValueType::Float; }
    bool isNumber() const noexcept { return isInt() || isFloat(); }
    bool isString() const noexcept { return type == ValueType::String; }
    bool isArray() const noexcept { return type == ValueType::Array; }
    bool isTuple() const noexcept { return type == ValueType::Tuple; }
    bool isDict() const noexcept { return type == ValueType::Dict; }
    bool isFunction() const noexcept { return type == ValueType::Function; }
    bool isNative() const noexcept { return type == ValueType::NativeFunction; }
    bool isBoundMethod() const noexcept { return type == ValueType::BoundMethod; }
    bool isStruct() const noexcept { return type == ValueType::Struct; }
    bool isEnum() const noexcept { return type == ValueType::EnumValue; }
    bool isRange() const noexcept { return type == ValueType::Range; }
    bool isGenerator() const noexcept { return type == ValueType::Generator; }
    bool isTask() const noexcept { return type == ValueType::Task; }
    bool isCallable() const noexcept {
        return isFunction() || isNative() || isBoundMethod();
    }

    bool asBool() const noexcept;
    std::int64_t asInt() const noexcept;
    double asFloat() const noexcept;
    double asNumber() const noexcept;
    const std::string& asString() const;
    const ArrayPtr& asArray() const;
    const TuplePtr& asTuple() const;
    const DictPtr& asDict() const;
    const ClosurePtr& asClosure() const;
    std::size_t asFunctionIndex() const noexcept;
    std::size_t asNativeIndex() const noexcept;
    const StructPtr& asStruct() const;
    const EnumValueData& asEnum() const;
    const BoundMethodPtr& asBoundMethod() const;
    const RangeValueData& asRange() const;
    const GeneratorPtr& asGenerator() const;
    const TaskPtr& asTask() const;

    bool isTruthy() const noexcept;
    std::string typeName() const;
    std::string toString() const;
    std::string inspect(int depth = 0) const;

    bool equals(const Value& other, int depth = 0) const;
};

struct DictKey {
    enum class Kind {
        Null,
        Bool,
        Int,
        Float,
        String,
        Enum
    };

    Kind kind = Kind::Null;
    bool boolVal = false;
    std::int64_t intVal = 0;
    double floatVal = 0.0;
    std::string strVal;
    std::size_t enumTypeId = 0;
    std::size_t enumVariant = 0;

    bool operator==(const DictKey& other) const noexcept;
    static bool fromValue(const Value& v, DictKey& out, std::string& outError);
};

struct DictKeyHash {
    std::size_t operator()(const DictKey& key) const noexcept;
};

struct DictData {
    std::vector<std::pair<Value, Value>> entries;
    std::unordered_map<DictKey, std::size_t, DictKeyHash> index;

    bool contains(const DictKey& key) const;
    const Value* find(const DictKey& key) const;
    Value* findMutable(const DictKey& key);
    bool set(const DictKey& key, Value originalKey, Value val);
    bool remove(const DictKey& key);
};

struct UpvalueData {
    bool isOpen = true;
    std::size_t frameIndex = 0;
    std::size_t localSlot = 0;
    Value closed;
};

struct ClosureData {
    std::size_t functionIndex = 0;
    std::vector<UpvaluePtr> upvalues;
};

struct StructRuntimeInfo {
    std::size_t typeId = 0;
    std::string name;
    std::vector<std::string> fieldNames;
    std::unordered_map<std::string, std::size_t> fieldIndex;
    std::unordered_map<std::string, std::size_t> methodFnIndices;
    std::vector<std::size_t> interfaceIds;
};

struct StructData {
    StructRuntimeInfoPtr info;
    std::vector<Value> fields;
};

struct BoundMethodData {
    Value receiver;
    ClosurePtr method;
};

struct SavedTryHandler {
    std::uint32_t catchIp = 0;
    std::size_t stackSize = 0;
    std::size_t localCloseSlot = 0;
};

enum class GeneratorState {
    Created,
    Running,
    Suspended,
    Completed,
    Failed
};

struct GeneratorData {
    GeneratorState state = GeneratorState::Created;
    ClosurePtr closure;
    std::size_t functionIndex = 0;
    std::size_t ip = 0;
    std::size_t lastOpIp = 0;
    std::vector<Value> locals;
    std::vector<Value> stack;
    std::vector<UpvaluePtr> openUpvalues;
    std::vector<SavedTryHandler> tryHandlers;
    bool hasError = false;
    Value errorValue;
    std::string errorMessage;
};

enum class TaskState {
    Pending,
    Running,
    Completed,
    Failed,
    Cancelled
};

struct TaskData {
    TaskState state = TaskState::Pending;
    GeneratorPtr coro;
    Value result;
    Value errorValue;
    std::string errorMessage;
    std::vector<TaskPtr> waiters;
    TaskPtr waitingOn;
    bool queued = false;
};

std::string generatorStateName(GeneratorState state);
std::string taskStateName(TaskState state);

// Exact mathematical comparison between a 64-bit signed integer and an IEEE-754 double.
bool exactCompareIntDouble(std::int64_t i, double d, int& outOrder) noexcept;

std::string valueTypeName(ValueType t);

} // namespace muz
