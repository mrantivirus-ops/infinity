# v0.2 systems-foundation change review

## Scope
- Task: implement the v0.2 milestone (Design §25 Phase 2 systems foundation)
- Governing document(s) and sections: INFINITY Design Document v0.4 §4.3/§4.4
  (composites, arrays), §21.1 (extern "C"), §14.1 (text literals),
  §29-§33 (IR stage contracts), §36.3-36.5 (layout), §46 (owner-reserved);
  IC23-PX Edition 5.2 (validation, Part XX); skills: project-authority,
  implementation, testing-validation, formal-verification
- INFINITY status / IC23-PX rule class: PROPOSED language forms implemented
  as proposals; layout rules as specified; all v0.2 implementation choices
  recorded in docs/decisions.md
- Owner-reserved area affected? NO — instruction selection and register
  allocation remain interfaces only; the pipeline still ends at verified
  pre-RA LIR

## Change
- Files changed: token/lexer (string+char literals, keywords, Dot),
  ast/parser (composite/extern declarations, array declarators, member
  access), semantic (composite registry, decay, externs, enums, aggregate
  restrictions), all five IR stages (Member addressing, stringData tables,
  ConvKind::ArrayToPointer; additive ops only), target layout service
  (§36.3-36.5), interpreter (composite storage, extern emulation), tests,
  verification suite, docs
- Observable behavior changed: new accepted programs (structs/unions/enums/
  arrays/strings/extern "C" calls); previously-empty diagnostics now reject
  empty composites; two v0.1 interpreter defects fixed (INFT_TRACE debug
  printf, TEMP 10M call-depth limit, qualification-conversion load type)
- Why: the v0.2 milestone requested by the project owner
- Assumptions / open decisions: every choice recorded in docs/decisions.md
  "v0.2 decision ledger"

## Correctness and compatibility
- Language semantics: §4.3/§4.4 proposals; nominal composites; C-family
  arrays with decay; enum i32 representation (recorded)
- IR invariants / provenance: all new nodes carry spans; every stage's
  verifier extended (LogicalIR Member/decl nodes, HIR MemberAddr, SoN
  MemberAddr, MIR decay casts, LIR layout-sized frames); pass-transition
  checks unchanged in scope
- ABI / target assumptions: x86_64-sysv-elf reference profile only;
  signatures remain scalar-only (aggregate-by-value deferred)
- Memory / lifetime: manual model unchanged; interpreter cells sized by
  declared type; no new runtime allocation paths in compiled code
- Numerical behavior: unchanged
- Security / resource behavior: string data read within the fixed arena;
  lexer recovery on malformed literals (documented)

## Evidence
| Check | Command / artifact | Result |
|---|---|---|
| Strict build | make | clean (-Werror) |
| Sanitizer build | make SAN=1 | clean (ASan+UBSan) |
| Unit tests | ./bin/unit_tests | 914 checks, 0 failures, 23 tests |
| Golden suite | python3 tests/run_tests.py ./bin/infc | 48 passed, 0 failed |
| Lexer fuzz | python3 tests/fuzz_lexer.py ./bin/infc | 400 rounds, 0 failures (seed 20261222) |
| Z3 harness | python3 verification/z3/run_vcs.py | 7/7 VCs unsat as expected |

## Performance
- Baseline and target: none declared (development build; IC23-PX §0.2 target
  contract is a release activity)
- Benchmark evidence: none claimed
- Binary identity: bin/infc is a development artifact, not a release one

## Formal status
- Obligations affected: OB-LAY-001/002/003 added (Z3 unsat, IN_PROGRESS);
  no obligation is PROVED; Lean/HOL4 work remains outstanding
- PROVED / NOT PROVED: all NOT PROVED
- Exact source and binary identity: this commit; no binary certification

## Unresolved items
- Lean 4 kernel-checked reconstructions (all obligations), HOL4 assurance,
  sizeof/alignof, bare-name type aliases, `->`, tagged unions/pattern
  matching, aggregate-by-value ABI, native backend (owner-reserved)

## Reviewer / owner approval still required
- Ratification of the recorded v0.2 implementation choices (docs/decisions.md)
