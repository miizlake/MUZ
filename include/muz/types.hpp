#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace muz {

enum class TypeKind {
    Any,
    Unknown,
    Never,
    Void,
    Null,
    Bool,
    Int,
    Float,
    String,
    Array,
    Dict,
    Tuple,
    Function,
    Optional,
    Struct,
    Enum,
    Interface,
    Generator,
    Task,
    Range
};

struct Type;
using TypePtr = std::shared_ptr<const Type>;

struct Type {
    TypeKind kind = TypeKind::Any;
    std::string name;         // Struct / Enum / Interface name
    std::size_t typeId = 0;   // Struct / Enum / Interface ID
    bool isVariadic = false;  // Function param variadic flag (on last param element type)

    std::vector<TypePtr> params;     // Array(1), Dict(2), Tuple(N), Optional(1), Generator(1), Task(1), Function(params)
    TypePtr variadicElem;            // Function variadic element type (nullable)
    TypePtr returnType;              // Function return type (nullable)
    std::size_t minParams = 0;       // Function min required params

    bool isAny() const noexcept { return kind == TypeKind::Any; }
    bool isUnknown() const noexcept { return kind == TypeKind::Unknown; }
    bool isNever() const noexcept { return kind == TypeKind::Never; }
    bool isVoid() const noexcept { return kind == TypeKind::Void; }
    bool isNull() const noexcept { return kind == TypeKind::Null; }
    bool isOptional() const noexcept { return kind == TypeKind::Optional; }
    bool isNumeric() const noexcept { return kind == TypeKind::Int || kind == TypeKind::Float; }
    bool isDynamic() const noexcept { return kind == TypeKind::Any || kind == TypeKind::Unknown; }

    TypePtr unwrapOptional() const {
        if (kind == TypeKind::Optional && !params.empty()) {
            return params[0];
        }
        return nullptr;
    }

    std::string toString() const;
    bool equals(const Type& other) const;

    static TypePtr makeAny();
    static TypePtr makeUnknown();
    static TypePtr makeNever();
    static TypePtr makeVoid();
    static TypePtr makeNull();
    static TypePtr makeBool();
    static TypePtr makeInt();
    static TypePtr makeFloat();
    static TypePtr makeString();
    static TypePtr makeRange();
    static TypePtr makeArray(TypePtr elem);
    static TypePtr makeDict(TypePtr key, TypePtr val);
    static TypePtr makeTuple(std::vector<TypePtr> elems);
    static TypePtr makeOptional(TypePtr inner);
    static TypePtr makeFunction(std::vector<TypePtr> paramTypes,
                                TypePtr returnType,
                                std::size_t minParams = 0,
                                TypePtr variadicElem = nullptr);
    static TypePtr makeStruct(std::size_t typeId, std::string name);
    static TypePtr makeEnum(std::size_t typeId, std::string name);
    static TypePtr makeInterface(std::size_t typeId, std::string name);
    static TypePtr makeGenerator(TypePtr yieldType);
    static TypePtr makeTask(TypePtr resultType);
};

// Runtime descriptor stored in BytecodeProgram for CheckType / IsType / CastType
// and stdlib type inspection without needing AST or semantic objects at runtime.
struct RuntimeTypeDesc {
    TypeKind kind = TypeKind::Any;
    std::string displayName;
    std::size_t nominalId = 0;                 // struct / enum / interface id
    std::vector<std::size_t> childTypeIds;     // element / key+val / tuple elems / optional inner / etc.
    std::vector<std::size_t> interfaceMethods; // unused placeholder; conformance uses struct->interfaces
};

struct MethodSignature {
    std::string name;
    TypePtr type; // Function type WITHOUT implicit 'self'
    bool isAsync = false;
    bool isGenerator = false;
};

struct StructTypeInfo {
    std::size_t id = 0;
    std::string name;
    std::vector<std::string> fieldNames;
    std::vector<TypePtr> fieldTypes;
    std::vector<bool> fieldHasDefault;
    std::unordered_map<std::string, std::size_t> fieldIndex;
    std::unordered_map<std::string, MethodSignature> methods;
    std::vector<std::size_t> declaredInterfaces;
};

struct EnumTypeInfo {
    std::size_t id = 0;
    std::string name;
    std::vector<std::string> variantNames;
    std::unordered_map<std::string, std::size_t> variantIndex;
};

struct InterfaceTypeInfo {
    std::size_t id = 0;
    std::string name;
    std::vector<MethodSignature> methods;
};

class TypeContext {
public:
    const StructTypeInfo* findStruct(std::size_t id) const;
    const EnumTypeInfo* findEnum(std::size_t id) const;
    const InterfaceTypeInfo* findInterface(std::size_t id) const;

    void registerStruct(StructTypeInfo info);
    void registerEnum(EnumTypeInfo info);
    void registerInterface(InterfaceTypeInfo info);

    bool structSatisfiesInterface(std::size_t structId,
                                  std::size_t interfaceId,
                                  std::string* outReason = nullptr) const;
    bool isAssignableTo(const TypePtr& target, const TypePtr& source) const;
    bool needsRuntimeCheck(const TypePtr& target, const TypePtr& source) const;
    TypePtr commonType(const TypePtr& a, const TypePtr& b) const;

private:
    std::unordered_map<std::size_t, StructTypeInfo> structs_;
    std::unordered_map<std::size_t, EnumTypeInfo> enums_;
    std::unordered_map<std::size_t, InterfaceTypeInfo> interfaces_;
};

std::string typeKindName(TypeKind kind);

} // namespace muz
