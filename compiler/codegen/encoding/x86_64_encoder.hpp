// x86_64-sysv-elf integrated machine-code encoder (v0.4 native backend).
// Contract basis: INFINITY Design Document v0.5 §27.4 (pipeline stage after
// machine finalization), §33.5/§33.8 (machine operand model and instruction
// descriptors), §33.12 (documented pseudo expansion at final encoding),
// §34.4 (physical register model of the reference profile), §35.14
// (x86_64-sysv-elf profile facts), §38.4 (relocation kinds Abs64/PCRel32/
// PltRel32 consumed by the ELF64 object writer), §38.5 (code model:
// static-style non-PIE link, small code model, absolute symbol addressing),
// and §27.3.6 (provenance carried to diagnostics). Recorded owner
// decisions: docs/decisions.md "v0.4 milestone" — integrated machine-code
// encoder with no external assembler, 32-bit relative branches only (no
// rel8 sizing pass), PLT-form external calls, zero-initialized BSS globals.
//
// Input/output data contracts: compiler/codegen/object_model.hpp
// (FinalModule -> ObjModule; per-LOp operand conventions documented there).
//
// Fail-closed contract (IC23-PX §16.4): anything the encoder cannot encode
// is reported through the diagnostic engine in the IR-lowering
// compiler-defect class (4002) and the entry point returns nullptr; a
// returned object is always complete. The encoder never throws for an
// expected failure and never emits a partial artifact.
#pragma once

#include <memory>

#include "compiler/codegen/object_model.hpp"
#include "compiler/diagnostics/diagnostics.hpp"
#include "compiler/target/target_model.hpp"

namespace infinity::codegen {

// Encodes the finalized machine module into ELF64-writer input for the
// x86_64-sysv-elf reference profile. `machine` must be the reference
// profile target (the driver already refuses other triples; the encoder
// fail-closes independently rather than guessing an unselected target).
[[nodiscard]] std::unique_ptr<ObjModule> encodeX86_64(
    const FinalModule& module, const target::TargetMachine& machine,
    diag::DiagnosticEngine& diags);

}  // namespace infinity::codegen
