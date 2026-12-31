// LogicalIR: the first canonical, semantically resolved IR.
// Contract basis: INFINITY Design Document v0.4 §8.1/§29 (stage 1). LogicalIR
// records the resolved semantic program: every identifier refers to a symbol,
// every value expression has a semantic TypeId and value category, every
// implicit conversion is an explicit conversion node, assignment is an
// operation on a place, evaluation order is recorded, and high-level
// constructs are preserved for later stages. Invariants: §29.10. LogicalIR
// contains no target registers, stack offsets, or machine opcodes.
#pragma once

#include <cstdint>
#include <vector>

#include "compiler/diagnostics/diagnostics.hpp"
#include "compiler/ir/common/ids.hpp"
#include "compiler/ir/common/type_table.hpp"
#include "compiler/ir/common/verifier.hpp"
#include "compiler/semantic/semantic.hpp"
#include "compiler/source/source_manager.hpp"

namespace infinity::ir::logical {

// Node opcodes (§29.4 expression model + statement/module model).
enum class LOp : std::uint16_t {
    // Module and declarations
    Module, Function, Param,
    // v0.2 composite and extern declarations (§4.3, §21.1). Member identity
    // lives in the TypeTable; these nodes carry provenance and type identity.
    StructDecl, UnionDecl, EnumDecl,
    ExternFn,     // extern "C" declaration: signature in FuncInfo, no body
    DistinctDecl, // v0.3 distinct type declaration (§16.8): type field is
                  // the nominal Distinct TypeId over its representation.
                  // Type aliases need no node: they are transparent and
                  // fully resolved by semantic analysis (recorded decision).
    // Statements
    VarDecl, GlobalDecl, Assign, ExprStmt, If, While, For,
    Block, Return, Break, Continue,
    // Places and values
    LitInt, LitFloat, LitBool, LitNull,
    SymRead,       // read of a symbol's current value (place -> value)
    AddrOf,        // address of a symbol place
    Deref,         // place through pointer value
    PtrOffset,     // pointer + integer, element-scaled (§4.4)
    PtrDiff,       // pointer - pointer
    Conv,          // explicit conversion record node (§29.7)
    Unary,         // Neg/Not/BitNot on values
    Binary,        // arithmetic/bitwise/comparison on values
    LogicalAnd, LogicalOr,  // short-circuit preserved (§3.4)
    Call,          // resolved call; function field set = direct call,
                  // Invalid + operands[0] = callee value = indirect call
                  // through a function-pointer value (v0.3, §16.10)
    CastAs,         // source-level `as` conversion
    Index,          // language-level indexing (lowered later)
    Member,         // v0.2 `base.field` (§4.3); intImm = member index,
                    // operand[0] = struct/union place
    FnAddr,         // v0.3 address of a named function as a value (§16.10);
                    // function field set, type = the function-pointer type
};

enum class LValueCategory : std::uint8_t { Value, WritablePlace, ReadOnlyPlace };

struct LNode {
    LOp op{LOp::Module};
    ir::TypeId type{ir::TypeId::Invalid};  // semantic type where applicable
    LValueCategory category{LValueCategory::Value};
    ir::SymbolId symbol{ir::SymbolId::Invalid};
    ir::FunctionId function{ir::FunctionId::Invalid};
    std::int64_t intImm{0};
    double floatImm{0.0};
    semantic::ConvKind convKind{semantic::ConvKind::Identity};
    std::vector<ir::NodeId> operands;  // variable arity (blocks, calls, args)
    source::SourceSpan span{};  // provenance (§27.3.6, §29.4)
};

struct LogicalModule {
    std::vector<LNode> nodes;   // NodeId indexes this vector (1-based)
    ir::NodeId root{ir::NodeId::Invalid};  // Module node
    // v0.2 string-literal data backing the synthesized const-global
    // symbols (docs/decisions.md): order of first use, deterministic;
    // bytes are the decoded literal content WITHOUT the terminating NUL
    // (the u8[count+1] global type accounts for it).
    std::vector<std::pair<ir::SymbolId, std::string>> stringData;
};

// Builds LogicalIR from an analyzed translation unit. Reports IrLoweringError
// diagnostics for unresolvable input and returns nullptr in that case.
// v0.3: the input must already be generic-expanded (no generic
// declarations remain; see compiler/semantic/generics.hpp).
[[nodiscard]] std::unique_ptr<LogicalModule> buildLogicalIR(
    const frontend::TranslationUnit&, const semantic::AnalysisResult&,
    ir::TypeTable&, const source::SourceManager&, diag::DiagnosticEngine&);

// Deterministic textual dump (§28.6). One node per line with numeric IDs,
// semantic types, symbol references, and spans.
[[nodiscard]] std::string dump(const LogicalModule&, const ir::TypeTable&);

// Verifier (§28.5, §29.10). Checks: single Module root; every reference is
// a valid prior declaration (symbol/function ids resolve); every typed node
// has a valid TypeId; operands exist and are defined before use in
// construction order; control nesting is legal (Break/Continue only inside
// loops); Call argument count matches the resolved function; no machine-level
// constructs are present. A verifier failure is a compiler defect and is
// reported with the owning node ID and span.
struct VerificationResult { bool ok{false}; std::string reason; };
[[nodiscard]] VerificationResult verify(const LogicalModule&,
                                        const semantic::AnalysisResult&,
                                        const ir::TypeTable&);

// Pass-transition verification (§28.5): verifies the output and checks that
// every function/global in the input has a corresponding node in the output.
[[nodiscard]] VerificationResult verifyPassTransition(const LogicalModule& input,
                                                      const LogicalModule& output);

// §28.5 verifier-framework entry points over the shared VerifierContext
// (severity Ice, DiagCode::IrVerificationFailed). Same invariant set as
// verify() above, but every finding is reported through ctx.fail(); they
// collect all findings and never stop at the first. verifyModule checks the
// whole module; verifyFunction checks one Function node and its subgraph.
void verifyModule(const LogicalModule&, const semantic::AnalysisResult&,
                  const ir::TypeTable&, const ir::VerifierContext&);
void verifyFunction(const LogicalModule&, ir::NodeId functionNode,
                    const semantic::AnalysisResult&, const ir::TypeTable&,
                    const ir::VerifierContext&);

}  // namespace infinity::ir::logical
