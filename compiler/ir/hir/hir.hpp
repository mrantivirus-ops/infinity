// HIR: typed, region-based, structured-control-flow IR.
// Contract basis: INFINITY Design Document v0.4 §8.1/§30 (stage 2). HIR is
// typed operations with results, explicit operand lists, nested regions,
// SSA values, structured `hir.if`/`hir.loop` operations, and per-operation
// effect summaries. It is SSA-like without a flattened global CFG.
// Representation choice recorded in docs/decisions.md: mutable source
// variables are modeled as explicit memory slots (Alloca/Load/Store), which
// Design §30.5 permits, so loop-carried SSA value sets are empty in v0.1.
// Invariants: §30.10. No target registers, stack offsets, or encoded opcodes.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "compiler/diagnostics/diagnostics.hpp"
#include "compiler/ir/common/ids.hpp"
#include "compiler/ir/common/type_table.hpp"
#include "compiler/ir/logical/logical_ir.hpp"
#include "compiler/source/source_manager.hpp"

namespace infinity::ir::hir {

// Effect summary (§30.7). Descriptive; the explicit effect-token graph
// appears in SoN, not here.
enum class Effect : std::uint8_t {
    Pure,
    Reads,
    Writes,
    Allocates,
    Frees,
    Calls,   // may read+write memory and call onward (§30.7 conservative rule)
};

enum class HOpcode : std::uint16_t {
    // Constants and inputs
    ConstInt, ConstFloat, ConstBool, ConstNull, Param, GlobalRef,
    // Memory (§30.3)
    Alloca,   // local slot
    Load, Store,
    // Arithmetic (wrapping semantics recorded per §32.7 and
    // docs/decisions.md)
    Add, Sub, Mul, Div, Rem, BitAnd, BitOr, BitXor, Shl, Shr,
    Neg, Not, BitNot,
    // Comparisons and conversions
    Cmp,
    Cast,     // conversion node carrying the LogicalIR record (§29.7)
    PtrOffset,  // element-scaled pointer arithmetic (byte scaling resolved
                // before MIR per §32.9)
    PtrDiff,
    // v0.2: address of a struct/union field (§4.3). operands[0] is a
    // pointer to the struct; intImm is the member index; the result is a
    // pointer to the member type. Pure address computation.
    MemberAddr,
    // Calls (§30.8: resolved callee FunctionId, semantic signature). A
    // direct call sets `callee`; an indirect call through a function-
    // pointer value (v0.3, §16.10) leaves callee Invalid and passes the
    // target value as operands[0].
    Call,
    // v0.3: address of a named function as a value (§16.10). callee is
    // set; the result is a value of the function-pointer type. Pure
    // address computation (code identity, no memory access).
    FnAddr,
    // Structured control (§30.4)
    If,       // regions: then (regionA), else (regionB, optional)
    Loop,     // regions: body (regionA), latch (regionB, optional) —
              // the for-step latch: the body fall-through and every
              // hir.continue flow into it, and only the latch's exit is
              // the back edge, so the step runs on both paths (§30.4).
};

enum class CmpKind : std::uint8_t { Eq, Ne, Lt, Le, Gt, Ge };

enum class TermKind : std::uint8_t { Yield, Return, Break, Continue };

struct HInstr {
    HOpcode opcode{HOpcode::ConstInt};
    ir::ValueId result{ir::ValueId::Invalid};  // Invalid when op has no result
    std::vector<ir::ValueId> operands;
    ir::TypeId type{ir::TypeId::Invalid};      // result type where applicable
    std::int64_t intImm{0};
    double floatImm{0.0};
    bool boolImm{false};
    CmpKind cmpKind{CmpKind::Eq};
    Effect effect{Effect::Pure};
    ir::FunctionId callee{ir::FunctionId::Invalid};
    ir::SymbolId symbol{ir::SymbolId::Invalid};
    ir::TypeId storeType{ir::TypeId::Invalid};  // loaded/stored value type
    ir::RegionId regionA{ir::RegionId::Invalid};  // then/body region of If/Loop
    // else region of If; latch (for-step) region of Loop. Both optional.
    ir::RegionId regionB{ir::RegionId::Invalid};
    source::SourceSpan span{};
};

struct HTerm {
    TermKind kind{TermKind::Yield};
    std::vector<ir::ValueId> values;  // yielded/returned values
    source::SourceSpan span{};
};

// A region: entry parameters (empty in the v0.1 subset; kept per §30.2),
// ordered operations, one terminator (§30.2).
struct HRegion {
    ir::RegionId id{ir::RegionId::Invalid};
    std::vector<std::pair<ir::ValueId, ir::TypeId>> params;
    std::vector<HInstr> ops;
    HTerm term;
};

struct HFunction {
    ir::FunctionId function{ir::FunctionId::Invalid};
    std::string name;
    std::vector<std::pair<ir::ValueId, ir::TypeId>> params;
    ir::TypeId returnType{ir::TypeId::Invalid};
    std::vector<HRegion> regions;  // index 0 is the function body region
    source::SourceSpan span{};
};

struct HModule {
    std::vector<HFunction> functions;
    std::vector<std::pair<ir::SymbolId, ir::TypeId>> globals;  // symbol + type
    // v0.2 string-literal data backing the synthesized const-global
    // symbols (docs/decisions.md v0.2): same content and order as the
    // LogicalIR module's stringData.
    std::vector<std::pair<ir::SymbolId, std::string>> stringData;
};

// LogicalIR -> HIR lowering (§27.6).
[[nodiscard]] std::unique_ptr<HModule> lowerToHIR(const logical::LogicalModule&,
                                                  const semantic::AnalysisResult&,
                                                  ir::TypeTable&,
                                                  diag::DiagnosticEngine&);

// Deterministic textual dump (§28.6) in the documented example style (§32.15):
// `func @name(%p: i32) -> i32 { ... hir.if ... hir.yield ... }`.
[[nodiscard]] std::string dump(const HModule&, const ir::TypeTable&);

// Verifier (§28.5, §30.10): operand/result types valid; every SSA use refers
// to a definition produced before it in the same region or to a dominating
// region (§30.5 region rules); regions terminate exactly once; non-pure ops
// carry effect summaries; no source-level For/compound-assign constructs
// remain; provenance present.
[[nodiscard]] logical::VerificationResult verify(const HModule&,
                                                 const ir::TypeTable&,
                                                 const semantic::AnalysisResult&);

[[nodiscard]] logical::VerificationResult verifyPassTransition(
    const logical::LogicalModule& input, const HModule& output);

// §28.5 verifier-framework entry points over ir::VerifierContext
// (severity Ice; one report per finding; ALL findings collected). Added
// additively to the tracked contract per the recorded wave-1 decision
// (docs/decisions.md, "Build-system and environment facts"). verifyFunction
// takes the owning module because GlobalRef operations resolve their symbol
// against the module global table.
void verifyModule(const HModule&, const ir::TypeTable&,
                  const semantic::AnalysisResult&, const ir::VerifierContext&);
void verifyFunction(const HModule&, const HFunction&, const ir::TypeTable&,
                    const semantic::AnalysisResult&, const ir::VerifierContext&);

}  // namespace infinity::ir::hir
