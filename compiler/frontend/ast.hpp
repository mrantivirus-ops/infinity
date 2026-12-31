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
#include <optional>
#include <string>
#include <vector>

#include "compiler/frontend/token.hpp"
#include "compiler/ir/common/type_table.hpp"

namespace infinity::frontend {

struct AstNode;

// A type as spelled in source, resolved later by semantic analysis.
// v0.2: a type reference is either a primitive (`u8`, ...), an elaborated
// composite reference (`struct N` / `union N` / `enum N`; recorded v0.2
// decision: bare-name type references are deferred with `type` aliases,
// Design §16/§25 Phase 3), or `auto`. Postfix `*` depth applies uniformly.
// v0.3: additionally a bare NAMED reference (type alias, distinct type,
// or generic instance, Design §16.8/§16.9 proposals) optionally carrying
// explicit type arguments (`Box<i32>`), or a function-pointer type
// `ret(*)(params)` (Design §16.10; recorded v0.3 proposal: the C-family
// postfix spelling). Named references resolve only to `type`/`distinct
// declarations and generic instances; bare struct/union/enum tags still
// require the elaborated form (recorded in docs/decisions.md).
enum class CompositeRef : std::uint8_t { Struct, Union, Enum };

struct AstTypeRef {
    source::SourceSpan span{};
    bool isAuto{false};      // `auto` inference specifier (§3.2, PROPOSED)
    bool isConst{false};     // leading `const` on the declaration
    bool isConstPointer{false};  // `const T*` pointee const
    ir::PrimKind prim{ir::PrimKind::Void};
    std::uint8_t pointerDepth{0};  // postfix `*` count (§1.2 LOCKED)
    bool isCompositeRef{false};    // elaborated composite type reference
    CompositeRef compositeKind{CompositeRef::Struct};
    std::string compositeName;
    // v0.3 named reference (`UserID`, `Box<i32>`): Design §16.8/§16.9.
    // isNamed carries the spelled name; typeArgs holds the explicit type
    // arguments when present (empty for a plain alias reference).
    bool isNamed{false};
    std::string namedName{};
    std::vector<AstTypeRef> typeArgs{};
    // v0.3 function-pointer type `ret(*)(params)` (Design §16.10): the
    // return type is carried by this same ref (prim/composite/named parts
    // and its own pointerDepth); fnParamTypes holds the parameter refs.
    // pointerDepth of the OUTER ref must be 0 (the `(*)` is the pointer);
    // `const` on a function-pointer type is a v0.3 diagnostic (recorded).
    bool isFnPtr{false};
    std::vector<AstTypeRef> fnParamTypes{};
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
    // v0.2 systems foundation (Design §4.3, §21.1, §14.1)
    StructDecl, UnionDecl, EnumDecl, ExternFnDecl,
    Member,      // `base.name` field access (recorded v0.2 decision; `->`
                 // deferred, `(*p).x` is the pointer form)
    StrLit, CharLit,
    // v0.3 advanced type system (Design §16.8): transparent alias and
    // nominal distinct type declarations (recorded as proposals).
    TypeAliasDecl, DistinctTypeDecl,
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
    // FunctionDecl | GlobalVarDecl | StructDecl | UnionDecl | EnumDecl |
    // ExternFnDecl
    std::vector<std::unique_ptr<AstNode>> decls;
};

struct ParamDecl : AstNode {
    AstTypeRef type;
    std::string name;
    source::SourceSpan nameSpan{};
    // Postfix array declarator dims (`i32 m[4][4]`); v0.2 rejects them on
    // parameters (semantic diagnostic: use a pointer type), recorded in
    // docs/decisions.md.
    std::vector<std::uint64_t> arrayDims;
};

struct FunctionDecl : AstNode {
    AstTypeRef returnType;
    std::string name;
    source::SourceSpan nameSpan{};
    std::vector<ParamDecl> params;
    std::unique_ptr<AstNode> body;  // Block
    // v0.3 generic function (Design §16.9, PROPOSED; monomorphization is
    // the documented recommended default): type parameter names in
    // source order; empty = non-generic. Generic declarations are
    // expanded into concrete instances before semantic analysis proper
    // (compiler/semantic/generics.hpp; recorded in docs/decisions.md).
    std::vector<std::string> genericParams;
};

struct GlobalVarDecl : AstNode {
    AstTypeRef type;
    std::string name;
    source::SourceSpan nameSpan{};
    std::vector<std::uint64_t> arrayDims;  // postfix declarator dims
    std::unique_ptr<AstNode> init;  // may be null (zero-initialized)
};

// One field of a struct/union: type, name, optional postfix array dims.
struct FieldDecl {
    AstTypeRef type;
    std::string name;
    source::SourceSpan nameSpan{};
    std::vector<std::uint64_t> arrayDims;
    source::SourceSpan span{};
};

struct StructDecl : AstNode {
    std::string name;
    source::SourceSpan nameSpan{};
    std::vector<FieldDecl> fields;
    // v0.3 generic struct type parameters (Design §16.9, PROPOSED);
    // expanded into concrete instantiations before semantic analysis.
    std::vector<std::string> genericParams;
};

struct UnionDecl : AstNode {
    std::string name;
    source::SourceSpan nameSpan{};
    std::vector<FieldDecl> fields;
};

struct EnumeratorDecl {
    std::string name;
    source::SourceSpan span{};
    // Explicit `= <integer literal>` value; absent when auto-numbered.
    std::optional<std::uint64_t> explicitValue;
};

struct EnumDecl : AstNode {
    std::string name;
    source::SourceSpan nameSpan{};
    std::vector<EnumeratorDecl> enumerators;
};

// `extern "C" ret name(params);` (Design §21.1; the exact declaration
// syntax is PROPOSED — this is the implemented proposal). v0.2 supports
// the "C" convention only; any other convention string is a diagnostic.
struct ExternFnDecl : AstNode {
    std::string convention{"C"};
    AstTypeRef returnType;
    std::string name;
    source::SourceSpan nameSpan{};
    std::vector<ParamDecl> params;
};

// v0.3 `type N = T;` (Design §16.8): transparent alias. `T` may be any
// type reference including named/generic-instance/function-pointer
// forms; the alias resolves to the aliased TypeId with no new identity.
struct TypeAliasDecl : AstNode {
    std::string name;
    source::SourceSpan nameSpan{};
    AstTypeRef target;
};

// v0.3 `distinct type N = T;` (Design §16.8): new nominal identity over the
// representation `T`. Conversions between the distinct type and `T` are
// explicit (`as`) in both directions; the layout equals `T`'s layout.
struct DistinctTypeDecl : AstNode {
    std::string name;
    source::SourceSpan nameSpan{};
    AstTypeRef target;
};

struct Block : AstNode {
    std::vector<std::unique_ptr<AstNode>> statements;
};

struct VarDecl : AstNode {
    AstTypeRef type;
    std::string name;
    source::SourceSpan nameSpan{};
    std::vector<std::uint64_t> arrayDims;  // postfix declarator dims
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
// v0.2 text/byte literals (Design §14.1 deferred set). Typing decisions
// recorded in docs/decisions.md: StrLit is `u8*` to immutable
// NUL-terminated static bytes; CharLit is a `u8` byte value.
struct StrLit : AstNode { std::string value; };
struct CharLit : AstNode { std::uint64_t value{0}; };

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
    // Callee expression: an Ident for direct function calls (resolved by
    // name against the overload set), or any expression of function-
    // pointer type for an indirect call (v0.3, Design §16.10: `p(args)`,
    // `(*p)(args)`).
    std::unique_ptr<AstNode> callee;
    std::vector<std::unique_ptr<AstNode>> args;
    // v0.3 explicit instantiation type arguments `Name<i32>(args)`
    // (Design §16.9). Empty for ordinary and deduction-resolved calls.
    std::vector<AstTypeRef> explicitTypeArgs;
};

struct Index : AstNode {
    std::unique_ptr<AstNode> base;
    std::unique_ptr<AstNode> index;
};

// `base.name` field access (v0.2). On a pointer, `(*p).x` is the spelled
// form; the `->` operator is deferred (not a documented proposal).
struct Member : AstNode {
    std::unique_ptr<AstNode> base;
    std::string member;
    source::SourceSpan memberSpan{};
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
