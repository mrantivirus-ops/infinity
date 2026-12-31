// Compiler driver: full v0.1 pipeline wiring and stage orchestration.
// Contract basis: compiler/driver/driver.hpp (primary contract), INFINITY
// Design Document v0.4 §10.3 (IR pipeline coordinator), §27.3.2 (every stage
// is verifiable; verification default on), §27.3.3 (explicit target
// selection; the reference profile is the only v0.1 profile), §27.4 (complete
// compilation pipeline), §27.6 (stage-transition contracts). The pipeline
// stops at verified pre-RA LIR: instruction selection and register allocation
// are owner-reserved (§27.2, §46) and are reported, not claimed.
#include "compiler/driver/driver.hpp"

#include <iostream>
#include <memory>
#include <string>
#include <utility>

#include "compiler/abi/abi.hpp"
#include "compiler/frontend/ast.hpp"
#include "compiler/frontend/token.hpp"
#include "compiler/ir/hir/hir.hpp"
#include "compiler/ir/logical/logical_ir.hpp"
#include "compiler/ir/lir/lir.hpp"
#include "compiler/ir/mir/mir.hpp"
#include "compiler/ir/son/son.hpp"
#include "compiler/semantic/generics.hpp"
#include "compiler/semantic/semantic.hpp"
#include "compiler/target/target_model.hpp"

#include "compiler/frontend/parser.hpp"

namespace infinity::driver {

// Stage-namespace aliases: the driver orchestrates all five IR stages and
// refers to each stage namespace without repeating the ir:: prefix.
namespace logical = ir::logical;
namespace hir = ir::hir;
namespace son = ir::son;
namespace mir = ir::mir;
namespace lir = ir::lir;

namespace {

// Exit-code convention (recorded in docs/decisions.md):
//   0 success, 1 source diagnostics, 2 usage error, 3 compiler defect,
//   4 interpreter trap. IR-lowering/verifier codes (4000+) are the compiler
//   defect class per diagnostics.hpp, so any such error maps to 3.
[[nodiscard]] int exitFor(const diag::DiagnosticEngine& diags) {
    for (const diag::Diagnostic& d : diags.all()) {
        const bool isFailure = d.severity == diag::Severity::Error ||
                               d.severity == diag::Severity::Ice;
        if (isFailure &&
            static_cast<std::uint32_t>(d.code) >= 4000u) {
            return 3;
        }
    }
    return diags.hasErrors() ? 1 : 0;
}

// Stage-verification reporting: a verification failure is a compiler defect
// (verifier.hpp contract: IrVerificationFailed at Severity::Ice — Design
// §28.5), not a user program error. exitFor maps Error and Ice with a 4xxx
// code identically to exit 3, so the severity change is observably text-only.
[[nodiscard]] bool verified(const logical::VerificationResult& v,
                            const std::string& stage, source::SourceSpan span,
                            diag::DiagnosticEngine& diags) {
    if (v.ok) {
        return true;
    }
    diags.report(diag::Severity::Ice, diag::DiagCode::IrVerificationFailed,
                 span, stage + " verification failed: " + v.reason);
    return false;
}

}  // namespace

PipelineResult run(const std::string& fileName, const std::string& fileContents,
                   const Options& opts, source::SourceManager& sources,
                   ir::TypeTable& types, diag::DiagnosticEngine& diags) {
    PipelineResult result;

    const source::FileId file = sources.addFile(fileName, fileContents);
    // Lex.
    const frontend::LexerOutput lexed = frontend::tokenize(sources, file, diags);
    if (opts.dumpStage == DumpStage::Tokens) {
        for (const frontend::Token& token : lexed.tokens) {
            std::cout << frontend::tokenDebugText(token) << '\n';
        }
        result.exitCode = exitFor(diags);
        return result;
    }
    if (lexed.hasErrors || diags.hasErrors()) {
        result.exitCode = exitFor(diags);
        return result;
    }

    // Parse (contract: frontend::parse over the token vector; the tree is
    // always returned, with recoverable errors reported through diags).
    const frontend::ParseResult parsed = frontend::parse(lexed.tokens, diags);
    if (opts.dumpStage == DumpStage::Ast) {
        if (parsed.unit) {
            std::cout << frontend::dumpAst(*parsed.unit, sources);
        }
        result.exitCode = exitFor(diags);
        return result;
    }
    if (parsed.hasErrors || diags.hasErrors()) {
        result.exitCode = exitFor(diags);
        return result;
    }
    const frontend::TranslationUnit& unit = *parsed.unit;

    // v0.3 generic expansion (Design §16.9, PROPOSED; recorded in the v0.3
    // ledger): monomorphize generic functions/structs and rewrite their
    // instantiation sites before semantic analysis proper. Purely syntactic
    // (no TypeTable, no IR); on error the pipeline stops so the already-
    // reported diagnostics surface.
    if (!semantic::expandGenerics(*parsed.unit, diags)) {
        result.exitCode = exitFor(diags);
        return result;
    }

    // Semantic analysis.
    std::unique_ptr<semantic::AnalysisResult> analysis =
        semantic::analyze(unit, types, sources, diags);
    if (!analysis || diags.hasErrors()) {
        result.exitCode = exitFor(diags);
        return result;
    }

    // A dump stage stops the pipeline once its artifact is dumped (unless an
    // interpretation is requested, which requires the full pipeline).
    const bool interpret = opts.interpret;

    // LogicalIR.
    result.logical = logical::buildLogicalIR(unit, *analysis, types, sources, diags);
    if (!result.logical) {
        result.exitCode = exitFor(diags);
        return result;
    }
    if (opts.verifyAllStages) {
        if (!verified(logical::verify(*result.logical, *analysis, types),
                      "LogicalIR", result.logical->root == ir::NodeId::Invalid
                                      ? source::SourceSpan{}
                                      : result.logical->nodes
                                            [static_cast<std::size_t>(
                                                 static_cast<std::uint32_t>(
                                                     result.logical->root)) - 1]
                                            .span,
                      diags)) {
            result.exitCode = exitFor(diags);
            return result;
        }
    }
    if (opts.dumpStage == DumpStage::LogicalIR && !interpret) {
        std::cout << logical::dump(*result.logical, types);
        result.exitCode = exitFor(diags);
        return result;
    }

    // HIR.
    result.hir = hir::lowerToHIR(*result.logical, *analysis, types, diags);
    if (!result.hir) {
        result.exitCode = exitFor(diags);
        return result;
    }
    if (opts.verifyAllStages) {
        if (!verified(hir::verify(*result.hir, types, *analysis), "HIR",
                      source::SourceSpan{}, diags) ||
            !verified(hir::verifyPassTransition(*result.logical, *result.hir),
                      "LogicalIR->HIR transition", source::SourceSpan{},
                      diags)) {
            result.exitCode = exitFor(diags);
            return result;
        }
    }
    if (opts.dumpStage == DumpStage::HIR && !interpret) {
        std::cout << hir::dump(*result.hir, types);
        result.exitCode = exitFor(diags);
        return result;
    }

    // SoN.
    result.son = son::lowerToSoN(*result.hir, *analysis, types, diags);
    if (!result.son) {
        result.exitCode = exitFor(diags);
        return result;
    }
    if (opts.verifyAllStages) {
        if (!verified(son::verify(*result.son, types, *analysis), "SoN",
                      source::SourceSpan{}, diags) ||
            !verified(son::verifyPassTransition(*result.hir, *result.son),
                      "HIR->SoN transition", source::SourceSpan{}, diags)) {
            result.exitCode = exitFor(diags);
            return result;
        }
    }
    if (opts.dumpStage == DumpStage::SoN && !interpret) {
        std::cout << son::dump(*result.son, types);
        result.exitCode = exitFor(diags);
        return result;
    }

    // MIR.
    result.mir = mir::lowerToMIR(*result.son, *analysis, types, diags);
    if (!result.mir) {
        result.exitCode = exitFor(diags);
        return result;
    }
    if (opts.verifyAllStages) {
        if (!verified(mir::verify(*result.mir, types, *analysis), "MIR",
                      source::SourceSpan{}, diags) ||
            !verified(mir::verifyPassTransition(*result.son, *result.mir),
                      "SoN->MIR transition", source::SourceSpan{}, diags)) {
            result.exitCode = exitFor(diags);
            return result;
        }
    }
    if (opts.dumpStage == DumpStage::MIR && !interpret) {
        std::cout << mir::dump(*result.mir, types);
        result.exitCode = exitFor(diags);
        return result;
    }

    // ABI classification for every function (single source of truth, §35.6).
    const target::TargetMachine& machine = target::referenceTarget();
    for (const semantic::FuncInfo& fn : analysis->functions) {
        result.abiSignatures.push_back(abi::classify(
            fn.id, fn.name, fn.paramTypes, fn.returnType, types, machine));
    }

    // Pre-RA LIR: the delegated boundary of the v0.1 pipeline.
    result.lir = lir::lowerToLIR(*result.mir, *analysis, types, machine, diags);
    if (!result.lir) {
        result.exitCode = exitFor(diags);
        return result;
    }
    if (opts.verifyAllStages) {
        if (!verified(lir::verifyPreRA(*result.lir, machine, types),
                      "pre-RA LIR", source::SourceSpan{}, diags)) {
            result.exitCode = exitFor(diags);
            return result;
        }
    }
    if (opts.dumpStage == DumpStage::LIR && !interpret) {
        std::cout << lir::dump(*result.lir, types);
    }

    // Report the owner-reserved backend boundary honestly (§27.2, §46; the
    // driver never claims code generation that does not exist).
    if (opts.dumpStage == DumpStage::None || opts.dumpStage == DumpStage::LIR ||
        interpret) {
        source::SourceSpan span{};
        const semantic::FuncInfo* mainFn = analysis->findFunction(analysis->mainId);
        if (mainFn != nullptr) {
            span = mainFn->span;
        }
        diags.report(diag::Severity::Note,
                     diag::DiagCode::BackendOwnerReserved, span,
                     "pipeline completed through verified pre-RA LIR; "
                     "instruction selection and register allocation are "
                     "owner-reserved and not implemented in v0.1");
    }
    result.ok = !diags.hasErrors();

    if (interpret) {
        // Structural outcome (driver.hpp InterpOutcome): only genuine trap
        // and defect outcomes map to exit 4/3. A Completed run's own status —
        // including a legal negative `return -1;`/`return -2;` — becomes the
        // process exit status unchanged (main's return is truncated by the
        // OS: -1 -> 255, -2 -> 254), which is how run_tests.py checks exit
        // codes; the raw-value sentinel collision this replaces reported a
        // legal `return -1;` as a trap (exit 4).
        const InterpreterResult interp =
            runInterpreter(unit, *analysis, types, diags);
        switch (interp.outcome) {
            case InterpOutcome::Trapped:
                result.exitCode = 4;  // interpreted program trapped (E6001/E6002)
                break;
            case InterpOutcome::Defect:
                result.exitCode = 3;  // interpreter-internal defect (Ice)
                break;
            case InterpOutcome::Completed:
                result.exitCode = interp.status;  // program's own status
                break;
        }
        return result;
    }
    result.exitCode = exitFor(diags);
    return result;
}

}  // namespace infinity::driver
