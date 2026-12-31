# INFINITY — Language and Compiler Design Document

**Document version:** 0.4 (programmer-control and language-power expansion)  
**Date:** 2026-12-21  
**Status:** Expanded language, compiler, machine-control, and execution-semantics specification; unresolved implementation choices remain explicitly marked  
**Implementation language:** C++ (initial compiler implementation)  
**Primary objective:** Maximum expressive power and developer control, without requiring a particular programming paradigm or abstraction style.

---

## 0. Document conventions and decision status

This document consolidates the decisions established for INFINITY and proposes an initial language design. It is not a claim that every proposed syntax form or semantic rule has already been approved.

The following labels distinguish authority:

- **LOCKED** — directly established as a project decision.
- **PROPOSED** — a concrete design recommendation for review; not yet ratified.
- **OPEN** — requires an explicit design decision before the relevant feature is considered stable.
- **LATER** — intentionally outside the first implementation milestone, but part of the possible long-term scope.

When a feature is marked proposed, it is a starting point for design discussion, not a restriction on the language's eventual capabilities.

### 0.1 Revision authority and precedence

Revision 0.3 adds a detailed compiler architecture. Its IR, ABI, target, and backend-interface sections supersede the provisional compiler descriptions in revision 0.2. The owner's later explicit delegation supersedes the earlier reservation of IR internals. Instruction-selection and register-allocation algorithms remain reserved to the project owner.

Revision 0.3 incorporates the original architecture baseline and the expanded language design from revision 0.2. Where revision 0.3 conflicts with an earlier illustrative example or proposal, revision 0.3 takes precedence. The earlier sections remain part of the project history and are superseded by the more specific rules in this revision.

Revision 0.4 supplements revisions 0.2 and 0.3. Sections 49–56 are authoritative for the expanded programmer-control, optimizer-contract, runtime-independence, and advanced type/compile-time design direction. Revision 0.4 does not alter the locked five-stage IR pipeline, the ABI architecture, the project owner's control over instruction-selection and register-allocation algorithms, or the AOT/AOT-first-JIT execution choices. Where a revision 0.4 rule makes an earlier proposal more specific, the revision 0.4 rule takes precedence; its proposed/open status remains explicit until ratified. The exclusions in section 49.3 also apply to this revision.

The following source-language decisions reflect the owner's explicit direction and are treated as **LOCKED**:

- Ordinary variable declarations do not use `var` or `let`.
- Declarations use type-first syntax when a type is written explicitly.
- Ordinary variables are mutable by default. `const` expresses an immutable binding or constant declaration.
- Pointer types use postfix asterisks, such as `u8*`, `i32*`, and `u8**`, not generic pointer wrappers such as `ptr<u8>`.
- The conventional memory allocation interface uses `Malloc` and `Free`. A basic allocation call should not require an allocator object, ownership wrapper, or generic pointer constructor.
- Manual memory remains genuinely manual. The language does not require a borrow checker, ownership checker, lifetime checker, garbage collector, automatic destruction, or mandatory bounds checking.
- The compiler does not reject a program merely because it uses raw pointers, pointer arithmetic, aliasing, null pointers, or programmer-managed lifetimes.

The rest of revision 0.2 develops proposed language facilities around these locked decisions. It does not silently turn a proposal into an approved language rule.

## 1. Project definition

### 1.1 Vision

INFINITY is a general-purpose programming language intended to give developers unusually broad control over program structure, abstraction, execution, memory, and compilation.

Its central principle is:

> The programmer chooses the model. The language provides the machinery. The compiler implements the program's defined semantics rather than prescribing an architectural philosophy. INFINITY does not force a memory-management discipline, programming paradigm, or abstraction style onto the developer.

INFINITY is intended to support procedural, object-oriented, functional, generic, declarative, metaprogramming-oriented, and low-level systems programming. These styles should interoperate in one program. No single paradigm should be mandatory.

### 1.2 Locked project decisions

| Area | Decision | Status |
|---|---|---|
| Language identity | General-purpose, multi-paradigm language | **LOCKED** |
| Design objective | Maximum expressive power and developer control | **LOCKED** |
| Abstraction policy | No forced abstraction or mandatory programming paradigm | **LOCKED** |
| Memory model direction | Manual memory management | **LOCKED** |
| Initial compiler implementation language | C++ | **LOCKED** |
| Compiler architecture | Multiple distinct IR stages | **LOCKED** |
| IR architecture | Internal structures and invariants for all five IR stages are specified in revision 0.3 | **PROPOSED / delegated** |
| Backend algorithm ownership | Project owner selects instruction-selection and register-allocation algorithms; this document defines their interfaces and correctness contracts | **LOCKED** |
| Execution choices | AOT-only mode, or an AOT-first AOT/JIT hybrid mode | **LOCKED** |
| Hybrid execution | Starts in AOT; hot loops may transfer to JIT through OSR; deoptimization returns execution to AOT | **LOCKED** |
| Declaration keywords | No `var` or `let`; type-first declarations are the standard explicit form | **LOCKED** |
| Default mutability | Ordinary variables are mutable by default; `const` opts into immutability | **LOCKED** |
| Pointer notation | Postfix pointer notation, such as `u8*` and `i32**` | **LOCKED** |
| Memory API style | Conventional `Malloc` / `Free` interface | **LOCKED** |
| Memory restrictions | No mandatory ownership, borrow, lifetime, garbage-collection, or bounds-checking system | **LOCKED** |

### 1.3 Design principles

1. **Paradigm neutrality.** A program may use several paradigms together. The compiler must not require an OOP, functional, procedural, or other architectural style.
2. **Developer control.** Advanced and low-level facilities should be available directly or through explicit language facilities. The compiler should not silently impose a high-level runtime model.
3. **Manual memory as the foundation.** The language does not depend on automatic garbage collection. Allocation and release remain under program control.
4. **Semantic precision.** Freedom does not mean ambiguity. Every defined language construct needs specified meaning, including evaluation order, effects, memory behavior, and failure behavior.
5. **No premature lowering.** High-level language information should remain available through the IR stages where it is useful. Lowering should happen when its benefits justify losing higher-level structure.
6. **Execution-mode consistency.** AOT and JIT-generated code must implement the same source-language semantics.
7. **Extensibility.** The design should leave room for compile-time programming, reflection, compiler extensions, and future backends without making them mandatory for ordinary programs.
8. **No compulsory protection model.** INFINITY does not require ownership, borrowing, lifetime tracking, garbage collection, bounds checks, or an `unsafe` ceremony. The programmer is responsible for the consequences of operations they write.
9. **Simple surface syntax.** Common operations should use direct, familiar syntax. Advanced implementation machinery should not leak into routine declarations and calls.
10. **Explicit costs.** Features that require runtime metadata, dispatch, allocation, synchronization, or other costs must have understandable costs and must not be imposed on programs that do not use them.

## 2. Language profile

### 2.1 Proposed initial profile

| Property | Initial proposal | Status |
|---|---|---|
| Source extension | `.inf` | **PROPOSED** |
| Syntax family | C-family syntax, with INFINITY-specific features | **PROPOSED** |
| Typing | Static typing by default, with explicit dynamic facilities | **PROPOSED** |
| Type inference | Supported | **PROPOSED** |
| Memory management | Manual; no mandatory garbage collector | **LOCKED** |
| Object model | Extensible, with conventional and advanced OOP facilities | **PROPOSED** |
| Generics | Parametric generics and constraints | **PROPOSED** |
| Reflection | Compile-time and runtime reflection | **PROPOSED** |
| Metaprogramming | Compile-time evaluation and syntax/AST transformation | **PROPOSED** |
| Compiler implementation | C++ | **LOCKED** |
| Execution | AOT-only or AOT-first hybrid AOT/JIT | **LOCKED** |

The syntax and type-system rows are intentionally proposals. The language owner has delegated their design for consideration, but has not approved every detail in this document.

### 2.2 Illustrative program

The following is the preferred declaration style for revision 0.2. It illustrates type-first declarations, the absence of `var` and `let`, and ordinary mutability. Function syntax remains proposed and may be finalized independently.

```infinity
i64 Calculate(i64 a, i64 b) {
    return a * b;
}

i32 main() {
    i64 result = Calculate(20, 30);
    print(result);
    return 0;
}
```

An implementation may also support `auto` where a declaration intentionally requests type inference; it is not a replacement for ordinary type-first declarations. The exact inference rules are specified in the type-system sections.

## 3. Proposed source-language syntax

### 3.1 Syntax goals

The proposed syntax should:

- Be readable without requiring extensive punctuation.
- Support both explicit types and type inference.
- Make declarations and scopes easy to parse and diagnose.
- Support operator overloading without making expression parsing ambiguous.
- Permit advanced constructs without making basic code verbose.
- Leave a path for user-defined compile-time syntax extensions.

A C-family foundation is a practical starting point because braces, declarations, expressions, and operator precedence are familiar. INFINITY should not reproduce C++ syntax wholesale; it should use only the parts that serve the language's own design.

### 3.2 Bindings and mutability

**LOCKED:** ordinary declarations do not use `var` or `let`. An explicitly typed declaration places the type before the identifier. Variables are mutable by default.

```infinity
i32 count = 100;
f64 distance = 15.5;
u8* memory = Malloc(1024);

count = 200;
```

`const` marks a binding or declaration as immutable through that name. It does not imply deep immutability of an object reached through a pointer or reference.

```infinity
const i32 MAXIMUM = 1000;
const u8* read_only_bytes = memory;
u8* const fixed_pointer = memory;
```

The pointer-qualification examples above are illustrative of the intended distinction: `const u8*` prevents modification of the pointed-to byte through that expression, while `u8* const` prevents reassignment of the pointer variable. Exact qualifier placement and compatibility rules must be fixed in the grammar and type specification.

For declarations where the programmer deliberately chooses inference, `auto` is the proposed inference specifier:

```infinity
auto result = Calculate(20, 30);
auto current = memory;
```

The compiler infers the declared type from the initializer. It does not change the mutability rule: inferred ordinary variables remain mutable unless declared `const`.

**OPEN:** whether uninitialized local declarations are permitted in the initial language profile, and the exact storage-duration syntax for globals, thread-local values, and static locals.

### 3.3 Functions

**PROPOSED:** use a compact C-family declaration form with the return type before the function name. This keeps function declarations visually consistent with type-first variable declarations.

```infinity
i32 Add(i32 a, i32 b) {
    return a + b;
}

void Reset(u8* data, size length) {
    for (size i = 0; i < length; i += 1) {
        data[i] = 0;
    }
}
```

Potential function capabilities include:

- Overloading by parameter types and, where defined, generic constraints.
- Default arguments and named arguments.
- Variadic parameters, including typed variadics and C-compatible variadics.
- Generic functions and compile-time value parameters.
- Closures, lambdas, function pointers, and first-class function values.
- Explicit calling conventions and linkage declarations.
- Compile-time-capable functions.
- Explicit inline, no-inline, hot, cold, and dispatch attributes.
- Member functions, static functions, virtual functions, and explicit overrides.

The language should not require `fn` as a declaration keyword if the return-type-first grammar proves unambiguous. A later grammar decision may retain `fn` for function types or compile-time function declarations without requiring it for ordinary functions.

**OPEN:** exact function-type spelling, trailing-return alternatives, overload ranking, default-argument lookup, and whether named arguments are positional-compatible.

### 3.4 Expressions and statements

The language should use conventional expression and statement syntax, with a consistent precedence table and explicit evaluation-order rules. The following forms are proposed: conditional statements, loops, switch/match constructs, returns, labels, and explicit transfers of control.

```infinity
if (condition) {
    Work();
} else {
    OtherWork();
}

while (condition) {
    Work();
}

for (i32 i = 0; i < limit; i += 1) {
    Work(i);
}
```

The `for` initializer is an ordinary declaration; it does not introduce a special declaration keyword.

Control-flow constructs should be usable as expressions where that is coherent and unambiguous. The language should support short-circuit boolean operators, conditional expressions, comma-free sequencing through blocks, and explicit fallthrough policy for multi-branch constructs.

**OPEN:** whether all blocks yield values, the exact syntax for pattern matching, labeled loop syntax, switch fallthrough rules, and the semicolon/statement-termination policy.

### 3.5 Modules and imports

**PROPOSED:** explicit modules and imports, with separately specified visibility and linkage rules.

```infinity
module graphics;

import math;
import collections.Vector;
```

The module system must define symbol visibility, initialization order, cyclic imports, separate compilation, interface metadata, and dynamic loading. These rules must be designed together with the compiler's symbol and dependency model.

## 4. Proposed type system

The type system must support high-level abstraction and low-level control without making either compulsory.

### 4.1 Type-system goals

1. Support statically checkable types and explicit dynamic values.
2. Permit type inference without requiring it.
3. Support nominal and structural forms of compatibility where explicitly defined.
4. Support user-defined composite types and generic abstractions.
5. Keep compile-time type information distinct from runtime type metadata.
6. Permit explicit low-level representations and layout control.
7. Avoid silently inserting memory management or expensive dynamic behavior.

### 4.2 Primitive types

**PROPOSED initial set:**

| Category | Candidate types |
|---|---|
| Signed integers | `i8`, `i16`, `i32`, `i64`, `i128` |
| Unsigned integers | `u8`, `u16`, `u32`, `u64`, `u128` |
| Floating point | `f16`, `f32`, `f64`, `f128` |
| Boolean | `bool` |
| Characters | `char`, `rune` |
| Text | `string`, `str` |
| Special | `void`, `never`, `any` |
| Target-sized integers | `size`, `isize`, `uintptr` |

The exact semantics must specify integer overflow, signed conversion, floating-point behavior, character encoding, string representation, and the meaning of `f128` on targets without native 128-bit floating-point support.

`size` and `isize` should be defined in relation to the target's addressable size. `uintptr` should be an unsigned integer type capable of representing an object pointer on targets that support that representation.

### 4.3 Composite types

Candidate constructs:

```infinity
struct Vector3 {
    f64 x;
    f64 y;
    f64 z;
}

enum Status {
    Success,
    Failure,
    Pending
}

union RawValue {
    i64 integer;
    f64 floating;
}

type UserID = u64;
distinct type AccountID = u64;
```

The design should distinguish:

- **Aliases**, which introduce another name for an existing type.
- **Distinct/new types**, which have a separate type identity despite sharing a representation.
- **Structs**, which compose fields.
- **Unions**, whose members may share storage under specified rules.
- **Enums**, whose representation and payload model need explicit definition.

**OPEN:** whether tagged unions are represented as enums with payloads, a separate construct, or both; default field layout; packing and alignment controls; and whether empty structs have a unique size.

### 4.4 Pointers, references, arrays, and spans

**LOCKED direction:** pointer types use postfix asterisk notation. Pointer syntax must remain direct and familiar.

```infinity
u8* bytes;
i32* integers;
f64* coordinates;
u8** pointer_to_bytes;
void* untyped_memory;
```

`T*` means a pointer to `T`. Repeated asterisks represent repeated pointer indirection. `void*` is the generic object-pointer type used by allocation functions and foreign interfaces. A `void*` returned by `Malloc` may be assigned to an object pointer type without an explicit cast. Conversions between unrelated typed pointers follow the explicit conversion rules defined by the language.

Pointer arithmetic is part of the language and is not restricted to compiler-proven array bounds. For a pointer to a complete object type, adding or subtracting an integer adjusts the represented address by that many elements, with the byte displacement scaled by the pointee type's size. On flat-address targets, pointer ordering should correspond to the target address ordering. Pointer subtraction should have a documented result type and rule. The target profile defines address-width behavior, including any wrapping or non-flat-address limitations. The compiler does not impose object-provenance or array-bound checks on ordinary pointer arithmetic.

The language does not require nullable-pointer wrappers, ownership wrappers, borrow syntax, lifetime parameters, borrow checking, automatic reference counting, or garbage collection. Null pointers are representable. Raw pointer conversions, aliasing, and explicit pointer arithmetic are available directly. The compiler must not reject a program solely because such operations are used.

Array declarations use a C-family form as the proposed default:

```infinity
u8 packet[1500];
i32 matrix[4][4];
u8* cursor = packet;
```

An array's storage, decay/conversion to pointer, indexing, and size-query rules must be explicitly specified. Indexing is defined in terms of pointer-plus-index and dereference semantics unless a distinct array operation is required. No mandatory runtime bounds check is inserted by default, and an index expression is not rejected merely because the compiler cannot prove it is in range.

A `span<T>` or similar range abstraction may exist as a library type or optional language facility. It is not a replacement for pointers and is never required for array access. References may also exist as a convenience type, but they must not impose hidden ownership or lifetime machinery.

The specification still needs to define alignment, object representation, pointer provenance (if any), integer-pointer conversion, aliasing assumptions, volatile access, atomic access, and target-specific address-space behavior. Defining these rules makes low-level code predictable; it does not authorize the compiler to impose a safety discipline.

### 4.5 Function types and closures

Candidate function type forms should describe parameter types, return type, calling convention, and possibly effect information.

The language should support:

- Function pointers.
- First-class function values.
- Closures with captured state.
- Higher-order functions.
- Explicit capture policies where needed.
- Calling-convention annotations.

Closure representation and capture lifetime must be specified carefully because the language uses manual memory management. A closure that captures a local variable cannot outlive that variable unless the captured state is stored in a longer-lived location or copied according to explicit semantics.

### 4.6 Static and dynamic typing

**PROPOSED:** static typing by default, with explicit dynamic facilities rather than making every value dynamically typed.

Illustrative example:

```infinity
i64 count = 100;
any dynamic_value = count;
```

The design should distinguish:

- Static type known during compilation.
- Runtime type information attached to a value or object.
- Type erasure.
- Dynamic dispatch.
- Checked and unchecked conversions.
- Dynamic casts and failure behavior.

A value's compile-time type should not automatically require runtime metadata. Runtime metadata should be retained when reflection, dynamic dispatch, or another explicit feature needs it.

### 4.7 Nominal and structural typing

**PROPOSED:** use nominal identity for declarations such as classes, structs, enums, and distinct types, while supporting explicitly defined structural compatibility for suitable interfaces or constraints.

This combination avoids requiring every type to participate in one global compatibility philosophy.

**OPEN:** the exact boundary between structural conformance, traits/interfaces, and implicit structural conversion. Implicit conversions should be deliberately specified to avoid surprising overload resolution.

### 4.8 Generics and constraints

Generics should support parametric abstraction without forcing runtime polymorphism.

Illustrative syntax:

```infinity
struct Array<T> {
    T* data;
    size length;
}

T Maximum<T>(T a, T b)
where T: Comparable {
    if a > b {
        return a;
    }
    return b;
}
```

Candidate capabilities:

- Type parameters.
- Compile-time value parameters.
- Constraints and bounds.
- Associated types.
- Generic functions and types.
- Explicit specialization.
- Partial specialization, if its rules can be made deterministic.
- Variadic generic parameters.
- Compile-time specialization and monomorphization.

The language must define generic overload selection, constraint satisfaction, specialization ordering, recursive instantiation limits, and whether any generic forms use runtime dictionaries or dispatch.

### 4.9 Type-level programming and advanced types

**LATER / PROPOSED:** consider support for:

- Union and intersection types.
- Type-level expressions.
- Dependent-type-inspired constraints.
- Compile-time reflection over types.
- Metatypes.
- Type construction through compile-time facilities.
- Explicit type erasure.
- Variance annotations where applicable.

These features should be introduced through precise rules, not bundled into an undefined promise of unlimited typing power.

## 5. Object model and multi-paradigm facilities

### 5.1 General policy

OOP is a first-class option, not the mandatory organizing principle of INFINITY. Plain functions, data structures, low-level memory operations, and functional code must remain natural without classes or inheritance.

### 5.2 Candidate object features

The proposed object model may include:

- Classes and instances.
- Structs and value aggregates.
- Single and multiple inheritance.
- Interfaces or traits.
- Virtual methods and dynamic dispatch.
- Static methods and class-associated members.
- Operator overloading.
- Prototype-based delegation.
- Metaclasses.
- Runtime reflection.
- Compile-time type and member inspection.
- Explicit construction and destruction operations.

These are proposed feature goals; individual syntax and semantics remain to be ratified.

### 5.3 Classes and inheritance

Illustrative syntax:

```infinity
class Entity {
public:
    u64 id;

    virtual void Identify() {
        print("Entity");
    }
}

class Machine : Entity {
public:
    f64 power;

    override void Identify() {
        print("Machine");
    }
}
```

Multiple inheritance is an intended capability:

```infinity
class Flyable {
    void Fly() {}
}

class Swimmable {
    void Swim() {}
}

class AmphibiousMachine : Flyable, Swimmable {
    void Operate() {}
}
```

**PROPOSED:** static dispatch where dynamic dispatch is not requested; explicit virtual/dynamic dispatch where requested. This provides predictable low-level behavior while keeping runtime polymorphism available.

**OPEN:** method-resolution order, diamond inheritance behavior, field layout under multiple inheritance, virtual-base semantics, and conflict-resolution syntax. C3 linearization is one candidate for method lookup, but it is not yet a locked decision.

### 5.4 Traits and interfaces

Traits or interfaces should provide reusable behavioral contracts without requiring inheritance from a concrete base class.

The design must define whether traits can contain fields, default implementations, associated types, static requirements, and state. It must also define conflict handling when multiple traits provide the same method.

### 5.5 Prototype-based objects and metaclasses

Prototype delegation and metaclasses are proposed advanced facilities. They should coexist with conventional classes rather than replace them.

The runtime cost and representation of these facilities must be explicit. A program that does not use dynamic object machinery should not be forced to link or pay for the full object runtime.

### 5.6 Operator overloading

Candidate syntax:

```infinity
struct Vector2 {
    f64 x;
    f64 y;

    operator +(Vector2 other) -> Vector2 {
        return Vector2(x + other.x, y + other.y);
    }
}
```

The specification must define overload resolution, associativity, precedence, implicit conversions, and whether user-defined operators can introduce new precedence levels. A conservative starting point is to let users overload existing operator tokens while keeping their precedence and associativity fixed.

## 6. Manual memory model

### 6.1 Core rule

**LOCKED:** INFINITY is designed around manual memory management. A mandatory tracing garbage collector is not part of the language model.

Developers control allocation, reallocation, and release. Optional library helpers and diagnostics may exist, but no ownership or lifetime system is required and no such system silently changes the program's memory behavior.

### 6.2 Basic allocation interface

The ordinary memory interface should look familiar and require no allocator wrapper or generic pointer syntax. The core surface interface is:

```infinity
void* Malloc(size bytes);
void* Realloc(void* memory, size bytes);
void Free(void* memory);
```

A normal use is:

```infinity
u8* memory = Malloc(1024);

memory[0] = 0xFF;

u8* shifted = memory + 512;
uintptr integer_address = shifted as uintptr;

Free(memory);
```

`Malloc` allocates the requested number of bytes and returns a `void*`. Assignment of that result to an object pointer such as `u8*` is permitted without a cast. The allocation is not automatically initialized. The programmer chooses the target type and controls the lifetime.

`Free` releases a pointer previously returned by a compatible allocation function. Passing a null pointer is a no-op. Passing an invalid pointer, freeing an allocation more than once, or using the allocation after release is the programmer's responsibility and is not prevented by a mandatory language check.

`Realloc` follows a documented C-family contract: on success it returns the resized allocation, preserving the initial bytes up to the smaller of the old and new sizes; on failure it returns null and leaves the original allocation valid. The exact behavior for a zero-size request must be fixed by the platform/runtime contract.

Allocation failure is reported by a null result unless the selected runtime profile explicitly specifies a different failure policy. `Malloc(0)` behavior must be documented consistently for each target profile. These rules must be stable across AOT and JIT execution.

### 6.3 Allocation and destruction

The language should support custom allocators and explicit lifetime control. It should not require every object to be allocated on a garbage-collected heap.

Possible allocation domains include:

- Stack or activation-record storage.
- Explicit heap allocation.
- Arena and region allocation.
- Pool allocation.
- Custom allocator implementations.
- Memory-mapped regions.
- Externally owned memory.

Destructors and RAII-like behavior may be offered as opt-in mechanisms, but the precise policy must be decided. The key requirement is that hidden destruction or allocation behavior must not violate the developer's expectations.

### 6.4 Aliasing, lifetime, and low-level behavior

INFINITY does not impose a mandatory safe-memory model. There is no required `unsafe` block, borrow checker, ownership checker, lifetime checker, non-null pointer type, or mandatory bounds-checking mode. The programmer may use raw pointers, pointer arithmetic, aliases, null pointers, manual allocation, manual release, and externally managed memory directly.

The language specification must nevertheless describe what the implementation guarantees. It should classify behavior into:

- **Language-defined behavior:** behavior specified consistently by INFINITY.
- **Implementation-defined behavior:** behavior for which the compiler or target must document its choice.
- **Unspecified behavior:** behavior for which the implementation may choose among permitted outcomes without documenting one fixed choice.
- **Undefined behavior:** behavior for which the language imposes no requirements, generally allowing the optimizer to assume that it does not occur.

This classification is not a safety restriction. It is the contract that tells programmers what they can rely on and tells optimizers which assumptions they may make. No automatic runtime guard, hidden ownership tracking, or silent repair is inserted merely because a program uses a raw pointer.

Optional diagnostics, sanitizers, static analyzers, and debugging instrumentation may be offered as tools or build options. They must not become mandatory language semantics or prevent a program from being compiled in the ordinary configuration unless the user explicitly enables a policy that requests such diagnostics.

## 7. Compile-time programming, reflection, and extensibility

### 7.1 Compile-time execution

Compile-time evaluation is a proposed major capability.

Candidate syntax:

```infinity
comptime u64 Factorial(u64 n) {
    if (n <= 1) {
        return 1;
    }
    return n * Factorial(n - 1);
}

const u64 RESULT = Factorial(10);
```

The specification must define which language operations are permitted at compile time, how compile-time memory is managed, whether compile-time code can perform I/O, how nondeterminism is handled, and what limits protect the compiler process.

The goal is powerful compile-time computation, not accidental dependence on arbitrary machine state.

### 7.2 Reflection

Both compile-time and runtime reflection are proposed.

Compile-time reflection may inspect declarations, types, fields, methods, attributes, and syntax structures. Runtime reflection may inspect objects and runtime type metadata where retained.

The two forms must be clearly distinguished. Compile-time reflection should not imply that every type carries runtime metadata.

### 7.3 Macros and compiler extensions

A long-term goal is extensible language syntax and compiler transformations.

Potential layers:

1. **Ordinary macros:** source- or syntax-level expansion.
2. **Compile-time functions:** execute during compilation and produce values or declarations.
3. **AST transformations:** inspect and transform structured syntax through a documented API.
4. **Compiler extensions:** participate in selected compiler stages through stable extension points.

These facilities need explicit phase boundaries, diagnostics, reproducibility rules, and versioning. Direct unrestricted mutation of compiler internals is not a substitute for a stable extension interface.

## 8. Multiple-IR compiler architecture

### 8.1 Locked pipeline

**LOCKED:** INFINITY uses multiple distinct IR representations in this order:

1. Logical IR.
2. High-Level IR (HIR).
3. Effect-Typed Sea of Nodes.
4. SSA CFG Medium Internal Representation.
5. Low-Level IR (LIR).

Revision 0.2 initially reserved the internal structures to the project owner. That reservation is superseded by the explicit delegation recorded in revision 0.3. The detailed IR structures, invariants, ABI contracts, and backend interfaces are specified in sections 27–48. The instruction-selection and register-allocation algorithms remain deliberately owner-selected.

### 8.2 Stage roles (descriptive, not structural prescriptions)

The following descriptions establish the intended role of each named stage without defining its data structures.

#### 1. Logical IR

The first IR stage represents the logical meaning of the source program. It should retain language-level information needed by subsequent stages, such as declared types, generic relationships, object-model information, compile-time results, and source-level semantics, as appropriate to the owner's design.

#### 2. High-Level IR (HIR)

HIR is the higher-level transformation stage. It may retain structured constructs and abstractions while enabling transformations that benefit from them, such as specialization, simplification, inlining decisions, dispatch analysis, and other high-level optimizations.

#### 3. Effect-Typed Sea of Nodes

This stage is explicitly an effect-typed sea-of-nodes representation. Its design should account for the effects and dependencies needed to preserve observable behavior. Areas that language semantics may require representing include data dependence, control dependence, memory effects, calls, exceptions, atomics, synchronization, and I/O. This list is a set of semantic concerns, not a proposed node taxonomy.

#### 4. SSA CFG Medium IR

This stage is an SSA-based medium-level representation with an explicit control-flow graph. Its canonical form uses block parameters rather than separate phi instructions; the complete representation and verifier rules are specified in section 32.

#### 5. Low-Level IR (LIR)

LIR is the target-specific machine-operation representation produced after ABI lowering and instruction selection, using virtual registers before allocation. Its operand model, machine instruction descriptors, constraints, frame objects, and pre-/post-allocation invariants are specified in section 33. The instruction-selection and register-allocation algorithms remain owner-selected.

### 8.3 Cross-stage correctness contracts

Although the IR internals are owner-designed, the compiler architecture needs common contracts:

- Every stage must preserve the source program's specified observable semantics.
- Every transformation must state its preconditions and correctness obligations.
- Source locations and diagnostic provenance should be preserved or recoverable.
- Type and layout information must remain available until no later stage requires it.
- Memory and effect semantics must not be weakened by an invalid reordering or elimination.
- Exceptional and non-local control transfers must remain semantically equivalent.
- Debugging and profiling information should remain traceable across transformations.
- The AOT and JIT compilation paths must agree on the meaning of the program.

### 8.4 No prescribed backend dependency

No external backend framework is locked by the current design. LLVM is not a required architectural component. The compiler may use its own code-generation infrastructure or later adopt external tools by an explicit project decision.

## 9. Execution architecture: AOT and AOT-first JIT hybrid

### 9.1 Two execution choices

INFINITY provides two execution modes:

1. **AOT-only:** compile the program ahead of execution and run the generated native code. No runtime JIT or OSR is required in this mode.
2. **AOT + JIT hybrid:** begin in AOT-generated native code. The runtime may compile selected hot loops and transfer execution into JIT-generated optimized code using On-Stack Replacement (OSR). If JIT assumptions become invalid, deoptimization returns execution to the corresponding AOT continuation.

The hybrid is not a JIT-first system and does not replace the AOT baseline. AOT remains the execution foundation and fallback.

### 9.2 Hybrid lifecycle

```text
AOT compilation
      |
      v
AOT native executable
      |
      v
Program begins in AOT code
      |
      v
AOT loop executes and is observed
      |
      v
Loop becomes sufficiently hot
      |
      v
JIT compiles an optimized loop version
      |
      v
OSR transfers the live execution state
      |
      v
JIT-optimized loop executes
      |
      +-----------------------------+
      |                             |
      v                             v
Assumptions remain valid       Guard/assumption fails
      |                             |
      v                             v
Continue JIT execution        Deoptimization
                                    |
                                    v
                          Reconstruct AOT state
                                    |
                                    v
                          Resume equivalent AOT
                          continuation
```

### 9.3 On-Stack Replacement (OSR)

OSR transfers an already-running activation from AOT code into JIT-compiled code. The transfer must preserve the live program state required by the destination code.

The runtime and compiler must agree on:

- Eligible OSR entry points, including loop entry or other safe points.
- The mapping from live AOT values to JIT entry values.
- The mapping of control position and loop iteration state.
- Values that are materialized, virtualized, or otherwise reconstructed.
- Stack and call-frame requirements.
- Exception and unwind state.
- Memory and synchronization state.
- Debugging/profiling identity where required.

The exact OSR metadata and transfer mechanism are implementation decisions, but semantic continuity is mandatory.

### 9.4 Deoptimization

Deoptimization transfers execution from optimized JIT code back to the equivalent point in the AOT baseline.

It is not a program restart, loop restart, or rollback of already-observed side effects. The runtime must reconstruct a valid AOT execution state corresponding to the JIT continuation and resume from that point.

Deoptimization may be triggered by invalidated assumptions, failed guards, invalidated dependencies, or other conditions defined by the JIT design.

The system should avoid repeatedly entering a JIT version that immediately deoptimizes for the same reason. Recompilation, blacklisting, backoff, and profiling policies are **OPEN** runtime decisions.

### 9.5 JIT and AOT semantic equivalence

The same source program must have equivalent observable behavior in AOT-only and hybrid modes, except for explicitly permitted differences such as timing and performance. This includes:

- Memory behavior.
- Exceptions and error propagation.
- I/O and externally visible side effects.
- Atomic and synchronization semantics.
- Volatile or externally observable operations.
- Program ordering guarantees.

Optimizations may speculate only when the runtime can detect invalid assumptions and safely deoptimize or otherwise preserve the language's required behavior.

### 9.6 Runtime responsibilities

Potential runtime components include:

| Component | Responsibility |
|---|---|
| Hotness profiler | Identify candidate hot loops |
| JIT compiler interface | Request and publish optimized code |
| OSR manager | Transfer active execution into JIT code |
| Deoptimization manager | Reconstruct and resume AOT state |
| Code cache | Manage generated JIT code and its lifetime |
| Dependency tracking | Track assumptions that may be invalidated |
| Runtime metadata | Maintain mappings needed for OSR, deoptimization, exceptions, and debugging |

The runtime should avoid imposing JIT infrastructure on AOT-only deployments.

## 10. C++ compiler implementation

### 10.1 Implementation language

**LOCKED:** the initial compiler implementation is written in C++.

C++ is the implementation language for the compiler infrastructure; it does not define INFINITY's source-language semantics.

### 10.2 Proposed source tree

The following is an organizational proposal. It does not define the IR structure.

```text
INFINITY/
|
+-- compiler/
|   +-- source/
|   |   +-- source_manager/
|   |   +-- diagnostics/
|   |
|   +-- frontend/
|   |   +-- lexer/
|   |   +-- parser/
|   |   +-- ast/
|   |   +-- syntax/
|   |
|   +-- semantic/
|   |   +-- symbols/
|   |   +-- scopes/
|   |   +-- types/
|   |   +-- overload_resolution/
|   |   +-- generics/
|   |   +-- object_model/
|   |   +-- compile_time/
|   |
|   +-- ir_pipeline/
|   |   +-- logical_ir/       # Internal design owned by project author
|   |   +-- high_level_ir/    # Internal design owned by project author
|   |   +-- effect_sea/       # Internal design owned by project author
|   |   +-- ssa_cfg/          # Internal design owned by project author
|   |   +-- low_level_ir/     # Internal design owned by project author
|   |
|   +-- optimization/
|   +-- codegen/
|   |   +-- aot/
|   |   +-- jit/
|   |
|   +-- driver/
|
+-- runtime/
|   +-- memory/
|   +-- profiling/
|   +-- osr/
|   +-- deoptimization/
|   +-- code_cache/
|   +-- reflection/
|   +-- concurrency/
|
+-- stdlib/
|   +-- core/
|   +-- memory/
|   +-- collections/
|   +-- io/
|   +-- math/
|   +-- algorithms/
|
+-- specification/
|   +-- language-overview.md
|   +-- grammar.md
|   +-- types.md
|   +-- object-model.md
|   +-- memory-model.md
|   +-- compile-time.md
|   +-- execution-model.md
|   +-- ir-interfaces.md
|
+-- tests/
|   +-- lexer/
|   +-- parser/
|   +-- semantic/
|   +-- language/
|   +-- memory/
|   +-- ir-conformance/
|   +-- aot/
|   +-- jit/
|   +-- osr/
|   +-- deoptimization/
|
+-- examples/
+-- docs/
+-- CMakeLists.txt
```

### 10.3 Major compiler subsystems

The C++ implementation should separate concerns:

- **Source manager:** files, source buffers, spans, imports, and source identity.
- **Lexer:** tokenization and precise source locations.
- **Parser:** grammar and syntax construction.
- **AST:** source-level syntax representation.
- **Diagnostics:** errors, warnings, notes, and source excerpts.
- **Symbol system:** declarations, scopes, visibility, imports, and name resolution.
- **Type system:** type identity, compatibility, inference, constraints, and layout queries.
- **Semantic analysis:** validation and resolution of source-language meaning.
- **Compile-time engine:** evaluation and reflection as those features are specified.
- **IR pipeline coordinator:** stage ordering and transformation invocation, without prescribing IR internals.
- **Code generation:** AOT and JIT code-generation paths.
- **Runtime interface:** profiling, OSR, deoptimization, code cache, and runtime metadata.

## 11. Diagnostics, tooling, and developer experience

These are not optional luxuries for a language with advanced type and compile-time facilities.

The compiler should aim for:

- Precise source spans and multi-location diagnostics.
- Clear explanations of overload and constraint failures.
- Diagnostics that identify inheritance and dispatch conflicts.
- Compile-time evaluation traces.
- Warnings for suspicious manual-memory operations where analysis is enabled.
- Debug information across all IR stages and generated code.
- Stable machine-readable diagnostic output.
- A formatter and language server eventually.

**OPEN:** warning policy, lint configuration, formatter rules, module/package distribution, build system, debugger protocol, and language-server capabilities.

## 12. Testing and correctness strategy

A compiler of this scope needs more than example programs.

### 12.1 Front-end tests

- Lexer unit tests, including malformed and Unicode input.
- Parser tests for valid and invalid grammar.
- Golden tests for AST shape and diagnostics.
- Name-resolution and visibility tests.
- Type-checking and inference tests.
- Overload and generic constraint tests.

### 12.2 Semantic tests

- Evaluation-order tests.
- Integer and floating-point edge cases.
- Pointer, aliasing, and lifetime tests.
- Object construction and destruction tests.
- Inheritance and dispatch tests.
- Exception and control-transfer tests.
- Compile-time evaluation reproducibility tests.

### 12.3 IR pipeline tests

Because the IR internals are owner-designed, this document does not prescribe their test format. Each stage should nevertheless have:

- Structural validation.
- Invariant checking.
- Transformation tests.
- Semantic-preservation tests where practical.
- Cross-stage conformance tests.
- Provenance/debug-metadata tests.

### 12.4 AOT/JIT tests

Hybrid execution requires dedicated tests for:

- AOT baseline correctness.
- Hot-loop detection.
- JIT compilation success and failure.
- OSR at supported entry points.
- Live-state transfer correctness.
- Deoptimization at every supported deopt point.
- Side-effect preservation across deoptimization.
- Exception and unwind behavior across transitions.
- Repeated OSR/deoptimization behavior.
- Equivalence between AOT-only and hybrid observable results.

## 13. Development roadmap

The order below is a proposed dependency-aware sequence. It does not require implementing every advanced language feature before a useful compiler exists.

### Phase 0 — Language and architecture specification

- Approve syntax conventions.
- Define primitive types and declaration forms.
- Define type identity and conversions.
- Define function and overload semantics.
- Define manual memory semantics.
- Define the object model baseline.
- Define the multi-IR stage interfaces at the architectural level.
- Define AOT and hybrid execution contracts.

### Phase 1 — Minimal front end

- Source manager and diagnostics.
- Lexer.
- Parser.
- AST.
- Basic declarations, expressions, functions, and control flow.

### Phase 2 — Initial semantics and AOT execution

- Symbol resolution.
- Primitive type checking.
- Type inference foundations.
- Function calls and overload foundations.
- AOT path through the project's IR pipeline.
- Native executable generation.

### Phase 3 — Systems foundations

- Pointers and references.
- Explicit allocation and release.
- Struct layout and alignment.
- External functions and ABI interoperability.
- Low-level operations and target integration.

### Phase 4 — Advanced type system

- Generics and constraints.
- Specialization.
- Composite and advanced types.
- Operator overloading.
- Type reflection foundations.

### Phase 5 — Object model

- Classes and methods.
- Inheritance.
- Traits/interfaces.
- Virtual dispatch.
- Multiple inheritance and conflict resolution.
- Runtime metadata where needed.

### Phase 6 — Compile-time programming

- Compile-time functions.
- Constant evaluation.
- Compile-time reflection.
- Macros and AST transformations.
- Compiler extension interfaces.

### Phase 7 — Hybrid runtime

- Hotness measurement.
- JIT compilation path.
- OSR metadata and transfer.
- Deoptimization metadata and state reconstruction.
- AOT/JIT equivalence testing.

### Phase 8 — Advanced runtime and ecosystem

- Concurrency and synchronization facilities.
- Dynamic loading where supported.
- Runtime reflection expansion.
- Debugger and language-server support.
- Additional targets and backends.

### Phase 9 — Self-hosting (long-term)

Once INFINITY is sufficiently mature, the compiler may be reimplemented in INFINITY. A self-hosting milestone should include a reproducible bootstrap process and independently verifiable compiler artifacts.

## 14. Decisions still required

The following list prevents proposals from quietly becoming assumed language rules.

### 14.1 Syntax

- How should `auto` inference interact with overloaded expressions and generic calls? (`var` and `let` are not part of the language.)
- Are semicolons optional, required, or context-dependent?
- Are blocks expressions?
- What is the exact syntax for modules, visibility, attributes, and external linkage?
- How are arrays, slices, tuples, lambdas, and pattern matching written?
- Is user-defined syntax allowed to change grammar, or only expand predefined syntactic forms?

### 14.2 Type system

- What are the exact primitive type definitions and numeric conversion rules?
- Is `any` a dynamic value type, a top type, or both through separate constructs?
- What is the exact relationship between nominal and structural typing?
- How are nullability and optional values represented?
- What exact qualifier and conversion rules apply to pointers and references?
- What generic specialization rules are supported?
- Are dependent types a long-term goal, and to what extent?
- What is the type inference boundary?

### 14.3 Object model

- What is the exact class/struct distinction?
- What method dispatch is the default?
- What method-resolution order governs multiple inheritance?
- How are field layout and virtual bases handled?
- Can traits contain state?
- What are the exact semantics of prototypes and metaclasses?
- Are constructors and destructors implicit, explicit, or optionally RAII-based?

### 14.4 Memory and execution semantics

- Which operations have language-defined, implementation-defined, unspecified, or undefined behavior? No mandatory `unsafe` context is planned.
- What are the exact pointer representation, provenance, aliasing, and integer-conversion rules?
- What are the default allocation and stack-storage rules?
- Are destructors called automatically in any opt-in scope?
- How are exceptions represented across AOT/JIT transitions?
- What are the permitted OSR points and deoptimization guarantees?
- What profiling thresholds or policies govern JIT compilation?

### 14.5 Compiler and ecosystem

- Which targets are first-class for the initial compiler?
- Which object format and platform ABIs are supported first?
- Is the JIT in-process only?
- How are compiler plugins versioned and sandboxed, if at all?
- What is the module/package/build model?
- What debugger and language-server protocols are targeted?

## 15. Initial acceptance criteria

A first meaningful INFINITY compiler release should be able to:

1. Parse and diagnose a documented subset of INFINITY.
2. Compile primitive types, variables, functions, expressions, and control flow.
3. Produce a native executable through the Logical IR → HIR → Effect-Typed Sea of Nodes → SSA CFG Medium IR → LIR pipeline.
4. Implement explicit memory allocation and release in the documented subset.
5. Provide reliable diagnostics and automated tests.
6. Preserve the distinction between AOT-only and AOT/JIT hybrid execution modes, even if JIT support is implemented later.

A first hybrid-capable release should additionally:

1. Begin execution in AOT code.
2. Identify hot loops.
3. Compile eligible loops to JIT code.
4. Transfer active execution through OSR while preserving live state.
5. Deoptimize to the equivalent AOT continuation when required.
6. Demonstrate semantic equivalence between AOT-only and hybrid modes.

---

## 16. Expanded type-system design

This section develops the type system into a coherent foundation for systems programming, abstraction, generic programming, and runtime polymorphism. The intent is broad expressiveness with predictable representation and conversion rules.

### 16.1 Type-system architecture

INFINITY should distinguish the following concepts instead of blending them into one mechanism:

1. **Type identity:** what makes two declared types the same or different.
2. **Type representation:** how a value is laid out in memory.
3. **Type compatibility:** when a value of one type may be used where another is expected.
4. **Conversion:** how a value is transformed from one type to another.
5. **Dispatch:** how the implementation selects an operation at compile time or runtime.
6. **Metadata:** information about a type available during compilation or execution.

A type may have a nominal identity while sharing representation with another type. A type may satisfy a structural interface without inheriting from a common base class. A generic abstraction may be specialized into concrete machine-level implementations without requiring runtime type metadata.

### 16.2 Primitive numeric types

The proposed primitive numeric family is:

| Family | Types | Purpose |
|---|---|---|
| Signed integers | `i8`, `i16`, `i32`, `i64`, `i128` | Signed fixed-width arithmetic |
| Unsigned integers | `u8`, `u16`, `u32`, `u64`, `u128` | Unsigned fixed-width arithmetic |
| Floating point | `f16`, `f32`, `f64`, `f128` | Floating-point computation |
| Target-sized | `size`, `isize`, `uintptr` | Sizes, signed pointer differences, and pointer-representing integers |
| Boolean | `bool` | Boolean values |
| Character | `char`, `rune` | Code-unit or Unicode-scalar-oriented character values, once encoding semantics are fixed |

`size` is an unsigned integer type capable of representing the maximum size of an object addressable by the current target. `isize` is its signed counterpart where supported. `uintptr` is an unsigned integer type capable of representing an object pointer value on targets that provide such a representation. The language must document targets where an exact pointer-to-integer round trip is unavailable.

The specification must define:

- Integer overflow behavior for each operation and build mode.
- Signed and unsigned conversion rules.
- Shift behavior when the shift count is outside the type width.
- Integer literal typing and suffixes.
- Floating-point formats and rounding behavior.
- NaN, infinity, signed zero, and denormal handling.
- Whether fused multiply-add may be introduced by optimization.
- The meaning of `f128` on targets without native 128-bit floating-point arithmetic.

The recommended baseline is explicit fixed-width types with no silent narrowing. Integer literals should use a documented inference/ranking rule, and programmers should be able to request exact literal types with suffixes or explicit declarations.

### 16.3 Type inference

Explicit declarations remain the primary and most readable form:

```infinity
i32 count = 12;
f64 ratio = 0.25;
u8* data = Malloc(4096);
```

`auto` requests inference from the initializer:

```infinity
auto count = 12;
auto ratio = 0.25;
auto data = Malloc(4096);
```

Inference must be deterministic and local wherever possible. It should not depend on unrelated later statements, hidden whole-program guesses, or runtime profiling. The compiler should report the inferred type in diagnostics and IDE tooling.

The specification must settle literal defaults, overload resolution with inferred arguments, inference through generic calls, recursive inference, and whether a declaration may use `auto` without an initializer. The recommended initial rule is that `auto` requires an initializer and infers one concrete static type.

### 16.4 Qualifiers and immutability

`const` is an explicit qualifier. Ordinary declarations remain mutable by default. The qualifier system should distinguish immutability of a binding from immutability of the object reached through a pointer.

The proposed model supports:

- Immutable values and bindings.
- Pointer-to-constant data.
- Constant pointer bindings.
- Volatile access for externally observable memory.
- Atomic-qualified objects or explicit atomic types.
- Alignment and representation attributes where needed.

Qualifiers must compose predictably with pointers, arrays, function types, aliases, and generic substitutions. The language should not silently infer deep immutability from a top-level `const`.

### 16.5 Pointers and pointer conversions

Pointers are ordinary values. Pointer types use postfix asterisks:

```infinity
u8* first;
u8** second;
void* raw;
```

The type checker permits the conversions defined by the pointer conversion table. At minimum, an object pointer may convert to `void*`, and `void*` may convert back to an object pointer without a cast. Conversions between unrelated object pointer types should use an explicit cast unless a documented qualification conversion applies.

Pointer arithmetic uses pointee size. `pointer + integer` and `pointer - integer` move by elements, not bytes. A programmer who wants byte-oriented arithmetic can use `u8*` or an explicit integer conversion. Integer-pointer conversion is spelled with `as`:

```infinity
uintptr raw_address = data as uintptr;
u8* restored = raw_address as u8*;
```

The language must document which targets guarantee round-tripping and what happens when an integer does not represent a valid pointer. No hidden pointer wrapper or ownership object is introduced by these conversions.

### 16.6 Arrays, slices, and aggregate storage

Fixed arrays use a C-family declarator form:

```infinity
u8 packet[1500];
i32 table[8][16];
```

The language should specify array element layout, alignment, initialization, decay/conversion to pointer, and the meaning of `sizeof` on an array versus a pointer. Array indexing should have a direct, unsurprising relationship to pointer arithmetic.

A slice or span abstraction may be supplied as a library-level type, optionally with compiler-supported syntax. It is a convenience for APIs that want a pointer-plus-length pair. It is not mandatory for raw memory access and does not impose ownership.

### 16.7 Structs, unions, and enumerations

A `struct` aggregates fields in declaration order unless an explicit layout attribute says otherwise:

```infinity
struct Vector3 {
    f32 x;
    f32 y;
    f32 z;
}
```

A `union` overlays storage:

```infinity
union NumberBits {
    u32 integer;
    f32 floating;
}
```

An enumeration defines named constants. A tagged enumeration may carry payloads:

```infinity
enum Result<T, E> {
    Success(T value),
    Failure(E error)
}
```

The specification must define default layout, padding, alignment, empty aggregates, field ordering, union active-member semantics, enum representation, and explicit layout controls. C-compatible layout must be available for ABI interoperation.

### 16.8 Nominal, structural, and distinct types

Nominal types have identity based on their declaration. Two separately declared nominal types remain distinct even if their fields match. Structural compatibility is based on required members or operations and is useful for interfaces, traits, and generic constraints.

Aliases introduce another name for an existing type:

```infinity
type UserID = u64;
```

Distinct types create a new type identity over an existing representation:

```infinity
distinct type AccountID = u64;
```

Conversions between distinct types should be explicit unless an operator or function specifically supports both types. This prevents accidental mixing of values that share representation but have different meanings.

### 16.9 Generics and constraints

Generics should support type parameters, compile-time value parameters, constraints, associated types, variadic parameters, specialization, and monomorphization.

```infinity
struct Array<T> {
    T* data;
    size length;
}

T Maximum<T>(T a, T b)
where T: Comparable {
    if (a > b) {
        return a;
    }
    return b;
}
```

The generic model should define:

- Type parameters and compile-time value parameters.
- Constraints over required functions, operators, associated types, and constants.
- Generic functions, types, methods, and interfaces.
- Explicit and partial specialization where deterministic.
- Variadic type parameters and parameter packs.
- Recursive instantiation and compile-time resource limits.
- Overload selection and specialization ordering.
- Monomorphized code generation and optional shared-code strategies.

The recommended default is monomorphization for statically known generic arguments. This preserves direct calls and allows optimization over concrete types. Runtime dictionaries or dynamic generic dispatch may be offered as explicit alternatives where code-size reduction or dynamic behavior is needed.

### 16.10 Function types and closures

Functions are values. The language should support named functions, function pointers, closures, lambdas, higher-order functions, and callbacks.

A function type must describe parameter types, return type, calling convention, and any relevant effect or ABI properties. A function pointer must be representable without requiring heap allocation. A closure may contain both executable code identity and captured state; its storage and lifetime remain explicit under the manual-memory model.

The compiler must not silently extend a captured variable's lifetime through a hidden garbage collector. Capture-by-value, capture-by-reference, and explicit capture lists should be available. The programmer controls the lifetime of any referenced storage.

### 16.11 Dynamic values and runtime type information

Static typing is the default. Dynamic values are opt-in.

`any` should represent a dynamically typed value with documented storage and metadata behavior. It must be distinguished from a top type used only as a compile-time constraint. A dynamic value may carry runtime type identity and a payload, or use an implementation-specific representation documented by the runtime ABI.

Runtime type metadata is not mandatory for every type. A program that does not use runtime reflection, dynamic casts, dynamic dispatch, or dynamic containers should not pay for general runtime type descriptors merely because the language supports them.

---

## 17. Object model and abstraction systems

INFINITY supports object-oriented programming without making it the organizing principle of every program.

### 17.1 Structs and classes

A `struct` is a data aggregate with value-oriented default semantics. A `class` is an object-oriented declaration that may provide methods, access control, inheritance, virtual dispatch, and class-associated state. The precise copying and identity rules must be explicit rather than inferred from the name alone.

```infinity
class Entity {
public:
    u64 id;

    virtual void Identify() {
        print("Entity");
    }
}

class Machine : Entity {
public:
    f64 power;

    override void Identify() {
        print("Machine");
    }
}
```

The default should be static dispatch unless a method is explicitly virtual or selected through a dynamically dispatched interface. This avoids imposing vtables on classes that do not need dynamic dispatch.

### 17.2 Inheritance

The object model should support single inheritance and multiple interface/trait implementation. Multiple concrete inheritance is a proposed advanced feature because it creates layout and method-resolution complexity.

If multiple concrete inheritance is supported, the language must specify:

- A deterministic method-resolution order.
- Rules for duplicate base subobjects.
- Diamond inheritance behavior.
- Explicit conflict resolution.
- Field layout and base-subobject offsets.
- Virtual-base behavior, if present.
- Constructor and destructor ordering, if constructors/destructors are adopted.

C3 linearization is a candidate for method lookup, but it is not locked. The language should prefer explicit conflict resolution over silently selecting an arbitrary implementation.

### 17.3 Interfaces and traits

Interfaces and traits define behavioral contracts without requiring a shared concrete base class. They may describe required methods, associated types, constants, and optionally default implementations.

The design should decide whether traits may contain state. A simple initial model is stateless traits with default methods, leaving state composition to structs and classes. A later extension may support stateful mixins with explicit layout rules.

### 17.4 Operator overloading

User-defined types may overload existing operators. The operator token's precedence and associativity remain fixed by the language; user code cannot silently redefine global parsing rules.

The specification must define overload lookup, candidate ranking, implicit conversions, ambiguity diagnostics, and restrictions on operators that must preserve language-level short-circuiting or assignment semantics.

### 17.5 Prototype-based objects and metaclasses

Prototype delegation and metaclasses are long-term facilities. They should coexist with static classes rather than replacing them. Programs that do not use prototype lookup or metaclass behavior should not link or pay for those runtime mechanisms.

---

## 18. Compile-time execution and metaprogramming

Compile-time programming is a major differentiator for INFINITY. It should be a real programming environment, not a collection of text macros.

### 18.1 Compile-time functions

A compile-time function executes during compilation and can produce constants, types, declarations, or generated syntax, subject to the documented compile-time API.

```infinity
comptime u64 Factorial(u64 n) {
    if (n <= 1) {
        return 1;
    }
    return n * Factorial(n - 1);
}

const u64 FACTORIAL_10 = Factorial(10);
```

The compiler should permit compile-time loops, recursion, generic calls, type inspection, and compile-time data structures. A function should be usable at compile time when its operations are available in the compile-time environment and its inputs are compile-time-known.

### 18.2 Compile-time values and parameters

Generic declarations should accept compile-time values as parameters in addition to types. This enables fixed-size containers, generated lookup tables, statically specialized algorithms, and dimension-aware abstractions.

```infinity
struct Matrix<T, size Rows, size Columns> {
    T elements[Rows][Columns];
}
```

The compiler must define parameter identity, evaluation timing, and specialization caching. Compile-time values that affect generated layout or code identity must participate in specialization keys.

### 18.3 Reflection

Compile-time reflection should inspect declarations, types, fields, methods, attributes, generic parameters, layouts, and syntax nodes. It should expose structured compiler information rather than requiring source-text parsing.

Illustrative intent:

```infinity
comptime void GenerateFieldReport(type T) {
    for (field in Reflect.Fields(T)) {
        print(field.Name, field.Type);
    }
}
```

This is illustrative syntax only. The reflection API must define stable metadata objects and versioning rules.

Runtime reflection is separate. It is used only where the program requests runtime metadata. It may inspect dynamic objects, class hierarchies, methods, and retained type descriptors.

### 18.4 Macros and syntax transformations

INFINITY should support several distinct metaprogramming levels:

1. **Declarative macros:** reusable syntax forms that expand into ordinary INFINITY syntax.
2. **Compile-time functions:** computations that return values or declarations.
3. **AST transformations:** structured inspection and transformation of parsed syntax trees.
4. **Declaration generation:** creation of types, functions, methods, and constants.
5. **Compiler extensions:** plugins that participate in documented extension points.

Macros should operate on syntax structures, not merely perform fragile text replacement. Hygiene should be available as a default behavior, with explicit escape mechanisms for macros that intentionally capture names.

### 18.5 Compile-time environment and reproducibility

The compiler must distinguish compile-time evaluation from runtime execution. It must document the available host services, file access, environment access, and build inputs. Reproducible builds should be supported by allowing projects to constrain external inputs and record compile-time dependencies.

The language should not make arbitrary host access an invisible side effect. When compile-time code reads files, environment variables, generated resources, or external tools, the build system should be able to record those dependencies. The exact permission model is a build-tool decision, not an ownership or memory-safety rule in the language.

### 18.6 Compiler extension API

Compiler extensions should use a documented API with explicit versioning and phase contracts. An extension may inspect supported compiler objects and return transformations or diagnostics. It should not depend on undocumented internal pointers or the private layout of an IR.

The project may permit native plugins with the same trust assumptions as other native build tools. Plugin isolation, signature verification, and sandboxing are deployment choices; they are not mandatory language semantics.

---

## 19. Control flow and error handling

INFINITY should provide several interoperable control-flow and error-handling approaches.

### 19.1 Pattern matching

Pattern matching should work with enumerations, tagged unions, tuples, and user-defined patterns where supported.

```infinity
match (result) {
    Success(value) => Use(value);
    Failure(error) => Report(error);
}
```

The compiler should diagnose non-exhaustive matches when the matched type has a statically knowable finite set of cases. An explicit wildcard/default branch handles intentionally partial matches.

### 19.2 Exceptions

Exceptions are a proposed optional error-propagation mechanism. They should support throwing, catching, stack unwinding, and foreign-exception boundaries. Programs that do not use exceptions should not be forced to carry an exception runtime beyond what their target ABI requires.

The specification must define exception object lifetime, propagation across ABI boundaries, destructor interaction if destructors exist, and behavior during AOT/JIT transitions.

### 19.3 Result-style errors

A `Result<T, E>` type or equivalent standard-library abstraction should support explicit error returns without exceptions. It should compose with pattern matching and generic functions.

### 19.4 Returns, jumps, and labels

The core language should support ordinary returns, loop control, labeled breaks/continues, and explicit labels where useful for low-level control flow. A low-level jump facility may be considered for systems code, subject to clear rules for stack state, destructors, and compiler-visible control flow.

### 19.5 Coroutines and generators

Coroutines, generators, and asynchronous functions should be distinct concepts even if they share compiler machinery. A generator yields a sequence of values. A coroutine suspends and resumes according to a defined protocol. An asynchronous function represents an operation that may complete later.

The compiler should make coroutine frame allocation and lifetime behavior understandable. The default runtime should not imply garbage collection; coroutine frames must have a documented allocation strategy and may be allocated by the caller, a task scheduler, or an explicit allocator policy.

---

## 20. Concurrency and parallel execution

Concurrency should be available at several levels so that the programmer can choose the appropriate model.

### 20.1 Threads

Native threads should be available through a standard library with access to platform thread facilities. The language should not require all concurrency to use async tasks.

### 20.2 Tasks and asynchronous functions

The proposed syntax is:

```infinity
async Task<i32> Calculate() {
    return 100 * 100;
}

Task<i32> pending = Calculate();
i32 result = await pending;
```

The precise spelling of task types and `await` is open. The semantics must define suspension points, task completion, cancellation, exception propagation, scheduler interaction, and task-frame allocation.

### 20.3 Parallel execution

Parallel loops and parallel algorithms should be offered through the standard library or optional language constructs. The programmer should decide whether work is parallelized and what synchronization is required. The compiler may optimize parallel work when semantics permit, but it must not silently parallelize code whose ordering or side effects would change.

### 20.4 Atomics and synchronization

The language/runtime should support atomic loads, stores, read-modify-write operations, fences, mutexes, condition variables, semaphores, read/write locks, barriers, and channels.

Memory ordering should expose a well-defined model, including relaxed, acquire, release, acquire-release, and sequentially consistent operations where supported. The memory model must specify data races and synchronization relationships. It must not treat ordinary memory accesses as atomic by default.

### 20.5 SIMD and vector operations

SIMD should be available through portable vector types and target-specific intrinsics. The compiler may auto-vectorize loops when it can establish equivalence under the selected floating-point and aliasing rules. Programmers should be able to use explicit vector operations when they need direct control.

### 20.6 Thread-local storage

Thread-local variables should have explicit storage duration and initialization rules. Thread-local destruction, if supported, must be documented and must not be confused with garbage collection.

---

## 21. Foreign-function and platform interoperability

Interoperability is a core capability, not a peripheral convenience.

### 21.1 C ABI

INFINITY should support direct declarations of external C functions, data structures, and symbols. The C ABI mode must specify calling convention, symbol naming, layout, alignment, variadic behavior, and error conventions.

```infinity
extern "C" i32 puts(const char* text);
```

The exact declaration syntax is proposed. C-compatible types and layouts should be available without requiring a wrapper object model.

### 21.2 C++ interoperability

C++ interoperability should be supported through documented compiler/ABI compatibility profiles. The specification must not promise universal compatibility across arbitrary C++ compilers, standard-library versions, or compiler flags. Stable C ABI boundaries should remain available as the portable fallback.

### 21.3 Shared libraries and dynamic loading

The standard runtime should support linking static and shared libraries. Dynamic loading may be offered through a platform library with explicit symbol lookup and lifetime rules.

### 21.4 Calling conventions and linkage

Functions should be able to declare platform calling conventions such as the target's default convention and supported foreign conventions. Linkage should specify symbol visibility, export/import status, name mangling, and whether a function is callable from foreign code.

### 21.5 Operating-system APIs and hardware access

The standard library should provide thin platform bindings without preventing direct calls to native APIs. Architecture-specific instructions and privileged operations belong in target-specific intrinsic or assembly facilities, not in the mandatory syntax for ordinary code.

---

## 22. Execution architecture and optimization strategy

This section extends, but does not replace, the locked AOT and AOT-first hybrid execution model.

### 22.1 AOT-only execution

AOT-only mode produces a native executable or library before program execution. It must not require a JIT runtime, hotness profiler, code cache, or OSR manager. The deployment artifact should include only the runtime facilities actually required by the program and target profile.

### 22.2 AOT-first hybrid execution

Hybrid mode begins in AOT-generated code. The runtime observes execution and may compile hot loops or other eligible regions. OSR transfers live execution into optimized code. Deoptimization reconstructs the equivalent AOT continuation when a speculative assumption fails.

JIT code must not become the only valid implementation of a program region. The AOT version remains the semantic baseline and fallback.

### 22.3 Optimization levels

The compiler should define stable optimization profiles, for example:

| Profile | Goal |
|---|---|
| `O0` | Minimal optimization, fast compile, straightforward debugging |
| `O1` | Local simplification and basic optimization |
| `O2` | Broad optimization suitable for normal release builds |
| `O3` | Aggressive optimization, including inlining and loop transformations |
| `Os` | Optimize code size |
| `Oz` | Strong code-size prioritization where supported |
| `Ofast` | Optional relaxed numerical/semantic assumptions, explicitly documented |

The exact option names remain proposed. Optimization profiles must not silently change language-defined behavior. Any profile that relaxes floating-point rules or other guarantees must explicitly state the changed contract.

### 22.4 Whole-program and link-time optimization

Whole-program optimization and link-time optimization should analyze functions and data across compilation units when the build supplies sufficient visibility. They may enable devirtualization, dead-code elimination, constant propagation, internalization, and cross-module inlining.

### 22.5 Profile-guided optimization

Profile-guided optimization should use runtime data to inform code layout, inlining, branch weighting, and specialization. Profiles must be associated with compatible build identities so stale or unrelated profiles are not silently treated as exact facts.

### 22.6 JIT specialization

The JIT may specialize hot code using observed types, branch distributions, loop trip counts, and other runtime profiles. Speculative assumptions require guards or another correctness mechanism. When an assumption fails, the runtime deoptimizes to the equivalent AOT state.

### 22.7 Optimization control

Programmers should be able to control optimization at function, module, and build scope through documented attributes or compiler options. Attributes such as inline/no-inline, hot/cold, and optimization barriers may be supported. Their semantics must be precise: a hint may be advisory, while a hard constraint must be explicitly identified as such.

### 22.8 Debuggability and provenance

Optimized code should retain source mapping, inline call-site information, variable location information where recoverable, and identity across OSR/deoptimization. Debuggers should be able to report whether a frame is executing AOT or JIT code and map optimized values back to source-level variables when possible.

---

## 23. Standard library and developer ecosystem

The standard library should be broad but modular. Programs should not link an entire runtime merely because the language provides extensive facilities.

### 23.1 Core library

The core library should provide basic types, traits/interfaces, text and formatting, optional/result abstractions, spans, and foundational algorithms. Primitive language semantics should remain separate from library convenience APIs.

### 23.2 Collections and algorithms

Collections should include dynamic arrays, fixed-capacity arrays, linked lists, hash maps, ordered maps, sets, queues, deques, heaps, trees, and graph utilities. Generic algorithms should work with user-defined types through documented constraints.

### 23.3 Memory utilities

The standard library may provide arenas, pools, region allocators, aligned allocation, memory mapping, and custom allocator helpers. These are optional utilities. The basic `Malloc` and `Free` interface remains available and simple.

### 23.4 Input/output and networking

The library should provide buffered and unbuffered file I/O, streams, formatting, filesystem operations, sockets, networking primitives, and asynchronous I/O. Platform-specific capabilities should be clearly identified.

### 23.5 Math and scientific computing

The library should provide scalar math, complex numbers, vector/matrix operations, random-number facilities, numerical algorithms, and optional high-performance kernels. Floating-point guarantees and approximation behavior must be documented.

### 23.6 Build and package system

INFINITY needs a reproducible build system with modules, packages, dependency resolution, native library integration, target selection, build profiles, and generated-source dependencies. The package system should distinguish source dependencies, binary dependencies, compiler plugins, and build tools.

### 23.7 Tooling

The ecosystem should include:

- Formatter.
- Language server.
- Debugger integration.
- Profiler.
- Build system and package manager.
- Test runner.
- Documentation generator.
- Static analyzer and sanitizer integrations as optional tools.
- Compiler explorer or IR inspection tooling.
- Cross-compilation and target configuration support.

These tools improve usability without changing the underlying freedom of the language.

---

## 24. Diagnostics, testing, and language conformance expansion

A language with advanced generics, compile-time execution, multiple IRs, and JIT compilation needs a rigorous conformance strategy.

### 24.1 Diagnostics

Diagnostics should identify the primary source location, relevant declaration locations, inferred and expected types, overload candidates, generic constraint failures, and compile-time evaluation traces. Machine-readable diagnostics should use a stable schema.

### 24.2 Front-end and semantic conformance

The test suite should cover lexer and parser behavior, declaration resolution, type identity, conversions, overload selection, generic specialization, object layout, inheritance, pattern matching, and compile-time execution.

### 24.3 Runtime and memory tests

Tests should cover allocation success/failure, `Malloc`/`Realloc`/`Free` contracts, pointer arithmetic, integer-pointer conversions, array layout, alignment, external memory, volatile access, atomics, and target ABI conformance. Optional sanitizers may be used in testing, but they do not define mandatory language behavior.

### 24.4 Compile-time and macro tests

Tests should verify compile-time evaluation determinism under specified build inputs, reflection metadata, AST transformation correctness, diagnostic provenance, macro hygiene, extension API compatibility, and caching behavior.

### 24.5 Concurrency tests

Tests should cover memory ordering, atomic operations, thread creation and joining, task suspension/resumption, cancellation, exception propagation, synchronization, and scheduler-independent semantic requirements.

### 24.6 AOT/JIT equivalence tests

For all language features supported by the hybrid runtime, tests should compare observable results under AOT-only and hybrid execution. OSR and deoptimization tests must include loops with live values, calls, memory effects, exceptions, and synchronization boundaries.

### 24.7 Specification conformance suite

The project should maintain a machine-runnable conformance suite. Each normative rule should link to one or more tests. Compiler changes that alter normative behavior must update the specification and conformance tests together.

---

## 25. Revised development roadmap

The expanded feature set should be implemented in dependency order. The compiler should become useful well before all advanced features exist.

### Phase 0 — Ratify the language core

- Confirm declaration syntax, including no `var` or `let`.
- Confirm type-first declarations and `auto` inference.
- Define primitive types and numeric conversions.
- Define pointer notation and pointer conversion rules.
- Specify `Malloc`, `Realloc`, and `Free` contracts.
- Define expression precedence and evaluation order.
- Define function declarations and function types.
- Define module and linkage basics.
- Define the language/implementation/undefined behavior categories.

### Phase 1 — Front end and basic AOT

- Source manager, lexer, parser, AST, and diagnostics.
- Declarations, primitive types, functions, expressions, and control flow.
- Name and scope resolution.
- Initial semantic analysis.
- AOT path through all owner-designed IR stages.
- Native executable generation.

### Phase 2 — Systems foundation

- Raw pointers and pointer arithmetic.
- Arrays and aggregate layout.
- `Malloc`, `Realloc`, and `Free`.
- External C functions and C ABI.
- Structs, unions, enums, and explicit layout.
- Platform types and integer-pointer conversions.

### Phase 3 — Advanced type system

- Type inference and overload resolution.
- Generic functions and types.
- Constraints and associated types.
- Distinct types and conversions.
- Function values and closures.
- Operator overloading.

### Phase 4 — Object model and control flow

- Classes and methods.
- Interfaces and traits.
- Virtual dispatch.
- Inheritance and conflict resolution.
- Pattern matching and tagged unions.
- Exceptions and result-style error handling.
- Coroutines and generators.

### Phase 5 — Compile-time programming

- Constant evaluation.
- Compile-time functions and values.
- Compile-time reflection.
- Declarative macros and AST transformations.
- Declaration generation.
- Stable compiler extension API.

### Phase 6 — Concurrency and standard library

- Thread and synchronization APIs.
- Atomics and memory ordering.
- Tasks and asynchronous functions.
- Parallel algorithms and SIMD.
- Core collections, I/O, math, filesystem, and networking.

### Phase 7 — Advanced optimization and hybrid runtime

- Whole-program and link-time optimization.
- Profile-guided optimization.
- Hotness profiling and JIT code generation.
- OSR metadata and state transfer.
- Deoptimization reconstruction.
- AOT/JIT equivalence testing.

### Phase 8 — Ecosystem maturity

- Package manager and reproducible builds.
- Formatter, language server, debugger, profiler, and test runner.
- Cross-compilation and additional targets.
- Dynamic loading and extended reflection.
- Documentation and stable ABI policies.

### Phase 9 — Self-hosting

Once the language, standard library, build system, and compiler interfaces are mature, the compiler may be reimplemented in INFINITY. The bootstrap must be reproducible, and the compiler's output should be independently verifiable.

---

## 26. Revision 0.2 design summary

The intended character of INFINITY is now more concrete:

- C-family, type-first declarations without `var` or `let`.
- Mutable-by-default variables, with `const` for immutable declarations.
- Fixed-width numeric types and target-sized types such as `size` and `uintptr`.
- Postfix pointer syntax such as `u8*`, `i32*`, and `void*`.
- Direct pointer arithmetic and explicit integer-pointer conversions.
- Simple `Malloc`, `Realloc`, and `Free` allocation calls.
- Manual memory management without mandatory ownership, borrowing, lifetime, garbage-collection, or bounds-checking systems.
- Static typing by default, with inference and explicit dynamic facilities.
- Generics, constraints, specialization, reflection, and compile-time programming.
- Procedural, object-oriented, functional, generic, and declarative programming in one language.
- Optional exceptions, result-style errors, coroutines, threads, tasks, parallelism, atomics, and SIMD.
- First-class foreign-function and native-library interoperability.
- AOT-only and AOT-first JIT hybrid execution using the already locked multi-IR architecture, OSR, and deoptimization.
- A modular standard library and serious tooling ecosystem.

This is an ambitious design. Its power will come from making the features compose under one precise semantic model, not from maximizing the number of keywords or runtime mechanisms.

---

## Appendix A — Candidate syntax examples

These examples illustrate a possible direction. They are not normative until the grammar and semantics are approved.

### A.1 Procedural code

```infinity
i32 main() {
    i64 total = 0;

    for (i64 i = 0; i < 100; i += 1) {
        total += i;
    }

    print(total);
    return 0;
}
```

### A.2 Functional code

```infinity
auto Transform<T>(T values)
where T: Mappable {
    return values.map(value => value * value);
}
```

### A.3 Generic data structure

```infinity
struct Array<T> {
    T* data;
    size length;
}
```

### A.4 Object-oriented code

```infinity
class Entity {
public:
    u64 id;

    virtual void Identify() {
        print("Entity");
    }
}
```

### A.5 Explicit low-level memory use

```infinity
void WriteByte(u8* address, u8 value) {
    address[0] = value;
}
```

### A.6 Compile-time computation

```infinity
comptime i64 Square(i64 value) {
    return value * value;
}

const i64 ANSWER = Square(12);
```

---

## Appendix B — Glossary

| Term | Meaning in this document |
|---|---|
| AOT | Ahead-of-time compilation: native code is generated before program execution. |
| JIT | Just-in-time compilation: code is compiled during program execution. |
| OSR | On-Stack Replacement: transfer of an already-running activation into code compiled in a different form, here from AOT execution into JIT code. |
| Deoptimization | Transfer from optimized JIT code back to a semantically equivalent AOT execution point, reconstructing the necessary state. |
| IR | Intermediate representation used inside the compiler. |
| HIR | High-Level Intermediate Representation. |
| SSA | Static Single Assignment form. |
| CFG | Control-Flow Graph. |
| LIR | Low-Level Intermediate Representation. |
| Sea of Nodes | A dependency-oriented representation in which operations are connected through dependency relationships rather than only a simple linear instruction sequence. |
| Effect typing | Representation or classification of operations according to effects relevant to program behavior and optimization. |
| Nominal typing | Type identity is based on explicit declarations and declared relationships. |
| Structural typing | Compatibility is based on the structure or members of a type. |
| Monomorphization | Creation of specialized implementations for concrete generic arguments. |

---

**End of INFINITY Design Document 0.2 base text. Revision 0.3 architecture follows.**

---

# INFINITY Design Document 0.3 — Compiler, IR, ABI, and Backend Architecture (retained revision history)

**Revision:** 0.3  
**Status:** Proposed compiler architecture; IR structures and ABI contracts are designed here, while instruction-selection and register-allocation algorithms remain owner-selected.  
**Supersedes:** The provisional descriptions and ownership notes in revision 0.2 wherever this revision is more specific.

## 27. Revision 0.3 authority and architectural decisions

### 27.1 Scope of this revision

Revision 0.3 specifies the internal organization and contracts of the five established IR stages and the interfaces around native code generation. It also designs the internal calling convention, platform ABI adaptation, type layout service, stack-frame model, object-file model, exception/unwind integration, debug metadata, and AOT/JIT transition metadata.

The five-stage sequence remains unchanged:

1. Logical IR.
2. High-Level IR (HIR).
3. Effect-Typed Sea of Nodes.
4. SSA CFG Medium IR.
5. Low-Level IR (LIR).

The sequence is a sequence of representations, not a requirement that every optimization be implemented as one linear pass. A pass may operate on a single representation, create a temporary analysis form, or run again after a later transformation. Temporary analyses do not become additional canonical IR stages unless the project explicitly promotes them.

### 27.2 New ownership boundary

The original revision 0.1/0.2 plan reserved the internal IR designs for the project owner. That reservation is superseded by the owner's explicit delegation in revision 0.3.

| Component | Design responsibility | Algorithm responsibility |
|---|---|---|
| Logical IR | This document | Compiler implementation follows the specification |
| HIR | This document | Compiler implementation follows the specification |
| Effect-Typed Sea of Nodes | This document | Compiler implementation follows the specification |
| SSA CFG Medium IR | This document | Compiler implementation follows the specification |
| LIR data model and invariants | This document | Compiler implementation follows the specification |
| Target description and instruction metadata | This document | Target-specific data must be supplied by the backend |
| ABI and ABI lowering contracts | This document | ABI classification is specified by each ABI profile |
| Instruction-selection algorithm | Project owner | Deliberately not prescribed here |
| Register-allocation algorithm | Project owner | Deliberately not prescribed here |
| LIR scheduling policy | Project owner may choose | No mandatory scheduling algorithm is prescribed |
| Machine-code encoding and object emission interfaces | This document | Encoding tables/emitters are target implementation work |
| OSR/deoptimization contracts | This document | Runtime policy and heuristics remain implementation choices |

This is a deliberate separation. The instruction selector and allocator must receive complete, verified inputs and must return outputs satisfying documented constraints. Their internal algorithms are not part of the language specification and can be replaced without changing any IR contract.

### 27.3 Architectural rules

1. **One semantic source of truth.** The language semantics define observable behavior. Every IR is a representation of that behavior, not a competing source of semantics.
2. **Every stage is verifiable.** Each canonical IR has a verifier that checks structural invariants, typing, control flow, effects, and stage-specific legality.
3. **No implicit target assumptions.** Target details are obtained from an explicit target description and ABI profile, never guessed from the host machine running the compiler.
4. **No silent ABI drift.** An ABI profile has an identity and version. Objects and libraries record the relevant target, ABI, data-layout, and compiler-interface identities.
5. **No algorithm lock-in.** Instruction selection and register allocation consume stable input contracts. They do not define the public structure of the earlier IRs.
6. **Debug provenance survives lowering.** Every generated instruction can carry source and inline provenance or an explicit marker that no source-level location exists.
7. **AOT/JIT consistency.** AOT and JIT code use compatible target descriptions, ABI rules, and semantic contracts. A JIT transition does not change a function's externally observable calling convention.
8. **No mandatory managed-memory runtime.** IRs model allocations, frees, pointer operations, and object lifetimes explicitly. They do not assume a tracing collector, ownership checker, or borrow checker.
9. **Canonical versus temporary forms.** Canonical IRs are serializable and verifiable. Pass-local data structures may be arbitrary but must not leak into persistent IR semantics.

### 27.4 Complete compilation pipeline

The recommended pipeline is:

```text
Source files
    |
    v
Lexing, parsing, source AST
    |
    v
Name resolution, type checking, overload resolution,
constant evaluation, generic declaration analysis
    |
    v
LOGICAL IR
    |  - resolved source semantics
    |  - source-level types and declarations
    |  - generic definitions and reflection results
    v
HIR
    |  - structured control flow
    |  - explicit values and high-level operations
    |  - generic specialization and abstraction lowering
    v
EFFECT-TYPED SEA OF NODES
    |  - explicit data/effect/control dependencies
    |  - legal reordering and effect-aware optimization
    v
SSA CFG MEDIUM IR
    |  - explicit basic blocks and terminators
    |  - target-independent operations in SSA form
    v
Target-independent lowering and ABI lowering
    |  - data layout decisions
    |  - parameter/return classification
    |  - aggregate and intrinsic legalization
    v
Instruction selection [algorithm selected by project owner]
    |
    v
LIR: selected machine instructions, virtual registers
    |
    v
Register allocation [algorithm selected by project owner]
    |
    v
Allocated LIR: physical registers and spill locations
    |
    v
Frame lowering, prologue/epilogue insertion,
branch relaxation, final pseudo expansion
    |
    v
Machine encoding / assembly emission
    |
    v
Object writer and linker
    |
    v
Native executable or shared library
```

For hybrid execution, the runtime may later compile eligible regions from a verified SSA CFG or an equivalent retained HIR/medium-IR snapshot. JIT compilation reuses the same target description and ABI-lowering rules. JIT code may use a different optimization pipeline, but it must satisfy the same semantic and machine-level contracts.

### 27.5 Terminology and naming

To avoid an ambiguity in documentation and code, use these names:

- `LogicalIR` for the Logical IR. Do not abbreviate it as `LIR`.
- `HIR` for High-Level IR.
- `SoN` for Effect-Typed Sea of Nodes.
- `MIR` for SSA CFG Medium IR.
- `LIR` for Low-Level machine IR only.

The compiler's C++ namespaces should follow the same names, for example `infinity::ir::logical`, `infinity::ir::hir`, `infinity::ir::son`, `infinity::ir::mir`, and `infinity::ir::lir`.

### 27.6 Stage-transition contracts

Each transition has an explicit responsibility and an output verifier:

| Transition | Required work | Information that must survive |
|---|---|---|
| Front end → LogicalIR | Resolve names, types, overloads, conversions, compile-time values, and declarations | Source provenance, symbol identity, exact semantic types, generic origins |
| LogicalIR → HIR | Lower source constructs into typed operations and structured regions | High-level operation identity, function/generic identity, effects, exception/coroutine intent |
| HIR → SoN | Convert structured control into graph control and introduce typed effect-token dependencies | Data/control/effect relationships, exception paths, loop-carried state, deopt state |
| SoN → MIR | Materialize the explicit CFG and schedule graph operations into legal basic blocks | All dependency constraints, operation semantics, block-edge values, debug provenance |
| MIR → ABI-lowered MIR | Apply target data layout, calling-convention classification, aggregate coercion, and call/return lowering | Source signature, lowered ABI signature, parameter correspondence, call-site identity |
| ABI-lowered MIR → LIR | Legalize target operations and perform instruction selection | Control flow, register constraints, flags, call masks, relocations, memory/effect semantics |
| LIR pre-RA → LIR post-RA | Assign registers or create spill/reload forms using the owner's allocator | Instruction semantics, ABI constraints, callee-save obligations, debug location history |
| LIR post-RA → final machine function | Resolve frame indices, emit prologues/epilogues, expand final pseudos, relax branches | ABI stack/register invariants, unwind/debug/OSR metadata |

A transition may run multiple passes. It may not discard information until the receiving representation or a persistent metadata record has taken responsibility for that information.

The SoN-to-MIR conversion must produce an explicit control-flow graph and a legal order for operations within each block. It must respect all data, control, and effect dependencies. This document does not prescribe a graph scheduling algorithm. Similarly, the MIR-to-LIR transition must meet the instruction-selection interface in section 33.16 without constraining the owner's chosen algorithm.

## 28. Common IR infrastructure

### 28.1 Stable identities

IR objects should be referred to by typed IDs rather than raw pointers exposed across pass boundaries. The initial implementation should use compact integer handles backed by per-module or per-function arenas.

Recommended identity types:

| ID | Identifies |
|---|---|
| `ModuleId` | A loaded or compiled module |
| `SymbolId` | A declaration or externally visible symbol |
| `TypeId` | A canonical semantic type |
| `GenericParamId` | A generic type/value/effect parameter |
| `FunctionId` | A function definition or declaration |
| `BlockId` | A basic block or structured region block |
| `ValueId` | An SSA or graph value, scoped to one IR function |
| `NodeId` | A Sea-of-Nodes graph node |
| `EffectId` | A typed effect domain or effect token |
| `RegionId` | A nested HIR region |
| `InstructionId` | An LIR instruction |
| `RegisterId` | A virtual or physical register identity |
| `FrameIndex` | An abstract stack-frame object |
| `MetadataId` | A metadata record |
| `SourceSpanId` | A range in a source buffer |

An ID is valid only in its owning module/function/IR generation unless the API explicitly states otherwise. Deleting an object must invalidate its handle. Debug builds should detect stale handles. Cross-function values must be represented by explicit parameters, constants, symbols, or metadata, not by directly referencing another function's local `ValueId`.

### 28.2 Arena and ownership model

Each module owns its declaration/type tables. Each function owns its function-local IR arenas. Passes may allocate nodes in arenas and replace or erase nodes through the owning IR's mutation API. A pass must not retain raw node pointers after a mutation that can reallocate or replace the arena.

Recommended implementation properties:

- IDs remain stable for the lifetime of one IR generation.
- Arena storage may move; IDs must not depend on memory addresses.
- A pass that changes control flow increments a function CFG generation counter.
- A pass that changes types/layout-sensitive operations increments the relevant semantic generation counter.
- Analysis caches record the generation(s) on which they depend and are invalidated when those generations change.
- Persistent caches serialize IDs as local references and rebind them when loading; raw process addresses are never serialized.

This is an internal compiler storage choice. It does not add restrictions to INFINITY programs.

### 28.3 Common metadata

Every canonical IR should have access to a shared metadata model:

- Source span and macro-expansion provenance.
- Original declaration and symbol identity.
- Semantic type identity.
- Debug scope and inline-call chain.
- Optimization origin and transformation history where useful.
- Alias/effect metadata where applicable.
- Profile data, with a build/profile identity.
- Target-independent attributes such as `cold`, `hot`, `noinline`, `always_inline`, `noreturn`, and `convergent`, when their semantics are defined.
- ABI annotations such as calling convention, export status, and aggregate representation.

Metadata must be typed. A stringly typed attribute bag should not be the only representation of semantically significant facts. Unknown vendor metadata may be retained as opaque versioned records so that tools can preserve it without interpreting it.

### 28.4 Type table

Types should be interned in a canonical semantic type table. A canonical type record should distinguish at least:

- Primitive scalar types.
- Pointer types, including pointee type and address space.
- Array types, including element type and extent or dynamic extent marker.
- Vector types, including element type and lane count/scalability.
- Struct and union identities.
- Enumeration types and representation types.
- Function types, including parameter/result types, variadic status, and calling convention.
- Tuple types.
- Generic parameter and applied generic types.
- Distinct/new types.
- Qualified types, including `const` and other language qualifiers.
- Dynamic/erased types and runtime type metadata requirements.

Semantic type identity and target-specific storage layout are separate. A type is not assigned one universal byte size independent of target. Layout queries take a `TargetDataLayout` and an explicit representation mode.

### 28.5 Verification model

Every canonical IR must expose:

```text
verifyModule(module) -> VerificationResult
verifyFunction(function) -> VerificationResult
verifyPassTransition(input, output, pass_contract) -> VerificationResult
```

A verification failure is a compiler defect or invalid pass output, not a user program error. In release mode, verification may be disabled selectively for performance, but the same verifier must run in tests and debug/compiler-development builds.

A verifier must report the owning function, block/node/instruction ID, failed invariant, and relevant source provenance. It should not merely print "invalid IR".

### 28.6 Textual and binary forms

Each IR should have:

- A deterministic textual dump format for debugging and tests.
- A versioned binary serialization format for incremental compilation/JIT caching where useful.
- A reader that validates versions, IDs, references, and invariants.
- A printer that can display source names and stable numeric IDs together.

Textual syntax is initially a diagnostic format, not necessarily a user-facing language or permanent external interchange format. A stable interchange format should be versioned separately if third-party compiler tools are later supported.

## 29. Logical IR

### 29.1 Purpose

`LogicalIR` is the first canonical, semantically resolved representation. It records what the source program means after parsing, name resolution, type checking, overload selection, and compile-time evaluation, while retaining source-level abstractions that would be expensive or impossible to reconstruct after lowering.

It is not a raw syntax tree. It is also not a low-level execution graph. It is the semantic program model.

### 29.2 Design requirements

LogicalIR must:

1. Preserve module, declaration, type, function, generic, class, trait/interface, and attribute identity.
2. Resolve every identifier reference to a `SymbolId` or an explicitly unresolved diagnostic node.
3. Attach a semantic `TypeId` to every typed expression and declaration where a type exists.
4. Record overload resolution and selected conversions explicitly.
5. Preserve source evaluation order where the language specifies it.
6. Preserve high-level constructs until a later pass intentionally lowers them.
7. Retain generic definitions and compile-time values independently of any one specialization.
8. Preserve reflection and macro provenance.
9. Distinguish values, writable places, types, declarations, and compile-time entities.
10. Represent language-level exceptional, coroutine, and control-transfer behavior explicitly.

### 29.3 Module representation

A LogicalIR module contains:

- Module identity and module path.
- Target-independent compilation options.
- Imported module references and import visibility.
- Type declarations.
- Function declarations and definitions.
- Global/static/thread-local declarations.
- Constant declarations and evaluated constant values.
- Generic templates and constraints.
- Class, struct, union, enum, trait, and interface declarations.
- Compile-time evaluated declarations and generated declarations.
- Exported symbols and linkage attributes.
- Source files and macro expansion records.

Imports are represented as resolved module/symbol dependencies. The module must not rely on re-running textual name lookup after LogicalIR construction.

### 29.4 Expression model

LogicalIR expressions are typed semantic nodes. The expression node family should include:

- Literal and constant values.
- Local, parameter, global, and function references.
- Type values and metatype expressions.
- Unary and binary operations after overload resolution.
- Explicit and implicit conversion nodes.
- Address-of and dereference.
- Indexing and slicing.
- Member and base-class access.
- Direct, virtual, indirect, and intrinsic calls.
- Aggregate, tuple, array, and union construction.
- Field projection and extraction.
- Lambda/closure construction and capture descriptions.
- Conditional and match expressions.
- Await/yield and coroutine expressions.
- `sizeof`, `alignof`, type inspection, and compile-time reflection results.
- Allocation, reallocation, deallocation, and explicit memory intrinsics.
- Inline assembly declarations and constraint descriptions.
- Exception construction/throwing and result propagation.

Each expression carries:

- Its `TypeId` (or a designated non-value type marker).
- Its value category: value, writable place, read-only place, type value, or compile-time-only entity.
- Source provenance.
- The resolved operator/function/symbol identity where applicable.
- The explicit conversion sequence chosen by semantic analysis.

### 29.5 Place expressions and assignments

A place is an expression that identifies storage. LogicalIR must distinguish a place from the value loaded from it.

Examples of place-producing operations include a local variable, a global, a field, a dereference, and an indexed element. Assignment is represented as an explicit operation on a place, not disguised as an ordinary arithmetic expression.

This distinction is necessary to preserve evaluation order and avoid repeating side-effecting address calculations. For example, an expression equivalent to `GetPointer()[NextIndex()] = ComputeValue()` must record the required order of evaluating the destination address and stored value.

### 29.6 Explicit evaluation order

Where INFINITY specifies left-to-right evaluation, LogicalIR records that order. Where it specifies another order or leaves order unspecified, the semantic rules are recorded so later IR transformations know what may be reordered.

The front end should materialize sequencing nodes or temporary bindings when needed to preserve required order. The compiler must not infer that two expressions are interchangeable merely because their result types match.

### 29.7 Conversion records

Each conversion record states:

- Source and destination types.
- Conversion category: identity, qualification, numeric widening/narrowing, pointer, aggregate, function, user-defined, or ABI-specific.
- Whether it is checked, wrapping, saturating, truncating, reinterpretive, or otherwise specified.
- Whether it can fail or throw.
- Whether it changes representation.
- The selected user conversion function, if any.

Conversions must be explicit in LogicalIR even if the source syntax omits a cast. This is a semantic record, not a requirement that the programmer write more casts.

### 29.8 Function and declaration records

A function declaration record includes:

- Symbol and source identity.
- Source-level signature.
- Generic parameters and constraints.
- Receiver/member information, if any.
- Overload set identity.
- Calling-convention request and linkage mode.
- Visibility/export attributes.
- Exception and coroutine properties.
- Inline/hot/cold/optimization attributes.
- Body or external declaration marker.

A source-level method receiver remains represented as a receiver in LogicalIR. The later ABI layer may lower it to an explicit first parameter or another ABI-defined location.

### 29.9 Generic representation

LogicalIR retains generic declarations in unspecialized form. A generic application records:

- The generic declaration identity.
- Type arguments.
- Compile-time value arguments.
- Constraint-resolution results.
- Associated type substitutions.
- Specialization selection, if explicit specialization applies.

Generic instantiations are not silently collapsed into unrelated function declarations. The compiler maintains a specialization identity linking the instantiated function/type back to its source generic declaration and arguments.

### 29.10 LogicalIR invariants

- Every resolved identifier refers to a valid symbol.
- Every value expression has a valid semantic type.
- Every overload-resolved call identifies its selected callee or an explicit indirect-call form.
- Every implicit conversion is represented by a conversion node or conversion record.
- Every compile-time value is either evaluated or represented as an explicit unresolved compile-time operation with a diagnostic.
- No source-level construct is discarded before its semantics have been transferred to an explicit LogicalIR node or metadata record.
- LogicalIR does not contain target physical registers, stack offsets, or machine opcodes.

## 30. High-Level IR (HIR)

### 30.1 Purpose

HIR is a typed, region-based, structured-control-flow IR. It lowers source syntax and semantic declarations into explicit operations while retaining high-level constructs that remain useful for specialization, inlining, devirtualization, aggregate analysis, closure analysis, async lowering, and other transformations.

HIR is the first IR intended to be convenient for substantial optimization. It is not yet constrained to a target ISA or ABI.

### 30.2 Chosen representation

HIR uses:

- Typed operations with zero or more results.
- Explicit operand lists.
- Nested regions for structured control flow and region-based constructs.
- SSA values for computed values.
- Explicit block parameters for region entry and control-flow merges.
- Explicit references to functions, types, globals, and constants.
- Operation attributes with typed schemas.

A region contains one or more blocks. Each block has block parameters and an ordered sequence of operations. A region terminates through a terminator appropriate to its parent operation. Structured operations own their regions.

HIR is SSA-like, but does not require every loop and conditional to be flattened into a global CFG. This is its primary distinction from MIR.

### 30.3 Core HIR operation categories

| Category | Representative operations |
|---|---|
| Constants | integer, floating, string, null, aggregate, function constants |
| Arithmetic | add, subtract, multiply, divide, remainder, shifts, bitwise operations |
| Comparisons | integer, floating, pointer, aggregate/equality where defined |
| Conversions | numeric, pointer, bitcast, qualification, representation conversion |
| Aggregate | create, extract, insert, copy, select, field projection |
| Memory | load, store, address calculation, allocation, reallocation, free |
| Calls | direct, indirect, virtual, intrinsic, closure call |
| Control | if, loop, switch, match, break, continue, return, throw |
| Functions | function reference, closure creation, closure invocation |
| Object model | virtual lookup, interface/trait dispatch, base conversion, type test |
| Concurrency | task creation, await, yield, spawn, join, atomic operation |
| Exceptions | throw, invoke-like structured operation, catch region, cleanup region |
| Coroutine | create frame, suspend, resume, destroy-frame operation |
| Intrinsics | memcpy, memmove, memset, vector operations, target-independent bit operations |
| Debug/runtime | profile point, deopt checkpoint, OSR candidate, source marker |

The exact opcode inventory may grow. New operations must declare operand/result types, control behavior, side effects, exception behavior, and lowering requirements.

### 30.4 Structured control flow

HIR should provide region operations for common control constructs:

- `hir.if`: condition plus then/else regions, yielding zero or more results.
- `hir.loop`: initial values, loop condition/body/step regions, and loop-carried values.
- `hir.switch` / `hir.match`: selector plus case regions and result values.
- `hir.try`: protected region plus catch/cleanup regions.
- `hir.scope`: a region with explicitly represented scope-exit actions, if the language construct requires them.
- `hir.coroutine`: a region-based coroutine body before state-machine lowering.

An `if` operation with results has a result type for each yielded value. Every reachable branch must yield a compatible value for each result. A branch with no value cannot silently produce an arbitrary value.

A loop operation identifies its loop-carried values explicitly. This avoids reconstructing loop-carried state from incidental uses during later lowering.

### 30.5 HIR SSA rules

- Every operation result has exactly one definition.
- Every SSA use refers to a definition that dominates the use within its region, subject to the region's explicit capture rules.
- Values crossing a region boundary must be passed as region operands, captured through a declared region capture, or yielded as region results.
- Values from sibling regions cannot be referenced directly.
- Block parameters represent values entering a block or merge point.
- Mutable source variables may be represented as explicit memory slots or promoted to SSA values by optimization. This is a compiler representation choice and does not alter source mutability.

### 30.6 High-level operations retained in HIR

The following should normally remain recognizable until the relevant lowering pass:

- Generic operations before the selected specialization policy runs.
- Virtual/interface calls before devirtualization decisions are made.
- Aggregate construction and projection before scalarization.
- Closure construction before capture layout is finalized.
- Async/coroutine constructs before frame/state-machine lowering.
- High-level vector operations before target legalization.
- Exception regions before target unwind lowering.
- Explicit allocation/free operations before allocator/runtime lowering.

The compiler may lower any of these earlier when a pass has a reason to do so, but it must preserve enough metadata to support diagnostics, debug info, and deoptimization.

### 30.7 HIR effect summaries

Each HIR operation has an effect summary. The summary is descriptive and used to construct SoN dependencies; it is not yet the explicit effect-token graph.

Effect classes include:

- Pure computation.
- Read from memory.
- Write to memory.
- Allocation or deallocation.
- I/O or external interaction.
- Volatile access.
- Atomic access.
- Synchronization.
- May throw or unwind.
- May suspend or resume.
- May spawn or join work.
- Convergent or otherwise non-duplicable behavior.

An operation may declare more than one effect. Unknown external calls conservatively carry an unknown external/memory effect unless attributes or an imported function summary narrow the set.

### 30.8 HIR calls

A HIR call contains a resolved call kind and semantic signature. It records:

- Callee operand or `FunctionId`.
- Argument values and semantic parameter types.
- Generic substitution/specialization identity.
- Receiver information, if any.
- Result types.
- Calling-convention request, not yet final machine assignments.
- Exception behavior.
- Effect summary.
- Tail-call intent, if requested or inferred.

HIR calls do not yet contain physical argument registers, stack offsets, or hidden ABI parameters. Those are introduced by ABI lowering after MIR.

### 30.9 HIR layout independence

HIR retains semantic aggregate field identity. It may query target-independent layout properties only when the language operation explicitly requires them, such as `sizeof` or `alignof` after the compilation target is known. It must not bake a target's parameter-passing rules into generic source-level function bodies.

### 30.10 HIR invariants

- All operation operands/results have valid types.
- All regions have valid entry and termination structure.
- Region captures and yields are explicit and type-correct.
- SSA definitions dominate their uses under the HIR region rules.
- High-level calls have resolved call kinds and valid signatures.
- Effect summaries are present and valid for operations that are not pure.
- Target machine registers, concrete stack offsets, and encoded opcodes are absent.

## 31. Effect-Typed Sea of Nodes (SoN)

### 31.1 Purpose

SoN is the compiler's dependency-oriented representation for effect-aware optimization and instruction-independent scheduling. It exposes the data, control, memory, and external-effect dependencies that must be respected while allowing independent operations to move relative to one another.

The SoN is a graph, not a linear instruction stream. The order in which nodes happen to be allocated or printed has no semantic meaning.

### 31.2 Graph model

A function SoN graph contains:

- Operation nodes.
- Data-value edges.
- Control-dependency edges.
- Typed effect-token edges.
- Projection edges for branching, calls, and exceptional outcomes.
- Graph-level entry and exit nodes.
- Loop-carried value/effect merge nodes.
- Optional checkpoints used by profiling, debugging, OSR, and deoptimization.

Each node has an opcode, input ports, output ports, semantic type information, effect signature, and source provenance.

### 31.3 Data edges

A data edge carries a typed value produced by one node and consumed by another. Data edges are immutable dependencies: a consumer cannot execute before its required input value is available.

A node may produce multiple values. A multi-result call, for example, may produce an ordinary result, an exception/control projection, and effect tokens. Each output has a distinct output identity and type/category.

### 31.4 Control dependencies

Control dependencies state when an operation is permitted to execute. Branches produce control projections for their successors. A node guarded by a branch depends on the corresponding projection.

Control dependencies preserve conditional execution. An operation that may trap, throw, access volatile memory, or call an external function cannot be speculated across a control boundary unless the compiler proves that the transformation is semantically valid.

The SoN representation must distinguish:

- Control reachability.
- Data availability.
- Effect ordering.

These are different dependency kinds and must not be merged into an untyped generic edge.

### 31.5 Effect-token model

Effects are represented by typed tokens. A token is a dependency marker describing the state/order of one effect domain, not a normal source-language value.

Recommended effect domains:

| Domain | Covers |
|---|---|
| `Mem(domain)` | Reads/writes to a memory alias domain or conservative memory region |
| `MemUnknown` | Memory operations whose alias domain cannot be narrowed; conflicts with all memory domains |
| `Allocation` | Allocator state, allocation/free/reallocation ordering where observable |
| `IO` | Input/output and externally visible stream operations |
| `Volatile` | Volatile reads/writes and target-defined externally observable accesses |
| `Atomic(scope)` | Atomic operations with a defined memory order and synchronization scope |
| `Sync` | Mutexes, condition variables, barriers, fences, and synchronization operations |
| `External` | Calls or operations with externally observable effects not otherwise classified |
| `Exception` | Throwing, unwinding, and exception-state dependencies |
| `Coroutine` | Suspend/resume and coroutine-frame state transitions |
| `Task` | Task scheduling, spawn/join, and task-runtime interactions |
| `FPEnv` | Floating-point environment changes when the language/target exposes them |
| `World` | Conservative barrier for an operation that may affect or observe any externally visible state |

A compiler may add more domains. Domains must have declared conflict rules. A `World` token conflicts with all effect domains. `MemUnknown` conflicts with all memory domains but does not automatically imply an I/O or synchronization effect unless the operation summary also includes those effects.

### 31.6 Token flow

A read depends on the current memory-state token for its domain but does not advance that state token. Multiple reads of the same memory version may therefore execute independently when their other dependencies permit it. A write consumes the current token and produces a new token representing the state after the write. A later conflicting read/write depends on that new token. This orders writes against later conflicting accesses without needlessly serializing independent reads.

Operations in disjoint domains can be reordered when their data and control dependencies also permit it. If the compiler cannot prove disjointness, the operation uses a conservative domain.

Effect-token merges are explicit. At control-flow joins, the graph has effect-merge nodes for tokens from incoming paths. Loops use loop-carried effect-phi nodes, just as loop-carried data values require explicit merge nodes.

The exact in-memory node class names are an implementation detail; the semantics and verifier rules above are normative for SoN.

### 31.7 Memory operations

A memory node records:

- Base/address input.
- Optional index/offset input.
- Access size.
- Access alignment.
- Address space.
- Read/write/read-write category.
- Volatile status.
- Atomic status, order, and synchronization scope when applicable.
- Alias/memory domain.
- Optional source field/type metadata.
- Whether the operation may fault/trap under the language's target semantics.

Pointer arithmetic is a value computation. A load/store is a memory effect. The graph must not conflate calculating an address with reading or writing the addressed memory.

### 31.8 Calls

A call node records:

- Callee identity/value.
- Argument data edges.
- Return data outputs.
- Effect domains read/written.
- Whether it can throw/unwind.
- Whether it can suspend, spawn, or otherwise transfer control.
- Whether it is pure, read-only, or has a known effect summary.
- Whether it is convergent or must not be duplicated.

A call with unknown effects consumes and produces a conservative `World` dependency. A known call uses its declared or proven effect summary. Interprocedural summaries can narrow effects but must be invalidated when the callee body or imported summary changes.

### 31.9 Atomic and synchronization semantics

Atomic nodes carry the source-level memory order and synchronization scope explicitly. The SoN effect model may add dependencies required by the chosen memory model, but it must not replace the formal memory-model rules with an informal global ordering.

A relaxed atomic operation still has an atomic memory effect. Acquire, release, acquire-release, and sequentially consistent operations introduce the ordering required by the INFINITY memory model. Fences are separate operations with their own scope/order semantics.


The initial memory-order vocabulary should be `relaxed`, `acquire`, `release`, `acq_rel`, and `seq_cst`. `consume` should not be included in the initial language contract unless a complete, testable dependency-ordering model is intentionally designed. Synchronization scope should be explicit where the target supports more than one scope, with `system` as the ordinary cross-thread default and narrower scopes reserved for platforms that define them.

The memory model must specify which release operations synchronize with which acquire operations, the rules for release sequences, the total-order requirements of sequential consistency, and the semantics of fences. SoN must encode enough dependency information to preserve those rules. Target lowering may strengthen an operation when required by a target, but may not weaken the source ordering.

### 31.10 Exceptions and abnormal control

A potentially throwing operation has distinct normal and exceptional control projections. The exceptional projection carries the effect-token state that exists at the throw point. The graph must preserve the ordering of side effects that occur before an exception is raised.

A compiler cannot move an observable operation from after a potentially throwing operation to before it unless doing so preserves the observable result for both normal and exceptional execution.

### 31.11 Floating-point semantics

Floating-point operations carry the active semantic mode required by the source language and compilation options, including whether the operation may be reassociated, contracted, or evaluated under a modified floating-point environment.

Strict operations must not be reassociated merely because a real-number identity suggests that doing so would be valid. Relaxed floating-point modes must be explicit in the operation or function/module metadata.

### 31.12 Deoptimization and OSR checkpoints

A checkpoint node records a reconstructible logical execution state:

- Source function and source location.
- Logical resume position.
- Values needed to reconstruct locals and expression state.
- Virtual aggregate/object descriptions where materialization is deferred.
- Exception/unwind state.
- Coroutine/task state where relevant.
- AOT fallback continuation identity.

A checkpoint is not automatically a runtime safepoint. The backend/runtime contract specifies which checkpoint forms are materialized and which can be used for OSR or deoptimization.

### 31.13 SoN optimization legality

A SoN transformation must preserve:

- All data dependencies.
- All control dependencies that constrain execution.
- All conflicting effect-token dependencies.
- Exception and trap behavior.
- Atomic and synchronization semantics.
- Floating-point semantics.
- Externally observable call and I/O ordering.
- Required checkpoint/deoptimization state.

A transformation may remove an effect token only when the corresponding effect is proven unobservable under the language semantics and current compilation contract.

### 31.14 SoN invariants

- Every data edge references a valid output of a producer node.
- Every effect edge connects compatible effect domains.
- Every effectful node declares all of its effects or a conservative unknown effect.
- Every control projection has a valid producer and successor relation.
- Merge nodes have compatible incoming values/effects.
- Cycles occur only through recognized loop-carried merge structures.
- No node is reachable only through a malformed control path.
- Node identity and source provenance remain valid after graph rewrites.

## 32. SSA CFG Medium IR (MIR)

### 32.1 Purpose

MIR is the target-independent, explicit-control-flow representation between SoN and machine-specific LIR. It is designed for conventional compiler analyses and transformations: dominance, loop analysis, constant propagation, dead-code elimination, global value numbering, scalar replacement, vectorization, and target-independent legalization.

MIR is the first stage in which every function's control flow is a conventional explicit CFG.

### 32.2 Chosen SSA form

MIR uses block-parameter SSA rather than separate phi instructions as its canonical representation.

Each basic block has an ordered list of block parameters. Each predecessor edge supplies one argument for each block parameter. A block parameter therefore represents the value that a traditional phi node would represent.

This form has the following advantages:

- Control-flow merge inputs are attached directly to predecessor edges.
- Critical-edge splitting is explicit when a transformation needs edge-local work.
- Textual dumps show which value arrives from each predecessor.
- The representation naturally maps to HIR region block arguments.

A printer may display block parameters using phi-like notation, but the canonical MIR data model remains block arguments.

### 32.3 Function structure

A MIR function contains:

- Function identity and semantic signature.
- ABI-neutral parameter/result descriptors.
- Basic blocks.
- SSA values.
- Constant and symbol references.
- Function attributes and effect summary.
- Debug/source metadata.
- Optional OSR/deoptimization metadata.

The entry block receives function parameter values as its initial block arguments or explicit parameter definitions. The entry block has no ordinary predecessor. Every other reachable block has one or more predecessors.

### 32.4 Basic blocks

A basic block contains:

1. A unique `BlockId`.
2. Zero or more typed block parameters.
3. A sequence of non-terminator MIR instructions.
4. Exactly one terminator.
5. Predecessor/successor information maintained or recomputed by the CFG API.

A block must not contain instructions after its terminator. Every successor edge must supply exactly the number and types of block arguments required by the destination block.

### 32.5 Terminators

The initial terminator set should include:

- `br` — unconditional branch.
- `condbr` — conditional branch.
- `switch` — multi-way integer/enum dispatch.
- `indirectbr` — indirect control transfer where supported by language semantics/target contract.
- `return` — function return.
- `invoke` — call with explicit normal and exceptional successors.
- `throw` — exceptional transfer when not represented as `invoke`.
- `resume` — continue exception propagation.
- `unreachable` — no defined continuation.
- `suspend` — coroutine/task suspension, before or during coroutine-specific lowering.

Target-specific branch encodings do not appear as MIR terminators. MIR describes control flow, not the final machine branch instruction.

### 32.6 Instruction representation

A MIR instruction has:

- Opcode.
- Result value IDs (zero, one, or multiple).
- Operand value IDs and typed immediate attributes.
- Semantic result/operand types.
- Memory/effect attributes where relevant.
- Source/debug metadata.
- Optional optimization metadata.

Instructions are target-independent unless explicitly represented as a target-independent intrinsic with a documented fallback and legalization path.

### 32.7 Core MIR operations

The core MIR instruction vocabulary should include:

**Scalar arithmetic:** integer add/subtract/multiply/divide/remainder; floating add/subtract/multiply/divide/remainder; shifts; rotations; bitwise operations; integer extensions/truncations; floating conversions; integer/floating conversions; comparisons; select.

**Overflow semantics:** arithmetic opcodes must identify their exact semantics. At minimum distinguish wrapping arithmetic, checked arithmetic, saturating arithmetic, and operations whose no-overflow condition is an optimizer-visible precondition. A generic `add` must not ambiguously mean both wrapping and undefined-on-overflow arithmetic.

**Memory/address:** alloca/stack allocation, address calculation, pointer offset, pointer difference where defined, pointer/integer conversion, load, store, memcpy, memmove, memset, atomic load/store/RMW/cmpxchg, fence, and explicit allocation/free calls or intrinsics.

**Aggregates:** aggregate construct, extract, insert, vector construct/extract/insert, shuffle, splat, and typed copy operations. These are progressively scalarized or legalized before LIR.

**Calls:** direct, indirect, tail, intrinsic, and ABI-neutral call operations. MIR calls carry semantic arguments and a calling-convention identity, but do not yet encode final registers or stack positions.

**Control/data utilities:** block arguments, compare/select, bitcast, freeze/defined-value operations if the language semantics require them, assumptions, and unreachable.

**Concurrency:** atomic operations, fences, target-independent vector operations, coroutine/task state operations where not yet lowered to calls.

**Target-independent intrinsics:** population count, count-leading/trailing-zeros, bit reverse, byte swap, vector operations, overflow tests, and other operations with a well-defined fallback or legalization expansion.

**Inline assembly:** an explicit MIR inline-assembly operation with constraints, clobbers, side-effect marker, volatility, and control-flow behavior. It is not an untyped text blob.

### 32.8 Memory instruction attributes

Every load/store-like instruction records:

- Access type and byte size.
- Alignment requirement.
- Address space.
- Volatile bit.
- Atomic order/scope if atomic.
- Alias scope/TBAA-like metadata if available.
- Invariant or dereferenceable facts only when justified by language rules or explicit programmer promises.
- Whether the operation can trap/fault according to the language/target contract.

The `align` field is a statement of the access's alignment requirement/known alignment, not a license to miscompile a program. Programmer-supplied assumptions may be represented separately from compiler-proven facts.

### 32.9 Pointer operations

MIR separates:

- `ptr.offset(base, element_offset, element_size)` or an equivalent explicit byte-offset operation.
- `ptr.to_int` and `int.to_ptr` conversions.
- Address calculation.
- Memory dereference through load/store.

The element-size scaling from source pointer arithmetic must be resolved before MIR. This prevents target-independent optimization from confusing source element indexing with raw byte arithmetic.

Pointer address spaces are explicit. The default address space is target-defined by `TargetDataLayout`; non-default spaces are retained where the target or language supports them.

### 32.10 Call representation before ABI lowering

A MIR call is ABI-neutral. It records the source-level callee signature and semantic argument/result values, plus:

- Requested calling convention.
- Variadic form.
- Tail-call eligibility/request.
- Parameter attributes that affect semantics.
- Return attributes.
- Possible exception behavior.
- Memory/effect summary.

It does not yet contain target physical-register names, target stack offsets, shadow space, or a hidden structure-return parameter. Those are introduced in the ABI-lowering phase.

### 32.11 Exception representation

A potentially throwing call uses `invoke` with normal and exceptional successors. The exceptional successor receives the exception state through explicit block arguments or a designated exception-state operand. Non-throwing calls use ordinary call instructions.

Landing pads/catch dispatch are target-independent MIR constructs. They are lowered to the target's exception and unwind ABI later.

### 32.12 Intrinsic legalization

MIR supports target-independent intrinsics. Before instruction selection, every intrinsic must be:

- Directly supported by the target description;
- Expanded into ordinary MIR operations;
- Replaced by a runtime/library call; or
- Rejected with a clear unsupported-target diagnostic if no valid implementation exists.

Instruction selection must not silently invent semantics for an unsupported intrinsic.

### 32.13 MIR analysis interfaces

The MIR framework should provide reusable analysis interfaces for:

- Dominator tree and dominance frontier.
- Post-dominator tree where valid.
- Loop forest/natural-loop information.
- Use-def and def-use chains.
- Liveness.
- Alias/memory dependence information.
- Scalar evolution/induction information where implemented.
- Call graph and interprocedural effect summaries.
- Profile counts and branch probabilities.
- Value ranges and known bits where implemented.

These are analysis interfaces, not a requirement to use one algorithm for any optimization.

### 32.14 MIR invariants

- Every SSA value has exactly one definition.
- Every use is dominated by its definition, including edge-use rules.
- Every block terminates exactly once.
- Every branch target exists and receives correctly typed block arguments.
- The CFG predecessor/successor relation is consistent.
- Every instruction has valid operand/result types.
- Every memory instruction has valid size/alignment/address-space information.
- Every call has a valid function signature and call-site convention identity.
- No instruction-selection-specific physical register is present.
- All source-defined arithmetic, pointer, exception, atomic, and floating-point semantics remain explicit.

### 32.15 End-to-end IR example

The following small function demonstrates the intended distinction between the five IRs. The example is schematic; it defines representation shape, not an instruction-selection policy.

Source program:

```infinity
i32 SelectValue(i32 value, bool double_it) {
    if (double_it) {
        return value * 2;
    }
    return value + 1;
}
```

**LogicalIR view:** retain a resolved function declaration and a typed conditional statement. The condition resolves to the parameter symbol `double_it`; the two arithmetic expressions resolve to typed integer multiplication and addition operations; each return is a return-control node. The source branch structure and exact source spans remain available.

```text
Function SelectValue : (i32, bool) -> i32
  Parameter value      : i32
  Parameter double_it  : bool
  If condition = Read(Parameter(double_it))
    Then:
      Return Multiply(i32, Read(Parameter(value)), Constant(i32, 2))
    Else:
      Return Add(i32, Read(Parameter(value)), Constant(i32, 1))
```

**HIR view:** convert the branch into one structured region operation yielding one `i32` result. The two branches remain nested regions rather than immediately becoming global basic blocks.

```text
func @SelectValue(%value: i32, %double_it: bool) -> i32 {
  %result = hir.if %double_it -> i32 {
    %twice = i32.mul.wrap %value, 2
    hir.yield %twice
  } else {
    %next = i32.add.wrap %value, 1
    hir.yield %next
  }
  hir.return %result
}
```

**SoN view:** represent the branch condition as a control-producing node. The multiplication is control-dependent on the true projection; the addition is control-dependent on the false projection. The two values meet at a value-merge node, and the function return consumes that merged value.

```text
EntryControl
   |
Branch(%double_it)
   | true                         | false
   v                              v
Mul(%value, 2)                  Add(%value, 1)
   |                              |
   +---------- ValueMerge --------+
                    |
                 Return
```

There are no memory effects in this example. If either branch performed a load, store, volatile access, call, or other effect, the corresponding effect-token dependencies would also be present.

**MIR view:** flatten structured control into an explicit CFG. Block parameters carry the merged value; there is no separate canonical phi instruction.

```text
func @SelectValue(i32 %value, bool %double_it) -> i32 {
entry:
    condbr %double_it, then, else

then:
    %twice = i32.mul.wrap %value, 2
    br merge(%twice)

else:
    %next = i32.add.wrap %value, 1
    br merge(%next)

merge(%selected: i32):
    return %selected
}
```

**LIR view:** after ABI lowering and the project owner's instruction-selection algorithm, the CFG is represented using target machine opcodes, machine blocks, virtual registers, and target operand constraints. The selected opcode names below are placeholders, not a prescribed instruction sequence.

```text
machine-function SelectValue
  entry:
    BRCOND %double_it, then, else

  then:
    %v2:gpr32 = <selected-i32-multiply> %value, immediate(2)
    BR merge

  else:
    %v3:gpr32 = <selected-i32-add> %value, immediate(1)
    BR merge

  merge:
    %result:gpr32 = <selected-edge-value-merge> %v2, %v3
    RET %result
```

The selected machine representation may use a conditional move, edge copies, or another valid target form. That choice belongs to instruction selection and later machine lowering. The LIR contract only requires a valid selected machine function with explicit machine operands and constraints.

## 33. Low-Level IR (LIR)

### 33.1 Purpose and placement

LIR is a target-specific machine-operation representation produced after target lowering, ABI lowering, and instruction selection. It is the input to register allocation and later machine-function finalization.

LIR is intentionally closer to the target ISA than MIR. It contains selected target opcodes, target register classes, fixed-register requirements, machine addressing modes, call-clobber information, and frame-object references. It does not yet require virtual registers to have physical assignments.

### 33.2 Two verifier states

LIR has two major states using the same underlying machine-function model:

1. **Selected / pre-register-allocation LIR:** machine instructions use virtual registers and explicit physical-register constraints.
2. **Allocated / post-register-allocation LIR:** virtual registers have been assigned physical registers or rewritten into spill/reload sequences; remaining frame indices are resolved during frame lowering.

The stage verifier takes the expected state and rejects invalid mixtures. For example, post-RA LIR must not contain an unassigned virtual register.

### 33.3 Machine function structure

A LIR machine function contains:

- Target triple and target-feature identity.
- ABI profile and final lowered function signature.
- Machine basic blocks.
- Machine instructions.
- Virtual-register table (pre-RA) and/or physical-register operands.
- Register classes and register constraints.
- Frame objects and abstract frame indices.
- Constant-pool entries.
- Global and external symbol references.
- Call-site and call-clobber metadata.
- Callee-saved register information.
- Debug locations and variable-location metadata.
- Exception/unwind labels and call-site records.
- OSR/deoptimization/stack-map records where needed.

### 33.4 Machine basic blocks

A machine basic block has a unique block ID, instruction sequence, successor/predecessor edges, and control-flow frequency metadata. Its final machine terminator is explicit. Fallthrough is represented explicitly or derived only under a documented layout rule.

Instructions may be placed in bundles when the target ISA or a selected lowering requires adjacent instructions to be treated as one indivisible unit. Bundles must declare their constraints; they are not merely a printer grouping.

### 33.5 Operand model

The machine operand model should support at least:

- Virtual register.
- Physical register.
- Integer immediate.
- Floating-point immediate or constant-pool reference.
- Basic-block reference.
- Global/external symbol reference.
- Constant-pool reference.
- Stack-frame index.
- Register mask (call clobbers/preserved sets).
- Machine memory operand.
- Relocation-bearing address operand.
- Metadata/debug operand.

Each operand has a machine-level type/width and, where appropriate, a register class or constraint.

### 33.6 Virtual registers

A virtual register is a machine value whose final physical register has not yet been assigned. Each virtual register records:

- Register class.
- Bit width or target register type.
- Optional subregister view.
- Value-kind constraints where applicable (integer, floating, vector, predicate, flags, condition code, address, target-special).
- Optional fixed physical-register requirement.
- Optional tied-operand relation.
- Optional early-clobber/late-use constraints.
- Debug/source identity.

Virtual registers are machine values, not source-level variables. One source variable may correspond to multiple virtual registers, and one virtual register may represent a temporary with no source name.

### 33.7 Physical register model

The target description defines physical registers and their relationships:

- Register names and encoding IDs.
- Register banks/classes.
- Width and subregisters.
- Aliasing register units (for overlapping views).
- Reserved registers.
- Caller-saved and callee-saved classes per calling convention.
- Argument and return register sets per ABI profile.
- Special-purpose registers, such as stack pointer, frame pointer, link register, flags, and platform registers.

The LIR contract uses this model. It does not specify how a register allocator reasons about it internally.

### 33.8 Instruction descriptors

Every target opcode has a descriptor including:

- Opcode identity and mnemonic.
- Number and kinds of explicit operands.
- Implicit uses and definitions.
- Register-class requirements.
- Tied operand constraints.
- Early-clobber and read/write operand behavior.
- Condition-code/flags behavior.
- Memory read/write/volatile/atomic properties.
- Call/return/branch/terminator properties.
- Side-effect and scheduling constraints.
- Encoding format and operand encoding metadata.
- Relocation forms it may require.
- Expansion/lowering status if it is a pseudo-instruction.

The descriptor is declarative target data. It is not an instruction-selection algorithm.

### 33.9 Calls in LIR

After ABI lowering, a call is represented with:

- Concrete argument copies or assignments to ABI locations.
- Required stack argument area and alignment.
- A call instruction or target call sequence.
- A call-clobber register mask.
- Return-value physical-register definitions or result copies.
- Tail-call eligibility and required conditions.
- Exception/unwind call-site metadata.
- Relocation/symbol information for direct or indirect calls.

The callee-saved/caller-saved contract is attached to the active calling convention, not guessed from the target's default ABI.

### 33.10 Machine memory operands

A memory operand may contain:

- Base register.
- Index register.
- Scale.
- Displacement.
- Address space or segment where applicable.
- Symbol/global reference.
- Relocation kind.
- Access size/alignment.
- Volatile/atomic flags.
- Alias/debug metadata.

Targets that do not support a particular addressing form require lowering into supported instructions before final emission.

### 33.11 Frame objects

A `FrameIndex` represents a logical stack-frame object before its final offset is known. Frame objects include:

- Local stack storage.
- Spill storage.
- Callee-saved register save slots.
- Outgoing argument area, when not reserved as one fixed region.
- Incoming argument homes, where required.
- Varargs register-save areas, when required by the ABI.
- Structure-return temporaries.
- Coroutine/OSR transition temporaries.
- Exception/unwind temporaries.
- Dynamic stack allocation descriptors.

Each frame object has size, alignment, category, and any ABI constraints. The register allocator may create spill objects through the frame-object API but does not select their final frame offsets.

### 33.12 Pseudo-instructions

LIR may contain target-specific or generic machine pseudos before finalization, such as:

- Prologue/epilogue markers.
- Call-frame setup/destroy markers.
- Stack probe markers.
- Constant materialization pseudo-ops.
- TLS access pseudo-ops.
- Atomic expansion placeholders.
- Large-address materialization.
- Branch relaxation placeholders.
- Patchpoint/OSR/deopt markers.

Every pseudo must have a defined expansion stage and must be eliminated or explicitly retained in an object-format-supported form before final encoding.

### 33.13 Inline assembly in LIR

Inline assembly is represented as a machine operation with:

- Assembly template or structured target-specific assembly payload.
- Input/output operand constraints.
- Clobbered registers and flags.
- Memory clobber/effect information.
- Volatile/side-effect status.
- Control-flow behavior, including fallthrough or branch exits.
- Source location.

The register allocator must respect declared constraints and clobbers. An opaque assembly string without complete constraints is treated as a conservative barrier and is accepted only under an explicitly documented form.

### 33.14 LIR invariants before register allocation

- Every opcode exists in the target description.
- Every explicit and implicit operand satisfies its descriptor.
- Every virtual register has a valid register class.
- Fixed-register and tied-operand constraints are well-formed.
- Calls have complete ABI argument/result and clobber information.
- Every stack reference uses a valid frame index or a legal target stack-pointer/frame-pointer operand.
- Every machine block has valid successors and termination.
- Every remaining pseudo has a documented later expansion.
- No unsupported generic MIR operation remains.

### 33.15 Register-allocation interface — algorithm deliberately open

The allocator receives a verified pre-RA `MachineFunction` and the target register model. It returns an allocated/re-written machine function and an allocation report.

Required inputs:

- Virtual registers and register classes.
- Physical-register definitions and register-unit aliasing.
- Fixed-register, tied-operand, early-clobber, and subregister constraints.
- Instruction use/def information, including implicit uses/defs.
- Call-clobber masks and callee-saved sets.
- CFG and liveness-relevant instruction ordering.
- Spill/reload insertion interface and frame-object API.
- Debug-value correspondence metadata.

Required outputs:

- Every virtual register is assigned a legal physical register or rewritten through legal spill/reload locations.
- All fixed-register and operand-tie constraints are satisfied.
- No value is assumed to survive a call in a caller-clobbered register unless it is preserved or reloaded.
- Callee-saved registers modified by the function are recorded for save/restore.
- Spill slots have valid size and alignment.
- Instructions remain valid under register aliasing/subregister rules.
- Debug locations are updated where a value moves or spills.
- The post-RA verifier passes.

The allocator may use any algorithm the project owner chooses. This document does not choose graph coloring, linear scan, optimistic coloring, PBQP, greedy allocation, regional allocation, or any other method. It also does not mandate a particular live-range representation or interference structure.

### 33.16 Instruction-selection interface — algorithm deliberately open

The instruction selector receives verified target-independent MIR after target-specific legalization and ABI lowering, plus the `TargetMachine` description. It emits verified pre-RA LIR.

Required input information:

- Target triple, CPU, and enabled features.
- Target data layout.
- Legal scalar/vector widths and operations.
- Target instruction descriptors.
- Register classes and fixed-register requirements.
- ABI-lowered call sequences.
- Intrinsic lowering decisions.
- Relocation and code-model information.
- Function-level optimization and floating-point modes.

Required output properties:

- All MIR operations are implemented by selected instructions, documented pseudos, or a diagnosed unsupported-target condition.
- All selected instruction operands satisfy target constraints.
- All machine flags, implicit operands, and call masks are represented.
- Control-flow and exception behavior match MIR.
- Memory access width, alignment, volatility, atomics, and ordering are preserved.
- Source/debug provenance is retained.
- No register allocation assumptions are embedded in the selected code other than explicit machine constraints.

The instruction-selection algorithm is the project owner's choice. This document does not select tree matching, DAG covering, pattern rewriting, table-driven selection, global selection, local selection, or any other algorithm.

## 34. Target description and machine model

### 34.1 Purpose

The target description is the declarative contract between target-independent compiler stages and target-specific lowering, instruction selection, register allocation, assembly, and object emission.

A target is not identified only by an architecture name. It is identified by a complete target configuration.

### 34.2 Target identity

A target configuration includes:

- Architecture and subarchitecture.
- Vendor/OS/environment triple.
- Object-file format.
- ABI profile and ABI version.
- Data layout and endianness.
- CPU baseline.
- Enabled/disabled ISA features.
- Relocation model and code model.
- Stack alignment and frame conventions.
- Exception/unwind format.
- Debug-information format.
- TLS model support.
- Atomic and memory-model capabilities.
- Vector/SIMD capabilities.

The compiler must not use the compiler host's features as the compilation target unless host-target mode is explicitly selected.

### 34.3 Data layout

`TargetDataLayout` provides target-specific layout facts:

- Endianness.
- Pointer size/alignment per address space.
- Integer alignment table.
- Floating-point alignment table.
- Vector alignment table.
- Aggregate minimum/default alignment.
- Stack alignment.
- ABI-required aggregate alignment rules.
- Native integer widths.
- Type size and alignment queries.
- Layout of function pointers and data pointers where distinct.

A layout query returns at least size, ABI alignment, preferred alignment, field offsets, tail padding, and any representation-specific metadata.

### 34.4 Register description

The target defines a set of physical registers, register units, subregister relationships, register classes, and calling-convention usage tables. A register class is a set of physical registers that may satisfy a virtual-register requirement. Classes may overlap, and register-unit aliasing expresses when two names refer to overlapping physical storage.

The target description must identify reserved registers that are unavailable for general allocation, including architecture/runtime/platform-specific reserved registers.

### 34.5 Instruction description

The target instruction database contains opcode descriptors, operand classes, implicit definitions/uses, machine effects, encoding metadata, relocation requirements, and pseudo-expansion rules. It should be data-driven where practical, but a target may provide code hooks for unusual instructions or lowering behavior.

The description is not responsible for choosing which instruction implements a MIR operation. That is the instruction selector's job.

### 34.6 Target hooks

Target-specific hooks may be provided for:

- Operation legality and type legalization.
- ABI argument/return classification.
- Aggregate coercion.
- Inline assembly validation.
- Atomic expansion and fences.
- TLS address formation.
- Large integer/vector lowering.
- Stack probes and frame limits.
- Prologue/epilogue requirements.
- Branch relaxation and long-call sequences.
- Constant-pool placement.
- Relocation selection.
- Instruction encoding.
- Cache flush requirements for JIT publication.

A hook must declare its input/output contract and cannot bypass IR verification.

## 35. ABI architecture

### 35.1 ABI is a compilation target contract

An ABI defines how separately compiled code communicates. It is broader than a function's argument registers. It includes data representation, aggregate layout, symbol names, calling conventions, register preservation, stack rules, unwind behavior, TLS, object-file conventions, and other platform requirements.

INFINITY separates three layers:

1. **Source function type:** the function's semantic parameters and results.
2. **INFINITY call convention:** the selected convention for calls between INFINITY functions.
3. **Platform ABI:** the external binary contract required by the target environment.

These layers are connected by explicit ABI lowering. A source-level function type is not itself a complete machine-level signature.

### 35.2 ABI profile identity

Every compiled module records an ABI profile identity consisting of:

- ABI family/name.
- Version or revision.
- Target triple.
- Data-model identity.
- Data-layout identity.
- Calling-convention identity.
- Object-format identity.
- Exception/unwind personality model.
- Relevant compiler ABI compatibility version.

The profile identity participates in module compatibility checks and incremental compilation cache keys.

### 35.3 Supported convention names

The language should reserve a convention-selection mechanism with these conceptual values:

| Convention | Meaning |
|---|---|
| `infinity` | INFINITY's native internal convention |
| `C` | Target platform's C ABI |
| `system` | Platform/system API convention where distinct from C |
| `stdcall` | Supported legacy 32-bit x86 convention where applicable |
| `fastcall` | Target-specific convention where applicable |
| `vectorcall` | Supported vector-oriented foreign convention where applicable |
| `thiscall` | Supported C++/legacy member-call convention where applicable |
| `intrinsic` | Compiler-reserved intrinsic interface, not a general foreign ABI |

Only conventions supported by the target profile are accepted. Unsupported conventions produce a compile-time diagnostic rather than silently falling back to `infinity` or `C`.

### 35.4 INFINITY native calling convention

The default convention for ordinary INFINITY functions is `infinity`.

The convention is target-specific in register names but target-independent in its classification rules. A target's ABI profile supplies the relevant register banks, stack rules, preserved-register sets, and aggregate classification limits.

Recommended baseline rules:

1. Integer, boolean, pointer, and integer-like scalar arguments use the general-purpose argument bank.
2. Floating-point scalar arguments use the floating-point argument bank.
3. Fixed-width vector arguments use the vector argument bank where supported; otherwise they are legalized to supported scalar/aggregate forms or passed indirectly according to the target profile.
4. The target classifier determines how small aggregates are split into ABI pieces. Larger or unsupported aggregates are passed indirectly through caller-provided storage.
5. If the register bank required for an argument is exhausted, that argument follows the target profile's stack fallback rule. The profile must state whether a partially register-assigned aggregate is reverted to memory or may be split; the default INFINITY profile should avoid partial assignment of one aggregate unless the target profile explicitly permits it.
6. A scalar result is returned in the target's designated result register bank.
7. A small aggregate result may be split across designated result registers if the target classifier permits it.
8. A result that cannot be returned directly uses a hidden structure-return pointer (`sret`) inserted by ABI lowering.
9. The caller reserves outgoing stack argument space and performs caller cleanup unless the selected foreign ABI specifies otherwise.
10. Stack alignment at each call boundary follows the target profile.
11. Callee-saved registers modified by the callee are restored before return.
12. Caller-saved registers may be clobbered by the callee and are represented in the call's register mask.
13. The function's source-level receiver (`this`) becomes an explicit ABI argument according to the function lowering rules; it is not a magical register outside the convention.
14. A closure call lowers to an explicit code pointer plus environment/context pointer, unless a target-specific closure ABI uses another documented representation.

The exact number and identity of argument/return registers are not universal constants. They belong to each target profile.

### 35.5 Aggregate classification

ABI lowering classifies each aggregate argument/result into one of these abstract classes:

- `DirectScalar`: one scalar ABI piece.
- `DirectPieces`: multiple register-sized pieces.
- `HomogeneousFloatAggregate`: aggregate eligible for the target ABI's homogeneous floating-point/vector rules.
- `IndirectByReference`: pointer to caller-provided or callee-visible storage.
- `StackValue`: aggregate copied to the stack according to the ABI profile.
- `Coerced`: representation changed to one or more ABI scalar pieces while preserving the required bit layout.
- `SRet`: hidden return storage pointer.

Classification is a deterministic function of source type, target data layout, representation attributes, and ABI profile version. The result is recorded in an `ABISignature` so the LIR stage does not reclassify types inconsistently.

### 35.6 ABI signature record

An ABI-lowered function signature should contain:

- Source `FunctionId` and source signature identity.
- Calling-convention ID and ABI profile ID.
- Lowered return kind and return locations.
- Lowered parameter list.
- Hidden parameters such as sret, closure context, runtime type dictionary, or `this` where applicable.
- Per-parameter coercion/expansion/indirection records.
- Register or stack assignment for each lowered ABI piece.
- Stack argument size and alignment.
- Variadic metadata.
- Call-clobber/preserved-register masks.
- Exception/unwind convention.
- Tail-call compatibility properties.

The `ABISignature` is the single source of truth for caller and callee lowering. Both sides must use compatible signatures.

### 35.7 Stack argument layout

For the INFINITY native convention, the ABI profile defines stack growth direction and call-boundary alignment. The argument-lowering pass assigns each stack argument a byte offset relative to the canonical outgoing argument-area base.

Recommended internal layout rule:

- Arguments retain source parameter order in the ABI signature.
- Each stack-passed argument is aligned to the greater of its ABI-required alignment and the target's minimum stack-argument alignment, subject to any profile cap.
- Padding is inserted explicitly.
- The total outgoing area is rounded up to the call-boundary stack alignment.
- The caller allocates/reserves the outgoing area before the call and releases it according to the convention.
- The exact mapping from outgoing-area base to architectural stack pointer is target-specific and documented by the profile.

This internal rule is not imposed on external ABIs. For external calls, the target's published ABI rules take precedence.

### 35.8 Variadic functions

INFINITY should distinguish typed language variadics from C-style untyped variadics.

**Typed variadics** are part of the INFINITY language. They are represented as a compile-time parameter pack or a runtime argument-pack object, depending on the declaration. Their ABI lowering is defined by the selected `infinity` convention and must state whether the pack is expanded, passed as a descriptor, or specialized away.

**C variadics** are permitted only through an external ABI declaration or an explicitly selected foreign variadic convention. Default argument promotions and platform-specific register-save rules are exactly those of the target C ABI. The compiler must implement the profile's varargs rules; it must not substitute the INFINITY typed-variadic model.

### 35.9 Function pointers and closure values

A plain function pointer is a code address using the declared function's ABI convention. Function-pointer types include the calling-convention identity; a pointer to a C-ABI function is not interchangeable with a pointer to an INFINITY-ABI function unless an explicit compatible adapter exists.

A closure value is conceptually a pair:

```text
ClosureValue = {
    code_pointer,
    environment_pointer
}
```

This is the default logical representation, not a promise that every target stores the pair contiguously. ABI lowering defines closure-call argument placement. Captured environment allocation and release remain governed by INFINITY's explicit memory model.

### 35.10 Member functions and virtual dispatch

At ABI lowering, a member function receiver becomes an explicit argument. The object model determines whether that argument is a pointer, reference-like address, or value. Virtual dispatch resolves to a function pointer using the class/interface dispatch representation, then calls it under the function's declared convention.

Virtual table layout is a compiler ABI detail when exposed across separately compiled modules. If class ABI stability is promised, the vtable layout and slot identity must be versioned. Otherwise, cross-module class interfaces should use an explicit stable interface ABI or C-compatible opaque handles.

### 35.11 C ABI

`extern "C"` means the platform's C ABI for the selected target profile. It covers:

- C type widths and alignments.
- Struct/union layout under C-compatible representation.
- Parameter and return classification.
- Variadic rules and default promotions.
- Symbol naming and linkage.
- Stack alignment and register preservation.
- Unwind/exception interoperability constraints.
- TLS and object-format conventions where relevant.

C ABI behavior must be driven by official target ABI profiles, not by a universal rule such as "the first six arguments go in registers". Register assignment and aggregate classification differ across platforms and architectures.

### 35.12 C++ ABI interoperability

C++ ABI interoperability is supported through explicit toolchain/ABI profiles, not a claim of universal binary compatibility.

Profiles may include the Itanium C++ ABI family on platforms/toolchains that use it and the Microsoft C++ ABI family on supported Windows toolchains. Each profile must specify its supported compiler family/version range, name mangling, class layout, vtables, RTTI, exceptions, member pointers, and standard-library boundary limitations.

The portable interoperability boundary remains `extern "C"` with C-compatible data layouts and opaque handles. The compiler should diagnose a requested C++ ABI profile that is not supported by the selected toolchain/target combination.

### 35.13 Symbol naming and mangling

Every externally visible symbol has:

- Linkage language (`infinity`, `C`, selected C++ ABI, or platform/system).
- Linkage name.
- Visibility.
- Import/export state.
- Weak/strong or equivalent binding state where supported.
- Version/namespace identity where the object format supports it.

INFINITY's internal mangling should encode module identity, symbol identity, overload signature, generic specialization identity, and ABI version where necessary. Mangling must be deterministic for the same module inputs and compiler ABI version.

A source-level export name may override internal mangling when explicitly requested. Two distinct declarations cannot silently claim the same strong external symbol in one linked image.

### 35.14 Initial platform ABI profiles

The ABI framework should initially define three reference profiles. These are proposed implementation targets, not a decision that all three must ship in the first release.

| Profile ID | Target family | External ABI | Object format | Data model |
|---|---|---|---|---|
| `x86_64-sysv-elf` | x86-64 ELF systems | System V AMD64 | ELF | LP64 |
| `x86_64-windows-ms` | x86-64 Windows | Microsoft x64 | PE/COFF | LLP64 |
| `aarch64-aapcs64-elf` | AArch64 ELF systems | AAPCS64 | ELF | LP64 |

**System V AMD64 profile.** The general-purpose argument-register sequence is `RDI`, `RSI`, `RDX`, `RCX`, `R8`, and `R9`. Floating-point/vector argument classification uses the XMM register bank, with up to eight argument registers in the base convention. Aggregate arguments are classified in eight-byte units using the ABI's class system; they are not handled by a simplistic size-only rule. If register assignment for an aggregate cannot be completed under the ABI rules, the profile applies the prescribed memory fallback. Scalar and aggregate return values use the ABI's designated integer and SSE result registers. At function entry, the stack pointer is offset by the pushed return address relative to a 16-byte boundary, and the user-space ABI defines a 128-byte red zone below the stack pointer for eligible functions; target profiles for kernel/interrupt or other environments must disable that property when it does not apply. The profile must encode the complete classification algorithm and register-preservation table from the selected psABI revision, not just these summary facts.

**Microsoft x64 profile.** The first four argument positions use positional register slots: integer/pointer arguments use `RCX`, `RDX`, `R8`, and `R9`, while floating-point arguments use the corresponding `XMM0`–`XMM3` slot. The caller reserves 32 bytes of shadow/home space for the four register argument slots. The ABI uses 16-byte stack alignment outside the defined prologue/epilogue exceptions. Aggregates follow the documented Microsoft size/type classification; they must not be assumed to follow System V aggregate rules. For varargs and unprototyped calls, floating-point arguments require the prescribed duplication into the corresponding general-purpose register. Nonvolatile register sets and unwind restrictions come from the Microsoft profile tables.

**AAPCS64 profile.** The base AArch64 procedure-call standard uses `x0`–`x7` for general-purpose argument/result values and `v0`–`v7` for SIMD/floating-point argument/result values. `x8` is the indirect-result location register. The stack is full-descending and must remain 16-byte aligned at public interfaces and whenever memory is accessed through `SP`. `x16` and `x17` are intra-procedure-call temporary registers that may be used by linker veneers; `x18` is platform-specific and must be treated according to the selected OS ABI. The base register-preservation rules include `x19`–`x29` and `SP`, with SIMD preservation rules defined by AAPCS64. Homogeneous aggregates, scalable-vector variants, and newer architectural state require the exact selected AAPCS64 revision and platform supplement.

These profiles must be implemented from pinned primary specifications. The summary above is an orientation aid, not a replacement for the full ABI tables. In particular, an ABI profile must encode all argument classification, register allocation, stack offsets, return classification, callee-saved state, varargs, unwind, TLS, and object-format rules before it is considered conforming.

### 35.15 ABI lowering pass placement and call adapters

ABI lowering runs after target-independent MIR optimization and before instruction selection. It transforms each ABI-neutral function definition and call site into an `ABISignature` plus explicit ABI operations.

The pass performs:

1. Resolve the selected calling-convention identity against the target profile.
2. Compute aggregate and scalar layouts using `TargetDataLayout`.
3. Classify each source parameter and result.
4. Introduce hidden ABI parameters/results such as sret or closure context where needed.
5. Expand/coerce/indirect aggregates according to the profile.
6. Assign ABI pieces to abstract register-bank locations or stack offsets.
7. Materialize required argument copies, temporaries, and outgoing stack-area descriptions.
8. Attach the call-clobber mask and return-value locations.
9. Lower variadic metadata and foreign-call promotions.
10. Verify caller/callee signature agreement.

A call between different conventions uses an explicit adapter/thunk. The thunk has one ABI at its entry and another at its exit, converts arguments/results according to both profiles, and preserves the semantics of exceptions and error results according to the declared boundary contract. The compiler must not silently call a function through a mismatched function pointer.

The ABI-lowering verifier checks that the caller and callee agree on the same lowered signature, hidden parameters occur in the correct positions, stack offsets meet alignment rules, all argument pieces are assigned exactly once, and return values are reconstructed consistently.

### 35.16 Function-entry and return lowering

ABI lowering applies to definitions as well as call sites. The caller and callee must be generated from the same `ABISignature` contract.

At function entry, lowering:

- Marks each incoming argument register as a physical live-in with the correct register class and width.
- Represents stack-passed arguments using incoming-argument frame references or target-defined entry offsets.
- Reconstructs source-level parameter values from direct, split, coerced, or indirect ABI pieces.
- Materializes hidden parameters such as sret pointers, closure context, receiver pointers, and generic dictionaries.
- Preserves incoming values before any prologue operation or instruction that is allowed to clobber their physical locations.
- Records the incoming ABI locations for debug information.

At function return, lowering:

- Converts the source-level result to the ABI result representation.
- Copies direct or split result pieces to the designated return locations.
- Writes indirect results to the sret destination when required.
- Restores all modified callee-saved registers.
- Restores the required stack state and emits the correct return/unwind sequence.

An ABI adapter/thunk uses the same entry/return rules on both sides. It must not rely on incidental register contents or assume that two conventions happen to use the same physical register for one parameter.

## 36. Data layout and object representation

### 36.1 Separate semantic type from representation

The semantic type system defines value meaning. The data-layout service defines how a value is stored for a particular target and representation mode.

A `TypeLayout` result contains:

- Store size.
- Allocation size.
- ABI alignment.
- Preferred alignment.
- Field offsets.
- Array stride.
- Tail padding.
- Bitfield information, if supported.
- ABI classification hints.
- Whether the type has a defined stable external representation.

### 36.2 Representation modes

The language should provide explicit representation modes:

| Mode | Intended contract |
|---|---|
| `native` | INFINITY's default target-native layout; deterministic for a target/compiler ABI version |
| `C` | Layout compatible with the selected target C ABI for eligible types |
| `packed(n)` | Packed representation with maximum alignment `n`; unaligned accesses may result and remain the programmer's responsibility |
| `aligned(n)` | Explicit minimum alignment requirement |
| `transparent` | Single-field wrapper with the wrapped type's ABI representation where the profile permits |
| `exact` | Programmer-specified field offsets/size/alignment subject to target and representation validity |

The exact surface syntax is a language-spec decision. The compiler's internal representation modes and constraints should be implemented independently of syntax.

### 36.3 Default aggregate layout

Recommended default for `native` structs:

- Fields retain declaration order.
- Each field is placed at the next offset satisfying its ABI alignment.
- The struct alignment is the maximum field ABI alignment, subject to explicit aggregate alignment.
- Final size is rounded up to the struct alignment.
- Padding bytes have no semantic value unless the language explicitly defines an initialization/copy rule.

The compiler must not reorder fields in a type whose layout can be observed through field offsets, pointers, reflection, FFI, serialization metadata, or user layout queries. If field reordering is ever desired for optimization, it should require a representation mode that explicitly permits it and must not be used for externally visible layouts.

### 36.4 Union layout

A union's size is sufficient for its largest member, rounded according to its alignment. Its alignment is the maximum required member alignment unless explicitly changed. The active member/tag semantics are separate from the storage layout; a raw union does not gain an implicit runtime tag unless its source type is a tagged union/enum.

### 36.5 Arrays and vectors

An array's stride is the element allocation size rounded as required by the target layout. A vector's ABI alignment may differ from its total size and is target-specific. Scalable vectors require a distinct layout category whose runtime size cannot be represented by an ordinary fixed compile-time integer.

### 36.6 Bitfields

Bitfields are not required for the first implementation. If added, their layout must be specified per representation mode and target ABI, including storage unit, bit ordering, signedness, alignment, and cross-unit behavior. C bitfields must follow the target C ABI, not the INFINITY native bitfield policy.

## 37. Stack-frame and function-entry architecture

### 37.1 Frame-lowering boundary

Stack-frame layout is designed as a separate machine-function phase after register allocation and before final encoding. LIR uses abstract `FrameIndex` objects until frame layout is finalized.

The register allocator may request spill slots but does not choose final byte offsets. The frame-lowering phase assigns offsets, determines saved-register areas, creates prologue/epilogue sequences, resolves frame-index references, and emits unwind descriptions.

### 37.2 Frame object categories

The frame model distinguishes:

- Fixed local objects.
- Spill slots.
- Callee-saved register slots.
- Incoming argument homes.
- Outgoing argument area.
- Variadic register-save area.
- SRet and aggregate temporaries.
- Stack canary/security slots if enabled by target policy.
- Stack-probe metadata/regions where required.
- Dynamic allocation anchors.
- Coroutine/OSR transition storage.
- Exception-related temporary state.

Each object records size, alignment, category, debug identity, and ABI constraints. Lifetime information is an optimization hint; it is not a language-enforced lifetime restriction.

### 37.3 Frame pointer policy

The target profile defines whether a frame pointer is required, optional, or prohibited for particular functions. The compiler may omit a frame pointer when the ABI and unwind/debug requirements permit. A user/compiler option may request a frame pointer for debugging or instrumentation.

### 37.4 Stack alignment

The stack pointer must satisfy the selected ABI's alignment invariant at every call boundary and at any target-specific points required by the ABI. The exact alignment is a target-profile value, not a universal INFINITY constant.

### 37.5 Dynamic stack allocation

Dynamic stack allocation is represented explicitly in LIR. If a function performs dynamic allocation, frame lowering must preserve the target's stack alignment and provide a stable base for fixed frame objects if the stack pointer moves dynamically.

The language's `Malloc` interface remains heap allocation. Stack allocation is a separate operation with stack-frame lifetime and does not silently replace heap allocation.

### 37.6 Prologue and epilogue

Prologue/epilogue generation handles:

- Stack adjustment.
- Frame-pointer establishment where required.
- Callee-saved register saves/restores.
- Stack probes/guard-page requirements.
- Stack canaries when explicitly enabled by toolchain/target policy.
- Platform-specific entry/exit sequences.
- Return-value and exception/unwind conventions.

The frame-lowering verifier ensures that all modified callee-saved registers are restored and that stack alignment is valid at calls and returns.

### 37.7 Tail calls

A tail call is legal only when caller and callee ABI requirements are compatible and the caller's frame can be removed or transformed without violating argument, return, unwind, or security/platform constraints. The compiler must record why a requested tail call cannot be performed rather than silently changing its semantics. A guaranteed tail-call feature, if offered in the language, requires a stricter source-level contract and a diagnostic when the target cannot honor it.

## 38. Object files, relocation, and linking

### 38.1 Object-format strategy

INFINITY should emit standard platform object formats rather than invent a new native object format.

Initial format families:

- ELF for supported ELF-based targets.
- PE/COFF for supported Windows targets.
- Mach-O for supported Apple targets.

The exact first-release target matrix is a separate implementation milestone. An object writer must be driven by the selected target profile.

### 38.2 Object file contents

The object writer must support, as required by the selected format:

- Code sections.
- Read-only data sections.
- Writable initialized data.
- Zero-initialized data/BSS.
- Thread-local data.
- Constant pools and jump tables.
- Symbol tables.
- Relocation records.
- Section groups/COMDAT or equivalent deduplication records.
- Unwind/exception sections.
- Debug-information sections.
- Build/ABI/compiler metadata.
- Import/export and dynamic-linking metadata.

### 38.3 Symbol model

The object writer consumes a target-independent symbol table whose entries include name, linkage, visibility, binding, section, size, alignment, and export/import state. The writer maps these to the selected object format's symbol semantics.

### 38.4 Relocations

A relocation record identifies:

- Relocation kind.
- Target symbol or section.
- Addend.
- Relocation place/offset.
- Width and signedness/overflow rule.
- PC-relative or absolute interpretation.
- Whether a relocation is applied by the static linker, dynamic loader, or JIT relocation engine.

Relocation kinds are target/object-format specific. The backend must not use a generic relocation kind when the target ABI requires a more precise one.

### 38.5 Position-independent code and code models

The compiler should provide explicit relocation/code models such as:

- Static/non-position-independent executable where supported.
- Position-independent executable.
- Shared-library PIC.
- Small/medium/large code model where the architecture defines them.

The selected model affects symbol addressing, constant materialization, relocation selection, and sometimes instruction sequences. The model participates in cache keys and object compatibility checks.

### 38.6 Linker strategy

Recommended implementation sequence:

1. First, emit standards-compliant object files and invoke the platform linker through a documented driver interface.
2. Next, add a library-aware incremental linker interface if build performance or language features require it.
3. Only build a complete native linker if the project has a concrete reason; do not make a custom linker a prerequisite for a useful compiler.

The compiler driver owns command construction, response files, library search paths, target sysroots, import libraries, startup objects, and diagnostic translation. It must not silently link host libraries into a cross-target build.

### 38.7 Module and ABI compatibility

Object files record enough metadata to reject incompatible target triples, data layouts, calling-convention versions, exception models, and incompatible public type layouts. Link-time diagnostics should identify the conflicting module/library and the specific mismatch.

### 38.8 Process entry and module initialization

The compiler driver should use the target platform's normal executable startup contract by default. On hosted platforms, the platform C runtime or equivalent startup object remains responsible for process entry, environment setup, TLS setup, and transfer to the language entry shim. INFINITY should not invent a second incompatible process-entry convention.

The language entry function is selected by an explicit entry-point rule. A conventional `i32 main()` and an argument-bearing form may be supported, with the compiler-generated startup shim adapting the platform's actual entry signature. Platform-specific forms such as wide-character argument entry points are target-profile features, not universal source-language assumptions.

Global initialization is divided into:

- Constant initialization, emitted directly into the relevant data section.
- Zero initialization, emitted into the zero-initialized data section.
- Dynamic initialization, represented by explicit module initializer functions.

Module initializer dependencies follow the module import/dependency graph. A dependency must be initialized before a module that requires it. Cycles involving dynamic initialization must be diagnosed or handled by a deliberately specified lazy-initialization mechanism; they must not depend on incidental link order.

In keeping with INFINITY's manual-lifetime direction, global object destruction is not silently registered as an automatic process-exit behavior. Any shutdown operation or destruction sequence must be explicit in the language/library model or explicitly registered by the program.

### 38.9 TLS and runtime initialization

Thread-local variables use the selected object format and platform TLS ABI. The target profile identifies supported TLS models and their relocation/call sequences. Dynamic thread-local initialization, if supported, uses an explicit runtime guard/initializer contract and must be tested across thread creation and module loading.

A dynamically loaded module must not assume that its TLS block or module initializer has run merely because its symbols have been resolved. The loader/runtime integration owns the ordering contract.

## 39. Exception handling and unwind ABI

### 39.1 Semantic versus target representation

INFINITY exception semantics are defined by the language. The platform unwind ABI is a target-specific implementation of those semantics.

The compiler should use zero-cost table-driven unwinding on targets with a supported platform mechanism, while allowing a target-specific alternative where the ABI requires it. The exact runtime personality and metadata format are selected by the target ABI profile.

### 39.2 MIR and LIR contracts

MIR represents potentially throwing control transfers with `invoke`, exceptional successors, and explicit exception state. LIR represents target call sequences and labels required by the selected unwind model.

The object writer emits the required unwind/exception sections and relocations. The runtime provides exception object allocation, personality/handler interfaces, and cross-module propagation support where the target ABI permits it.

### 39.3 Foreign boundaries

An exception must not cross a foreign ABI boundary unless both sides explicitly support a compatible exception ABI. Otherwise, the boundary must catch/translate the exception into a documented error result or terminate according to the declared boundary policy.

### 39.4 Unwind information

Unwind data must describe stack-pointer changes, saved registers, frame-pointer state, and other information required to reconstruct a caller frame. Platform-specific constraints on prologue/epilogue instruction sequences are part of the ABI profile.

## 40. Debug information and profiling metadata

### 40.1 Source identity

Every source-level declaration and expression has source-file identity and source-range provenance. Macro expansions and generated declarations retain both the generated location and the origin/expansion chain.

### 40.2 Native debug information

The compiler should support the platform's standard debug formats, with an initial preference for DWARF on ELF-oriented targets and CodeView/PDB on supported Windows toolchains. Mach-O targets use the appropriate Apple-supported debug pipeline.

Debug records should describe:

- Compilation units and source files.
- Types and declarations.
- Functions and lexical scopes.
- Inline call chains.
- Variable locations and value pieces.
- Line tables.
- Call-site/tail-call information where supported.
- Frame/unwind relationships.
- Optimized-out or unavailable source variables.

### 40.3 Value-location tracking

Because optimization and register allocation can move or split values, debug metadata must describe location ranges rather than assume that a source variable permanently occupies one register or stack slot.

The LIR/allocator interface must allow the allocator to report value-location changes, including physical registers, spill slots, rematerialized constants, and unavailable intervals.

### 40.4 JIT debug registration

JIT code should be registered with supported debugger/profiler interfaces when available. The runtime must publish generated-code address ranges, symbol names, source mappings, and unwind data, and unregister them when code is reclaimed.

### 40.5 Profiling identity

A profile record identifies the module build, function, source/IR identity, target, and profile schema version. Profile data from incompatible builds must be rejected or treated as advisory rather than silently trusted.

## 41. AOT/JIT runtime machine interface

### 41.1 Shared native ABI

AOT and JIT code for the same target use the same selected ABI profile for normal calls. JIT code may have private entry points for OSR/deoptimization, but those entry points have explicit synthetic signatures and metadata. The runtime must not depend on undocumented register conventions.

### 41.2 Code object

A JIT code object contains:

- Code memory range and entry points.
- Target triple/features.
- ABI profile identity.
- Relocation table and resolved references.
- Constant/data sections owned by the code object.
- Unwind metadata.
- Debug/source mapping.
- Stack maps and deoptimization metadata.
- OSR entry table.
- Dependency and invalidation records.
- Code version and generation identity.

### 41.3 Code publication

A JIT code object is not callable until it is fully emitted, relocated, instruction-cache synchronized where required, assigned valid unwind/debug metadata, and published through the runtime's code registry.

Publication is atomic from the perspective of other executing threads. A thread must not observe partially written or partially relocated code.

### 41.4 Code reclamation

Code cannot be reclaimed while an execution thread may still be inside it or while a return address, stack frame, callback, or OSR/deoptimization record can still reference it. The runtime must use a documented quiescence/reclamation protocol. The specific reclamation algorithm may be selected by the runtime implementation, but premature code unmapping is forbidden by the runtime contract.

### 41.5 OSR entry descriptor

An OSR entry descriptor includes:

- Source function and logical loop/continuation identity.
- AOT source resume point.
- JIT entry address/identity.
- Mapping of live source/MIR values to JIT entry values and locations.
- Materialization recipes for virtual aggregates/objects.
- Stack and exception/unwind state requirements.
- ABI/profile identity.
- AOT fallback continuation.

### 41.6 Deoptimization descriptor

A deoptimization descriptor includes:

- JIT code version and deopt point.
- AOT continuation identity.
- Reconstructed locals/operand values.
- Materialization recipes.
- Call/inline frame reconstruction information.
- Exception state if deoptimization occurs in a throwing region.
- Side-effect boundary information.

Deoptimization resumes after already-observed side effects. It is not a rollback mechanism and must not repeat operations that have already occurred.

### 41.7 Stack maps

Stack maps describe locations of values required by runtime services at selected code points, including deoptimization, exception unwinding, profiling, and debugger inspection. They are not automatically garbage-collector root maps; INFINITY does not require a tracing collector.

A runtime feature that needs managed roots must declare that feature explicitly and use separate metadata rather than assuming every pointer is a GC-managed reference.

## 42. Compiler pass manager and analysis contracts

### 42.1 Pass categories

Compiler passes should declare whether they are:

- Module passes.
- Function passes.
- Region passes.
- Loop passes.
- Graph passes.
- Target-lowering passes.
- ABI-lowering passes.
- Machine-function passes.
- Object-emission passes.

Each pass declares which IR it consumes/produces, which analyses it requires, which analyses it preserves or invalidates, and whether it may change control flow, types, effects, or ABI-relevant structure.

### 42.2 Pass contract

A pass descriptor should contain:

- Pass name and version.
- Input IR stage.
- Output IR stage, if different.
- Required target/ABI facts.
- Required analyses.
- Preserved analyses.
- Mutation categories.
- Verification policy.
- Diagnostic behavior.
- Determinism/reproducibility declaration.

A pass must not claim to preserve an analysis it invalidates. Analysis invalidation should be explicit and testable.

### 42.3 Pipeline configuration

The compiler exposes named optimization pipelines, but the pipeline is data/configuration rather than hard-coded into the language semantics. Advanced users may select pass sequences through documented compiler options or an extension interface.

A custom pipeline cannot bypass mandatory verification and ABI-lowering invariants. It may choose different optimizations, but the final code must satisfy the same machine and ABI contracts.

### 42.4 Determinism

Given identical source, target, compiler version, options, imported interfaces, and profile inputs, deterministic compilation mode should produce equivalent IR and object semantics. Bit-for-bit reproducibility is a separate build mode and requires stable symbol ordering, metadata serialization, timestamps/build IDs policy, and deterministic code layout.

## 43. C++ compiler implementation architecture

### 43.1 Suggested source tree extension

The existing tree is extended as follows:

```text
INFINITY/
├── compiler/
│   ├── source/
│   ├── frontend/
│   ├── semantic/
│   ├── ir/
│   │   ├── common/
│   │   ├── logical/
│   │   ├── hir/
│   │   ├── son/
│   │   ├── mir/
│   │   └── lir/
│   ├── passes/
│   │   ├── logical/
│   │   ├── hir/
│   │   ├── son/
│   │   ├── mir/
│   │   ├── abi_lowering/
│   │   ├── instruction_selection/  # algorithm supplied by project owner
│   │   ├── register_allocation/    # algorithm supplied by project owner
│   │   └── machine_finalization/
│   ├── target/
│   │   ├── common/
│   │   ├── x86_64/
│   │   ├── aarch64/
│   │   └── target_profiles/
│   ├── abi/
│   │   ├── infinity/
│   │   ├── c/
│   │   ├── system/
│   │   └── cpp_profiles/
│   ├── codegen/
│   │   ├── assembly/
│   │   ├── encoding/
│   │   ├── object_writer/
│   │   └── linker_driver/
│   ├── debug/
│   ├── diagnostics/
│   └── driver/
├── runtime/
│   ├── memory/
│   ├── profiling/
│   ├── osr/
│   ├── deoptimization/
│   ├── code_cache/
│   ├── unwind/
│   ├── reflection/
│   └── concurrency/
├── stdlib/
├── specification/
└── tests/
```

### 43.2 C++ representation guidelines

Recommended implementation choices:

- Use strongly typed ID wrappers rather than `uint32_t` aliases everywhere.
- Use tagged opcode enums and typed operand records rather than unstructured string opcodes.
- Keep target-independent IR headers free of target-specific register names.
- Put target-specific instruction and ABI tables in target modules.
- Avoid a global mutable compiler singleton; pass compilation context, target, and diagnostics explicitly.
- Make mutation APIs the only supported way to modify canonical IR objects.
- Keep verifier code independent enough that it can catch malformed pass output.
- Use arena allocation for high-volume function-local IR nodes where benchmarks justify it.
- Use explicit version numbers for serialized IR, target descriptions, ABI profiles, and pass metadata.

### 43.3 Compile context

A compilation context owns:

- Source manager.
- Diagnostic engine.
- Module/type/symbol tables.
- Target machine and ABI profile.
- Pass manager and analysis managers.
- Debug/profiling configuration.
- Compile options and build identity.
- Cache interface.

A function pass receives a restricted function context plus read-only target/ABI services. This reduces accidental cross-module mutation.

## 44. Backend and ABI verification suite

### 44.1 IR verifier tests

For each IR stage:

- Valid and invalid node construction.
- Type mismatch rejection.
- Invalid region/CFG edges.
- Dominance and SSA-use errors.
- Invalid effect-token merges.
- Missing effect declarations.
- Invalid machine operand constraints.
- Stale IDs and invalid metadata.
- Serialization/deserialization corruption.

### 44.2 ABI conformance tests

For every supported ABI profile, tests must verify:

- Scalar argument placement.
- Floating-point argument placement.
- Mixed integer/floating-point argument placement.
- Aggregate argument classification.
- Aggregate return classification.
- Hidden sret placement.
- Stack argument offsets and alignment.
- Caller/callee-saved register behavior.
- Variadic argument rules.
- Function-pointer call compatibility.
- Symbol naming and visibility.
- Struct size, alignment, and field offsets.
- Exception/unwind interoperability where supported.

Use compiler-generated tests and independent reference implementations built with compatible platform toolchains. Tests should compare layouts and calls, not merely compare generated assembly text.

### 44.3 LIR and allocator contract tests

The allocator can be replaced, so its conformance tests should test the contract rather than its internal algorithm:

- Every virtual register receives a legal location.
- Fixed-register operands are satisfied.
- Tied operands remain tied.
- Early-clobber constraints are respected.
- Subregister aliasing is respected.
- Call-clobbered values are preserved or spilled/reloaded.
- Callee-saved modifications are recorded.
- Spill slots meet size/alignment constraints.
- Post-RA LIR contains no unassigned virtual registers.
- Debug locations are consistent with the final locations.

### 44.4 Instruction-selection contract tests

- Every legal MIR operation has a valid lowering for the target profile.
- Illegal types/operations are legalized or diagnosed.
- Selected instruction descriptors accept all operands.
- Implicit register uses/defs are represented.
- Call masks and ABI sequences are complete.
- Atomic/volatile semantics survive lowering.
- Branches and exceptional control flow match MIR.
- Pseudos have valid expansion paths.

These tests do not grade which selection algorithm is used. They test semantic and structural correctness of its output.

### 44.5 Differential ABI tests

For C interoperability, compile matching declarations and calls with a reference C compiler and INFINITY, then exchange values across the boundary. Cover scalar, vector, struct, union, return, variadic, callback, and function-pointer cases.

For C++ interoperability, restrict tests to explicitly supported ABI profiles and toolchain versions. A passing C ABI test is not evidence that the C++ object model is compatible.

### 44.6 AOT/JIT equivalence tests

Run the same test program in AOT-only and hybrid modes. Compare observable outputs, memory state, exception behavior, synchronization behavior, and side-effect counts. Force OSR/deoptimization at every supported transition point and verify that no operation is duplicated or lost.

## 45. Implementation order for the new compiler architecture

The following order minimizes dependency risk:

### Phase A — IR common infrastructure

- Typed ID wrappers and arenas.
- Common type table and source provenance.
- IR printer and verifier framework.
- Deterministic IR dumps and unit-test harness.

### Phase B — LogicalIR

- Module/declaration graph.
- Typed expression/place model.
- Explicit conversion records.
- Resolved call and generic records.
- LogicalIR verifier.

### Phase C — HIR

- Region and block model.
- Typed operations and SSA values.
- Structured conditional/loop/match operations.
- Explicit effects summaries.
- HIR verifier and lowering tests.

### Phase D — SoN

- Graph/node/value model.
- Typed control/data/effect edges.
- Effect domain table and conflict rules.
- Memory/call/atomic/exception nodes.
- Loop merges and graph verifier.
- HIR-to-SoN lowering and semantic tests.

### Phase E — MIR

- Basic blocks and block parameters.
- Terminators and CFG API.
- Instruction definitions and type checking.
- Memory/call/exception/atomic operations.
- Dominance, use-def, liveness, and loop analysis interfaces.
- SoN-to-MIR lowering and verifier tests.

### Phase F — Target and ABI foundations

- Target triple and data layout.
- ABI profile descriptors.
- Type layout service.
- ABI classifier and `ABISignature`.
- ABI-lowered caller/callee tests.
- Stack-frame object model.

### Phase G — LIR and native backend contracts

- Physical register model.
- Register classes and instruction descriptors.
- Machine operands and virtual registers.
- Frame indices and call masks.
- Pre-RA LIR verifier.
- Instruction-selection interface.
- Register-allocation interface.
- Post-RA verifier.

### Phase H — First target and object emission

- Select one first-class target/OS/ABI profile.
- Implement instruction descriptions and target lowering.
- Implement instruction selection using the project owner's chosen algorithm.
- Implement register allocation using the project owner's chosen algorithm.
- Implement frame lowering and encoding.
- Emit one native object format.
- Link and run basic programs.

### Phase I — Platform ABI expansion

- Add another OS/ABI profile for the same architecture.
- Add a second architecture.
- Add C interoperability test matrix.
- Add unwind/debug formats.
- Add shared library/export support.

### Phase J — JIT and runtime integration

- Runtime code object and code registry.
- JIT relocation and publication.
- Stack maps and unwind registration.
- OSR entry descriptors.
- Deoptimization descriptors.
- AOT/JIT equivalence suite.

## 46. Decisions deliberately left to the project owner

The following are not omissions. They are explicit algorithmic or product choices reserved for the owner:

1. Instruction-selection algorithm.
2. Register-allocation algorithm.
3. Whether instruction selection is local, global, DAG-based, pattern-based, table-driven, or hybrid.
4. Whether allocation is graph-based, interval-based, greedy, regional, or hybrid.
5. Whether LIR scheduling is integrated into instruction selection or performed as a separate machine pass.
6. Which architecture/OS/ABI pair is the first shipping target.
7. Which exact optimization pipeline is the default release pipeline.
8. Whether the first object writer emits ELF, COFF, or Mach-O.
9. Whether the first release uses an external assembler/linker or an integrated machine-code/object writer.

The compiler architecture is designed so these choices can be changed without redesigning LogicalIR, HIR, SoN, MIR, or the ABI-lowered function contract.

## 47. Revision 0.3 acceptance criteria

A compiler implementation conforming to this architecture should eventually demonstrate:

1. A fully typed LogicalIR with resolved symbols, explicit conversions, and generic identity.
2. A verified region-based SSA HIR with explicit region captures/yields and structured control flow.
3. A verified SoN graph with typed data, control, and effect dependencies.
4. A verified block-argument SSA CFG MIR.
5. A target-specific pre-RA LIR with virtual registers, physical-register constraints, frame indices, and instruction descriptors.
6. A replaceable instruction selector satisfying the MIR-to-LIR contract.
7. A replaceable register allocator satisfying the pre-RA/post-RA contract.
8. A versioned `infinity` ABI profile and at least one platform C ABI profile.
9. A target data-layout service and independently tested aggregate layouts.
10. ABI-lowered calls that pass conformance tests against a reference toolchain.
11. Stack-frame lowering with correct alignment, saved registers, and unwind metadata.
12. Object-file emission and linking for at least one target profile.
13. Debug source mapping through all five IR stages and machine code.
14. AOT/JIT code objects and OSR/deoptimization metadata that preserve program state.

## 48. ABI and platform reference specifications

The compiler should treat the following as primary external references for the matching target profiles. The project should pin the applicable revision/commit in its target-profile source and conformance tests rather than assuming that an online `main` branch is immutable.

- [Maintained x86-64 System V psABI project](https://gitlab.com/x86-psABIs/x86-64-ABI) — current source and generated specification for the x86-64 System V ABI, including parameter classification, stack rules, and platform details.
- [Microsoft x64 Calling Convention](https://learn.microsoft.com/en-us/cpp/build/x64-calling-convention) — Windows x64 argument/return rules, shadow space, register preservation, and unwind constraints.
- [Arm ABI specifications, including AAPCS64](https://github.com/ARM-software/abi-aa) — AArch64 procedure-call standard, data layout conventions, and related platform ABI documents.
- [DWARF Version 5](https://dwarfstd.org/dwarf5std.html) — standard native debug-information format reference for supported DWARF targets.
- [ELF Generic ABI](https://refspecs.linuxfoundation.org/elf/gabi4+/contents.html) — ELF object, section, symbol, and relocation conventions.
- [Microsoft PE/COFF documentation](https://learn.microsoft.com/en-us/windows/win32/debug/pe-format) — PE image and COFF object format reference for supported Windows targets.

These references define external compatibility requirements. They do not prescribe INFINITY's internal IR structures or instruction-selection/register-allocation algorithms.

---

**End of INFINITY Design Document 0.3 — superseded by revision 0.4**

---

# INFINITY Design Document 0.4 — Programmer Control and Language Power

## 49. Revision 0.4 authority, scope, and precedence

### 49.1 Scope

Revision 0.4 extends the existing language and compiler specification with a more complete programmer-control model. The owner has directed that the design include the following capability areas:

- Source-level assembly and complete, constraint-aware hardware intrinsic access.
- Explicit control over register constraints, function entry/exit behavior, memory operations, and platform interfaces.
- Explicit optimizer contracts for aliasing, arithmetic, floating-point behavior, alignment, and other programmer-supplied assumptions.
- Hosted, freestanding, and no-mandatory-runtime execution profiles.
- More advanced compile-time programming, type construction, generic abstraction, and compiler extension facilities.
- Explicit-cost rules for language and runtime features.

The inclusion of these capability areas is the accepted design direction. The detailed syntax, target coverage, and normative semantic rules below remain **PROPOSED** or **OPEN** unless explicitly marked **LOCKED**.

### 49.2 Relationship to earlier revisions

Revision 0.4 supplements revision 0.3. It does not replace the five-stage IR pipeline, the ABI-lowering architecture, the owner-selected instruction-selection and register-allocation algorithms, or the AOT/AOT-first-JIT execution choices.

Where this revision specifies source-language capabilities, the existing IR and backend contracts must represent them without losing required semantics. In particular:

- Inline assembly must preserve its operand constraints, clobbers, effects, volatility, and control-flow contract through SoN, MIR, and LIR.
- Programmer-supplied optimization assumptions must remain distinguishable from compiler-proven facts.
- Explicit target-specific operations must be validated against the selected target and enabled target features.
- AOT-only programs must not acquire JIT dependencies merely because the language supports hybrid execution.
- Compile-time facilities must not require runtime metadata unless a generated program explicitly requests such metadata.

### 49.3 Explicit exclusions

This revision does not add a heterogeneous-computing design, GPU execution model, or a new backend family. It does not expand the target matrix merely to increase the number of supported architectures. Existing target-description and ABI facilities remain the mechanism for the currently selected targets. Any future target expansion requires a separate project decision.

This revision also does not add a new performance-inspection or tooling subsystem. Existing diagnostics, debugging, profiling, and conformance plans remain as specified in earlier sections; the scope here is language capability, machine control, and semantics.

## 50. Direct machine and hardware control

### 50.1 Design rule

INFINITY should expose the processor and execution environment through explicit language facilities. The programmer may choose portable source operations, target-specific intrinsics, inline assembly, external assembly, or direct platform interfaces.

The compiler must not silently substitute a high-level runtime abstraction when the programmer has requested a lower-level operation. Conversely, the compiler may optimize ordinary source operations when the language semantics and all explicit programmer contracts permit it.

No hardware operation is guaranteed to be available on every target. Availability is determined by the selected target, ABI, execution mode, privilege level, and enabled processor features.

### 50.2 Inline assembly

**PROPOSED:** provide first-class inline assembly in ordinary INFINITY source files.

The facility must support:

- Input operands, output operands, and read/write operands.
- Register, immediate, memory, and target-specific operand constraints.
- Fixed-register requirements and tied operands.
- Early-clobber outputs and explicit operand overlap rules.
- General-purpose, floating-point, vector, predicate, condition-code, and target-special register classes where supported.
- Explicit general-register, vector-register, condition-code, and memory clobbers.
- Volatile assembly and non-volatile assembly.
- Explicit control-flow exits and fallthrough behavior.
- Target-specific syntax selection or an explicitly selected assembly dialect.
- Source locations and diagnostics for invalid constraints or unsupported instructions.

Illustrative syntax only; the final grammar and constraint spelling remain **OPEN**:

```infinity
u64 ReadCounter() {
    u64 value;

    asm volatile (
        "target-specific instruction sequence"
        : "=r"(value)
        :
        : "memory"
    );

    return value;
}
```

The compiler must treat the declared constraints and clobbers as the assembly contract. It must not infer undeclared register or memory effects from the text. A conservative opaque assembly form may be supported, but it must be explicitly marked and treated as a broad optimization barrier because the compiler cannot see its effects.

`volatile` prevents removal or certain forms of motion of the assembly operation according to the specified rules; it does not automatically imply a memory clobber, hardware fence, or complete compiler barrier. Those are separate effects and must be requested explicitly.

Assembly is not required to be portable. An unsupported instruction or constraint produces a target-specific diagnostic rather than silently acquiring different semantics.

### 50.3 External assembly and assembly-defined functions

INFINITY should support external assembly source files and symbols defined entirely in assembly. Assembly-defined functions must be able to declare:

- Their symbol name and visibility.
- Their calling convention and ABI profile.
- Their parameter and result ABI contract.
- Their stack and register preservation obligations.
- Their unwind behavior, if any.
- Whether they may be called from ordinary INFINITY code or foreign code.

The compiler and linker must not assume that an assembly-defined function follows the default INFINITY calling convention unless its declaration says so.

### 50.4 Register constraints and fixed-register operations

The source language should expose the register-constraint machinery already represented in LIR.

Programmers should be able to express fixed input/output registers, register classes, tied operands, early-clobber behavior, and explicit clobbers through inline assembly and supported intrinsic interfaces. A function may also declare target-specific register-preservation or calling-convention requirements where the ABI supports them.

A general-purpose source variable must not be presented as permanently residing in a physical register unless the compiler can enforce that contract for the complete declared lifetime. Where that cannot be guaranteed, fixed-register use must be scoped to an assembly operation, intrinsic, or explicitly constrained function boundary.

Register constraints are hard requirements when declared as such. Hints about preferred registers may remain advisory. The syntax must distinguish those two cases.

The register allocator must respect all hard fixed-register, tied-operand, early-clobber, implicit-use, and clobber constraints. These source-level facilities must lower into the existing LIR machine operand and register-constraint model.

### 50.5 Target-specific intrinsics

**PROPOSED:** provide both portable intrinsic names for operations with common semantics and target-specific intrinsic namespaces for instructions whose behavior is architecture-specific.

The intrinsic surface should cover available target capabilities, including as applicable:

- Scalar integer and floating-point operations.
- Vector construction, extraction, shuffles, masks, permutations, gathers, and scatters.
- Bit counting, bit scans, rotations, bit reversal, and byte swapping.
- Carry, borrow, overflow, and extended-precision arithmetic operations.
- Fused operations and explicit rounding-mode variants.
- Atomic read-modify-write and fence operations.
- Prefetch and non-temporal memory operations.
- Cache and translation-related instructions exposed by the target ISA.
- Processor identification and supported counter/timestamp operations.
- System-call entry instructions where supported by the target and operating system.
- Other documented target instructions for which the compiler can model operands and effects.

An intrinsic must define its input/output types, target-feature requirements, memory effects, side effects, exception/fault behavior, and legalization behavior. Where a portable equivalent exists, the implementation may provide a fallback. Where no equivalent exists, use on an unsupported target must produce a diagnostic.

The compiler must not silently replace an explicitly requested target instruction with an operation that has observably different semantics. A programmer may request a target-specific implementation and accept its target restriction.

### 50.6 Target-feature requirements and specialization

Functions and declarations should be able to state required target features. Illustrative attribute syntax:

```infinity
@target_features("feature-a", "feature-b")
void SpecializedOperation(...) {
    // Target-specific intrinsic operations.
}
```

The final syntax and feature naming are **OPEN**.

The compiler must validate that a function's required features are compatible with the selected compilation target. It must not emit an unsupported instruction into a baseline code path merely because another function in the same module uses that instruction.

Where the execution model supports runtime feature detection, programmers may explicitly select among separately compiled implementations. Runtime dispatch is an opt-in programming technique; the compiler must not silently add a dispatcher to every function.

### 50.7 Memory and hardware access

The language and core platform interfaces should permit:

- Raw memory-mapped I/O through ordinary pointers or explicitly qualified address-space pointers.
- Explicit volatile loads and stores.
- Explicit atomic accesses with a declared memory order and scope.
- Explicit alignment requirements and aligned storage declarations.
- Explicit prefetch and non-temporal access hints where supported.
- Direct calls to operating-system APIs and supported system-call interfaces.
- External memory supplied by a device, firmware, operating system, or another process where the platform permits it.
- Target-defined address spaces and pointer representations.

The compiler must distinguish ordinary memory operations, volatile operations, atomic operations, compiler barriers, and hardware fences. They are not interchangeable.

A volatile access is an observable access under the language's volatile rules. It is not automatically atomic and does not by itself establish inter-thread synchronization. A compiler barrier constrains compiler transformations as specified; a hardware fence constrains the processor's memory ordering as specified. The exact target instruction and semantics are determined by the selected target profile.

### 50.8 Naked functions, interrupt entries, and custom function boundaries

**PROPOSED:** support target-specific function attributes for low-level entry and exit control, including:

- Naked functions, for which the compiler emits no ordinary prologue or epilogue.
- Interrupt or exception handlers using a target/platform-defined entry ABI.
- Explicit entry-point functions.
- Functions with a declared non-default calling convention.
- Functions with custom section placement or symbol visibility.

A naked function has a restricted implementation contract. The compiler must not create ordinary stack locals, spills, implicit calls, exception paths, or other constructs that require a compiler-generated frame unless a target-specific form explicitly supports them. The function author is responsible for stack state, register preservation, return behavior, and ABI obligations.

An interrupt/exception entry must use a documented target/platform handler ABI. The compiler must not treat an ordinary function as an interrupt handler merely because it is named or annotated as one; the selected entry ABI controls saved state, stack behavior, and return sequence.

### 50.9 Sections, symbols, and linker control

The language should expose declarations for:

- Custom object-file sections.
- Explicit symbol visibility and export/import status.
- Weak and strong symbol definitions where supported.
- Explicit symbol names and linkage names.
- Alignment and placement constraints.
- Retained or linker-discardable data.
- Entry-point selection.
- Linker-script integration or an equivalent target link-configuration mechanism.

Illustrative syntax only:

```infinity
@section(".fast_data")
@aligned(64)
u8 CacheLine[64];

@entry
void KernelEntry() {
    // Platform-defined entry implementation.
}
```

The compiler must validate supported combinations against the object format and ABI profile. It must not invent portable meaning for linker features that are inherently target-specific.

## 51. Explicit optimizer contracts and execution semantics

### 51.1 Governing rule

The optimizer may exploit language-defined semantics, compiler-proven facts, and explicit programmer promises. It must not silently convert an unproven guess into a semantic guarantee.

Every optimization assumption must have an identifiable origin:

1. A normative language rule.
2. A compiler-proven fact.
3. An explicit source-level programmer promise.
4. An explicit build/profile option that changes the permitted semantic model.

The compiler must preserve the distinction among these origins through the IR pipeline.

### 51.2 Aliasing model

Raw pointers may alias. The default semantics must not assume that two pointers to different static types or different parameter names necessarily refer to distinct storage.

**PROPOSED default:** ordinary pointer parameters and pointer values are alias-permissive unless the program supplies an explicit non-aliasing contract or the compiler proves non-aliasing for the relevant accesses.

The language should provide explicit mechanisms for:

- `noalias` parameter or return contracts.
- A `restrict`-style access contract, if adopted, with precisely specified scope.
- Explicit alias scopes for selected memory accesses.
- Explicit type-based aliasing modes for code that chooses to rely on them.
- An unrestricted aliasing mode for low-level code that intentionally accesses storage through different pointer types.

Illustrative syntax only:

```infinity
void Transform(
    @noalias f32* destination,
    const f32* source,
    size count
) {
    // The no-alias promise is a programmer contract.
}
```

The specification must define the exact range and duration of each promise, including interactions with copies, sub-pointers, integer-pointer conversions, calls, globals, and concurrent access. Violating an explicit optimizer promise may be undefined behavior for the affected execution, but the exact rule must be documented and must never be inferred merely from a type declaration.

The compiler must not infer `noalias` from naming conventions, parameter positions, or the fact that a function is written in INFINITY.

### 51.3 Alignment and memory assumptions

Programmers should be able to provide explicit alignment, dereferenceability, non-nullness, address-space, and object-size assumptions where required by an operation or optimization.

The compiler must distinguish a verified fact from a programmer assertion. A false assertion may make the affected execution undefined where the language explicitly defines it as a precondition. An assertion must not be treated as a runtime check unless the programmer requests a checked form.

Alignment declarations on types, fields, globals, stack objects, and parameters must be represented in type/layout or operation metadata as appropriate. They must not silently change the layout of an existing externally visible ABI type.

### 51.4 Explicit assumptions and unreachable states

The language should provide compiler-visible assumption and unreachable facilities.

An assumption states that a predicate is true at the specified program point and may be used by optimization. An unreachable declaration states that control flow cannot legally reach that point under the program's contract.

Illustrative syntax:

```infinity
assume(count <= capacity);

if (mode == KnownMode) {
    ProcessKnownMode();
} else {
    unreachable;
}
```

An assumption is not a bounds check, null check, or runtime validation unless written using a checked facility. The specification must define the consequences of a false assumption and prevent the compiler from treating an ordinary conditional expression as an assumption.

### 51.5 Integer arithmetic semantics

Integer operations must expose their overflow behavior explicitly. The language should provide, at minimum:

- Wrapping arithmetic.
- Checked arithmetic with an explicit success/failure result or specified exception mechanism.
- Saturating arithmetic.
- Arithmetic with a documented no-overflow precondition that the optimizer may exploit.
- Carry/borrow-producing and extended-width arithmetic where supported by the type and target model.

The source syntax may use operators, named operations, type-level modes, or intrinsics. The choice is **OPEN**, but the semantics must be unambiguous.

A build optimization profile must not silently change a wrapping operation into undefined-on-overflow arithmetic or vice versa. The selected behavior must be visible in the source construct, type/operation contract, or an explicitly documented semantic profile.

### 51.6 Floating-point semantics

Floating-point behavior must be selectable at a sufficiently fine granularity to support both strict numerical work and aggressively optimized computation.

The language should distinguish:

- Strict behavior with the specified IEEE format and rounding rules.
- Explicit fused multiply-add and contraction control.
- Reassociation permissions.
- Reciprocal and approximate-operation permissions.
- NaN, infinity, signed-zero, and subnormal assumptions.
- Explicit rounding-mode-sensitive operations.
- Target-specific approximate intrinsics.

A strict function must not receive relaxed floating-point transformations merely because another function or module uses a fast-math mode. Relaxed assumptions must be attached to the relevant scope and represented in the IR.

Illustrative attribute syntax:

```infinity
@fp_contract(off)
f64 StrictCalculation(f64 a, f64 b, f64 c) {
    return a * b + c;
}

@fast_math
f32 ApproximateCalculation(f32 a, f32 b) {
    return a / b;
}
```

The exact attribute vocabulary remains **OPEN**. The behavior of each permission must be specified individually rather than treating `fast_math` as an unexplained switch.

### 51.7 Optimization directives and contracts

The language should support source-level optimization directives at function, loop, declaration, and module scope, including where applicable:

- Inline, no-inline, and required-inline intent.
- Hot and cold execution hints.
- Loop unrolling and loop transformation preferences.
- Vectorization enable/disable directives.
- Reassociation and contraction permissions.
- Function purity/effect summaries when explicitly promised or proven.
- Tail-call requirements or preferences.
- Optimization barriers and compiler barriers.
- Code-size versus execution-speed objectives.

The specification must distinguish:

- **Hard constraints:** the compiler must satisfy them or issue a diagnostic.
- **Semantic promises:** the compiler may rely on them when optimizing.
- **Hints:** the compiler may ignore them when target constraints or profitability disagree.

An `always_inline`-style directive must define what happens when inlining is impossible. A vectorization directive must define whether failure to vectorize is an error or only a missed optimization. Hints must never silently alter program semantics.

### 51.8 Compiler barriers, volatile, and hardware fences

These facilities must remain distinct:

- **Compiler barrier:** restricts compiler motion/reordering according to its declared memory and register effects.
- **Volatile access:** preserves the specified observable access behavior.
- **Atomic operation:** participates in the language's inter-thread memory model.
- **Hardware fence:** emits or otherwise guarantees a processor/platform ordering operation.
- **Assembly memory clobber:** declares assembly effects on memory to the compiler.

No one facility automatically implies all the others.

### 51.9 Concurrent memory semantics

Ordinary memory accesses remain ordinary non-atomic accesses. Atomic operations require explicit use of atomic facilities and an explicit memory order where the operation permits a choice.

The specification must define data races, synchronization, memory scopes where supported, interaction with volatile memory, and the effects of target-specific fences. Low-level concurrency must be expressible without automatically converting ordinary loads and stores into atomic operations.

### 51.10 IR representation of programmer promises

The compiler pipeline must retain provenance for every optimizer-visible promise. SoN and MIR metadata should distinguish compiler-proven facts from source assertions and target facts. LIR must preserve all machine-visible constraints.

A transformation may use a promise only if the promise applies to the operation and control-flow region being transformed. Cloning, inlining, outlining, loop transformations, OSR, and deoptimization must preserve the promise's scope and semantic consequences.

## 52. Runtime independence and execution profiles

### 52.1 Core rule

A language feature must not impose runtime machinery on a program that does not use that feature.

INFINITY should provide the following execution profiles. The final names are **PROPOSED**:

| Profile | Contract |
|---|---|
| `hosted` | Uses a selected operating-system and process ABI. Standard startup and selected runtime facilities may be available. |
| `freestanding` | Does not assume a hosted C runtime, process startup sequence, filesystem, console, or operating-system services. The program supplies or selects its entry and platform facilities. |
| `no-runtime` | Links no mandatory INFINITY language runtime. The program supplies any required entry, allocation, initialization, and platform services itself. |

`no-runtime` means no compulsory INFINITY runtime, not that every operation is guaranteed to compile without helper code. If an operation requires a compiler support routine on a target, the compiler must expose that dependency through ordinary linking and allow the program to supply a compatible implementation where the ABI contract permits.

### 52.2 No compulsory runtime subsystems

The following subsystems must be optional and linked only when required by explicitly used language features or libraries:

- JIT compilation, hotness profiling, OSR, and deoptimization.
- Runtime type descriptors and reflection metadata.
- Dynamic dispatch support and virtual metadata.
- Exception and unwind support beyond the selected ABI's unavoidable requirements.
- Task schedulers and asynchronous runtimes.
- Dynamic loading services.
- Allocation libraries beyond explicitly selected allocation calls.
- Threading and synchronization libraries.
- Module initialization services.

A program using only ordinary statically compiled functions, primitive values, explicit memory operations, and a selected entry ABI should not carry unrelated runtime subsystems.

### 52.3 No hidden allocation or destruction

The language must not silently allocate heap storage, extend object lifetimes, or invoke destruction routines unless the source construct or selected library contract explicitly requests that behavior.

Features that may need storage, including closures, dynamic values, exceptions, coroutines, tasks, and reflection, must document:

- Whether storage is inline, caller-provided, stack-based, or dynamically allocated.
- Whether allocation can fail.
- Which allocator is used or how one is supplied.
- Who controls the storage lifetime.
- Whether cleanup is explicit or opt-in.

The locked manual-memory model remains authoritative. No garbage collector, automatic reference counting, implicit ownership system, or mandatory destructor execution is introduced by this revision.

### 52.4 Initialization and process entry

Hosted and freestanding execution must have separately specified startup behavior.

The language should support explicit entry-point selection and custom startup code. Global and static initialization order, zero-initialization, dynamic initialization, and TLS initialization must be specified per storage class and execution profile.

A freestanding or `no-runtime` program must be able to omit language-generated startup routines and provide the platform-required entry sequence itself. Any module initializer or constructor-like mechanism must be explicitly declared and represented in the link/startup contract.

### 52.5 Standard-library layering

The standard library should be separable into independently selectable layers:

- A minimal core layer with compiler-known primitive and type facilities.
- Memory and allocation interfaces.
- Platform and ABI bindings.
- I/O and operating-system services.
- Threads, atomics, and synchronization.
- Exceptions and error utilities.
- Dynamic reflection and runtime services.
- Tasks, coroutines, and scheduling.

The exact package structure remains **OPEN**. The compiler must not inject a broad standard runtime merely because a source file imports or uses one unrelated core facility.

### 52.6 AOT-only independence

AOT-only mode remains a complete execution mode. It must not require JIT code caches, runtime profiling, OSR, or deoptimization infrastructure. The hybrid AOT/JIT mode remains an explicit deployment choice and may add its own runtime dependencies.

## 53. Advanced compile-time programming and extensibility

### 53.1 Compile-time environment as a programming model

Compile-time execution should support the documented compile-time subset of INFINITY, including loops, recursion, generic calls, compile-time data structures, type inspection, and declaration generation.

The compile-time engine should expose structured compiler information and should not require source-text parsing for ordinary reflection or transformations.

### 53.2 Compile-time type construction

The language should support compile-time creation and transformation of types, including:

- Structs, unions, enums, aliases, and distinct types.
- Function and function-pointer types.
- Generic instantiations and specializations.
- Arrays and aggregate types with compile-time dimensions.
- Qualified and address-space-specific types.
- Types whose representation depends on compile-time target facts where the target contract allows it.

Generated types must participate in ordinary name resolution, layout, ABI classification, diagnostics, reflection, and generic specialization as if they had been declared directly, subject to documented generation provenance.

### 53.3 Higher-kinded and variadic generics

**PROPOSED:** consider higher-kinded type parameters that abstract over type constructors, as well as variadic type parameters and parameter packs.

The specification must define kind checking, substitution, partial application if supported, overload ranking, recursive instantiation, specialization identity, and diagnostic behavior.

Generic abstraction must not require runtime dictionaries or dynamic dispatch when all generic arguments are statically known and monomorphization is selected. Shared generic code or runtime dictionaries may be explicit alternatives where code-size or dynamic behavior justifies them.

### 53.4 Dependent and value-indexed types

**PROPOSED / LATER:** support a bounded dependent-type-inspired system in which types may depend on compile-time values and compile-time predicates.

Potential applications include:

- Arrays and matrices whose dimensions are part of the type.
- Values constrained by compile-time ranges or enumerated constants.
- Type-level arithmetic over dimensions and representation properties.
- Compile-time proof obligations for selected declarations.
- Type construction conditional on compile-time values.

The initial system should be carefully bounded. It must define decidability expectations, normalization, type equality, diagnostic reporting, compile-time resource limits, and specialization caching. It should not claim unrestricted theorem proving or require runtime checks for properties discharged at compile time.

### 53.5 Union and intersection types

**PROPOSED / LATER:** consider union and intersection types as distinct type-system constructs.

A union type represents a value belonging to one of several alternatives. The representation and runtime tagging requirements must be explicit; a union of statically known alternatives should not automatically imply a heap allocation or dynamic object header.

An intersection type represents a value satisfying multiple type/interface constraints. The compiler must specify member lookup, method conflicts, conversion rules, and generic constraint interaction.

These constructs must coexist with nominal identity, structural interfaces, tagged enums, and explicit type erasure without creating ambiguous conversion or overload rules.

### 53.6 Type-level reflection and transformations

Compile-time reflection should expose declarations, types, generic parameters, fields, methods, attributes, layout information, calling-convention information, and supported syntax/IR metadata through versioned structured APIs.

Compile-time transformations may generate declarations and transform syntax trees through documented APIs. The compiler must define expansion order, hygiene, name resolution timing, source provenance, diagnostics, caching, and compatibility/version rules.

### 53.7 Custom compiler transformations and native extensions

The compiler extension interface should allow trusted extensions to participate in documented phases without depending on private C++ object layouts or undocumented compiler pointers.

An extension may, subject to its phase contract:

- Inspect supported semantic and IR objects.
- Register compile-time declarations or language libraries.
- Propose or perform verified transformations.
- Add diagnostics and source provenance.
- Register target intrinsics or lowering implementations through a versioned interface.

The compiler must verify extension-produced IR at the relevant stage boundary. Extensions must not bypass ABI validation, effect ordering, target legality, or IR invariants.

Native extensions are trusted code with the same basic execution trust as other native build tools. Isolation and sandboxing are deployment choices, not mandatory source-language safety semantics.

### 53.8 Compile-time host interaction and reproducibility

Compile-time code may need to read declared build inputs, generated resources, or external tools. Such dependencies must be explicit and recordable by the build system. Reproducible builds should be possible when the project constrains its compile-time inputs.

Compile-time file access, environment access, process execution, and network access are not implicitly granted by the language. Their availability is an implementation/build configuration decision and must be visible in the build contract.

## 54. Expanded type-system capabilities

### 54.1 Type-system objective

The type system should permit powerful abstraction without requiring runtime representation overhead or a single programming style. Compile-time distinctions should be erased after they have served their purpose unless the program explicitly requests runtime representation or metadata.

### 54.2 Const generics and compile-time parameters

Generic declarations should accept both type parameters and compile-time value parameters. Values affecting type identity, layout, overload selection, or generated code must be part of the specialization identity.

```infinity
struct Matrix<T, size Rows, size Columns> {
    T elements[Rows][Columns];
}
```

The compiler must define how values are normalized for identity, which values are valid parameters, and how recursive or excessively large instantiations are diagnosed.

### 54.3 Higher-kinded abstraction

A higher-kinded generic parameter may represent a type constructor rather than only a concrete type. This permits abstractions over containers and other type constructors without requiring object inheritance or runtime dispatch.

The feature remains proposed. The initial implementation may defer it until ordinary generics, constraints, specialization, and associated types have stable semantics.

### 54.4 Variadic generics and parameter packs

Variadic generic parameters should support abstraction over arbitrary type and value parameter sequences. Required capabilities include pack declaration, expansion, forwarding, indexing or structured iteration where valid at compile time, and deterministic overload resolution.

Expansion should occur during semantic analysis or compile-time instantiation and should not imply a runtime container unless the programmer constructs one.

### 54.5 Refinement and value constraints

The type system may support predicates over compile-time values and types. A refinement should be discharged at compile time where its inputs are known. When a property depends on runtime data, the language must make any runtime check explicit rather than silently adding it to an ordinary low-level operation.

The feature must not require a general proof assistant. The compiler may support a bounded, documented set of evaluable predicates and compile-time functions.

### 54.6 Effect descriptions

**PROPOSED:** function types or declarations may optionally describe effects relevant to optimization and composition, such as memory writes, allocation, I/O, exceptions, synchronization, suspension, or foreign calls.

Effect declarations may be compiler-verified, explicitly promised, or inferred within a defined scope. The specification must distinguish those cases. Effect information must not impose runtime dispatch or metadata. It is primarily a compile-time contract for validation and optimization.

### 54.7 Representation independence

Type identity, semantic compatibility, and memory representation remain separate concepts. An advanced type feature must specify whether it affects:

- Compile-time identity only.
- Runtime value representation.
- Memory layout and alignment.
- ABI classification.
- Runtime metadata.
- Dynamic dispatch.

A compile-time abstraction should not gain runtime cost merely because it exists in the type system.

## 55. Explicit-cost and zero-mandatory-overhead policy

### 55.1 General policy

A feature that is not used must not impose its runtime mechanism on a program. The language implementation should follow a pay-for-what-is-used policy, subject to unavoidable ABI or target requirements.

This is a design requirement, not a promise that every possible source abstraction compiles to zero instructions. The exact cost of a feature depends on its semantics, target, and selected implementation.

### 55.2 Dispatch and metadata

Static dispatch is the default where the source semantics permit it. Dynamic dispatch requires an explicitly requested virtual/interface/dynamic mechanism or another documented dynamic feature.

Runtime type metadata is retained only for types and values that require it for reflection, dynamic casts, dynamic dispatch, serialization, or another explicitly selected runtime feature.

### 55.3 Allocation and lifetime

Heap allocation must be explicit or arise from a library/feature contract that explicitly documents the allocation. Closures, tasks, coroutines, dynamic values, and exceptions must identify their storage behavior. The language does not add automatic lifetime extension, garbage collection, or implicit destruction.

### 55.4 Concurrency and scheduling

Ordinary sequential code is not automatically parallelized when doing so could change observable ordering or side effects. Thread creation, task scheduling, synchronization, and asynchronous suspension must follow explicit language constructs or library calls.

The compiler may perform transformations that preserve the source semantics and selected memory model. It must not insert an implicit scheduler into a program that does not use task or parallel facilities.

### 55.5 Runtime feature selection

Runtime subsystems should be modular and linkable by feature dependency. A program using only static dispatch, raw memory, and ordinary functions should not link reflection, exception, task, JIT, or dynamic-loading subsystems unnecessarily.

The build/link process must make unresolved support dependencies explicit. It must not silently pull in the entire runtime as a convenience.

## 56. Revision 0.4 decisions and implementation plan

### 56.1 Decisions required before these features are stable

The following decisions remain open:

**Assembly and machine access**

- Exact inline-assembly grammar and supported dialects.
- Whether external assembly is integrated into the normal module system or supplied as build inputs.
- Exact source syntax for fixed-register requirements and clobbers.
- Initial target-specific intrinsic inventory for the already selected target profiles.
- Exact syntax and restrictions for naked functions and interrupt handlers.
- Custom-section, linker-script, and entry-point declaration syntax.

**Optimizer contracts**

- Default aliasing rules and the exact scope of `noalias`/`restrict` promises.
- Whether type-based aliasing is opt-in, default, or scoped by declaration.
- Exact false-assumption and undefined-behavior rules.
- Integer arithmetic operator and intrinsic syntax.
- Floating-point modes and per-operation permissions.
- Exact distinction between hard optimization constraints and advisory hints.
- Effect declaration syntax and verification policy, if adopted.

**Runtime independence**

- Final names and exact contracts for hosted, freestanding, and no-runtime profiles.
- Global and static initialization behavior under each profile.
- Which compiler helper routines may be supplied by the compiler support library.
- How feature-level runtime dependencies are recorded and linked.
- Exact standard-library layer boundaries.

**Advanced type and compile-time facilities**

- Higher-kinded generic syntax and kind system.
- Variadic generic pack operations.
- The supported dependent-type subset and compile-time proof/predicate model.
- Union and intersection type semantics.
- Effect declaration syntax and verification policy.
- Compiler extension API versioning and transformation contracts.

### 56.2 Implementation dependencies

The implementation should proceed in dependency order:

1. Specify semantic contracts for raw memory, pointer aliasing, integer operations, floating-point modes, and explicit assumptions.
2. Extend the frontend grammar and semantic model for assembly blocks, target intrinsics, target attributes, and function/section attributes.
3. Verify that LogicalIR and HIR preserve source contracts and target-feature requirements.
4. Verify that SoN represents all assembly effects, memory effects, barriers, and programmer promises without confusing them with compiler-proven facts.
5. Extend MIR as needed for target-independent assumptions, arithmetic modes, intrinsic calls, and inline assembly.
6. Extend target descriptions and LIR constraints for fixed registers, special registers, target instructions, and function-entry/exit requirements.
7. Implement hosted/freestanding/no-runtime linking and startup contracts for the existing target profiles.
8. Stabilize ordinary generics and specialization before higher-kinded, variadic, and dependent-type extensions.
9. Extend compile-time reflection and compiler extension APIs after the semantic and IR object models are versioned.

The project owner's control over instruction selection and register allocation remains unchanged. This revision specifies additional input contracts those algorithms must honor; it does not select their algorithms.

### 56.3 Revision 0.4 acceptance criteria

A compiler implementing the corresponding features should eventually demonstrate:

1. Inline assembly with verified input/output constraints, clobbers, effects, and volatility.
2. Assembly-defined functions linked through an explicit ABI contract.
3. Fixed-register and tied-operand constraints that survive through LIR and register allocation.
4. Target-specific intrinsics rejected on unsupported target-feature configurations.
5. Volatile, atomic, compiler-barrier, and hardware-fence operations with distinct semantics.
6. Explicit no-alias, alignment, and assumption contracts represented separately from compiler-proven facts.
7. Wrapping, checked, saturating, and no-overflow arithmetic with unambiguous semantics.
8. Strict and relaxed floating-point modes with correctly scoped optimizer permissions.
9. Hosted, freestanding, and no-mandatory-runtime builds for supported target profiles.
10. A no-runtime program that does not link unrelated JIT, reflection, task, exception, or dynamic-loading services.
11. Compile-time type construction and value-indexed generic specialization within documented resource limits.
12. Deterministic variadic generic expansion and diagnostics, when implemented.
13. Versioned compiler-extension interfaces whose output is verified at stage boundaries.
14. No automatic allocation, destruction, garbage collection, ownership checking, or bounds checking introduced by these additions.

### 56.4 Revision 0.4 design summary

INFINITY's expanded design direction is:

- Full programmer access to inline and external assembly.
- Explicit target-specific intrinsics and register constraints.
- Direct access to supported memory, processor, operating-system, and linker facilities.
- Naked functions, target-specific entry handlers, custom sections, and explicit entry points.
- Programmer-controlled aliasing and optimizer assumptions.
- Explicit integer overflow and floating-point semantics.
- Fine-grained optimization contracts with hard constraints distinguished from hints.
- Separate hosted, freestanding, and no-mandatory-runtime execution profiles.
- No hidden heap allocation, lifetime extension, destruction, runtime metadata, dynamic dispatch, scheduling, or JIT infrastructure unless explicitly required by a selected feature.
- More powerful compile-time type construction, higher-kinded and variadic generics, dependent-type-inspired facilities, and optional effect descriptions.
- Versioned compiler extension points with verified transformations.
- No expansion of heterogeneous-computing scope or backend families in this revision.
- No new performance-inspection or tooling subsystem in this revision.

---

**End of INFINITY Design Document 0.4 baseline**


## Revision 0.5 — Additive capability expansion

**Status:** PROPOSED. Sections 57–61 are additions, not ratified decisions. They do not replace the locked decisions, five-stage IR pipeline, manual memory model, AOT-first execution choices, or owner-controlled backend algorithms. The numbering below is contiguous; it corresponds to the selected proposals for formal verification, real-time execution, observability, advanced types, and targets. The other suggested subsystems are not adopted.

Where section 49.3 or revision 0.4 scope exclusions conflict with these additions, this revision supersedes them only for the capabilities explicitly described below. In particular, performance inspection is now in scope. No GPU, FPGA, distributed runtime, or new heterogeneous execution model is introduced. Target expansion is a separate, proposed workstream. All example syntax is illustrative, not locked.

## 57. Formal verification and proof system

### 57.1 Objective

**PROPOSED:** Provide an optional verification layer for expressing and proving properties of ordinary INFINITY programs. Verification is not a prerequisite for compilation unless explicitly required by the selected build profile. It must not introduce mandatory ownership, lifetime tracking, bounds checks, or runtime metadata.

### 57.2 Contracts

Support preconditions, postconditions, loop invariants, assertions, and explicit proof obligations. A contract may be checked at compile time, checked at runtime, or assumed by the optimizer only when its mode is explicitly selected. A proved fact and a programmer promise must remain distinct.

```infinity
// Illustrative only; syntax remains OPEN.
@verify
 i32 Increment(i32 x)
    requires(x < 2147483647)
    ensures(result == x + 1)
{
    return x + 1;
}
```

The verifier must use the selected integer and floating-point semantics, including overflow and rounding rules. It must not silently interpret machine arithmetic as unbounded mathematical arithmetic. Unproved obligations are reported as unproved, not as false or proven.

### 57.3 Proof infrastructure

**PROPOSED / LATER:** Generate verification conditions for a documented subset of the language. Provide optional SMT solver integration and a versioned interface for external proof assistants such as Lean. Support proof certificates or independently checked proof terms where available. Solver success alone must not be described as independently checked proof.

The verifier must state its trusted computing base, supported theories, resource limits, and treatment of timeouts. Unknown, timeout, unsupported, and counterexample results must be distinguishable. A build requiring proof must fail when a required obligation remains unresolved.

### 57.4 Memory and concurrency

**PROPOSED / LATER:** Support optional reasoning about raw memory, pointer validity, allocation, aliasing, and synchronization. Separation-logic-style assertions may describe disjoint regions without imposing a mandatory ownership discipline. State the model and assumptions for each proof; external calls, inline assembly, and concurrency require explicit contracts or remain opaque.

### 57.5 Compiler transformation validation

Provide an optional translation-validation interface for selected IR transformations. Validate semantic refinement under the applicable IR contracts, including effects, undefined behavior, and target constraints. Record unsupported transformations as unverified. This does not require replacing the existing optimizer or selecting backend algorithms.

### 57.6 Acceptance criteria

Demonstrate contract checking, a loop invariant, a failed proof with a counterexample where available, and a proof-required build rejecting an unresolved obligation. A normal no-runtime build must not link a solver or proof runtime.

## 58. Deterministic and real-time execution

### 58.1 Profile

**PROPOSED:** Add an opt-in real-time profile layered on existing target and execution profiles. Specify which features are permitted, restricted, or require explicit certification. Ordinary programs retain their existing semantics.

### 58.2 Resource contracts

Allow declarations of stack budgets, allocation policy, bounded loops, blocking behavior, and timing requirements. Distinguish statically proven bounds, target-specific estimates, and measured observations. A timing estimate is not a guaranteed worst-case execution time.

### 58.3 Scheduling and memory

Provide optional fixed-priority and deadline-based scheduling interfaces, explicit task priorities, bounded queues, and caller-provided storage. Scheduling policies and synchronization must be selected explicitly. A static-allocation profile must reject or report disallowed dynamic allocation and unresolved external effects.

### 58.4 Analysis

Support target-specific analysis of worst-case execution time, interrupt latency, stack use, and schedulability where sufficient hardware and workload models exist. State assumptions about caches, interrupts, preemption, and shared resources. Unsupported targets must report unknown rather than claim a bound.

### 58.5 Acceptance criteria

Demonstrate a freestanding task with a declared stack budget and no dynamic allocation, a schedulability report with explicit assumptions, and rejection or diagnosis of an unbounded operation under a strict profile.

## 59. Compiler observability and performance analysis

### 59.1 Inspection

**PROPOSED:** Provide opt-in inspection of all five existing IR stages, source-to-IR provenance, optimization pass reports, machine-code disassembly, layout reports, and register-allocation diagnostics. Inspection must not change program semantics or require a runtime dependency in the produced binary.

### 59.2 Optimization explanations

Report why an optimization was applied or rejected, including relevant aliasing, target, cost-model, and semantic constraints. Distinguish a legality failure from a profitability decision. Suggestions must not claim that an unverified programmer promise is true.

### 59.3 Profiling

Provide optional integration with sampling profilers, hardware performance counters, and target-specific tracing. Support AOT/JIT comparison where hybrid execution is enabled. Report measurement conditions, sampling limitations, and overhead. Instrumentation must be explicitly enabled.

### 59.4 Machine-readable output

Expose versioned structured reports for build systems, IDEs, and regression tests. Include build identity, target profile, source locations, and relevant pass identifiers. Keep report formats separate from language semantics.

### 59.5 Acceptance criteria

Demonstrate a rejected vectorization report, source-to-machine-code mapping, and a reproducible optimization report. Normal builds must not require profiling infrastructure.

## 60. Advanced type-system extensions

### 60.1 Scope

**PROPOSED / LATER:** Extend the existing generic, refinement, and effect facilities rather than replacing them. All additions must preserve representation independence and explicit runtime costs.

### 60.2 Effect polymorphism

Allow generic functions to abstract over the effects of their arguments. Define effect inference, subtyping or inclusion, composition, and interaction with foreign calls. Distinguish verified effects from declared promises. No runtime effect metadata is required unless requested.

### 60.3 Protocol and session types

Provide optional state-indexed types for legal protocol transitions and communication sequences. Define how transitions compose, how aliases affect state, and how raw-pointer or foreign operations invalidate knowledge. These facilities must not impose a global ownership model.

### 60.4 Units of measure

Support compile-time dimensional analysis, unit conversion, and unit algebra. Define representation, conversion factors, numeric overflow, and the treatment of affine units. Units may be erased when their semantics permit it; explicit conversions must preserve numeric semantics.

### 60.5 Algebraic effects

**PROPOSED / LATER:** Investigate composable effect handlers with explicit control-flow and storage contracts. Specify resumptions, handler scope, reentrancy, allocation, and interaction with exceptions and coroutines before adoption. Effect handlers must not silently introduce a scheduler or heap allocation.

### 60.6 Type-level proofs

Integrate bounded proof obligations with existing value-indexed types and section 57. Define normalization, termination limits, equality, and diagnostics. Preserve an escape to ordinary unrefined types without claiming properties that have not been established.

### 60.7 Acceptance criteria

Demonstrate effect-polymorphic composition, rejection of incompatible units, a legal and illegal protocol transition, and a type-level property discharged at compile time. Verify that erased distinctions add no mandatory runtime metadata.

## 61. Extended target ecosystem

### 61.1 Target policy

**PROPOSED:** Expand target coverage through the existing target-profile, ABI, data-layout, and backend interfaces. Do not replace the five-stage pipeline or mandate any particular instruction-selection or register-allocation algorithm.

### 61.2 Candidate targets

Prioritize RISC-V, WebAssembly, and additional embedded ARM profiles, subject to implementation capacity. Each target must specify supported ISA features, ABI, object format, data layout, memory model, startup, linking, and unsupported operations. A target name alone does not imply full feature support.

### 61.3 WebAssembly

Define a WebAssembly execution profile, host imports and exports, linear memory, pointer representation, and feature detection. Document differences from native pointers and platform services. Do not imply that native assembly, interrupts, or arbitrary address spaces are portable to this target.

### 61.4 Embedded targets

Provide target-specific entry and interrupt ABIs, linker integration, memory maps, and freestanding support where applicable. Expose platform support routines explicitly. Test startup and layout on supported hardware or documented emulators.

### 61.5 Conformance

Each target profile must have ABI and layout tests, code-generation tests, interoperability tests where applicable, and a published feature matrix. Unsupported features must be diagnosed rather than silently emulated with undocumented semantics.

### 61.6 Acceptance criteria

Compile and execute representative programs on each claimed target, validate ABI boundaries against independent toolchains where possible, and demonstrate a no-runtime build on a suitable freestanding target.

## 62. Revision 0.5 implementation and decisions

**OPEN:** Contract syntax and proof semantics; trusted solver interfaces; timing models and supported real-time targets; report schemas; effect and protocol semantics; target priorities and conformance criteria.

Implement in dependency order: stabilize core semantics and target contracts; add observability and conformance tests; introduce bounded contract verification; extend type-level reasoning; then implement target-specific real-time analysis. External proof tools and advanced effect handlers remain optional.

No feature in this revision changes the locked manual-memory model or makes a runtime subsystem mandatory. Each proposal requires explicit ratification before it becomes a stable language guarantee.

---

**End of INFINITY Design Document 0.5 (proposed additive revision)**
