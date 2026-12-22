// Per-stage IR verifier framework.
// Contract basis: INFINITY Design Document v0.4 §27.3 rule 2 (every canonical
// IR has a verifier that checks structural invariants, typing, control flow,
// effects, and stage-specific legality), §27.6 (every stage transition has an
// output verifier), §28.5 (verification model: verifyModule / verifyFunction /
// verifyPassTransition; a verification failure is a compiler defect, not a
// user program error; verification may be disabled selectively in release
// builds but MUST run in tests and debug/compiler-development builds; the
// verifier reports owning function, block/node/instruction ID, failed
// invariant, and source provenance — never just "invalid IR"), and §44.1
// (IR verifier tests). IC23-PX Edition 5.2: verification is a validation
// activity, separate from the offline proof workflow; nothing here invokes
// Lean 4, HOL4, or Z3 (Part XXXIII §33.2).
#pragma once

#include <concepts>
#include <string>
#include <string_view>

#include "compiler/diagnostics/diagnostics.hpp"
#include "compiler/ir/common/ids.hpp"
#include "compiler/source/source_manager.hpp"

namespace infinity::ir {

enum class StageKind : std::uint8_t { Logical, Hir, Son, Mir, Lir };

[[nodiscard]] constexpr std::string_view stageName(StageKind stage) noexcept {
    switch (stage) {
        case StageKind::Logical: return "logical";
        case StageKind::Hir: return "hir";
        case StageKind::Son: return "son";
        case StageKind::Mir: return "mir";
        case StageKind::Lir: return "lir";
    }
    return "?";
}

// Verifiers report through the standard diagnostics engine with
// DiagCode::IrVerificationFailed at severity Ice (compiler defect class,
// Design §28.5). Every report names the owning function or module, the
// offending object class and ID, the failed invariant, and the best
// available source provenance.
class VerifierContext {
public:
    VerifierContext(const source::SourceManager& sourceManager,
                    diag::DiagnosticEngine& diagnostics, StageKind stage) noexcept
        : sourceManager_(&sourceManager), diagnostics_(&diagnostics), stage_(stage) {}

    void fail(std::string_view owner, std::string_view object,
              std::string_view invariant, source::SourceSpan span) const {
        diag::Diagnostic diagnostic;
        diagnostic.severity = diag::Severity::Ice;
        diagnostic.code = diag::DiagCode::IrVerificationFailed;
        diagnostic.span = span;
        diagnostic.message = "verifier(" + std::string(stageName(stage_)) + "): " +
                             std::string(owner) + ": " + std::string(object) +
                             ": invariant failed: " + std::string(invariant);
        if (!span.valid()) {
            diagnostic.message += " (no source provenance)";
        }
        diagnostics_->report(std::move(diagnostic));
    }

    [[nodiscard]] const source::SourceManager& sourceManager() const noexcept {
        return *sourceManager_;
    }
    [[nodiscard]] diag::DiagnosticEngine& diagnostics() const noexcept {
        return *diagnostics_;
    }
    [[nodiscard]] StageKind stage() const noexcept { return stage_; }

private:
    const source::SourceManager* sourceManager_;
    diag::DiagnosticEngine* diagnostics_;
    StageKind stage_;
};

// A stage module satisfies the §28.5 verification model when it exposes the
// canonical entry points with these semantics:
//
//   void verifyModule(const StageModule&, const VerifierContext&);
//   void verifyFunction(const StageFunction&, const VerifierContext&);
//
// Rules for every stage verifier:
//   - Pure observer: never mutates the module, never allocates IR objects.
//   - Collects ALL findings: never returns early after the first failure.
//   - Reports every violation through ctx.fail() (never throws; IC23-PX
//     error handling: the compiler reports, it does not unwind).
//   - Checks at minimum (§27.3 rule 2, §44.1): structural invariants, typing,
//     control flow/CFG edges, effects/effect tokens, stage-specific legality,
//     stale IDs and invalid metadata.
//
// verifyPassTransition(input, output, pass_contract) is stage- and
// pass-specific; each pass implementation owns its transition check and
// reuses VerifierContext to report violations.
template <typename Module>
concept StageModule = requires(const Module module) {
    { module.stage() } -> std::same_as<StageKind>;
    { module.moduleId() } -> std::same_as<ModuleId>;
};

}  // namespace infinity::ir
