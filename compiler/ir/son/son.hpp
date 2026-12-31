// SoN: Effect-Typed Sea of Nodes.
// Contract basis: INFINITY Design Document v0.4 §8.1/§31 (stage 3). SoN is a
// dependency-oriented graph with distinct data edges, control edges, and
// typed effect-token edges (§31.4: these dependency kinds must not be merged
// into one untyped edge). Effect domains per §31.5. Token flow per §31.6: a
// read depends on the current memory-state token but does not advance it; a
// write consumes and produces; merges are explicit; loops use loop-carried
// effect merge nodes. Invariants: §31.14.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "compiler/diagnostics/diagnostics.hpp"
#include "compiler/ir/common/ids.hpp"
#include "compiler/ir/common/type_table.hpp"
#include "compiler/ir/hir/hir.hpp"
#include "compiler/source/source_manager.hpp"

namespace infinity::ir::son {

// Effect domains (§31.5). World conflicts with all; MemUnknown conflicts
// with every memory domain. The v0.1 subset uses Mem, Allocation, External,
// and World; the remaining domains are declared for completeness.
enum class EffectDomain : std::uint8_t {
    Mem, MemUnknown, Allocation, IO, Volatile, Atomic, Sync,
    External, Exception, Coroutine, Task, FPEnv, World,
    DomainCount,
};

enum class SOp : std::uint16_t {
    // Graph structure
    Start,        // function entry: initial control + initial tokens
    End,          // function exit
    Region,       // control merge (§31.4 projections/merges)
    If,          // control-producing branch; projections below
    IfTrue, IfFalse,
    LoopStart,   // loop-carried control merge
    // Values
    Const,        // typed literal
    Param,
    GlobalAddr,   // address of a global symbol (data computation, not memory)
    Alloca,       // address of a local slot (data computation; the accesses,
                  // not the address, carry the memory effect; additive wave-1
                  // decision, docs/decisions.md "SoN Alloca" row)
    // Data computation (pure)
    Add, Sub, Mul, Div, Rem, BitAnd, BitOr, BitXor, Shl, Shr,
    Neg, Not, BitNot,
    Cmp, Cast, PtrOffset, PtrDiff,
    MemberAddr,   // v0.2: address of a struct/union field (§4.3); data[0]
                  // is the struct pointer, intImm is the member index, the
                  // result is a pointer to the member type. Pure address
                  // computation (§31.7: the accesses, not the address,
                  // carry the memory effect).
    FnAddr,       // v0.3: address of a named function as a value (§16.10).
                  // callee is set; the result type is the function-pointer
                  // type. Pure data computation: code identity, no memory
                  // access, no effect-token edge (same class as GlobalAddr).
    // Value merges (§31.6)
    Phi,          // value merge at control merges
    // Memory (§31.7)
    Load, Store,  // Store records base/address, size, alignment, domain
    // Calls (§31.8). A direct call sets callee; an indirect call through a
    // function-pointer value (v0.3, §16.10) leaves callee Invalid and
    // passes the target value as data[0]. Both forms conservatively
    // consume+advance Mem, Allocation, and External (§31.8).
    Call,
    // Effect merges (§31.6): loop-carried effect-phi per domain
    EffectPhi,
    // Control terminators
    Return,
};

struct SNode {
    SOp op{SOp::Start};
    ir::NodeId id{ir::NodeId::Invalid};
    // Data inputs (typed value edges, §31.3). Variable arity for calls.
    std::vector<ir::NodeId> data;
    // Control input (§31.4). Valid for control-dependent nodes.
    ir::NodeId control{ir::NodeId::Invalid};
    // Effect token inputs/outputs indexed by EffectDomain (§31.5/§31.6).
    ir::NodeId effectIn[static_cast<std::size_t>(EffectDomain::DomainCount)] = {};
    ir::NodeId effectOut[static_cast<std::size_t>(EffectDomain::DomainCount)] = {};
    // Phi/Region/EffectPhi merge inputs (control predecessors' contributions).
    std::vector<ir::NodeId> mergeInputs;
    ir::TypeId type{ir::TypeId::Invalid};
    ir::FunctionId callee{ir::FunctionId::Invalid};
    ir::SymbolId symbol{ir::SymbolId::Invalid};
    std::int64_t intImm{0};
    double floatImm{0.0};
    std::uint8_t cmpKind{0};           // CmpKind from HIR
    std::uint8_t castConvKind{0};      // semantic::ConvKind carried over (§29.7)
    std::uint32_t accessSize{0};       // memory op byte size (§31.7)
    std::uint32_t accessAlign{0};      // memory op alignment (§31.7)
    EffectDomain domain{EffectDomain::Mem};  // primary effect domain
    source::SourceSpan span{};
};

struct SGraph {
    std::vector<SNode> nodes;   // NodeId indexes this vector (1-based)
    ir::NodeId start{ir::NodeId::Invalid};
    // Per-function graph; the module holds one graph per function.
};

struct SoNModule {
    std::vector<std::pair<ir::FunctionId, SGraph>> functions;
    std::vector<std::pair<ir::SymbolId, ir::TypeId>> globals;
    // v0.2 string-literal data backing the synthesized const-global
    // symbols; same content and order as the HIR module's stringData.
    std::vector<std::pair<ir::SymbolId, std::string>> stringData;
};

// HIR -> SoN lowering (§27.6: convert structured control into graph control
// and introduce typed effect-token dependencies). Short-circuit And/Or become
// control-dependent diamonds (If + Region + Phi) per §31.4.
[[nodiscard]] std::unique_ptr<SoNModule> lowerToSoN(const hir::HModule&,
                                                    const semantic::AnalysisResult&,
                                                    ir::TypeTable&,
                                                    diag::DiagnosticEngine&);

// Deterministic textual dump (§28.6) in the §32.15 style: nodes in stable
// id order with control/control-projection/effect edges and types.
[[nodiscard]] std::string dump(const SoNModule&, const ir::TypeTable&);

// Verifier (§28.5, §31.14): data edges reference valid producer outputs and
// type-check; effect edges connect compatible domains; every effectful node
// declares its effects or uses World conservatively; control projections are
// valid; merges have compatible inputs; cycles occur only through recognized
// loop-carried merge structures (LoopStart/Phi/EffectPhi); pure nodes never
// depend on effect nodes; provenance retained.
[[nodiscard]] logical::VerificationResult verify(const SoNModule&,
                                                 const ir::TypeTable&,
                                                 const semantic::AnalysisResult&);

[[nodiscard]] logical::VerificationResult verifyPassTransition(const hir::HModule& input,
                                                               const SoNModule& output);

}  // namespace infinity::ir::son
