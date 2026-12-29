#pragma once

#include "muz/ast.hpp"
#include "muz/bytecode.hpp"
#include "muz/common.hpp"
#include "muz/semantic.hpp"
#include "muz/types.hpp"

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

namespace muz {

struct LinkedModuleUnit {
    const Program* ast = nullptr;
    ModuleInterface iface;
    std::string moduleId;
    std::string displayName;
    bool isEntry = false;
};

struct LinkedCompilationInput {
    std::vector<LinkedModuleUnit> modules; // Topological post-order; entry module last
    std::size_t totalGlobalCount = 0;
    std::unordered_map<std::string, std::size_t> stdModuleNamespaceSlots;
    std::vector<std::string> usedStdModules;
};

class BytecodeCompiler : public ExprVisitor, public StmtVisitor {
public:
    static constexpr std::size_t kDefaultMaxRecursionDepth = 256;

    explicit BytecodeCompiler(DiagnosticEngine& diagnostics);

    void setMaxRecursionDepth(std::size_t maxDepth) noexcept { maxRecursionDepth_ = maxDepth; }
    std::size_t maxRecursionDepth() const noexcept { return maxRecursionDepth_; }

    BytecodeProgram compile(const Program& program,
                            const std::unordered_map<std::string, std::size_t>* stdNamespaceSlots = nullptr,
                            const TypeContext* typeCtx = nullptr);
    BytecodeProgram compileLinked(const LinkedCompilationInput& input);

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
    struct LoopContext {
        std::vector<std::size_t> breakJumps;
        std::vector<std::size_t> continueJumps;
        std::size_t tryDepthAtEntry = 0;
        std::size_t continueCloseSlot = 0;
    };

    Chunk& currentChunk();
    std::size_t encodeTypeDesc(const TypePtr& type);
    void emitCheckTypeIfNeeded(const TypePtr& type, const SourceLocation& loc);
    void emitStoreBinding(const ResolvedBinding& binding, const SourceLocation& loc);
    void emitLoadBinding(const ResolvedBinding& binding, const SourceLocation& loc);
    void emitPushConstant(const Value& val, const SourceLocation& loc);
    void emitStdConstant(const std::string& stdModuleName,
                         const std::string& stdMemberName,
                         const SourceLocation& loc);
    void emitStdNamespaceInit(const std::string& stdModuleName,
                              std::size_t namespaceSlot,
                              const SourceLocation& loc);
    void emitNamespaceSetFromGlobal(std::size_t namespaceSlot,
                                    const std::string& exportName,
                                    std::size_t valueGlobalSlot,
                                    const SourceLocation& loc);
    void emitModuleUnit(const LinkedModuleUnit& unit);
    void registerNominalTypes(const Program& program);
    void hoistTopLevelFunctions(const Program& program);
    void emitClosureInstruction(std::size_t functionIndex,
                                const std::vector<UpvalueDesc>& upvalues,
                                const SourceLocation& loc);
    void compileFunctionBody(std::size_t functionIndex,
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
                             const SourceLocation& loc);
    void emitPatternTest(const Pattern& pat, std::vector<std::size_t>& failJumps, const SourceLocation& loc);
    void emitPatternBind(const Pattern& pat, bool strictUnpack, const SourceLocation& loc);
    void emitCompoundOp(AssignOp op, const SourceLocation& loc);
    void patchAll(const std::vector<std::size_t>& jumps, std::uint32_t targetIp);

    bool enterDepth(const SourceLocation& loc);
    void leaveDepth() noexcept;

    DiagnosticEngine& diagnostics_;
    BytecodeProgram program_;
    std::unordered_map<std::size_t, std::vector<Expr*>> structFieldDefaults_; // typeId -> default expr ptrs
    std::unordered_map<std::size_t, std::string> typeNameById_;
    std::size_t currentFunctionIndex_ = 0;
    std::size_t currentTryDepth_ = 0;
    std::vector<LoopContext> loopStack_;
    std::size_t recursionDepth_ = 0;
    std::size_t maxRecursionDepth_ = kDefaultMaxRecursionDepth;
    bool depthExceeded_ = false;
};

} // namespace muz
