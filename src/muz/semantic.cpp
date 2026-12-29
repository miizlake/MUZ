#include "muz/semantic.hpp"

#include "muz/stdlib.hpp"

#include <algorithm>
#include <unordered_set>

namespace muz {

namespace {

ModuleInterface buildStdModuleInterface(const StdModuleSpec& spec, std::size_t namespaceSlot) {
    ModuleInterface iface;
    iface.moduleId = spec.name;
    iface.displayName = spec.name;
    iface.isStdModule = true;
    iface.namespaceGlobalSlot = namespaceSlot;
    iface.hasRuntimeSlots = true;
    for (const auto& m : spec.members) {
        ExportedSymbolInfo info;
        info.name = m.name;
        info.isConst = true;
        info.isPrivate = false;
        if (m.isConstant) {
            info.kind = SymbolKind::Constant;
            info.isStdConstant = true;
            info.constantValue = m.constantValue;
            if (m.constantValue.isFloat()) info.type = Type::makeFloat();
            else if (m.constantValue.isInt()) info.type = Type::makeInt();
            else if (m.constantValue.isString()) info.type = Type::makeString();
            else if (m.constantValue.isBool()) info.type = Type::makeBool();
            else info.type = Type::makeAny();
        } else {
            info.kind = SymbolKind::Builtin;
            info.isBuiltin = true;
            info.builtinIndex = m.builtinIndex;
            info.minArity = m.minArgs;
            info.maxArity = m.maxArgs;
            info.type = Type::makeAny();
        }
        iface.exports.emplace(m.name, std::move(info));
    }
    return iface;
}

bool exprContainsYield(const Expr* expr);
bool stmtContainsYield(const Stmt* stmt);

bool blockContainsYield(const BlockStmt* block) {
    if (!block) return false;
    for (const auto& s : block->statements) {
        if (stmtContainsYield(s.get())) return true;
    }
    return false;
}

bool exprContainsYield(const Expr* expr) {
    if (!expr) return false;
    if (dynamic_cast<const YieldExpr*>(expr)) return true;
    if (dynamic_cast<const FnExpr*>(expr)) return false; // nested fn boundary
    if (auto* u = dynamic_cast<const UnaryExpr*>(expr)) return exprContainsYield(u->operand.get());
    if (auto* b = dynamic_cast<const BinaryExpr*>(expr)) {
        return exprContainsYield(b->left.get()) || exprContainsYield(b->right.get());
    }
    if (auto* a = dynamic_cast<const AssignExpr*>(expr)) return exprContainsYield(a->value.get());
    if (auto* ia = dynamic_cast<const IndexAssignExpr*>(expr)) {
        return exprContainsYield(ia->target.get()) || exprContainsYield(ia->index.get()) ||
               exprContainsYield(ia->value.get());
    }
    if (auto* c = dynamic_cast<const CallExpr*>(expr)) {
        if (exprContainsYield(c->callee.get())) return true;
        for (const auto& arg : c->args) {
            if (exprContainsYield(arg.get())) return true;
        }
        return false;
    }
    if (auto* arr = dynamic_cast<const ArrayExpr*>(expr)) {
        for (const auto& e : arr->elements) {
            if (exprContainsYield(e.get())) return true;
        }
        return false;
    }
    if (auto* tup = dynamic_cast<const TupleExpr*>(expr)) {
        for (const auto& e : tup->elements) {
            if (exprContainsYield(e.get())) return true;
        }
        return false;
    }
    if (auto* d = dynamic_cast<const DictExpr*>(expr)) {
        for (const auto& kv : d->entries) {
            if (exprContainsYield(kv.key.get()) || exprContainsYield(kv.value.get())) return true;
        }
        return false;
    }
    if (auto* s = dynamic_cast<const StructInitExpr*>(expr)) {
        for (const auto& f : s->fields) {
            if (exprContainsYield(f.value.get())) return true;
        }
        return false;
    }
    if (auto* idx = dynamic_cast<const IndexExpr*>(expr)) {
        return exprContainsYield(idx->target.get()) || exprContainsYield(idx->index.get());
    }
    if (auto* g = dynamic_cast<const GroupingExpr*>(expr)) return exprContainsYield(g->expression.get());
    if (auto* oc = dynamic_cast<const OptionalChainExpr*>(expr)) {
        if (exprContainsYield(oc->target.get()) || exprContainsYield(oc->index.get())) return true;
        for (const auto& arg : oc->args) {
            if (exprContainsYield(arg.get())) return true;
        }
        return false;
    }
    if (auto* nc = dynamic_cast<const NullCoalesceExpr*>(expr)) {
        return exprContainsYield(nc->left.get()) || exprContainsYield(nc->right.get());
    }
    if (auto* r = dynamic_cast<const RangeExpr*>(expr)) {
        return exprContainsYield(r->start.get()) || exprContainsYield(r->end.get());
    }
    if (auto* aw = dynamic_cast<const AwaitExpr*>(expr)) return exprContainsYield(aw->value.get());
    if (auto* tt = dynamic_cast<const TypeTestExpr*>(expr)) return exprContainsYield(tt->target.get());
    if (auto* ca = dynamic_cast<const CastExpr*>(expr)) return exprContainsYield(ca->target.get());
    if (auto* m = dynamic_cast<const MatchExpr*>(expr)) {
        if (exprContainsYield(m->subject.get())) return true;
        for (const auto& arm : m->arms) {
            if (exprContainsYield(arm.guard.get()) || exprContainsYield(arm.bodyExpr.get()) ||
                blockContainsYield(arm.bodyBlock.get())) return true;
        }
        return false;
    }
    return false;
}

bool stmtContainsYield(const Stmt* stmt) {
    if (!stmt) return false;
    if (dynamic_cast<const FnDeclStmt*>(stmt)) return false; // nested fn boundary
    if (auto* es = dynamic_cast<const ExprStmt*>(stmt)) return exprContainsYield(es->expression.get());
    if (auto* vd = dynamic_cast<const VarDeclStmt*>(stmt)) return exprContainsYield(vd->initializer.get());
    if (auto* dv = dynamic_cast<const DestructureVarStmt*>(stmt)) return exprContainsYield(dv->initializer.get());
    if (auto* b = dynamic_cast<const BlockStmt*>(stmt)) return blockContainsYield(b);
    if (auto* i = dynamic_cast<const IfStmt*>(stmt)) {
        return exprContainsYield(i->condition.get()) || blockContainsYield(i->thenBranch.get()) ||
               stmtContainsYield(i->elseBranch.get());
    }
    if (auto* w = dynamic_cast<const WhileStmt*>(stmt)) {
        return exprContainsYield(w->condition.get()) || blockContainsYield(w->body.get());
    }
    if (auto* f = dynamic_cast<const ForStmt*>(stmt)) {
        return stmtContainsYield(f->initializer.get()) || exprContainsYield(f->condition.get()) ||
               exprContainsYield(f->increment.get()) || blockContainsYield(f->body.get());
    }
    if (auto* fi = dynamic_cast<const ForInStmt*>(stmt)) {
        return exprContainsYield(fi->iterable.get()) || blockContainsYield(fi->body.get());
    }
    if (auto* r = dynamic_cast<const ReturnStmt*>(stmt)) return exprContainsYield(r->value.get());
    if (auto* t = dynamic_cast<const TryStmt*>(stmt)) {
        return blockContainsYield(t->tryBlock.get()) || blockContainsYield(t->catchBlock.get());
    }
    if (auto* th = dynamic_cast<const ThrowStmt*>(stmt)) return exprContainsYield(th->value.get());
    return false;
}

void collectEnumVariantsInPattern(const Pattern* pat, std::unordered_set<std::size_t>& covered) {
    if (!pat) return;
    if (pat->kind == PatternKind::EnumVariant) {
        covered.insert(pat->variantIndex);
    } else if (pat->kind == PatternKind::Or) {
        for (const auto& sub : pat->elements) {
            collectEnumVariantsInPattern(sub.get(), covered);
        }
    }
}

bool isNullLiteral(const Expr* e) {
    if (auto* g = dynamic_cast<const GroupingExpr*>(e)) return isNullLiteral(g->expression.get());
    auto* lit = dynamic_cast<const LiteralExpr*>(e);
    return lit && lit->kind == LiteralKind::Null;
}

} // namespace

SemanticAnalyzer::SemanticAnalyzer(DiagnosticEngine& diagnostics)
    : diagnostics_(diagnostics) {
    fnContexts_.emplace_back();
    fnContexts_.back().functionIndex = 0;
    fnContexts_.back().scopes.emplace_back();
    fnContexts_.back().narrowedScopes.emplace_back();
    registerBuiltins();
}

void SemanticAnalyzer::registerBuiltins() {
    const auto& list = StdLib::builtins();
    const std::size_t globalCount = StdLib::globalBuiltinCount();
    const std::size_t limit = globalCount < list.size() ? globalCount : list.size();
    for (std::size_t i = 0; i < limit; ++i) {
        Symbol sym;
        sym.name = list[i].name;
        sym.kind = SymbolKind::Builtin;
        sym.isGlobal = true;
        sym.slot = i;
        sym.minArity = list[i].minArgs;
        sym.maxArity = list[i].maxArgs;
        sym.type = Type::makeAny();
        defineInCurrentScope(sym);
    }
}

void SemanticAnalyzer::collectExportListNames(Program& program) {
    exportListNames_.clear();
    for (const auto& stmtPtr : program.statements) {
        if (auto* exp = dynamic_cast<ExportListStmt*>(stmtPtr.get())) {
            for (const auto& name : exp->names) {
                exportListNames_.insert(name);
            }
        }
    }
}

TypePtr SemanticAnalyzer::resolveTypeAnnotation(const TypeAnnotation* annot) {
    if (!annot) return Type::makeAny();

    switch (annot->kind) {
        case TypeAnnotKind::Optional: {
            return Type::makeOptional(resolveTypeAnnotation(annot->inner.get()));
        }
        case TypeAnnotKind::Tuple: {
            std::vector<TypePtr> elems;
            elems.reserve(annot->args.size());
            for (const auto& a : annot->args) {
                elems.push_back(resolveTypeAnnotation(a.get()));
            }
            return Type::makeTuple(std::move(elems));
        }
        case TypeAnnotKind::Function: {
            std::vector<TypePtr> paramTypes;
            paramTypes.reserve(annot->args.size());
            for (const auto& a : annot->args) {
                paramTypes.push_back(resolveTypeAnnotation(a.get()));
            }
            TypePtr varElem = annot->variadicElem ? resolveTypeAnnotation(annot->variadicElem.get()) : nullptr;
            TypePtr ret = annot->returnType ? resolveTypeAnnotation(annot->returnType.get()) : Type::makeAny();
            return Type::makeFunction(std::move(paramTypes), std::move(ret), annot->args.size(), std::move(varElem));
        }
        case TypeAnnotKind::Generic: {
            if (annot->name == "array") {
                if (annot->args.size() != 1) {
                    diagnostics_.reportSemantic(annot->location,
                        "Type 'array' expects exactly 1 type argument.");
                    return Type::makeArray(Type::makeAny());
                }
                return Type::makeArray(resolveTypeAnnotation(annot->args[0].get()));
            }
            if (annot->name == "dict") {
                if (annot->args.size() != 2) {
                    diagnostics_.reportSemantic(annot->location,
                        "Type 'dict' expects exactly 2 type arguments.");
                    return Type::makeDict(Type::makeAny(), Type::makeAny());
                }
                return Type::makeDict(resolveTypeAnnotation(annot->args[0].get()),
                                      resolveTypeAnnotation(annot->args[1].get()));
            }
            if (annot->name == "generator") {
                if (annot->args.size() != 1) {
                    diagnostics_.reportSemantic(annot->location,
                        "Type 'generator' expects exactly 1 type argument.");
                    return Type::makeGenerator(Type::makeAny());
                }
                return Type::makeGenerator(resolveTypeAnnotation(annot->args[0].get()));
            }
            if (annot->name == "task") {
                if (annot->args.size() != 1) {
                    diagnostics_.reportSemantic(annot->location,
                        "Type 'task' expects exactly 1 type argument.");
                    return Type::makeTask(Type::makeAny());
                }
                return Type::makeTask(resolveTypeAnnotation(annot->args[0].get()));
            }
            diagnostics_.reportSemantic(annot->location,
                "Unknown generic type '" + annot->name + "'.");
            return Type::makeAny();
        }
        case TypeAnnotKind::Named: {
            const std::string& n = annot->name;
            if (n == "any") return Type::makeAny();
            if (n == "unknown") return Type::makeUnknown();
            if (n == "never") return Type::makeNever();
            if (n == "void") return Type::makeVoid();
            if (n == "null") return Type::makeNull();
            if (n == "bool") return Type::makeBool();
            if (n == "int") return Type::makeInt();
            if (n == "float") return Type::makeFloat();
            if (n == "string") return Type::makeString();
            if (n == "range") return Type::makeRange();
            if (n == "array") return Type::makeArray(Type::makeAny());
            if (n == "dict") return Type::makeDict(Type::makeAny(), Type::makeAny());
            if (n == "generator") return Type::makeGenerator(Type::makeAny());
            if (n == "task") return Type::makeTask(Type::makeAny());

            if (const Symbol* sym = lookupTypeSymbol(n)) {
                if (sym->kind == SymbolKind::StructType) {
                    return Type::makeStruct(sym->nominalTypeId, sym->name);
                }
                if (sym->kind == SymbolKind::EnumType) {
                    return Type::makeEnum(sym->nominalTypeId, sym->name);
                }
                if (sym->kind == SymbolKind::InterfaceType) {
                    return Type::makeInterface(sym->nominalTypeId, sym->name);
                }
            }
            diagnostics_.reportSemantic(annot->location, "Unknown type '" + n + "'.");
            return Type::makeAny();
        }
    }
    return Type::makeAny();
}

const Symbol* SemanticAnalyzer::lookupTypeSymbol(const std::string& name) const {
    for (auto ctxIt = fnContexts_.rbegin(); ctxIt != fnContexts_.rend(); ++ctxIt) {
        for (auto scIt = ctxIt->scopes.rbegin(); scIt != ctxIt->scopes.rend(); ++scIt) {
            auto found = scIt->find(name);
            if (found != scIt->end() &&
                (found->second.kind == SymbolKind::StructType ||
                 found->second.kind == SymbolKind::EnumType ||
                 found->second.kind == SymbolKind::InterfaceType)) {
                return &found->second;
            }
        }
    }
    return nullptr;
}

void SemanticAnalyzer::registerNarrowing(const std::string& name, TypePtr type) {
    if (!fnContexts_.empty() && !fnContexts_.back().narrowedScopes.empty() && type) {
        fnContexts_.back().narrowedScopes.back()[name] = std::move(type);
    }
}

TypePtr SemanticAnalyzer::lookupNarrowedType(const std::string& name) const {
    if (fnContexts_.empty()) return nullptr;
    const auto& ns = fnContexts_.back().narrowedScopes;
    for (auto it = ns.rbegin(); it != ns.rend(); ++it) {
        auto found = it->find(name);
        if (found != it->end()) return found->second;
    }
    return nullptr;
}

void SemanticAnalyzer::extractConditionNarrowings(
    const Expr* cond,
    std::vector<std::pair<std::string, TypePtr>>& thenNarrow,
    std::vector<std::pair<std::string, TypePtr>>& elseNarrow) const {
    if (!cond) return;
    if (auto* g = dynamic_cast<const GroupingExpr*>(cond)) {
        extractConditionNarrowings(g->expression.get(), thenNarrow, elseNarrow);
        return;
    }
    if (auto* tt = dynamic_cast<const TypeTestExpr*>(cond)) {
        if (auto* id = dynamic_cast<const IdentifierExpr*>(tt->target.get())) {
            if (tt->testedType) {
                thenNarrow.emplace_back(id->name, tt->testedType);
            }
        }
        return;
    }
    if (auto* bin = dynamic_cast<const BinaryExpr*>(cond)) {
        if (bin->op == BinaryOp::Neq) {
            const IdentifierExpr* id = nullptr;
            if (isNullLiteral(bin->right.get())) id = dynamic_cast<const IdentifierExpr*>(bin->left.get());
            else if (isNullLiteral(bin->left.get())) id = dynamic_cast<const IdentifierExpr*>(bin->right.get());
            if (id && id->inferredType && id->inferredType->isOptional()) {
                thenNarrow.emplace_back(id->name, id->inferredType->unwrapOptional());
            }
        } else if (bin->op == BinaryOp::Eq) {
            const IdentifierExpr* id = nullptr;
            if (isNullLiteral(bin->right.get())) id = dynamic_cast<const IdentifierExpr*>(bin->left.get());
            else if (isNullLiteral(bin->left.get())) id = dynamic_cast<const IdentifierExpr*>(bin->right.get());
            if (id && id->inferredType && id->inferredType->isOptional()) {
                elseNarrow.emplace_back(id->name, id->inferredType->unwrapOptional());
            }
        } else if (bin->op == BinaryOp::And) {
            std::vector<std::pair<std::string, TypePtr>> dummy;
            extractConditionNarrowings(bin->left.get(), thenNarrow, dummy);
            extractConditionNarrowings(bin->right.get(), thenNarrow, dummy);
        }
    }
}

void SemanticAnalyzer::predeclareNominalTypes(Program& program) {
    // Pass 1: register names & IDs for structs, enums, interfaces so forward/recursive refs work.
    for (const auto& stmtPtr : program.statements) {
        if (auto* s = dynamic_cast<StructDeclStmt*>(stmtPtr.get())) {
            if (lookupCurrentScope(s->name)) {
                diagnostics_.reportSemantic(s->location,
                    "Redeclaration of symbol '" + s->name + "' in the same scope.");
                continue;
            }
            std::size_t id = nextTypeId_++;
            s->structTypeId = id;
            bool isExported = (s->visibility == Visibility::Export) ||
                              (exportListNames_.count(s->name) > 0 && s->visibility != Visibility::Private);
            s->isExported = isExported;

            Symbol sym;
            sym.name = s->name;
            sym.kind = SymbolKind::StructType;
            sym.isGlobal = true;
            sym.isExported = isExported;
            sym.isPrivate = (s->visibility == Visibility::Private);
            sym.nominalTypeId = id;
            sym.type = Type::makeStruct(id, s->name);
            sym.location = s->location;
            defineInCurrentScope(sym);

            StructTypeInfo info;
            info.id = id;
            info.name = s->name;
            localStructs_[id] = info;
            typeCtx_.registerStruct(info);
        } else if (auto* e = dynamic_cast<EnumDeclStmt*>(stmtPtr.get())) {
            if (lookupCurrentScope(e->name)) {
                diagnostics_.reportSemantic(e->location,
                    "Redeclaration of symbol '" + e->name + "' in the same scope.");
                continue;
            }
            std::size_t id = nextTypeId_++;
            e->enumTypeId = id;
            bool isExported = (e->visibility == Visibility::Export) ||
                              (exportListNames_.count(e->name) > 0 && e->visibility != Visibility::Private);
            e->isExported = isExported;

            EnumTypeInfo info;
            info.id = id;
            info.name = e->name;
            std::unordered_set<std::string> seen;
            for (const auto& v : e->variants) {
                if (!seen.insert(v.name).second) {
                    diagnostics_.reportSemantic(v.location,
                        "Duplicate variant '" + v.name + "' in enum '" + e->name + "'.");
                    continue;
                }
                info.variantIndex[v.name] = info.variantNames.size();
                info.variantNames.push_back(v.name);
            }
            localEnums_[id] = info;
            typeCtx_.registerEnum(info);

            Symbol sym;
            sym.name = e->name;
            sym.kind = SymbolKind::EnumType;
            sym.isGlobal = true;
            sym.isExported = isExported;
            sym.isPrivate = (e->visibility == Visibility::Private);
            sym.nominalTypeId = id;
            sym.type = Type::makeEnum(id, e->name);
            sym.location = e->location;
            defineInCurrentScope(sym);
        } else if (auto* iface = dynamic_cast<InterfaceDeclStmt*>(stmtPtr.get())) {
            if (lookupCurrentScope(iface->name)) {
                diagnostics_.reportSemantic(iface->location,
                    "Redeclaration of symbol '" + iface->name + "' in the same scope.");
                continue;
            }
            std::size_t id = nextTypeId_++;
            iface->interfaceTypeId = id;
            bool isExported = (iface->visibility == Visibility::Export) ||
                              (exportListNames_.count(iface->name) > 0 && iface->visibility != Visibility::Private);
            iface->isExported = isExported;

            InterfaceTypeInfo info;
            info.id = id;
            info.name = iface->name;
            localInterfaces_[id] = info;
            typeCtx_.registerInterface(info);

            Symbol sym;
            sym.name = iface->name;
            sym.kind = SymbolKind::InterfaceType;
            sym.isGlobal = true;
            sym.isExported = isExported;
            sym.isPrivate = (iface->visibility == Visibility::Private);
            sym.nominalTypeId = id;
            sym.type = Type::makeInterface(id, iface->name);
            sym.location = iface->location;
            defineInCurrentScope(sym);
        }
    }

    // Pass 2: resolve field types & method signatures for structs and interfaces.
    for (const auto& stmtPtr : program.statements) {
        if (auto* iface = dynamic_cast<InterfaceDeclStmt*>(stmtPtr.get())) {
            if (iface->interfaceTypeId == 0) continue;
            InterfaceTypeInfo info;
            info.id = iface->interfaceTypeId;
            info.name = iface->name;
            for (auto& m : iface->methods) {
                std::vector<TypePtr> paramTypes;
                std::size_t minP = 0;
                TypePtr varElem;
                for (std::size_t i = 0; i < m.params.size(); ++i) {
                    auto& p = m.params[i];
                    if (i == 0 && p.name == "self") {
                        // implicit receiver parameter omitted from external call signature
                        continue;
                    }
                    TypePtr pt = p.typeAnnot ? resolveTypeAnnotation(p.typeAnnot.get()) : Type::makeAny();
                    p.resolvedType = pt;
                    if (p.isVariadic) varElem = pt;
                    else {
                        paramTypes.push_back(pt);
                        if (!p.defaultValue) ++minP;
                    }
                }
                TypePtr ret = m.returnTypeAnnot ? resolveTypeAnnotation(m.returnTypeAnnot.get()) : Type::makeAny();
                if (m.isAsync) ret = Type::makeTask(ret);
                m.resolvedType = Type::makeFunction(std::move(paramTypes), std::move(ret), minP, std::move(varElem));
                info.methods.push_back(MethodSignature{m.name, m.resolvedType, m.isAsync, false});
            }
            localInterfaces_[info.id] = info;
            typeCtx_.registerInterface(info);
        }
    }

    for (const auto& stmtPtr : program.statements) {
        if (auto* s = dynamic_cast<StructDeclStmt*>(stmtPtr.get())) {
            if (s->structTypeId == 0) continue;
            StructTypeInfo info;
            info.id = s->structTypeId;
            info.name = s->name;
            for (auto& f : s->fields) {
                if (info.fieldIndex.count(f.name) > 0) {
                    diagnostics_.reportSemantic(f.location,
                        "Duplicate field '" + f.name + "' in struct '" + s->name + "'.");
                    continue;
                }
                TypePtr ft = f.typeAnnot ? resolveTypeAnnotation(f.typeAnnot.get()) : Type::makeAny();
                f.resolvedType = ft;
                info.fieldIndex[f.name] = info.fieldNames.size();
                info.fieldNames.push_back(f.name);
                info.fieldTypes.push_back(ft);
                info.fieldHasDefault.push_back(f.defaultValue != nullptr);
            }
            for (std::size_t i = 0; i < s->interfaces.size(); ++i) {
                const Symbol* isym = lookupTypeSymbol(s->interfaces[i]);
                if (!isym || isym->kind != SymbolKind::InterfaceType) {
                    diagnostics_.reportSemantic(s->interfaceLocations[i],
                        "Unknown interface '" + s->interfaces[i] + "'.");
                    continue;
                }
                info.declaredInterfaces.push_back(isym->nominalTypeId);
                pendingInterfaceChecks_.emplace_back(s->structTypeId, isym->nominalTypeId);
            }
            for (auto& m : s->methods) {
                if (!m) continue;
                m->functionIndex = nextFunctionIndex_++;
                m->isMethod = true;
                std::vector<TypePtr> paramTypes;
                std::size_t minP = 0;
                TypePtr varElem;
                for (std::size_t i = 0; i < m->paramDecls.size(); ++i) {
                    auto& p = m->paramDecls[i];
                    if (i == 0 && p.name == "self") {
                        p.resolvedType = Type::makeStruct(s->structTypeId, s->name);
                        continue;
                    }
                    TypePtr pt = p.typeAnnot ? resolveTypeAnnotation(p.typeAnnot.get()) : Type::makeAny();
                    p.resolvedType = pt;
                    if (p.isVariadic) varElem = pt;
                    else {
                        paramTypes.push_back(pt);
                        if (!p.defaultValue) ++minP;
                    }
                }
                bool isGen = !m->isAsync && blockContainsYield(m->body.get());
                m->isGenerator = isGen;
                TypePtr ret = m->returnTypeAnnot ? resolveTypeAnnotation(m->returnTypeAnnot.get()) : Type::makeAny();
                if (m->isAsync && ret->kind != TypeKind::Task) {
                    ret = Type::makeTask(ret);
                } else if (isGen && ret->kind != TypeKind::Generator) {
                    ret = Type::makeGenerator(ret);
                }
                m->resolvedReturnType = ret;
                TypePtr sig = Type::makeFunction(std::move(paramTypes), std::move(ret), minP, std::move(varElem));
                m->resolvedFnType = sig;
                info.methods[m->name] = MethodSignature{m->name, sig, m->isAsync, isGen};
            }
            localStructs_[info.id] = info;
            typeCtx_.registerStruct(info);
        }
    }

    // Check explicit interface conformance
    for (const auto& [structId, ifaceId] : pendingInterfaceChecks_) {
        std::string reason;
        if (!typeCtx_.structSatisfiesInterface(structId, ifaceId, &reason)) {
            const auto* sInfo = typeCtx_.findStruct(structId);
            SourceLocation loc = options_.displayName.empty() ? SourceLocation{} : SourceLocation{options_.displayName, 1, 1};
            for (const auto& st : program.statements) {
                if (auto* sd = dynamic_cast<StructDeclStmt*>(st.get()); sd && sInfo && sd->structTypeId == structId) {
                    loc = sd->location;
                    break;
                }
            }
            diagnostics_.reportSemantic(loc, reason);
        }
    }
    pendingInterfaceChecks_.clear();
}

const ModuleInterface* SemanticAnalyzer::lookupModuleInterface(const std::string& moduleId) const {
    auto it = resolvedInterfaces_.find(moduleId);
    if (it != resolvedInterfaces_.end()) return &it->second;
    auto itStd = ownedStdInterfaces_.find(moduleId);
    if (itStd != ownedStdInterfaces_.end()) return &itStd->second;
    return nullptr;
}

void SemanticAnalyzer::registerModuleInterface(const ModuleInterface& iface) {
    resolvedInterfaces_[iface.moduleId] = iface;
    for (const auto& [id, sInfo] : iface.structs) {
        typeCtx_.registerStruct(sInfo);
    }
    for (const auto& [id, eInfo] : iface.enums) {
        typeCtx_.registerEnum(eInfo);
    }
    for (const auto& [id, iInfo] : iface.interfaces) {
        typeCtx_.registerInterface(iInfo);
    }
    if (iface.isStdModule && iface.hasRuntimeSlots) {
        if (stdModuleNamespaceSlots_.find(iface.moduleId) == stdModuleNamespaceSlots_.end()) {
            stdModuleNamespaceSlots_[iface.moduleId] = iface.namespaceGlobalSlot;
            usedStdModules_.push_back(iface.moduleId);
        }
    }
}

std::size_t SemanticAnalyzer::getOrAllocateStdNamespaceSlot(const std::string& stdName) {
    auto it = stdModuleNamespaceSlots_.find(stdName);
    if (it != stdModuleNamespaceSlots_.end()) return it->second;
    std::size_t slot = nextGlobalSlot_++;
    stdModuleNamespaceSlots_[stdName] = slot;
    usedStdModules_.push_back(stdName);
    return slot;
}

const ModuleInterface* SemanticAnalyzer::resolveImportInterface(const std::string& importPath,
                                                                const SourceLocation& loc,
                                                                std::string& outError) {
    outError.clear();
    if (options_.resolveModule) {
        const ModuleInterface* iface = options_.resolveModule(importPath, loc, outError);
        if (iface) {
            registerModuleInterface(*iface);
            return lookupModuleInterface(iface->moduleId);
        }
        return nullptr;
    }

    if (const StdModuleSpec* spec = StdLib::findStdModule(importPath)) {
        auto existing = ownedStdInterfaces_.find(spec->name);
        if (existing != ownedStdInterfaces_.end()) return &existing->second;
        std::size_t nsSlot = getOrAllocateStdNamespaceSlot(spec->name);
        ModuleInterface built = buildStdModuleInterface(*spec, nsSlot);
        auto [it, inserted] = ownedStdInterfaces_.emplace(spec->name, std::move(built));
        (void)inserted;
        return &it->second;
    }

    outError = "Cannot resolve module '" + importPath + "' (no module loader configured for file imports).";
    return nullptr;
}

bool SemanticAnalyzer::isGlobalScope() const noexcept {
    return fnContexts_.size() == 1 && fnContexts_[0].scopes.size() == 1;
}

void SemanticAnalyzer::pushBlockScope() {
    fnContexts_.back().scopes.emplace_back();
    fnContexts_.back().narrowedScopes.emplace_back();
}

void SemanticAnalyzer::popBlockScope() {
    auto& scopes = fnContexts_.back().scopes;
    if (scopes.size() > 1) scopes.pop_back();
    auto& ns = fnContexts_.back().narrowedScopes;
    if (ns.size() > 1) ns.pop_back();
}

bool SemanticAnalyzer::defineInCurrentScope(const Symbol& sym) {
    auto& current = fnContexts_.back().scopes.back();
    if (current.find(sym.name) != current.end()) return false;
    current.emplace(sym.name, sym);
    return true;
}

const Symbol* SemanticAnalyzer::lookupCurrentScope(const std::string& name) const {
    const auto& current = fnContexts_.back().scopes.back();
    auto found = current.find(name);
    return found != current.end() ? &found->second : nullptr;
}

Symbol* SemanticAnalyzer::lookupCurrentScopeMutable(const std::string& name) {
    auto& current = fnContexts_.back().scopes.back();
    auto found = current.find(name);
    return found != current.end() ? &found->second : nullptr;
}

const Symbol* SemanticAnalyzer::lookupInFunction(std::size_t fnCtxIdx, const std::string& name) const {
    const auto& scopes = fnContexts_[fnCtxIdx].scopes;
    for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
        auto found = it->find(name);
        if (found != it->end()) return &found->second;
    }
    return nullptr;
}

const Symbol* SemanticAnalyzer::lookupNearest(const std::string& name) const {
    for (auto ctxIt = fnContexts_.rbegin(); ctxIt != fnContexts_.rend(); ++ctxIt) {
        for (auto scIt = ctxIt->scopes.rbegin(); scIt != ctxIt->scopes.rend(); ++scIt) {
            auto found = scIt->find(name);
            if (found != scIt->end()) return &found->second;
        }
    }
    return nullptr;
}

std::size_t SemanticAnalyzer::addUpvalue(std::size_t fnCtxIdx, bool isLocal, std::size_t index, bool isConst) {
    auto& upvalues = fnContexts_[fnCtxIdx].upvalues;
    for (std::size_t i = 0; i < upvalues.size(); ++i) {
        if (upvalues[i].isLocal == isLocal && upvalues[i].index == index) return i;
    }
    upvalues.push_back(UpvalueDesc{isLocal, index, isConst});
    return upvalues.size() - 1;
}

bool SemanticAnalyzer::resolveUpvalue(std::size_t fnCtxIdx, const std::string& name, ResolvedBinding& outBinding) {
    if (fnCtxIdx == 0) return false;

    if (const Symbol* parentSym = lookupInFunction(fnCtxIdx - 1, name)) {
        if (parentSym->kind == SymbolKind::StructType ||
            parentSym->kind == SymbolKind::EnumType ||
            parentSym->kind == SymbolKind::InterfaceType) {
            return false;
        }
        bool isConst = (parentSym->kind == SymbolKind::Constant ||
                        parentSym->kind == SymbolKind::Function ||
                        parentSym->kind == SymbolKind::Module ||
                        parentSym->isImported);
        if (parentSym->isGlobal ||
            parentSym->kind == SymbolKind::Builtin ||
            parentSym->isStdConstant) {
            outBinding = ResolvedBinding{
                true,
                parentSym->kind != SymbolKind::Builtin && !parentSym->isStdConstant,
                isConst,
                parentSym->kind == SymbolKind::Builtin,
                false,
                parentSym->slot
            };
            return true;
        }
        std::size_t upIdx = addUpvalue(fnCtxIdx, true, parentSym->slot, isConst);
        outBinding = ResolvedBinding{true, false, isConst, false, true, upIdx};
        return true;
    }

    ResolvedBinding parentBinding;
    if (resolveUpvalue(fnCtxIdx - 1, name, parentBinding)) {
        if (!parentBinding.isUpvalue) {
            outBinding = parentBinding;
            return true;
        }
        std::size_t upIdx = addUpvalue(fnCtxIdx, false, parentBinding.slot, parentBinding.isConst);
        outBinding = ResolvedBinding{true, false, parentBinding.isConst, false, true, upIdx};
        return true;
    }
    return false;
}

bool SemanticAnalyzer::resolveIdentifier(const std::string& name,
                                         ResolvedBinding& outBinding,
                                         SymbolKind& outKind,
                                         const Symbol** outSym) {
    std::size_t curIdx = fnContexts_.size() - 1;
    if (const Symbol* localOrGlobal = lookupInFunction(curIdx, name)) {
        outKind = localOrGlobal->kind;
        if (outSym) *outSym = localOrGlobal;
        if (localOrGlobal->kind == SymbolKind::StructType ||
            localOrGlobal->kind == SymbolKind::EnumType ||
            localOrGlobal->kind == SymbolKind::InterfaceType) {
            outBinding = ResolvedBinding{};
            return true;
        }
        outBinding = ResolvedBinding{
            true,
            localOrGlobal->isGlobal && localOrGlobal->kind != SymbolKind::Builtin && !localOrGlobal->isStdConstant,
            localOrGlobal->kind == SymbolKind::Constant ||
                localOrGlobal->kind == SymbolKind::Function ||
                localOrGlobal->kind == SymbolKind::Module ||
                localOrGlobal->isImported,
            localOrGlobal->kind == SymbolKind::Builtin,
            false,
            localOrGlobal->slot
        };
        return true;
    }

    if (curIdx > 0) {
        if (const Symbol* nearest = lookupNearest(name)) {
            outKind = nearest->kind;
            if (outSym) *outSym = nearest;
            if (nearest->kind == SymbolKind::StructType ||
                nearest->kind == SymbolKind::EnumType ||
                nearest->kind == SymbolKind::InterfaceType) {
                outBinding = ResolvedBinding{};
                return true;
            }
        }
        if (resolveUpvalue(curIdx, name, outBinding)) return true;
    }

    return false;
}

void SemanticAnalyzer::predeclareTopLevelFunctions(Program& program) {
    for (const auto& stmtPtr : program.statements) {
        auto* fn = dynamic_cast<FnDeclStmt*>(stmtPtr.get());
        if (!fn) continue;

        if (const Symbol* existing = lookupCurrentScope(fn->name)) {
            if (existing->kind == SymbolKind::Builtin) {
                diagnostics_.reportSemantic(fn->location,
                    "Cannot redefine built-in function '" + fn->name + "'.");
            } else {
                diagnostics_.reportSemantic(fn->location,
                    "Redeclaration of symbol '" + fn->name + "' in the same scope.");
            }
            fn->declarationFailed = true;
            continue;
        }

        std::vector<TypePtr> paramTypes;
        TypePtr varElem;
        for (auto& p : fn->paramDecls) {
            TypePtr pt = p.typeAnnot ? resolveTypeAnnotation(p.typeAnnot.get()) : Type::makeAny();
            p.resolvedType = pt;
            if (p.isVariadic) varElem = pt;
            else paramTypes.push_back(pt);
        }
        bool isGen = !fn->isAsync && blockContainsYield(fn->body.get());
        fn->isGenerator = isGen;

        TypePtr ret = fn->returnTypeAnnot ? resolveTypeAnnotation(fn->returnTypeAnnot.get()) : Type::makeAny();
        if (fn->isAsync && ret->kind != TypeKind::Task) {
            ret = Type::makeTask(ret);
        } else if (isGen && ret->kind != TypeKind::Generator) {
            ret = Type::makeGenerator(ret);
        }
        fn->resolvedReturnType = ret;
        fn->resolvedFnType = Type::makeFunction(paramTypes, ret, fn->minArity, varElem);

        bool isExported = (fn->visibility == Visibility::Export) ||
                          (exportListNames_.count(fn->name) > 0 && fn->visibility != Visibility::Private);
        bool isPrivate = (fn->visibility == Visibility::Private);

        Symbol sym;
        sym.name = fn->name;
        sym.kind = SymbolKind::Function;
        sym.isGlobal = true;
        sym.isExported = isExported;
        sym.isPrivate = isPrivate;
        sym.isVariadic = fn->isVariadic;
        sym.slot = nextGlobalSlot_++;
        sym.minArity = fn->minArity;
        sym.maxArity = fn->isVariadic ? StdLib::kVariadic : fn->params.size();
        sym.functionIndex = nextFunctionIndex_++;
        sym.type = fn->resolvedFnType;
        sym.hasExplicitType = (fn->returnTypeAnnot != nullptr);
        sym.location = fn->location;

        defineInCurrentScope(sym);
        globalNames_[sym.slot] = sym.name;

        fn->functionIndex = sym.functionIndex;
        fn->isTopLevel = true;
        fn->isExported = isExported;
        fn->binding = ResolvedBinding{true, true, true, false, false, sym.slot};
    }
}

ResolvedBinding SemanticAnalyzer::declareVariable(const std::string& name,
                                                  bool isConst,
                                                  const SourceLocation& loc,
                                                  Visibility visibility,
                                                  TypePtr type,
                                                  bool hasExplicitType) {
    if (const Symbol* existing = lookupCurrentScope(name)) {
        if (existing->kind == SymbolKind::Builtin) {
            diagnostics_.reportSemantic(loc, "Cannot shadow built-in '" + name + "' in global scope.");
        } else {
            diagnostics_.reportSemantic(loc, "Variable '" + name + "' is already declared in this scope.");
        }
        return ResolvedBinding{false, isGlobalScope(), isConst, false, false, 0};
    }

    bool isGlobal = isGlobalScope();
    std::size_t slot = isGlobal ? nextGlobalSlot_++ : allocateTempLocalSlot();
    bool isExported = isGlobal && ((visibility == Visibility::Export) ||
                                   (exportListNames_.count(name) > 0 && visibility != Visibility::Private));
    bool isPrivate = isGlobal && (visibility == Visibility::Private);

    Symbol sym;
    sym.name = name;
    sym.kind = isConst ? SymbolKind::Constant : SymbolKind::Variable;
    sym.isGlobal = isGlobal;
    sym.isExported = isExported;
    sym.isPrivate = isPrivate;
    sym.slot = slot;
    sym.type = type ? std::move(type) : Type::makeAny();
    sym.hasExplicitType = hasExplicitType;
    sym.location = loc;
    defineInCurrentScope(sym);
    if (isGlobal) {
        globalNames_[slot] = name;
    } else {
        auto& ln = fnContexts_.back().localNames;
        if (slot >= ln.size()) ln.resize(slot + 1);
        ln[slot] = name;
    }

    return ResolvedBinding{true, isGlobal, isConst, false, false, slot};
}

std::size_t SemanticAnalyzer::allocateTempLocalSlot() {
    auto& ctx = fnContexts_.back();
    std::size_t slot = ctx.currentLocalSlot++;
    if (ctx.currentLocalSlot > ctx.maxLocalSlots) {
        ctx.maxLocalSlots = ctx.currentLocalSlot;
    }
    return slot;
}

bool SemanticAnalyzer::enterDepth(const SourceLocation& loc) {
    if (depthExceeded_) return false;
    if (recursionDepth_ >= maxRecursionDepth_) {
        depthExceeded_ = true;
        diagnostics_.reportSemantic(
            loc,
            "Maximum semantic analysis nesting depth exceeded (limit: " +
                std::to_string(maxRecursionDepth_) + ").");
        return false;
    }
    ++recursionDepth_;
    return true;
}

void SemanticAnalyzer::leaveDepth() noexcept {
    if (recursionDepth_ > 0) --recursionDepth_;
}

bool SemanticAnalyzer::isPatternIrrefutable(const Pattern& pat) const {
    if (pat.kind == PatternKind::Wildcard || pat.kind == PatternKind::Binding) return true;
    if (pat.kind == PatternKind::Or) {
        for (const auto& sub : pat.elements) {
            if (sub && isPatternIrrefutable(*sub)) return true;
        }
    }
    return false;
}

void SemanticAnalyzer::bindPatternVariables(Pattern& pat, const TypePtr& subjectType, bool isConst, bool isMatchBinding) {
    (void)isMatchBinding;
    switch (pat.kind) {
        case PatternKind::Wildcard:
        case PatternKind::Literal:
            return;
        case PatternKind::Binding:
            pat.inferredType = subjectType ? subjectType : Type::makeAny();
            pat.binding = declareVariable(pat.name, isConst, pat.location, Visibility::Default, pat.inferredType, false);
            return;
        case PatternKind::EnumVariant: {
            const Symbol* sym = lookupTypeSymbol(pat.name);
            if (!sym || sym->kind != SymbolKind::EnumType) {
                diagnostics_.reportSemantic(pat.location, "Unknown enum type '" + pat.name + "' in pattern.");
                return;
            }
            const EnumTypeInfo* eInfo = typeCtx_.findEnum(sym->nominalTypeId);
            if (!eInfo) return;
            auto it = eInfo->variantIndex.find(pat.variant);
            if (it == eInfo->variantIndex.end()) {
                diagnostics_.reportSemantic(pat.location,
                    "Enum '" + eInfo->name + "' has no variant '" + pat.variant + "'.");
                return;
            }
            pat.nominalTypeId = eInfo->id;
            pat.variantIndex = it->second;
            pat.inferredType = Type::makeEnum(eInfo->id, eInfo->name);
            return;
        }
        case PatternKind::Tuple:
        case PatternKind::Array:
            for (std::size_t i = 0; i < pat.elements.size(); ++i) {
                TypePtr elemT = Type::makeAny();
                if (pat.kind == PatternKind::Tuple && subjectType && subjectType->kind == TypeKind::Tuple &&
                    i < subjectType->params.size()) {
                    elemT = subjectType->params[i];
                } else if (pat.kind == PatternKind::Array && subjectType && subjectType->kind == TypeKind::Array &&
                           !subjectType->params.empty()) {
                    elemT = subjectType->params[0];
                }
                if (pat.elements[i]) bindPatternVariables(*pat.elements[i], elemT, isConst, isMatchBinding);
            }
            return;
        case PatternKind::Struct: {
            const Symbol* sym = lookupTypeSymbol(pat.name);
            if (!sym || sym->kind != SymbolKind::StructType) {
                diagnostics_.reportSemantic(pat.location, "Unknown struct type '" + pat.name + "' in pattern.");
                return;
            }
            const StructTypeInfo* sInfo = typeCtx_.findStruct(sym->nominalTypeId);
            if (!sInfo) return;
            pat.nominalTypeId = sInfo->id;
            pat.inferredType = Type::makeStruct(sInfo->id, sInfo->name);
            for (auto& f : pat.fields) {
                auto it = sInfo->fieldIndex.find(f.name);
                if (it == sInfo->fieldIndex.end()) {
                    diagnostics_.reportSemantic(f.location,
                        "Struct '" + sInfo->name + "' has no field '" + f.name + "'.");
                    continue;
                }
                TypePtr ft = sInfo->fieldTypes[it->second];
                if (f.pattern) bindPatternVariables(*f.pattern, ft, isConst, isMatchBinding);
            }
            return;
        }
        case PatternKind::Dict:
            for (auto& f : pat.fields) {
                TypePtr vt = Type::makeAny();
                if (subjectType && subjectType->kind == TypeKind::Dict && subjectType->params.size() >= 2) {
                    vt = subjectType->params[1];
                }
                if (f.pattern) bindPatternVariables(*f.pattern, vt, isConst, isMatchBinding);
            }
            return;
        case PatternKind::Or:
            for (auto& sub : pat.elements) {
                if (sub) bindPatternVariables(*sub, subjectType, isConst, isMatchBinding);
            }
            return;
    }
}

void SemanticAnalyzer::analyze(Program& program) {
    SemanticModuleOptions opts;
    opts.moduleId = "<script>";
    opts.displayName = "<script>";
    opts.globalSlotOffset = 0;
    opts.functionIndexOffset = 1;
    opts.nextTypeIdOffset = 1;
    opts.isModule = false;
    opts.allocateRuntimeSlots = false;
    (void)analyzeModule(program, opts);
}

ModuleInterface SemanticAnalyzer::analyzeModule(Program& program, const SemanticModuleOptions& options) {
    options_ = options;
    nextGlobalSlot_ = options.globalSlotOffset;
    nextFunctionIndex_ = options.functionIndexOffset;
    nextTypeId_ = options.nextTypeIdOffset > 0 ? options.nextTypeIdOffset : 1;
    recursionDepth_ = 0;
    depthExceeded_ = false;
    hasModuleNamespaceSlot_ = false;
    moduleNamespaceSlot_ = 0;
    moduleInitStateSlot_ = 0;
    resolvedInterfaces_.clear();
    ownedStdInterfaces_.clear();
    stdModuleNamespaceSlots_.clear();
    usedStdModules_.clear();
    globalNames_.clear();
    localStructs_.clear();
    localEnums_.clear();
    localInterfaces_.clear();
    pendingInterfaceChecks_.clear();

    if (options.allocateRuntimeSlots) {
        moduleNamespaceSlot_ = nextGlobalSlot_++;
        moduleInitStateSlot_ = nextGlobalSlot_++;
        hasModuleNamespaceSlot_ = true;
        globalNames_[moduleNamespaceSlot_] = "module:" + options.displayName;
        globalNames_[moduleInitStateSlot_] = "initState:" + options.displayName;
    }

    fnContexts_.clear();
    fnContexts_.emplace_back();
    fnContexts_.back().functionIndex = 0;
    fnContexts_.back().scopes.emplace_back();
    fnContexts_.back().narrowedScopes.emplace_back();
    registerBuiltins();

    // Process imports first so imported types (structs, enums, interfaces) are visible
    // to local struct fields, function signatures, and interface conformance checks!
    for (auto& stmt : program.statements) {
        if (auto* imp = dynamic_cast<ImportStmt*>(stmt.get())) {
            imp->accept(*this);
        }
    }

    collectExportListNames(program);
    predeclareNominalTypes(program);
    predeclareTopLevelFunctions(program);

    for (auto& stmt : program.statements) {
        if (depthExceeded_) break;
        if (!stmt || dynamic_cast<ImportStmt*>(stmt.get())) continue;
        stmt->accept(*this);
    }

    program.globalCount = nextGlobalSlot_;
    program.topLevelLocalCount = fnContexts_[0].maxLocalSlots;
    program.localNames = fnContexts_[0].localNames;
    program.globalNames.clear();
    for (const auto& [slot, name] : globalNames_) {
        program.globalNames.emplace_back(slot, name);
    }

    ModuleInterface iface;
    iface.moduleId = options.moduleId;
    iface.displayName = options.displayName;
    iface.isStdModule = false;
    iface.hasRuntimeSlots = hasModuleNamespaceSlot_;
    iface.namespaceGlobalSlot = moduleNamespaceSlot_;
    iface.initStateGlobalSlot = moduleInitStateSlot_;
    iface.structs = localStructs_;
    iface.enums = localEnums_;
    iface.interfaces = localInterfaces_;

    for (const auto& [name, sym] : fnContexts_[0].scopes[0]) {
        if (sym.kind == SymbolKind::Builtin || sym.kind == SymbolKind::Module || sym.isImported) {
            continue;
        }
        if (sym.isPrivate) {
            iface.privateNames.insert(name);
            continue;
        }
        if (sym.isExported) {
            ExportedSymbolInfo exp;
            exp.name = name;
            exp.kind = sym.kind;
            exp.isConst = (sym.kind == SymbolKind::Constant || sym.kind == SymbolKind::Function);
            exp.isPrivate = false;
            exp.isVariadic = sym.isVariadic;
            exp.globalSlot = sym.slot;
            exp.minArity = sym.minArity;
            exp.maxArity = sym.maxArity;
            exp.functionIndex = sym.functionIndex;
            exp.nominalTypeId = sym.nominalTypeId;
            exp.type = sym.type;
            iface.exports.emplace(name, std::move(exp));
        }
    }

    return iface;
}

void SemanticAnalyzer::visit(LiteralExpr& expr) {
    switch (expr.kind) {
        case LiteralKind::Null:   expr.inferredType = Type::makeNull(); break;
        case LiteralKind::Bool:   expr.inferredType = Type::makeBool(); break;
        case LiteralKind::Int:    expr.inferredType = Type::makeInt(); break;
        case LiteralKind::Float:  expr.inferredType = Type::makeFloat(); break;
        case LiteralKind::String: expr.inferredType = Type::makeString(); break;
    }
}

void SemanticAnalyzer::visit(IdentifierExpr& expr) {
    ResolvedBinding binding;
    SymbolKind kind = SymbolKind::Variable;
    const Symbol* sym = nullptr;
    if (!resolveIdentifier(expr.name, binding, kind, &sym)) {
        diagnostics_.reportSemantic(expr.location, "Undefined variable '" + expr.name + "'.");
        expr.inferredType = Type::makeAny();
        return;
    }
    if (sym && sym->kind == SymbolKind::EnumType) {
        expr.isEnumType = true;
        expr.enumTypeId = sym->nominalTypeId;
        expr.inferredType = sym->type;
        return;
    }
    if (sym && sym->kind == SymbolKind::StructType) {
        expr.isStructType = true;
        expr.structTypeId = sym->nominalTypeId;
        expr.inferredType = sym->type;
        return;
    }
    if (sym && sym->kind == SymbolKind::InterfaceType) {
        expr.inferredType = sym->type;
        return;
    }
    expr.binding = binding;
    if (sym && sym->isStdConstant) {
        expr.isStdConstant = true;
        expr.stdModuleName = sym->stdModuleName;
        expr.stdMemberName = sym->stdMemberName;
    }
    TypePtr narrowed = lookupNarrowedType(expr.name);
    if (narrowed) {
        expr.inferredType = narrowed;
    } else if (sym && sym->type) {
        expr.inferredType = sym->type;
    } else {
        expr.inferredType = Type::makeAny();
    }
}

void SemanticAnalyzer::visit(UnaryExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.operand) expr.operand->accept(*this);
    leaveDepth();
    TypePtr ot = expr.operand ? expr.operand->inferredType : Type::makeAny();
    if (expr.op == UnaryOp::LogicalNot) {
        expr.inferredType = Type::makeBool();
    } else {
        if (ot && ot->kind == TypeKind::Unknown) {
            diagnostics_.reportSemantic(expr.location,
                "Cannot apply unary '-' to value of type 'unknown' without narrowing or cast.");
        } else if (ot && ot->isOptional()) {
            diagnostics_.reportSemantic(expr.location,
                "Cannot apply unary '-' to optional type '" + ot->toString() + "'.");
        } else if (ot && ot->kind == TypeKind::Int) {
            expr.inferredType = Type::makeInt();
            return;
        } else if (ot && ot->kind == TypeKind::Float) {
            expr.inferredType = Type::makeFloat();
            return;
        }
        expr.inferredType = Type::makeAny();
    }
}

void SemanticAnalyzer::visit(BinaryExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.left) expr.left->accept(*this);
    if (!depthExceeded_ && expr.right) expr.right->accept(*this);
    leaveDepth();
    if (depthExceeded_) return;

    TypePtr lt = expr.left && expr.left->inferredType ? expr.left->inferredType : Type::makeAny();
    TypePtr rt = expr.right && expr.right->inferredType ? expr.right->inferredType : Type::makeAny();

    switch (expr.op) {
        case BinaryOp::Eq:
        case BinaryOp::Neq:
        case BinaryOp::Lt:
        case BinaryOp::Lte:
        case BinaryOp::Gt:
        case BinaryOp::Gte:
            if (expr.op != BinaryOp::Eq && expr.op != BinaryOp::Neq) {
                if (lt->isUnknown() || rt->isUnknown()) {
                    diagnostics_.reportSemantic(expr.location,
                        "Cannot compare value of type 'unknown' without narrowing or cast.");
                } else if (lt->isOptional() || rt->isOptional()) {
                    diagnostics_.reportSemantic(expr.location,
                        "Cannot order optional values ('" + lt->toString() + "' and '" + rt->toString() + "').");
                }
            }
            expr.inferredType = Type::makeBool();
            return;
        case BinaryOp::And:
        case BinaryOp::Or:
            expr.inferredType = Type::makeBool();
            return;
        case BinaryOp::Add:
            if (lt->isUnknown() || rt->isUnknown()) {
                diagnostics_.reportSemantic(expr.location,
                    "Cannot apply '+' to value of type 'unknown' without narrowing or cast.");
            } else if (lt->isOptional() || rt->isOptional()) {
                diagnostics_.reportSemantic(expr.location,
                    "Cannot apply '+' to optional type ('" + lt->toString() + "' and '" + rt->toString() + "').");
            }
            if (lt->kind == TypeKind::String || rt->kind == TypeKind::String) {
                expr.inferredType = Type::makeString();
            } else if (lt->kind == TypeKind::Int && rt->kind == TypeKind::Int) {
                expr.inferredType = Type::makeInt();
            } else if (lt->isNumeric() && rt->isNumeric()) {
                expr.inferredType = Type::makeFloat();
            } else {
                expr.inferredType = Type::makeAny();
            }
            return;
        case BinaryOp::Sub:
        case BinaryOp::Mul:
        case BinaryOp::Div:
        case BinaryOp::Mod:
            if (lt->isUnknown() || rt->isUnknown()) {
                diagnostics_.reportSemantic(expr.location,
                    "Cannot apply arithmetic operator to value of type 'unknown' without narrowing or cast.");
            } else if (lt->isOptional() || rt->isOptional()) {
                diagnostics_.reportSemantic(expr.location,
                    "Cannot apply arithmetic operator to optional type ('" + lt->toString() + "' and '" + rt->toString() + "').");
            }
            if (lt->kind == TypeKind::Int && rt->kind == TypeKind::Int) {
                expr.inferredType = Type::makeInt();
            } else if (lt->isNumeric() && rt->isNumeric()) {
                expr.inferredType = Type::makeFloat();
            } else {
                expr.inferredType = Type::makeAny();
            }
            return;
    }
}

void SemanticAnalyzer::visit(AssignExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.value) expr.value->accept(*this);
    leaveDepth();
    if (depthExceeded_) return;

    ResolvedBinding binding;
    SymbolKind kind = SymbolKind::Variable;
    const Symbol* sym = nullptr;
    if (!resolveIdentifier(expr.name, binding, kind, &sym)) {
        diagnostics_.reportSemantic(expr.location, "Undefined variable '" + expr.name + "'.");
        return;
    }
    if (sym && sym->isImported) {
        diagnostics_.reportSemantic(expr.location, "Cannot reassign imported symbol '" + expr.name + "'.");
        return;
    }
    if (kind == SymbolKind::Module) {
        diagnostics_.reportSemantic(expr.location, "Cannot reassign module alias '" + expr.name + "'.");
        return;
    }
    if (kind == SymbolKind::Constant) {
        diagnostics_.reportSemantic(expr.location, "Cannot reassign constant '" + expr.name + "'.");
        return;
    }
    if (kind == SymbolKind::Function || kind == SymbolKind::Builtin) {
        diagnostics_.reportSemantic(expr.location, "Cannot assign to function '" + expr.name + "'.");
        return;
    }

    TypePtr valType = expr.value && expr.value->inferredType ? expr.value->inferredType : Type::makeAny();
    if (sym && sym->hasExplicitType && sym->type && expr.op == AssignOp::Assign) {
        if (!typeCtx_.isAssignableTo(sym->type, valType)) {
            diagnostics_.reportSemantic(expr.location,
                "Cannot assign value of type '" + valType->toString() +
                "' to variable '" + expr.name + "' of type '" + sym->type->toString() + "'.");
        } else if (typeCtx_.needsRuntimeCheck(sym->type, valType)) {
            expr.value->checkType = sym->type;
        }
    }

    binding.isConst = false;
    expr.binding = binding;
    expr.inferredType = (sym && sym->hasExplicitType && sym->type) ? sym->type : valType;

    if (sym && sym->isGlobal && sym->isExported && hasModuleNamespaceSlot_) {
        expr.syncExportNamespace = true;
        expr.exportNamespaceSlot = moduleNamespaceSlot_;
        expr.exportName = sym->name;
    }
}

void SemanticAnalyzer::visit(IndexAssignExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.target) expr.target->accept(*this);
    if (!depthExceeded_ && expr.index) expr.index->accept(*this);
    if (!depthExceeded_ && expr.value) expr.value->accept(*this);
    leaveDepth();
    if (depthExceeded_) return;

    if (auto* ident = dynamic_cast<IdentifierExpr*>(expr.target.get())) {
        const Symbol* sym = lookupNearest(ident->name);
        if (sym && sym->kind == SymbolKind::Module) {
            diagnostics_.reportSemantic(expr.location,
                "Cannot mutate exported member of module '" + ident->name + "'.");
        }
    }

    TypePtr targetType = expr.target && expr.target->inferredType ? expr.target->inferredType : Type::makeAny();
    TypePtr valType = expr.value && expr.value->inferredType ? expr.value->inferredType : Type::makeAny();
    if (targetType->isOptional()) {
        diagnostics_.reportSemantic(expr.location,
            "Cannot assign through optional type '" + targetType->toString() + "'.");
    } else if (targetType->isUnknown()) {
        diagnostics_.reportSemantic(expr.location,
            "Cannot mutate value of type 'unknown' without narrowing or cast.");
    } else if (expr.isDotAccess && targetType->kind == TypeKind::Struct) {
        const StructTypeInfo* sInfo = typeCtx_.findStruct(targetType->typeId);
        if (sInfo) {
            auto it = sInfo->fieldIndex.find(expr.fieldName);
            if (it == sInfo->fieldIndex.end()) {
                diagnostics_.reportSemantic(expr.location,
                    "Struct '" + sInfo->name + "' has no field '" + expr.fieldName + "'.");
            } else {
                expr.isStructField = true;
                TypePtr ft = sInfo->fieldTypes[it->second];
                if (ft && expr.op == AssignOp::Assign) {
                    if (!typeCtx_.isAssignableTo(ft, valType)) {
                        diagnostics_.reportSemantic(expr.location,
                            "Cannot assign value of type '" + valType->toString() +
                            "' to field '" + sInfo->name + "." + expr.fieldName +
                            "' of type '" + ft->toString() + "'.");
                    } else if (typeCtx_.needsRuntimeCheck(ft, valType) && expr.value) {
                        expr.value->checkType = ft;
                    }
                }
            }
        }
    } else if (!expr.isDotAccess && targetType->kind == TypeKind::Array && !targetType->params.empty()) {
        TypePtr elemT = targetType->params[0];
        if (expr.op == AssignOp::Assign && elemT && elemT->kind != TypeKind::Any) {
            if (!typeCtx_.isAssignableTo(elemT, valType)) {
                diagnostics_.reportSemantic(expr.location,
                    "Cannot store value of type '" + valType->toString() +
                    "' in '" + targetType->toString() + "'.");
            } else if (typeCtx_.needsRuntimeCheck(elemT, valType) && expr.value) {
                expr.value->checkType = elemT;
            }
        }
    }
    expr.inferredType = valType;
}

void SemanticAnalyzer::visit(CallExpr& expr) {
    if (!enterDepth(expr.location)) return;
    for (auto& arg : expr.args) {
        if (depthExceeded_) break;
        if (arg) arg->accept(*this);
    }

    if (depthExceeded_) {
        leaveDepth();
        return;
    }

    if (auto* lit = dynamic_cast<LiteralExpr*>(expr.callee.get())) {
        diagnostics_.reportSemantic(lit->location, "Literal value is not callable.");
        leaveDepth();
        return;
    }

    if (expr.callee) expr.callee->accept(*this);
    leaveDepth();
    if (depthExceeded_) return;

    auto checkArity = [&](const std::string& label, std::size_t minA, std::size_t maxA) {
        std::size_t argc = expr.args.size();
        if (argc < minA || argc > maxA) {
            if (minA == maxA) {
                diagnostics_.reportSemantic(expr.location,
                    "Function '" + label + "' expects " +
                    std::to_string(minA) + " argument(s), got " +
                    std::to_string(argc) + ".");
            } else if (maxA == StdLib::kVariadic) {
                diagnostics_.reportSemantic(expr.location,
                    "Function '" + label + "' expects at least " +
                    std::to_string(minA) + " argument(s), got " +
                    std::to_string(argc) + ".");
            } else {
                diagnostics_.reportSemantic(expr.location,
                    "Function '" + label + "' expects between " +
                    std::to_string(minA) + " and " +
                    std::to_string(maxA) + " argument(s), got " +
                    std::to_string(argc) + ".");
            }
        }
    };

    auto checkFnType = [&](const std::string& label, const TypePtr& fnType) {
        if (!fnType || fnType->kind != TypeKind::Function) return;
        std::size_t minA = fnType->minParams;
        std::size_t maxA = fnType->variadicElem ? StdLib::kVariadic : fnType->params.size();
        checkArity(label, minA, maxA);

        expr.argCheckTypes.resize(expr.args.size());
        for (std::size_t i = 0; i < expr.args.size(); ++i) {
            TypePtr expected = nullptr;
            if (i < fnType->params.size()) {
                expected = fnType->params[i];
            } else if (fnType->variadicElem) {
                expected = fnType->variadicElem;
            }
            if (!expected) continue;
            TypePtr actual = expr.args[i] && expr.args[i]->inferredType
                                 ? expr.args[i]->inferredType
                                 : Type::makeAny();
            if (!typeCtx_.isAssignableTo(expected, actual)) {
                diagnostics_.reportSemantic(expr.args[i]->location,
                    "Argument " + std::to_string(i + 1) + " of '" + label +
                    "' expects type '" + expected->toString() +
                    "', got '" + actual->toString() + "'.");
            } else if (typeCtx_.needsRuntimeCheck(expected, actual)) {
                expr.argCheckTypes[i] = expected;
            }
        }
        expr.inferredType = fnType->returnType ? fnType->returnType : Type::makeAny();
    };

    TypePtr calleeType = expr.callee && expr.callee->inferredType ? expr.callee->inferredType : Type::makeAny();
    if (calleeType->isOptional()) {
        diagnostics_.reportSemantic(expr.location,
            "Cannot call optional value of type '" + calleeType->toString() + "' directly; use '?.()' or narrow.");
        expr.inferredType = Type::makeAny();
        return;
    }
    if (calleeType->isUnknown()) {
        diagnostics_.reportSemantic(expr.location,
            "Cannot call value of type 'unknown' without narrowing or cast.");
        expr.inferredType = Type::makeAny();
        return;
    }

    if (auto* ident = dynamic_cast<IdentifierExpr*>(expr.callee.get())) {
        const Symbol* sym = lookupNearest(ident->name);
        if (sym && (sym->kind == SymbolKind::Function || sym->kind == SymbolKind::Builtin)) {
            if (sym->type && sym->type->kind == TypeKind::Function) {
                checkFnType(ident->name, sym->type);
                return;
            }
            checkArity(ident->name, sym->minArity, sym->maxArity);
            expr.inferredType = Type::makeAny();
            return;
        }
    } else if (auto* idx = dynamic_cast<IndexExpr*>(expr.callee.get())) {
        if (idx->isModuleMember) {
            auto* modIdent = dynamic_cast<IdentifierExpr*>(idx->target.get());
            auto* memLit = dynamic_cast<LiteralExpr*>(idx->index.get());
            if (modIdent && memLit && memLit->kind == LiteralKind::String) {
                const Symbol* modSym = lookupNearest(modIdent->name);
                if (modSym && modSym->kind == SymbolKind::Module) {
                    if (const ModuleInterface* iface = lookupModuleInterface(modSym->moduleId)) {
                        auto it = iface->exports.find(memLit->stringValue);
                        if (it != iface->exports.end()) {
                            const auto& exp = it->second;
                            if (exp.kind == SymbolKind::Function || exp.kind == SymbolKind::Builtin) {
                                if (exp.type && exp.type->kind == TypeKind::Function) {
                                    checkFnType(modIdent->name + "." + memLit->stringValue, exp.type);
                                    return;
                                }
                                checkArity(modIdent->name + "." + memLit->stringValue,
                                           exp.minArity, exp.maxArity);
                                expr.inferredType = Type::makeAny();
                                return;
                            } else {
                                diagnostics_.reportSemantic(expr.location,
                                    "Module member '" + modIdent->name + "." + memLit->stringValue +
                                    "' is not callable.");
                            }
                        }
                    }
                }
            }
        }
    }

    if (calleeType->kind == TypeKind::Function) {
        checkFnType("<fn>", calleeType);
        return;
    }
    expr.inferredType = Type::makeAny();
}

void SemanticAnalyzer::visit(ArrayExpr& expr) {
    if (!enterDepth(expr.location)) return;
    TypePtr elemType = nullptr;
    for (auto& elem : expr.elements) {
        if (depthExceeded_) break;
        if (elem) {
            elem->accept(*this);
            TypePtr et = elem->inferredType ? elem->inferredType : Type::makeAny();
            elemType = elemType ? typeCtx_.commonType(elemType, et) : et;
        }
    }
    leaveDepth();
    expr.inferredType = Type::makeArray(elemType ? elemType : Type::makeAny());
}

void SemanticAnalyzer::visit(TupleExpr& expr) {
    if (!enterDepth(expr.location)) return;
    std::vector<TypePtr> elems;
    elems.reserve(expr.elements.size());
    for (auto& elem : expr.elements) {
        if (depthExceeded_) break;
        if (elem) {
            elem->accept(*this);
            elems.push_back(elem->inferredType ? elem->inferredType : Type::makeAny());
        } else {
            elems.push_back(Type::makeAny());
        }
    }
    leaveDepth();
    expr.inferredType = Type::makeTuple(std::move(elems));
}

void SemanticAnalyzer::visit(DictExpr& expr) {
    if (!enterDepth(expr.location)) return;
    TypePtr keyType = nullptr;
    TypePtr valType = nullptr;
    for (auto& entry : expr.entries) {
        if (depthExceeded_) break;
        if (entry.key) {
            entry.key->accept(*this);
            TypePtr kt = entry.key->inferredType ? entry.key->inferredType : Type::makeAny();
            keyType = keyType ? typeCtx_.commonType(keyType, kt) : kt;
        }
        if (!depthExceeded_ && entry.value) {
            entry.value->accept(*this);
            TypePtr vt = entry.value->inferredType ? entry.value->inferredType : Type::makeAny();
            valType = valType ? typeCtx_.commonType(valType, vt) : vt;
        }
    }
    leaveDepth();
    expr.inferredType = Type::makeDict(keyType ? keyType : Type::makeAny(),
                                       valType ? valType : Type::makeAny());
}

void SemanticAnalyzer::visit(StructInitExpr& expr) {
    if (!enterDepth(expr.location)) return;
    const StructTypeInfo* sInfo = nullptr;
    if (!expr.moduleQualifier.empty()) {
        const Symbol* modSym = lookupNearest(expr.moduleQualifier);
        if (!modSym || modSym->kind != SymbolKind::Module) {
            diagnostics_.reportSemantic(expr.location, "Unknown module '" + expr.moduleQualifier + "'.");
            leaveDepth();
            expr.inferredType = Type::makeAny();
            return;
        }
        const ModuleInterface* iface = lookupModuleInterface(modSym->moduleId);
        if (!iface) {
            leaveDepth();
            expr.inferredType = Type::makeAny();
            return;
        }
        auto it = iface->exports.find(expr.typeName);
        if (it == iface->exports.end() || it->second.kind != SymbolKind::StructType) {
            diagnostics_.reportSemantic(expr.location,
                "Module '" + iface->displayName + "' does not export struct '" + expr.typeName + "'.");
            leaveDepth();
            expr.inferredType = Type::makeAny();
            return;
        }
        sInfo = typeCtx_.findStruct(it->second.nominalTypeId);
    } else {
        const Symbol* sym = lookupTypeSymbol(expr.typeName);
        if (!sym || sym->kind != SymbolKind::StructType) {
            diagnostics_.reportSemantic(expr.location, "Unknown struct type '" + expr.typeName + "'.");
            leaveDepth();
            expr.inferredType = Type::makeAny();
            return;
        }
        sInfo = typeCtx_.findStruct(sym->nominalTypeId);
    }

    if (!sInfo) {
        leaveDepth();
        expr.inferredType = Type::makeAny();
        return;
    }

    expr.structTypeId = sInfo->id;
    std::vector<bool> provided(sInfo->fieldNames.size(), false);
    expr.initFieldIndices.reserve(expr.fields.size());
    expr.fieldCheckTypes.resize(expr.fields.size());

    for (std::size_t i = 0; i < expr.fields.size(); ++i) {
        auto& f = expr.fields[i];
        if (f.value) f.value->accept(*this);
        auto it = sInfo->fieldIndex.find(f.name);
        if (it == sInfo->fieldIndex.end()) {
            diagnostics_.reportSemantic(f.location,
                "Struct '" + sInfo->name + "' has no field '" + f.name + "'.");
            expr.initFieldIndices.push_back(0);
            continue;
        }
        std::size_t fieldIdx = it->second;
        if (provided[fieldIdx]) {
            diagnostics_.reportSemantic(f.location,
                "Duplicate initializer for field '" + f.name + "' in struct '" + sInfo->name + "'.");
        }
        provided[fieldIdx] = true;
        expr.initFieldIndices.push_back(fieldIdx);

        TypePtr expected = sInfo->fieldTypes[fieldIdx];
        TypePtr actual = f.value && f.value->inferredType ? f.value->inferredType : Type::makeAny();
        if (expected && !typeCtx_.isAssignableTo(expected, actual)) {
            diagnostics_.reportSemantic(f.location,
                "Field '" + sInfo->name + "." + f.name + "' expects type '" +
                expected->toString() + "', got '" + actual->toString() + "'.");
        } else if (expected && typeCtx_.needsRuntimeCheck(expected, actual)) {
            expr.fieldCheckTypes[i] = expected;
        }
    }

    for (std::size_t i = 0; i < sInfo->fieldNames.size(); ++i) {
        if (!provided[i] && !sInfo->fieldHasDefault[i]) {
            diagnostics_.reportSemantic(expr.location,
                "Missing required field '" + sInfo->fieldNames[i] +
                "' in initializer for struct '" + sInfo->name + "'.");
        }
    }

    leaveDepth();
    expr.inferredType = Type::makeStruct(sInfo->id, sInfo->name);
}

void SemanticAnalyzer::visit(FnExpr& expr) {
    if (!enterDepth(expr.location)) return;
    expr.functionIndex = nextFunctionIndex_++;

    std::vector<TypePtr> paramTypes;
    TypePtr varElem;
    for (auto& p : expr.paramDecls) {
        if (p.defaultValue) p.defaultValue->accept(*this);
        TypePtr pt = p.typeAnnot ? resolveTypeAnnotation(p.typeAnnot.get()) : Type::makeAny();
        p.resolvedType = pt;
        if (p.defaultValue && p.defaultValue->inferredType &&
            !typeCtx_.isAssignableTo(pt, p.defaultValue->inferredType)) {
            diagnostics_.reportSemantic(p.location,
                "Default value of type '" + p.defaultValue->inferredType->toString() +
                "' is incompatible with parameter '" + p.name + "' of type '" + pt->toString() + "'.");
        }
        if (p.isVariadic) varElem = pt;
        else paramTypes.push_back(pt);
    }

    bool isGen = !expr.isAsync && blockContainsYield(expr.body.get());
    expr.isGenerator = isGen;

    TypePtr declaredRet = expr.returnTypeAnnot ? resolveTypeAnnotation(expr.returnTypeAnnot.get()) : nullptr;
    TypePtr expectedRet = declaredRet;
    if (expr.isAsync && expectedRet && expectedRet->kind == TypeKind::Task && !expectedRet->params.empty()) {
        expectedRet = expectedRet->params[0];
    }

    FunctionContext fnCtx;
    fnCtx.functionIndex = expr.functionIndex;
    fnCtx.isAsync = expr.isAsync;
    fnCtx.isGenerator = isGen;
    fnCtx.expectedReturnType = expectedRet;
    fnCtx.scopes.emplace_back();
    fnCtx.narrowedScopes.emplace_back();
    fnContexts_.push_back(std::move(fnCtx));

    std::unordered_set<std::string> seenParams;
    for (std::size_t i = 0; i < expr.paramDecls.size(); ++i) {
        const auto& p = expr.paramDecls[i];
        if (!seenParams.insert(p.name).second) {
            diagnostics_.reportSemantic(p.location,
                "Duplicate parameter name '" + p.name + "' in anonymous function.");
            allocateTempLocalSlot();
        } else {
            TypePtr localT = p.isVariadic ? Type::makeArray(p.resolvedType) : p.resolvedType;
            auto b = declareVariable(p.name, false, p.location, Visibility::Default, localT, p.typeAnnot != nullptr);
            if (p.isVariadic) expr.variadicLocalSlot = b.slot;
        }
    }

    if (expr.body) {
        expr.body->startLocalSlot = fnContexts_.back().currentLocalSlot;
        for (auto& inner : expr.body->statements) {
            if (depthExceeded_) break;
            if (inner) inner->accept(*this);
        }
    }

    TypePtr finalRet = declaredRet ? declaredRet
                                   : (fnContexts_.back().sawReturn && fnContexts_.back().inferredReturnType
                                          ? fnContexts_.back().inferredReturnType
                                          : Type::makeAny());
    if (expr.isAsync && finalRet->kind != TypeKind::Task) {
        finalRet = Type::makeTask(finalRet);
    } else if (isGen && finalRet->kind != TypeKind::Generator) {
        finalRet = Type::makeGenerator(finalRet);
    }

    expr.resolvedReturnType = finalRet;
    expr.resolvedFnType = Type::makeFunction(paramTypes, finalRet, expr.minArity, varElem);
    expr.inferredType = expr.resolvedFnType;

    expr.localCount = fnContexts_.back().maxLocalSlots;
    expr.localNames = std::move(fnContexts_.back().localNames);
    expr.upvalues = std::move(fnContexts_.back().upvalues);
    fnContexts_.pop_back();
    leaveDepth();
}

void SemanticAnalyzer::visit(IndexExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.target) expr.target->accept(*this);
    if (!depthExceeded_ && expr.index) expr.index->accept(*this);
    leaveDepth();
    if (depthExceeded_) return;

    // 1. Enum variant access: Status.Active
    if (auto* idTarget = dynamic_cast<IdentifierExpr*>(expr.target.get());
        idTarget && idTarget->isEnumType && expr.isDotAccess) {
        const EnumTypeInfo* eInfo = typeCtx_.findEnum(idTarget->enumTypeId);
        if (!eInfo) {
            expr.inferredType = Type::makeAny();
            return;
        }
        auto it = eInfo->variantIndex.find(expr.memberName);
        if (it == eInfo->variantIndex.end()) {
            diagnostics_.reportSemantic(expr.location,
                "Enum '" + eInfo->name + "' has no variant '" + expr.memberName + "'.");
            expr.inferredType = Type::makeEnum(eInfo->id, eInfo->name);
            return;
        }
        expr.isEnumVariant = true;
        expr.enumTypeId = eInfo->id;
        expr.enumVariantIndex = it->second;
        expr.inferredType = Type::makeEnum(eInfo->id, eInfo->name);
        return;
    }

    // 2. Module member access
    auto* modIdent = dynamic_cast<IdentifierExpr*>(expr.target.get());
    auto* memLit = dynamic_cast<LiteralExpr*>(expr.index.get());
    if (modIdent && memLit && memLit->kind == LiteralKind::String) {
        const Symbol* modSym = lookupNearest(modIdent->name);
        if (modSym && modSym->kind == SymbolKind::Module) {
            const ModuleInterface* iface = lookupModuleInterface(modSym->moduleId);
            if (!iface) {
                diagnostics_.reportSemantic(expr.location,
                    "Internal error: missing module interface for '" + modIdent->name + "'.");
                return;
            }
            const std::string& memberName = memLit->stringValue;
            auto it = iface->exports.find(memberName);
            if (it == iface->exports.end()) {
                if (iface->privateNames.count(memberName) > 0) {
                    diagnostics_.reportSemantic(expr.location,
                        "Cannot access private symbol '" + memberName +
                        "' of module '" + iface->displayName + "'.");
                } else {
                    diagnostics_.reportSemantic(expr.location,
                        "Module '" + iface->displayName + "' does not export '" + memberName + "'.");
                }
                return;
            }

            const ExportedSymbolInfo& exp = it->second;
            if (exp.kind == SymbolKind::EnumType) {
                expr.inferredType = Type::makeEnum(exp.nominalTypeId, exp.name);
                return;
            }
            expr.isModuleMember = true;
            if (exp.isStdConstant) {
                expr.isStdConstant = true;
                expr.stdModuleName = iface->moduleId;
                expr.stdMemberName = memberName;
            } else if (exp.isBuiltin) {
                expr.moduleMemberBinding = ResolvedBinding{
                    true, false, true, true, false, exp.builtinIndex
                };
            } else {
                expr.moduleMemberBinding = ResolvedBinding{
                    true, true, exp.isConst, false, false, exp.globalSlot
                };
            }
            expr.inferredType = exp.type ? exp.type : Type::makeAny();
            return;
        }
    }

    // 3. Gradual type checks for optional / unknown / struct / interface / tuple / array / dict
    TypePtr tt = expr.target && expr.target->inferredType ? expr.target->inferredType : Type::makeAny();
    if (tt->isOptional()) {
        diagnostics_.reportSemantic(expr.location,
            "Cannot access member/index on optional type '" + tt->toString() +
            "'; use '?.', '?" "?', or check '!= null' first.");
        expr.inferredType = Type::makeAny();
        return;
    }
    if (tt->isUnknown()) {
        diagnostics_.reportSemantic(expr.location,
            "Cannot access member/index on value of type 'unknown' without narrowing or cast.");
        expr.inferredType = Type::makeAny();
        return;
    }

    if (tt->kind == TypeKind::Enum && expr.isDotAccess) {
        const EnumTypeInfo* eInfo = typeCtx_.findEnum(tt->typeId);
        if (eInfo) {
            auto it = eInfo->variantIndex.find(expr.memberName);
            if (it == eInfo->variantIndex.end()) {
                diagnostics_.reportSemantic(expr.location,
                    "Enum '" + eInfo->name + "' has no variant '" + expr.memberName + "'.");
            } else {
                expr.isEnumVariant = true;
                expr.enumTypeId = eInfo->id;
                expr.enumVariantIndex = it->second;
            }
            expr.inferredType = tt;
            return;
        }
    }

    if (expr.isDotAccess && tt->kind == TypeKind::Struct) {
        const StructTypeInfo* sInfo = typeCtx_.findStruct(tt->typeId);
        if (sInfo) {
            auto fit = sInfo->fieldIndex.find(expr.memberName);
            if (fit != sInfo->fieldIndex.end()) {
                expr.isStructField = true;
                expr.inferredType = sInfo->fieldTypes[fit->second];
                return;
            }
            auto mit = sInfo->methods.find(expr.memberName);
            if (mit != sInfo->methods.end()) {
                expr.isStructMethod = true;
                expr.inferredType = mit->second.type;
                return;
            }
            diagnostics_.reportSemantic(expr.location,
                "Struct '" + sInfo->name + "' has no field or method '" + expr.memberName + "'.");
        }
        expr.inferredType = Type::makeAny();
        return;
    }

    if (expr.isDotAccess && tt->kind == TypeKind::Interface) {
        const InterfaceTypeInfo* iInfo = typeCtx_.findInterface(tt->typeId);
        if (iInfo) {
            for (const auto& m : iInfo->methods) {
                if (m.name == expr.memberName) {
                    expr.isStructMethod = true;
                    expr.inferredType = m.type;
                    return;
                }
            }
            diagnostics_.reportSemantic(expr.location,
                "Interface '" + iInfo->name + "' has no method '" + expr.memberName + "'.");
        }
        expr.inferredType = Type::makeAny();
        return;
    }

    if (tt->kind == TypeKind::Tuple) {
        if (expr.isTupleIndex) {
            if (expr.tupleIndex >= tt->params.size()) {
                diagnostics_.reportSemantic(expr.location,
                    "Tuple index " + std::to_string(expr.tupleIndex) + " out of range.");
                expr.inferredType = Type::makeAny();
            } else {
                expr.inferredType = tt->params[expr.tupleIndex];
            }
            return;
        }
        if (auto* idxLit = dynamic_cast<LiteralExpr*>(expr.index.get()); idxLit && idxLit->kind == LiteralKind::Int) {
            if (idxLit->intValue >= 0 && static_cast<std::size_t>(idxLit->intValue) < tt->params.size()) {
                expr.inferredType = tt->params[static_cast<std::size_t>(idxLit->intValue)];
                return;
            }
        }
        expr.inferredType = Type::makeAny();
        return;
    }

    if (!expr.isDotAccess && tt->kind == TypeKind::Array && !tt->params.empty()) {
        expr.inferredType = tt->params[0];
        return;
    }
    if (!expr.isDotAccess && tt->kind == TypeKind::Dict && tt->params.size() >= 2) {
        expr.inferredType = tt->params[1];
        return;
    }
    if (!expr.isDotAccess && tt->kind == TypeKind::String) {
        expr.inferredType = Type::makeString();
        return;
    }
    expr.inferredType = Type::makeAny();
}

void SemanticAnalyzer::visit(GroupingExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.expression) {
        expr.expression->accept(*this);
        expr.inferredType = expr.expression->inferredType;
    }
    leaveDepth();
}

void SemanticAnalyzer::visit(OptionalChainExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.target) expr.target->accept(*this);
    if (expr.index) expr.index->accept(*this);
    for (auto& a : expr.args) {
        if (a) a->accept(*this);
    }
    leaveDepth();

    TypePtr tt = expr.target && expr.target->inferredType ? expr.target->inferredType : Type::makeAny();
    TypePtr inner = tt->isOptional() ? tt->unwrapOptional() : tt;
    TypePtr res = Type::makeAny();
    if (!expr.isIndex && !expr.isCall && inner && inner->kind == TypeKind::Struct) {
        const StructTypeInfo* sInfo = typeCtx_.findStruct(inner->typeId);
        if (sInfo) {
            auto fit = sInfo->fieldIndex.find(expr.memberName);
            if (fit != sInfo->fieldIndex.end()) res = sInfo->fieldTypes[fit->second];
            else {
                auto mit = sInfo->methods.find(expr.memberName);
                if (mit != sInfo->methods.end()) res = mit->second.type;
            }
        }
    } else if (expr.isIndex && inner && inner->kind == TypeKind::Array && !inner->params.empty()) {
        res = inner->params[0];
    } else if (expr.isCall && inner && inner->kind == TypeKind::Function && inner->returnType) {
        res = inner->returnType;
    }
    expr.inferredType = Type::makeOptional(res);
}

void SemanticAnalyzer::visit(NullCoalesceExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.left) expr.left->accept(*this);
    if (expr.right) expr.right->accept(*this);
    leaveDepth();

    TypePtr lt = expr.left && expr.left->inferredType ? expr.left->inferredType : Type::makeAny();
    TypePtr rt = expr.right && expr.right->inferredType ? expr.right->inferredType : Type::makeAny();
    TypePtr base = lt->isOptional() ? lt->unwrapOptional() : lt;
    if (lt->kind == TypeKind::Null) {
        expr.inferredType = rt;
    } else {
        expr.inferredType = typeCtx_.commonType(base, rt);
    }
}

void SemanticAnalyzer::visit(RangeExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.start) expr.start->accept(*this);
    if (expr.end) expr.end->accept(*this);
    leaveDepth();
    expr.inferredType = Type::makeRange();
}

void SemanticAnalyzer::visit(YieldExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (fnContexts_.size() <= 1) {
        diagnostics_.reportSemantic(expr.location, "Cannot use 'yield' outside of a generator function.");
    } else if (fnContexts_.back().isAsync) {
        diagnostics_.reportSemantic(expr.location, "Cannot use 'yield' inside an 'async' function.");
    } else {
        fnContexts_.back().isGenerator = true;
    }
    if (expr.value) expr.value->accept(*this);
    leaveDepth();
    expr.inferredType = expr.value && expr.value->inferredType ? expr.value->inferredType : Type::makeNull();
}

void SemanticAnalyzer::visit(AwaitExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (fnContexts_.size() > 1 && !fnContexts_.back().isAsync) {
        diagnostics_.reportSemantic(expr.location,
            "Cannot use 'await' inside a non-async function.");
    }
    if (expr.value) expr.value->accept(*this);
    leaveDepth();
    TypePtr vt = expr.value && expr.value->inferredType ? expr.value->inferredType : Type::makeAny();
    if (vt->kind == TypeKind::Task && !vt->params.empty()) {
        expr.inferredType = vt->params[0];
    } else {
        expr.inferredType = vt;
    }
}

void SemanticAnalyzer::visit(TypeTestExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.target) expr.target->accept(*this);
    expr.testedType = resolveTypeAnnotation(expr.typeAnnot.get());
    leaveDepth();
    expr.inferredType = Type::makeBool();
}

void SemanticAnalyzer::visit(CastExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.target) expr.target->accept(*this);
    expr.targetType = resolveTypeAnnotation(expr.typeAnnot.get());
    leaveDepth();
    expr.inferredType = expr.targetType ? expr.targetType : Type::makeAny();
}

void SemanticAnalyzer::visit(MatchExpr& expr) {
    if (!enterDepth(expr.location)) return;
    if (expr.subject) expr.subject->accept(*this);
    TypePtr subjectType = expr.subject && expr.subject->inferredType ? expr.subject->inferredType : Type::makeAny();

    expr.hiddenSubjectSlot = allocateTempLocalSlot();

    bool sawCatchAll = false;
    std::unordered_set<std::size_t> coveredEnumVariants;
    TypePtr resultType = nullptr;

    for (auto& arm : expr.arms) {
        if (depthExceeded_) break;
        if (sawCatchAll) {
            diagnostics_.reportSemantic(arm.location,
                "Unreachable match arm after wildcard or binding pattern.");
        }

        pushBlockScope();
        arm.startLocalSlot = fnContexts_.back().currentLocalSlot;
        std::size_t savedSlot = arm.startLocalSlot;

        if (arm.pattern) {
            bindPatternVariables(*arm.pattern, subjectType, true, true);
            if (!arm.guard && isPatternIrrefutable(*arm.pattern)) {
                sawCatchAll = true;
            }
            if (subjectType->kind == TypeKind::Enum && !arm.guard) {
                if (arm.pattern->kind == PatternKind::EnumVariant &&
                    arm.pattern->nominalTypeId == subjectType->typeId) {
                    if (coveredEnumVariants.count(arm.pattern->variantIndex) > 0) {
                        diagnostics_.reportSemantic(arm.location,
                            "Duplicate enum variant pattern '" + arm.pattern->toString() + "'.");
                    }
                }
                collectEnumVariantsInPattern(arm.pattern.get(), coveredEnumVariants);
            }
        }

        if (arm.guard) arm.guard->accept(*this);

        TypePtr armType = Type::makeNull();
        if (arm.bodyExpr) {
            arm.bodyExpr->accept(*this);
            armType = arm.bodyExpr->inferredType ? arm.bodyExpr->inferredType : Type::makeAny();
        } else if (arm.bodyBlock) {
            arm.bodyBlock->startLocalSlot = fnContexts_.back().currentLocalSlot;
            for (auto& st : arm.bodyBlock->statements) {
                if (depthExceeded_) break;
                if (st) st->accept(*this);
            }
            armType = Type::makeAny();
        }

        resultType = resultType ? typeCtx_.commonType(resultType, armType) : armType;
        fnContexts_.back().currentLocalSlot = savedSlot;
        popBlockScope();
    }

    // Exhaustiveness check for statically known enum subjects
    if (subjectType->kind == TypeKind::Enum && !sawCatchAll) {
        if (const EnumTypeInfo* eInfo = typeCtx_.findEnum(subjectType->typeId)) {
            std::vector<std::string> missing;
            for (std::size_t i = 0; i < eInfo->variantNames.size(); ++i) {
                if (coveredEnumVariants.count(i) == 0) {
                    missing.push_back(eInfo->name + "." + eInfo->variantNames[i]);
                }
            }
            if (!missing.empty()) {
                std::string msg = "Non-exhaustive match on enum '" + eInfo->name + "'; missing: ";
                for (std::size_t i = 0; i < missing.size(); ++i) {
                    if (i > 0) msg += ", ";
                    msg += missing[i];
                }
                msg += ".";
                diagnostics_.reportSemantic(expr.location, msg);
            }
        }
    }

    leaveDepth();
    expr.inferredType = resultType ? resultType : Type::makeAny();
}

void SemanticAnalyzer::visit(ExprStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    if (stmt.expression) stmt.expression->accept(*this);
    leaveDepth();
}

void SemanticAnalyzer::visit(VarDeclStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    if (stmt.visibility != Visibility::Default && !isGlobalScope()) {
        diagnostics_.reportSemantic(stmt.location,
            "Visibility modifiers ('export'/'private') are only allowed at module top level.");
    }
    if (stmt.typeAnnot) {
        stmt.declaredType = resolveTypeAnnotation(stmt.typeAnnot.get());
    }
    if (stmt.initializer) {
        stmt.initializer->accept(*this);
    }
    leaveDepth();
    if (depthExceeded_) return;

    TypePtr initType = stmt.initializer && stmt.initializer->inferredType
                           ? stmt.initializer->inferredType
                           : Type::makeNull();
    TypePtr finalType = stmt.declaredType ? stmt.declaredType : initType;
    bool hasExplicit = (stmt.declaredType != nullptr);

    if (hasExplicit) {
        if (stmt.initializer) {
            if (!typeCtx_.isAssignableTo(stmt.declaredType, initType)) {
                diagnostics_.reportSemantic(stmt.location,
                    "Cannot initialize variable '" + stmt.name + "' of type '" +
                    stmt.declaredType->toString() + "' with value of type '" +
                    initType->toString() + "'.");
            } else if (typeCtx_.needsRuntimeCheck(stmt.declaredType, initType)) {
                stmt.checkType = stmt.declaredType;
            }
        } else if (!stmt.declaredType->isOptional() &&
                   !stmt.declaredType->isAny() &&
                   !stmt.declaredType->isUnknown() &&
                   stmt.declaredType->kind != TypeKind::Null) {
            diagnostics_.reportSemantic(stmt.location,
                "Variable '" + stmt.name + "' of non-optional type '" +
                stmt.declaredType->toString() + "' must be initialized.");
        }
    }

    stmt.binding = declareVariable(stmt.name, stmt.isConst, stmt.location, stmt.visibility, finalType, hasExplicit);
    bool isExported = isGlobalScope() &&
                      ((stmt.visibility == Visibility::Export) ||
                       (exportListNames_.count(stmt.name) > 0 && stmt.visibility != Visibility::Private));
    if (isExported) {
        stmt.isExported = true;
        if (hasModuleNamespaceSlot_) {
            stmt.hasExportNamespaceSlot = true;
            stmt.exportNamespaceSlot = moduleNamespaceSlot_;
        }
    }
}

void SemanticAnalyzer::visit(DestructureVarStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    if (stmt.initializer) stmt.initializer->accept(*this);
    TypePtr initType = stmt.initializer && stmt.initializer->inferredType
                           ? stmt.initializer->inferredType
                           : Type::makeAny();
    if (stmt.typeAnnot) {
        TypePtr annotType = resolveTypeAnnotation(stmt.typeAnnot.get());
        if (!typeCtx_.isAssignableTo(annotType, initType)) {
            diagnostics_.reportSemantic(stmt.location,
                "Destructuring initializer of type '" + initType->toString() +
                "' is incompatible with annotation '" + annotType->toString() + "'.");
        }
        initType = annotType;
    }
    stmt.hiddenTempSlot = allocateTempLocalSlot();
    if (stmt.pattern) {
        bindPatternVariables(*stmt.pattern, initType, stmt.isConst, false);
    }
    leaveDepth();
}

void SemanticAnalyzer::visit(BlockStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    pushBlockScope();
    std::size_t savedLocalSlot = fnContexts_.back().currentLocalSlot;
    stmt.startLocalSlot = savedLocalSlot;
    for (auto& inner : stmt.statements) {
        if (depthExceeded_) break;
        if (inner) inner->accept(*this);
    }
    fnContexts_.back().currentLocalSlot = savedLocalSlot;
    popBlockScope();
    leaveDepth();
}

void SemanticAnalyzer::visit(IfStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    if (stmt.condition) stmt.condition->accept(*this);
    std::vector<std::pair<std::string, TypePtr>> thenNarrow, elseNarrow;
    extractConditionNarrowings(stmt.condition.get(), thenNarrow, elseNarrow);

    if (!depthExceeded_ && stmt.thenBranch) {
        pushBlockScope();
        for (const auto& [name, ty] : thenNarrow) registerNarrowing(name, ty);
        std::size_t savedLocalSlot = fnContexts_.back().currentLocalSlot;
        stmt.thenBranch->startLocalSlot = savedLocalSlot;
        for (auto& inner : stmt.thenBranch->statements) {
            if (depthExceeded_) break;
            if (inner) inner->accept(*this);
        }
        fnContexts_.back().currentLocalSlot = savedLocalSlot;
        popBlockScope();
    }
    if (!depthExceeded_ && stmt.elseBranch) {
        pushBlockScope();
        for (const auto& [name, ty] : elseNarrow) registerNarrowing(name, ty);
        stmt.elseBranch->accept(*this);
        popBlockScope();
    }
    leaveDepth();
}

void SemanticAnalyzer::visit(WhileStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    if (stmt.condition) stmt.condition->accept(*this);
    ++fnContexts_.back().loopDepth;
    if (!depthExceeded_ && stmt.body) stmt.body->accept(*this);
    --fnContexts_.back().loopDepth;
    leaveDepth();
}

void SemanticAnalyzer::visit(ForStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    pushBlockScope();
    std::size_t savedLocalSlot = fnContexts_.back().currentLocalSlot;
    stmt.startLocalSlot = savedLocalSlot;

    if (stmt.initializer) stmt.initializer->accept(*this);
    if (!depthExceeded_ && stmt.condition) stmt.condition->accept(*this);
    if (!depthExceeded_ && stmt.increment) stmt.increment->accept(*this);

    ++fnContexts_.back().loopDepth;
    if (!depthExceeded_ && stmt.body) stmt.body->accept(*this);
    --fnContexts_.back().loopDepth;

    fnContexts_.back().currentLocalSlot = savedLocalSlot;
    popBlockScope();
    leaveDepth();
}

void SemanticAnalyzer::visit(ForInStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    if (stmt.iterable) stmt.iterable->accept(*this);
    if (depthExceeded_) {
        leaveDepth();
        return;
    }

    TypePtr iterType = stmt.iterable && stmt.iterable->inferredType ? stmt.iterable->inferredType : Type::makeAny();
    TypePtr elemType = Type::makeAny();
    if (iterType->kind == TypeKind::Array && !iterType->params.empty()) elemType = iterType->params[0];
    else if (iterType->kind == TypeKind::Range) elemType = Type::makeInt();
    else if (iterType->kind == TypeKind::Generator && !iterType->params.empty()) elemType = iterType->params[0];
    else if (iterType->kind == TypeKind::String) elemType = Type::makeString();
    else if (iterType->kind == TypeKind::Dict && !iterType->params.empty()) elemType = iterType->params[0];

    pushBlockScope();
    std::size_t savedLocalSlot = fnContexts_.back().currentLocalSlot;
    stmt.startLocalSlot = savedLocalSlot;

    stmt.hiddenIterSlot = allocateTempLocalSlot();
    stmt.hiddenIndexSlot = allocateTempLocalSlot();
    stmt.varBinding = declareVariable(stmt.varName, false, stmt.location, Visibility::Default, elemType, false);

    ++fnContexts_.back().loopDepth;
    if (!depthExceeded_ && stmt.body) stmt.body->accept(*this);
    --fnContexts_.back().loopDepth;

    fnContexts_.back().currentLocalSlot = savedLocalSlot;
    popBlockScope();
    leaveDepth();
}

void SemanticAnalyzer::visit(FnDeclStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    if (!stmt.isMethod && stmt.visibility != Visibility::Default && !isGlobalScope()) {
        diagnostics_.reportSemantic(stmt.location,
            "Visibility modifiers ('export'/'private') are only allowed at module top level.");
    }

    for (auto& p : stmt.paramDecls) {
        if (p.defaultValue) p.defaultValue->accept(*this);
        if (!p.resolvedType) {
            p.resolvedType = p.typeAnnot ? resolveTypeAnnotation(p.typeAnnot.get()) : Type::makeAny();
        }
        if (p.defaultValue && p.defaultValue->inferredType &&
            !typeCtx_.isAssignableTo(p.resolvedType, p.defaultValue->inferredType)) {
            diagnostics_.reportSemantic(p.location,
                "Default value of type '" + p.defaultValue->inferredType->toString() +
                "' is incompatible with parameter '" + p.name + "' of type '" + p.resolvedType->toString() + "'.");
        }
    }

    if (!stmt.isMethod && !stmt.declarationFailed && (!isGlobalScope() || !stmt.binding.resolved)) {
        if (lookupCurrentScope(stmt.name) != nullptr) {
            if (!stmt.binding.resolved) {
                diagnostics_.reportSemantic(stmt.location,
                    "Redeclaration of symbol '" + stmt.name + "' in the same scope.");
                stmt.declarationFailed = true;
            }
        } else {
            std::vector<TypePtr> paramTypes;
            TypePtr varElem;
            for (const auto& p : stmt.paramDecls) {
                if (p.isVariadic) varElem = p.resolvedType;
                else paramTypes.push_back(p.resolvedType);
            }
            bool isGen = !stmt.isAsync && blockContainsYield(stmt.body.get());
            stmt.isGenerator = isGen;
            TypePtr ret = stmt.returnTypeAnnot ? resolveTypeAnnotation(stmt.returnTypeAnnot.get()) : Type::makeAny();
            if (stmt.isAsync && ret->kind != TypeKind::Task) ret = Type::makeTask(ret);
            else if (isGen && ret->kind != TypeKind::Generator) ret = Type::makeGenerator(ret);
            stmt.resolvedReturnType = ret;
            stmt.resolvedFnType = Type::makeFunction(paramTypes, ret, stmt.minArity, varElem);

            bool isGlobal = isGlobalScope();
            bool isExported = isGlobal &&
                              ((stmt.visibility == Visibility::Export) ||
                               (exportListNames_.count(stmt.name) > 0 && stmt.visibility != Visibility::Private));
            bool isPrivate = isGlobal && (stmt.visibility == Visibility::Private);
            std::size_t slot = isGlobal ? nextGlobalSlot_++ : allocateTempLocalSlot();
            Symbol sym;
            sym.name = stmt.name;
            sym.kind = SymbolKind::Function;
            sym.isGlobal = isGlobal;
            sym.isExported = isExported;
            sym.isPrivate = isPrivate;
            sym.isVariadic = stmt.isVariadic;
            sym.slot = slot;
            sym.minArity = stmt.minArity;
            sym.maxArity = stmt.isVariadic ? StdLib::kVariadic : stmt.params.size();
            sym.functionIndex = nextFunctionIndex_++;
            sym.type = stmt.resolvedFnType;
            sym.hasExplicitType = (stmt.returnTypeAnnot != nullptr);
            sym.location = stmt.location;
            defineInCurrentScope(sym);
            if (isGlobal) globalNames_[slot] = stmt.name;
            else {
                auto& ln = fnContexts_.back().localNames;
                if (slot >= ln.size()) ln.resize(slot + 1);
                ln[slot] = stmt.name;
            }
            stmt.functionIndex = sym.functionIndex;
            stmt.isTopLevel = isGlobal;
            stmt.isExported = isExported;
            stmt.binding = ResolvedBinding{true, isGlobal, true, false, false, slot};
        }
    }

    TypePtr expectedRet = stmt.returnTypeAnnot ? resolveTypeAnnotation(stmt.returnTypeAnnot.get()) : nullptr;
    if (stmt.isAsync && expectedRet && expectedRet->kind == TypeKind::Task && !expectedRet->params.empty()) {
        expectedRet = expectedRet->params[0];
    }

    FunctionContext fnCtx;
    fnCtx.functionIndex = stmt.functionIndex;
    fnCtx.isAsync = stmt.isAsync;
    fnCtx.isGenerator = stmt.isGenerator;
    fnCtx.isMethod = stmt.isMethod;
    fnCtx.expectedReturnType = expectedRet;
    fnCtx.scopes.emplace_back();
    fnCtx.narrowedScopes.emplace_back();
    fnContexts_.push_back(std::move(fnCtx));

    std::unordered_set<std::string> seenParams;
    for (const auto& p : stmt.paramDecls) {
        if (!seenParams.insert(p.name).second) {
            diagnostics_.reportSemantic(p.location,
                "Duplicate parameter name '" + p.name + "' in function '" + stmt.name + "'.");
            allocateTempLocalSlot();
        } else {
            TypePtr localT = p.isVariadic ? Type::makeArray(p.resolvedType) : p.resolvedType;
            auto b = declareVariable(p.name, false, p.location, Visibility::Default, localT, p.typeAnnot != nullptr);
            if (p.isVariadic) stmt.variadicLocalSlot = b.slot;
        }
    }

    if (stmt.body) {
        stmt.body->startLocalSlot = fnContexts_.back().currentLocalSlot;
        for (auto& inner : stmt.body->statements) {
            if (depthExceeded_) break;
            if (inner) inner->accept(*this);
        }
    }

    stmt.localCount = fnContexts_.back().maxLocalSlots;
    stmt.localNames = std::move(fnContexts_.back().localNames);
    stmt.upvalues = std::move(fnContexts_.back().upvalues);
    fnContexts_.pop_back();
    leaveDepth();
}

void SemanticAnalyzer::visit(ReturnStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    if (fnContexts_.size() <= 1) {
        diagnostics_.reportSemantic(stmt.location, "Cannot use 'return' outside of a function.");
        leaveDepth();
        return;
    }
    if (stmt.value) stmt.value->accept(*this);
    TypePtr valType = stmt.value && stmt.value->inferredType ? stmt.value->inferredType : Type::makeNull();
    auto& ctx = fnContexts_.back();
    ctx.sawReturn = true;
    ctx.inferredReturnType = ctx.inferredReturnType
                                 ? typeCtx_.commonType(ctx.inferredReturnType, valType)
                                 : valType;
    if (ctx.expectedReturnType && !ctx.isGenerator) {
        if (!typeCtx_.isAssignableTo(ctx.expectedReturnType, valType)) {
            diagnostics_.reportSemantic(stmt.location,
                "Return value of type '" + valType->toString() +
                "' is incompatible with declared return type '" +
                ctx.expectedReturnType->toString() + "'.");
        } else if (typeCtx_.needsRuntimeCheck(ctx.expectedReturnType, valType)) {
            stmt.checkType = ctx.expectedReturnType;
        }
    }
    leaveDepth();
}

void SemanticAnalyzer::visit(BreakStmt& stmt) {
    if (fnContexts_.back().loopDepth == 0) {
        diagnostics_.reportSemantic(stmt.location, "Cannot use 'break' outside of a loop.");
    }
}

void SemanticAnalyzer::visit(ContinueStmt& stmt) {
    if (fnContexts_.back().loopDepth == 0) {
        diagnostics_.reportSemantic(stmt.location, "Cannot use 'continue' outside of a loop.");
    }
}

void SemanticAnalyzer::visit(TryStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    stmt.startLocalSlot = fnContexts_.back().currentLocalSlot;
    if (stmt.tryBlock) stmt.tryBlock->accept(*this);
    if (depthExceeded_) {
        leaveDepth();
        return;
    }
    pushBlockScope();
    std::size_t savedLocalSlot = fnContexts_.back().currentLocalSlot;
    if (!stmt.catchVar.empty()) {
        stmt.catchBinding = declareVariable(stmt.catchVar, false, stmt.location, Visibility::Default, Type::makeAny(), false);
    }
    if (stmt.catchBlock) {
        stmt.catchBlock->startLocalSlot = fnContexts_.back().currentLocalSlot;
        for (auto& inner : stmt.catchBlock->statements) {
            if (depthExceeded_) break;
            if (inner) inner->accept(*this);
        }
    }
    fnContexts_.back().currentLocalSlot = savedLocalSlot;
    popBlockScope();
    leaveDepth();
}

void SemanticAnalyzer::visit(ThrowStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    if (stmt.value) stmt.value->accept(*this);
    leaveDepth();
}

void SemanticAnalyzer::visit(ImportStmt& stmt) {
    if (!isGlobalScope()) {
        diagnostics_.reportSemantic(stmt.location,
            "Import statements are only allowed at module top level.");
        return;
    }

    std::string resolveErr;
    const ModuleInterface* iface = resolveImportInterface(stmt.modulePath, stmt.location, resolveErr);
    if (!iface) {
        diagnostics_.reportSemantic(stmt.location,
            resolveErr.empty() ? ("Cannot resolve module '" + stmt.modulePath + "'.") : resolveErr);
        return;
    }

    stmt.resolvedModuleId = iface->moduleId;

    if (stmt.isSelective) {
        for (auto& item : stmt.items) {
            const std::string localName = item.alias.empty() ? item.name : item.alias;
            auto it = iface->exports.find(item.name);
            if (it == iface->exports.end()) {
                if (iface->privateNames.count(item.name) > 0) {
                    diagnostics_.reportSemantic(item.location,
                        "Cannot import private symbol '" + item.name +
                        "' from module '" + iface->displayName + "'.");
                } else {
                    diagnostics_.reportSemantic(item.location,
                        "Module '" + iface->displayName + "' does not export '" + item.name + "'.");
                }
                continue;
            }

            if (const Symbol* existing = lookupCurrentScope(localName)) {
                if (existing->kind == SymbolKind::Builtin) {
                    diagnostics_.reportSemantic(item.location,
                        "Cannot shadow built-in '" + localName + "' with import.");
                } else {
                    diagnostics_.reportSemantic(item.location,
                        "Symbol '" + localName + "' is already declared in this scope.");
                }
                continue;
            }

            const ExportedSymbolInfo& exp = it->second;
            Symbol sym;
            sym.name = localName;
            sym.kind = exp.kind;
            sym.isGlobal = !exp.isBuiltin && !exp.isStdConstant &&
                           exp.kind != SymbolKind::StructType &&
                           exp.kind != SymbolKind::EnumType &&
                           exp.kind != SymbolKind::InterfaceType;
            sym.isImported = true;
            sym.isStdConstant = exp.isStdConstant;
            sym.isVariadic = exp.isVariadic;
            sym.stdModuleName = iface->moduleId;
            sym.stdMemberName = exp.name;
            sym.slot = exp.isBuiltin ? exp.builtinIndex : exp.globalSlot;
            sym.minArity = exp.minArity;
            sym.maxArity = exp.maxArity;
            sym.functionIndex = exp.functionIndex;
            sym.nominalTypeId = exp.nominalTypeId;
            sym.type = exp.type ? exp.type : Type::makeAny();
            sym.location = item.location;
            defineInCurrentScope(sym);

            item.isFunction = (exp.kind == SymbolKind::Function || exp.kind == SymbolKind::Builtin);
            item.isVariadic = exp.isVariadic;
            item.minArity = exp.minArity;
            item.maxArity = exp.maxArity;
            item.isConst = true;
            item.type = sym.type;
            if (sym.isGlobal || exp.isBuiltin) {
                item.binding = ResolvedBinding{
                    true,
                    !exp.isBuiltin && !exp.isStdConstant,
                    true,
                    exp.isBuiltin,
                    false,
                    exp.isBuiltin ? exp.builtinIndex : exp.globalSlot
                };
            }
        }
        return;
    }

    const std::string& alias = stmt.namespaceAlias;
    if (alias.empty()) {
        diagnostics_.reportSemantic(stmt.location, "Module import requires an alias.");
        return;
    }
    if (const Symbol* existing = lookupCurrentScope(alias)) {
        if (existing->kind == SymbolKind::Builtin) {
            diagnostics_.reportSemantic(stmt.location,
                "Cannot shadow built-in '" + alias + "' with module import.");
        } else {
            diagnostics_.reportSemantic(stmt.location,
                "Symbol '" + alias + "' is already declared in this scope.");
        }
        return;
    }

    Symbol sym;
    sym.name = alias;
    sym.kind = SymbolKind::Module;
    sym.isGlobal = true;
    sym.isImported = true;
    sym.moduleId = iface->moduleId;
    sym.slot = iface->namespaceGlobalSlot;
    sym.location = stmt.location;
    defineInCurrentScope(sym);

    stmt.namespaceBinding = ResolvedBinding{
        true, true, true, false, false, iface->namespaceGlobalSlot
    };
}

void SemanticAnalyzer::visit(ExportListStmt& stmt) {
    if (!isGlobalScope()) {
        diagnostics_.reportSemantic(stmt.location,
            "Export statements are only allowed at module top level.");
        return;
    }
    for (std::size_t i = 0; i < stmt.names.size(); ++i) {
        const std::string& name = stmt.names[i];
        SourceLocation loc = (i < stmt.nameLocations.size()) ? stmt.nameLocations[i] : stmt.location;
        Symbol* sym = lookupCurrentScopeMutable(name);
        if (!sym) {
            diagnostics_.reportSemantic(loc, "Cannot export undefined symbol '" + name + "'.");
            continue;
        }
        if (sym->kind == SymbolKind::Builtin || sym->kind == SymbolKind::Module || sym->isImported) {
            diagnostics_.reportSemantic(loc,
                "Cannot export built-in, module alias, or imported symbol '" + name + "'.");
            continue;
        }
        if (sym->isPrivate) {
            diagnostics_.reportSemantic(loc, "Cannot export private symbol '" + name + "'.");
            continue;
        }
        sym->isExported = true;
    }
}

void SemanticAnalyzer::visit(StructDeclStmt& stmt) {
    if (!enterDepth(stmt.location)) return;
    if (stmt.visibility != Visibility::Default && !isGlobalScope()) {
        diagnostics_.reportSemantic(stmt.location,
            "Visibility modifiers ('export'/'private') are only allowed at module top level.");
    }
    for (auto& f : stmt.fields) {
        if (f.defaultValue) {
            f.defaultValue->accept(*this);
            if (f.resolvedType && f.defaultValue->inferredType &&
                !typeCtx_.isAssignableTo(f.resolvedType, f.defaultValue->inferredType)) {
                diagnostics_.reportSemantic(f.location,
                    "Default value of type '" + f.defaultValue->inferredType->toString() +
                    "' is incompatible with field '" + stmt.name + "." + f.name +
                    "' of type '" + f.resolvedType->toString() + "'.");
            }
        }
    }
    for (auto& m : stmt.methods) {
        if (m) m->accept(*this);
    }
    leaveDepth();
}

void SemanticAnalyzer::visit(EnumDeclStmt& stmt) {
    if (stmt.visibility != Visibility::Default && !isGlobalScope()) {
        diagnostics_.reportSemantic(stmt.location,
            "Visibility modifiers ('export'/'private') are only allowed at module top level.");
    }
}

void SemanticAnalyzer::visit(InterfaceDeclStmt& stmt) {
    if (stmt.visibility != Visibility::Default && !isGlobalScope()) {
        diagnostics_.reportSemantic(stmt.location,
            "Visibility modifiers ('export'/'private') are only allowed at module top level.");
    }
}

} // namespace muz
