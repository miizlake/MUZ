#include "muz/value.hpp"

#include <cmath>
#include <cstring>
#include <functional>
#include <iomanip>
#include <sstream>
#include <unordered_set>

namespace muz {

namespace {

void appendEscapedString(std::string& out, const std::string& s) {
    static constexpr char kHex[] = "0123456789abcdef";
    out.push_back('"');
    for (unsigned char ch : s) {
        switch (ch) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n";  break;
            case '\t': out += "\\t";  break;
            case '\r': out += "\\r";  break;
            case '\0': out += "\\0";  break;
            default:
                if (ch < 0x20 || ch == 0x7F) {
                    out += "\\x";
                    out.push_back(kHex[(ch >> 4) & 0x0F]);
                    out.push_back(kHex[ch & 0x0F]);
                } else {
                    out.push_back(static_cast<char>(ch));
                }
                break;
        }
    }
    out.push_back('"');
}

bool isContainerValue(const Value& v) noexcept {
    return v.isArray() || v.isDict() || v.isTuple() || v.isStruct();
}

std::string formatContainerIterative(const Value& rootVal) {
    struct Frame {
        ValueType kind = ValueType::Array;
        const ArrayData* arr = nullptr;
        const TupleData* tup = nullptr;
        const DictData* dict = nullptr;
        const StructData* obj = nullptr;
        std::size_t nextIndex = 0;

        const void* ptr() const noexcept {
            switch (kind) {
                case ValueType::Array:  return arr;
                case ValueType::Tuple:  return tup;
                case ValueType::Dict:   return dict;
                case ValueType::Struct: return obj;
                default: return nullptr;
            }
        }
        std::string closeDelim() const {
            switch (kind) {
                case ValueType::Array:  return "]";
                case ValueType::Tuple:  return nextIndex == 1 ? ",)" : ")";
                case ValueType::Dict:   return "}";
                case ValueType::Struct: return " }";
                default: return "";
            }
        }
        std::size_t count() const noexcept {
            switch (kind) {
                case ValueType::Array:  return arr ? arr->size() : 0;
                case ValueType::Tuple:  return tup ? tup->size() : 0;
                case ValueType::Dict:   return dict ? dict->entries.size() : 0;
                case ValueType::Struct: return obj ? obj->fields.size() : 0;
                default: return 0;
            }
        }
    };

    constexpr std::size_t kMaxFormattedBytes = 8 * 1024 * 1024;
    std::string out;
    std::vector<Frame> stack;
    std::unordered_set<const void*> active;

    auto pushContainer = [&](const Value& v) {
        if (v.isArray()) {
            const ArrayData* p = v.asArray().get();
            if (!p) { out += "[]"; }
            else if (active.find(p) != active.end()) { out += "[...]"; }
            else {
                out.push_back('[');
                active.insert(p);
                stack.push_back(Frame{ValueType::Array, p, nullptr, nullptr, nullptr, 0});
            }
        } else if (v.isTuple()) {
            const TupleData* p = v.asTuple().get();
            if (!p) { out += "()"; }
            else if (active.find(p) != active.end()) { out += "(...)"; }
            else {
                out.push_back('(');
                active.insert(p);
                stack.push_back(Frame{ValueType::Tuple, nullptr, p, nullptr, nullptr, 0});
            }
        } else if (v.isDict()) {
            const DictData* p = v.asDict().get();
            if (!p) { out += "{}"; }
            else if (active.find(p) != active.end()) { out += "{...}"; }
            else {
                out.push_back('{');
                active.insert(p);
                stack.push_back(Frame{ValueType::Dict, nullptr, nullptr, p, nullptr, 0});
            }
        } else if (v.isStruct()) {
            const StructData* p = v.asStruct().get();
            if (!p || !p->info) { out += "<struct>"; }
            else if (active.find(p) != active.end()) { out += p->info->name + " { ... }"; }
            else {
                out += p->info->name;
                out += " { ";
                active.insert(p);
                stack.push_back(Frame{ValueType::Struct, nullptr, nullptr, nullptr, p, 0});
            }
        }
    };

    auto appendScalarInspect = [&](const Value& v) {
        if (v.isString()) {
            appendEscapedString(out, v.asString());
        } else {
            out += v.toString();
        }
    };

    pushContainer(rootVal);

    while (!stack.empty()) {
        Frame& top = stack.back();
        std::size_t cnt = top.count();

        if (top.nextIndex >= cnt) {
            if (top.kind == ValueType::Struct && cnt == 0) {
                out.push_back('}');
            } else {
                out += top.closeDelim();
            }
            active.erase(top.ptr());
            stack.pop_back();
            continue;
        }

        if (out.size() >= kMaxFormattedBytes) {
            if (top.nextIndex > 0) out += ", ";
            out += "...";
            while (!stack.empty()) {
                out += stack.back().closeDelim();
                active.erase(stack.back().ptr());
                stack.pop_back();
            }
            break;
        }

        if (top.nextIndex > 0) {
            out += ", ";
        }

        if (top.kind == ValueType::Dict) {
            const auto& entry = top.dict->entries[top.nextIndex++];
            appendScalarInspect(entry.first);
            out += ": ";
            if (isContainerValue(entry.second)) pushContainer(entry.second);
            else appendScalarInspect(entry.second);
        } else if (top.kind == ValueType::Struct) {
            std::size_t idx = top.nextIndex++;
            if (top.obj->info && idx < top.obj->info->fieldNames.size()) {
                out += top.obj->info->fieldNames[idx];
            } else {
                out += "field" + std::to_string(idx);
            }
            out += ": ";
            const Value& val = top.obj->fields[idx];
            if (isContainerValue(val)) pushContainer(val);
            else appendScalarInspect(val);
        } else if (top.kind == ValueType::Tuple) {
            const Value& elem = (*top.tup)[top.nextIndex++];
            if (isContainerValue(elem)) pushContainer(elem);
            else appendScalarInspect(elem);
        } else {
            const Value& elem = (*top.arr)[top.nextIndex++];
            if (isContainerValue(elem)) pushContainer(elem);
            else appendScalarInspect(elem);
        }
    }

    return out;
}

struct PtrPairHash {
    std::size_t operator()(const std::pair<const void*, const void*>& p) const noexcept {
        std::size_t h1 = std::hash<const void*>{}(p.first);
        std::size_t h2 = std::hash<const void*>{}(p.second);
        return h1 ^ (h2 + 0x9e3779b97f4a7c15ULL + (h1 << 6) + (h1 >> 2));
    }
};

bool scalarEquals(const Value& a, const Value& b) {
    if (a.isNumber() && b.isNumber()) {
        if (a.isInt() && b.isInt()) return a.asInt() == b.asInt();
        if (a.isFloat() && b.isFloat()) return a.asFloat() == b.asFloat();
        int order = 0;
        if (a.isInt()) {
            return exactCompareIntDouble(a.asInt(), b.asFloat(), order) && order == 0;
        }
        return exactCompareIntDouble(b.asInt(), a.asFloat(), order) && order == 0;
    }
    if (a.type != b.type) {
        return false;
    }
    switch (a.type) {
        case ValueType::Null:
        case ValueType::Unset:
            return true;
        case ValueType::Bool:
            return a.asBool() == b.asBool();
        case ValueType::Int:
            return a.asInt() == b.asInt();
        case ValueType::Float:
            return a.asFloat() == b.asFloat();
        case ValueType::String:
            return a.asString() == b.asString();
        case ValueType::Function:
            return a.asClosure().get() == b.asClosure().get();
        case ValueType::NativeFunction:
            return a.asNativeIndex() == b.asNativeIndex();
        case ValueType::EnumValue: {
            const auto& ea = a.asEnum();
            const auto& eb = b.asEnum();
            return ea.typeId == eb.typeId && ea.variantIndex == eb.variantIndex;
        }
        case ValueType::Range: {
            const auto& ra = a.asRange();
            const auto& rb = b.asRange();
            return ra.start == rb.start && ra.end == rb.end;
        }
        case ValueType::BoundMethod: {
            const auto& ba = a.asBoundMethod();
            const auto& bb = b.asBoundMethod();
            if (ba == bb) return true;
            if (!ba || !bb) return false;
            return ba->method.get() == bb->method.get() && ba->receiver.equals(bb->receiver);
        }
        case ValueType::Generator:
            return a.asGenerator().get() == b.asGenerator().get();
        case ValueType::Task:
            return a.asTask().get() == b.asTask().get();
        case ValueType::Array:
        case ValueType::Tuple:
        case ValueType::Dict:
        case ValueType::Struct:
            return false;
    }
    return false;
}

} // namespace

std::string generatorStateName(GeneratorState state) {
    switch (state) {
        case GeneratorState::Created:   return "created";
        case GeneratorState::Running:   return "running";
        case GeneratorState::Suspended: return "suspended";
        case GeneratorState::Completed: return "completed";
        case GeneratorState::Failed:    return "failed";
    }
    return "unknown";
}

std::string taskStateName(TaskState state) {
    switch (state) {
        case TaskState::Pending:   return "pending";
        case TaskState::Running:   return "running";
        case TaskState::Completed: return "completed";
        case TaskState::Failed:    return "failed";
        case TaskState::Cancelled: return "cancelled";
    }
    return "unknown";
}

bool DictKey::operator==(const DictKey& other) const noexcept {
    if (kind != other.kind) {
        return false;
    }
    switch (kind) {
        case Kind::Null:   return true;
        case Kind::Bool:   return boolVal == other.boolVal;
        case Kind::Int:    return intVal == other.intVal;
        case Kind::Float:  return floatVal == other.floatVal;
        case Kind::String: return strVal == other.strVal;
        case Kind::Enum:   return enumTypeId == other.enumTypeId && enumVariant == other.enumVariant;
    }
    return false;
}

bool DictKey::fromValue(const Value& v, DictKey& out, std::string& outError) {
    switch (v.type) {
        case ValueType::Null:
            out = DictKey{};
            out.kind = Kind::Null;
            return true;
        case ValueType::Bool:
            out = DictKey{};
            out.kind = Kind::Bool;
            out.boolVal = v.asBool();
            return true;
        case ValueType::Int:
            out = DictKey{};
            out.kind = Kind::Int;
            out.intVal = v.asInt();
            return true;
        case ValueType::Float: {
            double d = v.asFloat();
            if (std::isnan(d)) {
                outError = "Cannot use NaN as a dictionary key.";
                return false;
            }
            if (d == 0.0) {
                d = 0.0;
            }
            if (std::isfinite(d) && std::trunc(d) == d &&
                d >= -9223372036854775808.0 && d < 9223372036854775808.0) {
                out = DictKey{};
                out.kind = Kind::Int;
                out.intVal = static_cast<std::int64_t>(d);
                return true;
            }
            out = DictKey{};
            out.kind = Kind::Float;
            out.floatVal = d;
            return true;
        }
        case ValueType::String:
            out = DictKey{};
            out.kind = Kind::String;
            out.strVal = v.asString();
            return true;
        case ValueType::EnumValue:
            out = DictKey{};
            out.kind = Kind::Enum;
            out.enumTypeId = v.asEnum().typeId;
            out.enumVariant = v.asEnum().variantIndex;
            return true;
        default:
            outError = "Dictionary key must be string, int, float, bool, enum, or null, got '" + v.typeName() + "'.";
            return false;
    }
}

std::size_t DictKeyHash::operator()(const DictKey& key) const noexcept {
    std::size_t seed = static_cast<std::size_t>(key.kind);
    switch (key.kind) {
        case DictKey::Kind::Null:
            return seed;
        case DictKey::Kind::Bool:
            return seed ^ (std::hash<bool>{}(key.boolVal) << 1);
        case DictKey::Kind::Int:
            return seed ^ (std::hash<std::int64_t>{}(key.intVal) + 0x9e3779b97f4a7c15ULL);
        case DictKey::Kind::Float: {
            double d = (key.floatVal == 0.0) ? 0.0 : key.floatVal;
            std::uint64_t bits = 0;
            static_assert(sizeof(bits) == sizeof(d));
            std::memcpy(&bits, &d, sizeof(bits));
            return seed ^ (std::hash<std::uint64_t>{}(bits) + 0x9e3779b97f4a7c15ULL);
        }
        case DictKey::Kind::String:
            return seed ^ (std::hash<std::string>{}(key.strVal) + 0x9e3779b97f4a7c15ULL);
        case DictKey::Kind::Enum: {
            std::size_t h1 = std::hash<std::size_t>{}(key.enumTypeId);
            std::size_t h2 = std::hash<std::size_t>{}(key.enumVariant);
            return seed ^ (h1 + 0x9e3779b97f4a7c15ULL) ^ (h2 << 1);
        }
    }
    return seed;
}

bool DictData::contains(const DictKey& key) const {
    return index.find(key) != index.end();
}

const Value* DictData::find(const DictKey& key) const {
    auto it = index.find(key);
    if (it == index.end()) {
        return nullptr;
    }
    return &entries[it->second].second;
}

Value* DictData::findMutable(const DictKey& key) {
    auto it = index.find(key);
    if (it == index.end()) {
        return nullptr;
    }
    return &entries[it->second].second;
}

bool DictData::set(const DictKey& key, Value originalKey, Value val) {
    auto it = index.find(key);
    if (it != index.end()) {
        entries[it->second].second = std::move(val);
        return false;
    }
    std::size_t pos = entries.size();
    entries.emplace_back(std::move(originalKey), std::move(val));
    index.emplace(key, pos);
    return true;
}

bool DictData::remove(const DictKey& key) {
    auto it = index.find(key);
    if (it == index.end()) {
        return false;
    }
    std::size_t pos = it->second;
    index.erase(it);
    entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(pos));
    for (auto& kv : index) {
        if (kv.second > pos) {
            --kv.second;
        }
    }
    return true;
}

bool exactCompareIntDouble(std::int64_t i, double d, int& outOrder) noexcept {
    if (std::isnan(d)) {
        return false;
    }
    if (d >= 9223372036854775808.0) {
        outOrder = -1;
        return true;
    }
    if (d < -9223372036854775808.0) {
        outOrder = 1;
        return true;
    }
    double tr = std::trunc(d);
    std::int64_t dInt = static_cast<std::int64_t>(tr);
    if (i < dInt) outOrder = -1;
    else if (i > dInt) outOrder = 1;
    else if (d > tr) outOrder = -1;
    else if (d < tr) outOrder = 1;
    else outOrder = 0;
    return true;
}

std::string valueTypeName(ValueType t) {
    switch (t) {
        case ValueType::Null:           return "null";
        case ValueType::Bool:           return "bool";
        case ValueType::Int:            return "int";
        case ValueType::Float:          return "float";
        case ValueType::String:         return "string";
        case ValueType::Array:          return "array";
        case ValueType::Tuple:          return "tuple";
        case ValueType::Dict:           return "dict";
        case ValueType::Function:       return "function";
        case ValueType::NativeFunction: return "function";
        case ValueType::BoundMethod:    return "function";
        case ValueType::Struct:         return "struct";
        case ValueType::EnumValue:      return "enum";
        case ValueType::Range:          return "range";
        case ValueType::Generator:      return "generator";
        case ValueType::Task:           return "task";
        case ValueType::Unset:          return "unset";
    }
    return "unknown";
}

Value Value::makeUnset() {
    Value v;
    v.type = ValueType::Unset;
    v.data = UnsetTag{};
    return v;
}

Value Value::makeBool(bool b) {
    Value v;
    v.type = ValueType::Bool;
    v.data = b;
    return v;
}

Value Value::makeInt(std::int64_t i) {
    Value v;
    v.type = ValueType::Int;
    v.data = i;
    return v;
}

Value Value::makeFloat(double d) {
    Value v;
    v.type = ValueType::Float;
    v.data = d;
    return v;
}

Value Value::makeString(std::string s) {
    Value v;
    v.type = ValueType::String;
    v.data = std::move(s);
    return v;
}

Value Value::makeArray(ArrayPtr arr) {
    Value v;
    v.type = ValueType::Array;
    v.data = std::move(arr);
    return v;
}

Value Value::makeTuple(TuplePtr tuple) {
    Value v;
    v.type = ValueType::Tuple;
    v.data = TupleBox{std::move(tuple)};
    return v;
}

Value Value::makeDict(DictPtr dict) {
    Value v;
    v.type = ValueType::Dict;
    v.data = std::move(dict);
    return v;
}

Value Value::makeClosure(ClosurePtr closure) {
    Value v;
    v.type = ValueType::Function;
    v.data = std::move(closure);
    return v;
}

Value Value::makeFunction(std::size_t fnIndex) {
    auto closure = std::make_shared<ClosureData>();
    closure->functionIndex = fnIndex;
    return makeClosure(std::move(closure));
}

Value Value::makeNative(std::size_t nativeIndex) {
    Value v;
    v.type = ValueType::NativeFunction;
    v.data = NativeFnRef{nativeIndex};
    return v;
}

Value Value::makeStruct(StructPtr obj) {
    Value v;
    v.type = ValueType::Struct;
    v.data = std::move(obj);
    return v;
}

Value Value::makeEnum(EnumValueData ev) {
    Value v;
    v.type = ValueType::EnumValue;
    v.data = std::move(ev);
    return v;
}

Value Value::makeBoundMethod(BoundMethodPtr bm) {
    Value v;
    v.type = ValueType::BoundMethod;
    v.data = std::move(bm);
    return v;
}

Value Value::makeRange(std::int64_t start, std::int64_t end) {
    Value v;
    v.type = ValueType::Range;
    v.data = RangeValueData{start, end};
    return v;
}

Value Value::makeGenerator(GeneratorPtr gen) {
    Value v;
    v.type = ValueType::Generator;
    v.data = std::move(gen);
    return v;
}

Value Value::makeTask(TaskPtr task) {
    Value v;
    v.type = ValueType::Task;
    v.data = std::move(task);
    return v;
}

bool Value::asBool() const noexcept { return std::get<bool>(data); }
std::int64_t Value::asInt() const noexcept { return std::get<std::int64_t>(data); }
double Value::asFloat() const noexcept { return std::get<double>(data); }
double Value::asNumber() const noexcept { return isInt() ? static_cast<double>(asInt()) : asFloat(); }
const std::string& Value::asString() const { return std::get<std::string>(data); }
const ArrayPtr& Value::asArray() const { return std::get<ArrayPtr>(data); }
const TuplePtr& Value::asTuple() const { return std::get<TupleBox>(data).ptr; }
const DictPtr& Value::asDict() const { return std::get<DictPtr>(data); }
const ClosurePtr& Value::asClosure() const { return std::get<ClosurePtr>(data); }
std::size_t Value::asFunctionIndex() const noexcept { const auto& c = asClosure(); return c ? c->functionIndex : 0; }
std::size_t Value::asNativeIndex() const noexcept { return std::get<NativeFnRef>(data).index; }
const StructPtr& Value::asStruct() const { return std::get<StructPtr>(data); }
const EnumValueData& Value::asEnum() const { return std::get<EnumValueData>(data); }
const BoundMethodPtr& Value::asBoundMethod() const { return std::get<BoundMethodPtr>(data); }
const RangeValueData& Value::asRange() const { return std::get<RangeValueData>(data); }
const GeneratorPtr& Value::asGenerator() const { return std::get<GeneratorPtr>(data); }
const TaskPtr& Value::asTask() const { return std::get<TaskPtr>(data); }

bool Value::isTruthy() const noexcept {
    switch (type) {
        case ValueType::Null:
        case ValueType::Unset:          return false;
        case ValueType::Bool:           return asBool();
        case ValueType::Int:            return asInt() != 0;
        case ValueType::Float:          return asFloat() != 0.0 && !std::isnan(asFloat());
        case ValueType::String:         return !asString().empty();
        case ValueType::Array:          return asArray() && !asArray()->empty();
        case ValueType::Tuple:          return asTuple() && !asTuple()->empty();
        case ValueType::Dict:           return asDict() && !asDict()->entries.empty();
        case ValueType::Struct:         return true;
        case ValueType::EnumValue:      return true;
        case ValueType::Range:          return asRange().start < asRange().end;
        case ValueType::Function:
        case ValueType::NativeFunction:
        case ValueType::BoundMethod:
        case ValueType::Generator:
        case ValueType::Task:           return true;
    }
    return false;
}

std::string Value::typeName() const {
    if (isStruct() && asStruct() && asStruct()->info) {
        return asStruct()->info->name;
    }
    if (isEnum()) {
        return asEnum().typeName.empty() ? "enum" : asEnum().typeName;
    }
    return valueTypeName(type);
}

std::string Value::toString() const {
    switch (type) {
        case ValueType::Null:
            return "null";
        case ValueType::Unset:
            return "<unset>";
        case ValueType::Bool:
            return asBool() ? "true" : "false";
        case ValueType::Int:
            return std::to_string(asInt());
        case ValueType::Float: {
            std::ostringstream oss;
            oss << std::setprecision(15) << asFloat();
            return oss.str();
        }
        case ValueType::String:
            return asString();
        case ValueType::Array:
        case ValueType::Tuple:
        case ValueType::Dict:
        case ValueType::Struct:
            return formatContainerIterative(*this);
        case ValueType::EnumValue:
            return asEnum().typeName + "." + asEnum().variantName;
        case ValueType::Range:
            return std::to_string(asRange().start) + ".." + std::to_string(asRange().end);
        case ValueType::Function:
            return "<fn#" + std::to_string(asFunctionIndex()) + ">";
        case ValueType::NativeFunction:
            return "<builtin#" + std::to_string(asNativeIndex()) + ">";
        case ValueType::BoundMethod:
            return "<method>";
        case ValueType::Generator:
            return "<generator:" + (asGenerator() ? generatorStateName(asGenerator()->state) : "null") + ">";
        case ValueType::Task:
            return "<task:" + (asTask() ? taskStateName(asTask()->state) : "null") + ">";
    }
    return "";
}

std::string Value::inspect(int) const {
    if (isString()) {
        std::string out;
        out.reserve(asString().size() + 2);
        appendEscapedString(out, asString());
        return out;
    }
    if (isContainerValue(*this)) {
        return formatContainerIterative(*this);
    }
    return toString();
}

bool Value::equals(const Value& other, int) const {
    bool aContainer = isContainerValue(*this);
    bool bContainer = isContainerValue(other);
    if (!aContainer || !bContainer) {
        return scalarEquals(*this, other);
    }
    if (type != other.type) {
        return false;
    }

    std::vector<std::pair<Value, Value>> worklist;
    std::unordered_set<std::pair<const void*, const void*>, PtrPairHash> visited;
    worklist.emplace_back(*this, other);

    while (!worklist.empty()) {
        auto [a, b] = std::move(worklist.back());
        worklist.pop_back();

        if (a.type != b.type) {
            return false;
        }
        if (a.isArray()) {
            const ArrayData* pA = a.asArray().get();
            const ArrayData* pB = b.asArray().get();
            if (pA == pB) continue;
            if (!pA || !pB || pA->size() != pB->size()) return false;
            if (!visited.emplace(pA, pB).second) continue;

            for (std::size_t i = 0; i < pA->size(); ++i) {
                const Value& elemA = (*pA)[i];
                const Value& elemB = (*pB)[i];
                if (isContainerValue(elemA) && isContainerValue(elemB)) {
                    if (elemA.type != elemB.type) return false;
                    worklist.emplace_back(elemA, elemB);
                } else if (!scalarEquals(elemA, elemB)) {
                    return false;
                }
            }
        } else if (a.isTuple()) {
            const TupleData* pA = a.asTuple().get();
            const TupleData* pB = b.asTuple().get();
            if (pA == pB) continue;
            if (!pA || !pB || pA->size() != pB->size()) return false;
            if (!visited.emplace(pA, pB).second) continue;

            for (std::size_t i = 0; i < pA->size(); ++i) {
                const Value& elemA = (*pA)[i];
                const Value& elemB = (*pB)[i];
                if (isContainerValue(elemA) && isContainerValue(elemB)) {
                    if (elemA.type != elemB.type) return false;
                    worklist.emplace_back(elemA, elemB);
                } else if (!scalarEquals(elemA, elemB)) {
                    return false;
                }
            }
        } else if (a.isStruct()) {
            const StructData* pA = a.asStruct().get();
            const StructData* pB = b.asStruct().get();
            if (pA == pB) continue;
            if (!pA || !pB || !pA->info || !pB->info) return false;
            if (pA->info->typeId != pB->info->typeId || pA->fields.size() != pB->fields.size()) {
                return false;
            }
            if (!visited.emplace(pA, pB).second) continue;

            for (std::size_t i = 0; i < pA->fields.size(); ++i) {
                const Value& fA = pA->fields[i];
                const Value& fB = pB->fields[i];
                if (isContainerValue(fA) && isContainerValue(fB)) {
                    if (fA.type != fB.type) return false;
                    worklist.emplace_back(fA, fB);
                } else if (!scalarEquals(fA, fB)) {
                    return false;
                }
            }
        } else if (a.isDict()) {
            const DictData* pA = a.asDict().get();
            const DictData* pB = b.asDict().get();
            if (pA == pB) continue;
            if (!pA || !pB || pA->entries.size() != pB->entries.size()) return false;
            if (!visited.emplace(pA, pB).second) continue;

            for (const auto& [kA, vA] : pA->entries) {
                DictKey key;
                std::string dummyErr;
                if (!DictKey::fromValue(kA, key, dummyErr)) {
                    return false;
                }
                const Value* vB = pB->find(key);
                if (!vB) {
                    return false;
                }
                if (isContainerValue(vA) && isContainerValue(*vB)) {
                    if (vA.type != vB->type) return false;
                    worklist.emplace_back(vA, *vB);
                } else if (!scalarEquals(vA, *vB)) {
                    return false;
                }
            }
        }
    }

    return true;
}

} // namespace muz
