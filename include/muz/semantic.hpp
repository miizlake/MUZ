#pragma once

#include "muz/ast.hpp"
#include "muz/common.hpp"
#include "muz/types.hpp"
#include "muz/value.hpp"

#include <cstddef>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace muz {

enum class SymbolKind {
    Variable,
    Constant,
    Function,
    Builtin,
    Module,
    StructType,
    EnumType,
    InterfaceType
};

struct ExportedSymbolInfo {
    std::string name;
    SymbolKind kind = SymbolKind::Variable;
    bool isConst = false;
    bool isPrivate = false;
    bool isBuiltin = false;
    bool isStdConstant = false;
    bool isVariadic = false;
    std::size_t globalSlot = 0;
    std::size_t builtinIndex = 0;
    std::size_t minArity = 0;
    std::size_t maxArity = 0;
    std::size_t functionIndex = 0;
    std::size_t nominalTypeId = 0;
    TypePtr type;
    Value constantValue;
};

struct ModuleInterface {
    std::string moduleId;
    std::string displayName;
    bool isStdModule = false;
    std::size_t namespaceGlobalSlot = 0;
    std::size_t initStateGlobalSlot = 0;
    bool hasRuntimeSlots = false;
    std::unordered_map<std::string, ExportedSymbolInfo> exports;
    std::unordered_set<std::string> privateNames;

    // Cross-module type metadata (MUZ 0.4.0)
    std::unordered_map<std::size_t, StructTypeInfo> structs;
    std::unordered_map<std::size_t, EnumTypeInfo> enums;
    std::unordered_map<std::size_t, InterfaceTypeInfo> interfaces;
};

struct Symbol {
    std::string name;
    SymbolKind kind = SymbolKind::Variable;
    bool isGlobal = true;
    bool isImported = false;
    bool isExported = false;
    bool isPrivate = false;
    bool isStdConstant = false;
    bool isVariadic = false;
    std::string stdModuleName;
    std::string stdMemberName;
    std::string moduleId;
    std::size_t slot = 0;
    std::size_t minArity = 0;
    std::size_t maxArity = 0;
    std::size_t functionIndex = 0;
    std::size_t nominalTypeId = 0;
    TypePtr type;
    bool hasExplicitType = false;
    SourceLocation location;
};

struct SemanticModuleOptions {
    std::string moduleId;
    std::string displayName;
    std::size_t globalSlotOffset = 0;
    std::size_t functionIndexOffset = 1; // 0 reserved for entry script
    std::size_t nextTypeIdOffset = 1;    // 0 reserved as "none"
    bool isModule = false;
    bool allocateRuntimeSlots = false;
    std::function<const ModuleInterface*(const std::string& importPath,
                                         const SourceLocation& loc,
                                         std::string& outError)> resolveModule;
};

class SemanticAnalyzer : public ExprVisitor, public StmtVisitor {
public:
    static constexpr std::size_t kDefaultMaxRecursionDepth = 256;

    explicit SemanticAnalyzer(DiagnosticEngine& diagnostics);

    void setMaxRecursionDepth(std::size_t maxDepth) noexcept { maxRecursionDepth_ = maxDepth; }
    std::size_t maxRecursionDepth() const noexcept { return maxRecursionDepth_; }

    void analyze(Program& program);
    ModuleInterface analyzeModule(Program& program, const SemanticModuleOptions& options);

    std::size_t nextGlobalSlot() const noexcept { return nextGlobalSlot_; }
    std::size_t nextFunctionIndex() const noexcept { return nextFunctionIndex_; }
    std::size_t nextTypeId() const noexcept { return nextTypeId_; }
    const std::vector<std::string>& usedStdModules() const noexcept { return usedStdModules_; }
    const std::unordered_map<std::string, std::size_t>& stdModuleNamespaceSlots() const noexcept {
        return stdModuleNamespaceSlots_;
    }
    const TypeContext& typeContext() const noexcept { return typeCtx_; }

    void visit(LiteralExpr& expr) override;
    void visit(IdentifierExpr& expr) override;
    void visit(UnaryExpr& expr) override;
    void visit(BinaryExpr& expr) override;
    void visit(AssignExpr& expr) override;
    void visit(IndexAssignExpr& expr) override;
    void visit(CallExpr& expr) override;
    void visit(ArrayExpr& expr) override;
    void visit(DictExpr& expr) override;
    void visit(FnExpr& expr) override;
    void visit(IndexExpr& expr) override;
    void visit(GroupingExpr& expr) override;
    void visit(TupleExpr& expr) override;
    void visit(StructInitExpr& expr) override;
    void visit(OptionalChainExpr& expr) override;
    void visit(NullCoalesceExpr& expr) override;
    void visit(RangeExpr& expr) override;
    void visit(YieldExpr& expr) override;
    void visit(AwaitExpr& expr) override;
    void visit(TypeTestExpr& expr) override;
    void visit(CastExpr& expr) override;
    void visit(MatchExpr& expr) override;

    void visit(ExprStmt& stmt) override;
    void visit(VarDeclStmt& stmt) override;
    void visit(DestructureVarStmt& stmt) override;
    void visit(BlockStmt& stmt) override;
    void visit(IfStmt& stmt) override;
    void visit(WhileStmt& stmt) override;
    void visit(ForStmt& stmt) override;
    void visit(ForInStmt& stmt) override;
    void visit(FnDeclStmt& stmt) override;
    void visit(ReturnStmt& stmt) override;
    void visit(BreakStmt& stmt) override;
    void visit(ContinueStmt& stmt) override;
    void visit(TryStmt& stmt) override;
    void visit(ThrowStmt& stmt) override;
    void visit(ImportStmt& stmt) override;
    void visit(ExportListStmt& stmt) override;
    void visit(StructDeclStmt& stmt) override;
    void visit(EnumDeclStmt& stmt) override;
    void visit(InterfaceDeclStmt& stmt) override;

private:
    struct FunctionContext {
        std::size_t functionIndex = 0;
        std::size_t currentLocalSlot = 0;
        std::size_t maxLocalSlots = 0;
        int loopDepth = 0;
        bool isAsync = false;
        bool isGenerator = false;
        bool isMethod = false;
        TypePtr expectedReturnType;
        TypePtr inferredReturnType;
        bool sawReturn = false;
        std::vector<std::unordered_map<std::string, Symbol>> scopes;
        std::vector<UpvalueDesc> upvalues;
        std::vector<std::unordered_map<std::string, TypePtr>> narrowedScopes;
        std::vector<std::string> localNames;
    };

    void registerBuiltins();
    void collectExportListNames(Program& program);
    void predeclareNominalTypes(Program& program);
    void predeclareTopLevelFunctions(Program& program);
    TypePtr resolveTypeAnnotation(const TypeAnnotation* annot);
    void registerNarrowing(const std::string& name, TypePtr type);
    TypePtr lookupNarrowedType(const std::string& name) const;
    void extractConditionNarrowings(const Expr* cond,
                                    std::vector<std::pair<std::string, TypePtr>>& thenNarrow,
                                    std::vector<std::pair<std::string, TypePtr>>& elseNarrow) const;
    void bindPatternVariables(Pattern& pat, const TypePtr& subjectType, bool isConst, bool isMatchBinding);
    bool checkMatchPattern(Pattern& pat, const TypePtr& subjectType, bool isBindingOnly);
    bool isPatternIrrefutable(const Pattern& pat) const;

    const ModuleInterface* resolveImportInterface(const std::string& importPath,
                                                  const SourceLocation& loc,
                                                  std::string& outError);
    std::size_t getOrAllocateStdNamespaceSlot(const std::string& stdName);
    const ModuleInterface* lookupModuleInterface(const std::string& moduleId) const;
    void registerModuleInterface(const ModuleInterface& iface);

    bool isGlobalScope() const noexcept;
    void pushBlockScope();
    void popBlockScope();
    bool defineInCurrentScope(const Symbol& sym);
    const Symbol* lookupCurrentScope(const std::string& name) const;
    Symbol* lookupCurrentScopeMutable(const std::string& name);
    const Symbol* lookupInFunction(std::size_t fnCtxIdx, const std::string& name) const;
    const Symbol* lookupNearest(const std::string& name) const;
    const Symbol* lookupTypeSymbol(const std::string& name) const;

    std::size_t addUpvalue(std::size_t fnCtxIdx, bool isLocal, std::size_t index, bool isConst);
    bool resolveUpvalue(std::size_t fnCtxIdx, const std::string& name, ResolvedBinding& outBinding);
    bool resolveIdentifier(const std::string& name,
                           ResolvedBinding& outBinding,
                           SymbolKind& outKind,
                           const Symbol** outSym = nullptr);

    ResolvedBinding declareVariable(const std::string& name,
                                    bool isConst,
                                    const SourceLocation& loc,
                                    Visibility visibility = Visibility::Default,
                                    TypePtr type = nullptr,
                                    bool hasExplicitType = false);
    std::size_t allocateTempLocalSlot();

    bool enterDepth(const SourceLocation& loc);
    void leaveDepth() noexcept;

    DiagnosticEngine& diagnostics_;
    std::vector<FunctionContext> fnContexts_;
    std::size_t nextGlobalSlot_ = 0;
    std::size_t nextFunctionIndex_ = 1; // 0 is reserved for <script>
    std::size_t nextTypeId_ = 1;        // 0 reserved as none
    std::size_t recursionDepth_ = 0;
    std::size_t maxRecursionDepth_ = kDefaultMaxRecursionDepth;
    bool depthExceeded_ = false;

    TypeContext typeCtx_;
    std::unordered_map<std::size_t, StructTypeInfo> localStructs_;
    std::unordered_map<std::size_t, EnumTypeInfo> localEnums_;
    std::unordered_map<std::size_t, InterfaceTypeInfo> localInterfaces_;
    std::vector<std::pair<std::size_t, std::size_t>> pendingInterfaceChecks_; // (structId, ifaceId)

    SemanticModuleOptions options_;
    bool hasModuleNamespaceSlot_ = false;
    std::size_t moduleNamespaceSlot_ = 0;
    std::size_t moduleInitStateSlot_ = 0;
    std::unordered_set<std::string> exportListNames_;
    std::unordered_map<std::string, ModuleInterface> resolvedInterfaces_;
    std::unordered_map<std::string, ModuleInterface> ownedStdInterfaces_;
    std::unordered_map<std::string, std::size_t> stdModuleNamespaceSlots_;
    std::vector<std::string> usedStdModules_;
    std::unordered_map<std::size_t, std::string> globalNames_;
};

} // namespace muz
