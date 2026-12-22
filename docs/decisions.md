# v0.1 Milestone Decisions and Assumption Ledger

## Purpose

This ledger records every decision taken by the v0.1 compiler milestone that
is not already established by the governing documents, per the
project-authority rule that `OPEN` decisions must be recorded and never
silently buried in code, and that `PROPOSED` designs are implemented as
proposals, not ratified rules.

Governing documents, in order of authority for their respective scopes:

1. `INFINITY_Design_Document_v0.4.md` (language design and compiler
   architecture; revision 0.3 §§27-48 architecture supersedes earlier
   provisional descriptions, supplemented by revision 0.4 §§49-56).
2. `cpp standard.md` (IC23-PX Edition 5.2; C++23 engineering standard for
   the compiler implementation).
3. `doc standard.md` (DOC-001; documentation standard).
4. `skills/` (operating guide for AI contributions).

## Milestone scope

The milestone implements Phase A-G of the §45 implementation order plus the
front end: source manager, diagnostics, lexer, parser, AST, semantic
analysis, LogicalIR, HIR, SoN, MIR, LIR (pre-RA state), target/ABI
descriptive tables, and the driver/test harness. Native code generation is
deliberately absent: instruction selection and register allocation are
owner-reserved algorithms (Design §1.2, §27.2, §46.1-2); only their
interfaces and correctness contracts are implemented. The AOT/JIT execution
choices are untouched.

## Decision ledger

| Topic | v0.1 choice | Basis | Status |
|---|---|---|---|
| Language subset | Scalars of §4.2 (i8-i64, u8-u64, f32, f64, bool, size, uintptr, void), postfix pointers, functions, control flow | Design §2.1 proposal | Subset of PROPOSED profile |
| Function syntax | Return type first, no `fn` keyword | Design §3.3 proposal | PROPOSED, implemented as proposal |
| `auto` inference | Infer one concrete type from initializer; requires initializer | Design §3.2, §16.3 | PROPOSED |
| Integer literal typing | Default i32 (u64 if the value does not fit i32); adapts losslessly to the declared type in initialization/assignment | Design §16.2 "documented inference/ranking rule" not fixed | Implementation choice, recorded; OPEN |
| Float literal typing | Default f64; adapts to f32 when the initializer target is f32 | same | Implementation choice, recorded; OPEN |
| Overflow semantics | All integer arithmetic is wrapping (IR ops named `*.wrap`) | Design §32.7 requires explicit semantics; source-level rule OPEN | OPEN; wrapping chosen for IR determinism |
| Source overflow diagnostics | None in v0.1 (no mandatory checking is inserted) | Design §6.4 | Consistent with LOCKED memory direction |
| Uninitialized locals | Declaration without initializer is accepted; definite-assignment analysis emits a warning on reads that cannot be proven assigned | Design §3.2 OPEN | OPEN; warning is an optional diagnostic, not a semantic rule |
| Pointer subtraction | Result type i64 | Design §4.4 says result type must be documented | Implementation choice, recorded; OPEN |
| Null literal | `null` keyword | Design §4.4 "null pointers are representable"; spelling not fixed | OPEN spelling; needed for §6.2 failure contract |
| `as` conversions | `expr as type` for numeric and pointer conversions including integer-pointer | Design §16.5 examples | PROPOSED (illustrative) |
| void* conversion | void* from Malloc/Realloc assigns to object pointers without cast | Design §4.4, §6.2 | As documented |
| Malloc/Realloc/Free | Builtin functions with §6.2 signatures | Design §6.2 LOCKED names | LOCKED names, contract implemented |
| Array indexing | `p[i]` defined as pointer-plus-index dereference | Design §4.4 | As documented |
| Entry point | `i32 main()` with no parameters; exit code from return | Design §38.8 conventional form | PROPOSED |
| String/char literals | Not in v0.1 | Design §14.1 OPEN | Deferred |
| I/O (print etc.) | Not in v0.1; conformance tests use exit codes | Design examples use print illustratively only | Deferred, OPEN |
| Modules/imports | Not in v0.1 | Design §3.5 | Deferred |
| Globals | Zero-initialized when no initializer is written | Design §38.8 constant/zero initialization split | Implementation choice, recorded |
| HIR variable representation | All mutable locals are explicit memory slots (alloca/load/store); loop-carried SSA sets are empty | Design §30.5 permits | Representation choice |
| MIR SSA form | Block-parameter SSA, no phi instructions | Design §32.2 | As specified (normative) |
| SoN effect domains | Domains of §31.5 declared; Mem, Allocation, External, World exercised by the subset | Design §31.5 | As specified |
| LIR state | Pre-RA only | Design §33.2, §46.1-2 | Boundary honored |
| Target profile | x86_64-sysv-elf reference data; selected explicitly, never host-inferred | Design §34.2, §35.14 | As specified |
| Interpreter | AST-level interpreter behind `--interpret`, a conformance test vehicle only. It is not a production execution path, not an INFINITY execution-model decision (AOT/hybrid choices are LOCKED and untouched), and IC23-PX §1.1 bans bytecode interpretation only for production application logic | Design §9; IC23-PX §1.1 | Tooling |
| Memory in interpreter | Bump arena; Malloc may return null at exhaustion; Free is accepted as no-op beyond double-free detection | Test vehicle limitation | Documented limitation |
| Serialization | Deterministic textual dumps for all IRs; binary serialization deferred (no incremental/JIT cache yet) | Design §28.6 "should" | Deferred, non-blocking |
| Register allocation/instruction selection | Interfaces plus contracts only in `compiler/codegen/backend.hpp` | Design §33.15-33.16, §46 | Owner-reserved |

## Verification and validation status for this milestone

- Unit, golden, and fuzz tests are part of the milestone (Design §12).
- Sanitizer validation builds are available via `make SAN=1` (IC23-PX §12.3).
- Formal verification status under IC23-PX Part XX: the offline
  verification workflow now exists (`verification/README.md`, obligation
  registry `verification/obligations.json`, Z3 harness
  `verification/z3/run_vcs.py` with per-query records per §34.5). Two VCs
  are discharged as `unsat` candidate evidence (OB-SM-001, OB-TT-002); per
  IC23-PX §34.6 these remain IN_PROGRESS until kernel-checked Lean 4
  reconstruction, and an `unsat` alone never sets PROVED. All other
  obligations are NOT_STARTED. No obligation is PROVED; this milestone is
  therefore NOT release certified and does not claim to be. See
  `verification/obligations.json` and `verification/ledger.md`.
- No performance claims are made; no benchmarks are certified
  (IC23-PX §14, §22).

## Build-system and environment facts (2026-12-22)

- The build system is the tracked Makefile (`make`, `make SAN=1`,
  `make test`). A parallel CMake build was created by mistake during wave
  setup and removed; the Makefile remains the single build system so that
  every component builds exactly one way.
- `compiler/ir/common/verifier.hpp` adds the Design §28.5 verification-model
  framework (VerifierContext, StageKind, per-stage `verifyModule` /
  `verifyFunction` contract) on top of the tracked contract set.
- `type_table.hpp` contract correction: the classification helpers
  (`isPointer`, `isIntegral`, ...) changed from static to const member
  functions. Classification requires the interned record; it cannot be
  computed from a bare `TypeId`. No tracked caller was affected (grep of
  the tracked contracts: zero uses of the static forms).
- Environment: g++ 14.2 (Debian), Z3 5.5.0 (pip), Linux x86-64 sandbox.
  Lean 4 and HOL4 are not yet installed; their obligations are recorded as
  NOT_STARTED with no assurance claimed.

## Wave-1 implementation decisions (recorded during verification-first push)


| Decision | Choice | Basis | Status |
|---|---|---|---|
| SoN Alloca op | son.hpp SOp gains an additive `Alloca` node producing a local slot address as a pure data computation (distinct node per HIR Alloca; type = pointer to the stored type; no effect-token edge). HIR materializes mutable locals as Alloca+Load+Store; the son.hpp contract previously had no node for the slot address, while MOpcode::Alloca exists downstream. The slot's Load/Store carry the Mem-domain tokens. | Design §30.5 (slot representation), §31.7 (address computation vs memory effect) | Additive contract change, implemented |
| SoN effect-domain set (v0.1) | Mem, Allocation, External are the domains in use; Start issues the initial token for each. Load reads the current Mem token without advancing it; Store consumes and produces Mem. Calls conservatively consume+advance Mem, Allocation, and External (§31.8 unknown-effect rule, recorded as the v0.1 conservative set). | Design §31.5/§31.6/§31.8 | Implementation decision |
| SoN control/merge conventions | control edges point at Start/IfTrue/IfFalse/LoopStart/Region; If projections via IfTrue/IfFalse; Region merges control (2+ inputs); LoopStart carries entry+backedge control (multiple backedges allowed via continue); EffectPhi merges tokens at joins and loop headers; Phi merges yielded values of value-producing ifs; Return nodes are collected into End.mergeInputs; Break contributes the current control to the post-loop Region. | Design §31.2-§31.6 | Implementation decision |
| HIR all-paths return | A non-void function whose every control path already returns (an if/else whose both regions end in Return, recursively) terminates region 0 with a valueless `Yield` as the unreachable-join marker, instead of demanding a trailing Return; the HIR verifier accepts this exact shape and downstream stages lower it to Unreachable. | Design §30.2 (one terminator per region), §30.4 (structured control) | Implementation decision |
| Reference-profile scalar size table | son.cpp and mir.cpp embed the pinned reference-profile scalar size/alignment facts (u8/i8=1 ... f64=8, pointer=8) as documented constants identical to TargetMachine::sizeOfScalar for the x86_64-sysv-elf profile; this is profile data, not host data (Design §27.3 rule 3). | Design §34.3 | Implementation decision |


## v0.2 milestone scope (systems foundation, Design §25 Phase 2)

The milestone implements the §25 Phase 2 systems-foundation subset: structs,
unions, enums, arrays and aggregate layout, string and char literals, and
`extern "C"` declarations, through the full five-stage pipeline (every stage
extended additively and re-verified) plus the interpreter vehicle. Native
code generation remains untouched: instruction selection and register
allocation stay owner-reserved (§46.1-2) and the pipeline still ends at
verified pre-RA LIR.

### v0.2 decision ledger

| Topic | v0.2 choice | Basis | Status |
|---|---|---|---|
| Composite type references | Elaborated form only (`struct N v;`, `union N`, `enum N`); bare-name type references are deferred with `type` aliases | Design §4.3/§16; grammar ambiguity with expression statements | Implementation choice, recorded |
| Composite tag namespace | Separate namespace from functions/variables (C-family tag rule); enumerators are ORDINARY identifiers (collide with functions/variables) | Design §4.3, C-family convention | Implementation choice, recorded |
| Composite declarations | Top-level only; trailing `;` after `}` required; empty composites rejected (empty-struct size is §14.3 OPEN; zero-size aggregates break the frame model) | Design §14.3 | Implementation choice, recorded |
| Struct layout | §36.3 native default: declaration order, natural alignment, size rounded to strictest field alignment; identical to the C rule for the eligible subset on x86_64-sysv-elf (also C-compatible for FFI) | Design §36.3 | As specified; Z3 candidate evidence OB-LAY-001 |
| Union layout | §36.4: largest member rounded to strictest member alignment; all members at offset 0; no implicit tag | Design §36.4 | As specified; Z3 OB-LAY-002 |
| Enum representation | i32; enumerators auto-increment from the previous (explicit `= N` allowed, values must fit i32); nominal type, no implicit enum/int mixing; `==`/`!=` within the same enum; explicit `as` conversions both ways | Design §4.3 ("representation and payload model need explicit definition") | Implementation choice, recorded; tagged unions deferred (§14.2) |
| Arrays | C-family postfix declarator `i32 m[4][5]` (array of 4 of array of 5); decay `array(E,N) -> E*` as an explicit ConvKind::ArrayToPointer (§29.7); indexing is pointer-plus-index deref (§4.4); no array parameters, initializers, or assignment in v0.2; `&arr` yields pointer-to-array (C semantics) | Design §4.4 | As documented + recorded restrictions |
| Aggregates by pointer | Struct/union/array parameters, returns, assignment, and initializers are rejected (diagnostics E3014/E3003); by-value aggregate ABI classification is deferred with the owner's backend work | Design §35 (classifier scope) | v0.2 restriction, recorded |
| String literals | `u8*` to immutable NUL-terminated static data; implemented as synthesized const globals `__str.N` of type `u8[len+1]` with per-module data tables, deduplicated by content; representation itself stays OPEN (§14.1) | Design §14.1, §4.2 table | v0.2 typing decision; OPEN preserved |
| Char literals | `u8` byte value; escapes `\n \t \r \0 \\ \" \' \xNN` (1-2 hex digits); `char`/`rune` types deferred with encoding (§14.1) | Design §4.2 | Implementation choice, recorded |
| extern declarations | `extern "C" ret name(params);` — the §21.1 PROPOSED form; only the "C" convention; scalar-only signatures; no body | Design §21.1 | Implemented as the documented proposal |
| Member access | `base.field`; `->` deferred (not a documented proposal); `(*p).x` is the pointer form; HIR/SoN model it as a pure MemberAddr address computation; byte offsets come from the pinned reference-profile layout facts in MIR | Design §4.3, §31.7 | Implementation choice, recorded |
| IR additive changes | LOp: StructDecl/UnionDecl/EnumDecl/ExternFn/Member; HOpcode/SOp: MemberAddr; ConvKind: ArrayToPointer; per-stage `stringData` tables; TypeLayout::strideBytes | Design §28.5 (additive contract changes, wave-1 precedent) | Additive, implemented |
| Interpreter composites | Reference-profile layout service (§34.3) supplies sizes/alignments/member offsets; cells sized by declared type; extern emulation: puts, putchar, strlen (anything else traps as a documented vehicle limitation) | Test-vehicle scope | Implementation choice, recorded |
| Definite-assignment | Member/index assignment-target bases are address computations, not value reads: no uninit warning (dereference operands keep it) | Design §3.2 OPEN | Implementation choice, recorded |
| `sizeof`/`alignof` | Deferred (§28.3 target-dependent queries) | Design §28.3 | Deferred |
| v0.1 fixes carried in | Interpreter: stray `INFT_TRACE` debug printf and 10M-frame TEMP call-depth limit removed (back to the documented 4096); Ident loads now use the declared (pre-conversion) cell type, fixing a latent qualification-conversion defect | Wave-1 review | Fixed, regression-tested |

### v0.2 verification and validation status

- Unit (914 checks/23 tests), golden (48 cases: 12 conformance, 13 negative,
  dump surface, interpreter extern trap), and lexer fuzz (400 rounds,
  seed 20261222) all pass; ASan/UBSan validation build available via
  `make SAN=1` (IC23-PX §12.3).
- New Z3 obligations OB-LAY-001/002/003 discharge as `unsat` candidate
  evidence over the documented layout rules (QF_NIA; the struct VC models
  a three-field representative arity — the arity-generic induction is Lean
  work). No obligation is PROVED; Lean 4/HOL4 remain NOT_STARTED/IN_PROGRESS
  and no release certification is claimed.
- The interpreter still ends the pipeline at verified pre-RA LIR; native
  execution is gated on the owner-reserved backend (OB-CHAIN-001 unchanged).
