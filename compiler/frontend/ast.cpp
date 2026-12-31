// Deterministic AST dump (golden-test surface, Design §12.1).
// Contract: one node per line, indentation by depth (two spaces per level),
// spans rendered as file:line:col through the source manager. The format is
// stable: parser golden tests compare it byte-for-byte.
#include "compiler/frontend/ast.hpp"

#include <cstdio>
#include <string>

#include "compiler/source/source_manager.hpp"

namespace infinity::frontend {
namespace {

void appendIndent(std::string& out, int depth) {
    for (int i = 0; i < depth; ++i) {
        out += "  ";
    }
}

void appendSpan(std::string& out, const source::SourceManager& manager,
                const source::SourceSpan& span) {
    out += source::formatSpan(manager, span);
}

const char* primName(ir::PrimKind prim) noexcept {
    switch (prim) {
        case ir::PrimKind::Void: return "void";
        case ir::PrimKind::Bool: return "bool";
        case ir::PrimKind::I8: return "i8";
        case ir::PrimKind::I16: return "i16";
        case ir::PrimKind::I32: return "i32";
        case ir::PrimKind::I64: return "i64";
        case ir::PrimKind::U8: return "u8";
        case ir::PrimKind::U16: return "u16";
        case ir::PrimKind::U32: return "u32";
        case ir::PrimKind::U64: return "u64";
        case ir::PrimKind::F32: return "f32";
        case ir::PrimKind::F64: return "f64";
        case ir::PrimKind::Size: return "size";
        case ir::PrimKind::Uintptr: return "uintptr";
    }
    return "?prim";
}

const char* radixName(Radix radix) noexcept {
    switch (radix) {
        case Radix::Decimal: return "Decimal";
        case Radix::Hex: return "Hex";
        case Radix::Binary: return "Binary";
    }
    return "?radix";
}

const char* unaryName(UnaryOp op) noexcept {
    switch (op) {
        case UnaryOp::Neg: return "Neg";
        case UnaryOp::Not: return "Not";
        case UnaryOp::BitNot: return "BitNot";
        case UnaryOp::Deref: return "Deref";
        case UnaryOp::AddrOf: return "AddrOf";
    }
    return "?unary";
}

const char* binaryName(BinaryOp op) noexcept {
    switch (op) {
        case BinaryOp::Add: return "Add";
        case BinaryOp::Sub: return "Sub";
        case BinaryOp::Mul: return "Mul";
        case BinaryOp::Div: return "Div";
        case BinaryOp::Rem: return "Rem";
        case BinaryOp::BitAnd: return "BitAnd";
        case BinaryOp::BitOr: return "BitOr";
        case BinaryOp::BitXor: return "BitXor";
        case BinaryOp::Shl: return "Shl";
        case BinaryOp::Shr: return "Shr";
        case BinaryOp::Eq: return "Eq";
        case BinaryOp::Ne: return "Ne";
        case BinaryOp::Lt: return "Lt";
        case BinaryOp::Le: return "Le";
        case BinaryOp::Gt: return "Gt";
        case BinaryOp::Ge: return "Ge";
        case BinaryOp::And: return "And";
        case BinaryOp::Or: return "Or";
    }
    return "?binary";
}

const char* assignName(AssignOp op) noexcept {
    switch (op) {
        case AssignOp::Plain: return "Plain";
        case AssignOp::Add: return "Add";
        case AssignOp::Sub: return "Sub";
        case AssignOp::Mul: return "Mul";
        case AssignOp::Div: return "Div";
        case AssignOp::Rem: return "Rem";
        case AssignOp::BitAnd: return "BitAnd";
        case AssignOp::BitOr: return "BitOr";
        case AssignOp::BitXor: return "BitXor";
        case AssignOp::Shl: return "Shl";
        case AssignOp::Shr: return "Shr";
    }
    return "?assign";
}

// Canonical rendering of a source-level type reference. Unambiguous:
// binding const on pointer types renders as a trailing `const` (`u8* const`),
// pointee const as a leading `const` (`const u8*`), scalar binding const as a
// leading `const` (`const i32`), matching Design §3.2's two distinctions.
// v0.2: composite references render in the elaborated spelling
// (`struct N`, `union N`, `enum N`); postfix declarator dims render as
// `dims=[3,4]` only when present (old dumps stay byte-identical).
// v0.3 (additive): bare named references render by name with their type
// arguments (`Box<i32>`); a function-pointer type renders in the recorded
// source spelling `ret(*)(p1,p2)` — the return carrier (base + type
// arguments + its pointer stars) followed by the parameter list. Const
// decorations never apply to fn-ptr forms (the parser rejects them; recorded).
void appendTypeRef(std::string& out, const AstTypeRef& type) {
    std::string text;
    if (type.isAuto) {
        text = "auto";
    } else if (type.isCompositeRef) {
        switch (type.compositeKind) {
            case CompositeRef::Struct: text = "struct "; break;
            case CompositeRef::Union: text = "union "; break;
            case CompositeRef::Enum: text = "enum "; break;
        }
        text += type.compositeName;
    } else if (type.isNamed) {
        text = type.namedName;
        if (!type.typeArgs.empty()) {
            text += '<';
            for (std::size_t i = 0; i < type.typeArgs.size(); ++i) {
                if (i != 0) {
                    text += ',';
                }
                std::string arg;
                appendTypeRef(arg, type.typeArgs[i]);
                text += arg;
            }
            text += '>';
        }
    } else {
        text = primName(type.prim);
    }
    text.append(static_cast<std::size_t>(type.pointerDepth), '*');
    if (type.isFnPtr) {
        text += "(*)(";
        for (std::size_t i = 0; i < type.fnParamTypes.size(); ++i) {
            if (i != 0) {
                text += ',';
            }
            std::string param;
            appendTypeRef(param, type.fnParamTypes[i]);
            text += param;
        }
        text += ')';
        out += text;  // const does not apply to fn-ptr forms (rejected)
        return;
    }
    if (type.isConstPointer) {
        out += "const ";
    }
    out += text;
    // Trailing `const` marks a const binding when pointers are present;
    // without pointers a const binding renders with the leading spelling.
    if (type.isConst && (type.pointerDepth > 0 || type.isAuto)) {
        out += " const";
    } else if (type.isConst) {
        std::string prefixed = "const ";
        prefixed += out;
        out = prefixed;
    }
}

void appendDims(std::string& out, const std::vector<std::uint64_t>& dims) {
    if (dims.empty()) {
        return;
    }
    out += " dims=[";
    for (std::size_t i = 0; i < dims.size(); ++i) {
        if (i != 0) {
            out += ',';
        }
        out += std::to_string(dims[i]);
    }
    out += ']';
}

// v0.3: generic parameter names render `generics=[T,U]`, present only when
// the declaration is generic (old dumps stay byte-identical).
void appendGenericParams(std::string& out, const std::vector<std::string>& names) {
    if (names.empty()) {
        return;
    }
    out += " generics=[";
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (i != 0) {
            out += ',';
        }
        out += names[i];
    }
    out += ']';
}

// v0.3: explicit call type arguments render `typeArgs=[i32,u32]`, present
// only when the call carries them (old dumps stay byte-identical).
void appendTypeArgs(std::string& out, const std::vector<AstTypeRef>& args) {
    if (args.empty()) {
        return;
    }
    out += " typeArgs=[";
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i != 0) {
            out += ',';
        }
        appendTypeRef(out, args[i]);
    }
    out += ']';
}

void dumpNode(std::string& out, const AstNode& node, const source::SourceManager& manager,
              int depth) {
    appendIndent(out, depth);
    switch (node.kind) {
        case AstKind::TranslationUnit: {
            const auto& unit = static_cast<const TranslationUnit&>(node);
            out += "TranslationUnit ";
            appendSpan(out, manager, unit.span);
            out += '\n';
            for (const std::unique_ptr<AstNode>& decl : unit.decls) {
                dumpNode(out, *decl, manager, depth + 1);
            }
            return;
        }
        case AstKind::FunctionDecl: {
            const auto& fn = static_cast<const FunctionDecl&>(node);
            out += "FunctionDecl name=";
            out += fn.name;
            out += " ret=";
            appendTypeRef(out, fn.returnType);
            appendGenericParams(out, fn.genericParams);
            out += ' ';
            appendSpan(out, manager, fn.span);
            out += '\n';
            for (const ParamDecl& param : fn.params) {
                dumpNode(out, param, manager, depth + 1);
            }
            if (fn.body) {
                dumpNode(out, *fn.body, manager, depth + 1);
            }
            return;
        }
        case AstKind::GlobalVarDecl: {
            const auto& var = static_cast<const GlobalVarDecl&>(node);
            out += "GlobalVarDecl name=";
            out += var.name;
            out += " type=";
            appendTypeRef(out, var.type);
            appendDims(out, var.arrayDims);
            out += ' ';
            appendSpan(out, manager, var.span);
            out += '\n';
            if (var.init) {
                dumpNode(out, *var.init, manager, depth + 1);
            }
            return;
        }
        case AstKind::ParamDecl: {
            const auto& param = static_cast<const ParamDecl&>(node);
            out += "ParamDecl name=";
            out += param.name;
            out += " type=";
            appendTypeRef(out, param.type);
            appendDims(out, param.arrayDims);
            out += ' ';
            appendSpan(out, manager, param.span);
            out += '\n';
            return;
        }
        case AstKind::Block: {
            const auto& block = static_cast<const Block&>(node);
            out += "Block ";
            appendSpan(out, manager, block.span);
            out += '\n';
            for (const std::unique_ptr<AstNode>& stmt : block.statements) {
                dumpNode(out, *stmt, manager, depth + 1);
            }
            return;
        }
        case AstKind::VarDecl: {
            const auto& var = static_cast<const VarDecl&>(node);
            out += "VarDecl name=";
            out += var.name;
            out += " type=";
            appendTypeRef(out, var.type);
            appendDims(out, var.arrayDims);
            out += ' ';
            appendSpan(out, manager, var.span);
            out += '\n';
            if (var.init) {
                dumpNode(out, *var.init, manager, depth + 1);
            }
            return;
        }
        case AstKind::If: {
            const auto& ifNode = static_cast<const If&>(node);
            out += "If ";
            appendSpan(out, manager, ifNode.span);
            out += '\n';
            dumpNode(out, *ifNode.condition, manager, depth + 1);
            dumpNode(out, *ifNode.thenBranch, manager, depth + 1);
            if (ifNode.elseBranch) {
                dumpNode(out, *ifNode.elseBranch, manager, depth + 1);
            }
            return;
        }
        case AstKind::While: {
            const auto& whileNode = static_cast<const While&>(node);
            out += "While ";
            appendSpan(out, manager, whileNode.span);
            out += '\n';
            dumpNode(out, *whileNode.condition, manager, depth + 1);
            dumpNode(out, *whileNode.body, manager, depth + 1);
            return;
        }
        case AstKind::For: {
            const auto& forNode = static_cast<const For&>(node);
            out += "For ";
            appendSpan(out, manager, forNode.span);
            out += '\n';
            if (forNode.init) {
                dumpNode(out, *forNode.init, manager, depth + 1);
            }
            if (forNode.condition) {
                dumpNode(out, *forNode.condition, manager, depth + 1);
            }
            if (forNode.step) {
                dumpNode(out, *forNode.step, manager, depth + 1);
            }
            dumpNode(out, *forNode.body, manager, depth + 1);
            return;
        }
        case AstKind::Return: {
            const auto& ret = static_cast<const Return&>(node);
            out += "Return ";
            appendSpan(out, manager, ret.span);
            out += '\n';
            if (ret.value) {
                dumpNode(out, *ret.value, manager, depth + 1);
            }
            return;
        }
        case AstKind::Break: {
            out += "Break ";
            appendSpan(out, manager, node.span);
            out += '\n';
            return;
        }
        case AstKind::Continue: {
            out += "Continue ";
            appendSpan(out, manager, node.span);
            out += '\n';
            return;
        }
        case AstKind::ExprStmt: {
            const auto& stmt = static_cast<const ExprStmt&>(node);
            out += "ExprStmt ";
            appendSpan(out, manager, stmt.span);
            out += '\n';
            dumpNode(out, *stmt.expr, manager, depth + 1);
            return;
        }
        case AstKind::IntLit: {
            const auto& lit = static_cast<const IntLit&>(node);
            out += "IntLit value=";
            out += std::to_string(lit.value);
            out += " radix=";
            out += radixName(lit.radix);
            out += ' ';
            appendSpan(out, manager, lit.span);
            out += '\n';
            return;
        }
        case AstKind::FloatLit: {
            const auto& lit = static_cast<const FloatLit&>(node);
            char buffer[64];
            std::snprintf(buffer, sizeof buffer, "%.17g", lit.value);
            out += "FloatLit value=";
            out += buffer;
            out += ' ';
            appendSpan(out, manager, lit.span);
            out += '\n';
            return;
        }
        case AstKind::BoolLit: {
            const auto& lit = static_cast<const BoolLit&>(node);
            out += "BoolLit value=";
            out += lit.value ? "true" : "false";
            out += ' ';
            appendSpan(out, manager, lit.span);
            out += '\n';
            return;
        }
        case AstKind::NullLit: {
            out += "NullLit ";
            appendSpan(out, manager, node.span);
            out += '\n';
            return;
        }
        case AstKind::Ident: {
            const auto& ident = static_cast<const Ident&>(node);
            out += "Ident name=";
            out += ident.name;
            out += ' ';
            appendSpan(out, manager, ident.span);
            out += '\n';
            return;
        }
        case AstKind::Unary: {
            const auto& unary = static_cast<const Unary&>(node);
            out += "Unary op=";
            out += unaryName(unary.op);
            out += ' ';
            appendSpan(out, manager, unary.span);
            out += '\n';
            dumpNode(out, *unary.operand, manager, depth + 1);
            return;
        }
        case AstKind::Binary: {
            const auto& binary = static_cast<const Binary&>(node);
            out += "Binary op=";
            out += binaryName(binary.op);
            out += ' ';
            appendSpan(out, manager, binary.span);
            out += '\n';
            dumpNode(out, *binary.lhs, manager, depth + 1);
            dumpNode(out, *binary.rhs, manager, depth + 1);
            return;
        }
        case AstKind::Assign: {
            const auto& assign = static_cast<const Assign&>(node);
            out += "Assign ";
            appendSpan(out, manager, assign.span);
            out += '\n';
            dumpNode(out, *assign.target, manager, depth + 1);
            dumpNode(out, *assign.value, manager, depth + 1);
            return;
        }
        case AstKind::CompoundAssign: {
            const auto& assign = static_cast<const CompoundAssign&>(node);
            out += "CompoundAssign op=";
            out += assignName(assign.op);
            out += ' ';
            appendSpan(out, manager, assign.span);
            out += '\n';
            dumpNode(out, *assign.target, manager, depth + 1);
            dumpNode(out, *assign.value, manager, depth + 1);
            return;
        }
        case AstKind::Call: {
            const auto& call = static_cast<const Call&>(node);
            out += "Call";
            appendTypeArgs(out, call.explicitTypeArgs);
            out += ' ';
            appendSpan(out, manager, call.span);
            out += '\n';
            dumpNode(out, *call.callee, manager, depth + 1);
            for (const std::unique_ptr<AstNode>& arg : call.args) {
                dumpNode(out, *arg, manager, depth + 1);
            }
            return;
        }
        case AstKind::Index: {
            const auto& index = static_cast<const Index&>(node);
            out += "Index ";
            appendSpan(out, manager, index.span);
            out += '\n';
            dumpNode(out, *index.base, manager, depth + 1);
            dumpNode(out, *index.index, manager, depth + 1);
            return;
        }
        case AstKind::CastAs: {
            const auto& cast = static_cast<const CastAs&>(node);
            out += "CastAs target=";
            appendTypeRef(out, cast.targetType);
            out += ' ';
            appendSpan(out, manager, cast.span);
            out += '\n';
            dumpNode(out, *cast.operand, manager, depth + 1);
            return;
        }
        case AstKind::Paren: {
            const auto& paren = static_cast<const Paren&>(node);
            out += "Paren ";
            appendSpan(out, manager, paren.span);
            out += '\n';
            dumpNode(out, *paren.inner, manager, depth + 1);
            return;
        }
        case AstKind::StructDecl: {
            const auto& record = static_cast<const StructDecl&>(node);
            out += "StructDecl name=";
            out += record.name;
            appendGenericParams(out, record.genericParams);
            out += ' ';
            appendSpan(out, manager, record.span);
            out += '\n';
            for (const FieldDecl& field : record.fields) {
                appendIndent(out, depth + 1);
                out += "Field name=";
                out += field.name;
                out += " type=";
                appendTypeRef(out, field.type);
                appendDims(out, field.arrayDims);
                out += ' ';
                appendSpan(out, manager, field.span);
                out += '\n';
            }
            return;
        }
        case AstKind::UnionDecl: {
            const auto& record = static_cast<const UnionDecl&>(node);
            out += "UnionDecl name=";
            out += record.name;
            out += ' ';
            appendSpan(out, manager, record.span);
            out += '\n';
            for (const FieldDecl& field : record.fields) {
                appendIndent(out, depth + 1);
                out += "Field name=";
                out += field.name;
                out += " type=";
                appendTypeRef(out, field.type);
                appendDims(out, field.arrayDims);
                out += ' ';
                appendSpan(out, manager, field.span);
                out += '\n';
            }
            return;
        }
        case AstKind::EnumDecl: {
            const auto& enumDecl = static_cast<const EnumDecl&>(node);
            out += "EnumDecl name=";
            out += enumDecl.name;
            out += ' ';
            appendSpan(out, manager, enumDecl.span);
            out += '\n';
            for (const EnumeratorDecl& enumerator : enumDecl.enumerators) {
                appendIndent(out, depth + 1);
                out += "Enumerator name=";
                out += enumerator.name;
                if (enumerator.explicitValue.has_value()) {
                    out += " value=";
                    out += std::to_string(*enumerator.explicitValue);
                }
                out += ' ';
                appendSpan(out, manager, enumerator.span);
                out += '\n';
            }
            return;
        }
        case AstKind::ExternFnDecl: {
            const auto& externFn = static_cast<const ExternFnDecl&>(node);
            out += "ExternFnDecl name=";
            out += externFn.name;
            out += " convention=";
            out += externFn.convention;
            out += " ret=";
            appendTypeRef(out, externFn.returnType);
            out += ' ';
            appendSpan(out, manager, externFn.span);
            out += '\n';
            for (const ParamDecl& param : externFn.params) {
                dumpNode(out, param, manager, depth + 1);
            }
            return;
        }
        case AstKind::Member: {
            const auto& member = static_cast<const Member&>(node);
            out += "Member field=";
            out += member.member;
            out += ' ';
            appendSpan(out, manager, member.span);
            out += '\n';
            dumpNode(out, *member.base, manager, depth + 1);
            return;
        }
        case AstKind::TypeAliasDecl: {
            // v0.3 `type N = T;` (Design §16.8): transparent alias — no IR node.
            const auto& alias = static_cast<const TypeAliasDecl&>(node);
            out += "TypeAliasDecl name=";
            out += alias.name;
            out += " target=";
            appendTypeRef(out, alias.target);
            out += ' ';
            appendSpan(out, manager, alias.span);
            out += '\n';
            return;
        }
        case AstKind::DistinctTypeDecl: {
            // v0.3 `distinct type N = T;` (Design §16.8): nominal identity over
            // the representation `T`.
            const auto& distinct = static_cast<const DistinctTypeDecl&>(node);
            out += "DistinctTypeDecl name=";
            out += distinct.name;
            out += " target=";
            appendTypeRef(out, distinct.target);
            out += ' ';
            appendSpan(out, manager, distinct.span);
            out += '\n';
            return;
        }
        case AstKind::StrLit: {
            const auto& lit = static_cast<const StrLit&>(node);
            out += "StrLit value=";
            out += debugEscapeBytes(lit.value);
            out += ' ';
            appendSpan(out, manager, lit.span);
            out += '\n';
            return;
        }
        case AstKind::CharLit: {
            const auto& lit = static_cast<const CharLit&>(node);
            out += "CharLit value=";
            out += std::to_string(lit.value);
            out += ' ';
            appendSpan(out, manager, lit.span);
            out += '\n';
            return;
        }
    }
    out += "<unknown-node>\n";
}

}  // namespace

std::string dumpAst(const TranslationUnit& unit, const source::SourceManager& manager) {
    std::string out;
    dumpNode(out, unit, manager, 0);
    return out;
}

}  // namespace infinity::frontend
