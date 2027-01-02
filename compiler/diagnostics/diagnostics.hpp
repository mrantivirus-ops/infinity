// INFINITY compiler diagnostics.
// Contract basis: INFINITY Design Document v0.4 §11 and §24.1 (precise source
// spans, multi-location diagnostics, stable machine-readable output) and
// §27.3.6 (provenance must survive lowering). IC23-PX §12.3: strict
// diagnostics are a validation activity, not a production runtime dependency.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "compiler/source/source_manager.hpp"

namespace infinity::diag {

enum class Severity : std::uint8_t { Note, Warning, Error, Ice };

// Stable diagnostic code ranges (do not renumber; tests depend on them):
//   1000-1999  lexer           (user input errors)
//   2000-2999  parser          (user input errors)
//   3000-3999  semantic        (user input errors)
//   4000-4999  IR lowering and verifiers (compiler defect class; Design §28.5
//               treats a verification failure as a compiler defect, not a user
//               program error) — except 4004, the toolchain/ENVIRONMENT
//               failure class (linker/platform-cc/object-write failures:
//               not compiler defects; wave 4's dedicated code, replacing the
//               recorded E4002 borrow — docs/decisions.md "Wave 4")
//   6000-6999  interpreter used by the conformance test vehicle only
enum class DiagCode : std::uint32_t {
    // Lexer
    LexerInvalidCharacter = 1001,
    LexerUnterminatedComment = 1002,
    LexerInvalidEscape = 1003,
    LexerMalformedNumber = 1004,
    LexerInvalidUtf8 = 1005,
    LexerUnterminatedString = 1006,   // v0.2 string literals
    LexerMalformedCharLiteral = 1007, // v0.2 char literals
    // Parser
    ParserUnexpectedToken = 2001,
    ParserExpectedDeclaration = 2002,
    ParserExpectedType = 2003,
    ParserExpectedStatement = 2004,
    ParserExpectedExpression = 2005,
    ParserUnclosedDelimiter = 2006,
    // Semantic
    SemanticUnknownName = 3001,
    SemanticDuplicateDefinition = 3002,
    SemanticTypeMismatch = 3003,
    SemanticConstAssignment = 3004,
    SemanticNotCallable = 3005,
    SemanticArgCount = 3006,
    SemanticBadOperandType = 3007,
    SemanticReturnType = 3008,
    SemanticMissingMain = 3009,
    SemanticBadCast = 3010,
    SemanticAutoNeedsInit = 3011,
    // v0.2 composites and extern declarations (docs/decisions.md)
    SemanticUnknownMember = 3012,
    SemanticIncompleteType = 3013,
    SemanticAggregateByValue = 3014,
    SemanticBadArraySize = 3015,
    // v0.3: no unique best candidate in an overload set, or an ambiguous
    // function value / entry point (docs/decisions.md v0.3 ledger).
    SemanticAmbiguousOverload = 3016,
    // IR pipeline (compiler defects)
    IrVerificationFailed = 4001,
    IrLoweringError = 4002,
    BackendOwnerReserved = 4003,
    // Wave 4: the dedicated toolchain/environment failure class — a missing
    // linker/platform cc or an unwritable output path is not a compiler
    // defect; reported at Error severity with exit class 1 (environment),
    // replacing the recorded v0.4 E4002 borrow (docs/decisions.md "Wave 4").
    ToolchainEnvironmentFailure = 4004,
    // Interpreter (test vehicle)
    InterpRuntimeTrap = 6001,
    InterpBadFunctionValue = 6002,  // v0.3: indirect call through a fn-ptr
                                    // value that names no declared function
};

struct DiagnosticNote {
    source::SourceSpan span;
    std::string message;
};

struct Diagnostic {
    Severity severity{Severity::Error};
    DiagCode code{DiagCode::IrVerificationFailed};
    source::SourceSpan span{};
    std::string message;
    std::vector<DiagnosticNote> notes;
};

// Collects diagnostics. Deterministic report order. Consecutive identical
// diagnostics are suppressed. Reporting stops collecting new entries after
// the error budget is exhausted (errors already reported remain available).
class DiagnosticEngine {
public:
    void report(Diagnostic diagnostic);

    // Convenience wrapper; notes are optional.
    void report(Severity, DiagCode, source::SourceSpan, std::string message,
                std::vector<DiagnosticNote> notes = {});

    [[nodiscard]] bool hasErrors() const noexcept;
    [[nodiscard]] std::size_t errorCount() const noexcept;
    [[nodiscard]] const std::vector<Diagnostic>& all() const noexcept;
    [[nodiscard]] bool budgetExhausted() const noexcept;

    // Human-readable, deterministic, one diagnostic per block:
    //   name.inf:3:14: error[E3003]: message
    //       note: name.inf:9:2: ...
    [[nodiscard]] std::string formatHuman(const source::SourceManager&) const;

    // Machine-readable, one JSON object per diagnostic, stable schema
    // (Design §11 "stable machine-readable diagnostic output"):
    // {"severity":"error","code":"E3003","file":"x.inf","line":3,"column":14,
    //  "length":2,"message":"...","notes":[{"line":9,"column":2,"message":"..."}]}
    [[nodiscard]] std::string formatMachine(const source::SourceManager&) const;

private:
    std::vector<Diagnostic> entries_;
    std::size_t errors_{0};
    bool suppressedDuplicate_{false};
    bool budgetExhausted_{false};
    static constexpr std::size_t kMaxErrors = 50;
};

}  // namespace infinity::diag
