

# INFINITY Programming Language & Compiler

**Document Version:** 0.4 (Programmer-Control and Language-Power Expansion)  
**Status:** Active Design & Initial Implementation  
**Implementation Language:** C++  
**Primary Objective:** Maximum expressive power and developer control, without requiring a particular programming paradigm or abstraction style.

## Vision

INFINITY is a general-purpose, multi-paradigm programming language designed to give developers broad control over program structure, abstraction, execution, memory, and compilation. 

The central principle is: *The programmer chooses the model. The language provides the machinery.* INFINITY does not force a memory-management discipline, programming paradigm, or abstraction style onto the developer. It seamlessly supports procedural, object-oriented, functional, generic, declarative, metaprogramming-oriented, and low-level systems programming within a single codebase.

## Key Features

- **Paradigm Neutrality:** Mix and match programming styles. The compiler does not mandate OOP, functional, or procedural architecture.
- **Manual Memory Foundation:** Explicit `Malloc` / `Free` interface. No mandatory garbage collection, borrow checker, ownership system, lifetime tracking, or bounds checking.
- **Type-First Syntax:** Clean, C-family syntax with explicit types. Variables are mutable by default; `const` opts into immutability. No `var` or `let` keywords. Pointer types use postfix asterisks (e.g., `u8*`).
- **Direct Machine Control:** First-class inline assembly, target-specific intrinsics, explicit register constraints, and fine-grained optimizer contracts (aliasing, arithmetic overflow, floating-point semantics).
- **Advanced Compile-Time Programming:** Powerful `comptime` evaluation, compile-time reflection, AST transformations, and versioned compiler extension APIs.
- **Zero-Mandatory-Overhead Policy:** You only pay for what you use. Dynamic dispatch, runtime type metadata, exceptions, and JIT infrastructure are strictly opt-in.
- **Runtime Independence:** Supports `hosted`, `freestanding`, and `no-runtime` execution profiles.

## Language Syntax Preview

INFINITY uses a familiar, readable C-family syntax with type-first declarations and postfix pointer notation.

```infinity
// Type-first declarations, mutable by default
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

The INFINITY compiler is implemented in C++ and features a rigorously defined, multi-stage Intermediate Representation (IR) pipeline to balance high-level abstraction with low-level machine control.

### The 5-Stage IR Pipeline
1. **Logical IR:** Semantic program model retaining source-level types, declarations, and generic relationships.
2. **High-Level IR (HIR):** Typed, region-based, structured control flow ideal for high-level optimization and specialization.
3. **Effect-Typed Sea of Nodes (SoN):** Dependency-oriented graph exposing data, control, and typed effect-token dependencies for safe, aggressive reordering.
4. **SSA CFG Medium IR (MIR):** Target-independent, explicit control-flow graph using block-parameter SSA form.
5. **Low-Level IR (LIR):** Target-specific machine operations, virtual registers, and frame objects, ready for instruction selection and register allocation.

*Note: Instruction-selection and register-allocation algorithms are deliberately reserved for the project owner to choose and iterate upon.*

### Execution Modes
- **AOT-Only:** Traditional ahead-of-time compilation to native executables with zero runtime JIT overhead.
- **AOT-First Hybrid:** Begins execution in AOT code. Hot loops may be transferred to JIT-compiled optimized code via On-Stack Replacement (OSR). If JIT assumptions fail, deoptimization safely reconstructs the AOT state and resumes execution.

## Development Roadmap

The project follows a dependency-aware, phased implementation strategy:

| Phase | Focus Area |
| :--- | :--- |
| **Phase 0** | Ratify language core syntax, types, memory semantics, and IR interfaces. |
| **Phase 1** | Minimal front-end (lexer, parser, AST, diagnostics) and basic AOT execution. |
| **Phase 2** | Systems foundations (pointers, arrays, `Malloc`/`Free`, C ABI interop). |
| **Phase 3** | Advanced type system (generics, constraints, closures, operator overloading). |
| **Phase 4** | Object model (classes, traits, virtual dispatch, pattern matching). |
| **Phase 5** | Compile-time programming (`comptime` functions, reflection, macros). |
| **Phase 6** | Concurrency and standard library (threads, atomics, tasks, collections). |
| **Phase 7** | Advanced optimization and hybrid runtime (JIT, OSR, deoptimization). |
| **Phase 8** | Ecosystem maturity (package manager, LSP, debugger, cross-compilation). |
| **Phase 9** | Self-hosting: Reimplement the INFINITY compiler in INFINITY. |

## Building the Compiler

*Note: Exact build instructions will be finalized as the C++ codebase matures. The project uses CMake.*

```bash
# Clone the repository
git clone https://github.com/infinity-lang/infinity.git
cd infinity

# Create a build directory
mkdir build && cd build

# Configure with CMake
cmake .. -DCMAKE_BUILD_TYPE=Release

# Build the compiler
cmake --build . --target infinity-compiler
```

## Design Document Status

Features and syntax are tagged with specific authority levels:
- **LOCKED:** Established project decisions (e.g., no `var`/`let`, manual memory, postfix pointers).
- **PROPOSED:** Concrete design recommendations currently under review.
- **OPEN:** Requires explicit design decisions before stabilization.
- **LATER:** Intentionally outside the first implementation milestone.

## Contributing

INFINITY is an ambitious, meticulously specified project. Contributions to design discussions, conformance test suites, and the C++ compiler implementation are welcome. Please review the `specification/` directory and open an issue to discuss OPEN or PROPOSED features before submitting large pull requests.
