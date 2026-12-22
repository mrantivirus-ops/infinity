// Recursive-descent parser for the v0.1 INFINITY subset grammar.
// Contract basis: INFINITY Design Document v0.4 §3 (proposed source syntax;
// type-first declarations without `var`/`let` are LOCKED, postfix `*` pointer
// types are LOCKED, return-type-first functions §3.3 PROPOSED, C-family
// control flow §3.4 PROPOSED) and §10.3 (parser: grammar and syntax
// construction). The implemented subset and its grammar decisions are recorded
// in docs/decisions.md (binding ledger rows) and docs/reports/wave1-parser.md.
//
// The parser consumes the token stream produced against token.hpp (whether by
// the lexer or by tests constructing Token vectors directly) and reports
// errors exclusively through the diagnostic engine: no exceptions, no
// process exit. It recovers to the next statement (in blocks) or the next
// declaration (at top level) so multiple errors in one file are reported.
#pragma once

#include <memory>
#include <vector>

#include "compiler/diagnostics/diagnostics.hpp"
#include "compiler/frontend/ast.hpp"
#include "compiler/frontend/token.hpp"

namespace infinity::frontend {

struct ParseResult {
    // Always non-null: after recoverable errors the tree contains the
    // declarations and statements that did parse. Empty input yields an
    // empty translation unit.
    std::unique_ptr<TranslationUnit> unit;
    bool hasErrors{false};
};

// Parses one translation unit. Deterministic: the same token vector and
// engine state always produce the same tree and diagnostics.
[[nodiscard]] ParseResult parse(const std::vector<Token>& tokens,
                                diag::DiagnosticEngine& diagnostics);

}  // namespace infinity::frontend
