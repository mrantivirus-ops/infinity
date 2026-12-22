# IC23-PX
# THE PERFORMANCE-FIRST C++23 ENGINEERING STANDARD

**Edition:** 5.1  
**Classification:** Mandatory engineering specification  
**Language:** ISO C++23, with explicitly declared target-specific extensions where justified  
**Primary objective:** Minimize execution cost for a declared workload on a declared hardware target.  
**Secondary objectives:** Correctness, memory safety, numerical integrity, security, bounded resource use, reproducibility, and maintainability.  
**Execution model:** Ahead-of-time compiled native machine code.  
**Enforcement:** Mandatory for production components.

---

# 0. FUNDAMENTAL PHILOSOPHY

IC23-PX is a performance engineering standard, not a collection of stylistic preferences. Its purpose is to produce the fastest correct implementation for a defined workload and target machine.

Performance is determined by the executable and its behavior on hardware. Source-code appearance, abstraction count, benchmark anecdotes, and assumptions about compiler behavior are not performance evidence.

The standard prioritizes:

1. Correct algorithm and computational formulation.
2. Minimal data movement and optimal data representation.
3. Short dependency chains and effective instruction-level parallelism.
4. Effective use of registers, caches, TLBs, and memory bandwidth.
5. Appropriate SIMD and target instruction-set utilization.
6. Minimal branch, allocation, synchronization, and dispatch overhead.
7. Controlled code size, startup cost, and operating-system interaction.
8. Reproducible measurement and regression prevention.

Correctness and security are hard constraints. Undefined behavior, data races, invalid object lifetimes, or security defects are never optimization techniques.

## 0.1 Define what is being optimized

A project MUST declare its primary performance objective. These objectives are not interchangeable:

| Objective | Primary measurements | Typical concern |
|---|---|---|
| Minimum latency | cycles/op, p50, p95, p99, worst-case bound where required | Critical path and jitter |
| Maximum throughput | operations/s, bytes/s, jobs/s | Parallel efficiency and resource saturation |
| Real-time behavior | deadline-miss rate, worst-case execution time, jitter | Bounded execution and interference |
| Startup performance | process start-to-ready, initialization time, page faults | Initialization and loading |
| Memory efficiency | peak resident memory, bytes/op, bandwidth | Working-set size and locality |
| Energy efficiency | joules/op, performance/W | Work completed per unit energy |
| Binary efficiency | executable size, loaded pages, instruction-cache footprint | Deployment and front-end pressure |

A project MAY declare secondary objectives and hard resource limits. It MUST NOT claim to maximize mutually competing objectives without defining their trade-off.

## 0.2 Target contract

Every release configuration MUST identify:

- CPU architecture and minimum instruction-set level.
- Target microarchitecture or supported microarchitecture family.
- Operating system and ABI.
- Compiler, linker, standard library, and their exact versions.
- Relevant memory, alignment, page-size, and NUMA assumptions.
- Workload types, representative input sizes, and input distributions.
- Required latency, throughput, memory, startup, or energy targets.
- Numerical accuracy and determinism requirements.
- Whether the binary is target-specific or intended for multiple machines.

There is no meaningful claim of “fastest” without a target and workload.

## 0.3 Rule classifications

| Classification | Meaning |
|---|---|
| REQUIRED | Mandatory for every applicable production component. |
| BANNED | Prohibited in the declared production configuration. |
| RESTRICTED | Requires explicit technical justification and measured evidence. |
| PREFERRED | Default when it is appropriate for the workload. |
| OPTIONAL | Permitted but not required. |

A rule may not be bypassed through undocumented flags, macros, generated code, dependencies, or deployment settings.

---

# PART I — EXECUTION MODEL

# 1. NATIVE AHEAD-OF-TIME EXECUTION

## 1.1 AOT is mandatory

Production code MUST be compiled ahead of time into native machine code for the declared target.

The following are BANNED in the production execution path:

- Just-in-time compilation.
- Runtime compilation of application code.
- Runtime machine-code generation.
- Runtime code specialization or recompilation.
- Bytecode interpretation for performance-critical application logic.
- A virtual machine used to execute application logic.
- Dynamic binary translation.
- Runtime optimizer or adaptive compiler services.
- Runtime loading of generated executable code.
- A network service required to compile, optimize, or specialize the running program.

AOT compilation, link-time optimization, profile-guided optimization, post-link optimization, static code generation, and compile-time evaluation are permitted. They occur before the resulting executable is deployed and run.

## 1.2 Mandatory offline formal verification; no solver in compilation or execution

For this standard, **SMT** means *Satisfiability Modulo Theories*. SMT solving, Lean 4, HOL4, and the other formal-verification requirements in Part XX remain MANDATORY. Their required responsibilities, proof obligations, independence requirements, evidence, and release-gate status are preserved from Edition 4.0.

The formal-verification toolchain MUST operate as a separate, offline engineering and certification workflow. It MUST NOT be invoked by the compiler or linker, embedded as a compiler phase, required to perform an ordinary C++ compilation, or run as part of application startup or production execution. The build and link process produces the candidate native artifacts; the separate verification workflow consumes the declared source, formal specifications, build manifest, and exact candidate artifacts to establish the required proofs and source-to-executable correspondence.

The following are BANNED in the compilation process and in the deployed production execution path:

- Invoking Z3 or another SMT solver from the compiler, linker, or application.
- Running Lean 4, HOL4, or another theorem prover as a compiler or linker phase.
- Requiring a proof assistant or SMT solver to compile an ordinary translation unit or link a binary.
- Linking a proof assistant or SMT solver into the production executable.
- Starting a solver, theorem prover, proof checker, or proof-search process from the production application.
- Runtime generation and solving of verification conditions.
- Runtime proof search, theorem proving, or constraint solving used to decide ordinary program behavior.
- Requiring the deployed executable to contact an online or remote proof or solver service.

The separate formal-verification workflow MUST still complete successfully before a production release can be certified. A missing, incomplete, stale, inconclusive, or failed proof blocks certification under Part XX. Separating formal verification from compilation does not make formal verification optional, reduce its scope, or waive any tool requirement.

A compiler MAY perform ordinary compile-time semantic analysis, constant evaluation, type checking, and optimization. These are compiler operations, not the mandatory formal-verification workflow described in Part XX.

**Terminology note:** CPU simultaneous multithreading is a separate hardware feature and is not what “SMT solver” means in this section. CPU topology and SMT sibling usage are governed by the target and benchmark profile in Part VII.

## 1.3 No hidden runtime machinery

Production behavior MUST NOT depend on:

- Background compilation threads.
- Adaptive optimization daemons.
- Runtime profiling that triggers recompilation.
- Remote configuration that changes generated machine code.
- An external service that selects or builds executable code.

Ordinary operating-system services, dynamic linking, memory management, I/O, and explicitly declared application services remain permitted when required by the product. Their costs MUST be measured when material.

## 1.4 Startup and initialization

Startup work MUST be minimized and documented.

- Perform invariant initialization before latency-critical operation where feasible.
- Avoid unnecessary static initialization and dynamic initialization order dependencies.
- Avoid repeated capability discovery.
- Avoid loading unused libraries and large unused data sections.
- Avoid first-use allocation or one-time compilation in latency-critical paths.
- Precompute immutable tables at build time when doing so reduces total deployment or execution cost and does not create an excessive binary or cache footprint.
- Measure cold-start and warm-start behavior separately.

## 1.5 Linking policy

Static linking is PREFERRED when it improves startup predictability, deployment reliability, or hot-path performance without unacceptable binary-size or security-update costs.

Dynamic linking is ALLOWED when its deployment, update, memory-sharing, or binary-size benefits justify its costs. Dynamic symbol lookup, lazy binding, relocation work, and library initialization MUST NOT occur unexpectedly in latency-critical paths.

---

# PART II — TARGET-SPECIFIC COMPILATION

# 2. HARDWARE TARGETING

## 2.1 Performance builds target real hardware

A high-performance release MUST be compiled for a declared architecture and instruction-set level. A lowest-common-denominator binary is not mandatory.

The project SHOULD produce separate target-specific binaries when doing so yields better code than a single general-purpose binary.

Architecture-specific instructions and compiler extensions are ALLOWED when:

- The deployment target guarantees support.
- The build identifies the required instruction set.
- The generated binary cannot accidentally execute on an unsupported target.
- Correctness and numerical behavior are validated.
- The specialization has a credible performance purpose.

## 2.2 Portable builds are separate products

A portable baseline MAY be provided for compatibility. It MUST NOT impose code-generation restrictions on a target-specific performance build.

The portable implementation MUST NOT be included in a performance binary merely to satisfy a theoretical portability objective when it increases code size, dispatch cost, or maintenance complexity without serving an actual deployment requirement.

## 2.3 Runtime dispatch

Runtime dispatch is RESTRICTED to products that genuinely need one binary to support multiple hardware targets.

When required:

- Detect capabilities once during initialization.
- Select the implementation once per process, module, or coarse-grained operation.
- Keep feature detection and dispatch out of inner loops.
- Avoid indirect calls in hot paths when compile-time specialization or direct selection is possible.
- Verify that every selected implementation is supported by the executing CPU and operating system.

Separate target-specific binaries are PREFERRED when deployment permits them.

## 2.4 Target configuration is explicit

Build configuration MAY specify the target microarchitecture, ISA extensions, vector width, ABI, alignment guarantees, and operating-system interfaces. These values MUST describe the actual deployment contract.

The following are BANNED:

- Treating one machine's core count as universal.
- Treating one cache size or cache-line size as universal.
- Assuming a specific frequency or turbo state.
- Assuming all CPUs implement the same vector instruction set.
- Assuming NUMA topology is identical across deployments.
- Treating a build-host property as a deployment guarantee without an explicit target contract.

## 2.5 Hardware capability degradation

A high-performance target-specific binary may require its declared hardware features. A separate portable build may provide broader compatibility.

A performance binary MUST fail safely or be rejected by deployment validation when its required CPU features are unavailable. It MUST NOT silently execute unsupported instructions.

---

# PART III — ALGORITHMS AND COMPUTATIONAL WORK

# 3. ALGORITHMIC OPTIMALITY

## 3.1 Algorithm selection precedes micro-optimization

The first optimization question is whether the program performs the minimum necessary work.

Every significant algorithm MUST document:

- Best-, average-, and worst-case time complexity, where meaningful.
- Auxiliary space complexity.
- Allocation behavior.
- Input size and distribution assumptions.
- Data-dependent worst cases.
- Parallelization cost and scalability, where applicable.
- Numerical or semantic constraints.

An algorithm with inferior asymptotic complexity MUST NOT be used when a better algorithm is practical for the declared workload and input domain.

## 3.2 Work elimination

The following are BANNED when safely avoidable:

- Recomputing invariant expressions.
- Repeating identical lookups.
- Revalidating immutable data on every access.
- Reconstructing unchanged objects.
- Sorting unchanged data.
- Performing redundant conversions.
- Creating intermediate collections that can be eliminated.
- Repeatedly traversing data when a suitable index or representation is better.
- Performing work for results that are never observed.
- Processing more data than the specified result requires.

Memoization and caching are ALLOWED only when cache lookup, storage, invalidation, memory use, and contention cost less than the work they eliminate.

## 3.3 Workload-dependent algorithms

A theoretically superior algorithm is not automatically faster for every input size. Algorithm selection MUST account for real input distributions, fixed costs, cache behavior, branch behavior, memory bandwidth, and parallelization overhead.

A size-based algorithm switch is ALLOWED when:

- The crossover is established by repeatable benchmarks or an adequate cost model.
- The threshold is derived from actual workload and target data.
- The dispatch cost is lower than the benefit.
- Boundary behavior is tested.

## 3.4 Hot-path definition

Every performance-sensitive component MUST identify its hot paths using representative profiling or a justified workload model.

Hot paths MUST be analyzed for:

- Cycles per operation.
- Instructions per operation.
- Dependency-chain length.
- Cache and TLB behavior.
- Branch behavior.
- Allocation and memory traffic.
- Vectorization.
- Call and dispatch overhead.
- Contention and synchronization.

Optimization effort SHOULD be prioritized by measured contribution to total runtime, not by source-code size or visual complexity.

---

# PART IV — MEMORY AND DATA REPRESENTATION

# 4. MEMORY PERFORMANCE

## 4.1 Data layout follows access patterns

Every significant data structure MUST be evaluated against its actual access pattern.

Candidate layouts include:

- Array of Structures (AoS).
- Structure of Arrays (SoA).
- Array of Structures of Arrays (AoSoA).
- Packed or bit-oriented representations.
- Contiguous arrays.
- Segmented arrays.
- Sparse representations.
- Compressed representations.

The selected layout SHOULD minimize bytes transferred per useful operation, pointer chasing, cache-line waste, TLB pressure, and conversion cost.

No layout is universally optimal. The choice must be justified by the operations performed on the data.

## 4.2 Allocation policy

Every allocation in a hot path MUST be justified.

PREFERRED:

- Allocate once and reuse storage.
- Reserve known or defensible capacity.
- Use contiguous storage for dense iteration.
- Use object pools or arenas when lifetime patterns justify them.
- Batch allocations when individual allocation overhead is material.
- Keep allocation metadata and allocator synchronization out of hot paths.

BANNED when avoidable:

- Per-element heap allocation for dense data.
- Repeated growth and reallocation in steady-state operation.
- Temporary heap objects created on every call.
- Unbounded container growth.
- Allocation/deallocation churn.
- Allocator calls while holding unrelated locks.

Custom allocators are RESTRICTED. They require measurements showing improvement over the platform allocator for the real allocation pattern.

## 4.3 Ownership and lifetime

RAII and explicit ownership are REQUIRED.

- Prefer exclusive ownership.
- Use non-owning pointers, references, spans, and views only with explicit lifetime guarantees.
- Use shared ownership only when shared lifetime is genuinely required.
- Avoid reference-count traffic in hot paths when ownership can be statically structured.
- Avoid hidden allocations and copies in constructors, destructors, conversions, and callbacks.
- Ensure object layout and destruction behavior are understood for performance-critical types.

Raw pointers are ALLOWED for non-owning access when bounds, lifetime, aliasing, and ownership are clear.

## 4.4 Copies and moves

Unnecessary copies are BANNED. Moves MUST NOT be assumed free: their cost depends on the type and operation.

The implementation SHOULD pass small scalar values directly, borrow large read-only data when lifetime permits, move owned resources when transfer is required, and avoid redundant materialization of views and ranges.

## 4.5 Cache and TLB behavior

Performance-sensitive structures MUST consider:

- Spatial and temporal locality.
- Cache-line utilization.
- Working-set size.
- Cache capacity and associativity effects.
- TLB reach and page-walk cost.
- Page size and page placement.
- False sharing.
- Memory-level parallelism.
- Hardware prefetch behavior.

Manual cache blocking, alignment, padding, software prefetching, huge pages, and non-temporal access are RESTRICTED to measured cases.

## 4.6 NUMA

NUMA-aware allocation and execution are REQUIRED only on targets where remote memory access materially affects the workload.

On applicable systems, evaluate first-touch placement, local allocation, thread affinity, data partitioning, cross-node traffic, and work migration. A NUMA optimization MUST NOT be added solely because the deployment machine has multiple sockets.

## 4.7 Memory budget

Production components MUST define or measure relevant resource behavior:

- Peak resident memory.
- Steady-state resident memory.
- Allocation count and allocated bytes.
- Reallocation count.
- Per-operation allocation cost.
- Working-set size for hot data.
- Major structure sizes.

Resource bounds MUST be enforced where exhaustion could compromise correctness or availability.

---

# PART V — INSTRUCTION-LEVEL AND MACHINE-CODE OPTIMIZATION

# 5. GENERATED CODE IS THE AUTHORITY

## 5.1 Machine-code inspection

For every critical hot path, the project MUST be able to inspect the generated assembly or machine code.

When performance is material, review:

- Dynamic instruction count.
- Dependency chains and critical path.
- Register allocation and spills.
- Loads, stores, and redundant memory traffic.
- Branches and predicted/unpredicted control flow.
- Vector instruction selection and lane utilization.
- Address-generation overhead.
- Call, return, and indirect-dispatch overhead.
- Instruction-cache footprint.
- Alignment and loop structure.

The compiler's optimization report SHOULD be retained for code expected to vectorize, inline, or undergo a specific transformation.

## 5.2 SIMD

SIMD is PREFERRED when the workload has sufficient data parallelism and the generated implementation is faster.

Target-specific implementations MAY use SSE, AVX, AVX2, AVX-512, NEON, SVE, or other supported ISA extensions.

Requirements:

- The exact required ISA must be part of the target contract.
- Scalar tails and alignment behavior must be correct where applicable.
- Vectorization must preserve the declared numerical semantics.
- Register pressure and memory bandwidth must be considered.
- Wider vectors must not be assumed faster in every workload.
- Auto-vectorization failure in an important loop MUST be investigated.

Intrinsics are ALLOWED when they improve control over generated instructions and deliver measured benefit. Inline assembly is RESTRICTED to cases where intrinsics and ordinary C++ cannot express the required operation or code generation.

## 5.3 Instruction-level parallelism

Hot paths SHOULD expose independent work when doing so shortens the critical dependency chain without increasing total cost excessively.

Review:

- Serial dependency chains.
- Loop-carried dependencies.
- Accumulator count.
- Independent loads.
- Scheduling opportunities.
- Register pressure.
- Latency hiding.

Unrolling and multiple accumulators are ALLOWED when measured. Excessive unrolling, code growth, spills, and instruction-cache pressure are BANNED when they erase the gain.

## 5.4 Branches

Branchless code is not automatically faster.

Branch structure MUST be evaluated against input predictability, misprediction cost, speculative execution behavior, and code size.

Use branchless transformations only when they improve the target workload or are required for another declared property.

## 5.5 Inlining and abstraction

Inlining is a code-generation decision, not a style preference.

- Allow the compiler to make ordinary inlining decisions by default.
- Force inlining only with evidence from generated code and benchmarks.
- Avoid forced inlining that increases instruction-cache pressure or register spills.
- Avoid abstractions that introduce runtime dispatch, allocation, indirection, or copies in hot paths.
- Prefer zero-overhead abstractions when generated code is equivalent to the direct implementation.
- Do not duplicate large code bodies solely to remove a call unless the measured result justifies code growth.

Virtual dispatch, type erasure, `std::function`, and indirect calls are ALLOWED when appropriate, but RESTRICTED in very hot paths where a direct or statically selected implementation is viable.

## 5.6 Prefetching and alignment

Manual prefetching and special alignment MUST be supported by measurements on the declared target. Incorrect prefetch distance, excessive alignment padding, and cache pollution can make performance worse.

The project MUST NOT treat cache-line size or preferred alignment as universal hardware constants.

## 5.7 No source-level superstition

The following claims are not accepted without generated-code and performance evidence:

- “Branchless is always faster.”
- “A table lookup is always faster than a branch.”
- “A hand-written loop is always faster than an algorithm.”
- “Inlining always improves speed.”
- “SIMD always improves speed.”
- “Fewer lines of code means fewer instructions.”
- “A custom allocator is always faster.”
- “Lock-free is always faster than locking.”

---

# PART VI — CONCURRENCY AND PARALLELISM

# 6. PARALLELISM MUST PAY FOR ITSELF

## 6.1 Serial baseline first

Every parallel implementation MUST have a correct serial cost model. Parallel execution is not automatically faster.

The project MUST include:

- Work granularity.
- Scheduling overhead.
- Synchronization cost.
- Data partitioning cost.
- Cache and memory contention.
- Scaling efficiency.
- Oversubscription behavior.

Parallelism is justified only when its net benefit is demonstrated for the declared workload.

## 6.2 No automatic parallelization by default

Unrequested background workers, hidden task systems, implicit parallel loops, and uncontrolled thread creation are BANNED.

The number of workers and the partitioning policy MUST be explicit or derived once from a validated deployment configuration.

A serial fast path SHOULD be used for workloads too small to amortize parallel overhead.

## 6.3 Thread creation and pools

Repeated thread creation in a hot or frequently called path is BANNED when a reusable execution model is suitable.

A thread pool is OPTIONAL, not mandatory. It is useful only when task reuse offsets queueing, wake-up, synchronization, and cache costs.

A pool MUST define:

- Worker count policy.
- Queue capacity and saturation behavior.
- Task granularity.
- Shutdown and cancellation semantics.
- Affinity policy where relevant.
- Back-pressure behavior.
- Ownership of submitted work.

## 6.4 Synchronization

Synchronization MUST be minimized without weakening correctness.

- Prefer ownership partitioning and immutable data where practical.
- Avoid shared mutable state in hot loops.
- Batch updates to reduce synchronization frequency.
- Use atomics only with a proven memory-ordering requirement.
- Use the weakest correct memory order, not the weakest imaginable one.
- Avoid contended global counters and shared allocator locks.
- Pad independently updated hot state when false sharing is measured.
- Prove lock ordering and shutdown behavior.

Lock-free algorithms are RESTRICTED. They require a correctness argument, reclamation strategy, and measured advantage over a simpler synchronized implementation.

## 6.5 CPU affinity and topology

Affinity is OPTIONAL and workload-dependent. When affinity materially improves latency, cache locality, or NUMA placement, the deployment profile SHOULD specify it.

The benchmark profile MUST record:

- Logical CPU topology.
- Physical core count.
- SMT sibling relationships, if present.
- Affinity and pinning policy.
- NUMA topology.
- Whether CPU SMT was enabled or disabled during the run.

CPU simultaneous multithreading MUST be benchmarked as a hardware configuration, not assumed to be universally beneficial or harmful. For latency-sensitive profiles, compare one worker per physical core with SMT siblings available and unavailable. The selected deployment policy MUST be stated explicitly.

## 6.6 Parallel correctness

Data races, deadlocks, livelocks, lost wakeups, invalid memory ordering, unbounded queues, uncontrolled cancellation, and resource leaks are BANNED.

Parallel algorithms MUST specify their consistency and determinism requirements. Floating-point reductions MUST define permitted variation or use a reproducible reduction strategy.

## 6.7 NUMA and distributed execution

NUMA tuning MAY be used on declared multi-node memory systems.

Distributed execution, MPI, network coordination, and cluster scheduling are OPTIONAL product architectures. They are not part of the default performance profile. They MUST be used only when the workload's computation-to-communication ratio justifies them.

A network call, serialization step, or remote solver MUST NOT be introduced into a local hot path.

---

# PART VII — NUMERICAL PERFORMANCE AND SEMANTICS

# 7. NUMERICAL CONTRACTS

## 7.1 Numerical behavior is specified

Every numerical component MUST declare:

- Required precision.
- Allowed error or tolerance.
- Rounding requirements.
- NaN and infinity behavior.
- Signed-zero requirements where relevant.
- Overflow and underflow behavior.
- Subnormal handling requirements.
- Determinism and reproducibility requirements.
- Whether fused multiply-add and reassociation are permitted.

## 7.2 Fast floating-point modes

Relaxed floating-point optimization MAY be used only when the component's numerical contract explicitly permits the transformations.

Compiler options such as `-ffast-math`, `-Ofast`, and equivalent relaxed modes MUST NOT be enabled globally without a project-wide numerical contract.

A component with a tolerance-based contract MAY use reassociation, reciprocal approximations, fused operations, vector reductions, and other faster transformations when accuracy is measured and validated against its specification.

## 7.3 Integer arithmetic

Signed integer overflow, invalid shifts, division by zero, and out-of-range conversions MUST NOT be relied upon.

Potentially overflowing operations MUST be proven safe, checked, or expressed using a representation with defined semantics appropriate to the operation.

## 7.4 Determinism

Bitwise determinism, deterministic ordering, and tolerance-based numerical reproducibility are separate requirements. A project MUST state which is required.

Maximum throughput MAY permit nondeterministic scheduling and reduction order only when the external contract permits the resulting behavior.

---

# PART VIII — C++23 FEATURE AND LIBRARY POLICY

# 8. USE THE LANGUAGE WITHOUT PAYING UNNECESSARY RUNTIME COST

No C++ feature is automatically fast or slow. Its generated behavior under the selected compiler and target determines its cost.

## 8.1 Core language

| Feature | Policy | Performance conditions |
|---|---|---|
| Classes and structs | REQUIRED where they clarify representation | Keep layout and invariants explicit. |
| Templates | PREFERRED for compile-time specialization | Control instantiation and code growth. |
| Concepts | PREFERRED | Constrain interfaces without runtime cost. |
| `constexpr` | PREFERRED | Use when evaluation can occur at compile time. |
| `consteval` | ALLOWED | Compile-time-only operations. |
| `constinit` | ALLOWED | Static initialization control. |
| `const` | PREFERRED | Express immutability; do not assume it alone improves speed. |
| Virtual functions | RESTRICTED in hot paths | Evaluate dispatch and devirtualization. |
| Inheritance | RESTRICTED | Prefer explicit layout and composition where suitable. |
| Exceptions | ALLOWED | Define failure policy and measure exceptional-path needs. |
| RTTI | ALLOWED | Avoid unnecessary dynamic type queries in hot paths. |
| Coroutines | RESTRICTED | Frame allocation and resume overhead must be understood. |
| Lambdas | ALLOWED | Avoid costly captures and type erasure when unnecessary. |
| `thread_local` | RESTRICTED | Account for access and initialization costs. |
| Inline assembly | RESTRICTED | Require evidence and ABI/compiler review. |
| `volatile` | RESTRICTED | Hardware or specified external-interface use only. |
| `goto` | RESTRICTED | Only when it materially improves generated control flow and remains clear; never use it to evade initialization or lifetime rules. |

## 8.2 Standard library

| Facility | Policy | Notes |
|---|---|---|
| `std::array` | PREFERRED | Fixed-size contiguous storage. |
| `std::vector` | PREFERRED | Dynamic contiguous storage; reserve when justified. |
| `std::string` | PREFERRED | Owned text; account for allocation and encoding work. |
| `std::string_view` | PREFERRED | Borrowed text with valid lifetime. |
| `std::span` | PREFERRED | Borrowed contiguous range. |
| `std::mdspan` | PREFERRED where suitable | Explicit multidimensional view and layout. |
| `std::expected` | PREFERRED for explicit recoverable errors | Measure only if it appears in a hot path. |
| `std::optional` | ALLOWED | Use for genuine optional state. |
| `std::variant` | ALLOWED | Prefer explicit alternatives over unnecessary heap polymorphism. |
| `std::unique_ptr` | ALLOWED | Exclusive ownership. |
| `std::shared_ptr` | RESTRICTED | Reference-count and control-block costs must be justified. |
| `std::pmr` | ALLOWED | Use with a measured memory-resource strategy. |
| `std::unordered_map` | ALLOWED | Evaluate hash cost, load factor, locality, and allocation. |
| `std::map` | RESTRICTED | Node and pointer-chasing costs must be justified. |
| `std::flat_map` / `std::flat_set` | PREFERRED when access patterns fit | Contiguous representation; account for update costs. |
| `std::list` / `std::forward_list` | RESTRICTED | Require a concrete need for node stability or operations. |
| `std::deque` | ALLOWED | Use when segmented storage is appropriate. |
| `std::vector<bool>` | RESTRICTED | Proxy semantics and packed access must be justified. |
| `std::bitset` | ALLOWED | Fixed-size bit storage. |
| `std::function` | RESTRICTED in hot paths | Type erasure and possible allocation. |
| `std::move_only_function` | RESTRICTED in hot paths | Type erasure costs still apply. |
| `std::regex` | RESTRICTED | Construction and matching costs can be substantial. |
| `std::format` / `std::print` | ALLOWED | Keep formatting and I/O outside hot computational paths. |
| `std::filesystem` | ALLOWED | Not for repeated hot-path path processing without evidence. |
| `std::execution` | RESTRICTED | Backend and scheduling behavior must be known. |
| `std::async` | RESTRICTED | Launch and scheduling policy must be understood. |
| `std::future` | RESTRICTED | Synchronization and shared-state costs must be justified. |
| `std::mutex` | ALLOWED | Use when required and contention is understood. |
| `std::atomic` | ALLOWED | Correct memory ordering is mandatory. |

## 8.3 Compile-time work

Compile-time computation is PREFERRED when it removes meaningful runtime work and does not create unacceptable code-size or build-time costs.

Template metaprogramming MUST NOT be used merely to demonstrate complexity. Excessive compile-time computation, template instantiation, and generated code growth are engineering costs and MUST be controlled.

## 8.4 No blanket feature bans

Features MUST be evaluated by generated behavior and real cost. A feature is not banned merely because it can be misused. Conversely, standard-library status does not make a facility free.

---

# PART IX — BUILD, COMPILER, AND LINKER

# 9. RELEASE BUILD OPTIMIZATION

## 9.1 Build modes

Maintain separate configurations:

- **Development:** fast iteration, diagnostics, and debug information.
- **Validation:** sanitizers, assertions, static analysis, and correctness testing.
- **Performance release:** maximum optimization for the exact target and workload.
- **Portable release:** optional compatibility target, separately optimized.

The performance release MUST NOT inherit debug instrumentation, sanitizer overhead, profiling hooks, or unnecessary diagnostic code.

## 9.2 Optimization levels

Optimization settings are target- and compiler-specific. They MUST be selected by measurement and generated-code inspection.

Typical GCC/Clang starting points for a performance release include:

```text
-O3
-DNDEBUG
-flto
```

For an explicitly target-specific build, use an appropriate `-march=<target>` and, where useful, `-mtune=<target>` rather than assuming the build host and deployment target are interchangeable.

Typical MSVC starting points include:

```text
/O2
/GL
/LTCG
```

Architecture-specific options such as `/arch:` MUST match the deployment contract.

These are starting points, not universal prescriptions. Every final flag set MUST be recorded and benchmarked.

## 9.3 Link-time optimization

LTO is REQUIRED to be evaluated for performance releases. It MAY be disabled when it worsens performance, code size, build reliability, or toolchain compatibility.

The evaluation MUST consider:

- Cross-translation-unit inlining.
- Devirtualization.
- Dead-code elimination.
- Constant propagation.
- Internalization.
- Code size and instruction-cache effects.
- Build and link cost.

## 9.4 Profile-guided optimization

PGO MUST be evaluated for substantial applications and stable performance-sensitive workloads.

Profiles MUST be collected from representative production-like inputs and execution paths. Stale, mismatched, synthetic, or unrepresentative profiles MUST NOT be used to justify performance claims.

PGO training, profile merging, and optimized release generation occur offline. No runtime profile-triggered recompilation is permitted.

## 9.5 Post-link optimization

Post-link optimization tools MAY be used where supported and where repeatable measurements show improvement. The exact optimized binary MUST be tested and identified as the release artifact.

## 9.6 Target flags and floating-point flags

Architecture and floating-point flags MUST be reviewed individually. Global flags that change language or numerical semantics require explicit approval and a matching correctness contract.

## 9.7 Exceptions and RTTI

Disabling exceptions or RTTI is OPTIONAL. These settings MUST follow the program's architecture and dependency requirements, not blanket performance folklore.

The project MUST NOT disable language features in a way that makes dependencies invalid or silently changes required behavior.

## 9.8 Compiler diagnostics

Warnings SHOULD be enabled aggressively and unexplained warnings resolved. Warnings-as-errors are REQUIRED in controlled release CI where supported.

The exact warning set MUST be compiler-specific and maintained rather than copied blindly across compiler families.

## 9.9 Reproducible build record

Every performance release MUST record:

- Source revision and generated-source revision.
- Compiler and linker identity and versions.
- Standard library and runtime versions.
- Full compile and link flags.
- Target architecture and ISA requirements.
- LTO and PGO configuration.
- Dependency versions.
- Build environment and relevant environment variables.
- Artifact hash and binary-size report.

Build reproducibility MUST be pursued to the extent supported by the selected toolchain. Performance evidence MUST refer to the exact artifact being released.

---

# PART X — ABI AND BOUNDARIES

# 10. ABI AND INTERFACE COST

## 10.1 ABI policy

Every binary interface MUST specify its calling convention, data layout, alignment, symbol visibility, exception behavior, ownership rules, and versioning policy.

The project SHOULD minimize unnecessary ABI boundaries in hot paths.

## 10.2 Calls across boundaries

Foreign-function, plugin, dynamic-library, system-call, and process boundaries MUST be measured when frequent or latency-sensitive.

- Avoid repeated boundary crossings when batching is possible.
- Avoid unnecessary marshaling and serialization.
- Keep ownership transfer explicit.
- Avoid hidden allocation during conversion.
- Prefer stable, narrow interfaces over large object graphs crossing ABI boundaries.

## 10.3 Public interfaces

Public API design MUST account for both runtime cost and long-term compatibility. Performance-critical internal interfaces MAY be target-specific when the deployment contract allows it.

---

# PART XI — I/O AND OPERATING-SYSTEM INTERACTION

# 11. SYSTEM-LEVEL COST

## 11.1 I/O

I/O MUST be kept out of computational hot loops unless the workload is inherently I/O-bound.

Where appropriate:

- Batch reads and writes.
- Avoid repeated formatting and parsing.
- Minimize system calls.
- Reuse buffers.
- Avoid unnecessary copies between user and kernel space.
- Use asynchronous I/O only when it improves the declared workload.
- Account for flush, durability, and ordering requirements.

## 11.2 System calls

System-call frequency and cost MUST be measured for latency-sensitive components. Do not introduce polling, busy waiting, or asynchronous machinery without an explicit cost model.

## 11.3 Logging and telemetry

Logging, tracing, metrics, and diagnostic formatting MUST NOT impose unbounded or uncontrolled cost on production hot paths.

Use bounded buffers, sampling, compile-time elimination of disabled diagnostics, or deferred processing where suitable. Required audit and security events MUST NOT be removed merely to improve benchmark scores.

---

# PART XII — CORRECTNESS, SECURITY, AND VERIFICATION

# 12. CORRECTNESS IS A HARD PERFORMANCE CONSTRAINT

Performance improvements that invalidate semantics are rejected.

## 12.1 Language correctness

The following are BANNED:

- Undefined behavior.
- Invalid object lifetime.
- Uninitialized reads.
- Out-of-bounds access.
- Use-after-free and double-free.
- Invalid alignment.
- Invalid pointer arithmetic.
- Strict-aliasing violations.
- Data races.
- Unchecked signed overflow.
- Invalid shifts and conversions.
- Incorrect atomic memory ordering.

Compiler assumptions, `[[assume]]`, intrinsics, and target-specific extensions MUST have proven preconditions. An assumption is not a substitute for validation.

## 12.2 Error handling

Error paths MUST have explicit contracts. Expected failure handling SHOULD avoid expensive mechanisms in high-frequency success paths where a lower-cost design is available.

Exceptions are permitted. They SHOULD NOT be used for routine expected control flow in hot loops. `noexcept` MUST accurately describe the function's behavior.

## 12.3 Testing and analysis

Required validation includes, as applicable:

- Unit and integration tests.
- Boundary and adversarial-input tests.
- Fuzz testing for parsers and untrusted inputs.
- AddressSanitizer and UndefinedBehaviorSanitizer builds.
- ThreadSanitizer for applicable concurrent code.
- Static analysis.
- Dependency and security scanning.
- Numerical validation.
- Cross-target correctness testing.

These tools are validation activities. They MUST NOT be included in the production execution path unless the product explicitly requires a diagnostic or safety mechanism.

## 12.4 Mandatory formal methods

Formal verification is REQUIRED for every production artifact under Part XX. Lean 4, HOL4, and Z3 retain their mandatory and distinct responsibilities. The full requirements for unbounded proofs, independent assurance, verification-condition discharge, proof checking, source-to-executable refinement, failure completeness, trusted-computing-base accounting, and release rejection are defined in Part XX and are not weakened by this performance-focused edition.

Formal verification MUST be performed through a separate offline workflow. The compiler and linker MUST NOT invoke Lean 4, HOL4, Z3, or other theorem-proving/SMT tools as part of compilation or linking. These tools MUST NOT be embedded in, invoked by, or contacted by the production executable. The exact candidate executable MUST nevertheless be covered by the mandatory source-to-binary verification and release-certification process in Part XX.

The formal-verification workflow is independent of compilation, not optional and not omitted. Compilation creates the candidate artifact; the separate verification workflow establishes and checks the required proof obligations against that exact artifact. A release with incomplete or inconclusive formal evidence is NOT CERTIFIED.

Testing and benchmarks are not mathematical proofs, and formal proofs do not replace performance measurement.

## 12.5 Security

Security is mandatory and cannot be removed for speed.

- Validate untrusted input at trust boundaries.
- Bound memory, work, queue, and resource consumption where required.
- Use reviewed cryptographic implementations.
- Pin and review dependencies.
- Keep secrets out of source and binaries.
- Minimize privileges.
- Avoid timing-sensitive behavior that violates the declared threat model.

Constant-time code is REQUIRED where a security contract demands it, even if it is not the fastest general-purpose implementation.

---

# PART XIII — DEPENDENCIES AND THIRD-PARTY CODE

# 13. DEPENDENCY COST CONTROL

Every dependency introduces possible compile-time, link-time, runtime, memory, binary-size, security, and maintenance costs.

Every dependency MUST have a documented purpose.

Dependencies MUST be:

- Version-pinned.
- Acquired reproducibly.
- Reviewed for security and maintenance status.
- Built with known target and optimization settings where source builds are used.
- Evaluated for unnecessary runtime initialization, allocation, background threads, and dynamic loading.

A dependency MUST NOT be added solely for convenience when it introduces meaningful overhead and a suitable lower-cost solution exists.

Custom containers, allocators, parsers, schedulers, numerical kernels, and cryptographic implementations are not presumed faster or safer than established libraries. They require evidence and review.

---

# PART XIV — BENCHMARKING AND PERFORMANCE EVIDENCE

# 14. PERFORMANCE MUST BE MEASURED

## 14.1 Benchmark requirements

Every significant performance-sensitive component MUST have representative benchmarks. Every material optimization MUST be compared against a baseline using the same target, compiler configuration, and workload.

Benchmarks MUST:

- Prevent dead-code elimination of the measured operation.
- Use representative input sizes and distributions.
- Separate setup and initialization from steady-state cost unless setup is the metric.
- Include allocation and data movement when those costs belong to the operation.
- Use the exact release flags and target settings.
- Run on identified hardware.
- Record variance and sample count.
- Avoid uncontrolled background load.
- Avoid cherry-picked runs.
- Retain raw results and benchmark source.

## 14.2 Required measurements

| Metric | Requirement |
|---|---|
| Wall-clock latency | REQUIRED where latency matters |
| Cycles per operation | REQUIRED for CPU-bound hot paths where available |
| Instructions per operation | REQUIRED for critical microbenchmarks where available |
| Throughput | REQUIRED where throughput matters |
| Peak and steady-state memory | REQUIRED for material components |
| Allocation count and bytes | REQUIRED when allocation is present or suspected to matter |
| Cache and TLB events | REQUIRED when locality is a material optimization target |
| Branch misses | REQUIRED when control flow is a material optimization target |
| Vectorization and vector utilization | REQUIRED when SIMD is an optimization target |
| CPU topology and affinity | REQUIRED for concurrency-sensitive results |
| Binary size | REQUIRED for release artifacts |
| Startup and initialization | REQUIRED when startup matters |
| Energy | REQUIRED when energy is a declared objective |

## 14.3 Measurement discipline

For serious measurements, control or record:

- CPU model, stepping, microcode, and firmware where available.
- OS and kernel version.
- Compiler and linker versions.
- Power plan and frequency policy.
- Thermal state and throttling.
- CPU affinity and scheduler interference.
- SMT enabled/disabled state.
- NUMA placement.
- Memory configuration.
- Background processes.
- Warm-up and cache state.

Use hardware performance counters when available and appropriate. Counters must be interpreted with awareness of multiplexing, skid, sampling error, and platform-specific event definitions.

## 14.4 Benchmark classes

Maintain separate benchmarks for:

- Microbenchmarks of isolated operations.
- Component benchmarks with realistic call patterns.
- End-to-end application workloads.
- Cold-start and warm-start behavior.
- Single-thread and multi-thread scaling where applicable.
- Worst-case or tail-latency behavior where required.

A microbenchmark improvement does not establish an end-to-end improvement.

## 14.5 Regression control

Every critical benchmark MUST have a recorded baseline. Regressions beyond a project-defined noise-aware threshold MUST be investigated.

A regression may be accepted only with a documented reason, such as a security, correctness, portability, binary-size, or resource improvement that is more important to the declared product contract.

---

# PART XV — ENGINEERING AND MAINTAINABILITY

# 15. MAINTAINABILITY WITHOUT RUNTIME WASTE

Maintainability is required because opaque optimizations create correctness defects and future performance regressions.

## 15.1 Code clarity

Performance-critical code SHOULD make data flow, ownership, bounds, invariants, and computational complexity apparent.

Comments SHOULD explain non-obvious invariants, target assumptions, and why a measured optimization exists. Comments MUST NOT merely restate syntax.

## 15.2 Naming

| Element | Convention |
|---|---|
| Types | PascalCase |
| Functions | snake_case |
| Variables | snake_case |
| Constants | UPPER_SNAKE_CASE |
| Namespaces | snake_case |
| Template parameters | PascalCase |

A project may define another consistent convention.

## 15.3 Headers and modules

Headers and modules MUST minimize unnecessary dependencies and template instantiations. Public interfaces SHOULD expose only what consumers need.

## 15.4 Optimized special cases

A specialized implementation SHOULD state:

- Target architecture and ISA.
- Required input preconditions.
- Expected workload regime.
- Why the general implementation is insufficient.
- Benchmark evidence.
- Correctness and numerical constraints.
- Fallback or rejection behavior, if applicable.

Optimization-specific complexity MUST be contained and reviewed.

---

# PART XVI — CONTINUOUS INTEGRATION AND RELEASE

# 16. RELEASE GATES

Every release candidate MUST pass the applicable checks:

1. C++23 conformance build.
2. Target-specific performance release build.
3. Strict compiler diagnostics.
4. Static analysis.
5. Unit and integration tests.
6. Boundary and adversarial-input tests.
7. Sanitizer configurations.
8. Dependency and security checks.
9. Numerical validation.
10. Cross-target validation for every declared target.
11. Benchmark execution against recorded baselines.
12. Artifact identity, flags, and binary-size recording.
13. Startup and deployment validation where relevant.

A release MUST NOT be declared performance-compliant based solely on a debug build, synthetic microbenchmark, or source-level review.

## 16.1 Performance build integrity

The tested performance binary MUST be the binary that is released. Rebuilding with different flags, profiles, dependencies, target settings, or generated sources invalidates the corresponding performance evidence until retested.

## 16.2 No hidden runtime requirements

Release validation MUST confirm that the binary does not require:

- A JIT compiler.
- A runtime application compiler.
- An SMT solver or theorem prover.
- A remote proof or optimization service.
- An undeclared interpreter or virtual machine.
- An undeclared profiling or optimization daemon.

This restriction applies to compilation and production execution, not to the separate mandatory offline formal-verification workflow. That workflow is governed by Part XX and MUST independently certify the exact release artifact.

## 16.3 Separate formal-verification gate

The formal-verification workflow MUST be a distinct activity from compilation and linking. It MAY run as a separate CI job or certification process, but it MUST NOT be called by the compiler or linker and MUST NOT contribute runtime components to the executable.

The workflow MUST perform the mandatory Lean 4, HOL4, and Z3 work specified in Part XX, including independent proof checking and exact-artifact traceability. Its results MUST gate production certification. A successful compile is not a formal-verification pass, and a successful proof workflow does not replace compilation, testing, security validation, or benchmarking.

## 16.4 Fail-closed correctness

A failed correctness, security, numerical, or mandatory formal-verification check blocks release certification. A failed performance target blocks performance certification, even if a product owner separately accepts deployment under a different, explicitly documented target.

---

# PART XVII — DEVIATION POLICY

# 17. PERFORMANCE EXCEPTIONS

A deviation from a REQUIRED, BANNED, or RESTRICTED rule MUST include:

- Rule identifier.
- Affected source and binary scope.
- Exact technical reason.
- Alternatives considered.
- Correctness and security analysis.
- Target and workload assumptions.
- Benchmark evidence where performance is claimed.
- Expected maintenance cost.
- Reviewer approval.
- Re-evaluation criteria.

“Looks faster,” “the compiler should optimize it,” “it is probably fine,” and “it is only a small function” are not justifications.

---

# PART XVIII — MASTER COMPLIANCE CHECKLIST

# 18. IC23-PX CERTIFICATION

## Execution model

- [ ] Production code is ahead-of-time compiled to native code.
- [ ] No JIT or runtime application compilation is present.
- [ ] No runtime machine-code generation or dynamic recompilation is present.
- [ ] No SMT solver is linked, invoked, or contacted by the production executable.
- [ ] No remote compilation, proof, or solver service is required.
- [ ] Startup and initialization costs are measured where relevant.

## Targeting and generated code

- [ ] Target architecture, ISA, ABI, and OS are declared.
- [ ] Target-specific optimization flags are recorded.
- [ ] Runtime dispatch, if present, occurs outside hot loops.
- [ ] Hot paths are identified using representative evidence.
- [ ] Generated code is inspected for critical routines.
- [ ] SIMD opportunities are evaluated where applicable.
- [ ] Register pressure, dependency chains, and code size are evaluated.

## Algorithms and memory

- [ ] Algorithms meet the workload's complexity requirements.
- [ ] Redundant work has been removed.
- [ ] Data layout matches access patterns.
- [ ] Hot-path allocations are eliminated or justified.
- [ ] Copies and pointer chasing are minimized.
- [ ] Cache, TLB, and bandwidth behavior are evaluated where material.
- [ ] NUMA policy is evaluated on applicable targets.
- [ ] Memory use is bounded or measured appropriately.

## Concurrency

- [ ] A serial baseline exists where applicable.
- [ ] Parallelism demonstrates a net benefit.
- [ ] Thread count and work granularity are controlled.
- [ ] Synchronization is justified.
- [ ] False sharing and contention are evaluated where material.
- [ ] CPU topology, affinity, and SMT state are recorded for relevant benchmarks.
- [ ] No data races, deadlocks, or invalid memory ordering are present.

## Numerical and correctness

- [ ] Numerical contracts are explicit.
- [ ] Relaxed floating-point behavior is authorized by the contract.
- [ ] Integer overflow and conversion behavior are correct.
- [ ] No undefined behavior or invalid lifetimes are present.
- [ ] Error and resource-failure behavior is defined.
- [ ] Security and input validation requirements are satisfied.

## Formal verification (mandatory; separate from compilation)

- [ ] Every production component has a formal specification and traceable proof obligations.
- [ ] Lean 4 specification and kernel-checked proofs are complete.
- [ ] Independent HOL4 formalization and correspondence evidence are complete where required by Part XX.
- [ ] Applicable Z3 verification conditions have independently checked proof evidence.
- [ ] Unbounded correctness, invariants, termination/liveness, resource, concurrency, numerical, and security obligations are covered as applicable.
- [ ] Failure-condition accounting and closure arguments are complete.
- [ ] The exact candidate binary is bound to the source-to-executable verification record.
- [ ] Formal tools run in a separate offline workflow, not as compiler/linker phases or runtime dependencies.
- [ ] All proofs and verification artifacts pass the Part XX release gate.

## Build and measurement

- [ ] Performance release uses release optimization settings.
- [ ] LTO and PGO have been evaluated where appropriate.
- [ ] Exact compiler, linker, and dependency versions are recorded.
- [ ] The tested artifact is the released artifact.
- [ ] Benchmarks use representative workloads.
- [ ] Baselines and regression checks exist.
- [ ] Binary size and relevant startup costs are recorded.

---

# PART XIX — NON-NEGOTIABLE DIRECTIVES

# 19. PERFORMANCE DIRECTIVES

**DIRECTIVE 001: NO UNNECESSARY WORK.**  
Do not compute, allocate, copy, convert, search, sort, or synchronize without a demonstrated purpose.

**DIRECTIVE 002: THE TARGET IS EXPLICIT.**  
Optimize for declared hardware and workloads, not an imaginary universal machine.

**DIRECTIVE 003: NATIVE AOT ONLY.**  
Production execution uses ahead-of-time compiled native code. No JIT or runtime application compiler is permitted.

**DIRECTIVE 004: FORMAL VERIFICATION IS MANDATORY.**  
Lean 4, HOL4, Z3, and the complete formal-verification requirements in Part XX remain mandatory release requirements.

**DIRECTIVE 005: DATA MOVEMENT IS A FIRST-CLASS COST.**  
Minimize memory traffic, cache misses, pointer chasing, and unnecessary representation changes.

**DIRECTIVE 006: GENERATED CODE DECIDES.**  
Inspect machine code when performance is critical. Source appearance is not evidence.

**DIRECTIVE 007: PARALLELISM MUST PAY FOR ITSELF.**  
Do not add threads, tasks, queues, or synchronization without a measured net benefit.

**DIRECTIVE 008: SIMD MUST BE REAL.**  
Use vector instructions where they improve the actual workload and preserve the numerical contract.

**DIRECTIVE 009: NO UNMEASURED OPTIMIZATION CLAIMS.**  
A performance claim requires reproducible measurements on the declared target.

**DIRECTIVE 010: CORRECTNESS IS NON-NEGOTIABLE.**  
Undefined behavior, data races, and invalid memory operations are never acceptable optimizations.

**DIRECTIVE 011: BUILD FOR THE DEPLOYMENT TARGET.**  
Use target-specific code generation when the deployment contract allows it.

**DIRECTIVE 012: NO PROOF TOOLS DURING COMPILATION OR EXECUTION.**  
The mandatory formal-verification workflow is separate and offline. The compiler and linker do not invoke Lean 4, HOL4, or SMT solvers, and the deployed program does not invoke or depend on them.

**DIRECTIVE 013: NUMERICAL TRADE-OFFS MUST BE DECLARED.**  
Aggressive floating-point transformations require an explicit numerical contract.

**DIRECTIVE 014: BENCHMARK THE RELEASE ARTIFACT.**  
The binary tested is the binary shipped.

**DIRECTIVE 015: EVERY COST MUST EARN ITS PLACE.**  
Abstractions, dependencies, allocations, runtime dispatch, and background work must justify their cost.

---

# FINAL ENGINEERING OBJECTIVE

IC23-PX requires the fastest correct native executable that can be produced for a declared workload and hardware target.

The program is compiled ahead of time. It does not compile itself, optimize itself, interpret its application logic, generate executable code, invoke a theorem prover, or contact an SMT solver while running.

The build system may spend substantial effort before deployment to optimize the final artifact through target-specific code generation, link-time optimization, profile-guided optimization, and post-link analysis. That work is completed before execution.

The implementation minimizes algorithmic work, data movement, dependency depth, instruction count, branch cost, allocation, synchronization, system calls, and unnecessary runtime machinery. It uses SIMD, concurrency, and architecture-specific instructions when they produce measured benefit for the declared workload.

Correctness, numerical integrity, and security remain hard constraints. Performance claims are supported by repeatable measurements of the exact release artifact.

**The objective is not to make source code look fast. The objective is to make the compiled program execute as efficiently as the target hardware and workload permit, without violating its contract.**

**END OF IC23-PX — EDITION 5.0**

---

# PART XX: UNIVERSAL FORMAL VERIFICATION

# 20. FORMAL CORRECTNESS, UNBOUNDED PROOF, AND FAILURE COMPLETENESS

Formal verification is a mandatory release condition for every production artifact. Testing, code review, static analysis, sanitizers, fuzzing, benchmarks, and operational monitoring remain REQUIRED, but none of them substitutes for a proof obligation.

The requirement applies to every production and production-supporting artifact, regardless of size, complexity, visibility, or perceived importance. This includes application code, libraries, headers, templates and every relevant template instantiation, generated code, build scripts, compiler and linker configuration, deployment code, runtime components, device kernels, assembly, test infrastructure that can affect release decisions, and third-party code that executes within the product's trust boundary.

A component is not formally verified merely because its algorithm has a proof. The proof must establish that the implemented artifact satisfies its specification under an explicit model of the compiler, toolchain, runtime, operating system, hardware, dependencies, and environment on which the claim depends.

## 20.1 Absolute verification requirements

The following are REQUIRED:

1. Every production component must have a formal specification before implementation is certified.
2. Every externally callable function, public interface, state transition, and externally observable behavior must have a formal contract.
3. Every internal function and code path must be covered by a refinement or compositional proof that connects it to the component contract.
4. Every state invariant, ownership rule, lifetime condition, synchronization rule, numerical condition, and resource constraint must be stated formally and proved.
5. Every possible result category and failure transition within the declared system model must be specified and accounted for.
6. Every compiler transformation and build stage must be covered by a verified toolchain, a verified translation, or independently checked translation validation for the produced artifact.
7. Every proof must be reproducible from pinned source, specifications, dependencies, tool versions, proof scripts, and build inputs.
8. A missing, incomplete, stale, inconclusive, or uncheckable proof is a verification failure. It blocks release.

No component is exempt because it is small, simple, generated, temporary, performance-critical, difficult to specify, or written by a trusted developer.

## 20.2 Meaning of unbounded verification

**UNBOUNDED VERIFICATION IS REQUIRED.** A proof must cover every admissible input, every admissible initial state, every execution length, and every behavior permitted by the declared concurrency and environment model. It must not rely on an arbitrary finite test limit, maximum loop count, bounded input sample, fixed number of threads, or enumerated subset of execution traces unless that bound is itself an explicit requirement of the system and is enforced at the relevant boundary.

Unbounded verification does not mean enumerating infinitely many executions. It means proving a general mathematical statement that covers them. Acceptable techniques include induction, invariant proofs, ranking functions, coinduction, refinement, parametric proofs, sound abstraction, and compositional reasoning.

The following are BANNED as substitutes for an unbounded proof:

- Testing only a finite set of inputs or execution traces.
- Bounded model checking without a proof that the bound is complete for the property.
- Exhaustive testing over an arbitrarily selected finite range.
- Assuming a loop, queue, input, collection, or execution trace has a maximum size that the specification does not enforce.
- Treating a successful benchmark, fuzz run, sanitizer run, or static-analysis run as a correctness proof.
- Treating a solver timeout, `unknown` result, incomplete search, or unverified solver output as success.
- Treating an observed absence of failure as proof that failure is impossible.

For every loop or recursive definition, prove the invariant for all iterations. Where termination is required, also prove a well-founded termination argument for all admissible inputs. Where an operation is intentionally nonterminating, such as a service loop, prove the required safety properties for every finite execution prefix and state the exact liveness and fairness assumptions under which individual requests must progress. Unspecified divergence is a failure.

A resource bound may depend on input size and runtime configuration. It must be a proved function or invariant, not an arbitrary constant introduced to make verification easier. If the system has a hard resource budget, the budget must be specified, validated, and enforced.

## 20.3 Mandatory verification toolchain

The formal verification toolchain consists of Lean 4, HOL4, and Z3. Their responsibilities are distinct; they are not interchangeable proof badges.

### 20.3.1 Lean 4 — normative specification and proof layer

Lean 4 is the primary formal specification and proof environment. Each production component must have Lean definitions for its relevant abstract state, input domain, output domain, transition relation, invariants, contracts, and failure outcomes.

Lean proofs must establish, as applicable:

- Preconditions and postconditions.
- Functional correctness and refinement to the specification.
- State and data-structure invariants.
- Memory ownership, object lifetime, bounds, and aliasing properties represented by the chosen formal memory model.
- Arithmetic safety and numerical properties.
- Error propagation and failure-state correctness.
- Termination, or the explicitly permitted divergence contract.
- Resource bounds and absence of unbounded growth under the declared assumptions.
- Concurrency safety and permitted observable behaviors.
- Security properties and enforcement of trust boundaries.

Proofs must be checked by the standard Lean kernel. `sorry`, `admit`, unapproved axioms, unchecked external oracles, and untrusted kernel modifications are BANNED in certification artifacts. The axiom dependencies of every certified theorem must be audited against an explicit project-approved foundation. Any use of classical principles or other foundational assumptions must be visible in the proof dependency record.

### 20.3.2 HOL4 — independent formal assurance

HOL4 must provide an independently checked formalization for each component's externally observable contract and for all designated high-assurance properties. This includes, at minimum, safety-critical invariants, security boundaries, arithmetic and representation invariants, concurrent state transitions, and the correctness claims on which the component's certification depends.

The HOL4 model must be independently reviewable and semantically related to the Lean specification through a proved correspondence. Merely translating Lean proof output into HOL4, importing the same unverified result, or duplicating a theorem name without establishing semantic correspondence is NOT independent verification.

HOL4 theorems must be derived through the approved HOL4 logical kernel. The axiom base, definitional extensions, imported theories, and any oracle dependencies must be recorded and audited. Unapproved axioms or external oracles are BANNED for certification.

### 20.3.3 Z3 — automated verification-condition discharge

Z3 must be used to discharge applicable verification conditions, including suitable integer and bit-vector arithmetic, array and map properties, bounds, path conditions, and constraint obligations.

Every Z3 query must be generated from a traceable formal obligation. The record must include the exact query, logic, solver version, options, assumptions, and result. A `sat` result is a counterexample or unresolved obligation unless the obligation explicitly asks for satisfiability. An `unknown`, timeout, interruption, unsupported theory, or resource-limit result is a FAILURE, never a pass.

An `unsat` result is accepted as proof only when its proof object or certificate is independently checked by an approved checker, or when the result is reconstructed as a theorem in Lean or HOL4. A plain solver response is not a trusted proof. Solver assumptions must match the formal specification exactly; silently omitted assumptions or mismatched integer, bit-vector, overflow, or floating-point semantics invalidate the result.

### 20.3.4 Required combination

Lean 4 is the normative specification and proof record. HOL4 provides independent assurance for the component contract and designated critical properties. Z3 discharges applicable automated obligations, with proof evidence checked independently.

For every component, the verification report must identify which obligations were handled by each system and why any obligation is not suitable for Z3 or independent HOL4 formalization. A tool's inability to express or solve an obligation does not waive that obligation. The obligation must be proved by another approved method or recorded as an unresolved verification failure.

Exact versions of Lean, mathlib and other Lean dependencies, HOL4, Z3, certificate checkers, proof libraries, and all supporting tools must be pinned. Tool upgrades require complete proof regeneration and validation.

## 20.4 Source-to-executable refinement

A proof of source-level intent is insufficient unless it is connected to the executable artifact. Every release must establish the following chain, with each arrow covered by a verified theorem or independently checked validation result:

\[
\text{Requirements}
\Rightarrow \text{Formal Specification}
\Rightarrow \text{Source Semantics}
\Rightarrow \text{Compiled Object Code}
\Rightarrow \text{Linked Executable}
\Rightarrow \text{Execution Model}
\]

The source-to-executable proof and translation-validation work MUST be performed in the separate formal-verification workflow, not as a compiler or linker phase. The candidate executable is first produced by the ordinary ahead-of-time build. The independent verification workflow then consumes and certifies the exact source revision, build inputs, object files, linked executable, and target model. This separation changes only when and where the proof tools run; it does not remove the obligation to prove compiler transformations or binary correspondence, and it does not permit certification of a different or subsequently modified binary.

The chain must account for:

- Parsing, preprocessing, macro expansion, module and header handling, and template instantiation.
- The formal semantics of the C++23 subset and extensions actually used.
- Compiler optimizations, including link-time optimization and profile-guided optimization.
- Code generation, assembly, object-file generation, linking, loading, and ABI behavior.
- Runtime libraries, standard-library implementations, allocators, exception mechanisms, and system-call interfaces.
- Inline assembly, intrinsics, device code, generated code, and foreign-function interfaces.
- Target instruction-set semantics and the hardware assumptions required by the proof.

The project must use a formally verified compiler/toolchain or perform sound, independently checked translation validation on the exact produced artifacts. A compiler's reputation, test history, conformance score, or successful build is not a proof of semantic preservation.

Where the behavior of an operating system, device, firmware, hardware component, or external service is outside the proof boundary, it must be represented by a precise interface model and explicit assumptions. The component must prove that it remains correct when those assumptions hold, and must detect and handle violations where detection is possible. Unstated environmental assumptions are BANNED.

Every release binary must be cryptographically identified and bound to its proof record. A proof for a different source revision, compiler configuration, dependency set, target, or binary does not certify the release.

## 20.5 Complete contracts and failure-condition accounting

Every component must define its normal behavior and its complete failure behavior relative to the declared system model. Failure conditions must not be left to comments, convention, exception accidents, or undocumented runtime behavior.

At minimum, each component must analyze and formally account for the following failure classes where applicable:

| Failure class | Required formal treatment |
|---|---|
| Input and protocol | Invalid, malformed, truncated, oversized, out-of-range, unsupported, duplicated, reordered, or adversarial input. |
| Arithmetic and representation | Overflow, underflow, division by zero, invalid shifts, narrowing, representation mismatch, invalid conversion, NaN, infinity, signed zero, and precision loss. |
| Memory and lifetime | Allocation failure, exhaustion, invalid access, out-of-bounds access, use-after-free, double destruction, dangling reference or view, invalid alignment, invalid lifetime, aliasing violations, and leaks. |
| Ownership and resources | Ownership transfer failure, resource acquisition failure, handle exhaustion, descriptor exhaustion, pool exhaustion, quota exhaustion, and resource leaks. |
| Concurrency | Data races, deadlock, livelock, starvation, priority inversion, cancellation races, lost wakeups, invalid memory ordering, and every permitted interleaving. |
| Asynchronous execution | Task rejection, queue saturation, cancellation, timeout, partial completion, callback failure, and shutdown during outstanding work. |
| Exceptions and errors | Every declared error value, exception source, propagation path, translation, recovery path, and boundary behavior. |
| I/O and persistence | Short reads or writes, partial operations, corruption, permission failure, unavailable devices, interrupted operations, durability failure, and inconsistent persisted state. |
| Network and distributed execution | Loss, duplication, delay, reordering, partition, peer failure, malformed messages, serialization failure, partial commit, retry, and replay. |
| Environment and configuration | Missing, malformed, contradictory, stale, unsupported, or changed configuration; missing capabilities; unavailable services; and environmental assumption violations. |
| Security | Authentication and authorization failure, trust-boundary violations, malformed or hostile data, replay, privilege misuse, information disclosure, and resource-exhaustion attacks within the threat model. |
| Numerical and nondeterministic behavior | Rounding, unstable results, nondeterministic ordering, random-source failure, floating-point environment changes, and reproducibility violations. |
| Lifecycle | Initialization failure, partial initialization, shutdown failure, reinitialization, crash recovery, and invalid state transitions. |
| Build and deployment | Missing or altered inputs, dependency mismatch, stale generated files, incorrect flags, artifact substitution, signature failure, and configuration drift. |
| Verification infrastructure | Missing proof artifacts, proof-checker failure, solver `unknown`, timeout, certificate rejection, version mismatch, corrupted cache, and stale proof dependencies. |

This table is a minimum taxonomy, not permission to ignore a failure class that does not fit its labels. Each project must extend it to include every failure mode admitted by its requirements, interfaces, threat model, dependencies, and execution environment.

For each failure condition, the formal specification must define:

1. The exact triggering predicate or event.
2. Whether it is expected, recoverable, fatal, or outside the declared operating envelope.
3. The observable result and state transition.
4. Whether state changes are atomic, partial, rolled back, or indeterminate.
5. Resource ownership and cleanup obligations.
6. Whether retry is permitted, and its termination and idempotency conditions.
7. Whether the condition is detectable, and the consequences if it is not detectable.
8. The proof obligation establishing that the condition cannot violate another invariant or expose an unsafe state.

A failure condition not represented in the model is an unmodeled behavior and therefore a verification failure. “Should never happen” is not a specification. Where a condition is proved unreachable, the proof must be included; otherwise its behavior must be defined and proved.

## 20.6 Failure completeness and closed-world claims

The requirement to define every failure condition is interpreted as **exhaustive coverage of every failure condition admitted by the declared system model**. It is not legitimate to claim universal knowledge of failures outside an unspecified environment.

Each component must therefore have a closure argument showing that:

- All inputs and states are covered by the formal domains or are rejected at a proved boundary.
- All state transitions are represented by the transition relation.
- All external calls and environmental interactions are represented by interface contracts.
- All concurrency behaviors permitted by the memory and scheduling model are covered.
- All error, exception, cancellation, interruption, and resource-failure outcomes are represented.
- All assumptions are explicit, justified, and either enforced or monitored.
- No unmodeled behavior can cross the component boundary without being rejected or treated as a verification failure.

If the project cannot establish this closure argument, it cannot claim failure completeness and the component is NOT CERTIFIED.

## 20.7 Impossibility exception — strict and narrow

The only permitted exception to a particular formal proof obligation is demonstrated impossibility. **Impracticality is not impossibility.** The following are not valid reasons for an exception:

- The proof is large, expensive, or time-consuming.
- The implementation is legacy code.
- The required tool is inconvenient or unfamiliar.
- The proof would delay a release.
- The code is short, well-tested, or believed to be correct.
- The property is difficult to express in the current model.
- A solver times out or returns `unknown`.
- No one has yet found a proof.
- The compiler or dependency is proprietary or unavailable for inspection.

An impossibility claim must contain:

1. The exact obligation and the formal assumptions under which it is stated.
2. A mathematical or technical argument demonstrating that the requested proof cannot be established within those assumptions, such as a relevant undecidability or independence result. Lack of tooling or expertise is insufficient.
3. Independent review of the impossibility argument.
4. The smallest possible isolation boundary around the unproved property.
5. A formal proof of all properties that remain provable at that boundary, including containment, input validation, state invariants, and failure behavior.
6. A documented residual-risk statement and explicit certification status.
7. Evidence that no feasible design change, restricted language subset, stronger contract, verified replacement, or decomposition removes the impossibility.

An impossibility exception does not convert an unproved property into a proved property. The affected component must be marked **FORMALLY UNVERIFIED — IMPOSSIBILITY EXCEPTION**, must not be represented as fully certified, and must not be used where the missing proof is a release-critical safety, security, or correctness requirement. If the requirement itself cannot be satisfied, the design must be changed or the release blocked.

The default response to an unproved obligation is failure, not waiver. The burden of proof rests entirely on the party requesting the exception.

## 20.8 Trusted computing base and proof integrity

Every certification must enumerate its trusted computing base (TCB), including proof kernels, certificate checkers, compiler and translation-validation mechanisms, parsers, runtime assumptions, hardware models, and any axioms or external interfaces.

The TCB must be minimized and independently reviewed. Each TCB element must have a stated purpose, version, integrity mechanism, and assurance argument. Any component outside the TCB must be verified against a formal contract; it must not be trusted merely because it is widely used.

The following are BANNED in certification proofs:

- Untracked axioms or assumptions.
- Unchecked proof or solver oracles.
- Proof holes, placeholders, or admitted theorems.
- Stale proof artifacts or artifacts not bound to the release revision.
- Silent weakening of specifications to fit an implementation.
- Circular reasoning between implementation and specification.
- Treating tests, static-analysis output, or tool reputation as proof evidence.
- Unreviewed changes to the proof kernel, certificate checker, formal semantics, or trusted axioms.

Proof caches may be used only when cache integrity, provenance, dependency identity, and theorem identity are validated. A cache hit alone is not proof validation.

## 20.9 Required proof artifacts and traceability

Every certified component must ship with a machine-checkable verification package containing:

- Unique component and requirement identifiers.
- Formal preconditions, postconditions, invariants, and transition semantics.
- Complete input, state, output, and failure domains.
- Lean 4 source and kernel-checked theorem artifacts.
- HOL4 source, theorem artifacts, and Lean-to-HOL correspondence evidence.
- Z3 queries, solver logs, proof certificates, and independent certificate-check results where applicable.
- Source-to-binary refinement or translation-validation evidence.
- Explicit environment, platform, compiler, ABI, hardware, and dependency assumptions.
- A complete proof dependency graph and audited axiom/TCB report.
- Termination, liveness, resource, numerical, concurrency, and security proofs as applicable.
- Proof coverage and closure arguments, including all non-applicable tool justifications.
- Reproducible commands and pinned toolchain manifests.
- A record of every impossibility exception and its certification impact.

Every source artifact, generated artifact, requirement, contract, theorem, verification condition, and release binary must be traceable in both directions. A changed source file invalidates every dependent proof until the affected proof graph has been regenerated and checked. No unverified code may enter a production binary through generated code, macros, templates, assembly, libraries, plugins, scripts, or build steps.

## 20.10 Verification failure conditions and release gate

The verification process itself is subject to formal release conditions. Certification MUST FAIL when any of the following occurs:

- A production artifact has no formal specification or traceable proof coverage.
- An input, state, transition, output, or admitted failure condition is unmodeled.
- An unbounded claim is supported only by finite testing or bounded exploration.
- A required invariant, refinement, termination, liveness, or resource proof is absent.
- Lean or HOL4 reports a kernel, elaboration, or theorem-checking failure.
- A theorem depends on an unapproved axiom, proof hole, or unchecked oracle.
- Z3 returns `sat` for a required unsatisfiability obligation, `unknown`, timeout, or an unchecked proof result.
- The independent HOL4 model or correspondence proof is missing where required.
- Source-to-binary correspondence is not established for the exact release artifact.
- Tool versions, dependencies, assumptions, or proof inputs differ from the certified manifest.
- A proof artifact is stale, corrupted, unavailable, or cannot be reproduced and checked.
- An environment assumption is unstated, unenforced, or violated without a proved safe response.
- An impossibility exception lacks its required proof, isolation, independent review, or certification label.
- Any proof failure is suppressed, bypassed, downgraded, or excluded from the release decision.

There are only two permitted outcomes for each obligation: **PROVED** or **NOT PROVED**. “Mostly verified,” “verified by testing,” “assumed correct,” “probably unreachable,” and “verification pending” are not passing states.

A release may be certified only when every mandatory obligation is PROVED and every permitted impossibility exception is explicitly isolated and disclosed under Section 20.7. A component with an unresolved obligation is NOT CERTIFIED. A production build containing a non-certified component is rejected unless the component is removed from the build or the formal requirement is satisfied.

## 20.11 Continuous verification and change control

Formal verification is continuous, not a one-time review. Every code, specification, compiler, dependency, build configuration, target, or environment change must trigger regeneration of all affected verification conditions and proofs.

CI must fail closed. No manual override, emergency label, branch protection bypass, or release-manager approval may transform a failed or missing proof into a successful certification. Emergency deployment, where separately authorized by organizational policy, must remain explicitly uncertified and must never be described as compliant with IC23.

The proof system, verification scripts, failure taxonomy, and release gate are themselves part of the standard's verified engineering system. Changes to them require formal review and proof that they do not weaken the standard.

## 20.12 Non-negotiable formal verification directives

**DIRECTIVE 016: NO UNPROVED PRODUCTION CODE.**

Every production artifact must be covered by machine-checked formal proof or an explicitly isolated impossibility exception.

**DIRECTIVE 017: UNBOUNDED PROOF IS THE DEFAULT.**

All admissible inputs, states, execution lengths, and permitted behaviors must be covered mathematically. Finite testing is supplementary only.

**DIRECTIVE 018: NO UNMODELED FAILURES.**

Every failure admitted by the declared system model must have a formally specified and proved outcome.

**DIRECTIVE 019: NO UNCHECKED PROOF ORACLES.**

Lean and HOL4 kernel checking and independently checked Z3 proof evidence are mandatory. Tool output alone is not proof.

**DIRECTIVE 020: PROVE THE EXECUTABLE, NOT JUST THE IDEA.**

The exact release binary must be connected to the formal specification through a verified compiler or checked translation validation.

**DIRECTIVE 021: IMPOSSIBLE DOES NOT MEAN INCONVENIENT.**

Only a rigorously demonstrated impossibility can invoke Section 20.7. Cost, complexity, schedule, and missing expertise are not exceptions.

**DIRECTIVE 022: UNRESOLVED MEANS REJECTED.**

Any missing, inconclusive, stale, or failed proof blocks certification and production release.

---

# FINAL FORMAL-VERIFICATION AND PERFORMANCE OBJECTIVE

Every production artifact must satisfy Part XX. Formal verification remains mandatory, unbounded within the declared system model, independently checked as specified, and bound to the exact release artifact. Lean 4 is the normative proof environment, HOL4 provides independent assurance, and Z3 discharges applicable verification conditions with independently checked proof evidence.

These tools operate in a separate offline verification workflow. They are not compiler or linker phases, do not participate in ordinary compilation, and are not runtime dependencies of the deployed executable. A successful compile does not satisfy the proof requirement; a missing or inconclusive proof blocks certification.

The resulting executable must be the fastest correct native implementation reasonably attainable for its declared workload and target hardware. Performance optimization does not weaken correctness, security, numerical contracts, resource guarantees, or proof obligations.

**The objective is maximum measured native-code performance under mandatory, independently checked formal assurance, with no theorem prover or SMT solver in the compilation process or production execution path.**

**END OF IC23-PX — EDITION 5.1**
