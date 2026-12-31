// Semantic analysis: name resolution, type checking, conversion records.
// Contract basis: INFINITY Design Document v0.4 §10.3 (semantic subsystem),
// §27.4 (front end -> LogicalIR must resolve names, types, overloads,
// conversions, compile-time values, and declarations), §29.7 (conversion
// records state category and types; conversions must be explicit in LogicalIR
// even when the source omits a cast), §29.5 (place/value distinction).
#pragma once

#include <string>
#include <unordered_map>
#include <vector>

#include "compiler/diagnostics/diagnostics.hpp"
#include "compiler/frontend/ast.hpp"
#include "compiler/ir/common/type_table.hpp"
#include "compiler/source/source_manager.hpp"

namespace infinity::semantic {

// Value category per Design §29.4.
enum class ValueCategory : std::uint8_t {
    Value,          // ordinary rvalue
    WritablePlace,  // mutable storage location
    ReadOnlyPlace,  // const storage location
};

// Conversion categories for the implemented subset (Design §29.7 list).
enum class ConvKind : std::uint8_t {
    Identity,       // no conversion
    LiteralAdapt,   // integer/float literal adapted to its declared type
    VoidPtrToObjPtr,// void* from Malloc/Realloc assigned to T* (§4.4, §6.2)
    Qualification,  // T* -> const T*
    ExplicitAs,     // `e as T` source-level conversion
    ArrayToPointer, // v0.2: array place decays to its element pointer (§4.4)
};

struct ConvRecord {
    ir::TypeId from;
    ir::TypeId to;
    ConvKind kind;
};

enum class SymbolKind : std::uint8_t {
    Local, Param, Global, Function, BuiltinFunction,
};

struct FuncInfo {
    ir::FunctionId id{ir::FunctionId::Invalid};
    std::string name;
    ir::TypeId returnType;
    std::vector<ir::TypeId> paramTypes;
    std::vector<std::string> paramNames;
    const frontend::FunctionDecl* decl{nullptr};  // null for builtins
    source::SourceSpan span{};
    bool isBuiltin{false};
    // v0.2: `extern "C"` declaration (Design §21.1). Externs have a
    // signature but no body and no parameter symbols.
    bool isExtern{false};
    // v0.3: monomorphized instance of a generic function (Design §16.9).
    // Instances carry the rendered instance name ("Maximum<i32>") for
    // diagnostics and dumps; `decl` is the instantiated clone.
    bool isInstantiation{false};
};

struct VarInfo {
    ir::SymbolId id{ir::SymbolId::Invalid};
    std::string name;
    ir::TypeId type;
    SymbolKind kind;
    bool isConst{false};       // binding immutability (Design §3.2)
    source::SourceSpan span{}; // declaration site
};

// A v0.2 enumerator constant (Design §4.3): nominal enum type plus its
// computed i32-representation value. Enumerators are ordinary identifiers
// (C-family rule) and fold to constants at IR build time.
struct EnumConstInfo {
    ir::TypeId enumType{ir::TypeId::Invalid};
    std::int64_t value{0};
};

// Result of successful semantic analysis. All lookups are keyed by AST node
// pointer (the AST is not a canonical IR; LogicalIR re-keys everything to
// SymbolId/TypeId per Design §29).
struct AnalysisResult {
    // Per expression node: checked type.
    std::unordered_map<const frontend::AstNode*, ir::TypeId> nodeTypes;
    // Per expression node: value category.
    std::unordered_map<const frontend::AstNode*, ValueCategory> nodeCategories;
    // Per identifier-like node: resolved symbol.
    std::unordered_map<const frontend::AstNode*, ir::SymbolId> resolvedSymbols;
    // Per declaration node (VarDecl/GlobalVarDecl/ParamDecl): its VarInfo.
    std::unordered_map<const frontend::AstNode*, VarInfo> declaredVars;
    // Per expression node: conversion applied to its value (§29.7).
    std::unordered_map<const frontend::AstNode*, ConvRecord> conversions;
    // Resolved function per Call node.
    std::unordered_map<const frontend::AstNode*, ir::FunctionId> resolvedCalls;
    // Function table including builtins (Malloc/Realloc/Free, §6.2).
    std::vector<FuncInfo> functions;
    ir::FunctionId mainId{ir::FunctionId::Invalid};

    // ---- v0.2 composites and literals (additive; docs/decisions.md) ----
    // Composite type names (struct/union/enum tags; separate namespace,
    // recorded decision): name -> TypeId.
    std::unordered_map<std::string, ir::TypeId> declaredTypes;
    // Per StructDecl/UnionDecl/EnumDecl node: its TypeId.
    std::unordered_map<const frontend::AstNode*, ir::TypeId> declaredTypeIds;
    // Enumerator constants by name (ordinary identifier namespace).
    std::unordered_map<std::string, EnumConstInfo> enumConstants;
    // String-literal data as synthesized const global symbols: order of
    // first use, deterministic. Bytes are the decoded literal content
    // WITHOUT the terminating NUL (the u8[len+1] type adds it).
    std::vector<std::pair<ir::SymbolId, std::string>> stringData;
    // StrLit node -> its synthesized const-global symbol (the expression
    // is a decay of that global, conversions carry ArrayToPointer).
    std::unordered_map<const frontend::AstNode*, ir::SymbolId> stringSymbols;

    // ---- v0.3 advanced type system (additive; docs/decisions.md) ----
    // Transparent type aliases by ordinary name (Design §16.8): name ->
    // the aliased TypeId (no new identity).
    std::unordered_map<std::string, ir::TypeId> typeAliases;
    // Distinct types by ordinary name (Design §16.8): name -> the nominal
    // Distinct TypeId declared over its representation.
    std::unordered_map<std::string, ir::TypeId> distinctTypes;
    // Ident expression used as a FUNCTION VALUE (`&f`, an overload-set
    // reference, or a fn-ptr call target): node -> referenced function.
    // Address-of on such a node produces a function-pointer value typed
    // with the function's signature; a bare Ident of function type in call
    // position resolves to the sole overload candidate.
    std::unordered_map<const frontend::AstNode*, ir::FunctionId> functionValues;

    [[nodiscard]] const FuncInfo* findFunction(ir::FunctionId) const;
    [[nodiscard]] const FuncInfo* findBuiltin(const std::string&) const;
};

// Analyzes one translation unit. Returns a result when analysis completed
// (even with recoverable diagnostics); returns nullptr when analysis could
// not produce a usable program.
[[nodiscard]] std::unique_ptr<AnalysisResult> analyze(
    const frontend::TranslationUnit&, ir::TypeTable&, const source::SourceManager&,
    diag::DiagnosticEngine&);

}  // namespace infinity::semantic
