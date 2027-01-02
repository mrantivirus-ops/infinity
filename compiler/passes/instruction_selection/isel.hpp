// Bidirectional instruction selection — the owner-selected algorithm
// (docs/decisions.md "v0.4 milestone", 2027-01-01).
//
// Contract basis: INFINITY Design Document v0.5 §33.16 (instruction-selection
// interface — algorithm deliberately open; the interface and correctness
// contracts are defined, not the internal algorithm), §27.4 (pipeline
// position after target/ABI lowering), §27.6 (MIR -> pre-RA LIR transition),
// §33.2/§33.14 (pre-RA verifier state and invariants), §33.5/§33.10
// (machine operand model; MemOperand base+index+scale+displacement),
// §33.8/§34.5 (instruction descriptors are declarative target data), §27.3.6
// (provenance survives lowering), §28.6 (deterministic dump), §44.4
// (selection contract tests grade the CONTRACT, not the selection
// algorithm), and AGENTS.md (owner-reserved algorithm areas: this component
// implements the owner's RECORDED selection, it never selects a new one).
//
// COMPOSITION (integration-approved architecture; recorded against the
// "v0.4 milestone" ledger entry):
//
//   1. Legalization core. The repository MIR is ABI-neutral; the delegated
//      lowering lir::lowerToLIR (compiler/ir/lir/lir.cpp) IS the documented
//      target-independent legalization — frame objects for alloca slots,
//      byte-offset pointer arithmetic, ABI signature handling, and bodyless
//      (extern) callees. This selector REUSES it as its legalization core:
//      it calls it, never reimplements it, and never modifies lir.cpp /
//      lir.hpp.
//
//   2. Selection passes (the owner's bidirectional selection) run on the
//      legalized pre-RA LModule, per basic block:
//
//        pass 1 (upward): expression trees are built from LIR vreg defs and
//            uses — a node is the LInstr defining a vreg, and its children are
//            the node's single-use vreg operands (multi-use operands and
//            constants are leaves). Every node is annotated bottom-up with
//            the minimum total cost cover chosen from the static pattern
//            table in isel.cpp (the owner's selection data).
//
//        pass 2 (downward): each chosen pattern is applied — instruction
//            sequences are replaced by their cost-optimal forms, preserving
//            semantics exactly, keeping spans (from the original
//            instructions), the result-vreg identity of every surviving
//            value, the deterministic instruction order, and the output
//            inside the verified LOp vocabulary so lir::verifyPreRA passes.
//
//   3. Output contract (§33.16). The selector runs lir::verifyPreRA on its
//      own output and fails closed through the diagnostic engine — a rewrite
//      that would leave the verified vocabulary or change observable
//      behavior is forbidden and never emitted.
//
// PATTERN-TABLE SURFACE (the static table in isel.cpp records each
// alternative's x86_64-sysv-elf encoding-byte basis, per the recorded
// decision that the pattern table carries real alternatives):
//
//   (a) add/sub/and/or/xor with an immediate produced by a single-use
//       MovImm: fold the immediate into the operation when representable as
//       imm32 — the imm8 class is a distinct table alternative — versus
//       keeping the materialized register.
//   (b) multiply by a small constant via MovImm: imul reg,imm32 versus a
//       shift decomposition when the constant is a power of two (the
//       sum-of-two-powers-of-two lea alternative is UNAVAILABLE in this
//       vocabulary — the LOp set has no Lea op and AdrAdd is the
//       address+immediate form, so the direct rule applies; recorded in
//       the table as listed-unavailable).
//   (c) single-use AdrAdd(x, const) feeding a Load/Store address: fold the
//       constant into the memory operand displacement (MemOperand.byteOffset)
//       versus keeping the explicit address add.
//   (d) single-use AdrAdd(x, y) feeding Load/Store: fold into a MemOperand
//       base+index with scale 1 (the delegated lowering emits the dynamic
//       byte-offset form as Add(base, offset) on the GPR64 address class;
//       the fold covers that form).
//   (e) MovImm of 0/1 used by Cmp-related consumers: TEST-form cost note
//       versus CMP (the documented cost difference is in the table).
//   (f) Mov between same-family registers: cost 0 — a move-coalescing
//       opportunity marked in the table for the IRC allocator (the
//       coalescing rewrite belongs to register allocation, not selection).
//   (g) sign/zero-extension folding: Sext/Zext of a single-use narrow Load
//       result versus a separate extension (the folded form notes the load
//       width).
//
// VOCABULARY BOUNDARY (the statement the contract test's single opcode-level
// immediate-form assertion defers to — tests/unit/isel_test.cpp,
// isel_immediate_form_preference): every rewrite must stay inside the
// verified LOp vocabulary so lir::verifyPreRA still passes (lir.cpp checks
// every operand against its §33.8 descriptor slots). On the reference
// profile (x86_64-sysv-elf, compiler/target/target_model.cpp) the
// immediate-width rewrites of (a) and (b) are NOT representable in that
// vocabulary: the Add/Sub/And/Or/Xor/Mul descriptors carry two Reg slots, so
// an immediate operand in the right-hand slot is rejected by the pre-RA
// verifier. The integrated encoder's binary-int path (encodeBinaryInt/
// encodeMul) DOES carry an immediate form for finalization-generated shapes
// (frame adjustment, folded constants); the DORMANCY here is
// descriptor-driven — rightHandSlotAcceptsImmediate queries the §33.8 slot
// table at runtime and returns false for this profile's two-Reg descriptors,
// so the rewrites never fire through the selection path. The pattern table
// therefore records those alternatives with their real byte costs, and
// their applicability predicates — which query the target's instruction
// descriptors at runtime — keep them dormant on this profile: the DIRECT
// RULE applies (no rewrite; the MovImm materialization and the
// register-form operation are kept). The same boundary statement covers
// (e) (the LOp vocabulary exposes no flags-test op; the Cmp descriptor
// carries the relation with its §33.12 test/setcc materialization at final
// encoding), the lea alternative of (b) (no Lea op in the vocabulary;
// AdrAdd is the address+immediate form), and (g) (Load carries no extension
// attribute, so an extending-load form is not representable; the direct rule
// applies and the entry documents the load width). The address folds (c)
// and (d) ARE representable — MemOperand.byteOffset and base+index with
// scale 1 are verified §33.10 vocabulary forms — and are the live selection
// rewrites. A future profile whose descriptors accept an immediate in the
// right-hand slot activates the (a)/(b) folds automatically: the selector
// needs no change, the applicability predicate is data-driven.
//
// SINGLE-USE DISCIPLINE. Applicability predicates guard every pattern: a
// use-count map over the whole function (plain register operands plus the
// base/index registers of memory operands) enforces that only values with
// exactly one use and one defining instruction in the same block are folded,
// and any rewrite that would change observable behavior is forbidden.
#pragma once

#include <memory>

#include "compiler/codegen/backend.hpp"
#include "compiler/diagnostics/diagnostics.hpp"
#include "compiler/ir/lir/lir.hpp"
#include "compiler/ir/mir/mir.hpp"
#include "compiler/semantic/semantic.hpp"
#include "compiler/target/target_model.hpp"

namespace infinity::codegen {

// §33.16 interface: verified target-independent MIR in (the driver only
// runs the selector on mir::verify-clean input), selected pre-RA LIR out
// (the output satisfies lir::verifyPreRA).
class BidirectionalSelector final : public InstructionSelector {
public:
    BidirectionalSelector() = default;
    ~BidirectionalSelector() override = default;

    std::unique_ptr<ir::lir::LModule> select(const ir::mir::MModule& input,
                                             const semantic::AnalysisResult&,
                                             ir::TypeTable&,
                                             const target::TargetMachine&,
                                             diag::DiagnosticEngine&) override;
};

// Factory used by the driver (compiler/driver/driver.cpp) and the contract
// tests: returns a real selector; construction never fails.
[[nodiscard]] std::unique_ptr<InstructionSelector> makeBidirectionalSelector();

}  // namespace infinity::codegen
