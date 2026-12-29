#include "muz/bytecode.hpp"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace muz {

std::string opCodeName(OpCode op) {
    switch (op) {
        case OpCode::PushConst:         return "PUSH_CONST";
        case OpCode::PushNull:          return "PUSH_NULL";
        case OpCode::PushTrue:          return "PUSH_TRUE";
        case OpCode::PushFalse:         return "PUSH_FALSE";
        case OpCode::Pop:               return "POP";
        case OpCode::Dup:               return "DUP";
        case OpCode::Dup2:              return "DUP2";
        case OpCode::LoadLocal:         return "LOAD_LOCAL";
        case OpCode::StoreLocal:        return "STORE_LOCAL";
        case OpCode::LoadGlobal:        return "LOAD_GLOBAL";
        case OpCode::StoreGlobal:       return "STORE_GLOBAL";
        case OpCode::LoadBuiltin:       return "LOAD_BUILTIN";
        case OpCode::LoadUpvalue:       return "LOAD_UPVALUE";
        case OpCode::StoreUpvalue:      return "STORE_UPVALUE";
        case OpCode::CloseUpvalues:     return "CLOSE_UPVALUES";
        case OpCode::Add:               return "ADD";
        case OpCode::Sub:               return "SUB";
        case OpCode::Mul:               return "MUL";
        case OpCode::Div:               return "DIV";
        case OpCode::Mod:               return "MOD";
        case OpCode::Negate:            return "NEGATE";
        case OpCode::Not:               return "NOT";
        case OpCode::Equal:             return "EQUAL";
        case OpCode::NotEqual:          return "NOT_EQUAL";
        case OpCode::Less:              return "LESS";
        case OpCode::LessEqual:         return "LESS_EQUAL";
        case OpCode::Greater:           return "GREATER";
        case OpCode::GreaterEqual:      return "GREATER_EQUAL";
        case OpCode::BuildArray:        return "BUILD_ARRAY";
        case OpCode::BuildDict:         return "BUILD_DICT";
        case OpCode::IndexGet:          return "INDEX_GET";
        case OpCode::IndexSet:          return "INDEX_SET";
        case OpCode::IterLen:           return "ITER_LEN";
        case OpCode::IterGet:           return "ITER_GET";
        case OpCode::Closure:           return "CLOSURE";
        case OpCode::Jump:              return "JUMP";
        case OpCode::JumpIfFalse:       return "JUMP_IF_FALSE";
        case OpCode::JumpIfTrue:        return "JUMP_IF_TRUE";
        case OpCode::PushTry:           return "PUSH_TRY";
        case OpCode::PopTry:            return "POP_TRY";
        case OpCode::Throw:             return "THROW";
        case OpCode::Call:              return "CALL";
        case OpCode::Return:            return "RETURN";
        case OpCode::Halt:              return "HALT";
        case OpCode::BuildTuple:        return "BUILD_TUPLE";
        case OpCode::BuildStruct:       return "BUILD_STRUCT";
        case OpCode::LoadField:         return "LOAD_FIELD";
        case OpCode::StoreField:        return "STORE_FIELD";
        case OpCode::MakeEnum:          return "MAKE_ENUM";
        case OpCode::CheckType:         return "CHECK_TYPE";
        case OpCode::IsType:            return "IS_TYPE";
        case OpCode::CastType:          return "CAST_TYPE";
        case OpCode::JumpIfNull:        return "JUMP_IF_NULL";
        case OpCode::JumpIfNotNull:     return "JUMP_IF_NOT_NULL";
        case OpCode::JumpIfNotUnset:    return "JUMP_IF_NOT_UNSET";
        case OpCode::BuildRange:        return "BUILD_RANGE";
        case OpCode::Yield:             return "YIELD";
        case OpCode::Await:             return "AWAIT";
        case OpCode::IterStep:          return "ITER_STEP";
        case OpCode::UnpackTuple:       return "UNPACK_TUPLE";
        case OpCode::UnpackArray:       return "UNPACK_ARRAY";
        case OpCode::UnpackCheckStruct: return "UNPACK_CHECK_STRUCT";
        case OpCode::MatchEnum:         return "MATCH_ENUM";
        case OpCode::MatchStruct:       return "MATCH_STRUCT";
        case OpCode::MatchTupleLen:     return "MATCH_TUPLE_LEN";
        case OpCode::MatchArrayLen:     return "MATCH_ARRAY_LEN";
        case OpCode::MatchDictHasKey:   return "MATCH_DICT_HAS_KEY";
        case OpCode::TupleGet:          return "TUPLE_GET";
    }
    return "UNKNOWN";
}

bool isValidOpCode(std::uint8_t byte) noexcept {
    return byte <= static_cast<std::uint8_t>(OpCode::TupleGet);
}

std::size_t Chunk::addConstant(Value val) {
    constants.push_back(std::move(val));
    return constants.size() - 1;
}

void Chunk::emitByte(std::uint8_t byte, const SourceLocation& loc) {
    code.push_back(byte);
    locations.push_back(loc);
}

void Chunk::emitOp(OpCode op, const SourceLocation& loc) {
    emitByte(static_cast<std::uint8_t>(op), loc);
}

void Chunk::emitU32(std::uint32_t value, const SourceLocation& loc) {
    emitByte(static_cast<std::uint8_t>((value >> 24) & 0xFF), loc);
    emitByte(static_cast<std::uint8_t>((value >> 16) & 0xFF), loc);
    emitByte(static_cast<std::uint8_t>((value >> 8) & 0xFF), loc);
    emitByte(static_cast<std::uint8_t>(value & 0xFF), loc);
}

std::size_t Chunk::emitJump(OpCode op, const SourceLocation& loc) {
    emitOp(op, loc);
    std::size_t operandOffset = code.size();
    emitU32(0, loc);
    return operandOffset;
}

void Chunk::patchJump(std::size_t operandOffset, std::uint32_t targetIp) {
    code[operandOffset + 0] = static_cast<std::uint8_t>((targetIp >> 24) & 0xFF);
    code[operandOffset + 1] = static_cast<std::uint8_t>((targetIp >> 16) & 0xFF);
    code[operandOffset + 2] = static_cast<std::uint8_t>((targetIp >> 8) & 0xFF);
    code[operandOffset + 3] = static_cast<std::uint8_t>(targetIp & 0xFF);
}

std::uint32_t Chunk::readU32(std::size_t offset) const {
    return (static_cast<std::uint32_t>(code[offset]) << 24) |
           (static_cast<std::uint32_t>(code[offset + 1]) << 16) |
           (static_cast<std::uint32_t>(code[offset + 2]) << 8) |
           static_cast<std::uint32_t>(code[offset + 3]);
}

bool Chunk::readU32Checked(std::size_t offset, std::uint32_t& outValue) const noexcept {
    if (offset > code.size() || code.size() - offset < 4) {
        return false;
    }
    outValue = (static_cast<std::uint32_t>(code[offset]) << 24) |
               (static_cast<std::uint32_t>(code[offset + 1]) << 16) |
               (static_cast<std::uint32_t>(code[offset + 2]) << 8) |
               static_cast<std::uint32_t>(code[offset + 3]);
    return true;
}

std::size_t BytecodeProgram::findOrAddTypeDesc(RuntimeTypeDesc desc) {
    for (std::size_t i = 0; i < types.size(); ++i) {
        const auto& t = types[i];
        if (t.kind == desc.kind &&
            t.nominalId == desc.nominalId &&
            t.displayName == desc.displayName &&
            t.childTypeIds == desc.childTypeIds) {
            return i;
        }
    }
    types.push_back(std::move(desc));
    return types.size() - 1;
}

const StructMeta* BytecodeProgram::findStructMeta(std::size_t typeId) const {
    for (const auto& s : structs) {
        if (s.typeId == typeId) return &s;
    }
    return nullptr;
}

const EnumMeta* BytecodeProgram::findEnumMeta(std::size_t typeId) const {
    for (const auto& e : enums) {
        if (e.typeId == typeId) return &e;
    }
    return nullptr;
}

std::string Chunk::disassemble(const std::string& name) const {
    std::ostringstream oss;
    oss << "== " << name << " ==\n";
    std::size_t offset = 0;
    while (offset < code.size()) {
        std::uint8_t rawOp = code[offset];
        SourceLocation loc = offset < locations.size() ? locations[offset] : SourceLocation{};
        oss << std::right << std::setw(4) << std::setfill('0') << offset << "  "
            << std::setw(4) << std::setfill(' ') << loc.line << ":"
            << std::left << std::setw(3) << loc.column << "  ";

        if (!isValidOpCode(rawOp)) {
            oss << std::left << std::setw(18) << "INVALID"
                << "0x" << std::hex << static_cast<unsigned>(rawOp) << std::dec << "\n";
            ++offset;
            continue;
        }

        OpCode op = static_cast<OpCode>(rawOp);
        oss << std::left << std::setw(18) << opCodeName(op);
        ++offset;

        switch (op) {
            case OpCode::PushConst:
            case OpCode::LoadField:
            case OpCode::StoreField:
            case OpCode::MatchDictHasKey: {
                std::uint32_t idx = 0;
                if (!readU32Checked(offset, idx)) {
                    oss << "<truncated operand>";
                    offset = code.size();
                    break;
                }
                offset += 4;
                oss << idx;
                if (idx < constants.size()) {
                    oss << " (" << constants[idx].inspect() << ")";
                }
                break;
            }
            case OpCode::LoadLocal:
            case OpCode::StoreLocal:
            case OpCode::LoadGlobal:
            case OpCode::StoreGlobal:
            case OpCode::LoadBuiltin:
            case OpCode::LoadUpvalue:
            case OpCode::StoreUpvalue:
            case OpCode::CloseUpvalues:
            case OpCode::BuildArray:
            case OpCode::BuildTuple:
            case OpCode::BuildStruct:
            case OpCode::BuildDict:
            case OpCode::Call:
            case OpCode::Jump:
            case OpCode::JumpIfFalse:
            case OpCode::JumpIfTrue:
            case OpCode::JumpIfNull:
            case OpCode::JumpIfNotNull:
            case OpCode::CheckType:
            case OpCode::IsType:
            case OpCode::CastType:
            case OpCode::UnpackTuple:
            case OpCode::UnpackArray:
            case OpCode::UnpackCheckStruct:
            case OpCode::MatchStruct:
            case OpCode::MatchTupleLen:
            case OpCode::MatchArrayLen:
            case OpCode::TupleGet: {
                std::uint32_t val = 0;
                if (!readU32Checked(offset, val)) {
                    oss << "<truncated operand>";
                    offset = code.size();
                    break;
                }
                offset += 4;
                oss << val;
                break;
            }
            case OpCode::PushTry:
            case OpCode::MakeEnum:
            case OpCode::MatchEnum:
            case OpCode::JumpIfNotUnset: {
                std::uint32_t a = 0, b = 0;
                if (!readU32Checked(offset, a) || !readU32Checked(offset + 4, b)) {
                    oss << "<truncated operand>";
                    offset = code.size();
                    break;
                }
                offset += 8;
                oss << a << ", " << b;
                break;
            }
            case OpCode::IterStep: {
                std::uint32_t a = 0, b = 0, c = 0, d = 0;
                if (!readU32Checked(offset, a) || !readU32Checked(offset + 4, b) ||
                    !readU32Checked(offset + 8, c) || !readU32Checked(offset + 12, d)) {
                    oss << "<truncated operand>";
                    offset = code.size();
                    break;
                }
                offset += 16;
                oss << "iter=" << a << ", idx=" << b << ", var=" << c << ", end=" << d;
                break;
            }
            case OpCode::Closure: {
                std::uint32_t fnIdx = 0;
                std::uint32_t upCount = 0;
                if (!readU32Checked(offset, fnIdx) || !readU32Checked(offset + 4, upCount)) {
                    oss << "<truncated operand>";
                    offset = code.size();
                    break;
                }
                offset += 8;
                oss << "fn#" << fnIdx << " (upvalues=" << upCount << ")";
                for (std::uint32_t i = 0; i < upCount; ++i) {
                    if (offset >= code.size() || code.size() - offset < 5) {
                        oss << " <truncated upvalue>";
                        offset = code.size();
                        break;
                    }
                    std::uint8_t isLocal = code[offset++];
                    std::uint32_t idx = 0;
                    readU32Checked(offset, idx);
                    offset += 4;
                    oss << " [" << (isLocal ? "local" : "upval") << ":" << idx << "]";
                }
                break;
            }
            default:
                break;
        }
        oss << "\n";
    }
    return oss.str();
}

std::string BytecodeProgram::disassemble() const {
    std::ostringstream oss;
    for (std::size_t i = 0; i < functions.size(); ++i) {
        const auto& fn = functions[i];
        std::ostringstream header;
        header << "fn#" << i << " " << fn.name
               << " (arity=" << fn.arity << ", locals=" << fn.localCount;
        if (fn.isAsync) header << ", async";
        if (fn.isGenerator) header << ", generator";
        if (fn.isVariadic) header << ", variadic";
        header << ")";
        oss << fn.chunk.disassemble(header.str());
        if (i + 1 < functions.size()) {
            oss << "\n";
        }
    }
    return oss.str();
}

bool validateBytecode(const BytecodeProgram& program,
                      std::size_t builtinCount,
                      std::string& outError) {
    outError.clear();
    if (program.functions.empty()) {
        return true;
    }

    std::unordered_set<std::size_t> structIds;
    for (const auto& s : program.structs) {
        structIds.insert(s.typeId);
    }
    std::unordered_set<std::size_t> enumIds;
    for (const auto& e : program.enums) {
        enumIds.insert(e.typeId);
    }

    for (std::size_t fnIdx = 0; fnIdx < program.functions.size(); ++fnIdx) {
        const FunctionObject& fn = program.functions[fnIdx];
        const Chunk& chunk = fn.chunk;
        const std::size_t codeSize = chunk.code.size();

        if (fn.arity > fn.localCount) {
            outError = "Invalid bytecode in function '" + fn.name + "': arity exceeds local slot count.";
            return false;
        }

        std::vector<std::uint8_t> instrStarts(codeSize, 0);
        std::vector<std::uint32_t> jumpTargets;

        std::size_t offset = 0;
        while (offset < codeSize) {
            instrStarts[offset] = 1;
            std::uint8_t rawOp = chunk.code[offset++];
            if (!isValidOpCode(rawOp)) {
                outError = "Invalid bytecode opcode " + std::to_string(static_cast<unsigned>(rawOp)) +
                           " in function '" + fn.name + "' at offset " + std::to_string(offset - 1) + ".";
                return false;
            }
            OpCode op = static_cast<OpCode>(rawOp);

            switch (op) {
                case OpCode::PushConst:
                case OpCode::LoadField:
                case OpCode::StoreField:
                case OpCode::MatchDictHasKey: {
                    std::uint32_t idx = 0;
                    if (!chunk.readU32Checked(offset, idx)) {
                        outError = "Truncated constant index operand for " + opCodeName(op) +
                                   " in function '" + fn.name + "'.";
                        return false;
                    }
                    offset += 4;
                    if (idx >= chunk.constants.size()) {
                        outError = "Constant index out of range in function '" + fn.name + "'.";
                        return false;
                    }
                    break;
                }
                case OpCode::LoadLocal:
                case OpCode::StoreLocal: {
                    std::uint32_t slot = 0;
                    if (!chunk.readU32Checked(offset, slot)) {
                        outError = "Truncated local slot operand in function '" + fn.name + "'.";
                        return false;
                    }
                    offset += 4;
                    if (slot >= fn.localCount) {
                        outError = "Local variable slot out of range in function '" + fn.name + "'.";
                        return false;
                    }
                    break;
                }
                case OpCode::LoadGlobal:
                case OpCode::StoreGlobal: {
                    std::uint32_t slot = 0;
                    if (!chunk.readU32Checked(offset, slot)) {
                        outError = "Truncated global slot operand in function '" + fn.name + "'.";
                        return false;
                    }
                    offset += 4;
                    if (slot >= program.globalCount) {
                        outError = "Global variable slot out of range in function '" + fn.name + "'.";
                        return false;
                    }
                    break;
                }
                case OpCode::LoadBuiltin: {
                    std::uint32_t idx = 0;
                    if (!chunk.readU32Checked(offset, idx)) {
                        outError = "Truncated LOAD_BUILTIN operand in function '" + fn.name + "'.";
                        return false;
                    }
                    offset += 4;
                    if (idx >= builtinCount) {
                        outError = "Built-in index out of range in function '" + fn.name + "'.";
                        return false;
                    }
                    break;
                }
                case OpCode::LoadUpvalue:
                case OpCode::StoreUpvalue: {
                    std::uint32_t idx = 0;
                    if (!chunk.readU32Checked(offset, idx)) {
                        outError = "Truncated upvalue slot operand in function '" + fn.name + "'.";
                        return false;
                    }
                    offset += 4;
                    if (idx >= fn.upvalueCount) {
                        outError = "Upvalue slot out of range in function '" + fn.name + "'.";
                        return false;
                    }
                    break;
                }
                case OpCode::CloseUpvalues: {
                    std::uint32_t startSlot = 0;
                    if (!chunk.readU32Checked(offset, startSlot)) {
                        outError = "Truncated CLOSE_UPVALUES operand in function '" + fn.name + "'.";
                        return false;
                    }
                    offset += 4;
                    if (startSlot > fn.localCount) {
                        outError = "CLOSE_UPVALUES slot out of range in function '" + fn.name + "'.";
                        return false;
                    }
                    break;
                }
                case OpCode::BuildArray:
                case OpCode::BuildTuple:
                case OpCode::BuildDict:
                case OpCode::Call:
                case OpCode::UnpackTuple:
                case OpCode::UnpackArray:
                case OpCode::MatchTupleLen:
                case OpCode::MatchArrayLen:
                case OpCode::TupleGet: {
                    std::uint32_t count = 0;
                    if (!chunk.readU32Checked(offset, count)) {
                        outError = "Truncated count operand for " + opCodeName(op) +
                                   " in function '" + fn.name + "'.";
                        return false;
                    }
                    offset += 4;
                    break;
                }
                case OpCode::BuildStruct:
                case OpCode::UnpackCheckStruct:
                case OpCode::MatchStruct: {
                    std::uint32_t typeId = 0;
                    if (!chunk.readU32Checked(offset, typeId)) {
                        outError = "Truncated struct type ID operand in function '" + fn.name + "'.";
                        return false;
                    }
                    offset += 4;
                    if (structIds.find(typeId) == structIds.end()) {
                        outError = "Struct type ID " + std::to_string(typeId) +
                                   " not found in bytecode metadata.";
                        return false;
                    }
                    break;
                }
                case OpCode::CheckType:
                case OpCode::IsType:
                case OpCode::CastType: {
                    std::uint32_t typeDescIdx = 0;
                    if (!chunk.readU32Checked(offset, typeDescIdx)) {
                        outError = "Truncated type descriptor operand in function '" + fn.name + "'.";
                        return false;
                    }
                    offset += 4;
                    if (typeDescIdx >= program.types.size()) {
                        outError = "Type descriptor index out of range in function '" + fn.name + "'.";
                        return false;
                    }
                    break;
                }
                case OpCode::MakeEnum:
                case OpCode::MatchEnum: {
                    std::uint32_t enumId = 0, variantIdx = 0;
                    if (!chunk.readU32Checked(offset, enumId) ||
                        !chunk.readU32Checked(offset + 4, variantIdx)) {
                        outError = "Truncated enum operand in function '" + fn.name + "'.";
                        return false;
                    }
                    offset += 8;
                    if (enumIds.find(enumId) == enumIds.end()) {
                        outError = "Enum type ID " + std::to_string(enumId) + " not found in bytecode metadata.";
                        return false;
                    }
                    break;
                }
                case OpCode::Jump:
                case OpCode::JumpIfFalse:
                case OpCode::JumpIfTrue:
                case OpCode::JumpIfNull:
                case OpCode::JumpIfNotNull: {
                    std::uint32_t targetIp = 0;
                    if (!chunk.readU32Checked(offset, targetIp)) {
                        outError = "Truncated jump target in function '" + fn.name + "'.";
                        return false;
                    }
                    offset += 4;
                    jumpTargets.push_back(targetIp);
                    break;
                }
                case OpCode::JumpIfNotUnset: {
                    std::uint32_t slot = 0, targetIp = 0;
                    if (!chunk.readU32Checked(offset, slot) ||
                        !chunk.readU32Checked(offset + 4, targetIp)) {
                        outError = "Truncated JUMP_IF_NOT_UNSET operand in function '" + fn.name + "'.";
                        return false;
                    }
                    offset += 8;
                    if (slot >= fn.localCount) {
                        outError = "JUMP_IF_NOT_UNSET local slot out of range in function '" + fn.name + "'.";
                        return false;
                    }
                    jumpTargets.push_back(targetIp);
                    break;
                }
                case OpCode::IterStep: {
                    std::uint32_t iterSlot = 0, idxSlot = 0, varSlot = 0, endIp = 0;
                    if (!chunk.readU32Checked(offset, iterSlot) ||
                        !chunk.readU32Checked(offset + 4, idxSlot) ||
                        !chunk.readU32Checked(offset + 8, varSlot) ||
                        !chunk.readU32Checked(offset + 12, endIp)) {
                        outError = "Truncated ITER_STEP operand in function '" + fn.name + "'.";
                        return false;
                    }
                    offset += 16;
                    if (iterSlot >= fn.localCount || idxSlot >= fn.localCount || varSlot >= fn.localCount) {
                        outError = "ITER_STEP local slot out of range in function '" + fn.name + "'.";
                        return false;
                    }
                    jumpTargets.push_back(endIp);
                    break;
                }
                case OpCode::PushTry: {
                    std::uint32_t catchIp = 0;
                    std::uint32_t closeSlot = 0;
                    if (!chunk.readU32Checked(offset, catchIp) ||
                        !chunk.readU32Checked(offset + 4, closeSlot)) {
                        outError = "Truncated PUSH_TRY operand in function '" + fn.name + "'.";
                        return false;
                    }
                    offset += 8;
                    if (closeSlot > fn.localCount) {
                        outError = "PUSH_TRY close slot out of range in function '" + fn.name + "'.";
                        return false;
                    }
                    jumpTargets.push_back(catchIp);
                    break;
                }
                case OpCode::Closure: {
                    std::uint32_t targetFnIdx = 0;
                    std::uint32_t upCount = 0;
                    if (!chunk.readU32Checked(offset, targetFnIdx) ||
                        !chunk.readU32Checked(offset + 4, upCount)) {
                        outError = "Truncated CLOSURE operand in function '" + fn.name + "'.";
                        return false;
                    }
                    offset += 8;
                    if (targetFnIdx >= program.functions.size()) {
                        outError = "CLOSURE function index out of range in function '" + fn.name + "'.";
                        return false;
                    }
                    if (upCount != program.functions[targetFnIdx].upvalueCount) {
                        outError = "CLOSURE upvalue count mismatch in function '" + fn.name + "'.";
                        return false;
                    }
                    if (upCount > (codeSize - offset) / 5) {
                        outError = "Truncated CLOSURE upvalue descriptor list in function '" + fn.name + "'.";
                        return false;
                    }
                    for (std::uint32_t i = 0; i < upCount; ++i) {
                        std::uint8_t isLocal = chunk.code[offset++];
                        std::uint32_t slot = 0;
                        chunk.readU32Checked(offset, slot);
                        offset += 4;
                        if (isLocal != 0 && isLocal != 1) {
                            outError = "Invalid CLOSURE upvalue locality flag in function '" + fn.name + "'.";
                            return false;
                        }
                        if (isLocal != 0) {
                            if (slot >= fn.localCount) {
                                outError = "CLOSURE local upvalue slot out of range in function '" + fn.name + "'.";
                                return false;
                            }
                        } else if (slot >= fn.upvalueCount) {
                            outError = "CLOSURE parent upvalue slot out of range in function '" + fn.name + "'.";
                            return false;
                        }
                    }
                    break;
                }
                default:
                    break;
            }
        }

        for (std::uint32_t target : jumpTargets) {
            if (target >= codeSize || instrStarts[target] == 0) {
                outError = "Invalid jump or catch target " + std::to_string(target) +
                           " in function '" + fn.name + "'.";
                return false;
            }
        }
    }

    for (const auto& mod : program.modules) {
        if (mod.hasRuntimeSlots) {
            if (mod.namespaceGlobalSlot >= program.globalCount ||
                mod.initStateGlobalSlot >= program.globalCount) {
                outError = "Module metadata global slot out of range for module '" + mod.name + "'.";
                return false;
            }
        }
    }

    return true;
}

namespace {

constexpr char kMbcMagic[8] = {'M', 'U', 'Z', 'B', 'C', '0', '0', '1'};
constexpr std::uint32_t kMaxSectionCount = 10'000'000U;
constexpr std::uint32_t kMaxStringBytes = 64U * 1024U * 1024U;

void writeU8(std::vector<std::uint8_t>& buf, std::uint8_t v) {
    buf.push_back(v);
}

void writeU32(std::vector<std::uint8_t>& buf, std::uint32_t v) {
    buf.push_back(static_cast<std::uint8_t>((v >> 24) & 0xFF));
    buf.push_back(static_cast<std::uint8_t>((v >> 16) & 0xFF));
    buf.push_back(static_cast<std::uint8_t>((v >> 8) & 0xFF));
    buf.push_back(static_cast<std::uint8_t>(v & 0xFF));
}

void writeU64(std::vector<std::uint8_t>& buf, std::uint64_t v) {
    for (int shift = 56; shift >= 0; shift -= 8) {
        buf.push_back(static_cast<std::uint8_t>((v >> shift) & 0xFF));
    }
}

void writeStr(std::vector<std::uint8_t>& buf, const std::string& s) {
    writeU32(buf, static_cast<std::uint32_t>(s.size()));
    buf.insert(buf.end(), s.begin(), s.end());
}

struct ByteReader {
    const std::vector<std::uint8_t>& data;
    std::size_t pos = 0;

    bool has(std::size_t n) const noexcept {
        return n <= data.size() && pos <= data.size() - n;
    }

    bool readU8(std::uint8_t& out) noexcept {
        if (!has(1)) return false;
        out = data[pos++];
        return true;
    }

    bool readU32(std::uint32_t& out) noexcept {
        if (!has(4)) return false;
        out = (static_cast<std::uint32_t>(data[pos]) << 24) |
              (static_cast<std::uint32_t>(data[pos + 1]) << 16) |
              (static_cast<std::uint32_t>(data[pos + 2]) << 8) |
              static_cast<std::uint32_t>(data[pos + 3]);
        pos += 4;
        return true;
    }

    bool readCount(std::uint32_t& out, std::size_t minBytesPerElem = 1) noexcept {
        if (!readU32(out)) return false;
        if (out > kMaxSectionCount) return false;
        if (minBytesPerElem > 0 && static_cast<std::size_t>(out) > (data.size() - pos) / minBytesPerElem) {
            return false;
        }
        return true;
    }

    bool readU64(std::uint64_t& out) noexcept {
        if (!has(8)) return false;
        out = 0;
        for (int i = 0; i < 8; ++i) {
            out = (out << 8) | static_cast<std::uint64_t>(data[pos++]);
        }
        return true;
    }

    bool readStr(std::string& out) {
        std::uint32_t len = 0;
        if (!readU32(len)) return false;
        if (len > kMaxStringBytes || !has(len)) return false;
        out.assign(reinterpret_cast<const char*>(data.data() + pos), len);
        pos += len;
        return true;
    }
};

bool isValidTypeKindByte(std::uint8_t b) noexcept {
    return b <= static_cast<std::uint8_t>(TypeKind::Task);
}

} // namespace

bool serializeBytecode(const BytecodeProgram& program,
                       std::vector<std::uint8_t>& outBytes,
                       std::string& outError) {
    outError.clear();
    outBytes.clear();
    outBytes.reserve(256);

    for (std::size_t i = 0; i < 8; ++i) {
        outBytes.push_back(static_cast<std::uint8_t>(kMbcMagic[i]));
    }
    writeU32(outBytes, MUZ_BYTECODE_FORMAT_VERSION);

    writeU32(outBytes, static_cast<std::uint32_t>(program.globalCount));
    writeU32(outBytes, static_cast<std::uint32_t>(program.globalNames.size()));
    for (const auto& gname : program.globalNames) {
        writeStr(outBytes, gname);
    }

    writeU32(outBytes, static_cast<std::uint32_t>(program.types.size()));
    for (const auto& t : program.types) {
        writeU8(outBytes, static_cast<std::uint8_t>(t.kind));
        writeU32(outBytes, static_cast<std::uint32_t>(t.nominalId));
        writeStr(outBytes, t.displayName);
        writeU32(outBytes, static_cast<std::uint32_t>(t.childTypeIds.size()));
        for (std::size_t cid : t.childTypeIds) {
            writeU32(outBytes, static_cast<std::uint32_t>(cid));
        }
    }

    writeU32(outBytes, static_cast<std::uint32_t>(program.structs.size()));
    for (const auto& s : program.structs) {
        writeU32(outBytes, static_cast<std::uint32_t>(s.typeId));
        writeStr(outBytes, s.name);
        if (s.fieldNames.size() != s.fieldTypeIds.size()) {
            outError = "Struct metadata field name/type count mismatch for '" + s.name + "'.";
            return false;
        }
        writeU32(outBytes, static_cast<std::uint32_t>(s.fieldNames.size()));
        for (std::size_t i = 0; i < s.fieldNames.size(); ++i) {
            writeStr(outBytes, s.fieldNames[i]);
            writeU32(outBytes, static_cast<std::uint32_t>(s.fieldTypeIds[i]));
        }
        writeU32(outBytes, static_cast<std::uint32_t>(s.methods.size()));
        for (const auto& [mname, mfn] : s.methods) {
            writeStr(outBytes, mname);
            writeU32(outBytes, static_cast<std::uint32_t>(mfn));
        }
        writeU32(outBytes, static_cast<std::uint32_t>(s.interfaceIds.size()));
        for (std::size_t iid : s.interfaceIds) {
            writeU32(outBytes, static_cast<std::uint32_t>(iid));
        }
    }

    writeU32(outBytes, static_cast<std::uint32_t>(program.enums.size()));
    for (const auto& e : program.enums) {
        writeU32(outBytes, static_cast<std::uint32_t>(e.typeId));
        writeStr(outBytes, e.name);
        writeU32(outBytes, static_cast<std::uint32_t>(e.variantNames.size()));
        for (const auto& vn : e.variantNames) {
            writeStr(outBytes, vn);
        }
    }

    writeU32(outBytes, static_cast<std::uint32_t>(program.interfaces.size()));
    for (const auto& iface : program.interfaces) {
        writeU32(outBytes, static_cast<std::uint32_t>(iface.typeId));
        writeStr(outBytes, iface.name);
        writeU32(outBytes, static_cast<std::uint32_t>(iface.methodNames.size()));
        for (const auto& mn : iface.methodNames) {
            writeStr(outBytes, mn);
        }
    }

    writeU32(outBytes, static_cast<std::uint32_t>(program.modules.size()));
    for (const auto& mod : program.modules) {
        writeStr(outBytes, mod.id);
        writeStr(outBytes, mod.name);
        writeU32(outBytes, static_cast<std::uint32_t>(mod.namespaceGlobalSlot));
        writeU32(outBytes, static_cast<std::uint32_t>(mod.initStateGlobalSlot));
        writeU8(outBytes, mod.hasRuntimeSlots ? 1 : 0);
    }

    writeU32(outBytes, static_cast<std::uint32_t>(program.functions.size()));
    for (const auto& fn : program.functions) {
        writeStr(outBytes, fn.name);
        writeU32(outBytes, static_cast<std::uint32_t>(fn.arity));
        writeU32(outBytes, static_cast<std::uint32_t>(fn.minArity));
        writeU32(outBytes, static_cast<std::uint32_t>(fn.localCount));
        writeU32(outBytes, static_cast<std::uint32_t>(fn.upvalueCount));
        std::uint8_t flags = 0;
        if (fn.isVariadic) flags |= 0x01;
        if (fn.isAsync) flags |= 0x02;
        if (fn.isGenerator) flags |= 0x04;
        if (fn.isMethod) flags |= 0x08;
        writeU8(outBytes, flags);
        writeU32(outBytes, static_cast<std::uint32_t>(fn.variadicSlot));
        writeU32(outBytes, static_cast<std::uint32_t>(fn.returnTypeId));

        writeU32(outBytes, static_cast<std::uint32_t>(fn.localNames.size()));
        for (const auto& ln : fn.localNames) {
            writeStr(outBytes, ln);
        }

        writeU32(outBytes, static_cast<std::uint32_t>(fn.chunk.constants.size()));
        for (const auto& val : fn.chunk.constants) {
            if (val.isNull()) {
                writeU8(outBytes, 0);
            } else if (val.isBool()) {
                writeU8(outBytes, 1);
                writeU8(outBytes, val.asBool() ? 1 : 0);
            } else if (val.isInt()) {
                writeU8(outBytes, 2);
                writeU64(outBytes, static_cast<std::uint64_t>(val.asInt()));
            } else if (val.isFloat()) {
                writeU8(outBytes, 3);
                double d = val.asFloat();
                std::uint64_t bits = 0;
                std::memcpy(&bits, &d, sizeof(bits));
                writeU64(outBytes, bits);
            } else if (val.isString()) {
                writeU8(outBytes, 5);
                writeStr(outBytes, val.asString());
            } else {
                outError = "Unsupported constant value type in bytecode chunk for function '" + fn.name + "'.";
                return false;
            }
        }

        writeU32(outBytes, static_cast<std::uint32_t>(fn.chunk.code.size()));
        outBytes.insert(outBytes.end(), fn.chunk.code.begin(), fn.chunk.code.end());

        std::vector<std::string> files;
        std::unordered_map<std::string, std::uint32_t> fileToIdx;
        for (const auto& loc : fn.chunk.locations) {
            if (fileToIdx.find(loc.filename) == fileToIdx.end()) {
                std::uint32_t idx = static_cast<std::uint32_t>(files.size());
                fileToIdx[loc.filename] = idx;
                files.push_back(loc.filename);
            }
        }
        writeU32(outBytes, static_cast<std::uint32_t>(files.size()));
        for (const auto& f : files) {
            writeStr(outBytes, f);
        }
        writeU32(outBytes, static_cast<std::uint32_t>(fn.chunk.locations.size()));
        for (const auto& loc : fn.chunk.locations) {
            writeU32(outBytes, fileToIdx[loc.filename]);
            writeU32(outBytes, static_cast<std::uint32_t>(loc.line));
            writeU32(outBytes, static_cast<std::uint32_t>(loc.column));
        }
    }

    return true;
}

bool deserializeBytecode(const std::vector<std::uint8_t>& bytes,
                         std::size_t builtinCount,
                         BytecodeProgram& outProgram,
                         std::string& outError) {
    outError.clear();
    outProgram = BytecodeProgram{};

    ByteReader r{bytes, 0};
    if (!r.has(sizeof(kMbcMagic) + 4)) {
        outError = "Invalid .mbc file: truncated header.";
        return false;
    }
    for (std::size_t i = 0; i < sizeof(kMbcMagic); ++i) {
        std::uint8_t b = 0;
        r.readU8(b);
        if (b != static_cast<std::uint8_t>(kMbcMagic[i])) {
            outError = "Invalid .mbc file: bad magic header (expected MUZBC001).";
            return false;
        }
    }
    std::uint32_t version = 0;
    if (!r.readU32(version) || version != MUZ_BYTECODE_FORMAT_VERSION) {
        outError = "Unsupported .mbc bytecode version: " + std::to_string(version) + ".";
        return false;
    }

    std::uint32_t globalCount = 0;
    if (!r.readU32(globalCount) || globalCount > kMaxSectionCount) {
        outError = "Invalid .mbc global count.";
        return false;
    }
    outProgram.globalCount = globalCount;

    std::uint32_t globalNameCount = 0;
    if (!r.readCount(globalNameCount, 4)) {
        outError = "Invalid .mbc global name table.";
        return false;
    }
    outProgram.globalNames.resize(globalNameCount);
    for (std::uint32_t i = 0; i < globalNameCount; ++i) {
        if (!r.readStr(outProgram.globalNames[i])) {
            outError = "Truncated .mbc global name entry.";
            return false;
        }
    }

    std::uint32_t typeCount = 0;
    if (!r.readCount(typeCount, 9)) {
        outError = "Invalid .mbc type table.";
        return false;
    }
    outProgram.types.resize(typeCount);
    for (std::uint32_t i = 0; i < typeCount; ++i) {
        std::uint8_t kindByte = 0;
        std::uint32_t nomId = 0, childCount = 0;
        if (!r.readU8(kindByte) || !isValidTypeKindByte(kindByte) ||
            !r.readU32(nomId) || !r.readStr(outProgram.types[i].displayName) ||
            !r.readCount(childCount, 4)) {
            outError = "Invalid .mbc type descriptor.";
            return false;
        }
        outProgram.types[i].kind = static_cast<TypeKind>(kindByte);
        outProgram.types[i].nominalId = nomId;
        outProgram.types[i].childTypeIds.resize(childCount);
        for (std::uint32_t c = 0; c < childCount; ++c) {
            std::uint32_t cid = 0;
            if (!r.readU32(cid)) {
                outError = "Truncated .mbc type child ID.";
                return false;
            }
            outProgram.types[i].childTypeIds[c] = cid;
        }
    }

    std::uint32_t structCount = 0;
    if (!r.readCount(structCount, 20)) {
        outError = "Invalid .mbc struct metadata table.";
        return false;
    }
    outProgram.structs.resize(structCount);
    for (std::uint32_t i = 0; i < structCount; ++i) {
        auto& s = outProgram.structs[i];
        std::uint32_t tid = 0, fCount = 0, mCount = 0, iCount = 0;
        if (!r.readU32(tid) || !r.readStr(s.name) || !r.readCount(fCount, 8)) {
            outError = "Truncated .mbc struct header.";
            return false;
        }
        s.typeId = tid;
        s.fieldNames.resize(fCount);
        s.fieldTypeIds.resize(fCount);
        for (std::uint32_t f = 0; f < fCount; ++f) {
            std::uint32_t ft = 0;
            if (!r.readStr(s.fieldNames[f]) || !r.readU32(ft)) {
                outError = "Truncated .mbc struct field.";
                return false;
            }
            s.fieldTypeIds[f] = ft;
        }
        if (!r.readCount(mCount, 8)) {
            outError = "Invalid .mbc struct method count.";
            return false;
        }
        s.methods.resize(mCount);
        for (std::uint32_t m = 0; m < mCount; ++m) {
            std::uint32_t mfn = 0;
            if (!r.readStr(s.methods[m].first) || !r.readU32(mfn)) {
                outError = "Truncated .mbc struct method.";
                return false;
            }
            s.methods[m].second = mfn;
        }
        if (!r.readCount(iCount, 4)) {
            outError = "Invalid .mbc struct interface count.";
            return false;
        }
        s.interfaceIds.resize(iCount);
        for (std::uint32_t k = 0; k < iCount; ++k) {
            std::uint32_t iid = 0;
            if (!r.readU32(iid)) {
                outError = "Truncated .mbc struct interface ID.";
                return false;
            }
            s.interfaceIds[k] = iid;
        }
    }

    std::uint32_t enumCount = 0;
    if (!r.readCount(enumCount, 12)) {
        outError = "Invalid .mbc enum metadata table.";
        return false;
    }
    outProgram.enums.resize(enumCount);
    for (std::uint32_t i = 0; i < enumCount; ++i) {
        auto& e = outProgram.enums[i];
        std::uint32_t tid = 0, vCount = 0;
        if (!r.readU32(tid) || !r.readStr(e.name) || !r.readCount(vCount, 4)) {
            outError = "Truncated .mbc enum metadata.";
            return false;
        }
        e.typeId = tid;
        e.variantNames.resize(vCount);
        for (std::uint32_t v = 0; v < vCount; ++v) {
            if (!r.readStr(e.variantNames[v])) {
                outError = "Truncated .mbc enum variant.";
                return false;
            }
        }
    }

    std::uint32_t ifaceCount = 0;
    if (!r.readCount(ifaceCount, 12)) {
        outError = "Invalid .mbc interface metadata table.";
        return false;
    }
    outProgram.interfaces.resize(ifaceCount);
    for (std::uint32_t i = 0; i < ifaceCount; ++i) {
        auto& iface = outProgram.interfaces[i];
        std::uint32_t tid = 0, mCount = 0;
        if (!r.readU32(tid) || !r.readStr(iface.name) || !r.readCount(mCount, 4)) {
            outError = "Truncated .mbc interface metadata.";
            return false;
        }
        iface.typeId = tid;
        iface.methodNames.resize(mCount);
        for (std::uint32_t m = 0; m < mCount; ++m) {
            if (!r.readStr(iface.methodNames[m])) {
                outError = "Truncated .mbc interface method.";
                return false;
            }
        }
    }

    std::uint32_t modCount = 0;
    if (!r.readCount(modCount, 17)) {
        outError = "Invalid .mbc module metadata table.";
        return false;
    }
    outProgram.modules.resize(modCount);
    for (std::uint32_t i = 0; i < modCount; ++i) {
        auto& mod = outProgram.modules[i];
        std::uint32_t nsSlot = 0, stSlot = 0;
        std::uint8_t hasSlots = 0;
        if (!r.readStr(mod.id) || !r.readStr(mod.name) ||
            !r.readU32(nsSlot) || !r.readU32(stSlot) || !r.readU8(hasSlots)) {
            outError = "Truncated .mbc module metadata.";
            return false;
        }
        mod.namespaceGlobalSlot = nsSlot;
        mod.initStateGlobalSlot = stSlot;
        mod.hasRuntimeSlots = (hasSlots != 0);
    }

    std::uint32_t fnCount = 0;
    if (!r.readCount(fnCount, 30)) {
        outError = "Invalid .mbc function table.";
        return false;
    }
    outProgram.functions.resize(fnCount);
    for (std::uint32_t i = 0; i < fnCount; ++i) {
        FunctionObject& fn = outProgram.functions[i];
        std::uint32_t arity = 0, minArity = 0, localCount = 0, upvalueCount = 0;
        std::uint8_t flags = 0;
        std::uint32_t varSlot = 0, retType = 0, localNameCount = 0;
        if (!r.readStr(fn.name) ||
            !r.readU32(arity) || !r.readU32(minArity) ||
            !r.readU32(localCount) || !r.readU32(upvalueCount) ||
            !r.readU8(flags) || !r.readU32(varSlot) || !r.readU32(retType) ||
            !r.readCount(localNameCount, 4)) {
            outError = "Truncated .mbc function header.";
            return false;
        }
        fn.arity = arity;
        fn.minArity = minArity;
        fn.localCount = localCount;
        fn.upvalueCount = upvalueCount;
        fn.isVariadic = (flags & 0x01) != 0;
        fn.isAsync = (flags & 0x02) != 0;
        fn.isGenerator = (flags & 0x04) != 0;
        fn.isMethod = (flags & 0x08) != 0;
        fn.variadicSlot = varSlot;
        fn.returnTypeId = retType;

        fn.localNames.resize(localNameCount);
        for (std::uint32_t l = 0; l < localNameCount; ++l) {
            if (!r.readStr(fn.localNames[l])) {
                outError = "Truncated .mbc local name.";
                return false;
            }
        }

        std::uint32_t constCount = 0;
        if (!r.readCount(constCount, 1)) {
            outError = "Invalid .mbc constant pool count.";
            return false;
        }
        fn.chunk.constants.reserve(constCount);
        for (std::uint32_t c = 0; c < constCount; ++c) {
            std::uint8_t tag = 0;
            if (!r.readU8(tag)) {
                outError = "Truncated .mbc constant tag.";
                return false;
            }
            if (tag == 0) {
                fn.chunk.constants.push_back(Value::makeNull());
            } else if (tag == 1) {
                std::uint8_t b = 0;
                if (!r.readU8(b)) {
                    outError = "Truncated .mbc bool constant.";
                    return false;
                }
                fn.chunk.constants.push_back(Value::makeBool(b != 0));
            } else if (tag == 2) {
                std::uint64_t u = 0;
                if (!r.readU64(u)) {
                    outError = "Truncated .mbc int constant.";
                    return false;
                }
                std::int64_t iv = 0;
                std::memcpy(&iv, &u, sizeof(iv));
                fn.chunk.constants.push_back(Value::makeInt(iv));
            } else if (tag == 3) {
                std::uint64_t bits = 0;
                if (!r.readU64(bits)) {
                    outError = "Truncated .mbc float constant.";
                    return false;
                }
                double dv = 0.0;
                std::memcpy(&dv, &bits, sizeof(dv));
                fn.chunk.constants.push_back(Value::makeFloat(dv));
            } else if (tag == 4) {
                std::string fstr;
                if (!r.readStr(fstr) || fstr.empty()) {
                    outError = "Truncated .mbc decimal float constant.";
                    return false;
                }
                char* endPtr = nullptr;
                double dv = std::strtod(fstr.c_str(), &endPtr);
                if (endPtr != fstr.c_str() + fstr.size()) {
                    outError = "Invalid .mbc decimal float constant '" + fstr + "'.";
                    return false;
                }
                fn.chunk.constants.push_back(Value::makeFloat(dv));
            } else if (tag == 5) {
                std::string s;
                if (!r.readStr(s)) {
                    outError = "Truncated .mbc string constant.";
                    return false;
                }
                fn.chunk.constants.push_back(Value::makeString(std::move(s)));
            } else {
                outError = "Unknown .mbc constant tag " + std::to_string(static_cast<unsigned>(tag)) + ".";
                return false;
            }
        }

        std::uint32_t codeLen = 0;
        if (!r.readCount(codeLen, 1) || !r.has(codeLen)) {
            outError = "Invalid or truncated .mbc code section.";
            return false;
        }
        fn.chunk.code.assign(bytes.begin() + static_cast<std::ptrdiff_t>(r.pos),
                             bytes.begin() + static_cast<std::ptrdiff_t>(r.pos + codeLen));
        r.pos += codeLen;

        std::uint32_t fileCount = 0;
        if (!r.readCount(fileCount, 4)) {
            outError = "Invalid .mbc location filename table.";
            return false;
        }
        std::vector<std::string> files(fileCount);
        for (std::uint32_t f = 0; f < fileCount; ++f) {
            if (!r.readStr(files[f])) {
                outError = "Truncated .mbc location filename.";
                return false;
            }
        }

        std::uint32_t locCount = 0;
        if (!r.readCount(locCount, 12)) {
            outError = "Invalid .mbc location count.";
            return false;
        }
        fn.chunk.locations.resize(locCount);
        for (std::uint32_t l = 0; l < locCount; ++l) {
            std::uint32_t fIdx = 0, ln = 1, col = 1;
            if (!r.readU32(fIdx) || !r.readU32(ln) || !r.readU32(col)) {
                outError = "Truncated .mbc source location.";
                return false;
            }
            if (fIdx < files.size()) {
                fn.chunk.locations[l].filename = files[fIdx];
            } else if (!files.empty()) {
                fn.chunk.locations[l].filename = files[0];
            }
            fn.chunk.locations[l].line = ln;
            fn.chunk.locations[l].column = col;
        }
    }

    if (r.pos != bytes.size()) {
        outError = "Invalid .mbc file: trailing bytes after bytecode end.";
        return false;
    }

    return validateBytecode(outProgram, builtinCount, outError);
}

bool saveBytecodeFile(const std::string& path,
                      const BytecodeProgram& program,
                      std::string& outError) {
    std::vector<std::uint8_t> bytes;
    if (!serializeBytecode(program, bytes, outError)) {
        return false;
    }
    std::error_code ec;
    std::filesystem::path p(path);
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        outError = "Failed to open bytecode output file '" + path + "'.";
        return false;
    }
    if (!bytes.empty()) {
        ofs.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    }
    if (!ofs.good()) {
        outError = "Failed while writing bytecode file '" + path + "'.";
        return false;
    }
    return true;
}

bool loadBytecodeFile(const std::string& path,
                      std::size_t builtinCount,
                      BytecodeProgram& outProgram,
                      std::string& outError) {
    std::error_code ec;
    std::filesystem::path p(path);
    if (std::filesystem::is_directory(p, ec)) {
        outError = "Path '" + path + "' is a directory, not a .mbc bytecode file.";
        return false;
    }
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs) {
        outError = "Failed to open bytecode file '" + path + "'.";
        return false;
    }
    std::streamsize sz = ifs.tellg();
    if (sz < 0) {
        outError = "Failed to determine bytecode file size for '" + path + "'.";
        return false;
    }
    constexpr std::streamsize kMaxFileBytes = 128LL * 1024LL * 1024LL;
    if (sz > kMaxFileBytes) {
        outError = "Bytecode file exceeds maximum allowed size (128 MiB).";
        return false;
    }
    ifs.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(sz));
    if (sz > 0 && !ifs.read(reinterpret_cast<char*>(bytes.data()), sz)) {
        outError = "Failed while reading bytecode file '" + path + "'.";
        return false;
    }
    return deserializeBytecode(bytes, builtinCount, outProgram, outError);
}

} // namespace muz
