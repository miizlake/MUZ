#include "muz/types.hpp"

#include <algorithm>
#include <sstream>

namespace muz {

namespace {

TypePtr singleton(TypeKind kind) {
    auto t = std::make_shared<Type>();
    t->kind = kind;
    return t;
}

} // namespace

TypePtr Type::makeAny() {
    static const TypePtr t = singleton(TypeKind::Any);
    return t;
}

TypePtr Type::makeUnknown() {
    static const TypePtr t = singleton(TypeKind::Unknown);
    return t;
}

TypePtr Type::makeNever() {
    static const TypePtr t = singleton(TypeKind::Never);
    return t;
}

TypePtr Type::makeVoid() {
    static const TypePtr t = singleton(TypeKind::Void);
    return t;
}

TypePtr Type::makeNull() {
    static const TypePtr t = singleton(TypeKind::Null);
    return t;
}

TypePtr Type::makeBool() {
    static const TypePtr t = singleton(TypeKind::Bool);
    return t;
}

TypePtr Type::makeInt() {
    static const TypePtr t = singleton(TypeKind::Int);
    return t;
}

TypePtr Type::makeFloat() {
    static const TypePtr t = singleton(TypeKind::Float);
    return t;
}

TypePtr Type::makeString() {
    static const TypePtr t = singleton(TypeKind::String);
    return t;
}

TypePtr Type::makeRange() {
    static const TypePtr t = singleton(TypeKind::Range);
    return t;
}

TypePtr Type::makeArray(TypePtr elem) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Array;
    t->params.push_back(elem ? std::move(elem) : makeAny());
    return t;
}

TypePtr Type::makeDict(TypePtr key, TypePtr val) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Dict;
    t->params.push_back(key ? std::move(key) : makeAny());
    t->params.push_back(val ? std::move(val) : makeAny());
    return t;
}

TypePtr Type::makeTuple(std::vector<TypePtr> elems) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Tuple;
    t->params = std::move(elems);
    return t;
}

TypePtr Type::makeOptional(TypePtr inner) {
    if (!inner) {
        return makeOptional(makeAny());
    }
    if (inner->kind == TypeKind::Optional || inner->kind == TypeKind::Null) {
        return inner;
    }
    if (inner->kind == TypeKind::Any) {
        return inner;
    }
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Optional;
    t->params.push_back(std::move(inner));
    return t;
}

TypePtr Type::makeFunction(std::vector<TypePtr> paramTypes,
                           TypePtr returnType,
                           std::size_t minParams,
                           TypePtr variadicElem) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Function;
    t->minParams = (minParams == 0 && !paramTypes.empty() && !variadicElem)
                       ? 0
                       : minParams;
    t->params = std::move(paramTypes);
    t->returnType = returnType ? std::move(returnType) : makeAny();
    t->variadicElem = std::move(variadicElem);
    return t;
}

TypePtr Type::makeStruct(std::size_t typeId, std::string name) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Struct;
    t->typeId = typeId;
    t->name = std::move(name);
    return t;
}

TypePtr Type::makeEnum(std::size_t typeId, std::string name) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Enum;
    t->typeId = typeId;
    t->name = std::move(name);
    return t;
}

TypePtr Type::makeInterface(std::size_t typeId, std::string name) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Interface;
    t->typeId = typeId;
    t->name = std::move(name);
    return t;
}

TypePtr Type::makeGenerator(TypePtr yieldType) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Generator;
    t->params.push_back(yieldType ? std::move(yieldType) : makeAny());
    return t;
}

TypePtr Type::makeTask(TypePtr resultType) {
    auto t = std::make_shared<Type>();
    t->kind = TypeKind::Task;
    t->params.push_back(resultType ? std::move(resultType) : makeAny());
    return t;
}

std::string typeKindName(TypeKind kind) {
    switch (kind) {
        case TypeKind::Any:       return "any";
        case TypeKind::Unknown:   return "unknown";
        case TypeKind::Never:     return "never";
        case TypeKind::Void:      return "void";
        case TypeKind::Null:      return "null";
        case TypeKind::Bool:      return "bool";
        case TypeKind::Int:       return "int";
        case TypeKind::Float:     return "float";
        case TypeKind::String:    return "string";
        case TypeKind::Array:     return "array";
        case TypeKind::Dict:      return "dict";
        case TypeKind::Tuple:     return "tuple";
        case TypeKind::Function:  return "function";
        case TypeKind::Optional:  return "optional";
        case TypeKind::Struct:    return "struct";
        case TypeKind::Enum:      return "enum";
        case TypeKind::Interface: return "interface";
        case TypeKind::Generator: return "generator";
        case TypeKind::Task:      return "task";
        case TypeKind::Range:     return "range";
    }
    return "any";
}

std::string Type::toString() const {
    switch (kind) {
        case TypeKind::Any:       return "any";
        case TypeKind::Unknown:   return "unknown";
        case TypeKind::Never:     return "never";
        case TypeKind::Void:      return "void";
        case TypeKind::Null:      return "null";
        case TypeKind::Bool:      return "bool";
        case TypeKind::Int:       return "int";
        case TypeKind::Float:     return "float";
        case TypeKind::String:    return "string";
        case TypeKind::Range:     return "range";
        case TypeKind::Array:
            return "array<" + (params.empty() || !params[0] ? "any" : params[0]->toString()) + ">";
        case TypeKind::Dict: {
            std::string k = params.size() > 0 && params[0] ? params[0]->toString() : "any";
            std::string v = params.size() > 1 && params[1] ? params[1]->toString() : "any";
            return "dict<" + k + ", " + v + ">";
        }
        case TypeKind::Tuple: {
            std::ostringstream oss;
            oss << "(";
            for (std::size_t i = 0; i < params.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << (params[i] ? params[i]->toString() : "any");
            }
            if (params.size() == 1) oss << ",";
            oss << ")";
            return oss.str();
        }
        case TypeKind::Optional:
            return (params.empty() || !params[0] ? "any" : params[0]->toString()) + "?";
        case TypeKind::Function: {
            std::ostringstream oss;
            oss << "fn(";
            for (std::size_t i = 0; i < params.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << (params[i] ? params[i]->toString() : "any");
            }
            if (variadicElem) {
                if (!params.empty()) oss << ", ";
                oss << "..." << variadicElem->toString();
            }
            oss << ") -> " << (returnType ? returnType->toString() : "any");
            return oss.str();
        }
        case TypeKind::Struct:
        case TypeKind::Enum:
        case TypeKind::Interface:
            return name.empty() ? typeKindName(kind) : name;
        case TypeKind::Generator:
            return "generator<" + (params.empty() || !params[0] ? "any" : params[0]->toString()) + ">";
        case TypeKind::Task:
            return "task<" + (params.empty() || !params[0] ? "any" : params[0]->toString()) + ">";
    }
    return "any";
}

bool Type::equals(const Type& other) const {
    if (kind != other.kind) {
        return false;
    }
    if (kind == TypeKind::Struct || kind == TypeKind::Enum || kind == TypeKind::Interface) {
        return typeId == other.typeId;
    }
    if (params.size() != other.params.size()) {
        return false;
    }
    for (std::size_t i = 0; i < params.size(); ++i) {
        if (!params[i] || !other.params[i] || !params[i]->equals(*other.params[i])) {
            return false;
        }
    }
    if (kind == TypeKind::Function) {
        if (bool(variadicElem) != bool(other.variadicElem)) {
            return false;
        }
        if (variadicElem && !variadicElem->equals(*other.variadicElem)) {
            return false;
        }
        if (!returnType || !other.returnType || !returnType->equals(*other.returnType)) {
            return false;
        }
    }
    return true;
}

const StructTypeInfo* TypeContext::findStruct(std::size_t id) const {
    auto it = structs_.find(id);
    return it == structs_.end() ? nullptr : &it->second;
}

const EnumTypeInfo* TypeContext::findEnum(std::size_t id) const {
    auto it = enums_.find(id);
    return it == enums_.end() ? nullptr : &it->second;
}

const InterfaceTypeInfo* TypeContext::findInterface(std::size_t id) const {
    auto it = interfaces_.find(id);
    return it == interfaces_.end() ? nullptr : &it->second;
}

void TypeContext::registerStruct(StructTypeInfo info) {
    structs_[info.id] = std::move(info);
}

void TypeContext::registerEnum(EnumTypeInfo info) {
    enums_[info.id] = std::move(info);
}

void TypeContext::registerInterface(InterfaceTypeInfo info) {
    interfaces_[info.id] = std::move(info);
}

bool TypeContext::structSatisfiesInterface(std::size_t structId,
                                           std::size_t interfaceId,
                                           std::string* outReason) const {
    const StructTypeInfo* sInfo = findStruct(structId);
    const InterfaceTypeInfo* iInfo = findInterface(interfaceId);
    if (!sInfo || !iInfo) {
        if (outReason) {
            *outReason = "Unknown struct or interface definition.";
        }
        return false;
    }

    for (const auto& req : iInfo->methods) {
        auto it = sInfo->methods.find(req.name);
        if (it == sInfo->methods.end()) {
            if (outReason) {
                *outReason = "Struct '" + sInfo->name + "' is missing required method '" +
                             req.name + "' from interface '" + iInfo->name + "'.";
            }
            return false;
        }
        const MethodSignature& actual = it->second;
        if (!isAssignableTo(req.type, actual.type)) {
            if (outReason) {
                *outReason = "Method '" + req.name + "' on struct '" + sInfo->name +
                             "' has type '" + (actual.type ? actual.type->toString() : "any") +
                             "', which is incompatible with interface '" + iInfo->name +
                             "' requirement '" + (req.type ? req.type->toString() : "any") + "'.";
            }
            return false;
        }
    }
    return true;
}

bool TypeContext::isAssignableTo(const TypePtr& target, const TypePtr& source) const {
    if (!target || !source) {
        return true;
    }
    if (source->kind == TypeKind::Never) {
        return true;
    }
    if (target->kind == TypeKind::Any || target->kind == TypeKind::Unknown) {
        return true;
    }
    if (source->kind == TypeKind::Any) {
        // Gradual typing: 'any' can flow into any static type (runtime CheckType guards it).
        return true;
    }
    if (source->kind == TypeKind::Unknown) {
        // Strict 'unknown': must be narrowed or explicitly cast before use as a static type.
        return false;
    }
    if (target->kind == TypeKind::Void) {
        return source->kind == TypeKind::Void || source->kind == TypeKind::Null;
    }
    if (target->kind == TypeKind::Optional) {
        if (source->kind == TypeKind::Null) {
            return true;
        }
        const TypePtr inner = target->unwrapOptional();
        if (source->kind == TypeKind::Optional) {
            return isAssignableTo(inner, source->unwrapOptional());
        }
        return isAssignableTo(inner, source);
    }
    if (source->kind == TypeKind::Null) {
        return target->kind == TypeKind::Null;
    }
    if (source->kind == TypeKind::Optional) {
        return false;
    }

    if (target->kind == TypeKind::Float && source->kind == TypeKind::Int) {
        return true;
    }

    if (target->kind == TypeKind::Interface && source->kind == TypeKind::Struct) {
        return structSatisfiesInterface(source->typeId, target->typeId);
    }

    if (target->kind != source->kind) {
        return false;
    }

    switch (target->kind) {
        case TypeKind::Null:
        case TypeKind::Bool:
        case TypeKind::Int:
        case TypeKind::Float:
        case TypeKind::String:
        case TypeKind::Range:
            return true;
        case TypeKind::Struct:
        case TypeKind::Enum:
        case TypeKind::Interface:
            return target->typeId == source->typeId;
        case TypeKind::Array:
        case TypeKind::Generator:
        case TypeKind::Task:
            if (target->params.empty() || source->params.empty()) {
                return true;
            }
            return isAssignableTo(target->params[0], source->params[0]);
        case TypeKind::Dict:
            if (target->params.size() < 2 || source->params.size() < 2) {
                return true;
            }
            return isAssignableTo(target->params[0], source->params[0]) &&
                   isAssignableTo(target->params[1], source->params[1]);
        case TypeKind::Tuple:
            if (target->params.size() != source->params.size()) {
                return false;
            }
            for (std::size_t i = 0; i < target->params.size(); ++i) {
                if (!isAssignableTo(target->params[i], source->params[i])) {
                    return false;
                }
            }
            return true;
        case TypeKind::Function: {
            if (!source->variadicElem && !target->variadicElem) {
                if (target->params.size() < source->minParams ||
                    target->params.size() > source->params.size()) {
                    // Allow exact parameter count match or source accepting fewer/more via defaults
                    if (source->params.size() != target->params.size()) {
                        return false;
                    }
                }
                std::size_t checkCount = std::min(target->params.size(), source->params.size());
                for (std::size_t i = 0; i < checkCount; ++i) {
                    // Allow gradual compatibility on params (contravariant or any)
                    if (!isAssignableTo(source->params[i], target->params[i])) {
                        return false;
                    }
                }
            }
            if (!isAssignableTo(target->returnType, source->returnType)) {
                return false;
            }
            return true;
        }
        default:
            return true;
    }
}

bool TypeContext::needsRuntimeCheck(const TypePtr& target, const TypePtr& source) const {
    if (!target || target->kind == TypeKind::Any || target->kind == TypeKind::Unknown ||
        target->kind == TypeKind::Void || target->kind == TypeKind::Never) {
        return false;
    }
    if (!source || source->kind == TypeKind::Any || source->kind == TypeKind::Unknown) {
        return true;
    }
    if (target->kind == TypeKind::Array && source->kind == TypeKind::Array) {
        if (!target->params.empty() && !source->params.empty() &&
            target->params[0] && target->params[0]->kind != TypeKind::Any &&
            source->params[0] && source->params[0]->kind == TypeKind::Any) {
            return true;
        }
    }
    if (target->kind == TypeKind::Dict && source->kind == TypeKind::Dict) {
        if (target->params.size() >= 2 && source->params.size() >= 2) {
            bool needK = target->params[0] && target->params[0]->kind != TypeKind::Any &&
                         source->params[0] && source->params[0]->kind == TypeKind::Any;
            bool needV = target->params[1] && target->params[1]->kind != TypeKind::Any &&
                         source->params[1] && source->params[1]->kind == TypeKind::Any;
            if (needK || needV) {
                return true;
            }
        }
    }
    if (target->kind == TypeKind::Optional && source->kind == TypeKind::Optional) {
        return needsRuntimeCheck(target->unwrapOptional(), source->unwrapOptional());
    }
    if (target->kind == TypeKind::Optional && source->kind != TypeKind::Null) {
        return needsRuntimeCheck(target->unwrapOptional(), source);
    }
    return false;
}

TypePtr TypeContext::commonType(const TypePtr& a, const TypePtr& b) const {
    if (!a || !b) {
        return Type::makeAny();
    }
    if (a->kind == TypeKind::Never) return b;
    if (b->kind == TypeKind::Never) return a;
    if (a->equals(*b)) return a;
    if (a->kind == TypeKind::Any || b->kind == TypeKind::Any) return Type::makeAny();
    if (a->kind == TypeKind::Unknown || b->kind == TypeKind::Unknown) return Type::makeUnknown();
    if (a->kind == TypeKind::Null) return Type::makeOptional(b);
    if (b->kind == TypeKind::Null) return Type::makeOptional(a);
    if (a->isNumeric() && b->isNumeric()) return Type::makeFloat();
    if (a->kind == TypeKind::Optional && b->kind == TypeKind::Optional) {
        return Type::makeOptional(commonType(a->unwrapOptional(), b->unwrapOptional()));
    }
    if (a->kind == TypeKind::Optional) {
        return Type::makeOptional(commonType(a->unwrapOptional(), b));
    }
    if (b->kind == TypeKind::Optional) {
        return Type::makeOptional(commonType(a, b->unwrapOptional()));
    }
    if (a->kind == TypeKind::Array && b->kind == TypeKind::Array) {
        return Type::makeArray(commonType(a->params[0], b->params[0]));
    }
    if (a->kind == TypeKind::Dict && b->kind == TypeKind::Dict) {
        return Type::makeDict(commonType(a->params[0], b->params[0]),
                              commonType(a->params[1], b->params[1]));
    }
    return Type::makeAny();
}

} // namespace muz
