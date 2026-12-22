// Source-level AST.
// Contract basis: INFINITY Design Document v0.4 §10.3 (AST subsystem),
// §29.1 (LogicalIR input is the semantically resolved program, so the AST is
// a syntactic input, not an IR), §40.1 (every node carries a source span).
// The v0.1 subset grammar follows the design document's preferred forms:
// type-first declarations without `var`/`let` (LOCKED), postfix pointer
// notation (LOCKED), return-type-first functions (§3.3, PROPOSED),
// C-family control flow (§3.4, PROPOSED). See docs/decisions.md.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "compiler/frontend/token.hpp"
#include "compiler/ir/common/type_table.hpp"

namespace infinity::frontend {

struct AstNode;

// A type as spelled in source, resolved later by semantic analysis.
struct AstTypeRef {
    source::SourceSpan span{};
    bool isAuto{false};      // `auto` inference specifier (§3.2, PROPOSED)
    bool isConst{false};     // leading `const` on the declaration
    bool isConstPointer{false};  // `const T*` pointee const
    ir::PrimKind prim{ir::PrimKind::Void};
    std::uint8_t pointerDepth{0};  // postfix `*` count (§1.2 LOCKED)
};

enum class UnaryOp : std::uint8_t { Neg, Not, BitNot, Deref, AddrOf };

enum class BinaryOp : std::uint8_t {
    Add, Sub, Mul, Div, Rem,
    BitAnd, BitOr, BitXor, Shl, Shr,
    Eq, Ne, Lt, Le, Gt, Ge,
    And, Or,  // short-circuit logical (§3.4)
};

enum class AssignOp : std::uint8_t {
    Plain, Add, Sub, Mul, Div, Rem,
    BitAnd, BitOr, BitXor, Shl, Shr,
};

enum class AstKind : std::uint8_t {
    TranslationUnit, FunctionDecl, GlobalVarDecl, ParamDecl,
    Block, VarDecl, If, While, For,
    Return, Break, Continue, ExprStmt,
    IntLit, FloatLit, BoolLit, NullLit, Ident,
    Unary, Binary, Assign, CompoundAssign, Call, Index, CastAs, Paren,
};

struct AstNode {
    // Virtual destructor: nodes are owned through the base pointer
    // (std::unique_ptr<AstNode> in containers) and destroyed as the
    // derived node; without this the delete is a type mismatch (UB).
    virtual ~AstNode() = default;

    AstKind kind{AstKind::TranslationUnit};
    source::SourceSpan span{};
};

struct TranslationUnit : AstNode {
    std::vector<std::unique_ptr<AstNode>> decls;  // FunctionDecl | GlobalVarDecl
};

struct ParamDecl : AstNode {
    AstTypeRef type;
    std::string name;
    source::SourceSpan nameSpan{};
};

struct FunctionDecl : AstNode {
    AstTypeRef returnType;
    std::string name;
    source::SourceSpan nameSpan{};
    std::vector<ParamDecl> params;
    std::unique_ptr<AstNode> body;  // Block
};

struct GlobalVarDecl : AstNode {
    AstTypeRef type;
    std::string name;
    source::SourceSpan nameSpan{};
    std::unique_ptr<AstNode> init;  // may be null (zero-initialized)
};

struct Block : AstNode {
    std::vector<std::unique_ptr<AstNode>> statements;
};

struct VarDecl : AstNode {
    AstTypeRef type;
    std::string name;
    source::SourceSpan nameSpan{};
    std::unique_ptr<AstNode> init;  // may be null (uninitialized use is a
                                    // documented v0.1 diagnostic, see
                                    // docs/decisions.md)
};

struct If : AstNode {
    std::unique_ptr<AstNode> condition;
    std::unique_ptr<AstNode> thenBranch;  // Block
    std::unique_ptr<AstNode> elseBranch;  // Block or null
};

struct While : AstNode {
    std::unique_ptr<AstNode> condition;
    std::unique_ptr<AstNode> body;  // Block
};

struct For : AstNode {
    std::unique_ptr<AstNode> init;       // VarDecl or null
    std::unique_ptr<AstNode> condition;  // expr or null
    std::unique_ptr<AstNode> step;       // expr or null
    std::unique_ptr<AstNode> body;        // Block
};

struct Return : AstNode {
    std::unique_ptr<AstNode> value;  // may be null for `void`
};

struct Break : AstNode {};
struct Continue : AstNode {};

struct ExprStmt : AstNode {
    std::unique_ptr<AstNode> expr;
};

struct IntLit : AstNode { std::uint64_t value{0}; Radix radix{Radix::Decimal}; };
struct FloatLit : AstNode { double value{0.0}; };
struct BoolLit : AstNode { bool value{false}; };
struct NullLit : AstNode {};  // `null` pointer literal (docs/decisions.md)

struct Ident : AstNode {
    std::string name;
};

struct Unary : AstNode {
    UnaryOp op{UnaryOp::Neg};
    std::unique_ptr<AstNode> operand;
};

struct Binary : AstNode {
    BinaryOp op{BinaryOp::Add};
    std::unique_ptr<AstNode> lhs;
    std::unique_ptr<AstNode> rhs;
};

struct Assign : AstNode {
    std::unique_ptr<AstNode> target;  // place expression
    std::unique_ptr<AstNode> value;
};

struct CompoundAssign : AstNode {
    AssignOp op{AssignOp::Plain};
    std::unique_ptr<AstNode> target;
    std::unique_ptr<AstNode> value;
};

struct Call : AstNode {
    std::unique_ptr<AstNode> callee;  // Ident
    std::vector<std::unique_ptr<AstNode>> args;
};

struct Index : AstNode {
    std::unique_ptr<AstNode> base;
    std::unique_ptr<AstNode> index;
};

struct CastAs : AstNode {
    std::unique_ptr<AstNode> operand;
    AstTypeRef targetType;
};

struct Paren : AstNode {
    std::unique_ptr<AstNode> inner;
};

// Deterministic, stable AST dump for golden tests (§12.1). One node per line,
// indentation by depth, includes spans as file:line:col.
[[nodiscard]] std::string dumpAst(const TranslationUnit&, const source::SourceManager&);

}  // namespace infinity::frontend
