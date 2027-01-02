# INFINITY Programming Language & Compiler

**Document Version:** 0.5 (additive capability expansion)  
**Status:** Active Design & Initial Implementation  
**Implementation Language:** C++  
**Primary Objective:** Maximum expressive power and developer control, without requiring a particular programming paradigm or abstraction style.

## Vision

INFINITY is a general purpose, multiparadigm programming language designed to give developers broad control over program structure, abstraction, execution, memory, and compilation.

The central principle is: *The programmer chooses the model. The language provides the machinery.* INFINITY does not force a memory management discipline, programming paradigm, or abstraction style onto the developer. It supports procedural, object oriented, functional, generic, declarative, metaprogramming, and systems programming styles within a single codebase.

## Key Features

- **Paradigm Neutrality:** Mix and match programming styles. The compiler does not mandate object oriented, functional, or procedural architecture.
- **Manual Memory Foundation:** Explicit `Malloc` / `Free` interface. No mandatory garbage collection, borrow checker, ownership system, lifetime tracking, or bounds checking.
- **Type First Syntax:** C family syntax with explicit types. Variables are mutable by default; `const` opts into immutability. No `var` or `let` keywords. Pointer types use postfix asterisks (for example `u8*`).
- **Direct Machine Control:** First class inline assembly, target specific intrinsics, explicit register constraints, and detailed optimizer contracts (aliasing, arithmetic overflow, floating point semantics).
- **Advanced Compile Time Programming:** `comptime` evaluation, compile time reflection, abstract syntax tree (AST) transformations, and versioned compiler extension APIs.
- **Zero Mandatory Overhead Policy:** You pay only for what you use. Dynamic dispatch, runtime type metadata, exceptions, and just in time (JIT) infrastructure are strictly opt in.
- **Runtime Independence:** Supports `hosted`, `freestanding`, and `no-runtime` execution profiles.

## Language Syntax Preview

The following preview shows the design syntax of the language. The implemented subset of the current milestone is smaller; see Implementation Status.

```infinity
// Type first declarations, mutable by default
i32 count = 100;
u8* memory = Malloc(1024);

// Immutable bindings
const i32 MAXIMUM = 1000;

// Explicit type inference when desired
auto result = Calculate(20, 30);

// Clean function syntax (no 'fn' keyword required)
i64 Calculate(i64 a, i64 b) {
    return a * b;
}

i32 main() {
    i64 result = Calculate(20, 30);
    print(result);
    Free(memory);
    return 0;
}
```

## Compiler Architecture

The INFINITY compiler is implemented in C++23 and uses the five canonical Intermediate Representation (IR) stages defined by the design document, in the locked order, balancing high level abstraction with low level machine control.

### The IR Pipeline of Five Stages

1. **Logical IR:** The semantic program model retaining source level types, declarations, and generic relationships.
2. **HIR (High Level IR):** Typed, region based, structured control flow for high level optimization and specialization.
3. **SoN (Effect Typed Sea of Nodes):** A dependency oriented graph exposing data, control, and typed effect token dependencies for safe reordering.
4. **MIR (SSA CFG Medium IR):** Target independent, explicit control flow graph using block parameter static single assignment (SSA) form.
5. **LIR (Low Level IR):** Target specific machine operations, virtual registers, and frame objects, ready for instruction selection and register allocation.

*Note: The instruction selection and register allocation algorithms are deliberately reserved for the project owner to choose and iterate upon.*

### Execution Modes

- **AOT Only:** Traditional compilation ahead of time (AOT) to native executables, with no JIT machinery in the runtime.
- **AOT First Hybrid:** Begins execution in AOT code. Hot loops may transfer to JIT compiled optimized code via on stack replacement (OSR). If JIT assumptions fail, deoptimization safely reconstructs the AOT state and resumes execution.

## Implementation Status

The repository implements the v0.4 milestone (native backend, Design §45 Phase H) on top of the completed v0.1 through v0.3 milestones:

- Front end: source manager, diagnostics, lexer, parser, and AST.
- Semantic analysis with the v0.3 advanced type system: type aliases, distinct types, generic functions and generic structs (monomorphized at the AST level), function pointer types, function values with indirect calls, and function overloading.
- Five IR stages, each with a structural verifier, in the locked order: Logical IR, HIR, SoN, MIR, and LIR.
- The owner has selected the two reserved backend algorithms (docs/decisions.md, "v0.4 milestone"): instruction selection is bidirectional (an upward cost pass and a downward minimum-cost emission over a pattern table, composed with the delegated legalization core), and register allocation is iterated register coalescing.
- The native chain is implemented for the x86_64-sysv-elf reference profile: bidirectional selection, IRC allocation, machine finalization (frame lowering, prologue/epilogue, callee-saved saves), an integrated x86-64 machine-code encoder with branch relaxation (every in-range branch shrinks to its 2-byte rel8 form; out-of-range branches keep rel32) and single-rounding int-to-f32 conversion (cvtsi2ss at the source width; an exact integer-grid sequence for top-bit-set u64), an ELF64 object writer, and a documented linker driver that invokes the platform linker with the runtime shim (Malloc/Realloc/Free plus the wave-4 SIGFPE divide-trap reporter). `--compile` emits a relocatable object; `--build` also links an executable.
- The interpreter (`--interpret`) remains the conformance test vehicle; `tests/run_native.py` runs the executable golden programs through the native path and compares them against the interpreter and the recorded expectations (including the division-by-zero trap-equivalence class), and `tests/run_native.py --self-test` verifies the harness's own classification logic.
- Formal verification is a separate offline workflow under `verification/`. No obligation is PROVED; no release is certified. See `verification/obligations.json` and `verification/ledger.md`.

## Development Roadmap

The project follows a dependency aware, phased implementation strategy:

| Phase | Focus Area |
| :--- | :--- |
| **Phase 0** | Ratify language core syntax, types, memory semantics, and IR interfaces. |
| **Phase 1** | Minimal front end (lexer, parser, AST, diagnostics) and basic AOT execution. |
| **Phase 2** | Systems foundations (pointers, arrays, `Malloc`/`Free`, external C functions). |
| **Phase 3** | Advanced type system (generics, constraints, closures, operator overloading). |
| **Phase 4** | Object model (classes, traits, virtual dispatch, pattern matching). |
| **Phase 5** | Compile time programming (`comptime` functions, reflection, macros). |
| **Phase 6** | Concurrency and standard library (threads, atomics, tasks, collections). |
| **Phase 7** | Advanced optimization and hybrid runtime (JIT, OSR, deoptimization). |
| **Phase 8** | Ecosystem maturity (package manager, language server, debugger, cross compilation). |
| **Phase 9** | Self hosting: reimplement the INFINITY compiler in INFINITY. |

## Building the Compiler

The build system is the tracked Makefile (GNU Make, g++ 14.2, C++23, strict diagnostics with `-Werror`):

```bash
# Clone the repository
git clone https://github.com/mrantivirus-ops/infinity.git
cd infinity

# Strict development build
make

# Validation build with AddressSanitizer and UndefinedBehaviorSanitizer
make SAN=1

# Header check, build, unit tests, golden suite, and lexer fuzz
make test

# Native-path gate: runtime shim object + end-to-end native suite
# (requires a platform cc; compiles, links, runs, and compares each
# executable golden program against the interpreter)
make native

# Standalone header compile check (IC23-PX §15.3)
make verify-headers

# Remove build artifacts
make clean
```

## Governing Documents

- `INFINITY_Design_Document_v0.5.md` (language design and compiler architecture; revision 0.5 adds proposed sections 57-62 on the verification layer, real-time execution, observability, advanced types, and extended targets)
- `cpp standard.md` (IC23-PX Edition 5.2; the C++23 engineering standard for the compiler implementation)
- `doc standard.md` (DOC-001; the documentation standard)
- `skills/` (operating guides for AI contributions; entry point `AGENTS.md`)
- `docs/decisions.md` (implementation decision ledger per milestone)
- `verification/` (offline verification workflow and obligation registry)

## Design Document Status

Features and syntax are tagged with specific authority levels:

- **LOCKED:** Established project decisions (for example no `var` or `let`, manual memory, postfix pointers).
- **PROPOSED:** Concrete design recommendations currently under review.
- **OPEN:** Requires explicit design decisions before stabilization.
- **LATER:** Intentionally outside the first implementation milestone.

## Contributing

Contributions to design discussions, conformance test suites, and the C++ compiler implementation are welcome. Review the governing documents listed above and open an issue to discuss OPEN or PROPOSED features before submitting large changes. AI contributions follow `AGENTS.md` and `skills/`.
