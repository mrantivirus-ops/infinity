// Compiler driver: full pipeline wiring and stage orchestration.
// Contract basis: compiler/driver/driver.hpp (primary contract), INFINITY
// Design Document v0.5 §10.3 (IR pipeline coordinator), §27.3.2 (every stage
// is verifiable; verification default on), §27.3.3 (explicit target
// selection; the reference profile is the only implemented profile), §27.4
// (complete compilation pipeline), §27.6 (stage-transition contracts), and —
// for the v0.4 native chain under --compile/--build — §38.1-§38.8 (objects,
// relocation, linking, process entry) and §45 Phase H per docs/decisions.md
// v0.4. The default pipeline stops at verified pre-RA LIR and reports the
// backend boundary state honestly; the native chain invokes the
// owner-selected algorithms (bidirectional instruction selection; iterated
// register coalescing) through their recorded interfaces.
#include "compiler/driver/driver.hpp"

#include <iostream>
#include <memory>
#include <string>
#include <utility>

#include "compiler/abi/abi.hpp"
#include "compiler/codegen/backend.hpp"
#include "compiler/codegen/encoding/x86_64_encoder.hpp"
#include "compiler/codegen/linker_driver/linker_driver.hpp"
#include "compiler/codegen/object_model.hpp"
#include "compiler/codegen/object_writer/elf64.hpp"
#include "compiler/frontend/ast.hpp"
#include "compiler/frontend/token.hpp"
#include "compiler/ir/hir/hir.hpp"
#include "compiler/ir/logical/logical_ir.hpp"
#include "compiler/ir/lir/lir.hpp"
#include "compiler/ir/mir/mir.hpp"
#include "compiler/ir/son/son.hpp"
#include "compiler/passes/instruction_selection/isel.hpp"
#include "compiler/passes/machine_finalization/finalize.hpp"
#include "compiler/passes/register_allocation/irc.hpp"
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
//   defect class per diagnostics.hpp, so any such error maps to 3 — with
//   the wave-4 exception: ToolchainEnvironmentFailure (E4004) is the
//   environment class (missing linker, unwritable output), NOT a compiler
//   defect, and maps to exit 1 like the recorded linker-driver path
//   (docs/decisions.md "Wave 4").
[[nodiscard]] int exitFor(const diag::DiagnosticEngine& diags) {
    for (const diag::Diagnostic& d : diags.all()) {
        const bool isFailure = d.severity == diag::Severity::Error ||
                               d.severity == diag::Severity::Ice;
        if (isFailure &&
            static_cast<std::uint32_t>(d.code) >= 4000u &&
            d.code != diag::DiagCode::ToolchainEnvironmentFailure) {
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

// Fail-closed guard for the v0.4 native chain (IC23-PX §16.4): every
// native component signals failure through the diagnostic engine. A
// boolean failure carrying no Error/Ice is itself a compiler defect; the
// driver reports it so a failed native compilation can never exit 0
// claiming an artifact that was not produced.
void reportSilentFailure(diag::DiagnosticEngine& diags, const char* stage) {
    if (diags.hasErrors()) {
        return;
    }
    diags.report(diag::Severity::Error, diag::DiagCode::IrLoweringError,
                 source::SourceSpan{},
                 std::string("native chain stage failed without a diagnostic: ") +
                     stage);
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
        // Under --compile/--build a dump flag prints its artifact first and
        // the native chain still runs afterwards (v0.4); under --interpret
        // the full pipeline must run (an interpretation requires it — wave
        // 3: the two early-return guards missed this and a dump+interpret
        // combination silently produced no execution); without either, the
        // documented dump-then-stop behavior is unchanged. The same rule
        // applies to every later dump stage below.
        if (!opts.nativeCompile && !opts.interpret) {
            result.exitCode = exitFor(diags);
            return result;
        }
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
        if (!opts.nativeCompile && !opts.interpret) {
            result.exitCode = exitFor(diags);
            return result;
        }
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
    // interpretation is requested, which requires the full pipeline; under
    // --compile/--build the dump prints and the native chain still runs).
    const bool interpret = opts.interpret;

    // LogicalIR.
    result.logical = logical::buildLogicalIR(unit, *analysis, types, sources, diags);
    if (!result.logical) {
        result.exitCode = exitFor(diags);
        return result;
    }
    if (opts.verifyAllStages) {
        // Root-span provenance is guarded BEFORE the verifier runs (wave 3):
        // the nodes[root-1] access must not depend on the unverified input
        // — an out-of-range root degrades to an empty span and the verifier
        // itself rejects it one step later.
        source::SourceSpan rootSpan = source::SourceSpan{};
        if (result.logical->root != ir::NodeId::Invalid) {
            const std::uint32_t rootIndex =
                static_cast<std::uint32_t>(result.logical->root);
            if (rootIndex >= 1u &&
                static_cast<std::size_t>(rootIndex) <= result.logical->nodes.size()) {
                rootSpan = result.logical->nodes[static_cast<std::size_t>(rootIndex) - 1u].span;
            }
        }
        if (!verified(logical::verify(*result.logical, *analysis, types),
                      "LogicalIR", rootSpan, diags)) {
            result.exitCode = exitFor(diags);
            return result;
        }
    }
    if (opts.dumpStage == DumpStage::LogicalIR && !interpret) {
        std::cout << logical::dump(*result.logical, types);
        if (!opts.nativeCompile) {
            result.exitCode = exitFor(diags);
            return result;
        }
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
        if (!opts.nativeCompile) {
            result.exitCode = exitFor(diags);
            return result;
        }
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
        if (!opts.nativeCompile) {
            result.exitCode = exitFor(diags);
            return result;
        }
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
        if (!opts.nativeCompile) {
            result.exitCode = exitFor(diags);
            return result;
        }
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

    // ---- v0.4 native chain (docs/decisions.md v0.4; Design §27.4, §45
    // Phase H) ----------------------------------------------------------
    // Runs ONLY under --compile/--build; every pre-existing path above is
    // untouched when the native flags are absent. Wiring order follows the
    // stage-transition contracts (§27.6): instruction selection (owner-
    // selected: bidirectional selection) -> verified selected pre-RA LIR ->
    // register allocation (owner-selected: iterated register coalescing) ->
    // verified allocated post-RA LIR -> machine finalization -> x86_64
    // encoding -> ELF64 object writing -> (--build) platform linking via
    // the documented linker driver. Every stage failure takes the standard
    // diagnostic exit path (fail closed, IC23-PX §16.4); the object file is
    // written only after all in-memory stages succeeded, so a failed
    // compilation leaves no partial artifact.
    if (opts.nativeCompile) {
        // No implicit target assumptions (§27.3.3): the reference profile is
        // the only implemented native target; the driver refuses to claim
        // native output for any other triple instead of guessing.
        if (machine.triple != "x86_64-sysv-elf") {
            diags.report(diag::Severity::Error,
                         diag::DiagCode::IrLoweringError,
                         source::SourceSpan{},
                         "native output is not implemented for target '" +
                             machine.triple +
                             "' (the reference profile is x86_64-sysv-elf)");
            result.exitCode = exitFor(diags);
            return result;
        }
        if (opts.objectPath.empty()) {
            // The CLI layer resolves the output paths (driver.hpp Options);
            // an empty path here is a driver wiring defect, never a write
            // to an unnamed file.
            diags.report(diag::Severity::Error,
                         diag::DiagCode::IrLoweringError,
                         source::SourceSpan{},
                         "native object path is empty (driver wiring defect)");
            result.exitCode = exitFor(diags);
            return result;
        }

        // Instruction selection (MIR -> selected pre-RA LIR).
        std::unique_ptr<codegen::InstructionSelector> selector =
            codegen::makeBidirectionalSelector();
        if (selector == nullptr) {
            reportSilentFailure(diags, "instruction selector construction");
            result.exitCode = exitFor(diags);
            return result;
        }
        std::unique_ptr<lir::LModule> selected =
            selector->select(*result.mir, *analysis, types, machine, diags);
        if (selected == nullptr) {
            reportSilentFailure(diags, "instruction selection");
            result.exitCode = exitFor(diags);
            return result;
        }
        if (opts.verifyAllStages) {
            if (!verified(lir::verifyPreRA(*selected, machine, types),
                          "selected pre-RA LIR", source::SourceSpan{}, diags)) {
                result.exitCode = exitFor(diags);
                return result;
            }
        }

        // Register allocation (selected pre-RA LIR -> allocated post-RA LIR).
        std::unique_ptr<codegen::RegisterAllocator> allocator =
            codegen::makeIrcAllocator();
        if (allocator == nullptr) {
            reportSilentFailure(diags, "register allocator construction");
            result.exitCode = exitFor(diags);
            return result;
        }
        std::unique_ptr<lir::LModule> allocated =
            allocator->allocate(*selected, machine, diags);
        if (allocated == nullptr) {
            reportSilentFailure(diags, "register allocation");
            result.exitCode = exitFor(diags);
            return result;
        }
        if (opts.verifyAllStages) {
            if (!verified(lir::verifyPostRA(*allocated, machine),
                          "allocated post-RA LIR", source::SourceSpan{},
                          diags)) {
                result.exitCode = exitFor(diags);
                return result;
            }
        }

        // Machine finalization (§27.4): frame offsets, prologue/epilogue,
        // final pseudo expansion (post-RA LIR -> FinalModule).
        std::unique_ptr<codegen::FinalModule> finalized =
            codegen::finalizeModule(*allocated, *analysis, types, machine,
                                    diags);
        if (finalized == nullptr) {
            reportSilentFailure(diags, "machine finalization");
            result.exitCode = exitFor(diags);
            return result;
        }

        // x86_64 machine-code encoding (FinalModule -> ObjModule); the
        // integrated writer per the recorded §46.8/§46.9 decision.
        std::unique_ptr<codegen::ObjModule> object =
            codegen::encodeX86_64(*finalized, machine, diags);
        if (object == nullptr) {
            reportSilentFailure(diags, "x86_64 encoding");
            result.exitCode = exitFor(diags);
            return result;
        }

        // ELF64 relocatable object (§38.1/§38.2): written only now, after
        // every in-memory stage succeeded — no partial artifacts.
        if (!codegen::writeElf64Object(*object, opts.objectPath, diags)) {
            reportSilentFailure(diags, "ELF64 object writing");
            result.exitCode = exitFor(diags);
            return result;
        }

        if (opts.linkExecutable) {
            // Platform linker through the documented driver interface
            // (§38.6 step 1); the runtime shim object supplies the
            // language/platform boundary symbols (§38.8). The recorded
            // command is reported as a NOTE for visible provenance (IC23-PX
            // §9.9 manifest lite for development builds).
            std::string linkCommand;
            const codegen::LinkRequest linkRequest{
                .objectPath = opts.objectPath,
                .outputPath = opts.outputPath,
                .runtimeObjectPath = opts.runtimeObjectPath};
            if (!codegen::linkExecutable(linkRequest, diags, &linkCommand)) {
                // Recorded exit convention: a linker failure is a
                // diagnostic with exit 1 (the platform linker is an
                // external tool; its failure is not a compiler defect).
                // Fail closed if the linker driver failed without
                // reporting anything.
                if (!diags.hasErrors()) {
                    diags.report(diag::Severity::Error,
                                 diag::DiagCode::IrLoweringError,
                                 source::SourceSpan{},
                                 "linking the executable failed");
                }
                result.exitCode = 1;
                return result;
            }
            diags.report(diag::Severity::Note,
                         diag::DiagCode::BackendOwnerReserved,
                         source::SourceSpan{},
                         "linker command: " + linkCommand);
        }
        result.ok = !diags.hasErrors();
        result.exitCode = exitFor(diags);
        return result;
    }

    // Report the backend boundary state honestly (§27.2, §46; the driver
    // never claims code generation that does not exist). v0.4: the
    // owner-selected algorithms are implemented for the reference profile;
    // without --compile/--build the pipeline still stops at the verified
    // pre-RA LIR boundary, and the note points at the native flags.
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
                     "owner-selected (bidirectional selection; iterated "
                     "register coalescing) and implemented for the "
                     "x86_64-sysv-elf reference profile; pass --compile or "
                     "--build to emit native code");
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
