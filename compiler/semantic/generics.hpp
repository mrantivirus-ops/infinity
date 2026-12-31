// v0.3 generic expansion: AST-level monomorphization.
// Contract basis: INFINITY Design Document v0.4 §16.9 (generics and
// constraints, PROPOSED; monomorphization is the documented recommended
// default for statically known generic arguments), §27.4 (front end ->
// LogicalIR must resolve names, types, overloads, and conversions), §14.2
// (generic specialization rules are a recorded OPEN decision; every choice
// here is recorded in docs/decisions.md "v0.3 decision ledger").
// Implemented scope (all recorded): generic functions `R Name<T>(...)`,
// generic structs `struct Box<T> {...}`, instantiation from EXPLICIT type
// arguments at call sites (`Name<i32>(args)`) and type references
// (`Box<i32>`). Deferred with recorded reasons: deduction from argument
// expression types (requires resolved types before expansion; §16.9 OPEN),
// `where` constraint clauses (constraint vocabulary OPEN, §16.9), value
// parameters, variadic type parameters, partial specialization, associated
// types, runtime dictionaries.
#pragma once

#include <memory>

#include "compiler/diagnostics/diagnostics.hpp"
#include "compiler/frontend/ast.hpp"

namespace infinity::semantic {

// Expands all generic declarations in the translation unit into concrete
// instances and rewrites their call sites before semantic analysis proper:
//
// 1. Collects generic FunctionDecl / StructDecl declarations.
// 2. Walks all expressions; every Call whose callee Ident names a generic
//    function is instantiated from its EXPLICIT type arguments
//    (`Name<i32>(args)`); every named type reference with typeArgs
//    (`Box<i32>`) instantiates the generic struct. Deduction from
//    argument expression types is deferred with a recorded reason
//    (requires resolved types before expansion; §16.9 OPEN).
// 3. Emits one cloned concrete declaration per distinct instantiation
//    (rendered instance name `Name<i32>` / `Box<i32>`), substituting the
//    type arguments into every type reference of the clone that names the
//    parameter, and rewriting every `Box<i32>` reference into an
//    elaborated composite reference of the rendered name.
// 4. Removes the generic declarations themselves from the unit (only
//    instances remain; semantic analysis and the whole IR pipeline see
//    only concrete declarations, preserving every existing invariant).
// 5. Enforces the documented instantiation depth limit (nested instance
//    cloning, limit 64, §16.9 compile-time resource limit; a non-converging
//    expansion is an error diagnostic) and reports diagnostics for:
//    missing/extra type arguments, unknown generic names, and generic
//    declarations never instantiated (an unused generic is reported as a
//    note, not an error).
//
// Deterministic: instantiation order is source order; the same input
// always yields the same expanded unit and diagnostics. No IR stage, no
// target queries: expansion is purely syntactic over the AST.
//
// Returns false when errors were reported (the unit is left in the best
// recoverable state; the caller proceeds so remaining diagnostics surface).
[[nodiscard]] bool expandGenerics(frontend::TranslationUnit&,
                                  diag::DiagnosticEngine&);

}  // namespace infinity::semantic
