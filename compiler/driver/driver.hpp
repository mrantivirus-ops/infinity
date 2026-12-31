// Compiler driver and pipeline coordinator.
// Contract basis: INFINITY Design Document v0.4 §10.3 (driver, IR pipeline
// coordinator: stage ordering and transformation invocation) and §27.4
// (complete compilation pipeline). The v0.1 driver runs: lex -> parse ->
// semantic -> LogicalIR -> verify -> HIR -> verify -> SoN -> verify -> MIR ->
// verify -> LIR(pre-RA) -> verify, then stops at the owner-reserved backend
// boundary and reports that status honestly (AGENTS.md: never claim
// release-readiness that does not exist).
#pragma once

#include <cstdint>
#include <memory>
#include <string>

#include "compiler/abi/abi.hpp"
#include "compiler/diagnostics/diagnostics.hpp"
#include "compiler/ir/common/type_table.hpp"
#include "compiler/ir/hir/hir.hpp"
#include "compiler/ir/logical/logical_ir.hpp"
#include "compiler/ir/lir/lir.hpp"
#include "compiler/ir/mir/mir.hpp"
#include "compiler/ir/son/son.hpp"
#include "compiler/source/source_manager.hpp"

namespace infinity::driver {

enum class DumpStage : std::uint8_t {
    None, Tokens, Ast, LogicalIR, HIR, SoN, MIR, LIR,
};

struct Options {
    DumpStage dumpStage{DumpStage::None};
    bool verifyAllStages{true};   // §27.3.2: every stage is verifiable
    bool interpret{false};        // conformance test vehicle (docs/decisions.md)
    bool machineDiagnostics{false};
};

struct PipelineResult {
    bool ok{false};
    // Owned artifacts of each reached stage.
    std::unique_ptr<ir::logical::LogicalModule> logical;
    std::unique_ptr<ir::hir::HModule> hir;
    std::unique_ptr<ir::son::SoNModule> son;
    std::unique_ptr<ir::mir::MModule> mir;
    std::unique_ptr<ir::lir::LModule> lir;
    std::vector<abi::ABISignature> abiSignatures;
    // Exit code 0 only when every stage verified and (when requested) the
    // interpreter ran the program to completion.
    int exitCode{1};
};

// Runs the full pipeline on one source file's contents.
[[nodiscard]] PipelineResult run(const std::string& fileName,
                                  const std::string& fileContents,
                                  const Options&, source::SourceManager&,
                                  ir::TypeTable&, diag::DiagnosticEngine&);

// Outcome of one interpreter run, communicated structurally so a program's
// own negative status can never collide with the outcome sentinels (a legal
// `i32 main() { return -1; }` is a Completed run carrying status -1, not a
// trap). The driver maps Trapped to exit 4 and Defect to exit 3; a Completed
// run's status becomes the process exit status as-is (POSIX truncates -1/-2
// to 255/254).
enum class InterpOutcome : std::uint8_t {
    Completed,  // main returned its own status or fell off the end (status 0)
    Trapped,    // interpreted program trapped (E6001/E6002, Severity::Error)
    Defect,     // interpreter-internal defect (Severity::Ice)
};

struct InterpreterResult {
    InterpOutcome outcome{InterpOutcome::Completed};
    int status{0};  // main's i32 return value; meaningful only when Completed
};

// Executes the analyzed program on the AST-level interpreter (validation
// vehicle only; not a production execution path and not an INFINITY
// execution-model decision — see docs/decisions.md).
[[nodiscard]] InterpreterResult runInterpreter(const frontend::TranslationUnit&,
                                                const semantic::AnalysisResult&,
                                                ir::TypeTable&,
                                                diag::DiagnosticEngine&);

}  // namespace infinity::driver
