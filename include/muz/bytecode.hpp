#pragma once

#include "muz/common.hpp"
#include "muz/types.hpp"
#include "muz/value.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace muz {

enum class OpCode : std::uint8_t {
    PushConst = 0,
    PushNull,
    PushTrue,
    PushFalse,
    Pop,
    Dup,
    Dup2,

    LoadLocal,
    StoreLocal,
    LoadGlobal,
    StoreGlobal,
    LoadBuiltin,
    LoadUpvalue,
    StoreUpvalue,
    CloseUpvalues,

    Add,
    Sub,
    Mul,
    Div,
    Mod,
    Negate,
    Not,

    Equal,
    NotEqual,
    Less,
    LessEqual,
    Greater,
    GreaterEqual,

    BuildArray,
    BuildDict,
    IndexGet,
    IndexSet,
    IterLen,
    IterGet,

    Closure,

    Jump,
    JumpIfFalse,
    JumpIfTrue,

    PushTry,
    PopTry,
    Throw,

    Call,
    Return,
    Halt,

    // ===== Phase 6 (MUZ 0.4.0) =====
    BuildTuple,        // u32 count
    BuildStruct,       // u32 structTypeId
    LoadField,         // u32 nameConstIdx
    StoreField,        // u32 nameConstIdx
    MakeEnum,          // u32 enumTypeId, u32 variantIndex
    CheckType,         // u32 typeDescIdx
    IsType,            // u32 typeDescIdx
    CastType,          // u32 typeDescIdx
    JumpIfNull,        // u32 targetIp (peeks TOS; jumps if null)
    JumpIfNotNull,     // u32 targetIp (peeks TOS; jumps if not null)
    JumpIfNotUnset,    // u32 localSlot, u32 targetIp (default arg skip)
    BuildRange,        // pops end, start; pushes Range
    Yield,             // pops value, suspends generator
    Await,             // pops task/value, waits cooperatively
    IterStep,          // u32 iterSlot, u32 indexSlot, u32 outVarSlot, u32 doneJumpIp
    UnpackTuple,       // u32 expectedLen (checks tuple/array length)
    UnpackArray,       // u32 expectedLen (checks array/tuple length)
    UnpackCheckStruct, // u32 structTypeId
    MatchEnum,         // u32 enumTypeId, u32 variantIndex (peeks TOS, pushes bool)
    MatchStruct,       // u32 structTypeId (peeks TOS, pushes bool)
    MatchTupleLen,     // u32 expectedLen (peeks TOS, pushes bool)
    MatchArrayLen,     // u32 expectedLen (peeks TOS, pushes bool)
    MatchDictHasKey,   // u32 keyConstIdx (peeks TOS, pushes bool)
    TupleGet           // u32 index (pops tuple/array, pushes element)
};

std::string opCodeName(OpCode op);
bool isValidOpCode(std::uint8_t byte) noexcept;

struct Chunk {
    std::vector<std::uint8_t> code;
    std::vector<Value> constants;
    std::vector<SourceLocation> locations;

    std::size_t addConstant(Value val);
    void emitByte(std::uint8_t byte, const SourceLocation& loc);
    void emitOp(OpCode op, const SourceLocation& loc);
    void emitU32(std::uint32_t value, const SourceLocation& loc);

    std::size_t emitJump(OpCode op, const SourceLocation& loc);
    void patchJump(std::size_t operandOffset, std::uint32_t targetIp);

    std::uint32_t readU32(std::size_t offset) const;
    bool readU32Checked(std::size_t offset, std::uint32_t& outValue) const noexcept;
    std::string disassemble(const std::string& name) const;
};

struct FunctionObject {
    std::string name;
    std::size_t arity = 0;        // total declared params (incl. variadic)
    std::size_t minArity = 0;     // required params (defaults & variadic excluded)
    std::size_t localCount = 0;
    std::size_t upvalueCount = 0;
    bool isVariadic = false;
    std::size_t variadicSlot = 0;
    bool isAsync = false;
    bool isGenerator = false;
    bool isMethod = false;
    std::size_t returnTypeId = 0;
    std::vector<std::string> localNames;
    Chunk chunk;
};

struct ModuleMeta {
    std::string id;
    std::string name;
    std::size_t namespaceGlobalSlot = 0;
    std::size_t initStateGlobalSlot = 0;
    bool hasRuntimeSlots = false;
};

struct StructMeta {
    std::size_t typeId = 0;
    std::string name;
    std::vector<std::string> fieldNames;
    std::vector<std::size_t> fieldTypeIds;
    std::vector<std::pair<std::string, std::size_t>> methods; // methodName -> fnIdx
    std::vector<std::size_t> interfaceIds;
};

struct EnumMeta {
    std::size_t typeId = 0;
    std::string name;
    std::vector<std::string> variantNames;
};

struct InterfaceMeta {
    std::size_t typeId = 0;
    std::string name;
    std::vector<std::string> methodNames;
};

struct BytecodeProgram {
    std::vector<FunctionObject> functions;
    std::size_t globalCount = 0;
    std::vector<std::string> globalNames;
    std::vector<ModuleMeta> modules;
    std::vector<RuntimeTypeDesc> types;
    std::vector<StructMeta> structs;
    std::vector<EnumMeta> enums;
    std::vector<InterfaceMeta> interfaces;

    std::size_t findOrAddTypeDesc(RuntimeTypeDesc desc);
    const StructMeta* findStructMeta(std::size_t typeId) const;
    const EnumMeta* findEnumMeta(std::size_t typeId) const;

    std::string disassemble() const;
};

bool validateBytecode(const BytecodeProgram& program,
                      std::size_t builtinCount,
                      std::string& outError);

inline constexpr std::uint32_t MUZ_BYTECODE_FORMAT_VERSION = 1;

bool serializeBytecode(const BytecodeProgram& program,
                       std::vector<std::uint8_t>& outBytes,
                       std::string& outError);

bool deserializeBytecode(const std::vector<std::uint8_t>& bytes,
                         std::size_t builtinCount,
                         BytecodeProgram& outProgram,
                         std::string& outError);

bool saveBytecodeFile(const std::string& path,
                      const BytecodeProgram& program,
                      std::string& outError);

bool loadBytecodeFile(const std::string& path,
                      std::size_t builtinCount,
                      BytecodeProgram& outProgram,
                      std::string& outError);

} // namespace muz
