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
- Formal verification status under IC23-PX Part XX: every mandatory proof
  obligation is NOT PROVED for this milestone; no Lean 4, HOL4, or Z3
  workflow has been executed. This milestone is therefore NOT release
  certified and does not claim to be.
- No performance claims are made; no benchmarks are certified
  (IC23-PX §14, §22).
