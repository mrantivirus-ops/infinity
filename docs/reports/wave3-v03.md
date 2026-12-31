# v0.3 wave 3 all-code standards review

## Scope
- Task: review every compiler source file against the governing standards
  and edit to compliance (the wave 3 review wave: ten parallel review
  agents over source/diagnostics/frontend/semantic/IR stages/driver plus the
  lead over target/ABI/tests/docs), then fix, re-validate, and record
- Governing document(s) and sections: IC23-PX Edition 5.2 (§12.1
  correctness, §15.1/15.2 comments and naming, §15.3 header discipline,
  §9/§16.4 build and fail-closed, Part XX); INFINITY Design Document v0.4
  §16 (type system), §27-§33 (IR stage contracts), §28.5 (verification
  model), §34-§35 (target/ABI), §38.8 (entry point); skills:
  project-authority, implementation, violation-triage,
  testing-validation, formal-verification; docs/decisions.md ledgers
- INFINITY status / IC23-PX rule class: defect fixes over the PROPOSED
  language forms as implemented; every wave 3 choice recorded in
  docs/decisions.md "v0.3 wave 3 decision ledger"
- Owner reserved area affected? NO (instruction selection and register
  allocation remain interfaces only; the pipeline still ends at verified
  pre-RA LIR; no backend algorithm was selected or prescribed)

## Change
- Files changed: lexer (exponent clamp, comment accuracy), semantic
  (shift literal adaptation, float compound rejection, fn-ptr relational
  rejection, auto restrictions, distinct member completeness, explicit
  type-arg misuse, auto fn-ptr carrier, negative literal operand typing),
  generics (const-aware identity rendering, fn-ptr shape preservation,
  depth and resource bounds, arity guards), LogicalIR (u64 literal dump,
  constant For slot, dead code, dump vocabulary), HIR (for-loop latch
  region, PtrOffset/PtrDiff/AddrOf lowering, all-paths return, Deref
  fallback), SoN (latch lowering, verifier convention notes), MIR (checked
  constant folding, plain float opcodes, verifier hardening, pass
  transition completeness), LIR (edge-argument Movs, def-use and operand
  verifier hardening), driver/interpreter (signed comparisons, structured
  exit outcome, trap classification, Ice severity, dead stores, read error),
  type table and diagnostics hardening, Makefile prerequisites, repo
  hygiene (stray tracked ELF removed), tests (13 new golden regressions
  390-402, lexer unit regression), docs
- Observable behavior changed: negative literals now compile (previously
  every program containing one failed with E4002); for-loop steps execute
  on continue paths (IR pipeline); mixed-width float compound assignment,
  fn-ptr relational comparisons, auto aggregates, auto array dims,
  distinct-wrapped recursive members, explicit type args on non-generics,
  and auto fn-ptr return carriers are newly rejected; float arithmetic
  uses plain add/sub/mul/neg MIR opcodes; interpreter signed comparisons
  and negative exit statuses are correct; LIR carries explicit edge
  argument movs; dump outputs for for-loops (HIR always; SoN/MIR/LIR when
  continue is present) and indirect-call LogicalIR rendering changed
  (recorded as test-relevant; no golden expectation required correction —
  substring pins still hold and new goldens pin the new surfaces)
- Defects found and fixed: 24 confirmed correctness defects fixed in this
  wave (full table in docs/decisions.md "v0.3 wave 3 decision ledger"),
  including four semantic-level false rejections/acceptances, the
  interpreter unsigned comparison defect, the LIR dropped edge arguments,
  the lexer signed-overflow UB, and the pre-existing negative-literal
  lowering failure exposed by the new regression goldens
- Suite extensions: 13 golden cases (104 total) and one lexer unit
  regression (952 checks total)
- Why: the wave 3 review wave requested by the project owner (iterate the
  implementation toward optimal under the standards)
- Assumptions / open decisions: every choice recorded in
  docs/decisions.md "v0.3 wave 3 decision ledger"; deferred items below

## Correctness and compatibility
- Language semantics: rejections tightened only where the recorded ledger
  already required them; no locked decision changed; the for-loop step
  execution semantics now match the interpreter and C family rules
- IR invariants / provenance: every stage verifier hardened (MIR operand
  kinds and pass transitions, LIR vreg def-use and operand legality, HIR
  unreachable-join shape extended with the latch form); all new nodes
  carry spans
- ABI / target assumptions: x86_64-sysv-elf reference profile unchanged;
  ABI layer deferred items recorded (stack-argument-area rounding,
  RetReg bank decision, aggregate guard) for the next wave; no SysV table
  values changed
- Memory / lifetime: manual model unchanged; the interpreter vehicle's
  trap taxonomy extended (step budget) and its exit sentinel restructured
- Numerical behavior: float arithmetic opcode vocabulary corrected
  (§32.7); int-to-f32 conversion single-rounded in the vehicle
- Security / resource behavior: generic expansion gained a cumulative
  1000000-node bound; lexer exponent UB removed; LIR verifier bounds
  checks added

## Evidence
| Check | Command / artifact | Result |
|---|---|---|
| Strict build | make | clean (-Werror) |
| Sanitizer build | make SAN=1 | clean (ASan+UBSan) |
| Unit tests | ./bin/unit_tests | 952 checks, 0 failures, 25 tests |
| Golden suite | python3 tests/run_tests.py ./bin/infc | 104 passed, 0 failed (plain and sanitized runs) |
| Lexer fuzz | python3 tests/fuzz_lexer.py ./bin/infc | 400 rounds, 0 failures (seed 20261222) |
| Header compile check | make verify-headers (tests/check_headers.py) | 20/20 headers pass |
| Z3 harness | python3 verification/z3/run_vcs.py | 8/8 VCs unsat as expected (2026-12-31) |
| Dump regression sweep | old vs new binary over all goldens, all dump stages | only the recorded surfaces changed (for-loop latch, indirect Call rendering, edge movs) |

## Performance
- Baseline and target: none declared (development build; the IC23-PX
  §0.2 target contract is a release activity)
- Benchmark evidence: none claimed
- Binary identity: bin/infc is a development artifact, not a release one

## Formal status
- Obligations affected: none added or changed by this wave; the 2027-01-01
  Z3 candidate rows were appended to verification/ledger.md; no
  obligation is PROVED; Lean 4 and HOL4 work remains outstanding
- PROVED / NOT PROVED: all NOT PROVED
- Exact source and binary identity: the wave 3 working tree (integration
  and commit pending); no binary certification

## Unresolved items
- The wave 3 deferred list in docs/decisions.md (verifier provenance in
  reason strings, SoN verifier strength, ABI stack-area rounding and
  verifier wiring, run_tests.py hardening, lexer UTF-8/BOM/size policies,
  parser grammar records and depth bound, semantic representation gaps,
  TypeTable interning performance)
- Standing wave 1/2 items unchanged: Lean 4 kernel-checked
  reconstructions (all obligations), HOL4 assurance, where clauses and
  the constraint vocabulary, generic argument type deduction, closures
  and lambdas syntax, operator overloading (object model phase),
  `sizeof`/`alignof`, aggregate parameters by value, native backend
  (owner reserved)

## Reviewer / owner approval still required
- Ratification of the recorded v0.3 wave 3 implementation choices
  (docs/decisions.md "v0.3 wave 3 decision ledger") and owner decisions
  on the deferred and standing OPEN items
