# v0.3 advanced type system change review (wave 1)

## Scope
- Task: implement the v0.3 milestone (Design §25 Phase 3 advanced type system)
- Governing document(s) and sections: INFINITY Design Document v0.4 §16.3
  (type inference through calls), §16.8 (aliases and distinct types), §16.9
  (generics), §16.10 (function types), §4.5 (function values), §5.6
  (operator overloading, deferred), §14.1/§14.2 (OPEN decisions), §25 Phase 3,
  §27-§33 (IR stage contracts), §28.5 (verification model), §46 (owner
  reserved); IC23-PX Edition 5.2 (validation, Part XX, §15.3 header
  discipline); skills: project-authority, implementation,
  testing-validation, formal-verification
- INFINITY status / IC23-PX rule class: PROPOSED language forms implemented
  as proposals; every v0.3 implementation choice recorded in
  docs/decisions.md "v0.3 decision ledger"
- Owner reserved area affected? NO (instruction selection and register
  allocation remain interfaces only; the pipeline still ends at verified
  pre-RA LIR)

## Change
- Files changed: token/lexer (KwType and KwDistinct keywords, function
  pointer declarators), ast/parser (TypeAliasDecl, DistinctTypeDecl, generic
  parameters, explicit type arguments, general callee expressions), semantic
  (alias and distinct registries, function values, overloading, `auto`
  through calls, generic expansion through compiler/semantic/generics.hpp),
  type table (Distinct and Function kinds, declareDistinct, functionType),
  all five IR stages (FnAddr, DistinctDecl, indirect Call forms; additive
  operations only; verifiers extended), ABI (indirect call signatures),
  interpreter (function pointer cells, distinct cells), tests, verification
  suite, docs
- Observable behavior changed: new accepted programs (type aliases, distinct
  types with explicit `as` conversions, generic function and struct instances
  with explicit type arguments, function pointer values `&f` with indirect
  calls p(args) and (*p)(args), overloaded functions); new diagnostics
  (ambiguous overload, duplicate signature, distinct conversion violations;
  alias cycles resolve as unknown name); `auto` through calls now infers the
  selected overload return type
- Integration fixes and recorded decisions (each row in docs/decisions.md):
  the v0.1 definite assignment slot vector defect fixed in
  compiler/semantic/semantic.cpp (restoreAssigned keeps the slot vector
  parallel to the symbol table; found by the sanitized golden run); the
  backend.hpp standalone compile defect fixed by qualification only
  (unqualified lir/mir/semantic references, found by tests/check_headers.py;
  no interface change); the TargetModel checkConsistency rbp exception (the
  frame pointer is both preserved per SysV psABI §35.14 and reserved per
  §33.11/§37.3); the dereference identity lowering (`(*p)` on a function
  pointer lowers to the operand value; the LogicalIR Deref invariant applies
  to object pointees only); the FnAddr dump vocabulary (LogicalIR renders
  CamelCase; HIR/SoN/MIR render lowercase `fnaddr`); and two golden
  expectation corrections (344_fnptr arithmetic; 353_dump_logical_distinct
  strict distinct cast chain), recorded as test corrections, not language
  changes
- Wave 2 review fixes carried into this record (full list in
  docs/reports/wave2-v03.md): the externs fix (LIR carries extern
  declarations as addressable function identities through LModule
  externFns, so `&extern` resolves in the pre-RA verifier; direct calls
  unchanged) and the deref discriminator fix (the choice between an object
  dereference and a function pointer pass through is keyed on the operand)
- Why: the v0.3 milestone requested by the project owner
- Assumptions / open decisions: every choice recorded in
  docs/decisions.md "v0.3 decision ledger"

## Correctness and compatibility
- Language semantics: §16.8/§16.9/§16.10 proposals; aliases are transparent
  (no IR node, fully resolved by semantic analysis); distinct types are
  nominal with layout = representation layout and explicit `as` conversions
  only; generics are monomorphized at the AST level before semantic analysis
  (explicit type arguments REQUIRED; deduction deferred); function types are
  structural with function pointer values as a Pointer to a Function record;
  overload resolution by viability and ranking
- IR invariants / provenance: all new nodes carry spans; every stage verifier
  extended (FnAddr with a GPR64 result, DistinctDecl, indirect Call with
  callee Invalid and the target operand; LIR indirect Call with the ABI
  signature of the function pointer signature); pass transition checks
  unchanged in scope
- ABI / target assumptions: x86_64-sysv-elf reference profile only;
  signatures remain scalar only (aggregate parameters by value deferred)
- Memory / lifetime: manual memory model unchanged; interpreter function
  pointer cells hold the function index and distinct cells are sized by the
  representation (vehicle scope)
- Numerical behavior: unchanged
- Security / resource behavior: generic instantiation depth limit 64 bounds
  expansion; no new runtime allocation paths in compiled code

## Evidence
| Check | Command / artifact | Result |
|---|---|---|
| Strict build | make | clean (-Werror) |
| Sanitizer build | make SAN=1 | clean (ASan+UBSan) |
| Unit tests | ./bin/unit_tests | 940 checks, 0 failures, 24 tests |
| Golden suite | python3 tests/run_tests.py ./bin/infc | 91 passed, 0 failed (plain and sanitized runs) |
| Lexer fuzz | python3 tests/fuzz_lexer.py ./bin/infc | 400 rounds, 0 failures (seed 20261222) |
| Header compile check | make verify-headers (tests/check_headers.py) | 20/20 headers pass |
| Z3 harness | python3 verification/z3/run_vcs.py | 8/8 VCs unsat as expected (2026-12-31) |

The table shows the final numbers after the wave 2 review: wave 2 extended
the unit suite with lexer test additions (936 to 940 checks) and the golden
suite with 20 new cases (71 wave 1 cases plus 20 wave 2 cases = 91); see
docs/reports/wave2-v03.md.

## Performance
- Baseline and target: none declared (development build; the IC23-PX §0.2
  target contract is a release activity)
- Benchmark evidence: none claimed
- Binary identity: bin/infc is a development artifact, not a release one

## Formal status
- Obligations affected: OB-DIST-001 added (Z3 unsat, IN_PROGRESS); no
  obligation is PROVED; Lean 4 and HOL4 work remains outstanding
- PROVED / NOT PROVED: all NOT PROVED
- Exact source and binary identity: the wave 1 working tree (integration and
  commit pending); no binary certification

## Unresolved items
- Lean 4 reconstructions checked by the kernel (all obligations), HOL4
  assurance, where clauses and the constraint vocabulary, generic argument
  type deduction, closures and lambdas syntax, operator overloading
  (object model phase), `sizeof`/`alignof`, aggregate parameters by value,
  native backend (owner reserved)

## Reviewer / owner approval still required
- Ratification of the recorded v0.3 implementation choices
  (docs/decisions.md)
