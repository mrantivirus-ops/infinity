// Iterated register coalescing (IRC) — the owner-selected register
// allocation algorithm.
// Contract basis: INFINITY Design Document v0.5 §33.15 (register-allocation
// interface — algorithm deliberately open, §46.2) and the recorded owner
// decision in docs/decisions.md ("v0.4 milestone: owner backend algorithm
// selection", 2027-01-01): iterated register coalescing over the
// interference graph with conservative move coalescing (George and Briggs
// criteria), simplify/freeze/select phases, and spill rewrite iteration.
// Output contract: every virtual register receives a legal physical
// assignment (§33.15 required outputs); frame slots for callee-saved saves
// are finalized by machine finalization, so CalleeSaveRecord::slot stays
// Invalid here (recorded decision; memory-based saves at [rsp+off]).
#pragma once

#include <cstdint>
#include <memory>

#include "compiler/codegen/backend.hpp"
#include "compiler/diagnostics/diagnostics.hpp"
#include "compiler/ir/lir/lir.hpp"
#include "compiler/target/target_model.hpp"

namespace infinity::codegen {

// Allocation evidence for tests and reports (§33.15 output contract; test
// evidence, not proof — IC23-PX Part XX).
struct IrcAllocationReport {
    std::uint32_t spillCount{0};
    std::uint32_t coalescedMoves{0};
    std::uint32_t rounds{0};
};

class IrcAllocator final : public RegisterAllocator {
public:
    // Read after allocate() for the last function processed; tests use it
    // to observe documented behavior (coalescing acceptance, spill counts).
    IrcAllocationReport lastReport;

    // §33.15 interface: verified pre-RA LModule in, allocated LModule out.
    // Post-RA operand convention (recorded in docs/decisions.md): operand
    // VRegIds are left in place — verifyPostRA reads VRegInfo::assignedPhys
    // only, and machine finalization maps every vreg reference through
    // assignedPhys. This keeps the post-RA verifier's exact contract.
    std::unique_ptr<ir::lir::LModule> allocate(const ir::lir::LModule& preRA,
                                               const target::TargetMachine& machine,
                                               diag::DiagnosticEngine& diags) override;
};

[[nodiscard]] std::unique_ptr<RegisterAllocator> makeIrcAllocator();

}  // namespace infinity::codegen
