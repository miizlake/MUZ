#pragma once

#include "muz/common.hpp"
#include "muz/types.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace muz {

inline constexpr std::size_t kDefaultMaxAstDumpDepth = 256;

struct Expr;
struct Stmt;

struct LiteralExpr;
struct IdentifierExpr;
struct UnaryExpr;
struct BinaryExpr;
struct AssignExpr;
struct IndexAssignExpr;
struct CallExpr;
struct ArrayExpr;
struct DictExpr;
struct FnExpr;
struct IndexExpr;
struct GroupingExpr;
struct TupleExpr;
struct StructInitExpr;
struct OptionalChainExpr;
struct NullCoalesceExpr;
struct RangeExpr;
struct YieldExpr;
struct AwaitExpr;
struct TypeTestExpr;
struct CastExpr;
struct MatchExpr;

struct ExprStmt;
struct VarDeclStmt;
struct DestructureVarStmt;
struct BlockStmt;
struct IfStmt;
struct WhileStmt;
struct ForStmt;
struct ForInStmt;
struct FnDeclStmt;
struct ReturnStmt;
struct BreakStmt;
struct ContinueStmt;
struct TryStmt;
struct ThrowStmt;
struct ImportStmt;
struct ExportListStmt;
struct StructDeclStmt;
struct EnumDeclStmt;
struct InterfaceDeclStmt;

enum class Visibility {
    Default,
    Export,
    Private
};

enum class LiteralKind {
    Null,
    Bool,
    Int,
    Float,
    String
};

struct UpvalueDesc {
    bool isLocal = true;
    std::size_t index = 0;
    bool isConst = false;
};

struct ResolvedBinding {
    bool resolved = false;
    bool isGlobal = true;
    bool isConst = false;
    bool isBuiltin = false;
    bool isUpvalue = false;
    std::size_t slot = 0;
};

// ===== Gradual Type Annotations (MUZ 0.4.0) =====

enum class TypeAnnotKind {
    Named,      // int, float, string, bool, void, null, any, unknown, never, or user type
    Generic,    // array<T>, dict<K, V>, generator<T>, task<T>
    Tuple,      // (T1, T2, ...)
    Function,   // fn(T1, T2, ...V) -> R
    Optional    // T?
};

struct TypeAnnotation {
    TypeAnnotKind kind = TypeAnnotKind::Named;
    SourceLocation location;
    std::string name;
    std::vector<std::unique_ptr<TypeAnnotation>> args;
    std::unique_ptr<TypeAnnotation> variadicElem;
    std::unique_ptr<TypeAnnotation> returnType;
    std::unique_ptr<TypeAnnotation> inner;

    std::string toString() const;
};

// ===== Patterns (Match & Destructuring) =====

enum class PatternKind {
    Wildcard,    // _
    Binding,     // x
    Literal,     // 42, "hi", true, false, null, -1
    EnumVariant, // Status.Active
    Tuple,       // (p1, p2)
    Array,       // [p1, p2]
    Struct,      // Point { x, y: py }
    Dict,        // { k, a: b }
    Or           // p1 | p2
};

struct Pattern;

struct PatternField {
    std::string name;
    SourceLocation location;
    std::unique_ptr<Pattern> pattern;
    ResolvedBinding binding;
};

struct Pattern {
    PatternKind kind = PatternKind::Wildcard;
    SourceLocation location;
    std::string name;       // Binding name, Enum name, or Struct name
    std::string variant;    // Enum variant name

    LiteralKind literalKind = LiteralKind::Null;
    bool boolValue = false;
    std::int64_t intValue = 0;
    double floatValue = 0.0;
    std::string stringValue;

    std::vector<std::unique_ptr<Pattern>> elements; // Tuple / Array / Or
    std::vector<PatternField> fields;               // Struct / Dict

    // Semantic info
    ResolvedBinding binding;
    std::size_t nominalTypeId = 0;
    std::size_t variantIndex = 0;
    TypePtr inferredType;

    std::string toString() const;
};

struct ParamDecl {
    std::string name;
    SourceLocation location;
    std::unique_ptr<TypeAnnotation> typeAnnot;
    std::unique_ptr<Expr> defaultValue;
    bool isVariadic = false;
    TypePtr resolvedType;
};

class ExprVisitor {
public:
    virtual ~ExprVisitor() = default;
    virtual void visit(LiteralExpr& expr) = 0;
    virtual void visit(IdentifierExpr& expr) = 0;
    virtual void visit(UnaryExpr& expr) = 0;
    virtual void visit(BinaryExpr& expr) = 0;
    virtual void visit(AssignExpr& expr) = 0;
    virtual void visit(IndexAssignExpr& expr) = 0;
    virtual void visit(CallExpr& expr) = 0;
    virtual void visit(ArrayExpr& expr) = 0;
    virtual void visit(DictExpr& expr) = 0;
    virtual void visit(FnExpr& expr) = 0;
    virtual void visit(IndexExpr& expr) = 0;
    virtual void visit(GroupingExpr& expr) = 0;
    virtual void visit(TupleExpr& expr) = 0;
    virtual void visit(StructInitExpr& expr) = 0;
    virtual void visit(OptionalChainExpr& expr) = 0;
    virtual void visit(NullCoalesceExpr& expr) = 0;
    virtual void visit(RangeExpr& expr) = 0;
    virtual void visit(YieldExpr& expr) = 0;
    virtual void visit(AwaitExpr& expr) = 0;
    virtual void visit(TypeTestExpr& expr) = 0;
    virtual void visit(CastExpr& expr) = 0;
    virtual void visit(MatchExpr& expr) = 0;
};

class StmtVisitor {
public:
    virtual ~StmtVisitor() = default;
    virtual void visit(ExprStmt& stmt) = 0;
    virtual void visit(VarDeclStmt& stmt) = 0;
    virtual void visit(DestructureVarStmt& stmt) = 0;
    virtual void visit(BlockStmt& stmt) = 0;
    virtual void visit(IfStmt& stmt) = 0;
    virtual void visit(WhileStmt& stmt) = 0;
    virtual void visit(ForStmt& stmt) = 0;
    virtual void visit(ForInStmt& stmt) = 0;
    virtual void visit(FnDeclStmt& stmt) = 0;
    virtual void visit(ReturnStmt& stmt) = 0;
    virtual void visit(BreakStmt& stmt) = 0;
    virtual void visit(ContinueStmt& stmt) = 0;
    virtual void visit(TryStmt& stmt) = 0;
    virtual void visit(ThrowStmt& stmt) = 0;
    virtual void visit(ImportStmt& stmt) = 0;
    virtual void visit(ExportListStmt& stmt) = 0;
    virtual void visit(StructDeclStmt& stmt) = 0;
    virtual void visit(EnumDeclStmt& stmt) = 0;
    virtual void visit(InterfaceDeclStmt& stmt) = 0;
};

struct Expr {
    SourceLocation location;
    TypePtr inferredType;
    TypePtr checkType; // non-null if compiler must emit CheckType at dynamic->static boundary
    virtual ~Expr() = default;
    virtual void accept(ExprVisitor& visitor) = 0;
    virtual std::string dump(int indent = 0,
                             std::size_t maxDepth = kDefaultMaxAstDumpDepth) const = 0;
};

struct Stmt {
    SourceLocation location;
    virtual ~Stmt() = default;
    virtual void accept(StmtVisitor& visitor) = 0;
    virtual std::string dump(int indent = 0,
                             std::size_t maxDepth = kDefaultMaxAstDumpDepth) const = 0;
};

struct LiteralExpr : Expr {
    LiteralKind kind = LiteralKind::Null;
    bool boolValue = false;
    std::int64_t intValue = 0;
    double floatValue = 0.0;
    std::string stringValue;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct IdentifierExpr : Expr {
    std::string name;
    ResolvedBinding binding;
    bool isStdConstant = false;
    std::string stdModuleName;
    std::string stdMemberName;
    bool isEnumType = false;
    std::size_t enumTypeId = 0;
    bool isStructType = false;
    std::size_t structTypeId = 0;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

enum class UnaryOp {
    Negate,
    LogicalNot
};

struct UnaryExpr : Expr {
    UnaryOp op = UnaryOp::Negate;
    std::unique_ptr<Expr> operand;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

enum class BinaryOp {
    Add,
    Sub,
    Mul,
    Div,
    Mod,
    Eq,
    Neq,
    Lt,
    Lte,
    Gt,
    Gte,
    And,
    Or
};

struct BinaryExpr : Expr {
    BinaryOp op = BinaryOp::Add;
    std::unique_ptr<Expr> left;
    std::unique_ptr<Expr> right;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

enum class AssignOp {
    Assign,
    AddAssign,
    SubAssign,
    MulAssign,
    DivAssign
};

struct AssignExpr : Expr {
    std::string name;
    AssignOp op = AssignOp::Assign;
    std::unique_ptr<Expr> value;
    ResolvedBinding binding;
    bool syncExportNamespace = false;
    std::size_t exportNamespaceSlot = 0;
    std::string exportName;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct IndexAssignExpr : Expr {
    std::unique_ptr<Expr> target;
    std::unique_ptr<Expr> index;
    AssignOp op = AssignOp::Assign;
    std::unique_ptr<Expr> value;
    bool isDotAccess = false;
    std::string fieldName;
    bool isStructField = false;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct CallExpr : Expr {
    std::unique_ptr<Expr> callee;
    std::vector<std::unique_ptr<Expr>> args;
    std::vector<TypePtr> argCheckTypes; // optional per-arg runtime CheckType

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct ArrayExpr : Expr {
    std::vector<std::unique_ptr<Expr>> elements;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct DictEntry {
    std::unique_ptr<Expr> key;
    std::unique_ptr<Expr> value;
};

struct DictExpr : Expr {
    std::vector<DictEntry> entries;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct FnExpr : Expr {
    std::vector<std::string> params;
    std::vector<ParamDecl> paramDecls;
    std::unique_ptr<TypeAnnotation> returnTypeAnnot;
    std::unique_ptr<BlockStmt> body;
    bool isAsync = false;
    bool isGenerator = false;
    bool isVariadic = false;
    std::size_t minArity = 0;
    std::size_t variadicLocalSlot = 0;
    std::size_t functionIndex = 0;
    std::size_t localCount = 0;
    std::vector<UpvalueDesc> upvalues;
    TypePtr resolvedReturnType;
    TypePtr resolvedFnType;
    std::vector<std::string> localNames;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct IndexExpr : Expr {
    std::unique_ptr<Expr> target;
    std::unique_ptr<Expr> index;
    bool isDotAccess = false;
    std::string memberName;
    bool isTupleIndex = false;
    std::size_t tupleIndex = 0;
    bool isModuleMember = false;
    ResolvedBinding moduleMemberBinding;
    bool isStdConstant = false;
    std::string stdModuleName;
    std::string stdMemberName;
    bool isEnumVariant = false;
    std::size_t enumTypeId = 0;
    std::size_t enumVariantIndex = 0;
    bool isStructMethod = false;
    bool isStructField = false;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct GroupingExpr : Expr {
    std::unique_ptr<Expr> expression;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct TupleExpr : Expr {
    std::vector<std::unique_ptr<Expr>> elements;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct StructFieldInit {
    std::string name;
    SourceLocation location;
    std::unique_ptr<Expr> value;
};

struct StructInitExpr : Expr {
    std::string typeName;
    std::string moduleQualifier; // optional "mod.Point { ... }"
    std::vector<StructFieldInit> fields;
    std::size_t structTypeId = 0;
    std::vector<std::size_t> initFieldIndices; // parallel to fields
    std::vector<TypePtr> fieldCheckTypes;      // parallel to fields

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct OptionalChainExpr : Expr {
    std::unique_ptr<Expr> target;
    bool isIndex = false;      // a?.[i]
    bool isCall = false;       // a?.(args)
    std::string memberName;    // a?.b
    std::unique_ptr<Expr> index;
    std::vector<std::unique_ptr<Expr>> args;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct NullCoalesceExpr : Expr {
    std::unique_ptr<Expr> left;
    std::unique_ptr<Expr> right;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct RangeExpr : Expr {
    std::unique_ptr<Expr> start;
    std::unique_ptr<Expr> end;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct YieldExpr : Expr {
    std::unique_ptr<Expr> value; // nullable (yields null)

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct AwaitExpr : Expr {
    std::unique_ptr<Expr> value;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct TypeTestExpr : Expr {
    std::unique_ptr<Expr> target;
    std::unique_ptr<TypeAnnotation> typeAnnot;
    TypePtr testedType;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct CastExpr : Expr {
    std::unique_ptr<Expr> target;
    std::unique_ptr<TypeAnnotation> typeAnnot;
    TypePtr targetType;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct MatchArm {
    SourceLocation location;
    std::unique_ptr<Pattern> pattern;
    std::unique_ptr<Expr> guard;      // nullable
    std::unique_ptr<Expr> bodyExpr;   // either bodyExpr or bodyBlock is set
    std::unique_ptr<BlockStmt> bodyBlock;
    std::size_t startLocalSlot = 0;
};

struct MatchExpr : Expr {
    std::unique_ptr<Expr> subject;
    std::vector<MatchArm> arms;
    std::size_t hiddenSubjectSlot = 0;

    void accept(ExprVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

// ===== Statements =====

struct ExprStmt : Stmt {
    std::unique_ptr<Expr> expression;

    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct VarDeclStmt : Stmt {
    bool isConst = false;
    Visibility visibility = Visibility::Default;
    std::string name;
    std::unique_ptr<TypeAnnotation> typeAnnot;
    std::unique_ptr<Expr> initializer;
    ResolvedBinding binding;
    bool isExported = false;
    std::size_t exportNamespaceSlot = 0;
    bool hasExportNamespaceSlot = false;
    TypePtr declaredType;
    TypePtr checkType;

    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct DestructureVarStmt : Stmt {
    bool isConst = false;
    Visibility visibility = Visibility::Default;
    std::unique_ptr<Pattern> pattern;
    std::unique_ptr<TypeAnnotation> typeAnnot;
    std::unique_ptr<Expr> initializer;
    std::size_t hiddenTempSlot = 0;

    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct BlockStmt : Stmt {
    std::vector<std::unique_ptr<Stmt>> statements;
    std::size_t startLocalSlot = 0;

    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct IfStmt : Stmt {
    std::unique_ptr<Expr> condition;
    std::unique_ptr<BlockStmt> thenBranch;
    std::unique_ptr<Stmt> elseBranch;

    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct WhileStmt : Stmt {
    std::unique_ptr<Expr> condition;
    std::unique_ptr<BlockStmt> body;

    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct ForStmt : Stmt {
    std::unique_ptr<Stmt> initializer;
    std::unique_ptr<Expr> condition;
    std::unique_ptr<Expr> increment;
    std::unique_ptr<BlockStmt> body;
    std::size_t startLocalSlot = 0;

    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct ForInStmt : Stmt {
    std::string varName;
    std::unique_ptr<Expr> iterable;
    std::unique_ptr<BlockStmt> body;
    ResolvedBinding varBinding;
    std::size_t hiddenIterSlot = 0;
    std::size_t hiddenIndexSlot = 0;
    std::size_t startLocalSlot = 0;

    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct FnDeclStmt : Stmt {
    std::string name;
    std::vector<std::string> params;
    std::vector<ParamDecl> paramDecls;
    std::unique_ptr<TypeAnnotation> returnTypeAnnot;
    std::unique_ptr<BlockStmt> body;
    ResolvedBinding binding;
    Visibility visibility = Visibility::Default;
    bool isAsync = false;
    bool isGenerator = false;
    bool isMethod = false;
    bool isVariadic = false;
    std::size_t minArity = 0;
    std::size_t variadicLocalSlot = 0;
    std::size_t functionIndex = 0;
    std::size_t localCount = 0;
    std::vector<UpvalueDesc> upvalues;
    bool declarationFailed = false;
    bool isTopLevel = false;
    bool isExported = false;
    TypePtr resolvedReturnType;
    TypePtr resolvedFnType;
    std::vector<std::string> localNames;

    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct ReturnStmt : Stmt {
    std::unique_ptr<Expr> value;
    TypePtr checkType;

    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct BreakStmt : Stmt {
    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct ContinueStmt : Stmt {
    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct TryStmt : Stmt {
    std::unique_ptr<BlockStmt> tryBlock;
    std::string catchVar;
    ResolvedBinding catchBinding;
    std::unique_ptr<BlockStmt> catchBlock;
    std::size_t startLocalSlot = 0;

    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct ThrowStmt : Stmt {
    std::unique_ptr<Expr> value;

    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct ImportItem {
    std::string name;
    std::string alias;
    SourceLocation location;
    ResolvedBinding binding;
    std::size_t minArity = 0;
    std::size_t maxArity = 0;
    bool isFunction = false;
    bool isVariadic = false;
    bool isConst = true;
    TypePtr type;
};

struct ImportStmt : Stmt {
    std::string modulePath;
    std::string resolvedModuleId;
    std::string namespaceAlias;
    bool isSelective = false;
    std::vector<ImportItem> items;
    ResolvedBinding namespaceBinding;

    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct ExportListStmt : Stmt {
    std::vector<std::string> names;
    std::vector<SourceLocation> nameLocations;

    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct StructFieldDecl {
    std::string name;
    SourceLocation location;
    std::unique_ptr<TypeAnnotation> typeAnnot;
    std::unique_ptr<Expr> defaultValue; // nullable
    TypePtr resolvedType;
};

struct StructDeclStmt : Stmt {
    std::string name;
    Visibility visibility = Visibility::Default;
    std::vector<std::string> interfaces;
    std::vector<SourceLocation> interfaceLocations;
    std::vector<StructFieldDecl> fields;
    std::vector<std::unique_ptr<FnDeclStmt>> methods;
    std::size_t structTypeId = 0;
    bool isExported = false;

    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct EnumVariantDecl {
    std::string name;
    SourceLocation location;
};

struct EnumDeclStmt : Stmt {
    std::string name;
    Visibility visibility = Visibility::Default;
    std::vector<EnumVariantDecl> variants;
    std::size_t enumTypeId = 0;
    bool isExported = false;

    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct InterfaceMethodDecl {
    std::string name;
    SourceLocation location;
    std::vector<ParamDecl> params;
    std::unique_ptr<TypeAnnotation> returnTypeAnnot;
    bool isAsync = false;
    TypePtr resolvedType;
};

struct InterfaceDeclStmt : Stmt {
    std::string name;
    Visibility visibility = Visibility::Default;
    std::vector<InterfaceMethodDecl> methods;
    std::size_t interfaceTypeId = 0;
    bool isExported = false;

    void accept(StmtVisitor& visitor) override { visitor.visit(*this); }
    std::string dump(int indent = 0,
                     std::size_t maxDepth = kDefaultMaxAstDumpDepth) const override;
};

struct Program {
    std::vector<std::unique_ptr<Stmt>> statements;
    std::size_t globalCount = 0;
    std::size_t topLevelLocalCount = 0;
    std::vector<std::string> localNames;
    std::vector<std::pair<std::size_t, std::string>> globalNames;

    std::string dump(std::size_t maxDepth = kDefaultMaxAstDumpDepth) const;
};

std::string unaryOpName(UnaryOp op);
std::string binaryOpName(BinaryOp op);
std::string assignOpName(AssignOp op);

} // namespace muz
