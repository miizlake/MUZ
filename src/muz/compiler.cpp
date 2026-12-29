#include "muz/compiler.hpp"

#include "muz/stdlib.hpp"

#include <unordered_map>

namespace muz {

namespace {

bool isDynamicTypeDesc(const TypePtr& t) {
    return !t || t->isAny() || t->isUnknown();
}

} // namespace

BytecodeCompiler::BytecodeCompiler(DiagnosticEngine& diagnostics)
    : diagnostics_(diagnostics) {}

Chunk& BytecodeCompiler::currentChunk() {
    return program_.functions[currentFunctionIndex_].chunk;
}

std::size_t BytecodeCompiler::encodeTypeDesc(const TypePtr& type) {
    RuntimeTypeDesc desc;
    if (!type) {
        desc.kind = TypeKind::Any;
        desc.displayName = "any";
        return program_.findOrAddTypeDesc(std::move(desc));
    }

    desc.kind = type->kind;
    desc.displayName = type->toString();
    desc.nominalId = type->typeId;

    if (type->kind == TypeKind::Struct || type->kind == TypeKind::Enum || type->kind == TypeKind::Interface) {
        if (desc.displayName.empty()) {
            auto it = typeNameById_.find(type->typeId);
            if (it != typeNameById_.end()) {
                desc.displayName = it->second;
            }
        }
    }

    switch (type->kind) {
        case TypeKind::Array:
        case TypeKind::Optional:
        case TypeKind::Generator:
        case TypeKind::Task:
            if (!type->params.empty() && type->params[0]) {
                desc.childTypeIds.push_back(encodeTypeDesc(type->params[0]));
            }
            break;
        case TypeKind::Dict:
            if (type->params.size() >= 2) {
                desc.childTypeIds.push_back(encodeTypeDesc(type->params[0]));
                desc.childTypeIds.push_back(encodeTypeDesc(type->params[1]));
            }
            break;
        case TypeKind::Tuple:
            for (const auto& elem : type->params) {
                desc.childTypeIds.push_back(encodeTypeDesc(elem));
            }
            break;
        default:
            break;
    }

    return program_.findOrAddTypeDesc(std::move(desc));
}

void BytecodeCompiler::emitCheckTypeIfNeeded(const TypePtr& type, const SourceLocation& loc) {
    if (!type || isDynamicTypeDesc(type)) {
        return;
    }
    std::size_t descIdx = encodeTypeDesc(type);
    currentChunk().emitOp(OpCode::CheckType, loc);
    currentChunk().emitU32(static_cast<std::uint32_t>(descIdx), loc);
}

void BytecodeCompiler::emitStoreBinding(const ResolvedBinding& binding, const SourceLocation& loc) {
    if (!binding.resolved) {
        diagnostics_.reportSemantic(loc, "Cannot store to unresolved symbol binding.");
        return;
    }
    OpCode op = OpCode::StoreLocal;
    if (binding.isGlobal) {
        op = OpCode::StoreGlobal;
    } else if (binding.isUpvalue) {
        op = OpCode::StoreUpvalue;
    }
    currentChunk().emitOp(op, loc);
    currentChunk().emitU32(static_cast<std::uint32_t>(binding.slot), loc);
}

void BytecodeCompiler::emitLoadBinding(const ResolvedBinding& binding, const SourceLocation& loc) {
    if (!binding.resolved) {
        diagnostics_.reportSemantic(loc, "Cannot load unresolved symbol binding.");
        return;
    }
    if (binding.isBuiltin) {
        currentChunk().emitOp(OpCode::LoadBuiltin, loc);
        currentChunk().emitU32(static_cast<std::uint32_t>(binding.slot), loc);
        return;
    }
    OpCode op = OpCode::LoadLocal;
    if (binding.isGlobal) {
        op = OpCode::LoadGlobal;
    } else if (binding.isUpvalue) {
        op = OpCode::LoadUpvalue;
    }
    currentChunk().emitOp(op, loc);
    currentChunk().emitU32(static_cast<std::uint32_t>(binding.slot), loc);
}

void BytecodeCompiler::emitPushConstant(const Value& val, const SourceLocation& loc) {
    if (val.isNull()) {
        currentChunk().emitOp(OpCode::PushNull, loc);
        return;
    }
    if (val.isBool()) {
        currentChunk().emitOp(val.asBool() ? OpCode::PushTrue : OpCode::PushFalse, loc);
        return;
    }
    std::size_t idx = currentChunk().addConstant(val);
    currentChunk().emitOp(OpCode::PushConst, loc);
    currentChunk().emitU32(static_cast<std::uint32_t>(idx), loc);
}

void BytecodeCompiler::emitStdConstant(const std::string& stdModuleName,
                                       const std::string& stdMemberName,
                                       const SourceLocation& loc) {
    const StdModuleSpec* spec = StdLib::findStdModule(stdModuleName);
    if (!spec) {
        diagnostics_.reportSemantic(loc, "Unknown standard library module '" + stdModuleName + "'.");
        return;
    }
    for (const auto& m : spec->members) {
        if (m.name == stdMemberName && m.isConstant) {
            emitPushConstant(m.constantValue, loc);
            return;
        }
    }
    diagnostics_.reportSemantic(loc,
        "Unknown constant '" + stdMemberName + "' in module '" + stdModuleName + "'.");
}

void BytecodeCompiler::emitStdNamespaceInit(const std::string& stdModuleName,
                                            std::size_t namespaceSlot,
                                            const SourceLocation& loc) {
    const StdModuleSpec* spec = StdLib::findStdModule(stdModuleName);
    if (!spec) {
        diagnostics_.reportSemantic(loc, "Unknown standard library module '" + stdModuleName + "'.");
        return;
    }
    for (const auto& m : spec->members) {
        emitPushConstant(Value::makeString(m.name), loc);
        if (m.isConstant) {
            emitPushConstant(m.constantValue, loc);
        } else {
            currentChunk().emitOp(OpCode::LoadBuiltin, loc);
            currentChunk().emitU32(static_cast<std::uint32_t>(m.builtinIndex), loc);
        }
    }
    currentChunk().emitOp(OpCode::BuildDict, loc);
    currentChunk().emitU32(static_cast<std::uint32_t>(spec->members.size()), loc);
    currentChunk().emitOp(OpCode::StoreGlobal, loc);
    currentChunk().emitU32(static_cast<std::uint32_t>(namespaceSlot), loc);
    currentChunk().emitOp(OpCode::Pop, loc);
}

void BytecodeCompiler::emitNamespaceSetFromGlobal(std::size_t namespaceSlot,
                                                  const std::string& exportName,
                                                  std::size_t valueGlobalSlot,
                                                  const SourceLocation& loc) {
    currentChunk().emitOp(OpCode::LoadGlobal, loc);
    currentChunk().emitU32(static_cast<std::uint32_t>(namespaceSlot), loc);
    emitPushConstant(Value::makeString(exportName), loc);
    currentChunk().emitOp(OpCode::LoadGlobal, loc);
    currentChunk().emitU32(static_cast<std::uint32_t>(valueGlobalSlot), loc);
    currentChunk().emitOp(OpCode::IndexSet, loc);
    currentChunk().emitOp(OpCode::Pop, loc);
}

void BytecodeCompiler::emitClosureInstruction(std::size_t functionIndex,
                                              const std::vector<UpvalueDesc>& upvalues,
                                              const SourceLocation& loc) {
    currentChunk().emitOp(OpCode::Closure, loc);
    currentChunk().emitU32(static_cast<std::uint32_t>(functionIndex), loc);
    currentChunk().emitU32(static_cast<std::uint32_t>(upvalues.size()), loc);
    for (const auto& uv : upvalues) {
        currentChunk().emitByte(uv.isLocal ? 1 : 0, loc);
        currentChunk().emitU32(static_cast<std::uint32_t>(uv.index), loc);
    }
}

void BytecodeCompiler::registerNominalTypes(const Program& program) {
    for (const auto& stmt : program.statements) {
        if (!stmt) continue;
        if (auto* sd = dynamic_cast<StructDeclStmt*>(stmt.get())) {
            if (sd->structTypeId == 0) continue;
            typeNameById_[sd->structTypeId] = sd->name;

            std::vector<Expr*> defaults;
            defaults.reserve(sd->fields.size());
            for (const auto& f : sd->fields) {
                defaults.push_back(f.defaultValue.get());
            }
            structFieldDefaults_[sd->structTypeId] = std::move(defaults);

            StructMeta* existing = nullptr;
            for (auto& sm : program_.structs) {
                if (sm.typeId == sd->structTypeId) {
                    existing = &sm;
                    break;
                }
            }
            StructMeta meta;
            meta.typeId = sd->structTypeId;
            meta.name = sd->name;
            for (const auto& f : sd->fields) {
                meta.fieldNames.push_back(f.name);
                meta.fieldTypeIds.push_back(encodeTypeDesc(f.resolvedType));
            }
            for (const auto& m : sd->methods) {
                if (m && m->functionIndex != 0) {
                    meta.methods.emplace_back(m->name, m->functionIndex);
                }
            }
            if (existing) {
                existing->name = meta.name;
                existing->fieldNames = std::move(meta.fieldNames);
                existing->fieldTypeIds = std::move(meta.fieldTypeIds);
                existing->methods = std::move(meta.methods);
            } else {
                program_.structs.push_back(std::move(meta));
            }
        } else if (auto* ed = dynamic_cast<EnumDeclStmt*>(stmt.get())) {
            if (ed->enumTypeId == 0) continue;
            typeNameById_[ed->enumTypeId] = ed->name;
            bool found = false;
            for (const auto& em : program_.enums) {
                if (em.typeId == ed->enumTypeId) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                EnumMeta meta;
                meta.typeId = ed->enumTypeId;
                meta.name = ed->name;
                for (const auto& v : ed->variants) {
                    meta.variantNames.push_back(v.name);
                }
                program_.enums.push_back(std::move(meta));
            }
        } else if (auto* id = dynamic_cast<InterfaceDeclStmt*>(stmt.get())) {
            if (id->interfaceTypeId == 0) continue;
            typeNameById_[id->interfaceTypeId] = id->name;
            bool found = false;
            for (const auto& im : program_.interfaces) {
                if (im.typeId == id->interfaceTypeId) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                InterfaceMeta meta;
                meta.typeId = id->interfaceTypeId;
                meta.name = id->name;
                for (const auto& m : id->methods) {
                    meta.methodNames.push_back(m.name);
                }
                program_.interfaces.push_back(std::move(meta));
            }
        }
    }
}

void BytecodeCompiler::compileFunctionBody(std::size_t functionIndex,
                                           const std::string& name,
                                           const std::vector<ParamDecl>& paramDecls,
                                           std::size_t minArity,
                                           bool isVariadic,
                                           std::size_t variadicSlot,
                                           bool isAsync,
                                           bool isGenerator,
                                           bool isMethod,
                                           std::size_t localCount,
                                           const std::vector<std::string>& localNames,
                                           const std::vector<UpvalueDesc>& upvalues,
                                           BlockStmt* body,
                                           const SourceLocation& loc) {
    if (functionIndex >= program_.functions.size()) {
        program_.functions.resize(functionIndex + 1);
    }
    auto& fnObj = program_.functions[functionIndex];
    fnObj.name = name;
    fnObj.arity = paramDecls.size();
    fnObj.minArity = minArity;
    fnObj.isVariadic = isVariadic;
    fnObj.variadicSlot = variadicSlot;
    fnObj.isAsync = isAsync;
    fnObj.isGenerator = isGenerator;
    fnObj.isMethod = isMethod;
    fnObj.localCount = localCount;
    fnObj.localNames = localNames;
    fnObj.upvalueCount = upvalues.size();

    std::size_t savedFn = currentFunctionIndex_;
    auto savedLoops = std::move(loopStack_);
    std::size_t savedTryDepth = currentTryDepth_;

    loopStack_.clear();
    currentTryDepth_ = 0;
    currentFunctionIndex_ = functionIndex;

    // Emit default-parameter initialization prologue in callee frame.
    // The VM populates omitted optional parameters with Value::makeUnset().
    for (std::size_t i = 0; i < paramDecls.size(); ++i) {
        const auto& p = paramDecls[i];
        if (!p.defaultValue) continue;
        currentChunk().emitOp(OpCode::JumpIfNotUnset, p.location);
        currentChunk().emitU32(static_cast<std::uint32_t>(i), p.location);
        std::size_t skipOffset = currentChunk().code.size();
        currentChunk().emitU32(0, p.location);

        p.defaultValue->accept(*this);
        if (!depthExceeded_) {
            emitCheckTypeIfNeeded(p.defaultValue->checkType, p.location);
            currentChunk().emitOp(OpCode::StoreLocal, p.location);
            currentChunk().emitU32(static_cast<std::uint32_t>(i), p.location);
            currentChunk().emitOp(OpCode::Pop, p.location);
        }
        std::uint32_t afterIp = static_cast<std::uint32_t>(currentChunk().code.size());
        currentChunk().patchJump(skipOffset, afterIp);
    }

    if (body) {
        for (const auto& inner : body->statements) {
            if (depthExceeded_) break;
            if (inner) inner->accept(*this);
        }
    }

    currentChunk().emitOp(OpCode::PushNull, loc);
    currentChunk().emitOp(OpCode::Return, loc);

    currentFunctionIndex_ = savedFn;
    loopStack_ = std::move(savedLoops);
    currentTryDepth_ = savedTryDepth;
}

void BytecodeCompiler::hoistTopLevelFunctions(const Program& program) {
    for (const auto& stmt : program.statements) {
        if (auto* fn = dynamic_cast<FnDeclStmt*>(stmt.get())) {
            if (fn->declarationFailed || !fn->binding.resolved || fn->functionIndex == 0 || !fn->isTopLevel) {
                continue;
            }
            if (fn->functionIndex >= program_.functions.size()) {
                program_.functions.resize(fn->functionIndex + 1);
            }
            auto& fnObj = program_.functions[fn->functionIndex];
            fnObj.name = fn->name;
            fnObj.arity = fn->paramDecls.size();
            fnObj.minArity = fn->minArity;
            fnObj.isVariadic = fn->isVariadic;
            fnObj.variadicSlot = fn->variadicLocalSlot;
            fnObj.isAsync = fn->isAsync;
            fnObj.isGenerator = fn->isGenerator;
            fnObj.isMethod = fn->isMethod;
            fnObj.localCount = fn->localCount;
            fnObj.localNames = fn->localNames;
            fnObj.upvalueCount = fn->upvalues.size();

            emitClosureInstruction(fn->functionIndex, fn->upvalues, fn->location);
            emitStoreBinding(fn->binding, fn->location);
            currentChunk().emitOp(OpCode::Pop, fn->location);
        }
    }
}

void BytecodeCompiler::emitModuleUnit(const LinkedModuleUnit& unit) {
    if (!unit.ast) return;
    const SourceLocation modLoc{unit.displayName, 1, 1};

    if (!unit.iface.hasRuntimeSlots) {
        hoistTopLevelFunctions(*unit.ast);
        for (const auto& stmt : unit.ast->statements) {
            if (depthExceeded_) break;
            if (stmt) stmt->accept(*this);
        }
        return;
    }

    const std::size_t nsSlot = unit.iface.namespaceGlobalSlot;
    const std::size_t stateSlot = unit.iface.initStateGlobalSlot;

    ModuleMeta meta;
    meta.id = unit.moduleId;
    meta.name = unit.displayName;
    meta.namespaceGlobalSlot = nsSlot;
    meta.initStateGlobalSlot = stateSlot;
    meta.hasRuntimeSlots = true;
    program_.modules.push_back(std::move(meta));

    currentChunk().emitOp(OpCode::LoadGlobal, modLoc);
    currentChunk().emitU32(static_cast<std::uint32_t>(stateSlot), modLoc);
    emitPushConstant(Value::makeInt(2), modLoc);
    currentChunk().emitOp(OpCode::Equal, modLoc);
    std::size_t skipIfInitJump = currentChunk().emitJump(OpCode::JumpIfTrue, modLoc);

    currentChunk().emitOp(OpCode::LoadGlobal, modLoc);
    currentChunk().emitU32(static_cast<std::uint32_t>(stateSlot), modLoc);
    emitPushConstant(Value::makeInt(3), modLoc);
    currentChunk().emitOp(OpCode::Equal, modLoc);
    std::size_t notFailedJump = currentChunk().emitJump(OpCode::JumpIfFalse, modLoc);
    emitPushConstant(Value::makeString("Module '" + unit.displayName + "' previously failed to initialize."), modLoc);
    currentChunk().emitOp(OpCode::Throw, modLoc);
    std::uint32_t notFailedIp = static_cast<std::uint32_t>(currentChunk().code.size());
    currentChunk().patchJump(notFailedJump, notFailedIp);

    emitPushConstant(Value::makeInt(1), modLoc);
    currentChunk().emitOp(OpCode::StoreGlobal, modLoc);
    currentChunk().emitU32(static_cast<std::uint32_t>(stateSlot), modLoc);
    currentChunk().emitOp(OpCode::Pop, modLoc);

    currentChunk().emitOp(OpCode::BuildDict, modLoc);
    currentChunk().emitU32(0, modLoc);
    currentChunk().emitOp(OpCode::StoreGlobal, modLoc);
    currentChunk().emitU32(static_cast<std::uint32_t>(nsSlot), modLoc);
    currentChunk().emitOp(OpCode::Pop, modLoc);

    std::size_t catchJumpOffset = currentChunk().emitJump(OpCode::PushTry, modLoc);
    currentChunk().emitU32(0, modLoc);

    hoistTopLevelFunctions(*unit.ast);

    for (const auto& stmt : unit.ast->statements) {
        if (depthExceeded_) break;
        if (stmt) stmt->accept(*this);
    }

    for (const auto& [name, exp] : unit.iface.exports) {
        if (!exp.isBuiltin && !exp.isStdConstant &&
            exp.kind != SymbolKind::StructType &&
            exp.kind != SymbolKind::EnumType &&
            exp.kind != SymbolKind::InterfaceType) {
            emitNamespaceSetFromGlobal(nsSlot, name, exp.globalSlot, modLoc);
        }
    }

    emitPushConstant(Value::makeInt(2), modLoc);
    currentChunk().emitOp(OpCode::StoreGlobal, modLoc);
    currentChunk().emitU32(static_cast<std::uint32_t>(stateSlot), modLoc);
    currentChunk().emitOp(OpCode::Pop, modLoc);

    currentChunk().emitOp(OpCode::PopTry, modLoc);
    std::size_t endJump = currentChunk().emitJump(OpCode::Jump, modLoc);

    std::uint32_t catchIp = static_cast<std::uint32_t>(currentChunk().code.size());
    currentChunk().patchJump(catchJumpOffset, catchIp);

    currentChunk().emitOp(OpCode::PushNull, modLoc);
    currentChunk().emitOp(OpCode::StoreGlobal, modLoc);
    currentChunk().emitU32(static_cast<std::uint32_t>(nsSlot), modLoc);
    currentChunk().emitOp(OpCode::Pop, modLoc);

    emitPushConstant(Value::makeInt(3), modLoc);
    currentChunk().emitOp(OpCode::StoreGlobal, modLoc);
    currentChunk().emitU32(static_cast<std::uint32_t>(stateSlot), modLoc);
    currentChunk().emitOp(OpCode::Pop, modLoc);

    currentChunk().emitOp(OpCode::Throw, modLoc);

    std::uint32_t endIp = static_cast<std::uint32_t>(currentChunk().code.size());
    currentChunk().patchJump(endJump, endIp);
    currentChunk().patchJump(skipIfInitJump, endIp);
}

void BytecodeCompiler::emitPatternTest(const Pattern& pat,
                                       std::vector<std::size_t>& failJumps,
                                       const SourceLocation& loc) {
    // Invariant: TOS = subject value before call; TOS = subject value on fallthrough AND on every failJump.
    switch (pat.kind) {
        case PatternKind::Wildcard:
        case PatternKind::Binding:
            return;

        case PatternKind::Literal: {
            currentChunk().emitOp(OpCode::Dup, loc);
            switch (pat.literalKind) {
                case LiteralKind::Null:
                    currentChunk().emitOp(OpCode::PushNull, loc);
                    break;
                case LiteralKind::Bool:
                    currentChunk().emitOp(pat.boolValue ? OpCode::PushTrue : OpCode::PushFalse, loc);
                    break;
                case LiteralKind::Int:
                    emitPushConstant(Value::makeInt(pat.intValue), loc);
                    break;
                case LiteralKind::Float:
                    emitPushConstant(Value::makeFloat(pat.floatValue), loc);
                    break;
                case LiteralKind::String:
                    emitPushConstant(Value::makeString(pat.stringValue), loc);
                    break;
            }
            currentChunk().emitOp(OpCode::Equal, loc);
            failJumps.push_back(currentChunk().emitJump(OpCode::JumpIfFalse, loc));
            return;
        }

        case PatternKind::EnumVariant: {
            currentChunk().emitOp(OpCode::MatchEnum, loc);
            currentChunk().emitU32(static_cast<std::uint32_t>(pat.nominalTypeId), loc);
            currentChunk().emitU32(static_cast<std::uint32_t>(pat.variantIndex), loc);
            failJumps.push_back(currentChunk().emitJump(OpCode::JumpIfFalse, loc));
            return;
        }

        case PatternKind::Tuple: {
            currentChunk().emitOp(OpCode::MatchTupleLen, loc);
            currentChunk().emitU32(static_cast<std::uint32_t>(pat.elements.size()), loc);
            failJumps.push_back(currentChunk().emitJump(OpCode::JumpIfFalse, loc));
            for (std::size_t i = 0; i < pat.elements.size(); ++i) {
                if (!pat.elements[i]) continue;
                currentChunk().emitOp(OpCode::Dup, loc);
                currentChunk().emitOp(OpCode::TupleGet, loc);
                currentChunk().emitU32(static_cast<std::uint32_t>(i), loc);
                std::vector<std::size_t> innerFails;
                emitPatternTest(*pat.elements[i], innerFails, loc);
                if (!innerFails.empty()) {
                    std::size_t okJump = currentChunk().emitJump(OpCode::Jump, loc);
                    std::uint32_t failIp = static_cast<std::uint32_t>(currentChunk().code.size());
                    patchAll(innerFails, failIp);
                    currentChunk().emitOp(OpCode::Pop, loc);
                    failJumps.push_back(currentChunk().emitJump(OpCode::Jump, loc));
                    std::uint32_t okIp = static_cast<std::uint32_t>(currentChunk().code.size());
                    currentChunk().patchJump(okJump, okIp);
                }
                currentChunk().emitOp(OpCode::Pop, loc);
            }
            return;
        }

        case PatternKind::Array: {
            currentChunk().emitOp(OpCode::MatchArrayLen, loc);
            currentChunk().emitU32(static_cast<std::uint32_t>(pat.elements.size()), loc);
            failJumps.push_back(currentChunk().emitJump(OpCode::JumpIfFalse, loc));
            for (std::size_t i = 0; i < pat.elements.size(); ++i) {
                if (!pat.elements[i]) continue;
                currentChunk().emitOp(OpCode::Dup, loc);
                currentChunk().emitOp(OpCode::TupleGet, loc);
                currentChunk().emitU32(static_cast<std::uint32_t>(i), loc);
                std::vector<std::size_t> innerFails;
                emitPatternTest(*pat.elements[i], innerFails, loc);
                if (!innerFails.empty()) {
                    std::size_t okJump = currentChunk().emitJump(OpCode::Jump, loc);
                    std::uint32_t failIp = static_cast<std::uint32_t>(currentChunk().code.size());
                    patchAll(innerFails, failIp);
                    currentChunk().emitOp(OpCode::Pop, loc);
                    failJumps.push_back(currentChunk().emitJump(OpCode::Jump, loc));
                    std::uint32_t okIp = static_cast<std::uint32_t>(currentChunk().code.size());
                    currentChunk().patchJump(okJump, okIp);
                }
                currentChunk().emitOp(OpCode::Pop, loc);
            }
            return;
        }

        case PatternKind::Struct: {
            currentChunk().emitOp(OpCode::MatchStruct, loc);
            currentChunk().emitU32(static_cast<std::uint32_t>(pat.nominalTypeId), loc);
            failJumps.push_back(currentChunk().emitJump(OpCode::JumpIfFalse, loc));
            for (const auto& f : pat.fields) {
                if (!f.pattern) continue;
                currentChunk().emitOp(OpCode::Dup, f.location);
                std::size_t nameIdx = currentChunk().addConstant(Value::makeString(f.name));
                currentChunk().emitOp(OpCode::LoadField, f.location);
                currentChunk().emitU32(static_cast<std::uint32_t>(nameIdx), f.location);
                std::vector<std::size_t> innerFails;
                emitPatternTest(*f.pattern, innerFails, f.location);
                if (!innerFails.empty()) {
                    std::size_t okJump = currentChunk().emitJump(OpCode::Jump, f.location);
                    std::uint32_t failIp = static_cast<std::uint32_t>(currentChunk().code.size());
                    patchAll(innerFails, failIp);
                    currentChunk().emitOp(OpCode::Pop, f.location);
                    failJumps.push_back(currentChunk().emitJump(OpCode::Jump, f.location));
                    std::uint32_t okIp = static_cast<std::uint32_t>(currentChunk().code.size());
                    currentChunk().patchJump(okJump, okIp);
                }
                currentChunk().emitOp(OpCode::Pop, f.location);
            }
            return;
        }

        case PatternKind::Dict: {
            RuntimeTypeDesc dictDesc;
            dictDesc.kind = TypeKind::Dict;
            dictDesc.displayName = "dict";
            std::size_t descIdx = program_.findOrAddTypeDesc(std::move(dictDesc));
            currentChunk().emitOp(OpCode::Dup, loc);
            currentChunk().emitOp(OpCode::IsType, loc);
            currentChunk().emitU32(static_cast<std::uint32_t>(descIdx), loc);
            failJumps.push_back(currentChunk().emitJump(OpCode::JumpIfFalse, loc));

            for (const auto& f : pat.fields) {
                if (!f.pattern) continue;
                std::size_t keyIdx = currentChunk().addConstant(Value::makeString(f.name));
                currentChunk().emitOp(OpCode::MatchDictHasKey, f.location);
                currentChunk().emitU32(static_cast<std::uint32_t>(keyIdx), f.location);
                failJumps.push_back(currentChunk().emitJump(OpCode::JumpIfFalse, f.location));

                currentChunk().emitOp(OpCode::Dup, f.location);
                currentChunk().emitOp(OpCode::PushConst, f.location);
                currentChunk().emitU32(static_cast<std::uint32_t>(keyIdx), f.location);
                currentChunk().emitOp(OpCode::IndexGet, f.location);
                std::vector<std::size_t> innerFails;
                emitPatternTest(*f.pattern, innerFails, f.location);
                if (!innerFails.empty()) {
                    std::size_t okJump = currentChunk().emitJump(OpCode::Jump, f.location);
                    std::uint32_t failIp = static_cast<std::uint32_t>(currentChunk().code.size());
                    patchAll(innerFails, failIp);
                    currentChunk().emitOp(OpCode::Pop, f.location);
                    failJumps.push_back(currentChunk().emitJump(OpCode::Jump, f.location));
                    std::uint32_t okIp = static_cast<std::uint32_t>(currentChunk().code.size());
                    currentChunk().patchJump(okJump, okIp);
                }
                currentChunk().emitOp(OpCode::Pop, f.location);
            }
            return;
        }

        case PatternKind::Or: {
            if (pat.elements.empty()) return;
            std::vector<std::size_t> matchedJumps;
            for (std::size_t i = 0; i < pat.elements.size(); ++i) {
                if (!pat.elements[i]) continue;
                std::vector<std::size_t> branchFails;
                emitPatternTest(*pat.elements[i], branchFails, loc);
                if (i + 1 < pat.elements.size()) {
                    matchedJumps.push_back(currentChunk().emitJump(OpCode::Jump, loc));
                    std::uint32_t nextBranchIp = static_cast<std::uint32_t>(currentChunk().code.size());
                    patchAll(branchFails, nextBranchIp);
                } else {
                    for (std::size_t fj : branchFails) {
                        failJumps.push_back(fj);
                    }
                }
            }
            std::uint32_t matchedIp = static_cast<std::uint32_t>(currentChunk().code.size());
            patchAll(matchedJumps, matchedIp);
            return;
        }
    }
}

void BytecodeCompiler::emitPatternBind(const Pattern& pat,
                                       bool strictUnpack,
                                       const SourceLocation& loc) {
    // Invariant: consumes TOS subject value.
    switch (pat.kind) {
        case PatternKind::Wildcard:
        case PatternKind::Literal:
        case PatternKind::EnumVariant:
        case PatternKind::Or:
            currentChunk().emitOp(OpCode::Pop, loc);
            return;

        case PatternKind::Binding:
            emitStoreBinding(pat.binding, loc);
            currentChunk().emitOp(OpCode::Pop, loc);
            return;

        case PatternKind::Tuple:
            if (strictUnpack) {
                currentChunk().emitOp(OpCode::UnpackTuple, loc);
                currentChunk().emitU32(static_cast<std::uint32_t>(pat.elements.size()), loc);
            }
            for (std::size_t i = 0; i < pat.elements.size(); ++i) {
                if (!pat.elements[i]) continue;
                currentChunk().emitOp(OpCode::Dup, loc);
                currentChunk().emitOp(OpCode::TupleGet, loc);
                currentChunk().emitU32(static_cast<std::uint32_t>(i), loc);
                emitPatternBind(*pat.elements[i], strictUnpack, loc);
            }
            currentChunk().emitOp(OpCode::Pop, loc);
            return;

        case PatternKind::Array:
            if (strictUnpack) {
                currentChunk().emitOp(OpCode::UnpackArray, loc);
                currentChunk().emitU32(static_cast<std::uint32_t>(pat.elements.size()), loc);
            }
            for (std::size_t i = 0; i < pat.elements.size(); ++i) {
                if (!pat.elements[i]) continue;
                currentChunk().emitOp(OpCode::Dup, loc);
                currentChunk().emitOp(OpCode::TupleGet, loc);
                currentChunk().emitU32(static_cast<std::uint32_t>(i), loc);
                emitPatternBind(*pat.elements[i], strictUnpack, loc);
            }
            currentChunk().emitOp(OpCode::Pop, loc);
            return;

        case PatternKind::Struct:
            if (strictUnpack) {
                currentChunk().emitOp(OpCode::UnpackCheckStruct, loc);
                currentChunk().emitU32(static_cast<std::uint32_t>(pat.nominalTypeId), loc);
            }
            for (const auto& f : pat.fields) {
                if (!f.pattern) continue;
                currentChunk().emitOp(OpCode::Dup, f.location);
                std::size_t nameIdx = currentChunk().addConstant(Value::makeString(f.name));
                currentChunk().emitOp(OpCode::LoadField, f.location);
                currentChunk().emitU32(static_cast<std::uint32_t>(nameIdx), f.location);
                emitPatternBind(*f.pattern, strictUnpack, f.location);
            }
            currentChunk().emitOp(OpCode::Pop, loc);
            return;

        case PatternKind::Dict:
            for (const auto& f : pat.fields) {
                if (!f.pattern) continue;
                currentChunk().emitOp(OpCode::Dup, f.location);
                emitPushConstant(Value::makeString(f.name), f.location);
                currentChunk().emitOp(OpCode::IndexGet, f.location);
                emitPatternBind(*f.pattern, strictUnpack, f.location);
            }
            currentChunk().emitOp(OpCode::Pop, loc);
            return;
    }
}

void BytecodeCompiler::emitCompoundOp(AssignOp op, const SourceLocation& loc) {
    switch (op) {
        case AssignOp::AddAssign: currentChunk().emitOp(OpCode::Add, loc); break;
        case AssignOp::SubAssign: currentChunk().emitOp(OpCode::Sub, loc); break;
        case AssignOp::MulAssign: currentChunk().emitOp(OpCode::Mul, loc); break;
        case AssignOp::DivAssign: currentChunk().emitOp(OpCode::Div, loc); break;
        case AssignOp::Assign:    break;
    }
}

void BytecodeCompiler::patchAll(const std::vector<std::size_t>& jumps, std::uint32_t targetIp) {
    for (std::size_t offset : jumps) {
        currentChunk().patchJump(offset, targetIp);
    }
}

bool BytecodeCompiler::enterDepth(const SourceLocation& loc) {
    if (depthExceeded_) {
        return false;
    }
    if (recursionDepth_ >= maxRecursionDepth_) {
        depthExceeded_ = true;
        diagnostics_.reportSemantic(
            loc,
            "Maximum compiler nesting depth exceeded (limit: " +
                std::to_string(maxRecursionDepth_) + ").");
        return false;
    }
    ++recursionDepth_;
    return true;
}

void BytecodeCompiler::leaveDepth() noexcept {
    if (recursionDepth_ > 0) {
        --recursionDepth_;
    }
}

BytecodeProgram BytecodeCompiler::compile(
    const Program& program,
    const std::unordered_map<std::string, std::size_t>* stdNamespaceSlots,
    const TypeContext* typeCtx) {
    program_ = BytecodeProgram{};
    program_.globalCount = program.globalCount;
    program_.globalNames.resize(program.globalCount);
    for (const auto& [slot, gname] : program.globalNames) {
        if (slot < program_.globalNames.size()) {
            program_.globalNames[slot] = gname;
        }
    }
    structFieldDefaults_.clear();
    typeNameById_.clear();
    loopStack_.clear();
    currentTryDepth_ = 0;
    recursionDepth_ = 0;
    depthExceeded_ = false;
    (void)typeCtx;

    FunctionObject scriptFn;
    scriptFn.name = "<script>";
    scriptFn.arity = 0;
    scriptFn.localCount = program.topLevelLocalCount;
    scriptFn.localNames = program.localNames;
    program_.functions.push_back(std::move(scriptFn));

    currentFunctionIndex_ = 0;

    registerNominalTypes(program);

    if (stdNamespaceSlots) {
        for (const auto& [stdName, nsSlot] : *stdNamespaceSlots) {
            if (nsSlot < program_.globalNames.size() && program_.globalNames[nsSlot].empty()) {
                program_.globalNames[nsSlot] = stdName;
            }
            emitStdNamespaceInit(stdName, nsSlot, SourceLocation{stdName, 1, 1});
        }
    }

    hoistTopLevelFunctions(program);

    for (const auto& stmt : program.statements) {
        if (depthExceeded_) break;
        if (stmt) stmt->accept(*this);
    }

    SourceLocation eofLoc;
    currentChunk().emitOp(OpCode::Halt, eofLoc);
    return std::move(program_);
}

BytecodeProgram BytecodeCompiler::compileLinked(const LinkedCompilationInput& input) {
    program_ = BytecodeProgram{};
    program_.globalCount = input.totalGlobalCount;
    program_.globalNames.resize(input.totalGlobalCount);
    structFieldDefaults_.clear();
    typeNameById_.clear();
    loopStack_.clear();
    currentTryDepth_ = 0;
    recursionDepth_ = 0;
    depthExceeded_ = false;

    std::size_t maxTopLevelLocals = 0;
    std::vector<std::string> mergedTopLocalNames;
    for (const auto& unit : input.modules) {
        if (unit.ast) {
            if (unit.ast->topLevelLocalCount > maxTopLevelLocals) {
                maxTopLevelLocals = unit.ast->topLevelLocalCount;
            }
            if (unit.isEntry) {
                mergedTopLocalNames = unit.ast->localNames;
            }
            for (const auto& [slot, gname] : unit.ast->globalNames) {
                if (slot < program_.globalNames.size()) {
                    program_.globalNames[slot] = gname;
                }
            }
        }
    }

    // Register all nominal type metadata across all linked modules first so
    // cross-module struct initialization (including field defaults) and pattern
    // matching have full metadata available regardless of statement order.
    for (const auto& unit : input.modules) {
        for (const auto& [id, sInfo] : unit.iface.structs) {
            typeNameById_[id] = sInfo.name;
            StructMeta meta;
            meta.typeId = sInfo.id;
            meta.name = sInfo.name;
            meta.fieldNames = sInfo.fieldNames;
            for (const auto& ft : sInfo.fieldTypes) {
                meta.fieldTypeIds.push_back(encodeTypeDesc(ft));
            }
            meta.interfaceIds = sInfo.declaredInterfaces;
            program_.structs.push_back(std::move(meta));
        }
        for (const auto& [id, eInfo] : unit.iface.enums) {
            typeNameById_[id] = eInfo.name;
            EnumMeta meta;
            meta.typeId = eInfo.id;
            meta.name = eInfo.name;
            meta.variantNames = eInfo.variantNames;
            program_.enums.push_back(std::move(meta));
        }
        for (const auto& [id, iInfo] : unit.iface.interfaces) {
            typeNameById_[id] = iInfo.name;
            InterfaceMeta meta;
            meta.typeId = iInfo.id;
            meta.name = iInfo.name;
            for (const auto& m : iInfo.methods) {
                meta.methodNames.push_back(m.name);
            }
            program_.interfaces.push_back(std::move(meta));
        }
        if (unit.ast) {
            registerNominalTypes(*unit.ast);
        }
    }

    FunctionObject scriptFn;
    scriptFn.name = "<script>";
    scriptFn.arity = 0;
    scriptFn.localCount = maxTopLevelLocals;
    scriptFn.localNames = std::move(mergedTopLocalNames);
    program_.functions.push_back(std::move(scriptFn));

    currentFunctionIndex_ = 0;

    for (const auto& stdName : input.usedStdModules) {
        auto it = input.stdModuleNamespaceSlots.find(stdName);
        if (it != input.stdModuleNamespaceSlots.end()) {
            if (it->second < program_.globalNames.size() && program_.globalNames[it->second].empty()) {
                program_.globalNames[it->second] = stdName;
            }
            emitStdNamespaceInit(stdName, it->second, SourceLocation{stdName, 1, 1});
        }
    }

    for (const auto& unit : input.modules) {
        if (depthExceeded_) break;
        emitModuleUnit(unit);
    }

    SourceLocation eofLoc;
    if (!input.modules.empty()) {
        eofLoc.filename = input.modules.back().displayName;
    }
    currentChunk().emitOp(OpCode::Halt, eofLoc);
    return std::move(program_);
}

void BytecodeCompiler::visit(LiteralExpr& expr) {
    switch (expr.kind) {
        case LiteralKind::Null:
            currentChunk().emitOp(OpCode::PushNull, expr.location);
            break;
        case LiteralKind::Bool:
            currentChunk().emitOp(expr.boolValue ? OpCode::PushTrue : OpCode::PushFalse, expr.location);
            break;
        case LiteralKind::Int: {
            std::size_t idx = currentChunk().addConstant(Value::makeInt(expr.intValue));
            currentChunk().emitOp(OpCode::PushConst, expr.location);
            currentChunk().emitU32(static_cast<std::uint32_t>(idx), expr.location);
            break;
        }
        case LiteralKind::Float: {
            std::size_t idx = currentChunk().addConstant(Value::makeFloat(expr.floatValue));
            currentChunk().emitOp(OpCode::PushConst, expr.location);
            currentChunk().emitU32(static_cast<std::uint32_t>(idx), expr.location);
            break;
        }
        case LiteralKind::String: {
            std::size_t idx = currentChunk().addConstant(Value::makeString(expr.stringValue));
            currentChunk().emitOp(OpCode::PushConst, expr.location);
            currentChunk().emitU32(static_cast<std::uint32_t>(idx), expr.location);
            break;
        }
    }
}

void BytecodeCompiler::visit(IdentifierExpr& expr) {
    if (expr.isStdConstant) {
        emitStdConstant(expr.stdModuleName, expr.stdMemberName, expr.location);
        return;
    }
    emitLoadBinding(expr.binding, expr.location);
}

void BytecodeCompiler::visit(UnaryExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.operand) {
        expr.operand->accept(*this);
    }
    if (!depthExceeded_) {
        switch (expr.op) {
            case UnaryOp::Negate:     currentChunk().emitOp(OpCode::Negate, expr.location); break;
            case UnaryOp::LogicalNot: currentChunk().emitOp(OpCode::Not, expr.location); break;
        }
    }
    leaveDepth();
}

void BytecodeCompiler::visit(BinaryExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.op == BinaryOp::And) {
        expr.left->accept(*this);
        if (depthExceeded_) { leaveDepth(); return; }
        currentChunk().emitOp(OpCode::Dup, expr.location);
        std::size_t endJump = currentChunk().emitJump(OpCode::JumpIfFalse, expr.location);
        currentChunk().emitOp(OpCode::Pop, expr.location);
        expr.right->accept(*this);
        std::uint32_t endIp = static_cast<std::uint32_t>(currentChunk().code.size());
        currentChunk().patchJump(endJump, endIp);
        leaveDepth();
        return;
    }
    if (expr.op == BinaryOp::Or) {
        expr.left->accept(*this);
        if (depthExceeded_) { leaveDepth(); return; }
        currentChunk().emitOp(OpCode::Dup, expr.location);
        std::size_t endJump = currentChunk().emitJump(OpCode::JumpIfTrue, expr.location);
        currentChunk().emitOp(OpCode::Pop, expr.location);
        expr.right->accept(*this);
        std::uint32_t endIp = static_cast<std::uint32_t>(currentChunk().code.size());
        currentChunk().patchJump(endJump, endIp);
        leaveDepth();
        return;
    }

    expr.left->accept(*this);
    if (!depthExceeded_) {
        expr.right->accept(*this);
    }

    if (!depthExceeded_) {
        switch (expr.op) {
            case BinaryOp::Add: currentChunk().emitOp(OpCode::Add, expr.location); break;
            case BinaryOp::Sub: currentChunk().emitOp(OpCode::Sub, expr.location); break;
            case BinaryOp::Mul: currentChunk().emitOp(OpCode::Mul, expr.location); break;
            case BinaryOp::Div: currentChunk().emitOp(OpCode::Div, expr.location); break;
            case BinaryOp::Mod: currentChunk().emitOp(OpCode::Mod, expr.location); break;
            case BinaryOp::Eq:  currentChunk().emitOp(OpCode::Equal, expr.location); break;
            case BinaryOp::Neq: currentChunk().emitOp(OpCode::NotEqual, expr.location); break;
            case BinaryOp::Lt:  currentChunk().emitOp(OpCode::Less, expr.location); break;
            case BinaryOp::Lte: currentChunk().emitOp(OpCode::LessEqual, expr.location); break;
            case BinaryOp::Gt:  currentChunk().emitOp(OpCode::Greater, expr.location); break;
            case BinaryOp::Gte: currentChunk().emitOp(OpCode::GreaterEqual, expr.location); break;
            default: break;
        }
    }
    leaveDepth();
}

void BytecodeCompiler::visit(AssignExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.op == AssignOp::Assign) {
        expr.value->accept(*this);
        if (!depthExceeded_) {
            emitCheckTypeIfNeeded(expr.value->checkType, expr.location);
            emitStoreBinding(expr.binding, expr.location);
            if (expr.syncExportNamespace) {
                currentChunk().emitOp(OpCode::Pop, expr.location);
                currentChunk().emitOp(OpCode::LoadGlobal, expr.location);
                currentChunk().emitU32(static_cast<std::uint32_t>(expr.exportNamespaceSlot), expr.location);
                emitPushConstant(Value::makeString(expr.exportName), expr.location);
                emitLoadBinding(expr.binding, expr.location);
                currentChunk().emitOp(OpCode::IndexSet, expr.location);
            }
        }
        leaveDepth();
        return;
    }

    emitLoadBinding(expr.binding, expr.location);
    expr.value->accept(*this);
    if (!depthExceeded_) {
        emitCompoundOp(expr.op, expr.location);
        emitCheckTypeIfNeeded(expr.value->checkType, expr.location);
        emitStoreBinding(expr.binding, expr.location);
        if (expr.syncExportNamespace) {
            currentChunk().emitOp(OpCode::Pop, expr.location);
            currentChunk().emitOp(OpCode::LoadGlobal, expr.location);
            currentChunk().emitU32(static_cast<std::uint32_t>(expr.exportNamespaceSlot), expr.location);
            emitPushConstant(Value::makeString(expr.exportName), expr.location);
            emitLoadBinding(expr.binding, expr.location);
            currentChunk().emitOp(OpCode::IndexSet, expr.location);
        }
    }
    leaveDepth();
}

void BytecodeCompiler::visit(IndexAssignExpr& expr) {
    if (!enterDepth(expr.location)) return;
    expr.target->accept(*this);
    if (depthExceeded_) { leaveDepth(); return; }

    if (expr.isDotAccess) {
        std::size_t nameIdx = currentChunk().addConstant(Value::makeString(expr.fieldName));
        if (expr.op != AssignOp::Assign) {
            currentChunk().emitOp(OpCode::Dup, expr.location);
            currentChunk().emitOp(OpCode::LoadField, expr.location);
            currentChunk().emitU32(static_cast<std::uint32_t>(nameIdx), expr.location);
            expr.value->accept(*this);
            if (!depthExceeded_) emitCompoundOp(expr.op, expr.location);
        } else {
            expr.value->accept(*this);
        }
        if (!depthExceeded_) {
            emitCheckTypeIfNeeded(expr.value->checkType, expr.location);
            currentChunk().emitOp(OpCode::StoreField, expr.location);
            currentChunk().emitU32(static_cast<std::uint32_t>(nameIdx), expr.location);
        }
        leaveDepth();
        return;
    }

    expr.index->accept(*this);
    if (!depthExceeded_) {
        if (expr.op != AssignOp::Assign) {
            currentChunk().emitOp(OpCode::Dup2, expr.location);
            currentChunk().emitOp(OpCode::IndexGet, expr.location);
            expr.value->accept(*this);
            if (!depthExceeded_) emitCompoundOp(expr.op, expr.location);
        } else {
            expr.value->accept(*this);
        }
    }

    if (!depthExceeded_) {
        emitCheckTypeIfNeeded(expr.value->checkType, expr.location);
        currentChunk().emitOp(OpCode::IndexSet, expr.location);
    }
    leaveDepth();
}

void BytecodeCompiler::visit(CallExpr& expr) {
    if (!enterDepth(expr.location)) return;
    expr.callee->accept(*this);
    for (std::size_t i = 0; i < expr.args.size(); ++i) {
        if (depthExceeded_) break;
        expr.args[i]->accept(*this);
        if (!depthExceeded_ && i < expr.argCheckTypes.size() && expr.argCheckTypes[i]) {
            emitCheckTypeIfNeeded(expr.argCheckTypes[i], expr.args[i]->location);
        }
    }
    if (!depthExceeded_) {
        currentChunk().emitOp(OpCode::Call, expr.location);
        currentChunk().emitU32(static_cast<std::uint32_t>(expr.args.size()), expr.location);
    }
    leaveDepth();
}

void BytecodeCompiler::visit(ArrayExpr& expr) {
    if (!enterDepth(expr.location)) return;
    for (const auto& elem : expr.elements) {
        if (depthExceeded_) break;
        elem->accept(*this);
    }
    if (!depthExceeded_) {
        currentChunk().emitOp(OpCode::BuildArray, expr.location);
        currentChunk().emitU32(static_cast<std::uint32_t>(expr.elements.size()), expr.location);
    }
    leaveDepth();
}

void BytecodeCompiler::visit(DictExpr& expr) {
    if (!enterDepth(expr.location)) return;
    for (const auto& entry : expr.entries) {
        if (depthExceeded_) break;
        entry.key->accept(*this);
        if (depthExceeded_) break;
        entry.value->accept(*this);
    }
    if (!depthExceeded_) {
        currentChunk().emitOp(OpCode::BuildDict, expr.location);
        currentChunk().emitU32(static_cast<std::uint32_t>(expr.entries.size()), expr.location);
    }
    leaveDepth();
}

void BytecodeCompiler::visit(FnExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.functionIndex == 0) {
        diagnostics_.reportSemantic(expr.location, "Cannot compile anonymous function with invalid index.");
        leaveDepth();
        return;
    }
    std::string fnName = "<fn@" + std::to_string(expr.location.line) + ":" + std::to_string(expr.location.column) + ">";
    compileFunctionBody(expr.functionIndex,
                        fnName,
                        expr.paramDecls,
                        expr.minArity,
                        expr.isVariadic,
                        expr.variadicLocalSlot,
                        expr.isAsync,
                        expr.isGenerator,
                        false,
                        expr.localCount,
                        expr.localNames,
                        expr.upvalues,
                        expr.body.get(),
                        expr.location);
    if (!depthExceeded_) {
        emitClosureInstruction(expr.functionIndex, expr.upvalues, expr.location);
    }
    leaveDepth();
}

void BytecodeCompiler::visit(IndexExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.isEnumVariant) {
        currentChunk().emitOp(OpCode::MakeEnum, expr.location);
        currentChunk().emitU32(static_cast<std::uint32_t>(expr.enumTypeId), expr.location);
        currentChunk().emitU32(static_cast<std::uint32_t>(expr.enumVariantIndex), expr.location);
        leaveDepth();
        return;
    }
    if (expr.isModuleMember) {
        if (expr.isStdConstant) {
            emitStdConstant(expr.stdModuleName, expr.stdMemberName, expr.location);
        } else {
            emitLoadBinding(expr.moduleMemberBinding, expr.location);
        }
        leaveDepth();
        return;
    }
    expr.target->accept(*this);
    if (depthExceeded_) { leaveDepth(); return; }

    if (expr.isTupleIndex) {
        currentChunk().emitOp(OpCode::TupleGet, expr.location);
        currentChunk().emitU32(static_cast<std::uint32_t>(expr.tupleIndex), expr.location);
        leaveDepth();
        return;
    }
    if (expr.isDotAccess) {
        std::size_t nameIdx = currentChunk().addConstant(Value::makeString(expr.memberName));
        currentChunk().emitOp(OpCode::LoadField, expr.location);
        currentChunk().emitU32(static_cast<std::uint32_t>(nameIdx), expr.location);
        leaveDepth();
        return;
    }

    expr.index->accept(*this);
    if (!depthExceeded_) currentChunk().emitOp(OpCode::IndexGet, expr.location);
    leaveDepth();
}

void BytecodeCompiler::visit(GroupingExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.expression) {
        expr.expression->accept(*this);
    }
    leaveDepth();
}

void BytecodeCompiler::visit(TupleExpr& expr) {
    if (!enterDepth(expr.location)) return;
    for (const auto& elem : expr.elements) {
        if (depthExceeded_) break;
        elem->accept(*this);
    }
    if (!depthExceeded_) {
        currentChunk().emitOp(OpCode::BuildTuple, expr.location);
        currentChunk().emitU32(static_cast<std::uint32_t>(expr.elements.size()), expr.location);
    }
    leaveDepth();
}

void BytecodeCompiler::visit(StructInitExpr& expr) {
    if (!enterDepth(expr.location)) return;
    const StructMeta* meta = program_.findStructMeta(expr.structTypeId);
    if (!meta) {
        diagnostics_.reportSemantic(expr.location, "Unknown struct metadata for '" + expr.typeName + "'.");
        leaveDepth();
        return;
    }

    std::unordered_map<std::size_t, std::size_t> provided;
    for (std::size_t i = 0; i < expr.fields.size() && i < expr.initFieldIndices.size(); ++i) {
        provided[expr.initFieldIndices[i]] = i;
    }

    const auto defIt = structFieldDefaults_.find(expr.structTypeId);
    for (std::size_t fieldIdx = 0; fieldIdx < meta->fieldNames.size(); ++fieldIdx) {
        if (depthExceeded_) break;
        auto pit = provided.find(fieldIdx);
        if (pit != provided.end()) {
            std::size_t pos = pit->second;
            expr.fields[pos].value->accept(*this);
            if (!depthExceeded_ && pos < expr.fieldCheckTypes.size() && expr.fieldCheckTypes[pos]) {
                emitCheckTypeIfNeeded(expr.fieldCheckTypes[pos], expr.fields[pos].location);
            }
        } else if (defIt != structFieldDefaults_.end() &&
                   fieldIdx < defIt->second.size() &&
                   defIt->second[fieldIdx] != nullptr) {
            defIt->second[fieldIdx]->accept(*this);
        } else {
            currentChunk().emitOp(OpCode::PushNull, expr.location);
        }
    }

    if (!depthExceeded_) {
        currentChunk().emitOp(OpCode::BuildStruct, expr.location);
        currentChunk().emitU32(static_cast<std::uint32_t>(expr.structTypeId), expr.location);
    }
    leaveDepth();
}

void BytecodeCompiler::visit(OptionalChainExpr& expr) {
    if (!enterDepth(expr.location)) return;
    expr.target->accept(*this);
    if (depthExceeded_) { leaveDepth(); return; }

    // If TOS is null, leave null on stack and jump to end.
    std::size_t nullJump = currentChunk().emitJump(OpCode::JumpIfNull, expr.location);

    if (expr.isIndex) {
        expr.index->accept(*this);
        if (!depthExceeded_) currentChunk().emitOp(OpCode::IndexGet, expr.location);
    } else if (expr.isCall) {
        for (const auto& arg : expr.args) {
            if (depthExceeded_) break;
            arg->accept(*this);
        }
        if (!depthExceeded_) {
            currentChunk().emitOp(OpCode::Call, expr.location);
            currentChunk().emitU32(static_cast<std::uint32_t>(expr.args.size()), expr.location);
        }
    } else {
        std::size_t nameIdx = currentChunk().addConstant(Value::makeString(expr.memberName));
        currentChunk().emitOp(OpCode::LoadField, expr.location);
        currentChunk().emitU32(static_cast<std::uint32_t>(nameIdx), expr.location);
    }

    std::uint32_t endIp = static_cast<std::uint32_t>(currentChunk().code.size());
    currentChunk().patchJump(nullJump, endIp);
    leaveDepth();
}

void BytecodeCompiler::visit(NullCoalesceExpr& expr) {
    if (!enterDepth(expr.location)) return;
    expr.left->accept(*this);
    if (depthExceeded_) { leaveDepth(); return; }

    // If TOS is non-null, keep it and skip evaluating right side.
    std::size_t nonNullJump = currentChunk().emitJump(OpCode::JumpIfNotNull, expr.location);
    currentChunk().emitOp(OpCode::Pop, expr.location);
    expr.right->accept(*this);
    std::uint32_t endIp = static_cast<std::uint32_t>(currentChunk().code.size());
    currentChunk().patchJump(nonNullJump, endIp);
    leaveDepth();
}

void BytecodeCompiler::visit(RangeExpr& expr) {
    if (!enterDepth(expr.location)) return;
    expr.start->accept(*this);
    if (!depthExceeded_) expr.end->accept(*this);
    if (!depthExceeded_) currentChunk().emitOp(OpCode::BuildRange, expr.location);
    leaveDepth();
}

void BytecodeCompiler::visit(YieldExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.value) {
        expr.value->accept(*this);
    } else {
        currentChunk().emitOp(OpCode::PushNull, expr.location);
    }
    if (!depthExceeded_) {
        currentChunk().emitOp(OpCode::Yield, expr.location);
    }
    leaveDepth();
}

void BytecodeCompiler::visit(AwaitExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.value) {
        expr.value->accept(*this);
    } else {
        currentChunk().emitOp(OpCode::PushNull, expr.location);
    }
    if (!depthExceeded_) {
        currentChunk().emitOp(OpCode::Await, expr.location);
    }
    leaveDepth();
}

void BytecodeCompiler::visit(TypeTestExpr& expr) {
    if (!enterDepth(expr.location)) return;
    expr.target->accept(*this);
    if (!depthExceeded_) {
        std::size_t descIdx = encodeTypeDesc(expr.testedType);
        currentChunk().emitOp(OpCode::IsType, expr.location);
        currentChunk().emitU32(static_cast<std::uint32_t>(descIdx), expr.location);
    }
    leaveDepth();
}

void BytecodeCompiler::visit(CastExpr& expr) {
    if (!enterDepth(expr.location)) return;
    expr.target->accept(*this);
    if (!depthExceeded_) {
        std::size_t descIdx = encodeTypeDesc(expr.targetType);
        currentChunk().emitOp(OpCode::CastType, expr.location);
        currentChunk().emitU32(static_cast<std::uint32_t>(descIdx), expr.location);
    }
    leaveDepth();
}

void BytecodeCompiler::visit(MatchExpr& expr) {
    if (!enterDepth(expr.location)) return;
    expr.subject->accept(*this);
    if (depthExceeded_) { leaveDepth(); return; }

    currentChunk().emitOp(OpCode::StoreLocal, expr.location);
    currentChunk().emitU32(static_cast<std::uint32_t>(expr.hiddenSubjectSlot), expr.location);
    currentChunk().emitOp(OpCode::Pop, expr.location);

    std::vector<std::size_t> endJumps;

    for (const auto& arm : expr.arms) {
        if (depthExceeded_) break;

        currentChunk().emitOp(OpCode::LoadLocal, arm.location);
        currentChunk().emitU32(static_cast<std::uint32_t>(expr.hiddenSubjectSlot), arm.location);

        std::vector<std::size_t> failJumps;
        if (arm.pattern) {
            emitPatternTest(*arm.pattern, failJumps, arm.location);
        }

        // Pattern passed — bind variables (consumes subject copy from TOS).
        if (arm.pattern) {
            emitPatternBind(*arm.pattern, false, arm.location);
        } else {
            currentChunk().emitOp(OpCode::Pop, arm.location);
        }

        std::vector<std::size_t> guardFailJumps;
        if (arm.guard) {
            arm.guard->accept(*this);
            if (!depthExceeded_) {
                guardFailJumps.push_back(currentChunk().emitJump(OpCode::JumpIfFalse, arm.guard->location));
            }
        }

        if (arm.bodyExpr) {
            arm.bodyExpr->accept(*this);
        } else if (arm.bodyBlock) {
            for (const auto& st : arm.bodyBlock->statements) {
                if (depthExceeded_) break;
                if (st) st->accept(*this);
            }
            if (!depthExceeded_) currentChunk().emitOp(OpCode::PushNull, arm.location);
        } else {
            currentChunk().emitOp(OpCode::PushNull, arm.location);
        }

        currentChunk().emitOp(OpCode::CloseUpvalues, arm.location);
        currentChunk().emitU32(static_cast<std::uint32_t>(arm.startLocalSlot), arm.location);
        endJumps.push_back(currentChunk().emitJump(OpCode::Jump, arm.location));

        // Guard failed: close arm bindings and fall through to next arm.
        if (!guardFailJumps.empty()) {
            std::uint32_t gFailIp = static_cast<std::uint32_t>(currentChunk().code.size());
            patchAll(guardFailJumps, gFailIp);
            currentChunk().emitOp(OpCode::CloseUpvalues, arm.location);
            currentChunk().emitU32(static_cast<std::uint32_t>(arm.startLocalSlot), arm.location);
            std::size_t toNext = currentChunk().emitJump(OpCode::Jump, arm.location);
            std::uint32_t pFailIp = static_cast<std::uint32_t>(currentChunk().code.size());
            patchAll(failJumps, pFailIp);
            currentChunk().emitOp(OpCode::Pop, arm.location);
            std::uint32_t nextArmIp = static_cast<std::uint32_t>(currentChunk().code.size());
            currentChunk().patchJump(toNext, nextArmIp);
        } else {
            std::uint32_t pFailIp = static_cast<std::uint32_t>(currentChunk().code.size());
            patchAll(failJumps, pFailIp);
            currentChunk().emitOp(OpCode::Pop, arm.location);
        }
    }

    // No arm matched: evaluate to null.
    currentChunk().emitOp(OpCode::PushNull, expr.location);

    std::uint32_t endIp = static_cast<std::uint32_t>(currentChunk().code.size());
    patchAll(endJumps, endIp);
    leaveDepth();
}

void BytecodeCompiler::visit(ExprStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    if (stmt.expression) {
        stmt.expression->accept(*this);
        if (!depthExceeded_) currentChunk().emitOp(OpCode::Pop, stmt.location);
    }
    leaveDepth();
}

void BytecodeCompiler::visit(VarDeclStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    if (stmt.initializer) {
        stmt.initializer->accept(*this);
    } else {
        currentChunk().emitOp(OpCode::PushNull, stmt.location);
    }
    if (!depthExceeded_) {
        emitCheckTypeIfNeeded(stmt.checkType, stmt.location);
        emitStoreBinding(stmt.binding, stmt.location);
        currentChunk().emitOp(OpCode::Pop, stmt.location);
        if (stmt.isExported && stmt.hasExportNamespaceSlot && stmt.binding.isGlobal) {
            emitNamespaceSetFromGlobal(stmt.exportNamespaceSlot, stmt.name, stmt.binding.slot, stmt.location);
        }
    }
    leaveDepth();
}

void BytecodeCompiler::visit(DestructureVarStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    if (stmt.initializer) {
        stmt.initializer->accept(*this);
    } else {
        currentChunk().emitOp(OpCode::PushNull, stmt.location);
    }
    if (!depthExceeded_) {
        if (stmt.pattern) {
            emitPatternBind(*stmt.pattern, true, stmt.location);
        } else {
            currentChunk().emitOp(OpCode::Pop, stmt.location);
        }
    }
    leaveDepth();
}

void BytecodeCompiler::visit(BlockStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    for (const auto& inner : stmt.statements) {
        if (depthExceeded_) break;
        if (inner) inner->accept(*this);
    }
    if (!depthExceeded_) {
        currentChunk().emitOp(OpCode::CloseUpvalues, stmt.location);
        currentChunk().emitU32(static_cast<std::uint32_t>(stmt.startLocalSlot), stmt.location);
    }
    leaveDepth();
}

void BytecodeCompiler::visit(IfStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    stmt.condition->accept(*this);
    if (depthExceeded_) { leaveDepth(); return; }
    std::size_t elseJump = currentChunk().emitJump(OpCode::JumpIfFalse, stmt.location);

    stmt.thenBranch->accept(*this);
    if (depthExceeded_) { leaveDepth(); return; }

    if (stmt.elseBranch) {
        std::size_t endJump = currentChunk().emitJump(OpCode::Jump, stmt.location);
        std::uint32_t elseIp = static_cast<std::uint32_t>(currentChunk().code.size());
        currentChunk().patchJump(elseJump, elseIp);

        stmt.elseBranch->accept(*this);

        std::uint32_t endIp = static_cast<std::uint32_t>(currentChunk().code.size());
        currentChunk().patchJump(endJump, endIp);
    } else {
        std::uint32_t endIp = static_cast<std::uint32_t>(currentChunk().code.size());
        currentChunk().patchJump(elseJump, endIp);
    }
    leaveDepth();
}

void BytecodeCompiler::visit(WhileStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    std::uint32_t loopStart = static_cast<std::uint32_t>(currentChunk().code.size());
    std::size_t bodySlot = stmt.body ? stmt.body->startLocalSlot : 0;
    loopStack_.push_back(LoopContext{{}, {}, currentTryDepth_, bodySlot});

    stmt.condition->accept(*this);
    if (depthExceeded_) { loopStack_.pop_back(); leaveDepth(); return; }
    std::size_t exitJump = currentChunk().emitJump(OpCode::JumpIfFalse, stmt.location);

    stmt.body->accept(*this);
    if (depthExceeded_) { loopStack_.pop_back(); leaveDepth(); return; }

    patchAll(loopStack_.back().continueJumps, loopStart);

    currentChunk().emitOp(OpCode::Jump, stmt.location);
    currentChunk().emitU32(loopStart, stmt.location);

    std::uint32_t loopEnd = static_cast<std::uint32_t>(currentChunk().code.size());
    currentChunk().patchJump(exitJump, loopEnd);
    patchAll(loopStack_.back().breakJumps, loopEnd);

    currentChunk().emitOp(OpCode::CloseUpvalues, stmt.location);
    currentChunk().emitU32(static_cast<std::uint32_t>(bodySlot), stmt.location);

    loopStack_.pop_back();
    leaveDepth();
}

void BytecodeCompiler::visit(ForStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    if (stmt.initializer) {
        stmt.initializer->accept(*this);
        if (depthExceeded_) { leaveDepth(); return; }
    }

    std::uint32_t loopStart = static_cast<std::uint32_t>(currentChunk().code.size());
    std::size_t bodySlot = stmt.body ? stmt.body->startLocalSlot : stmt.startLocalSlot;
    loopStack_.push_back(LoopContext{{}, {}, currentTryDepth_, bodySlot});

    std::size_t exitJump = 0;
    bool hasCondition = (stmt.condition != nullptr);
    if (hasCondition) {
        stmt.condition->accept(*this);
        if (depthExceeded_) { loopStack_.pop_back(); leaveDepth(); return; }
        exitJump = currentChunk().emitJump(OpCode::JumpIfFalse, stmt.location);
    }

    stmt.body->accept(*this);
    if (depthExceeded_) { loopStack_.pop_back(); leaveDepth(); return; }

    std::uint32_t continueIp = static_cast<std::uint32_t>(currentChunk().code.size());
    patchAll(loopStack_.back().continueJumps, continueIp);

    currentChunk().emitOp(OpCode::CloseUpvalues, stmt.location);
    currentChunk().emitU32(static_cast<std::uint32_t>(stmt.startLocalSlot), stmt.location);

    if (stmt.increment) {
        stmt.increment->accept(*this);
        if (depthExceeded_) { loopStack_.pop_back(); leaveDepth(); return; }
        currentChunk().emitOp(OpCode::Pop, stmt.increment->location);
    }

    currentChunk().emitOp(OpCode::Jump, stmt.location);
    currentChunk().emitU32(loopStart, stmt.location);

    std::uint32_t loopEnd = static_cast<std::uint32_t>(currentChunk().code.size());
    if (hasCondition) {
        currentChunk().patchJump(exitJump, loopEnd);
    }
    patchAll(loopStack_.back().breakJumps, loopEnd);

    currentChunk().emitOp(OpCode::CloseUpvalues, stmt.location);
    currentChunk().emitU32(static_cast<std::uint32_t>(stmt.startLocalSlot), stmt.location);

    loopStack_.pop_back();
    leaveDepth();
}

void BytecodeCompiler::visit(ForInStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    stmt.iterable->accept(*this);
    if (depthExceeded_) { leaveDepth(); return; }
    currentChunk().emitOp(OpCode::StoreLocal, stmt.location);
    currentChunk().emitU32(static_cast<std::uint32_t>(stmt.hiddenIterSlot), stmt.location);
    currentChunk().emitOp(OpCode::Pop, stmt.location);

    emitPushConstant(Value::makeInt(0), stmt.location);
    currentChunk().emitOp(OpCode::StoreLocal, stmt.location);
    currentChunk().emitU32(static_cast<std::uint32_t>(stmt.hiddenIndexSlot), stmt.location);
    currentChunk().emitOp(OpCode::Pop, stmt.location);

    std::uint32_t loopStart = static_cast<std::uint32_t>(currentChunk().code.size());
    std::size_t iterVarSlot = stmt.varBinding.resolved ? stmt.varBinding.slot : stmt.startLocalSlot;
    loopStack_.push_back(LoopContext{{}, {}, currentTryDepth_, iterVarSlot});

    // IterStep advances indexSlot and stores the next item into outVarSlot,
    // or jumps to loopEnd when the iterable (array, string, tuple, range, dict, generator) is exhausted.
    currentChunk().emitOp(OpCode::IterStep, stmt.location);
    currentChunk().emitU32(static_cast<std::uint32_t>(stmt.hiddenIterSlot), stmt.location);
    currentChunk().emitU32(static_cast<std::uint32_t>(stmt.hiddenIndexSlot), stmt.location);
    currentChunk().emitU32(static_cast<std::uint32_t>(iterVarSlot), stmt.location);
    std::size_t doneJumpOffset = currentChunk().code.size();
    currentChunk().emitU32(0, stmt.location);

    stmt.body->accept(*this);
    if (depthExceeded_) { loopStack_.pop_back(); leaveDepth(); return; }

    std::uint32_t continueIp = static_cast<std::uint32_t>(currentChunk().code.size());
    patchAll(loopStack_.back().continueJumps, continueIp);

    currentChunk().emitOp(OpCode::CloseUpvalues, stmt.location);
    currentChunk().emitU32(static_cast<std::uint32_t>(iterVarSlot), stmt.location);

    currentChunk().emitOp(OpCode::Jump, stmt.location);
    currentChunk().emitU32(loopStart, stmt.location);

    std::uint32_t loopEnd = static_cast<std::uint32_t>(currentChunk().code.size());
    currentChunk().patchJump(doneJumpOffset, loopEnd);
    patchAll(loopStack_.back().breakJumps, loopEnd);

    currentChunk().emitOp(OpCode::CloseUpvalues, stmt.location);
    currentChunk().emitU32(static_cast<std::uint32_t>(stmt.startLocalSlot), stmt.location);

    loopStack_.pop_back();
    leaveDepth();
}

void BytecodeCompiler::visit(FnDeclStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    if (!stmt.isMethod && (stmt.declarationFailed || !stmt.binding.resolved || stmt.functionIndex == 0)) {
        diagnostics_.reportSemantic(stmt.location,
            "Cannot compile function '" + stmt.name + "' with unresolved binding.");
        leaveDepth();
        return;
    }
    if (stmt.isMethod && stmt.functionIndex == 0) {
        diagnostics_.reportSemantic(stmt.location,
            "Cannot compile method '" + stmt.name + "' with invalid function index.");
        leaveDepth();
        return;
    }

    if (!stmt.isMethod && !stmt.isTopLevel) {
        emitClosureInstruction(stmt.functionIndex, stmt.upvalues, stmt.location);
        emitStoreBinding(stmt.binding, stmt.location);
        currentChunk().emitOp(OpCode::Pop, stmt.location);
    }

    compileFunctionBody(stmt.functionIndex,
                        stmt.name,
                        stmt.paramDecls,
                        stmt.minArity,
                        stmt.isVariadic,
                        stmt.variadicLocalSlot,
                        stmt.isAsync,
                        stmt.isGenerator,
                        stmt.isMethod,
                        stmt.localCount,
                        stmt.localNames,
                        stmt.upvalues,
                        stmt.body.get(),
                        stmt.location);
    leaveDepth();
}

void BytecodeCompiler::visit(ReturnStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    if (stmt.value) {
        stmt.value->accept(*this);
    } else {
        currentChunk().emitOp(OpCode::PushNull, stmt.location);
    }
    if (!depthExceeded_) {
        emitCheckTypeIfNeeded(stmt.checkType, stmt.location);
        currentChunk().emitOp(OpCode::Return, stmt.location);
    }
    leaveDepth();
}

void BytecodeCompiler::visit(BreakStmt& stmt) {
    if (loopStack_.empty()) {
        diagnostics_.reportSemantic(stmt.location, "Cannot use 'break' outside of a loop.");
        return;
    }
    for (std::size_t k = loopStack_.back().tryDepthAtEntry; k < currentTryDepth_; ++k) {
        currentChunk().emitOp(OpCode::PopTry, stmt.location);
    }
    currentChunk().emitOp(OpCode::CloseUpvalues, stmt.location);
    currentChunk().emitU32(static_cast<std::uint32_t>(loopStack_.back().continueCloseSlot), stmt.location);
    std::size_t jump = currentChunk().emitJump(OpCode::Jump, stmt.location);
    loopStack_.back().breakJumps.push_back(jump);
}

void BytecodeCompiler::visit(ContinueStmt& stmt) {
    if (loopStack_.empty()) {
        diagnostics_.reportSemantic(stmt.location, "Cannot use 'continue' outside of a loop.");
        return;
    }
    for (std::size_t k = loopStack_.back().tryDepthAtEntry; k < currentTryDepth_; ++k) {
        currentChunk().emitOp(OpCode::PopTry, stmt.location);
    }
    currentChunk().emitOp(OpCode::CloseUpvalues, stmt.location);
    currentChunk().emitU32(static_cast<std::uint32_t>(loopStack_.back().continueCloseSlot), stmt.location);
    std::size_t jump = currentChunk().emitJump(OpCode::Jump, stmt.location);
    loopStack_.back().continueJumps.push_back(jump);
}

void BytecodeCompiler::visit(TryStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    std::size_t catchJumpOffset = currentChunk().emitJump(OpCode::PushTry, stmt.location);
    currentChunk().emitU32(static_cast<std::uint32_t>(stmt.startLocalSlot), stmt.location);

    ++currentTryDepth_;
    if (stmt.tryBlock) {
        stmt.tryBlock->accept(*this);
    }
    --currentTryDepth_;
    if (depthExceeded_) { leaveDepth(); return; }

    currentChunk().emitOp(OpCode::PopTry, stmt.location);
    std::size_t endJump = currentChunk().emitJump(OpCode::Jump, stmt.location);

    std::uint32_t catchIp = static_cast<std::uint32_t>(currentChunk().code.size());
    currentChunk().patchJump(catchJumpOffset, catchIp);

    if (!stmt.catchVar.empty()) {
        emitStoreBinding(stmt.catchBinding, stmt.location);
    }
    currentChunk().emitOp(OpCode::Pop, stmt.location);

    if (stmt.catchBlock) {
        for (const auto& inner : stmt.catchBlock->statements) {
            if (depthExceeded_) break;
            if (inner) inner->accept(*this);
        }
    }
    if (!depthExceeded_) {
        currentChunk().emitOp(OpCode::CloseUpvalues, stmt.location);
        currentChunk().emitU32(static_cast<std::uint32_t>(stmt.startLocalSlot), stmt.location);
    }

    std::uint32_t endIp = static_cast<std::uint32_t>(currentChunk().code.size());
    currentChunk().patchJump(endJump, endIp);
    leaveDepth();
}

void BytecodeCompiler::visit(ThrowStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    if (stmt.value) {
        stmt.value->accept(*this);
    } else {
        currentChunk().emitOp(OpCode::PushNull, stmt.location);
    }
    if (!depthExceeded_) currentChunk().emitOp(OpCode::Throw, stmt.location);
    leaveDepth();
}

void BytecodeCompiler::visit(ImportStmt&) {}

void BytecodeCompiler::visit(ExportListStmt&) {}

void BytecodeCompiler::visit(StructDeclStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    for (const auto& m : stmt.methods) {
        if (depthExceeded_) break;
        if (m) m->accept(*this);
    }
    leaveDepth();
}

void BytecodeCompiler::visit(EnumDeclStmt&) {}

void BytecodeCompiler::visit(InterfaceDeclStmt&) {}

} // namespace muz
