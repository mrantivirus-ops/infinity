// Machine finalization: frame lowering and final pseudo elimination
// (allocated post-RA LModule -> codegen::FinalModule).
// Contract basis: INFINITY Design Document v0.5 §27.4 (pipeline position:
// "frame lowering, prologue/epilogue insertion, branch relaxation, final
// pseudo expansion" after the owner-selected register allocation), §27.6
// (LIR post-RA -> final machine function transition: resolve frame indices,
// emit prologues/epilogues, expand final pseudos), §27.3.6 (provenance
// survives lowering), §33.2 state 2 (post-RA), §33.11/§33.12 (frame objects;
// pseudos are eliminated at their recorded expansion stage), §35.7/§35.16
// (stack argument layout, entry/return lowering), §37 (stack-frame
// architecture: §37.1 frame-lowering boundary, §37.4 stack alignment,
// §37.6 prologue/epilogue), §38.3 (symbol model consumed by the object
// writer), §44.3 (contract tests), and docs/decisions.md "v0.4 milestone"
// frame policy (caller frame pointer omitted; rsp-relative addressing after
// a fixed frame size; memory-based callee-saved save slots inside the
// frame; outgoing argument area rounded to the 16-byte call boundary).
//
// The pass consumes the verified allocated post-RA LModule and produces
// the shared FinalModule data contract (compiler/codegen/object_model.hpp).
// Frame-offset assignment, prologue/epilogue construction and pseudo
// elimination are mechanical frame lowering (Design §37.1: "a separate
// machine-function phase after register allocation"); the owner-reserved
// instruction-selection and register-allocation algorithms (§27.2, §46)
// have already run on the input and are not re-decided here.
//
// Failure model (IC23-PX §16.4 fail closed): every invariant violation is
// reported through the diagnostic engine and yields a null result; the
// pass never crashes on malformed input.
#pragma once

#include <memory>

#include "compiler/codegen/object_model.hpp"
#include "compiler/diagnostics/diagnostics.hpp"
#include "compiler/ir/lir/lir.hpp"
#include "compiler/semantic/semantic.hpp"
#include "compiler/target/target_model.hpp"

namespace infinity::codegen {

// Finalizes one allocated post-RA module.
//
// Input contract:
//  - `postRA` is the allocated post-RA LModule (§33.2 state 2; the
//    post-RA verifier passed upstream): every used virtual register has
//    an assigned physical register, callee saves are recorded in
//    LFunction::calleeSaves, calls carry their ABISignature records.
//  - `analysis` supplies function identities/names for the symbol table
//    (builtins keep their names).
//  - `types`/`machine` are the shared type table and the selected target
//    description; target facts come only from the machine (§27.3.3).
//
// Output contract (per object_model.hpp and the recorded v0.4 frame
// policy):
//  - FinalModule::symbols: functions (Text, alignment 16), externals,
//    BSS globals, Rodata string constants, in deterministic order.
//  - Per function: one shared outgoing argument region at the lowest
//    frame addresses, spill/local/callee-save slots above it, a frame
//    size that keeps the 16-byte call-boundary alignment at every call,
//    a prologue (sub rsp, frameSize; callee-save stores) and an epilogue
//    before every Ret (callee-save reloads, add rsp, frameSize, Ret).
//  - FrameLoad/FrameStore/FrameAddr/CallFrameSetup do not survive
//    (§33.12): frame indices resolve into rsp-based FMemRefs, the call
//    frame expands into outgoing-area stores before each Call.
//
// Returns null after reporting diagnostics when any invariant fails.
[[nodiscard]] std::unique_ptr<FinalModule> finalizeModule(
    const ir::lir::LModule& postRA, const semantic::AnalysisResult& analysis,
    ir::TypeTable& types, const target::TargetMachine& machine,
    diag::DiagnosticEngine& diags);

}  // namespace infinity::codegen
