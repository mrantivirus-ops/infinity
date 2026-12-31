# v0.3 advanced type system change review (wave 2)

## Scope
- Task: review the v0.3 wave 2 review wave itself: the defects the parallel
  review agents found, the fixes applied, the items left OPEN for the
  owner, and the final gate revalidation
- Governing document(s) and sections: INFINITY Design Document v0.4 §16.5
  (conversion rules), §16.8 (aliases and distinct types), §16.9
  (generics), §16.10 (function types), §25 Phase 3, §27-§33 (IR stage
  contracts), §28.5 (verification model), §34.2/§35.14 (target model),
  §38.8 (entry point); IC23-PX Edition 5.2 (§12.3 sanitizer validation,
  §15.3 header discipline, Part XX); skills: project-authority,
  testing-validation, formal-verification
- INFINITY status / IC23-PX rule class: review wave over PROPOSED language
  forms implemented as proposals; every wave 2 finding recorded in
  docs/decisions.md "v0.3 decision ledger"
- Owner reserved area affected? NO (instruction selection and register
  allocation remain interfaces only; the pipeline still ends at verified
  pre-RA LIR; the target model corrections are descriptive table data)

## Change
- Files changed: semantic analysis (function pointer arithmetic, indexing,
  and compound assignment rejection; void* to function pointer conversion
  removal; `const` on a function pointer type rejection; builtin function
  value rejection; overloaded `main` rejection; the dereference
  discriminator keyed on the operand; the generics depth limit
  diagnostic), the LogicalIR verifier (pointee object checks and per
  argument checks), the pass transition checks (FnAddr one to one counts;
  MIR additions), the target model (32 bit view reservations; a
  checkConsistency null guard), the interpreter (extern emulation trap
  coverage), tests (20 new golden cases; the golden 364 correction; lexer
  test additions), docs
- Observable behavior changed: new rejections (function pointer
  arithmetic, indexing, and compound assignment, E3007; the void* to
  function pointer conversion; `const` on a function pointer type, E3003;
  `&Malloc` and bare builtin names; an overloaded `main`); extern
  emulation reads (`puts`, `strlen`) trap E6001 on null, reserved, and
  out of arena addresses instead of returning empty results; golden 364
  now expects a true ambiguity under the recorded ranking rule (a test
  correction); verifier and pass transition coverage extended; the 71
  wave 1 golden cases otherwise pass unchanged
- Defects found and fixed: function pointer arithmetic, indexing, and
  compound assignment are now rejected at semantic analysis (E3007); the
  void* to function pointer conversion is removed; the dereference
  discriminator is keyed on the operand; the LogicalIR verifier gained
  pointee object checks and per argument checks; the FnAddr pass
  transition checks one to one counts; the MIR pass transition gained the
  additions of its stage; the target register view reservations were
  corrected (the ebp and esp views of the reserved rbp and rsp roots; edi
  was wrongly reserved and esp wrongly not); checkConsistency gained a
  null guard; the generics depth limit nonconvergence reports E3013;
  extern emulation reads trap E6001; golden 364 was corrected to a true
  ambiguity
- Suite extensions: 20 new golden cases (91 total with the 71 wave 1
  cases); lexer test additions (940 unit checks total)
- Why: the wave 2 review requested by the project owner
- Assumptions / open decisions: every choice recorded in
  docs/decisions.md "v0.3 decision ledger"; the OPEN items below

## Correctness and compatibility
- Language semantics: the review wave tightened rejection rules only
  (function pointer operations and conversions, builtin function values,
  the overloaded entry point); the overload ranking rule is recorded as a
  two key lexicographic score (primary: total conversions including
  literal adaptation; secondary: nonliteral conversions), and golden 345
  pins that the total count orders first
- IR invariants / provenance: the LogicalIR verifier checks object
  pointees and every argument; the SoN to MIR pass transition verifies
  indirect calls exactly and FnAddr by containment (drops are legal;
  fabrication and duplication are not); the FnAddr pass transition checks
  one to one counts; LIR carries extern declarations as addressable
  function identities (LModule externFns), so `&extern` resolves in the
  pre-RA verifier and direct calls are unchanged
- ABI / target assumptions: x86_64-sysv-elf reference profile only; the
  32 bit view reservation correction and the checkConsistency null guard
  are descriptive table integrity changes; no ABI decision changed
- Memory / lifetime: manual model unchanged; the interpreter trap
  coverage now includes extern reads (E6001) and invalid indirect call
  targets (E6002)
- Numerical behavior: unchanged
- Security / resource behavior: extern emulation reads no longer return
  empty results on invalid addresses; the generics depth limit bounds
  expansion

## Evidence
| Check | Command / artifact | Result |
|---|---|---|
| Strict build | make | clean (-Werror) |
| Sanitizer build | make SAN=1 | clean (ASan+UBSan) |
| Unit tests | ./bin/unit_tests | 940 checks, 0 failures, 24 tests |
| Golden suite | python3 tests/run_tests.py ./bin/infc | 91 passed, 0 failed (plain and sanitized runs; 71 wave 1 cases plus 20 wave 2 cases) |
| Lexer fuzz | python3 tests/fuzz_lexer.py ./bin/infc | 400 rounds, 0 failures (seed 20261222) |
| Header compile check | make verify-headers (tests/check_headers.py) | 20/20 headers pass |
| Z3 harness | python3 verification/z3/run_vcs.py | 8/8 VCs unsat as expected (2026-12-31) |

## Performance
- Baseline and target: none declared (development build; the IC23-PX §0.2
  target contract is a release activity)
- Benchmark evidence: none claimed
- Binary identity: bin/infc is a development artifact, not a release one

## Formal status
- Obligations affected: none added or changed by this wave; OB-DIST-001
  remains IN_PROGRESS (Z3 `unsat` candidate evidence); no obligation is
  PROVED; Lean 4 and HOL4 work remains outstanding
- PROVED / NOT PROVED: all NOT PROVED
- Exact source and binary identity: the wave 2 working tree (integration
  and commit pending); no binary certification

## Unresolved items
- OPEN for the owner from this review wave: const in generic substitution
  (const composition or rejection); the HIR global initializer gap (a
  global initializer representation through the stages); void*
  arithmetic; a dedicated generics depth limit diagnostic code; SoN and
  MIR VerifierContext entries
- Standing wave 1 items unchanged: Lean 4 reconstructions checked by the
  kernel (all obligations), HOL4 assurance, where clauses and the constraint
  vocabulary, generic argument type deduction, closures and lambdas
  syntax, operator overloading (object model phase), `sizeof`/`alignof`,
  aggregate parameters by value, native backend (owner reserved)

## Reviewer / owner approval still required
- Ratification of the recorded v0.3 implementation choices including the
  wave 2 additions (docs/decisions.md), and owner decisions on the five
  OPEN items above
