#include "muz/ast.hpp"

#include <limits>
#include <sstream>

namespace muz {

namespace {

std::size_t clampIndent(int indent) noexcept {
    return indent > 0 ? static_cast<std::size_t>(indent) : 0;
}

int safeNextIndent(int indent) noexcept {
    if (indent < 0) return 1;
    if (indent < std::numeric_limits<int>::max()) return indent + 1;
    return indent;
}

std::string indentStr(int indent) {
    return std::string(clampIndent(indent) * 2, ' ');
}

bool isDepthExceeded(int indent, std::size_t maxDepth) noexcept {
    return indent >= std::numeric_limits<int>::max() || clampIndent(indent) >= maxDepth;
}

std::string truncatedLine(int indent, std::size_t maxDepth) {
    std::ostringstream oss;
    oss << indentStr(indent)
        << "... (AST truncated: maximum dump depth "
        << maxDepth << " exceeded)\n";
    return oss.str();
}

} // namespace

std::string unaryOpName(UnaryOp op) {
    switch (op) {
        case UnaryOp::Negate:     return "-";
        case UnaryOp::LogicalNot: return "!";
    }
    return "?";
}

std::string binaryOpName(BinaryOp op) {
    switch (op) {
        case BinaryOp::Add: return "+";
        case BinaryOp::Sub: return "-";
        case BinaryOp::Mul: return "*";
        case BinaryOp::Div: return "/";
        case BinaryOp::Mod: return "%";
        case BinaryOp::Eq:  return "==";
        case BinaryOp::Neq: return "!=";
        case BinaryOp::Lt:  return "<";
        case BinaryOp::Lte: return "<=";
        case BinaryOp::Gt:  return ">";
        case BinaryOp::Gte: return ">=";
        case BinaryOp::And: return "&&";
        case BinaryOp::Or:  return "||";
    }
    return "?";
}

std::string assignOpName(AssignOp op) {
    switch (op) {
        case AssignOp::Assign:    return "=";
        case AssignOp::AddAssign: return "+=";
        case AssignOp::SubAssign: return "-=";
        case AssignOp::MulAssign: return "*=";
        case AssignOp::DivAssign: return "/=";
    }
    return "?";
}

std::string LiteralExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    std::ostringstream oss;
    oss << indentStr(indent) << "Literal(";
    switch (kind) {
        case LiteralKind::Null:   oss << "null"; break;
        case LiteralKind::Bool:   oss << (boolValue ? "true" : "false"); break;
        case LiteralKind::Int:    oss << intValue; break;
        case LiteralKind::Float:  oss << floatValue; break;
        case LiteralKind::String: oss << '"' << stringValue << '"'; break;
    }
    oss << ")\n";
    return oss.str();
}

std::string IdentifierExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    return indentStr(indent) + "Identifier(" + name + ")\n";
}

std::string UnaryExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    std::ostringstream oss;
    oss << indentStr(indent) << "Unary(" << unaryOpName(op) << ")\n";
    if (operand) oss << operand->dump(safeNextIndent(indent), maxDepth);
    return oss.str();
}

std::string BinaryExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent) << "Binary(" << binaryOpName(op) << ")\n";
    if (left)  oss << left->dump(next, maxDepth);
    if (right) oss << right->dump(next, maxDepth);
    return oss.str();
}

std::string AssignExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    std::ostringstream oss;
    oss << indentStr(indent) << "Assign(" << name << " " << assignOpName(op) << ")\n";
    if (value) oss << value->dump(safeNextIndent(indent), maxDepth);
    return oss.str();
}

std::string IndexAssignExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent) << "IndexAssign(" << assignOpName(op) << ")\n";
    if (target) oss << target->dump(next, maxDepth);
    if (index)  oss << index->dump(next, maxDepth);
    if (value)  oss << value->dump(next, maxDepth);
    return oss.str();
}

std::string CallExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent) << "Call\n";
    bool hasChild = static_cast<bool>(callee);
    if (!hasChild) {
        for (const auto& arg : args) {
            if (arg) {
                hasChild = true;
                break;
            }
        }
    }
    if (hasChild && isDepthExceeded(next, maxDepth)) {
        oss << truncatedLine(next, maxDepth);
        return oss.str();
    }
    if (callee) oss << callee->dump(next, maxDepth);
    for (const auto& arg : args) {
        if (arg) oss << arg->dump(next, maxDepth);
    }
    return oss.str();
}

std::string ArrayExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent) << "Array[" << elements.size() << "]\n";
    for (const auto& elem : elements) {
        if (elem) {
            if (isDepthExceeded(next, maxDepth)) {
                oss << truncatedLine(next, maxDepth);
                break;
            }
            oss << elem->dump(next, maxDepth);
        }
    }
    return oss.str();
}

std::string DictExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent) << "Dict[" << entries.size() << "]\n";
    for (const auto& entry : entries) {
        if (entry.key || entry.value) {
            if (isDepthExceeded(next, maxDepth)) {
                oss << truncatedLine(next, maxDepth);
                break;
            }
        }
        if (entry.key)   oss << entry.key->dump(next, maxDepth);
        if (entry.value) oss << entry.value->dump(next, maxDepth);
    }
    return oss.str();
}

std::string FnExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    std::ostringstream oss;
    oss << indentStr(indent) << "FnExpr(";
    for (std::size_t i = 0; i < params.size(); ++i) {
        if (i > 0) oss << ", ";
        oss << params[i];
    }
    oss << ")\n";
    if (body) oss << body->dump(safeNextIndent(indent), maxDepth);
    return oss.str();
}

std::string IndexExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent) << "Index\n";
    if (target) oss << target->dump(next, maxDepth);
    if (index)  oss << index->dump(next, maxDepth);
    return oss.str();
}

std::string GroupingExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    std::ostringstream oss;
    oss << indentStr(indent) << "Grouping\n";
    if (expression) oss << expression->dump(safeNextIndent(indent), maxDepth);
    return oss.str();
}

std::string ExprStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    std::ostringstream oss;
    oss << indentStr(indent) << "ExprStmt\n";
    if (expression) oss << expression->dump(safeNextIndent(indent), maxDepth);
    return oss.str();
}

std::string VarDeclStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    std::ostringstream oss;
    oss << indentStr(indent);
    if (visibility == Visibility::Export) oss << "export ";
    else if (visibility == Visibility::Private) oss << "private ";
    oss << (isConst ? "ConstDecl(" : "VarDecl(") << name << ")\n";
    if (initializer) oss << initializer->dump(safeNextIndent(indent), maxDepth);
    return oss.str();
}

std::string BlockStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent) << "Block\n";
    for (const auto& stmt : statements) {
        if (stmt) {
            if (isDepthExceeded(next, maxDepth)) {
                oss << truncatedLine(next, maxDepth);
                break;
            }
            oss << stmt->dump(next, maxDepth);
        }
    }
    return oss.str();
}

std::string IfStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent) << "If\n";
    if (condition)  oss << condition->dump(next, maxDepth);
    if (thenBranch) oss << thenBranch->dump(next, maxDepth);
    if (elseBranch) {
        oss << indentStr(indent) << "Else\n";
        oss << elseBranch->dump(next, maxDepth);
    }
    return oss.str();
}

std::string WhileStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent) << "While\n";
    if (condition) oss << condition->dump(next, maxDepth);
    if (body)      oss << body->dump(next, maxDepth);
    return oss.str();
}

std::string ForStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent) << "For\n";
    if (initializer) oss << initializer->dump(next, maxDepth);
    if (condition)   oss << condition->dump(next, maxDepth);
    if (increment)   oss << increment->dump(next, maxDepth);
    if (body)        oss << body->dump(next, maxDepth);
    return oss.str();
}

std::string ForInStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent) << "ForIn(" << varName << ")\n";
    if (iterable) oss << iterable->dump(next, maxDepth);
    if (body)     oss << body->dump(next, maxDepth);
    return oss.str();
}

std::string FnDeclStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    std::ostringstream oss;
    oss << indentStr(indent);
    if (visibility == Visibility::Export) oss << "export ";
    else if (visibility == Visibility::Private) oss << "private ";
    oss << "FnDecl(" << name << "(";
    for (std::size_t i = 0; i < params.size(); ++i) {
        if (i > 0) oss << ", ";
        oss << params[i];
    }
    oss << "))\n";
    if (body) oss << body->dump(safeNextIndent(indent), maxDepth);
    return oss.str();
}

std::string ReturnStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    std::ostringstream oss;
    oss << indentStr(indent) << "Return\n";
    if (value) oss << value->dump(safeNextIndent(indent), maxDepth);
    return oss.str();
}

std::string BreakStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    return indentStr(indent) + "Break\n";
}

std::string ContinueStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    return indentStr(indent) + "Continue\n";
}

std::string TryStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent) << "Try\n";
    if (tryBlock) oss << tryBlock->dump(next, maxDepth);
    oss << indentStr(indent) << "Catch(" << catchVar << ")\n";
    if (catchBlock) oss << catchBlock->dump(next, maxDepth);
    return oss.str();
}

std::string ThrowStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    std::ostringstream oss;
    oss << indentStr(indent) << "Throw\n";
    if (value) oss << value->dump(safeNextIndent(indent), maxDepth);
    return oss.str();
}

std::string ImportStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    std::ostringstream oss;
    oss << indentStr(indent) << "Import(";
    if (isSelective) {
        oss << "{";
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (i > 0) oss << ", ";
            oss << items[i].name;
            if (!items[i].alias.empty() && items[i].alias != items[i].name) {
                oss << " as " << items[i].alias;
            }
        }
        oss << "} from ";
    }
    oss << '"' << modulePath << '"';
    if (!isSelective && !namespaceAlias.empty()) {
        oss << " as " << namespaceAlias;
    }
    oss << ")\n";
    return oss.str();
}

std::string ExportListStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    std::ostringstream oss;
    oss << indentStr(indent) << "ExportList(";
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (i > 0) oss << ", ";
        oss << names[i];
    }
    oss << ")\n";
    return oss.str();
}

std::string Program::dump(std::size_t maxDepth) const {
    std::ostringstream oss;
    oss << "Program\n";
    for (const auto& stmt : statements) {
        if (stmt) {
            if (isDepthExceeded(1, maxDepth)) {
                oss << truncatedLine(1, maxDepth);
                break;
            }
            oss << stmt->dump(1, maxDepth);
        }
    }
    return oss.str();
}

std::string TypeAnnotation::toString() const {
    switch (kind) {
        case TypeAnnotKind::Named:
            return name;
        case TypeAnnotKind::Generic: {
            std::ostringstream oss;
            oss << name << "<";
            for (std::size_t i = 0; i < args.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << (args[i] ? args[i]->toString() : "any");
            }
            oss << ">";
            return oss.str();
        }
        case TypeAnnotKind::Tuple: {
            std::ostringstream oss;
            oss << "(";
            for (std::size_t i = 0; i < args.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << (args[i] ? args[i]->toString() : "any");
            }
            if (args.size() == 1) oss << ",";
            oss << ")";
            return oss.str();
        }
        case TypeAnnotKind::Function: {
            std::ostringstream oss;
            oss << "fn(";
            for (std::size_t i = 0; i < args.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << (args[i] ? args[i]->toString() : "any");
            }
            if (variadicElem) {
                if (!args.empty()) oss << ", ";
                oss << "..." << variadicElem->toString();
            }
            oss << ") -> " << (returnType ? returnType->toString() : "any");
            return oss.str();
        }
        case TypeAnnotKind::Optional:
            return (inner ? inner->toString() : "any") + "?";
    }
    return "any";
}

std::string Pattern::toString() const {
    switch (kind) {
        case PatternKind::Wildcard:
            return "_";
        case PatternKind::Binding:
            return name;
        case PatternKind::Literal: {
            std::ostringstream oss;
            switch (literalKind) {
                case LiteralKind::Null:   return "null";
                case LiteralKind::Bool:   return boolValue ? "true" : "false";
                case LiteralKind::Int:    oss << intValue; return oss.str();
                case LiteralKind::Float:  oss << floatValue; return oss.str();
                case LiteralKind::String: return "\"" + stringValue + "\"";
            }
            return "null";
        }
        case PatternKind::EnumVariant:
            return name + "." + variant;
        case PatternKind::Tuple: {
            std::ostringstream oss;
            oss << "(";
            for (std::size_t i = 0; i < elements.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << (elements[i] ? elements[i]->toString() : "_");
            }
            if (elements.size() == 1) oss << ",";
            oss << ")";
            return oss.str();
        }
        case PatternKind::Array: {
            std::ostringstream oss;
            oss << "[";
            for (std::size_t i = 0; i < elements.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << (elements[i] ? elements[i]->toString() : "_");
            }
            oss << "]";
            return oss.str();
        }
        case PatternKind::Struct:
        case PatternKind::Dict: {
            std::ostringstream oss;
            if (!name.empty()) oss << name << " ";
            oss << "{ ";
            for (std::size_t i = 0; i < fields.size(); ++i) {
                if (i > 0) oss << ", ";
                oss << fields[i].name;
                if (fields[i].pattern &&
                    !(fields[i].pattern->kind == PatternKind::Binding &&
                      fields[i].pattern->name == fields[i].name)) {
                    oss << ": " << fields[i].pattern->toString();
                }
            }
            oss << " }";
            return oss.str();
        }
        case PatternKind::Or: {
            std::ostringstream oss;
            for (std::size_t i = 0; i < elements.size(); ++i) {
                if (i > 0) oss << " | ";
                oss << (elements[i] ? elements[i]->toString() : "_");
            }
            return oss.str();
        }
    }
    return "_";
}

std::string TupleExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent) << "Tuple[" << elements.size() << "]\n";
    for (const auto& elem : elements) {
        if (elem) {
            if (isDepthExceeded(next, maxDepth)) {
                oss << truncatedLine(next, maxDepth);
                break;
            }
            oss << elem->dump(next, maxDepth);
        }
    }
    return oss.str();
}

std::string StructInitExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent) << "StructInit(" << typeName << ")\n";
    for (const auto& f : fields) {
        if (isDepthExceeded(next, maxDepth)) {
            oss << truncatedLine(next, maxDepth);
            break;
        }
        oss << indentStr(next) << f.name << ":\n";
        if (f.value) oss << f.value->dump(safeNextIndent(next), maxDepth);
    }
    return oss.str();
}

std::string OptionalChainExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent) << "OptionalChain(";
    if (isIndex) oss << "[]";
    else if (isCall) oss << "()";
    else oss << "." << memberName;
    oss << ")\n";
    if (target) oss << target->dump(next, maxDepth);
    if (index) oss << index->dump(next, maxDepth);
    for (const auto& a : args) {
        if (a) oss << a->dump(next, maxDepth);
    }
    return oss.str();
}

std::string NullCoalesceExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent) << "NullCoalesce(?\?)\n";
    if (left) oss << left->dump(next, maxDepth);
    if (right) oss << right->dump(next, maxDepth);
    return oss.str();
}

std::string RangeExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent) << "Range(..)\n";
    if (start) oss << start->dump(next, maxDepth);
    if (end) oss << end->dump(next, maxDepth);
    return oss.str();
}

std::string YieldExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    std::ostringstream oss;
    oss << indentStr(indent) << "Yield\n";
    if (value) oss << value->dump(safeNextIndent(indent), maxDepth);
    return oss.str();
}

std::string AwaitExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    std::ostringstream oss;
    oss << indentStr(indent) << "Await\n";
    if (value) oss << value->dump(safeNextIndent(indent), maxDepth);
    return oss.str();
}

std::string TypeTestExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    std::ostringstream oss;
    oss << indentStr(indent) << "TypeTest(is "
        << (typeAnnot ? typeAnnot->toString() : "any") << ")\n";
    if (target) oss << target->dump(safeNextIndent(indent), maxDepth);
    return oss.str();
}

std::string CastExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    std::ostringstream oss;
    oss << indentStr(indent) << "Cast(as "
        << (typeAnnot ? typeAnnot->toString() : "any") << ")\n";
    if (target) oss << target->dump(safeNextIndent(indent), maxDepth);
    return oss.str();
}

std::string MatchExpr::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent) << "Match\n";
    if (subject) oss << subject->dump(next, maxDepth);
    for (const auto& arm : arms) {
        if (isDepthExceeded(next, maxDepth)) {
            oss << truncatedLine(next, maxDepth);
            break;
        }
        oss << indentStr(next) << "Arm("
            << (arm.pattern ? arm.pattern->toString() : "_") << ")\n";
        if (arm.guard) oss << arm.guard->dump(safeNextIndent(next), maxDepth);
        if (arm.bodyExpr) oss << arm.bodyExpr->dump(safeNextIndent(next), maxDepth);
        if (arm.bodyBlock) oss << arm.bodyBlock->dump(safeNextIndent(next), maxDepth);
    }
    return oss.str();
}

std::string DestructureVarStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    std::ostringstream oss;
    oss << indentStr(indent);
    if (visibility == Visibility::Export) oss << "export ";
    else if (visibility == Visibility::Private) oss << "private ";
    oss << (isConst ? "ConstDestructure(" : "VarDestructure(")
        << (pattern ? pattern->toString() : "_") << ")\n";
    if (initializer) oss << initializer->dump(safeNextIndent(indent), maxDepth);
    return oss.str();
}

std::string StructDeclStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent);
    if (visibility == Visibility::Export) oss << "export ";
    else if (visibility == Visibility::Private) oss << "private ";
    oss << "StructDecl(" << name;
    if (!interfaces.empty()) {
        oss << " : ";
        for (std::size_t i = 0; i < interfaces.size(); ++i) {
            if (i > 0) oss << ", ";
            oss << interfaces[i];
        }
    }
    oss << ")\n";
    for (const auto& f : fields) {
        if (isDepthExceeded(next, maxDepth)) {
            oss << truncatedLine(next, maxDepth);
            return oss.str();
        }
        oss << indentStr(next) << "Field(" << f.name;
        if (f.typeAnnot) oss << ": " << f.typeAnnot->toString();
        oss << ")\n";
        if (f.defaultValue) oss << f.defaultValue->dump(safeNextIndent(next), maxDepth);
    }
    for (const auto& m : methods) {
        if (m) oss << m->dump(next, maxDepth);
    }
    return oss.str();
}

std::string EnumDeclStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    std::ostringstream oss;
    oss << indentStr(indent);
    if (visibility == Visibility::Export) oss << "export ";
    else if (visibility == Visibility::Private) oss << "private ";
    oss << "EnumDecl(" << name << ": ";
    for (std::size_t i = 0; i < variants.size(); ++i) {
        if (i > 0) oss << ", ";
        oss << variants[i].name;
    }
    oss << ")\n";
    return oss.str();
}

std::string InterfaceDeclStmt::dump(int indent, std::size_t maxDepth) const {
    if (isDepthExceeded(indent, maxDepth)) return truncatedLine(indent, maxDepth);
    const int next = safeNextIndent(indent);
    std::ostringstream oss;
    oss << indentStr(indent);
    if (visibility == Visibility::Export) oss << "export ";
    else if (visibility == Visibility::Private) oss << "private ";
    oss << "InterfaceDecl(" << name << ")\n";
    for (const auto& m : methods) {
        if (isDepthExceeded(next, maxDepth)) {
            oss << truncatedLine(next, maxDepth);
            break;
        }
        oss << indentStr(next) << "Method(" << m.name << ")\n";
    }
    return oss.str();
}

} // namespace muz

