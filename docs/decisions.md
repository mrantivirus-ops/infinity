# v0.1 Milestone Decisions and Assumption Ledger

## Purpose

This ledger records every decision taken by the v0.1 compiler milestone that
is not already established by the governing documents, per the
project-authority rule that `OPEN` decisions must be recorded and never
silently buried in code, and that `PROPOSED` designs are implemented as
proposals, not ratified rules.

Governing documents, in order of authority for their respective scopes:

1. `INFINITY_Design_Document_v0.5.md` (language design and compiler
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

## v0.3 milestone scope (advanced type system, Design §25 Phase 3)

The milestone implements the §25 Phase 3 advanced type system subset: type
aliases, distinct types, generic functions and generic structs monomorphized
at the AST level, function pointer types, function values with indirect
calls, and function overloading with `auto` return inference through calls,
through the full pipeline of five stages (every stage extended additively
and verified again) plus the interpreter vehicle. Native code generation remains
untouched: instruction selection and register allocation remain reserved to
the owner (§46.1-2) and the pipeline still ends at verified pre-RA LIR.

### v0.3 decision ledger

| Topic | v0.3 choice | Basis | Status |
|---|---|---|---|
| Type aliases | Transparent; alias names live in an ordinary type name namespace; an alias resolves to the aliased TypeId; cycles are rejected as unknown name | Design §16.8 | PROPOSED, implemented as proposal |
| Distinct types | Nominal Distinct TypeId over the representation; layout = representation layout; conversions between distinct and representation use explicit `as` only, in both directions; no implicit conversions in or out, not even literal adaptation | Design §16.8 | PROPOSED, implemented as proposal |
| Bare named type references | Aliases and distinct only; bare struct/union/enum tags still require the elaborated form | Design §4.3/§16 (v0.2 elaborated form decision) | Implementation choice, recorded |
| Named reference parsing | The parser accepts an Identifier in type position as a named reference; whether the name resolves is decided by semantic analysis (E3001), not by the parser. In statement position, an Identifier followed by an Identifier opens a declaration unambiguously, and an Identifier followed by `<` is resolved toward the declaration when a silent type parse succeeds and ends at the declared name (the C family ambiguity). Some invalid input therefore shifts from parser diagnostic codes to the semantic unknown name code (E3001); recorded consequence | Design §16.8/§16.9; C family ambiguity rule | Implementation choice, recorded |
| Cast targets | `as` additionally admits a bare named target (`x as AccountID`) that names an alias or a distinct type (Design §16.8 explicit conversions); the composite cast surface is unchanged, the elaborated enum reference stays the only directly spelled composite target, and struct or union keywords are rejected after `as` | Design §16.8, §16.5 | Implementation choice, recorded |
| Generic functions | Monomorphization at the AST level before semantic analysis; explicit type arguments REQUIRED at call sites; deduction from argument expression types is deferred, because it requires resolved types before expansion; instance names render Name<arg>; instantiation depth limit 64 | Design §16.9 | PROPOSED, implemented as proposal; deduction deferred (§16.9 OPEN) |
| Generic structs | Instantiation by named reference with type arguments; references are rewritten to elaborated composite references with rendered instance names | Design §16.9 | PROPOSED, implemented as proposal |
| Generic parameter lists | A generic parameter list sits after the declaration name, between the name and the parameter list (`T Maximum<T>(T a, T b)`) or between the composite tag name and the body (`struct Box<T>`), with identifier parameters only; a `>>` closing the list is unbalanced in a declaration and is a diagnostic, because no valid v0.3 declaration nests a second angle level around it | Design §16.9 | Implementation choice, recorded |
| `>>` in type argument lists | A `>>` inside a type argument list closes two nested levels (the split token rule); the split credit propagates to the enclosing list, and a leftover split at the outermost level is reported as unbalanced source | Design §16.9 (nested instance syntax) | Implementation choice, recorded |
| Where clauses and constraints | Deferred; the constraint vocabulary remains OPEN | Design §16.9, §14.2 | Deferred, OPEN preserved |
| Function pointer types | Spelled ret(*)(params); TypeTable representation as a Pointer whose pointee is a Function record; structural signature interning | Design §16.10 | PROPOSED, implemented as proposal |
| Function pointer declarators | The reference's pointerDepth counts the return type's postfix stars; the `(*)` marker adds no depth, because the pointer level over the Function record is the isFnPtr flag itself; a pointer to a function pointer and `const` on the function pointer form are parser diagnostics, and `const` on a function pointer type is rejected at semantic analysis (E3003); deferred with the qualifier model | Design §16.10 | Implementation choice, recorded; forms deferred |
| Function values | `&f` on a function or extern declaration; overload sets with one candidate only; a bare function name is a value when unambiguous | Design §4.5, §16.10 | Implementation choice, recorded |
| Indirect calls | p(args) and (*p)(args); callee Invalid plus the target operand through every IR stage; LIR indirect Call with the ABI signature of the function pointer signature | Design §29-§33 (IR stage contracts) | Implementation choice, recorded |
| Dereference of a function pointer | `(*p)` on a function pointer lowers to the operand value itself (the C family rule: a dereferenced function pointer denotes the function, so an indirect call consumes the value as its callee target); the LogicalIR Deref invariant applies to object pointees only | Design §16.10; C family rule | Implementation choice, recorded |
| Function overloading | Same name with distinct parameter lists; viability = arity + implicit conversion; ranking is a two key lexicographic score: primary = fewest conversions of any kind (literal adaptation counts), secondary = fewest nonliteral conversions; a tie on both keys is ambiguity; identical signatures are rejected as duplicates; golden 345 pins that the total count orders first | Design §25 Phase 3 "overload resolution" | Implementation choice, recorded |
| `auto` through calls | Infers the return type of the selected overload | Design §16.3 | Recorded extension of the v0.1 `auto` decision |
| Operator overloading | Deferred: the §5.6 candidate form needs aggregate parameters passed by value and an implicit receiver, both deferred to the object model phase | Design §5.6 | Deferred, reason recorded |
| Closures and lambdas | Deferred; the syntax remains OPEN | Design §14.1 | Deferred, OPEN preserved |
| IR additive changes | LOp/HOpcode/SOp/MOpcode gain FnAddr; LOp gains DistinctDecl; indirect Call forms in every stage; stage verifiers extended | Design §28.5 (additive contract precedent) | Additive, implemented |
| FnAddr dump vocabulary | The LogicalIR dump renders FnAddr in CamelCase, matching that stage's vocabulary (SymRead, VarDecl, Deref); the HIR, SoN, and MIR dumps render their function address nodes lowercase (`fnaddr`), matching their stage vocabularies; a dump surface decision with no semantic content | Design §28.6 (deterministic dumps) | Implementation choice, recorded |
| Interpreter | Function pointer cells hold the raw FunctionId widened to the 64 bit pattern, and zero means null; distinct cells are sized by the representation | Test vehicle scope | Implementation choice, recorded (vehicle scope limitation) |
| Type aliases in IR | No node: aliases are transparent and fully resolved by semantic analysis | Design §16.8 | Implementation choice, recorded |
| Definite assignment slot vector | restoreAssigned restores the snapshot and keeps the slot vector sized in parallel with the symbol table (slots of symbols declared inside a branch stay zero filled); the v0.1 restore shrank the vector, symbols declared inside a branch desynced it, and the desynced access was a latent heap overflow found by the sanitizer validation run of the golden suite; recorded as a v0.1 fix carried into v0.3 | Wave 1 integration; IC23-PX §12.3 | Fixed |
| backend.hpp standalone compile | The reserved interface header's unqualified lir, mir, and semantic references were qualified (ir::lir::LModule, ir::mir::MModule, semantic::AnalysisResult) after tests/check_headers.py found that it did not compile standalone; fixed by qualification only, with no interface change | IC23-PX §15.3; Design §46 (the reserved backend interface) | Fixed; interface unchanged |
| Frame pointer register overlap | checkConsistency allows exactly the frame pointer register (rbp on the reference profile) to be both preserved under the SysV psABI §35.14 table and reserved as the frame pointer (§33.11/§37.3); any other such overlap remains an inconsistency | Design §35.14, §33.11, §37.3 | Fixed; descriptive integrity check |
| Golden expectation corrections | Two golden expectations were corrected during integration: 344_fnptr arithmetic (the exit value of the three indirect call results) and 353_dump_logical_distinct (the strict distinct cast chain `41 as u64 as AccountID`, because a literal does not cross directly into a distinct type); test corrections, no language change | Wave 1 integration | Test correction, recorded |
| Sanitizer evidence scope | The sanitizer validation build alone does not establish memory safety (IC23-PX §12.3): the golden suite must also run under that build; the v0.2 evidence table recorded the build only, and the v0.3 milestone records both the build and the sanitized run | IC23-PX §12.3 | Evidence note, recorded |
| Function pointer conversions | Implicit conversion into a function pointer type is the null literal only; explicit `as` admits none (no signature crossing, no void* to function pointer, no function pointer to uintptr); comparisons follow the same conversion rule | Design §16.10 | Implementation choice, recorded |
| Function pointer arithmetic | Arithmetic, indexing, and compound assignment on a function pointer value are rejected at semantic analysis (E3007): element scaling needs an object pointee | Design §16.5, §16.10 | Implementation choice, recorded |
| Function pointer equality | `==` and `!=` are accepted within one function pointer type, or against null, only | Design §16.10 | Implementation choice, recorded |
| Overloaded `main` | An overloaded `main` is rejected: the entry point must resolve uniquely | Design §38.8 | Implementation choice, recorded |
| Builtin function values | Builtins have no function value: `&Malloc` and bare builtin names are rejected; only user and extern functions are addressable | Design §4.5, §6.2 | Implementation choice, recorded |
| Array declarator counts | Declarator counts use the u32 count model, and a violating count is diagnostic E3015; a v0.2 era gap now recorded | Design §4.4; v0.2 arrays decision | Recorded; v0.2 era gap documented |
| Distinct over distinct | Not constructed: the representation is unwrapped once at the declaration, so a distinct type whose representation is another distinct type uses the unwrapped representation | Design §16.8 | Implementation choice, recorded |
| Alias and distinct target resolution | Targets resolve eagerly at the declaration; a forward target, declared later in the unit, is an unknown name | Design §16.8 | Implementation choice, recorded |
| Generic expansion fixpoint | The depth limit 64 is implemented as 64 fixpoint rounds, one nesting level per round; nonconvergence is reported as E3013, a borrowed code, because no dedicated code exists | Design §16.9 | Implementation choice, recorded; dedicated diagnostic code OPEN |
| Generic instance identity | The rendered instance name is the instance identity and the dedup key; inner arguments are instantiated before outer ones, so nested instance names render like `Box<struct Box<i32>>` | Design §16.9 | Implementation choice, recorded |
| Generic declaration removal | Generic declarations are removed from the unit after expansion; an uninstantiated generic produces one Note and contributes no code | Design §16.9 | Implementation choice, recorded |
| Generic misuse diagnostics | Not a generic: E3001; type argument arity mismatch: E3006; duplicate generic names and duplicate type parameters: E3002; missing explicit type arguments: E3001 | Design §16.9; diagnostics contract | Implementation choice, recorded |
| const in generic substitution | Generic substitution drops const qualifiers today | Design §16.9 corner | OPEN; owner decision needed on const composition or rejection; no silent rule adopted |
| LIR extern identities | LIR carries extern declarations as addressable function identities (LModule externFns, function table order), so `&extern` resolves in the pre-RA verifier; direct calls are unchanged | Design §33, §21.1 | Implementation choice, recorded |
| HIR global initializers | HIR drops global initializers; the gap is visible with function pointer globals | Design §27.6 | Gap recorded; owner decision needed on a global initializer representation through the stages |
| MIR pure node placement | Latest common dominator placement; dead pure nodes may be dropped; the SoN to MIR pass transition verifies indirect calls exactly and FnAddr by containment (drops are legal; fabrication and duplication are not) | Design §32; §28.5 | Implementation choice, recorded |
| Distinct memory op layering | SoN computes the unwrapped representation size into the recorded accessSize/align; MIR carries it; the MIR local pinned scalar table does not unwrap distinct | Design §16.8, §31, §32 | Implementation choice, recorded |
| ABI distinct handling | ABI pieces keep the source level (possibly distinct) type while class and size decisions use the unwrapped representation; an indirect call signature records no FunctionId | Design §35 | Implementation choice, recorded |
| FnAddr LIR descriptor | The function identity lives in the callee field with zero explicit operand slots; the result class is GPR64; the final encoding is a pseudo mirroring global address materialization | Design §33 | Implementation choice, recorded |
| 32 bit view reservations | Corrected: the ebp and esp views of the reserved rbp and rsp roots are reserved; edi was wrongly reserved and esp wrongly not | Design §34.2 | Fixed; descriptive table correction |
| Indirect call runtime contract | An invalid indirect call target traps E6002; evaluation order is the callee value, then target resolution, then the arguments left to right | Design §16.10; interpreter trap taxonomy | Implementation choice, recorded |

### v0.3 verification and validation status

- The v0.3 milestone gates are: the strict build (`make`), the sanitizer
  validation build (`make SAN=1`), the unit suite, the golden suite, the
  lexer fuzz run, and the new standalone header compile check
  (`make verify-headers`, tests/check_headers.py; IC23-PX §15.3 requires
  headers to minimize unnecessary dependencies).
- Gate results after the wave 2 review (recorded 2026-12-31; full tables
  in docs/reports/wave1-v03.md and docs/reports/wave2-v03.md): strict build
  and sanitizer build pass; unit suite 940 checks, 0 failures, 24 tests;
  golden suite 91 of 91 cases under the plain build and under the sanitizer
  build (the 71 wave 1 cases plus 20 wave 2 review cases; IC23-PX §12.3:
  the build alone does not establish memory safety, so the suite must also
  run sanitized); lexer fuzz 400 rounds, 0 failures, seed 20261222; header
  check 20 of 20 headers compiling standalone; Z3 harness
  (verification/z3/run_vcs.py) 8 of 8 VCs `unsat`, with candidate rows
  appended to verification/ledger.md.
- New Z3 obligation OB-DIST-001 (distinct layout equals the representation
  layout for the pinned reference profile scalar table) discharged as `unsat`
  candidate evidence by vc-0008; per IC23-PX §34.6 an `unsat` result never
  sets PROVED, and the obligation stays IN_PROGRESS pending Lean
  reconstruction.
- No obligation is PROVED; the milestone is NOT release certified and does
  not claim to be. See `verification/obligations.json` and
  `verification/ledger.md`.
- No performance claims are made; no benchmarks are certified
  (IC23-PX §14, §22).

## v0.3 wave 3 review wave (all-code standards review)

Wave 3 reviewed every compiler source file against IC23-PX Edition 5.2, the
INFINITY Design Document v0.5, the skills, and this ledger (ten review agents
plus the lead over target/ABI/tests/docs). This section records the fixes
applied and the decisions they encode.

### v0.3 wave 3 decision ledger

| Topic | Wave 3 choice | Basis | Status |
|---|---|---|---|
| Float arithmetic vocabulary | MIR gains plain Add/Sub/Mul/Neg opcodes (dump names add/sub/mul/neg) for float arithmetic; the *.wrap family is integral-only and the MIR verifier now enforces the split (wrap family requires integral operands, plain family requires float) | Design §32.7 (opcodes must state exact overflow semantics; wrapping names lie for floats) | Implementation choice, recorded |
| For-loop step on continue | HIR lowers the loop step into a dedicated latch region (the loop op's regionB); SoN lowers the latch as a Region merging the body fall-through and every continue path, and the step ops run under the latch before the back edge; break/return bypass the latch; no-continue loops keep byte-identical SoN/MIR/LIR dumps | C-family semantics pinned by the interpreter; Design §30.4/§31.2 | Defect fix, recorded |
| For without condition | The LogicalIR For operand layout always carries an explicit condition slot (a synthesized LitBool true when the source omits the condition); [init?][cond][step?]body | Design §27.3 rule 6 (no silent encoding ambiguity) | Defect fix, recorded |
| Negative literals | The IntLit operand of a literal-aware Neg now carries its own checked type (the Neg branch previously left it untyped and every negative literal failed LogicalIR lowering with E4002; no earlier golden exercised a negative literal) | Design §29.10 | Defect fix, recorded; regression goldens 399/402 |
| MIR edge arguments into LIR | LIR lowering emits explicit Mov instructions at the end of each predecessor block materializing the destination block's parameter vregs (the delegated phi-lowering-at-predecessor convention); the pre-RA verifier now rejects used-but-never-defined vregs | Design §27.6/§33; IC23-PX §12.1 | Defect fix, recorded; golden 401 pins the movs |
| Interpreter exit sentinel | runInterpreter returns a structured InterpreterResult {Completed, Trapped, Defect, status}; the driver maps only genuine trap/defect outcomes to exit 4/3; a normal return of -1/-2 produces the program's own POSIX status (255/254) | Design §38.8; POSIX status conventions | Defect fix, recorded; golden 402 |
| Interpreter step budget | Execution budget exhaustion (100000000 steps) is a trap-class outcome (exit 4 family), not an Ice compiler defect | Recorded trap taxonomy | Reclassification, recorded |
| Interpreter comparisons | Signed relational comparisons use the operand's (lhs) type signedness, not the comparison node's bool type | Design §16.2 signedness rules | Defect fix, recorded; golden 399 |
| Generic instance identity | renderTypeRef renders const bindings and const pointees exactly as TypeTable::toString, so instances differing only by const no longer collide on the rendered identity | §16.4 qualifiers compose predictably | Defect fix, recorded |
| Generic fn-ptr carriers | walkTypeRef/cloneTypeRef preserve the isFnPtr/fnParamTypes shape when substituting or rewriting (a generic instance as the return carrier of a fn-ptr type) | §16.10 | Defect fix, recorded |
| Generic expansion budget | Cumulative 1000000-cloned-node resource bound across fixpoint rounds; exhaustion reports the E3013 non-convergence path naming the budget | IC23-PX resource bounds enforced | Implementation choice, recorded |
| Pointer depth substitution | cloneTypeRef rejects summed pointer depths over 255 (E3003-class diagnostic at the substitution site) instead of narrowing | IC23-PX §12.1 conversions | Defect fix, recorded |
| Shift literal adaptation | Shl/Shr adapt a literal count to the left operand's type (the same recorded adaptation rule as the other arithmetic); non-literal mismatched counts remain an error | Recorded literal adaptation rule | Defect fix, recorded; golden 390 |
| Float compound assignment | Mixed-width float compound assignment (f32 op= f64 value) is rejected (no non-literal f64<->f32 conversion exists in the subset) | Recorded conversion rule | Defect fix, recorded; golden 391 |
| Fn-ptr relational comparisons | <, <=, >, >= on function pointer values are rejected (E3007); ==/!= within one fn-ptr type or against null remain | Recorded fn-ptr equality rule | Defect fix, recorded; golden 392 |
| auto restrictions | auto declarations reject aggregate initializers and postfix array dims exactly like the explicit-typed branches; auto is rejected as a fn-ptr return carrier (E3011) | Recorded v0.2 aggregate restriction; §16.3 | Defect fix, recorded; goldens 393/394/397 |
| Distinct member completeness | Struct-field completeness unwraps distinct, so distinct-over-composite members undergo the by-value recursion check | Design §36.3 layout safety | Defect fix, recorded; golden 395 |
| Explicit type args on non-generics | A call with explicit type arguments whose callee resolves to a non-generic function or an fn-ptr variable reports E3001 | Recorded generic misuse diagnostics | Defect fix, recorded; golden 396 |
| u64 literal dump | The LogicalIR LitInt dump renders the unsigned 64-bit pattern for unsigned node types (storage keeps the two's-complement payload) | Deterministic dumps (§28.6) | Defect fix, recorded |
| HIR all-paths return | Statements after an all-paths-return if/else are dropped as unreachable (the terminated-region rule) instead of falsely erroring | Recorded all-paths-return decision | Defect fix, recorded |
| HIR PtrOffset/PtrDiff/AddrOf | PtrOffset and PtrDiff expressions lower to their dedicated HIR opcodes (PtrDiff result i64); AddrOf of a non-symbol place routes through placeAddress | Design §30.3 operand typing | Defect fix, recorded |
| LIR verifier hardening | The pre-RA verifier now rejects terminator instructions in non-final position, explicit reserved physical-register operands, memory-operand index/scale violations, call clobber-mask divergence, pseudos without expansion, empty function block sets, non-power-of-two or oversized frame alignments, and used-but-undefined vregs | Design §33.14 | Verifier hardening, recorded |
| MIR verifier hardening | The MIR verifier now checks condbr condition typing, load/store pointee agreement (distinct-unwrapped), unreachable cycles, stringData survival and output-only fabrication in pass transitions | Design §32.14; §28.5 | Verifier hardening, recorded |
| Stage-verification severity | Stage verification failures report at Ice (compiler-defect class) | Design §28.5; verifier.hpp contract | Defect fix, recorded |
| Lexer exponent clamp | The out-of-range exponent accumulator clamps symmetrically (+-1000000), removing a signed-overflow UB on 19+ digit negative exponents | IC23-PX §12.1 | Defect fix, recorded; unit regression added |
| Diagnostics identity | Consecutive-duplicate suppression includes notes; jsonEscape escapes bytes >= 0x80 as \u00XX (machine output always valid JSON) | Recorded diagnostics contract | Defect fix, recorded |
| Type table | defineComposite rejects divergent member/name arrays; toString(Invalid) renders <invalid>; dead PtrKey/mutable removed; comments corrected | §28.4 | Hardening, recorded |
| Makefile | unit_tests gains header prerequisites (no stale test binary); make test keeps verify-headers strictly first under -j via an order-only prerequisite | IC23-PX §9/§16.4 | Build fix, recorded |
| Repository hygiene | A stray 554 KiB ELF binary (core) tracked in git was removed and ignored | Repo hygiene | Fixed, recorded |
| Exit codes text | cli usage documents E6001/E6002 under exit 4 and version reports 0.3 | DOC-001 | Doc fix, recorded |

### v0.3 wave 3 verification and validation status

- Gates after the wave (recorded 2026-12-31): strict build and sanitizer
  build pass; header check 20 of 20; unit suite 952 checks, 0 failures,
  25 tests; golden suite 104 of 104 cases (94 prior cases plus the wave 3
  regressions 390-402) under the plain build and under the sanitizer build;
  lexer fuzz 400 rounds, 0 failures, seed 20261222; Z3 harness 8 of 8 VCs
  `unsat`.
- No obligation is PROVED; the wave does not change any obligation status
  except appending the 2026-12-31 Z3 candidate rows. The milestone remains
  NOT release certified.
- No performance claims are made; no benchmarks are certified (IC23-PX
  §14, §22).

### v0.3 wave 3 deferred items (recorded for later waves / owner decisions)

- Per-finding source provenance in stage verify() reason strings (§28.5
  letter) across LogicalIR/HIR/SoN/MIR/LIR — the VerifierContext entry
  points exist; wiring spans into the driver's failure reports is open.
- SoN verifier strength: Phi/EffectPhi input counts vs merge predecessor
  counts, reachability from Start, cycle classification beyond the
  creation-order proxy, per-opcode multiset conservation in pass
  transitions.
- ABI layer: outgoing stack-argument area rounding to the 16-byte call
  boundary (currently unrounded, deviation documented in abi.cpp); the
  scalar-result RetReg bank decision vs sourceType distinct-unwrapping;
  aggregate rejection guard in classify; wiring verifyLoweredSignature/
  verifyAgreement and TargetMachine::checkConsistency into a gate.
- run_tests.py hardening: explicit UTF-8 decoding, timeout handling,
  rejection of vacuous expectations, exact-match mode for dump cases.
- Lexer: UTF-8 strictness decision (overlong/surrogate/above-range
  acceptance), leading BOM policy, file-size bound vs uint32 span model.
- Parser: `as` binding level (comments vs code discrepancy), mandatory
  braces, `f(void)` idiom, Ident* statement-position pointer declarations,
  parse-depth bound, call-position Name<...> disambiguation record.
- Semantic: compound pointer assignment representation; extern main entry;
  void object declarations; void* arithmetic OPEN item (wave 2 standing);
  front-end depth budget.
- TypeTable interning O(n) scans (Directive 001) — measured optimization
  deferred pending benchmarks.

### Owner revision 0.5 event (recorded during wave 3 integration)

The project owner uploaded `INFINITY_Design_Document_v0.5.md` and deleted
the v0.4 file on the remote during wave 3 integration. The revision is
additive: sections 1-56 are unchanged and sections 57-62 add PROPOSED
facilities (optional formal-verification layer, real-time profile,
compiler observability, advanced type extensions, extended targets) plus
the section 62 OPEN decision list. No locked decision changed; the
five-stage IR pipeline, manual memory model, AOT-first execution
choices, and owner-reserved backend algorithms are untouched. The lead
read the complete revision-0.5 delta at integration; reference updates
(README, skills, this ledger) are recorded above. The v0.3 milestone
scope is unaffected; sections 57-62 remain unimplemented proposals.

## v0.4 milestone: owner backend algorithm selection (2027-01-01)

The project owner exercised the two §46.1/§46.2 reserved decisions:

1. **Instruction selection: bidirectional selection.** A table driven
   selection scheme with an upward cost accumulation pass over the
   operation patterns of each MIR expression tree, followed by a downward
   emission pass that applies the minimum cost cover. The pattern table
   carries multiple alternatives per operation (fused address forms,
   immediate width forms, branch relation forms) so the two directions
   select among real alternatives.
2. **Register allocation: iterated register coalescing.** Graph coloring
   over the interference graph with move coalescing under conservative
   Briggs and George tests, simplify, freeze, select, and spill phases,
   iterated until every virtual register has a legal location.

Milestone scope (Design §45 Phase H, first target and object emission).
The following implementation decisions are recorded for owner
ratification:

- Target profile: x86_64-sysv-elf, the repository reference profile
  (§35.14). This answers §46.6 for this milestone.
- Object format: ELF64 relocatable objects with an integrated machine code
  encoder; no external assembler (§46.8, §46.9 integrated writer).
- Linker: the platform linker invoked through a documented driver
  interface (§38.6 step 1); the driver records linker identity in its
  command report (IC23-PX §9.9 manifest lite for development builds).
- Link model: static style, non position independent executable where the
  platform linker supports it (§38.5). Symbol addressing uses absolute
  64 bit forms; external calls use PLT form relocations.
- Branch policy: 32 bit relative branches only; no rel8 sizing pass in
  this milestone (correctness first; code size is not a declared
  performance objective for a development conformance vehicle).
- Frame policy: caller frame pointer omitted; rsp relative addressing
  after a fixed frame size; callee saved registers are saved and restored
  through memory slots inside the frame (one slot per distinct register;
  the recorded implementation form of the push/pop concept, recorded in
  the wave records below); the outgoing argument area rounds to the 16
  byte call boundary (closes the wave 3 deferred ABI rounding item).
- Runtime boundary: the language builtin interface (Malloc, Realloc,
  Free — §6.2 LOCKED builtins; wave 3 corrects this row's earlier `print`
  mention: no print builtin exists in v0.4) and program-declared platform
  libc symbols (puts) resolve as external C ABI symbols — the builtins from
  the documented runtime shim linked by the driver, the libc symbols
  against the platform link (§6.2, §21.1, §38.8 platform startup
  contract). The interpreter remains the conformance vehicle; `--compile`
  drives the native path.
- Globals: zero initialized BSS symbols; global initializer expressions
  remain the pre-existing v0.1 HIR contract gap (recorded above), unchanged
  and still owner reported.
- The wave 1 implementation was produced by ten agents that read the
  governing documents first; wave 2 is the all-code standards review wave
  per the owner's two-wave process, iterated to conformance.

## v0.4 milestone wave records

### Wave 1: implementation record (owner-selected algorithms)

Ten implementation agents plus the lead produced the native chain per the
recorded scope: instruction selection
(compiler/passes/instruction_selection/, the owner's bidirectional scheme
composed of the delegated legalization core lir::lowerToLIR plus a
cost-annotated upward pass and a downward min-cost rewrite pass over a
28-entry pattern table — wave 3 corrected the wave-1 record's 27),
register allocation
(compiler/passes/register_allocation/irc, iterated register coalescing),
machine finalization (frame lowering, prologue/epilogue, symbol table),
the integrated x86_64 encoder, the ELF64 object writer, the linker
driver plus runtime shim (Malloc/Realloc/Free), the driver/CLI wiring
(--compile object emission, --build executable link), the unit tests,
and tests/run_native.py. The lead wrote the IRC allocator and integrated
the wave after subagent infrastructure failures.

Implementation decisions now in force (each a recorded deviation the code
documents at its site):

- Post-RA operand convention: operand VRegIds remain in the LIR;
  verifyPostRA reads VRegInfo::assignedPhys and machine finalization maps
  every vreg through the assignment. No LModule operand is rewritten to
  a RegisterId variant.
- Callee-saved registers save through memory slots at [rsp+off] created
  by finalization; CalleeSaveRecord::slot stays Invalid from the
  allocator by contract. One record per distinct register (dedup).
- Branch policy: every BrCond emits its true and false edges explicitly
  (test/jne + jmp rel32) so block layout order cannot change semantics.
- Machine finalization carries per-instruction semantic widths
  (FInstr::srcWidthBits/dstWidthBits) and comparison signedness
  (cmpSigned, plumbed from the MIR operand types through lir::LInstr)
  because the register roots carry no width/signedness of their own.
- The string-const globals (semantic __str.N) intern into Rodata with
  their bytes; they are skipped by both BSS passes so .bss is not
  inflated and rodata symbol offsets are not clobbered.
- Overload symbols disambiguate as name.<FunctionId> for the second and
  later overloads of one name (minimal v0.4 form of §35.13 mangling).
- Caller-side result recovery copies the ABI result register into the
  allocated home after every call (direct and indirect).
- IRC specifics recorded: FPR roots queried at their 128-bit bank width;
  call arguments (consumed at the transfer) take no caller-clobber
  interference; live-through values and non-call implicit-register
  operands do; the spill worklist pushes one metric-lowest node per
  stall round with priority (uses + 2*defs) / (degree + 1); rounds are
  bounded at 32 with a fail-closed diagnostic; the freeze policy pushes
  low-degree move-related nodes in a second sweep; coalescing rejects
  endpoints that interfere directly and merges into precolored endpoints
  only when no different precolored node of the same register constrains
  the source; merges redirect the merged node's edges to the survivor;
  def-vs-use edges within one instruction are not interference (a copy
  source dies at its copy).
- Encoder specifics recorded: semantic widths select compare, division,
  shift and conversion sizes; two-address hazards resolve via xchg
  (integer), operand-role swap (commutative float), and an eight-byte
  stack-scratch window (FSub/FDiv); the dynamic-count shift preserves the
  count (push/pop rcx) and fails closed when the destination itself is
  rcx; shift counts mask to the value's semantic width; FpImm constants
  materialize through .rodata .fpconst symbols; branch targets are
  per-function labels patched after a fixed-size pass.

### Wave 2: all-code standards review record (2027-01-01)

Ten review agents read every component against the governing documents.
Confirmed defects and their fixes (all applied and re-verified):
FPR color set queried at 64 bits (f64 programs hung; now the 128-bit
root width); call arguments received caller-clobber interference (a
six-GP-argument call was uncolorable; now only live-through values and
non-call implicit operands do); the recorded spill metric was not
implemented and stall rounds pushed every remaining node (now one
metric-lowest node per round); tied moves were wiped by the per-round
move collection (now collected with the moves); duplicate callee-save
records (now deduplicated); module globals double-counted string
constants into BSS and clobbered rodata symbol offsets (now skipped in
both passes); Div/Shift/IntToFp used the 64-bit register-view width for
i32 values (now the semantic width: i32 division and literal shift
masking verified against the interpreter); the FP two-address hazard was
unhandled (now handled for all four ops); the dynamic-count shift could
destroy its count (now preserved; the degenerate rcx-destination shape
fails closed); the isel offset accumulation risked signed-overflow UB
(now checked and abandoned); run_native misclassified programmatic
interpreter exits 2/3/4 as usage/ICE/trap (now requires an error
diagnostic on stderr).

Deferred items recorded for later waves or owner decision: the fp-const
rodata placement dependency between .fpconst and string symbol offsets
(observed benign; producer-shaped regression test pending); frame and
object offsets cast to int32 without a pre-check at their source;
earlyClobber/lateUse/subregOf constraint inputs are not yet consumed by
the allocator (latent: the v0.1-v0.3 front end emits no such vregs);
tied pairs beyond fixed-register conflicts are merged as moves rather
than as hard constraints; O(V*E) scans in the allocator's hot paths
(measured optimization deferred per Directive 001); the isel pattern
table's immediate-slot predicate and cost entries for the shift
decomposition need alignment with the recorded table description; the
native path's observable deviations from the interpreter remain: SIGFPE
on integer division by zero, #DE on INT64_MIN/-1, and cvttsd2si
saturation at |d| >= 2^63 (each recorded here; the interpreter is the
conformance vehicle and the native path is the AOT execution vehicle).

### Wave 3: all-code standards review record (2027-01-02)

Ten review agents (instruction selection, IRC allocator, machine
finalization, both halves of the x86_64 encoder, the ELF64 writer plus the
producer contract, the linker driver/runtime shim/shared contracts, the
driver/CLI/Makefile wiring, the unit suite, the native e2e harness/docs)
read every v0.4 component against the governing documents and reported
findings; the lead verified each one, applied every fix as the single
writer, and re-ran the gates. No review agent edited a file. Twenty
confirmed correctness/compliance defects were fixed:

1. Encoder shifts ignored the semantic width (srcWidthBits): i32 shifts
   executed as 64-bit — ShrS on a negative i32 sign-filled from bit 63 of
   the zero-extended root and counts masked mod 64 instead of the
   interpreter's mod 32. Fixed (32/64 operand forms; unsupported widths
   fail closed). Goldens 413/414 pin the behavior.
2. Dynamic-count shift with dst == value == amount never loaded cl (the
   prep guard only ran when dst != value). Fixed (the staging now also
   covers the count-in-destination shape).
3. Sext/Zext of an 8-bit source in encodings 4..7 omitted the mandatory
   REX (spl/bpl/sil/dil read as the unrelated ah/ch/dh/bh). Fixed with
   the force term; byte-level unit goldens added.
4. The f32 native chain was silently wrong: bare movss boundaries (raw
   f32 bits zero-padded into an f64 register, addsd/comisd on garbage),
   FpExt re-converting already-converted bits, FpTrunc leaving f32 bits
   in the register. Fixed per the documented f64-register convention:
   loads convert (movss + cvtss2sd), stores round once through the
   convert-write-restore stack window, FpExt is the identity movaps,
   FpTrunc is cvtsd2ss + cvtss2sd. Golden 411 pins arithmetic, the
   boundary and the round-trip.
5. Unsigned IntToFp converted the bit pattern as SIGNED (u32
   3000000000 became -1294967296.0). The source signedness is now plumbed
   from the semantic types through LInstr/FInstr (srcUnsigned, mirroring
   cmpSigned); unsigned u32 converts exactly (cvtsi2sd e32 +
   jns/addsd-2^32 against a .fpconst); unsigned u64 fails closed with a
   diagnostic (recorded gap below). Golden 415 pins the u32 conversion.
6. The allocator gave the call's own RESULT caller-clobber edges —
   outside the recorded rule (live-through values and non-call implicit
   operands only): every live FP call result was forced to spill (16 XMM
   clobber edges = K) and every GPR result forced into a callee-saved
   register. Fixed (defs are skipped in the clobber-edge walk). Unit
   irc_call_result_takes_no_clobber_edges pins it.
7. The tied-pair conflicting-fixed-register diagnostic did not fail the
   run: collectMoves returned void and allocation completed with an Error
   on the engine, so the object could be written. Fixed (the failure
   propagates; allocate returns null). Unit test added.
8. IRC hardening, all fail-closed or correctness guards: both-precolored
   different-color merges can no longer silently override a pin; the
   coalescing guard reads the CURRENT adjacency; pins resolve to
   storage-unit ROOTS through the target model (§34.4 — a view pin never
   matched the root-keyed tables); liveness rejects empty blocks (the
   instrs.back() UB under --no-verify); vregClass reports unregistered
   vregs instead of silently defaulting GPR64; §33.15 tied pairs verify
   equal colors after coloring.
9. earlyClobber/lateUse/subregOf allocator inputs are REJECTED at the
   allocator's trust boundary with a diagnostic (the recorded latent
   ignore becomes an explicit stop; full consumption remains deferred).
10. The shift descriptors declared no implicit rcx: the encoder's
    count staging clobbers rcx, and a live value the allocator colored
    into rcx across a dynamic shift was silently destroyed (golden 413's
    first native run segfaulted on exactly this). The descriptors now
    record rcx as implicit use/def (the conservative worst case of the
    documented §33.12 expansion; literal-count shifts never touch it).
11. The entry parameter moves and the call-site argument placement are
    PARALLEL copies; sequential emission in collection order destroyed
    values in permutation cycles (a seven-argument call lost its fifth
    argument; a callee's entry cycle lost the value staged in the
    destination register). Finalization now lowers both groups
    topologically with a save-all/restore-all stack window for the
    remaining cycle, and stages an indirect call's target register when a
    placement move writes it. Golden 416 pins the seven-argument call.
12. --interpret with --dump-tokens/--dump-ast silently produced no
    execution (exit 0, no diagnostic): the two early-return guards
    missed the interpretation requirement. Fixed; golden 418 pins the
    combination.
13. The CLI now rejects output-path collisions (output naming the input
    file, the runtime shim, or --build's object==output) — the object
    writer truncates its output, so those combinations silently destroyed
    sources. cli_test.cpp pins every class.
14. Driver/encoder/ELF hardening: the LogicalIR root-span access is
    guarded before the verifier runs (no unverified-input indexing);
    the encoder's ALU-immediate form range-checks the imm32 field; the
    label bookkeeping uses a never-defined sentinel; default opcode
    switch arms fail closed; the division divisor-in-rax/rdx shape fails
    closed; run_native recognizes the full E6001/E6002 trap family.
15. finalize.cpp frameRefOf pre-checks the byte-offset operand before
    the addition (the signed-overflow UB twin of the isel fix); the five
    remaining frame-offset narrowing sites gained source-level
    int32 pre-checks, and the call's outgoing-area cast gained a bound
    check — the wave-2 deferred "frame and object offsets cast to int32
    without a pre-check at their source" item is CLOSED for the
    finalization and ELF writer sides (the encoder's three sites were
    already checked; the writer's StringPool gained an overflow guard).
16. FFunction::name now carries the interned SYMBOL name (the data
    contract), so overloaded functions no longer expose an unmangled
    name; unit-tested with the name.<FunctionId> disambiguation.
17. ELF64 writer: the recomputed .bss symbol extent is cross-checked
    against bssSize (divergence fails closed instead of silently
    mismatching st_values with sh_size); relocation and defined-symbol
    extents are validated; the stale "test pins goldens WITHOUT this +1"
    comment is corrected (the tests pin the n+1 mapping).
18. The linker driver rejects paths beginning with '-' (a leading-dash
    positional argument is parsed as an option by the cc driver —
    option injection through --runtime-obj) and drains the identity
    probe's pipe to EOF (a verbose --version could otherwise deadlock
    pclose on the link success path).
19. The semantic layer now REJECTS aggregate declarations whose total
    size overflows the u32 span model (dims product and, for
    scalar-representation bases, byte size) — the target layout service
    SATURATES to 0xFFFFFFFF, and a saturated GLOBAL array was silently
    under-allocated in .bss. Aggregate bases whose byte size needs the
    target layout service (struct/union elements) remain a recorded
    residual gap.
20. isel: the pass-2 consumed marking is now transitive (a folded-away
    node's own consumed children die with it instead of surviving as
    dead code on future profiles); the Load/Store fold charges the
    terminal base/index covers symmetrically with the keep alternative;
    the pattern-table record is corrected to its real 28 entries; the
    isel.hpp vocabulary-boundary statements now match the implementation
    (the encoder's immediate binary form exists for finalization shapes;
    the sum-of-two-powers lea alternative is listed-unavailable).

Deferred items closed this wave: the fp-const/string rodata regression
test (golden 412 plus the strengthened finalize unit test — the placement
arithmetic was verified correct, so the test is the pin); the isel
pattern-table alignment (verified faithful; the two record corrections
above); the frame/object offset pre-checks (item 15).

Deferred items unchanged: the O(V*E)-class allocator scans (Directive
001: measured optimization pending benchmarks); the recorded
native/interpreter deviations (SIGFPE on integer division by zero, #DE
on INT64_MIN/-1, cvttsd2si saturation at |d| >= 2^63).

New records and owner-visible gaps from this wave: unsigned u64->f64
fails closed with a diagnostic (the interpreter converts exactly; an
exact split sequence is future work); 8/16-bit semantic widths fail
closed at MovImm/Cmp/Div/IntToFp/shifts (the v0.4 native boundary —
narrow loads/stores/Sext/Zext/Trunc ARE supported); the object model's
symbol subset (no linkage/visibility field; every defined symbol binds
STB_GLOBAL, .symtab sh_info = 1) is now recorded as the v0.4 subset of
the §38.3 full model; the linker driver's failures borrow E4002 (a
dedicated toolchain-failure diagnostic code is OPEN for the owner); an
object-writer environment failure (unwritable output path) currently
classifies as ICE exit 3 while the analogous linker environment failure
exits 1 — a taxonomy decision for the owner; the #DE and cvttsd2si
deviations have no deviation-shaped golden (the harness fail-louds on
unexpected signals, which stays correct); run_native's own classification
logic has no self-test; the elf writer's two file-artifact unit tests
stage artifacts in the process CWD; the driver's command-report linker
identity is not asserted by any gate; the aggregate span-model rejection
does not cover aggregate (struct/union) element bases.

Test extensions this wave: 9 golden cases (410 f64 native arithmetic and
f64 call result; 411 the f32 boundary; 412 string/fpconst/rodata + BSS
global; 413 i32 shifts at the semantic width; 414 dynamic-count shifts;
415 unsigned u32->f64; 416 the seven-argument call; 417 i32/u32
division; 418 interpret+dump-tokens) with the native RUNNABLE rows, a
new tests/unit/cli_test.cpp (9 tests over the CLI surface), 12 encoder
byte-golden tests, 5 IRC contract tests, 3 finalization tests and the
strengthened string/BSS assertion.

## v0.4 milestone: owner performance delegation and wave 4 (2027-01-02)

The project owner delegated the wave's remaining decisions to the
implementation lead verbatim: "you finish it, you get to decide the rest of
the open shit. Do not make something weak, we want max perf." Every OPEN
item below was therefore decided by the lead under that delegation and is
recorded here for owner review (the project-authority OPEN rule: no
decision is buried in code); the max-performance objective is the recorded
tie-breaker.

### Wave 4: measured performance restructures (Directive 001 satisfied)

Directive 001's rule (measured optimization pending benchmarks) was
satisfied with scripts/gen_stress.py + scripts/phase_bench.cpp (committed;
the documented standalone build commands are in the phase_bench header) and
gprof/phase-timing evidence on the generated stress programs. Baseline
wave-3 binary, 200-local/10000-op stress: 33.8 s wall (gprof attributed
only ~16 s correctly; the phase harness is the recorded instrument). Fixes,
each with its measured share:

- IRC spill-metric inputs precomputed once per round (one O(P) walk) —
  collectUseDef was 64.5% self time (2.99e9 calls) from the O(V*P) stall
  rescan.
- Interference adjacency appended during the walk with one sort+unique
  pass per node — the per-insert sorted-insert memmove totaled 19.5 GB
  (18.6 s of the 21.4 s walk); gprof falsely attributed 60.4% to
  buildInterference, sub-phase timing found the memmove.
- vreg/node/color tables hash-indexed (lookup-only, never iterated;
  determinism unaffected); MIR Kahn scheduling's membership test became a
  dense per-node index (8.4 s -> the remaining mir cost is O(P) work);
  finalization's physOf/widthOfVReg/widthBytes indexed (3.9 s).
- Final state: the 200-local/10000-op stress compiles in 2.32 s (14.5x);
  the 60-local/2000-op stress 109.5 s -> 0.14 s; the 400-local/20000-op
  stress (previously >300 s timeout) 9.0 s. All allocator decisions, spill
  metric values, tie-breaks, and recorded IRC specifics are unchanged
  (review-wave audit confirmed; one currentDegree bookkeeping divergence in
  the merge redirect was found by the review agents and fixed to be
  exactly the wave-3 rescan value). Evidence: all gates green at each
  step; the differential native suite covers the allocator behavior.

### Wave 4: owner-delegated decisions recorded

1. Branch relaxation replaces the "rel32 only" branch-policy row: every
   in-range branch shrinks to its 2-byte rel8 form (jmp rel8 / jcc rel8)
   through a fixpoint over the shrunk layout; out-of-range branches keep
   rel32; relocation offsets recorded during emission are remapped through
   the final layout (the review wave found a real stale-offset defect —
   pinned by the u32->f64 golden's reloc field). Measured on seven
   branchy goldens: .text 1240 -> 1105 bytes (10.9% smaller). Semantics
   identical; the max-performance objective makes code density in scope.
2. INT_MIN/-1 division: the interpreter's §32.7 wrap (quotient =
   operand-width INT_MIN, remainder 0) is now reproduced exactly by a
   divisor==-1 guard + neg — at all four widths (the algebraic identity
   -INT_MIN == INT_MIN makes neg exact for every divisor==-1 case).
   Recorded native/interpreter deviation CLOSED; golden 419.
3. f64->i64 clamp: d >= 2^63 clamps to INT64_MAX (comisd 2^63 + jae +
   movabs), d <= -2^63 unchanged (cvttsd2si's indefinite value already
   equals INT64_MIN), NaN->0 unchanged. Recorded deviation CLOSED;
   golden 420.
4. Exact unsigned u64->f64: the hi/lo split (two exact cvtsi2sd r64, an
   exact mulsd 2^32, one final addsd rounding — bit-identical to
   static_cast<double>(u64)) in a 16-byte stack-scratch window (the
   FSub/FDiv discipline). Recorded gap CLOSED; golden 421.
5. 8/16-bit native boundary CLOSED: MovImm imm8/imm16; narrow Cmp
   (38/66 39 + setcc); byte/word division staged through AX (cbw 66 98 —
   the bare 0x98 is CWDE in 64-bit mode, a review-caught encoding fix —
   cwd, movzx/xor zero-extension, F6/66 F7 idiv); narrow shifts with the
   explicit and-cl, mask (the interpreter's mod-width rule; hardware
   masks mod 32); narrow IntToFp widened to e32 in a push/pop-borrowed
   scratch; the destination-in-rcx dynamic-count shift (the recorded
   wave-2 deferred fail-closed) now encodable via the same borrow.
   Golden 422. The logical-not defect this exposed ('!' lowered as
   bitwise Not, so !true was truthy in the byte view) is fixed by
   lowering '!' as Cmp x,0 (Eq) — BitNot stays bitwise.
6. Runtime shim amendment: one constructor installs a SIGFPE reporter
   (E6001-class stderr diagnostic + _exit(4), si_code FPE_INTDIV vs
   FPE_INTOVF text) — division-by-zero becomes differentially comparable
   (golden 110 moved from recorded deviation to the trap-equivalence
   class; run_native TRAP_EQUIV). The recorded no-startup-code shim rule
   is amended to budget this one sigaction (IC23-PX §1.4); README
   runtime contract amended accordingly (accepted-risk note: the one-line
   fprintf diagnostic is not async-signal-safe in the strict POSIX sense;
   unreachable for generated idiv faults).
7. E4004 ToolchainEnvironmentFailure (exit class 1 — environment, not
   compiler defect): the linker driver's E4002 borrow ends; the object
   writer's file-IO failures move from the ICE exit-3 class to E4004/1;
   in-memory object validation stays E4002/3. exitFor excludes E4004
   from the 4000+->3 mapping. Pinned by the unwritable-path behavior.
8. Aggregate span-model check: struct/union bases now checked through a
   CONSERVATIVE byte-size upper bound from the type table alone (bound
   >= exact under the reference natural-alignment layout; prim sizes
   round UP — bool is 1 bit / 1 byte, a review-caught false-rejection
   defect now pinned by golden 423; array-over-incomplete reports E3013,
   golden 424). Residual gap CLOSED; the exact-fit near-2^32 rejection is
   the recorded conservative rule.
9. Test hygiene closures: the elf unit tests stage in mkdtemp directories;
   run_native gained --self-test (20 checks over the classification
   table, generic gate, and drift guards) and the linker
   command+identity gate on every --build; the deviation-shaped goldens
   are 419/420/421/422 (all differential); 423/424 pin the review fixes.

### Wave 4: evidence (this exact revision)

| Check | Result |
|---|---|
| Strict build (make, -Werror) | clean |
| Header standalone check (make verify-headers) | 27/27 |
| Unit tests (./bin/unit_tests) | 1535 checks, 0 failures, 97 tests |
| ASan+UBSan build + unit + goldens | clean, 0 failures |
| Golden suite (tests/run_tests.py) | 119 passed, 0 failed |
| Lexer fuzz (tests/fuzz_lexer.py) | 400 rounds, 0 failures (seed 20261222) |
| Native end-to-end (make native) | 53 passed, 0 failed, 67 skipped with recorded reasons |
| run_native --self-test | 20 checks passed |
| Stress benchmarks | 60x2000: 109.5s->0.14s; 200x10000: 33.8s->2.32s (mir 8.4->1.5, irc 19.1->0.66, finalize 6.3->0.03); 400x20000: >300s->9.0s |
| Code density | .text 1240->1105 bytes on seven branchy goldens (10.9%) |

### Wave 4: review process and residual records

Ten review agents read every changed component against the governing
documents; the lead verified each finding and applied every confirmed fix
(currentDegree gating; bool byte size; the incomplete-element diagnostic
class; the CBW prefix; the REX.R staging bit; the SHR /5 reg field; the
logical-not lowering; phase_bench fail-closed; run_native self-test
assertions; the relaxation forward-mark exactness; stale-comment and
README/runtime-README amendments). Residual records: the i64->f32
double-rounding subtlety (IntToFp cannot see the f32 target; a direct
int->f32 conversion rounds once in the interpreter while the native
register convention may round through f64 at the store — no golden covers
it; noted for a future wave); the FSub/FDiv and IntToFp/narrow/shift
push-pop windows use the 128-byte red zone (standard spill exposure,
accepted); the run_native identity gate parses the recorded note pair
(command line ending -no-pie + following identity line) — coupling noted;
the 8/16-bit and clamp sequences have no additional byte-golden unit
tests beyond the differential goldens (coverage note). No verification
obligation is PROVED; Lean 4 and HOL4 work remains outstanding. Not
release certified.

## v0.4 milestone: wave 5 — int->f32 single rounding and residual coverage (2027-01-02)

Under the recorded wave-4 owner delegation ("you finish it, you get to
decide the rest of the open shit. Do not make something weak, we want max
perf"), the wave-4 residual records were closed:

1. The i64->f32 double-rounding residual is CLOSED as a real deviation:
   constructed counterexamples i64 0x00400000BFFFFFFE and u64
   0x8000017FFFFFFC00 both round directly to the ...001 f32 while the
   f64 route produces ...002 (exact integer arithmetic; the differing
   set is ~2^-28 dense, so the values are constructed, not searched —
   the construction is
   scripts/f32_double_round.py, committed with this wave)). Fix: IntToFp
   carries the f32 target (LInstr::dstF32, threaded through machine
   finalization into FInstr::dstF32): signed sources convert with
   cvtsi2ss at the source width; u32 zero-extends then converts at r64
   (the f64-style e32+fixup route would double-round for u32 > 2^24);
   u64 with the top bit clear converts directly; the top-bit-set case
   computes the correctly rounded f32 bits on the [2^63, 2^64) 2^40 grid
   (y = x - 2^63, q = y >> 40, tie/sticky extraction, half-even, and
   `or e32, 0x5F000000` composes the bits — q = 2^23 ORs the exponent
   into the 2^64 rollover, exactly representable). Every path widens
   the result with cvtss2sd (the register convention's f64 payload:
   cvtss2ss writes only the destination's low 32 bits — an emission
   defect in the first cut that the differential run caught before
   commit and the byte goldens now pin). Goldens 425 (i64:
   counterexample, negative twin, 2^24-grid control) and 426 (u64:
   counterexample, odd tie rounds up, even tie stays, 2^64 rollover);
   five byte-golden unit tests pin the sequences.
2. Wave-5 audit defect (pre-existing from wave 4): the u64->f64 exact
   split's `mov [rsp], src` stores passed the source-encoding test as
   REX.B — the source is the ModRM reg field (REX.R) and the rm side is
   the rsp SIB base (REX.B must stay clear or the base becomes r12);
   latent for r8+ sources (no differential golden had produced such an
   allocation). Fixed to REX.R; pinned by the r8-source byte golden.
3. The wave-4 coverage residual (no byte-golden unit tests for the
   8/16-bit and clamp sequences beyond the differential goldens) is
   CLOSED: byte goldens pin the FpToInt clamp sequence (comisd src,src +
   jp + comisd 2^63 + jae + cvttsd2si + movabs INT64_MAX + xor), the i8
   DivS staging (mov al; cmp dil,-1; jne; neg; cbw 66 98; idiv dil),
   the i8 immediate and dynamic shifts (C0 /4 ib; the explicit
   `and cl, 7` mod-width mask), and the i8 Cmp (38 /r + setcc + movzx).
4. The stale encoder header semantics notes (pre-wave-4 text describing
   the then-fail-closed u64->f64 gap and the then-unclamped FpToInt
   divergence, both closed in wave 4) are corrected per DOC-001 §9.8.

Evidence (this revision): strict make -Werror clean; verify-headers
27/27; unit tests 1580 checks, 0 failures, 108 tests (11 new byte
goldens); golden suite 121/121; lexer fuzz 400 rounds, 0 failures;
native end-to-end 55 passed, 0 failed, 67 skipped with the recorded
reasons. Residual records: the u64->f32 grid path's push/pop window
contains sequence-local internal branches (every internal path sees the
same shifted rsp; the jnc skips the window entirely — an amendment of
the recorded no-branch-inside scratch discipline, recorded here); the
f32 conversions add cvtss2sd on every path (the widened-payload
convention; one extra instruction per conversion). No verification
obligation is PROVED; Lean 4 and HOL4 work remains outstanding. Not
release certified.
