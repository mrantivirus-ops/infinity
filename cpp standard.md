# IC23-PX
# THE PERFORMANCE-FIRST C++23 ENGINEERING STANDARD

**Edition:** 5.2  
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

**END OF PART XIX SUMMARY — FORMAL REQUIREMENTS CONTINUE IN PART XX**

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

**END OF ORIGINAL PART XX BASELINE — EXPANDED REQUIREMENTS FOLLOW**
---

# PART XXI — PERFORMANCE OBJECTIVES, TARGET CONTRACTS, AND ACCEPTANCE CRITERIA

# 21. FORMALIZE THE PERFORMANCE TARGET BEFORE OPTIMIZING

Performance optimization MUST begin with a measurable contract. A request to make software “fast” is incomplete until the project identifies the work being performed, the machine performing it, the operating conditions, and the metric that defines success. The purpose of this part is to prevent optimization against an imaginary workload or an unrepeatable machine configuration.

## 21.1 Performance claim scope

Every performance claim MUST identify all of the following:

1. The exact component, executable, library, function, or end-to-end operation being measured.
2. The source revision and release-artifact identity.
3. The compiler, linker, standard library, dependencies, and complete relevant build configuration.
4. The target architecture, required ISA, microarchitecture class, operating system, ABI, and relevant firmware or microcode information where available.
5. The workload generator, input corpus, input-size distribution, data ordering, and state of the input data.
6. Whether the result measures cold start, warm start, steady state, throughput, tail latency, or a mixture.
7. The execution mode: single-threaded, multi-threaded, CPU-affinity constrained, NUMA constrained, or another declared mode.
8. The measurement method, sample count, summary statistic, variance, and known sources of uncertainty.
9. The baseline against which improvement or regression is claimed.
10. The correctness and numerical contract that remained satisfied during the measurement.

A performance result that omits a material item is INCOMPLETE. It MAY be used for informal investigation but MUST NOT be used as a release certification result.

## 21.2 Required target profile

Each release target MUST have a version-controlled target profile. The profile MUST identify:

- Target identifier and intended deployment scope.
- ISA baseline and any required extensions.
- CPU vendor and microarchitecture family where the deployment contract is specific enough to identify them.
- Whether one exact processor model, a family of processors, or a set of compatible processors is supported.
- Operating-system family, minimum supported version, ABI, object format, and loader assumptions.
- Compiler and linker identity and versions.
- Standard-library implementation and version.
- Required runtime libraries and their versions.
- Memory capacity and relevant memory-topology assumptions.
- NUMA topology assumptions where applicable.
- Required page-size behavior where applicable.
- CPU topology and affinity assumptions for multi-threaded products.
- Required kernel, driver, firmware, and device interfaces where they affect behavior.
- Supported input-size envelope and any enforced maximums.
- Expected input distributions and adversarial input classes.
- Performance objective and acceptance threshold for every material workload class.
- Numerical accuracy, determinism, and reproducibility requirements.
- Security and resource constraints.

The target profile MUST distinguish guaranteed properties from observations. “The test machine had 32 MiB of last-level cache” is an observation. “The application requires a minimum cache capacity of X” is a deployment requirement and must be justified. Observations MUST NOT silently become universal assumptions.

## 21.3 Workload characterization

Each performance-critical workload MUST be characterized by more than a single average input.

At minimum, identify where applicable:

- Typical input size.
- Minimum and maximum admissible input size.
- Distribution of input sizes.
- Distribution of values and keys.
- Ordered, reverse-ordered, clustered, uniform, skewed, sparse, dense, or adversarial structure.
- Cache-resident and memory-resident working-set conditions.
- Repeated versus novel inputs.
- Warm versus cold caches.
- Reuse distance and temporal locality.
- Read-to-write ratio.
- Allocation and lifetime patterns.
- Branch predictability.
- Data-dependent control flow.
- Parallel work availability.
- I/O volume and blocking behavior.
- Expected burst behavior and sustained behavior.
- Error and exceptional-path frequency.

Synthetic distributions MAY be used to isolate a property. They MUST NOT be the sole representation of production behavior unless the production contract itself defines that distribution.

The benchmark corpus MUST include rare but valid cases when those cases materially affect latency, memory, resource limits, or correctness. Adversarial inputs MUST be included when they are permitted by the input contract or threat model.

## 21.4 Objective hierarchy

A project MUST rank its performance objectives. Typical objectives include:

- Minimum single-operation latency.
- Maximum sustained throughput.
- Maximum burst throughput.
- Low tail latency.
- Bounded worst-case execution time.
- Minimum startup-to-ready time.
- Minimum memory footprint.
- Minimum memory traffic.
- Minimum energy per completed operation.
- Maximum performance per watt.
- Minimum binary size.
- Minimum instruction-cache footprint.
- Minimum variance and jitter.

Where objectives conflict, the project MUST state the priority order and the accepted trade-off. A design MUST NOT claim to optimize latency, throughput, memory, energy, binary size, and determinism simultaneously without an explicit multi-objective acceptance rule.

For multi-objective decisions, use a documented Pareto comparison. A candidate that is slower in every relevant metric and offers no correctness, security, resource, or maintainability advantage MUST NOT replace the existing implementation.

## 21.5 Hard limits and soft targets

Every performance requirement MUST be labelled as one of:

- **HARD LIMIT:** exceeding it violates the release contract.
- **ACCEPTANCE TARGET:** the expected release value; deviations require review.
- **MONITORING THRESHOLD:** a signal used to detect drift, not by itself a correctness failure.
- **INFORMATIONAL METRIC:** recorded for diagnosis without a direct pass/fail rule.

A threshold MUST specify units, measurement window, population, aggregation method, and tolerance. For example, “latency below 2 ms” is incomplete unless it specifies which percentile, which workload, which machine, and whether the value includes queueing and I/O.

## 21.6 Baseline selection

The baseline MUST be a correct implementation built with a documented configuration. It SHOULD be the immediately preceding release or the strongest known implementation for the same workload and target.

The baseline MUST NOT be intentionally weakened, compiled with inferior flags, measured under materially different environmental conditions, or selected only because it makes a proposed change appear faster.

When the compiler, target ISA, operating system, hardware, or workload changes, the project MUST create a new baseline or demonstrate that the previous baseline remains comparable.

## 21.7 Optimization priority

Optimization effort SHOULD be prioritized by expected contribution to total execution cost:

1. Remove unnecessary work.
2. Improve algorithmic complexity or the computational formulation.
3. Reduce bytes moved and data representation conversions.
4. Improve locality and remove avoidable memory stalls.
5. Reduce critical dependency depth and expose independent work.
6. Improve branch behavior where branch cost is material.
7. Reduce allocation, synchronization, dispatch, and system-call overhead.
8. Improve instruction selection and vectorization.
9. Tune instruction scheduling, unrolling, prefetching, and alignment.
10. Reduce binary size and front-end pressure where measured.

This order is a prioritization heuristic, not a rigid sequence. Profiling evidence MAY justify a different order. Micro-optimizing an insignificant function while a dominant algorithmic or memory bottleneck remains is BANNED as a release optimization strategy.

---

# PART XXII — BENCHMARKING PROTOCOL AND MEASUREMENT INTEGRITY

# 22. BENCHMARKS MUST BE REPEATABLE, REPRESENTATIVE, AND AUDITABLE

A benchmark is an engineering measurement, not a demonstration. Its implementation, environment, inputs, and statistical treatment are part of the evidence. A benchmark that cannot be reproduced or whose measured work is unclear MUST NOT be used to certify a performance claim.

## 22.1 Benchmark implementation requirements

Each benchmark MUST document:

- The operation being measured.
- The work performed per iteration.
- The input data and its provenance.
- The initialization and setup cost.
- The measured region.
- The result consumed or validated after measurement.
- The method used to prevent dead-code elimination.
- The method used to prevent constant folding or hoisting of the measured work.
- The method used to prevent the benchmark harness from dominating the operation.
- The repetition and sampling policy.
- The cleanup and reset behavior between iterations.
- Whether allocation, synchronization, dispatch, and I/O are included.

The benchmark MUST perform the actual intended work. It MUST NOT measure an empty loop, a constant result, an optimizer-eliminated operation, or an operation that has been moved outside the timed region.

The benchmark harness MUST NOT add a dominant cost that obscures the operation under test. When the operation is too small to measure reliably by itself, batch enough independent operations to amortize harness overhead, then divide by the exact number of completed operations. The batch MUST preserve the relevant dependency and memory behavior of the real use case.

## 22.2 Benchmark classes

Maintain distinct benchmark suites for:

1. **Microbenchmarks:** isolated operations such as hashing, parsing a token, vector arithmetic, or container lookup.
2. **Kernel benchmarks:** computational loops or algorithms with representative data layouts.
3. **Component benchmarks:** actual component APIs and normal call patterns.
4. **Integration benchmarks:** multiple components operating together.
5. **End-to-end benchmarks:** complete user-visible or service-level workloads.
6. **Startup benchmarks:** process creation, loading, initialization, and readiness.
7. **Steady-state benchmarks:** sustained operation after initialization and warm-up.
8. **Tail-latency benchmarks:** latency distributions under representative load.
9. **Scaling benchmarks:** performance as worker count, core count, or workload size changes.
10. **Resource benchmarks:** memory, allocation, energy, I/O, or other bounded-resource behavior.

A microbenchmark improvement MUST NOT be represented as an end-to-end improvement until the end-to-end suite confirms it.

## 22.3 Environmental control

A serious benchmark MUST control or record:

- CPU model and stepping where available.
- Microcode and firmware revisions where available.
- Operating-system and kernel versions.
- Compiler, linker, and standard-library versions.
- Build flags, LTO state, PGO profile identity, and target ISA.
- CPU frequency policy and observed frequency behavior where available.
- Turbo or boost policy where applicable.
- Thermal state and throttling indicators.
- CPU affinity and scheduler placement.
- Physical-core and logical-processor topology.
- CPU simultaneous multithreading (hardware SMT) state.
- NUMA placement and memory policy.
- Memory type, speed, channel configuration, and capacity where relevant.
- Background CPU, memory, disk, and network activity.
- Power mode and energy policy.
- Cache warm-up and data residency assumptions.
- Page-fault and page-size behavior where relevant.

A benchmark SHOULD run on an otherwise idle target when the objective is isolated machine capacity. If the real deployment is shared or contended, a separate loaded benchmark MUST represent that environment. An idle benchmark MUST NOT be used to claim loaded-service tail latency.

## 22.4 Warm-up and cache-state policy

Warm-up MUST be defined, not applied as an unexplained ritual.

The benchmark MUST state whether it intends to measure:

- Cold process startup.
- First-call initialization.
- Cold instruction and data caches.
- Warm instruction and data caches.
- Steady-state hot working sets.
- Streaming working sets larger than cache.
- Repeated access to the same inputs.
- Randomized access with limited locality.

Warm-up iterations MUST NOT silently remove costs that the production workload pays. Conversely, startup benchmarks MUST NOT include unrelated repeated work after the application is ready.

When caches are flushed or evicted between samples, the method MUST be documented. Artificial cache flushing can produce a workload that does not resemble the product and MUST NOT be used without a clear reason.

## 22.5 Repetition and statistical reporting

The project MUST collect enough observations to distinguish a real change from measurement noise. A fixed sample count MAY be used as a minimum, but the adequacy of that count MUST be evaluated for the variance and distribution being measured.

Reports SHOULD include:

- Number of independent process runs.
- Number of samples per run.
- Median.
- Mean where meaningful.
- Minimum and maximum with caution.
- Standard deviation or another dispersion measure.
- Interquartile range or percentile spread.
- p50, p90, p95, p99, and higher percentiles when tail behavior matters.
- Confidence intervals or a justified uncertainty estimate.
- Raw sample data.

The minimum observed latency MUST NOT be the only reported statistic. It is especially vulnerable to selection bias and does not describe typical or tail behavior.

Outlier removal MUST be specified before examining whether the outlier helps or hurts the candidate. The raw observations MUST be retained. A run MUST NOT be discarded merely because it contradicts the expected result.

When two candidates differ by less than the measurement uncertainty, the result MUST be reported as inconclusive rather than as a performance win.

## 22.6 Comparison protocol

Candidates MUST be built with equivalent relevant settings and measured under equivalent conditions. The benchmark order SHOULD be randomized or alternated to reduce systematic drift caused by temperature, frequency, and background activity.

Where practical, use paired measurements on the same machine and workload corpus. A hardware or system change between baseline and candidate measurements MUST be documented and may require a new baseline.

A candidate that is faster only under one narrow input distribution MUST be described as workload-specific. The project MUST evaluate whether that distribution represents production behavior.

## 22.7 Hardware performance counters

Hardware counters SHOULD be used when the measurement question concerns cycles, instructions, cache events, branch events, TLB events, context switches, migrations, or other microarchitectural behavior.

Counter reports MUST identify the event names and platform-specific event definitions. Generic event names do not guarantee identical semantics across processor families.

The report MUST disclose when counters were multiplexed, sampled, scaled, unavailable, or affected by skid or measurement constraints. Counter values MUST NOT be treated as exact ground truth when the platform reports them as estimates.

Counter collection SHOULD be separated from the cleanest wall-clock benchmark when instrumentation changes the execution cost materially. Use one measurement pass for latency and a separate diagnostic pass for counters when needed.

## 22.8 Benchmark anti-patterns

The following are BANNED:

- Comparing optimized release code against debug code.
- Comparing different compiler versions without disclosure.
- Comparing different ISA targets without disclosure.
- Using different inputs for baseline and candidate.
- Discarding unfavourable samples without a predeclared rule.
- Reporting only the best run.
- Reporting a microbenchmark as a whole-program speedup.
- Measuring setup for one candidate but not the other.
- Excluding allocations or copies that production performs.
- Including logging or formatting in one candidate only.
- Allowing the optimizer to eliminate the benchmarked work.
- Reusing benchmark data in a way that creates unrealistic cache residency.
- Using a benchmark that compiles or generates the measured code at runtime when production does not.
- Claiming general improvement from a single machine when the target contract covers multiple machine families.

## 22.9 Benchmark evidence retention

The benchmark package MUST retain source, input data or a reproducible generator, execution commands, environment manifest, raw samples, summary results, counter data, baseline identity, candidate identity, and reviewer conclusions.

Performance evidence MUST be tied to the hash of the candidate binary and relevant data files. A benchmark result from a different binary does not certify the release binary.

---

# PART XXIII — CPU MICROARCHITECTURE AND INSTRUCTION EXECUTION

# 23. OPTIMIZE THE EXECUTION PIPELINE, NOT THE SOURCE TEXT

The CPU is not a uniform instruction counter. Actual execution time depends on the processor's front end, execution resources, dependency graph, cache hierarchy, memory subsystem, branch prediction, and competing work. A hot path MUST be analyzed using the model appropriate to the declared processor family.

## 23.1 Front-end considerations

Critical code SHOULD be evaluated for:

- Instruction fetch bandwidth.
- Decode bandwidth.
- Instruction-cache misses.
- Micro-op cache or equivalent decoded-instruction storage where available.
- Branch-target delivery.
- Alignment-sensitive fetch behavior where documented.
- Excessive instruction footprint.
- Excessive inlining and code duplication.
- Dispatch and indirect-branch overhead.

A shorter source function can produce a larger machine-code body. A smaller machine-code body can improve the front end even when it executes a similar number of instructions. Code size MUST be considered as an execution cost where the target is sensitive to front-end pressure.

## 23.2 Back-end resource pressure

For critical kernels, inspect whether execution is limited by:

- Integer execution resources.
- Floating-point execution resources.
- Vector execution resources.
- Load and store resources.
- Address-generation units.
- Branch execution resources.
- Port or pipeline contention.
- Register-file pressure.
- Reservation-station or scheduler capacity.
- Memory-ordering constraints.
- Load/store queue capacity.

The analysis MUST use target-specific evidence. Port mappings and instruction throughput are microarchitecture-specific and MUST NOT be generalized beyond their documented scope.

## 23.3 Instruction latency versus throughput

Instruction latency and reciprocal throughput are different properties.

- **Latency** describes how long a result takes to become available to a dependent operation.
- **Throughput** describes how frequently independent instances can be issued or completed under specified conditions.

A loop with a serial dependency chain is often latency-bound. A loop with many independent operations may be throughput-bound. The optimization MUST identify which model applies before attempting instruction substitution or unrolling.

Replacing a high-latency instruction with a sequence of lower-latency instructions can be faster, slower, or equivalent depending on dependency structure and resource pressure. Such transformations MUST be measured and inspected.

## 23.4 Critical dependency chains

For each critical kernel, identify loop-carried and intra-iteration dependencies.

Evaluate:

- Serial accumulation chains.
- Address-generation dependencies.
- Pointer-chasing dependencies.
- Conditional dependencies.
- Load-to-use latency.
- Store-to-load forwarding behavior where relevant.
- Dependency chains introduced by abstraction or representation conversion.

Independent accumulators or multiple work streams MAY expose instruction-level parallelism. Their number MUST be selected according to the target's latency, issue capacity, and register availability. Excessive independent accumulators can cause spills or reduce scheduling freedom.

## 23.5 Register allocation

Register pressure MUST be inspected in critical loops. The project SHOULD identify:

- Register spills to stack or other memory.
- Excessive live ranges.
- Large temporaries.
- Unnecessary variable retention across loops.
- Over-unrolling that increases simultaneous live values.
- Vector register exhaustion.

A transformation that reduces arithmetic operations but introduces spills MUST be evaluated using total execution cost. Source-level variable count is not a reliable proxy for register pressure.

## 23.6 Loop transformations

Loop unrolling, interchange, fusion, fission, tiling, peeling, vectorization, software pipelining, and strength reduction MAY be used when they improve the target workload.

Each transformation MUST consider:

- Semantic equivalence.
- Loop trip-count distribution.
- Tail handling.
- Code-size growth.
- Register pressure.
- Cache locality.
- Vectorization legality.
- Branch count.
- Instruction scheduling.
- Compiler interaction.

Loop unrolling MUST NOT be applied solely to reduce the apparent loop-branch count. It may increase code size, register pressure, and front-end cost.

## 23.7 Branch prediction and control flow

Branch behavior MUST be analyzed against the actual input distribution.

Evaluate:

- Branch predictability.
- Taken/not-taken bias.
- Input correlation.
- Data-dependent branch structure.
- Misprediction penalties on the target.
- Indirect branch prediction.
- Control-flow graph size.
- Speculative execution side effects where security is relevant.

A branchless alternative MAY reduce misprediction but can increase instruction count, data dependencies, memory accesses, or register pressure. It is not accepted as an improvement without evidence.

## 23.8 Instruction selection

The implementation SHOULD use efficient target-supported instructions when compiler output does not already select them.

Review:

- Integer versus floating-point instruction selection.
- Multiply-add and fused operations.
- Population count and bit manipulation.
- Vector permutations and shuffles.
- Saturating and widening operations where relevant.
- Specialized string, checksum, cryptographic, or memory instructions when appropriate.
- Reciprocal or approximate math instructions under an authorized error contract.

Intrinsics and assembly MUST respect register, stack, calling-convention, flag, memory-clobber, and unwind requirements. Inline assembly that silently violates compiler assumptions is BANNED.

## 23.9 Instruction count is not the objective by itself

Reducing instruction count does not necessarily reduce cycles. A lower instruction count can increase latency, serialize work, increase cache misses, or contend for a constrained execution resource.

A critical-path optimization MUST report the relevant measurement: cycles, throughput, latency distribution, stalls, or another metric that supports the claim. Instructions per operation are diagnostic, not a universal substitute for execution time.

## 23.10 Assembly review record

A review of critical machine code MUST identify:

- Compiler and flags used to produce it.
- Function or loop boundaries.
- Expected instruction pattern.
- Actual instruction pattern.
- Deviations from compiler expectations.
- Relevant register allocation and spills.
- Memory operations and address calculations.
- Branches and loop structure.
- ISA assumptions.
- Benchmark comparison.
- Any remaining uncertainty.

The assembly review MUST refer to the exact object or executable hash being released.

---

# PART XXIV — MEMORY HIERARCHY, ALLOCATION, AND DATA MOVEMENT

# 24. MEMORY TRAFFIC IS A PRIMARY COMPUTATIONAL COST

For many workloads, data movement is more expensive than arithmetic. Every substantial data structure and computational kernel MUST be evaluated in terms of bytes moved, access locality, working-set size, allocation behavior, and synchronization with other users of memory.

## 24.1 Data movement inventory

For each significant operation, estimate or measure:

- Bytes read.
- Bytes written.
- Bytes copied.
- Bytes converted between representations.
- Temporary storage created.
- Cache lines touched.
- Random versus sequential access.
- Repeated access to the same data.
- Data discarded without use.
- Data loaded only to obtain a small subset of fields.

A design SHOULD minimize transferred bytes per useful result. Arithmetic intensity, operational intensity, and bandwidth ceilings SHOULD be considered for data-intensive kernels.

## 24.2 AoS, SoA, and AoSoA selection

The project MUST choose layout based on the dominant access pattern:

- Use AoS when operations commonly consume most fields of each individual object and object locality is valuable.
- Use SoA when operations process the same field across many objects, vectorize across objects, or intentionally avoid loading unused fields.
- Use AoSoA when a blocked layout balances vector access with object grouping.

The choice MUST be validated against the complete access pattern, including update operations, serialization, API boundaries, and memory ownership. Converting layouts at every call boundary may erase the benefit.

## 24.3 Padding and alignment

Alignment MAY improve vector access, avoid split accesses, satisfy an ABI, or improve device operations. Padding MAY prevent false sharing or satisfy format requirements.

Alignment and padding MUST NOT be added indiscriminately. Excess padding increases memory footprint, TLB pressure, bandwidth use, and cache capacity consumption.

Every nontrivial alignment requirement MUST state:

- Required alignment.
- Reason for the requirement.
- Which operation benefits or depends on it.
- Whether the guarantee comes from C++, the allocator, the ABI, or the target platform.
- How the requirement is validated.
- Whether the layout remains valid for every supported target.

## 24.4 Cache blocking and tiling

Cache blocking SHOULD be considered for kernels whose working sets exceed useful cache capacity or whose access order causes avoidable reloads.

Tile dimensions MUST be measured or derived from an explicit model. They MUST NOT assume that one cache size or cache-line size is universal across all target profiles.

The implementation MUST account for:

- Multiple active arrays.
- Associativity and conflict behavior.
- Other threads sharing a cache.
- Prefetch behavior.
- Register tile size.
- Vector width.
- Boundary tiles.
- Tail processing.
- Code-size consequences.

A tile that fits in a nominal cache capacity may still perform poorly because of associativity, concurrent activity, or additional data structures.

## 24.5 TLB and page behavior

Large working sets and irregular access patterns MUST consider translation lookaside buffer capacity and page-walk overhead.

Huge pages, large pages, page locking, and explicit page placement are RESTRICTED to workloads where benefits are demonstrated. Their effects on fragmentation, allocation failure, startup, portability, and operational privileges MUST be accounted for.

The program MUST NOT assume a particular page size without a declared platform contract or runtime capability check.

## 24.6 Allocation cost model

Allocation cost includes more than the allocator call. It can include:

- Heap metadata.
- Synchronization inside the allocator.
- Page acquisition.
- Zeroing or initialization.
- Fragmentation.
- Cache pollution.
- TLB activity.
- NUMA placement.
- Construction and destruction.
- Ownership tracking.
- Deallocation and reclamation.

Hot-path allocation SHOULD be eliminated where a stable lifetime or reusable buffer is appropriate. When dynamic allocation is required, reserve or pool by measured lifetime classes rather than by arbitrary guessed sizes.

## 24.7 Arena, pool, and monotonic allocation

Arenas, pools, and monotonic resources MAY be used when many objects share a lifetime or when allocation patterns are predictable.

The design MUST define:

- Arena lifetime.
- Object destruction requirements.
- Alignment guarantees.
- Capacity and exhaustion behavior.
- Thread ownership.
- Reuse rules.
- Reset semantics.
- Failure handling.
- Whether individual deallocation is supported.

A monotonic allocator MUST NOT be used where objects require independent early release unless the resulting memory retention is acceptable and bounded.

## 24.8 Object representation and lifetime

Low-level storage reuse MUST respect C++ object-lifetime, alignment, aliasing, and construction rules. Placement construction, implicit-lifetime types, byte storage, unions, `std::start_lifetime_as`, and object representation operations require exact semantic compliance.

Type punning through invalid pointer casts, reading inactive union members without a valid rule, or treating bytes as a live object without beginning the required lifetime is BANNED.

`std::memcpy`, `std::bit_cast`, and byte-oriented operations MUST be used only when their preconditions and type requirements are satisfied.

## 24.9 False sharing

False sharing MUST be investigated when independently updated objects or counters occupy the same cache line and create coherence traffic.

Padding, sharding, per-thread counters, or ownership partitioning MAY be used when measured. The project MUST NOT hardcode a supposedly universal cache-line size into a portable interface.

## 24.10 Non-temporal and streaming access

Non-temporal stores, streaming loads, write-combining behavior, and cache-bypass techniques are RESTRICTED to workloads where the data reuse pattern supports them.

The implementation MUST consider write ordering, fences, visibility, destination alignment, partial cache-line behavior, and interaction with later reads. A non-temporal operation that saves cache pollution but introduces synchronization or read-back cost may be slower.

## 24.11 Memory bandwidth and saturation

A bandwidth-bound kernel MUST measure achieved bandwidth and compare it to a realistic platform ceiling. The ceiling MUST account for access pattern, read/write mix, NUMA placement, memory channels, and concurrent consumers.

Once the workload saturates a shared bandwidth resource, adding threads may increase contention without increasing throughput. The implementation MUST identify that saturation point rather than assuming more threads mean more performance.

## 24.12 Memory budget and exhaustion

Every production component MUST define how it behaves when memory is unavailable or its resource budget is exceeded.

The formal contract MUST define whether the operation fails before mutation, partially completes, rolls back, or enters a recoverable degraded state. Resource exhaustion MUST NOT lead to unbounded retries, corruption, or undefined behavior.

---

# PART XXV — SIMD, ISA SPECIALIZATION, AND TARGET DISPATCH

# 25. VECTORIZATION AND SPECIALIZED MACHINE CODE

The performance build SHOULD use the best supported instruction set for its declared target. The implementation MUST preserve a precise mapping between required ISA features and executable compatibility.

## 25.1 ISA baseline

Each binary MUST declare its minimum required ISA. The build MUST NOT accidentally emit instructions newer than the declared baseline through compiler defaults, library code, or link-time optimization.

A target-specific binary MAY require advanced instructions when the deployment environment guarantees them. A multi-machine product MAY ship multiple precompiled binaries or precompiled function variants.

## 25.2 Precompiled specialization

Specialized implementations MUST be generated before deployment. Runtime selection among precompiled variants is permitted when the selection itself is small, correct, and worthwhile.

Runtime dispatch MUST:

- Check the required CPU and OS state safely.
- Never execute an unsupported instruction during capability detection.
- Select only a variant whose complete requirements are satisfied.
- Avoid feature detection inside inner loops.
- Cache or otherwise amortize the selected implementation when appropriate.
- Include dispatch overhead in end-to-end benchmarks.
- Provide a defined behavior when no specialized variant is available.

Runtime dispatch is not runtime compilation. It MUST NOT generate new machine code or invoke a compiler.

## 25.3 Compiler vectorization

Where vectorization is expected to help, the project MUST inspect compiler vectorization diagnostics and generated code.

When a loop fails to vectorize, investigate:

- Data dependence.
- Alias uncertainty.
- Unsupported operations.
- Control flow.
- Misalignment assumptions.
- Loop trip count.
- Scalar remainder handling.
- Exception and trapping semantics.
- Floating-point reassociation restrictions.
- Register pressure.

The project MUST NOT add a false aliasing promise, invalid alignment promise, or incorrect `[[assume]]` merely to force vectorization.

## 25.4 Explicit vector intrinsics

Intrinsics MAY be used when they provide a material advantage or a necessary instruction-level guarantee.

The implementation MUST specify:

- ISA and subfeature requirements.
- Vector element types and lane interpretation.
- Alignment and load/store preconditions.
- Tail and remainder behavior.
- Mask semantics.
- Saturation, overflow, and rounding behavior.
- Floating-point exceptions and numerical tolerance.
- Register and calling-convention constraints.

The scalar or general implementation MUST remain correct for any target profile that claims to support it. A target-specific profile may omit an unsupported path only when that target is explicitly outside the profile's support contract.

## 25.5 Vector width

Wider vectors are not automatically faster. The project MUST evaluate:

- Work per vector.
- Tail overhead.
- Frequency behavior on the target.
- Register usage.
- Load/store throughput.
- Execution-unit availability.
- Memory bandwidth.
- Code size.
- Cross-lane operations.
- Gather/scatter cost.

The selected width SHOULD maximize useful work per unit cost for the workload and target, not merely maximize the number of lanes.

## 25.6 Gather, scatter, and permutation

Gather, scatter, shuffle, transpose, and cross-lane operations MUST be evaluated separately from ordinary contiguous vector loads and stores. Their cost can dominate the arithmetic they support.

Data layout SHOULD be changed to make accesses contiguous when that is cheaper than repeated gathers or shuffles. Any conversion cost MUST be included in the comparison.

## 25.7 SIMD and numerical behavior

Vectorized floating-point code MUST obey the numerical contract. Differences can arise from:

- Reassociation.
- Different reduction trees.
- Fused multiply-add.
- Approximate reciprocal or square root.
- Different rounding behavior.
- Subnormal handling.
- Lane masking and exceptional values.

The project MUST define acceptable error and test or prove the required bound. A faster vector implementation that violates the numerical contract is not compliant.

## 25.8 ISA-specific testing

Every specialized path MUST be tested on hardware that actually supports its required ISA. Build success on a generic CI runner is not evidence that the path executes correctly.

Where physical target hardware is unavailable, use a sound emulator or instruction-level validation strategy as supplementary evidence, but do not represent emulation as equivalent to real-hardware performance measurement.

---

# PART XXVI — CONCURRENCY, SCHEDULING, AND CPU TOPOLOGY

# 26. PARALLEL EXECUTION MUST HAVE A MEASURED BREAK-EVEN POINT

Concurrency introduces scheduling, synchronization, cache-coherence, memory-ordering, and operational costs. Parallel execution MUST be justified by a demonstrated improvement in the declared workload.

## 26.1 Serial reference implementation

For every substantial parallel algorithm, maintain a serial reference or a mathematically equivalent serial cost model where practical.

The serial implementation provides:

- A correctness reference.
- A small-workload fast path.
- A baseline for scaling efficiency.
- A fallback when parallel resources are unavailable.
- A comparison for scheduling overhead.

A serial fallback MUST NOT be removed merely because the parallel implementation is faster on large inputs.

## 26.2 Work partitioning

The partitioning strategy MUST consider:

- Work per task.
- Task creation and queueing overhead.
- Data locality.
- Load imbalance.
- Input-size variability.
- Cancellation and failure semantics.
- Synchronization frequency.
- Reduction and merge costs.
- Memory capacity and bandwidth.

Task granularity MUST be large enough to amortize scheduling. Excessively large tasks can cause imbalance; excessively small tasks can turn useful computation into queue and synchronization overhead.

## 26.3 Thread pools

A thread pool is an optional execution primitive, not a universal requirement.

A pool MUST define:

- Worker creation and destruction.
- Worker count policy.
- Queue implementation and capacity.
- Back-pressure and submission-failure behavior.
- Work stealing or fixed partition policy.
- Affinity behavior.
- Shutdown ordering.
- Cancellation behavior.
- Exception propagation.
- Resource ownership.
- Reentrancy and nested submission semantics.
- Behavior when all workers are occupied.

The pool MUST be benchmarked against direct serial execution for small workloads and against alternative scheduling strategies for large workloads.

## 26.4 Oversubscription

The application MUST control oversubscription across its own thread pools and, where possible, its use of third-party parallel libraries.

Oversubscription can increase context switches, cache eviction, contention, latency variance, and memory consumption. A thread count MUST NOT be set from an arbitrary constant.

The worker policy SHOULD account for actual available processing resources, container CPU quotas, affinity masks, process restrictions, and deployment configuration. Hardware concurrency queries are hints, not guarantees of usable capacity.

## 26.5 CPU affinity

Affinity MAY improve locality, latency, or repeatability on a known target. It MAY also reduce performance by preventing migration away from a busy or thermally constrained core.

Affinity MUST be measured with and without pinning. The policy MUST state whether it pins to physical cores, logical processors, NUMA nodes, or a selected subset.

A process MUST NOT silently assume that CPU identifiers are contiguous or stable across boots or environments.

## 26.6 CPU simultaneous multithreading

CPU simultaneous multithreading (hardware SMT) MUST be distinguished from satisfiability modulo theories (SMT) solvers. They are unrelated technologies despite sharing an abbreviation.

Hardware SMT is OPTIONAL and target-dependent. For workloads materially affected by CPU topology, benchmark at least the applicable configurations:

- One worker per physical core with sibling logical processors unused.
- Multiple workers using sibling logical processors.
- The deployment's actual scheduler and affinity configuration.

The project MUST record whether hardware SMT was enabled and how workers were placed. It MUST NOT assume that enabling or disabling hardware SMT is universally faster.

SMT solver execution is governed separately by Part XX. SMT solvers remain mandatory verification tools and MUST NOT run during compilation or production execution.

## 26.7 Synchronization frequency

The design SHOULD reduce synchronization by:

- Partitioning ownership.
- Batching updates.
- Using immutable snapshots.
- Reducing shared writes.
- Aggregating thread-local results.
- Publishing state at explicit boundaries.

Synchronization MUST NOT be removed when required to establish correctness. A racy implementation is not a faster implementation under this standard.

## 26.8 Atomics

Every atomic operation MUST have a documented synchronization purpose.

The proof record MUST establish:

- Which threads access the object.
- Which operations are atomic.
- Which ordering relationships are required.
- Which memory order is used and why it is sufficient.
- Whether the atomic type is lock-free on the target, if that property matters.
- Whether alignment or ABI requirements apply.
- Whether ABA, reclamation, wraparound, or lifetime concerns exist.

The weakest correct memory order SHOULD be selected after the correctness argument is complete. Choosing a weaker memory order merely for presumed speed is BANNED.

## 26.9 Lock-free and wait-free structures

Lock-free and wait-free structures are RESTRICTED. They require:

- A formal state-machine model.
- Correct memory-ordering proofs.
- Reclamation and lifetime proofs.
- ABA analysis where applicable.
- Progress guarantees stated precisely.
- Contention benchmarks against simpler alternatives.
- A documented worst-case resource model.

A lock-free design may still use spinning, generate coherence traffic, starve a thread, or perform worse under contention. The label “lock-free” is not performance evidence.

## 26.10 Cancellation and shutdown

Cancellation MUST define whether work can stop before mutation, after partial mutation, or only at safe points. Shutdown MUST account for in-flight work, queued tasks, callbacks, dependent resources, and worker termination.

A shutdown path MUST NOT deadlock by joining a worker from itself or waiting on work that can no longer execute. Cancellation MUST NOT invalidate data still referenced by another thread.

## 26.11 False sharing and per-thread state

Per-thread counters and state MAY reduce contention. They MUST be aggregated at a defined boundary. Padding and cache-line separation require evidence and must preserve alignment and object-layout rules.

## 26.12 Parallel scaling

Where parallelism is a material feature, measure:

- Single-worker performance.
- Performance at relevant worker counts.
- Speedup relative to serial execution.
- Parallel efficiency.
- Throughput saturation point.
- Tail latency under contention.
- Memory-bandwidth saturation.
- Synchronization overhead.
- Work imbalance.

Strong scaling and weak scaling MUST be evaluated where the product claims them. A workload that stops scaling MUST be diagnosed rather than hidden by reporting only the best worker count.

---

# PART XXVII — ALGORITHMS, COMPLEXITY, AND WORK ELIMINATION

# 27. CHOOSE THE RIGHT COMPUTATION BEFORE TUNING ITS INSTRUCTIONS

Algorithmic decisions usually dominate instruction-level decisions. Every significant algorithm MUST have a complexity analysis and a workload justification.

## 27.1 Complexity record

For each significant algorithm, document:

- Input size variables.
- Best-case time complexity.
- Average-case time complexity, including distribution assumptions.
- Worst-case time complexity.
- Amortized complexity where appropriate.
- Auxiliary space complexity.
- Allocation count or allocation growth.
- Data-movement characteristics.
- Parallelization potential and overhead.
- Termination argument where required.
- Resource behavior for invalid or adversarial inputs.

Complexity claims MUST state the variable being measured. “Linear” is incomplete if the implementation is linear in bytes for one path and linear in records for another.

## 27.2 Work elimination

The preferred optimization is to avoid work entirely when the result is not needed.

Investigate:

- Duplicate computation.
- Repeated parsing.
- Repeated validation of immutable state.
- Repeated sorting.
- Repeated hashing.
- Unnecessary conversion.
- Unused fields.
- Unnecessary copies.
- Unused result materialization.
- Redundant synchronization.
- Repeated system calls.
- Repeated allocation and initialization.

Memoization and caching MAY be used only when cache invalidation, memory growth, key cost, synchronization, and hit-rate behavior are defined. A cache that consumes more resources than the work it avoids is not an optimization.

## 27.3 Search and lookup

Data structure choice MUST account for:

- Lookup complexity.
- Update complexity.
- Iteration complexity.
- Memory overhead.
- Cache locality.
- Key size and comparison cost.
- Hash computation cost.
- Collision behavior.
- Ordering requirements.
- Predictability under adversarial input.

A hash table is not automatically faster than a sorted contiguous array. A tree is not automatically better for frequent insertion. The decision MUST be measured with the actual key types and operation mix.

## 27.4 Sorting and selection

Use full sorting only when full order is required. Use selection, partial sorting, heaps, partitioning, or maintained order when the requirement needs only a subset or a rank boundary.

The selected algorithm MUST account for input size, input order, duplicate distribution, worst-case behavior, memory use, stability requirements, comparator cost, and branch behavior.

## 27.5 Data structure selection

A data structure MUST be evaluated as an operation mix, not by a single asymptotic lookup claim.

The evaluation SHOULD include:

- Construction.
- Lookup.
- Insertion.
- Erasure.
- Iteration.
- Copy or move.
- Serialization.
- Destruction.
- Memory overhead.
- Worst-case and adversarial behavior.

The standard library SHOULD be the starting point. A custom data structure requires measured value and a stronger proof and maintenance burden.

## 27.6 Branch-aware algorithms

For input distributions with predictable structure, an algorithm with a few predictable branches may outperform a branchless or table-driven alternative. Conversely, highly unpredictable branches may justify a different formulation.

The project MUST benchmark across the expected distribution rather than optimize for a hand-picked pattern.

## 27.7 Streaming and incremental algorithms

Streaming algorithms SHOULD be considered when they eliminate full materialization, reduce peak memory, or improve latency to first result.

The project MUST account for back-pressure, partial failure, retry, ordering, and lifetime semantics. Streaming is not automatically faster when it increases per-element call overhead or prevents vectorization.

## 27.8 Compression and representation trade-offs

Compression MAY improve performance when reduced memory traffic exceeds encoding and decoding cost. It MAY also increase CPU work, latency, and code complexity.

Measure total end-to-end cost, including compressed representation construction, reuse count, decode cost, cache footprint, and memory bandwidth.

## 27.9 Batch processing

Batching SHOULD be considered to amortize dispatch, allocation, system-call, synchronization, and protocol overhead.

Batch size MUST be selected from measured throughput and latency behavior. Excessive batching can increase queueing delay, memory use, and tail latency.

## 27.10 Algorithm replacement review

An algorithm replacement MUST compare:

- Mathematical correctness.
- Complexity under all admitted inputs.
- Constant factors.
- Memory overhead.
- Locality.
- Parallel behavior.
- Numerical differences.
- Worst-case behavior.
- Benchmark distributions.
- Formal proof impact.

A change that is faster on the mean but violates a worst-case bound or resource guarantee is NOT COMPLIANT.

---

# PART XXVIII — COMPILER, LINKER, AND RELEASE-BUILD ENGINEERING

# 28. PRODUCE THE BEST NATIVE ARTIFACT WITHOUT RUNTIME COMPILATION

The compiler and linker are engineering tools used before deployment. Their output is the production program. The build must be optimized for the target and must remain separate from the mandatory formal-verification workflow defined in Part XX.

## 28.1 Build configuration identity

Every build MUST produce a machine-readable manifest containing:

- Source revision and dirty-tree state.
- Submodule and generated-source revisions.
- Compiler identity and version.
- Compiler executable identity where practical.
- Linker identity and version.
- Standard-library identity and version.
- Target triple.
- ISA flags.
- Optimization flags.
- Floating-point flags.
- LTO mode.
- PGO profile identity.
- Debug-information and symbol policy.
- Dependency versions and hashes.
- Link libraries and link order where relevant.
- Build-system version.
- Environment variables that materially affect the build.
- Final executable and object hashes.

The manifest MUST be retained with the release artifact and its proof record.

## 28.2 Optimization levels

`-O2`, `-O3`, `/O2`, and equivalent settings are candidates, not universal guarantees. The project MUST benchmark the appropriate configurations for the target compiler and workload.

`-O3` may increase code size, compile time, register pressure, and instruction-cache pressure. `-O2` may be faster for a particular binary. The choice MUST be established by representative measurement.

`-Ofast` and broad fast-math options change numerical assumptions and MUST be controlled by the numerical contract. They MUST NOT be enabled globally by habit.

## 28.3 Architecture and tuning flags

Architecture flags such as `-march`, `-mtune`, and their compiler-specific equivalents MUST be selected according to the target contract.

- ISA flags determine which instructions may be emitted.
- Tuning flags influence scheduling and cost-model decisions for a target family.
- A native-machine flag may produce a binary that is not portable to another processor.

A distributable binary MUST NOT use the build host's native ISA unless every deployment target guarantees the required features.

The build manifest MUST distinguish the minimum executable ISA from tuning assumptions.

## 28.4 Link-time optimization

LTO MUST be evaluated for performance-sensitive release targets where supported.

Evaluate:

- Cross-translation-unit inlining.
- Devirtualization.
- Constant propagation.
- Dead-code elimination.
- Internalization and visibility.
- Code-size changes.
- Link time and memory consumption.
- Interaction with PGO.
- Changes in generated machine code.

Full and thin LTO MAY have different build-resource and runtime characteristics. The selected mode MUST be recorded. LTO output MUST be treated as a new candidate artifact for benchmarking and source-to-binary verification.

## 28.5 Profile-guided optimization

PGO SHOULD be evaluated for large or branch-sensitive programs where representative execution profiles can improve code layout, inlining, branch probabilities, and specialization.

The profile-generation workload MUST:

- Represent actual production behavior.
- Cover important code paths.
- Include representative input sizes and distributions.
- Avoid accidental overtraining on one narrow scenario.
- Be versioned and traceable to the source and compiler configuration.

Stale, mismatched, corrupted, or unrepresentative profiles MUST NOT be used for release optimization.

The project MUST record profile provenance and profile-use diagnostics. Profile generation and profile use occur during engineering builds, not production execution.

## 28.6 Profile invalidation

A PGO profile MUST be regenerated or its continued validity justified after material changes to:

- Control flow.
- Function boundaries.
- Major algorithms.
- Inlining structure.
- Workload distribution.
- Input corpus.
- Compiler version.
- Target ISA or microarchitecture.
- Important dependencies.

A profile does not become valid merely because the compiler accepts it.

## 28.7 Post-link optimization

Post-link optimization MAY be used when it improves layout, hot/cold code placement, branch locality, or other measured properties.

The process MUST be deterministic or have its variability documented. Any post-link transformation creates a new binary identity and MUST trigger the applicable benchmark and source-to-executable verification steps.

## 28.8 Section and symbol control

Dead-section elimination, function/data sectioning, visibility control, symbol stripping, and linker garbage collection MAY reduce binary size or startup cost.

The project MUST preserve required symbols, unwind metadata, exception tables, relocation information, dynamic exports, and proof/diagnostic metadata required by the product contract.

Stripping symbols MUST NOT destroy the ability to identify the exact release artifact or satisfy debugging, security, or certification requirements.

## 28.9 Exceptions and RTTI build decisions

Disabling exceptions or RTTI MAY reduce binary size or support a particular error-handling architecture. It MUST NOT be applied globally without reviewing dependencies and interface contracts.

Where exceptions are enabled, the project SHOULD keep exceptional paths out of normal control flow. Where exceptions are disabled, recoverable errors MUST still have explicit, complete behavior.

## 28.10 Debug and validation symbols

Performance artifacts MAY retain separate symbol files or split debug information. The runtime image SHOULD avoid loading unnecessary debug data.

The binary identity and symbol-file identity MUST remain linked in the release manifest.

## 28.11 Compiler warnings and diagnostics

The project MUST enable strict, relevant compiler diagnostics. Warnings MUST be resolved or individually justified. Global suppression of warning classes to silence one problematic location is BANNED.

Warnings-as-errors SHOULD be used in controlled CI configurations, with toolchain-specific warning sets pinned to supported compiler versions.

## 28.12 Compile-time cost versus runtime cost

Compile-time execution and build time are not the performance objective of the deployed executable unless explicitly declared as a separate engineering metric.

Compile-time metaprogramming MAY trade additional build cost for reduced runtime cost, but the trade MUST be justified. Excessive compile-time evaluation and template instantiation can impair build scalability and increase binary size.

Most importantly, Lean 4, HOL4, Z3, and other mandatory formal-verification tools MUST NOT run as compiler or linker phases. Their work MUST be performed through the separate formal-verification process defined in Part XX and Part XXXIII.

## 28.13 Reproducible build considerations

The project SHOULD aim for reproducible outputs from identical declared inputs. Where timestamps, paths, randomized build identifiers, or toolchain behavior prevent bit-for-bit reproducibility, the source of variation MUST be identified.

Reproducibility MUST NOT be achieved by removing required security, optimization, or proof metadata. The release identity MUST remain cryptographically unambiguous.

## 28.14 Build variants

Every distinct performance-relevant variant MUST have a unique build identity. Examples include:

- Debug and release.
- Different ISA targets.
- Different floating-point contracts.
- LTO and non-LTO.
- PGO and non-PGO.
- Static and dynamic linking.
- Different allocator strategies.
- Different concurrency settings.

A benchmark or formal proof for one variant MUST NOT silently certify another.

---

# PART XXIX — C++23 LANGUAGE AND LIBRARY COST MODEL

# 29. ZERO-OVERHEAD INTENT MUST BE CONFIRMED IN THE GENERATED PROGRAM

C++ abstractions can produce code with no additional runtime cost, but that outcome is not automatic. Every performance-critical abstraction MUST be evaluated by generated code and benchmark evidence where the cost could be material.

## 29.1 Templates and specialization

Templates SHOULD be used when static specialization eliminates runtime dispatch or exposes type and constant information to the optimizer.

The project MUST control:

- Number of instantiations.
- Duplicate instantiations across translation units.
- Inlining and code duplication.
- Compile-time complexity.
- Debug-information growth.
- Binary-size growth.
- ABI exposure.

A template abstraction that produces the same machine code as a direct implementation is generally acceptable. A template that causes large code growth without a measurable or required benefit MUST be reconsidered.

## 29.2 Concepts and constraints

Concepts SHOULD constrain templates and provide clear interface requirements. Concept checks are generally compile-time constraints; they are not a reason to assume runtime cost.

Concepts MUST NOT be replaced with unsafe casts or weakened preconditions merely to simplify instantiation.

## 29.3 `constexpr`, `consteval`, and `constinit`

Compile-time evaluation SHOULD be used for immutable computations whose results are valid for the build target and do not create unreasonable binary growth.

The project MUST distinguish:

- Compile-time computation performed by the C++ compiler.
- Link-time transformations.
- Offline formal verification performed by Lean, HOL4, and SMT tools.

These are different activities. C++ constant evaluation does not replace formal verification, and formal verification MUST NOT be inserted into ordinary compilation.

## 29.4 Containers

Container selection MUST consider access complexity, locality, allocation, growth, iterator/reference stability, object size, and update frequency.

`std::vector` SHOULD be the default for dense contiguous sequences. `std::array` SHOULD be used for fixed-size sequences. Flat associative containers SHOULD be evaluated for read-heavy workloads where contiguous storage can offset update costs.

Node-based containers require a concrete need for stable references, insertion/erasure characteristics, or ordered operations that justify their pointer and allocation overhead.

## 29.5 Strings and text

Text processing MUST distinguish owned storage from borrowed views.

`std::string_view` and `std::span` can avoid copies but MUST NOT outlive their backing storage. String concatenation, formatting, encoding conversion, normalization, and allocation MUST be included in the cost model when they occur in a hot path.

Repeated small concatenations SHOULD be replaced with a suitable reserved buffer, append strategy, or streaming formatter when measured.

## 29.6 Smart pointers

`std::unique_ptr` expresses exclusive ownership and generally does not require reference counting. `std::shared_ptr` adds reference-count operations and may introduce atomic contention and control-block allocation.

Shared ownership MUST represent a real lifetime requirement. It MUST NOT be used as a default substitute for a clear ownership model.

## 29.7 Type erasure and callable wrappers

`std::function`, `std::move_only_function`, virtual dispatch, erased iterators, and generic callback interfaces MUST be evaluated for indirection, allocation, inlining loss, and code size.

Use a concrete callable type or static dispatch when it produces a meaningful benefit. Use type erasure when runtime flexibility is a genuine requirement and the cost is acceptable.

## 29.8 Ranges and views

Ranges and views are allowed. The project MUST inspect whether the abstraction is inlined and whether iterator composition introduces extra operations, copies, or missed vectorization.

Lazy evaluation may eliminate intermediates, but can also create repeated evaluation or inhibit optimized loops. The behavior MUST be measured for critical code.

## 29.9 Coroutines

Coroutines MUST be evaluated for frame allocation, frame size, resume/suspend overhead, scheduler interaction, and lifetime complexity.

A coroutine is not inherently zero-cost. It SHOULD be used when its asynchronous structure is valuable and its measured overhead is acceptable.

## 29.10 Exceptions

Exception handling MUST be evaluated for the target toolchain and execution model. The project MUST distinguish normal-path overhead, binary metadata overhead, and exceptional-path cost.

Exceptions MUST NOT be used for frequent expected control flow. They MAY be used for exceptional failure propagation where the application architecture supports them.

## 29.11 Virtual dispatch

Virtual dispatch is allowed when runtime polymorphism is required. Critical hot paths SHOULD evaluate whether devirtualization, static specialization, tagged unions, or another representation reduces call and prediction cost without unacceptable code growth or coupling.

## 29.12 Standard-library algorithms

Standard-library algorithms SHOULD be preferred as an initial implementation because they express intent and may receive substantial compiler/library optimization.

A custom algorithm MUST demonstrate a material advantage under the exact workload. It MUST not assume the standard-library implementation is poor merely because it is general-purpose.

## 29.13 `volatile`

`volatile` MUST NOT be used as a synchronization primitive or generic barrier. Its valid uses are limited to implementation-defined hardware or external-interface contracts. Such uses require exact documentation of the platform semantics.

## 29.14 `[[assume]]`, `std::unreachable`, and preconditions

Assumption-related facilities MUST only state conditions that are already guaranteed by a validated precondition or proved invariant.

A false assumption may produce undefined behavior or otherwise invalidate correctness. The proof record MUST establish the condition for every execution reaching the assumption.

## 29.15 Inline assembly

Inline assembly is a last resort. Before use, evaluate compiler intrinsics, built-ins, target-specific standard-library functions, and compiler code-generation controls.

Assembly MUST document register effects, flag effects, memory effects, stack alignment, control-flow effects, calling-convention requirements, unwind behavior, and supported targets.

A benchmarked speedup does not excuse an incorrect compiler contract. Assembly MUST be included in formal source-to-executable and hardware-semantics verification.

---

# PART XXX — STARTUP, ABI, OPERATING SYSTEM, I/O, AND EXTERNAL BOUNDARIES

# 30. SYSTEM INTERACTION MUST BE INCLUDED IN THE TOTAL COST MODEL

A fast computational kernel can be hidden inside a slow process because of dynamic loading, initialization, I/O, allocation, system calls, context switches, or interface overhead. The application MUST measure these costs whenever they are material to the product objective.

## 30.1 Process startup

Startup measurement SHOULD separate:

- Process creation.
- Image mapping.
- Dynamic loader work.
- Relocation and symbol resolution.
- Static and dynamic initialization.
- Dependency initialization.
- Configuration parsing.
- Memory allocation.
- Cache and table construction.
- Thread creation.
- Device discovery.
- Network connection establishment.
- First successful operation.

The application SHOULD defer nonessential work until needed, but MUST NOT move expensive work into a latency-critical first call without accounting for it.

## 30.2 Static initialization

Global constructors and dynamic initialization SHOULD be minimized. Initialization order MUST be defined where dependencies exist.

Immutable data SHOULD use constant initialization when valid. Expensive precomputed data MAY be generated during the build and embedded when the binary-size and cache costs are justified.

## 30.3 Dynamic linking

Dynamic linking MAY reduce binary duplication and ease updates. It can introduce loader work, relocation, symbol resolution, dependency version constraints, and initialization.

The application SHOULD resolve critical dependencies before entering latency-sensitive operation. Lazy binding MUST be evaluated if first-call latency matters.

## 30.4 Static linking

Static linking MAY improve deployment predictability and avoid some dynamic loader costs. It can increase binary size, duplicate common code across processes, and complicate security updates.

The selected link model MUST be based on deployment, startup, memory-sharing, update, and security requirements rather than a blanket rule.

## 30.5 ABI boundaries

Public ABI design MUST consider:

- Calling convention.
- Parameter passing.
- Return-value conventions.
- Name mangling.
- Object layout.
- Exception propagation.
- RTTI compatibility.
- Allocator ownership.
- Standard-library type exposure.
- Alignment.
- Versioning.
- Dynamic symbol visibility.

Hot cross-module calls SHOULD minimize unnecessary type erasure, copies, and ownership conversions. ABI stability MUST NOT be sacrificed without an explicit compatibility decision.

## 30.6 Foreign-function interfaces

C, operating-system, device, and other foreign-function boundaries MUST define ownership, lifetime, alignment, error handling, calling convention, thread safety, and data representation.

Boundary conversions SHOULD be batched when per-call overhead is material. A foreign-function interface MUST NOT silently violate C++ object-lifetime or exception rules.

## 30.7 System calls

System-call overhead MUST be measured where frequent calls are present. Batching, buffering, asynchronous I/O, memory mapping, or a platform-specific API MAY be used when the actual workload benefits.

A system-call optimization MUST account for blocking, cancellation, error codes, partial completion, security checks, and resource ownership.

## 30.8 I/O buffering

I/O SHOULD be buffered or batched when the workload involves many small transfers. Buffer size MUST be derived from workload measurements and resource constraints, not selected as an unexplained universal constant.

The application MUST account for flush semantics, durability, ordering, back-pressure, and failure during partial writes.

## 30.9 Logging and telemetry

Logging and telemetry MUST NOT dominate hot paths.

- Avoid formatting expensive messages when the relevant log level is disabled.
- Avoid synchronous log writes in latency-critical paths unless required.
- Use bounded queues for asynchronous logging.
- Define behavior when telemetry queues fill.
- Avoid unbounded string or event accumulation.
- Sample high-volume events when the observability contract permits it.
- Preserve security-relevant audit events required by policy.

Telemetry MUST NOT be silently removed when it is a mandatory security or operational requirement.

## 30.10 Network interactions

Network latency, serialization, copies, buffering, protocol framing, TLS, retry, and connection management MUST be included in end-to-end performance analysis.

Network calls MUST NOT be inserted into a local computational hot path merely to outsource compilation, optimization, proof search, or constraint solving. The mandatory formal-verification workflow is local/offline and separate from production networking.

## 30.11 External service contracts

Every external service dependency MUST define timeout, retry, cancellation, partial-result, resource, and failure behavior. Retries MUST have bounded and justified policies. Retry storms and unbounded queue growth are BANNED.

---

# PART XXXI — NUMERICAL PERFORMANCE, FLOATING-POINT, AND REPRODUCIBILITY

# 31. FASTER NUMERICS MUST STILL SATISFY THE DECLARED MATHEMATICS

Numerical performance is inseparable from numerical semantics. Optimization MUST be performed against a declared mathematical and numerical contract, not against a vague expectation that “the answer is close enough.”

## 31.1 Numerical specification

Each numerical component MUST declare:

- Input and output domains.
- Units and scaling.
- Precision requirements.
- Absolute and relative error bounds.
- ULP requirements where appropriate.
- Rounding mode requirements.
- Overflow and underflow behavior.
- NaN and infinity behavior.
- Signed-zero behavior where observable.
- Subnormal behavior.
- Fused-operation policy.
- Reassociation policy.
- Determinism requirement.
- Accumulation and reduction strategy.

## 31.2 Error analysis

For significant numerical algorithms, the project SHOULD document a forward-error, backward-error, conditioning, stability, or other appropriate error analysis.

The analysis MUST distinguish:

- Error inherent in the mathematical problem.
- Error introduced by the algorithm.
- Error introduced by finite precision.
- Error introduced by approximation.
- Error introduced by parallel reduction order.
- Error introduced by data conversion.

A benchmark that produces a fast but numerically invalid result MUST fail.

## 31.3 Floating-point reassociation

Floating-point addition and multiplication are not generally associative under finite precision. Reassociation MAY change results and MUST be authorized by the numerical contract.

A compiler flag permitting reassociation MUST NOT be treated as a harmless speed switch. It changes the permitted transformations and may affect NaN, infinity, signed zero, trapping, and exception behavior.

## 31.4 Fused multiply-add

Fused multiply-add can improve throughput and accuracy by rounding once, but it can differ from separate multiply and add operations.

The project MUST state whether FMA is permitted or required. Tests and proofs MUST use the same semantics as the target implementation.

## 31.5 Approximate functions

Approximate reciprocal, square root, transcendental functions, and other hardware approximations MAY be used when the numerical contract permits their maximum error and exceptional behavior.

The implementation MUST characterize error over the full admissible input domain, not a few ordinary samples. If a proof is required, the bound MUST be established through the formal verification process.

## 31.6 Subnormals and flush-to-zero behavior

Flush-to-zero and denormals-are-zero modes MAY improve performance on some targets but change floating-point behavior. Their use MUST be explicit, target-specific, and consistent with the numerical contract.

A program MUST NOT silently depend on a processor's default floating-point environment when the result contract requires another behavior.

## 31.7 Parallel reductions

Parallel reductions can change summation order. The project MUST choose one of:

- Bitwise reproducible result.
- Deterministic reduction tree for a declared target/configuration.
- Numerically reproducible result within a declared tolerance.
- Maximum-throughput result with explicitly permitted variation.

The choice MUST be documented and enforced. Deterministic scheduling is not a substitute for a mathematically appropriate reduction strategy.

## 31.8 Integer arithmetic

All arithmetic MUST have defined behavior. Signed overflow, invalid shifts, divide-by-zero, out-of-range conversions, and pointer arithmetic beyond permitted bounds are BANNED.

For fixed-width arithmetic, specify whether wraparound is intended, rejected, saturated, or checked. The implementation and proof model MUST agree on the chosen semantics.

## 31.9 Decimal, fixed-point, and exact arithmetic

Financial, protocol, geometric, and other exactness-sensitive domains MAY require integer, fixed-point, rational, decimal, or arbitrary-precision arithmetic.

The selected representation MUST account for computational cost, overflow, rounding, serialization, and proof complexity. Floating point MUST NOT be used merely because it is generally fast when it violates the domain contract.

## 31.10 Numerical benchmarking

Every optimized numerical kernel MUST benchmark both performance and error. The benchmark package MUST identify reference implementations, reference precision, input domain, error metric, and observed worst-case error.

Randomized testing is supplementary. It does not replace proof of a universal error bound where the formal contract requires one.

---

# PART XXXII — SECURITY, SAFETY, AND PERFORMANCE CONSTRAINTS

# 32. SECURITY IS A CONSTRAINT ON THE OPTIMIZATION SPACE

Security requirements constrain which optimizations are permitted. No benchmark result can authorize memory corruption, data races, secret leakage, timing leakage, invalid authentication behavior, or a violation of the threat model.

## 32.1 Memory safety

All memory accesses MUST respect object lifetime, alignment, bounds, aliasing, and ownership requirements.

Bounds checks MAY be moved, combined, or eliminated only when the compiler or a proof establishes that the resulting access remains valid for all admissible inputs.

A performance optimization MUST NOT remove a required validation merely because ordinary benchmarks use valid input.

## 32.2 Speculative execution and side channels

Where secrets or security-sensitive values affect execution, the threat model MUST state whether timing, cache, branch-predictor, speculative-execution, power, or other side channels are relevant.

Constant-time or data-oblivious behavior MUST be implemented when required by the security contract, even if a faster variable-time alternative exists.

The project MUST NOT claim constant-time behavior solely because the source contains no obvious branch on a secret. Generated code, memory access patterns, compiler transformations, and target behavior MUST be considered.

## 32.3 Cryptography

Custom cryptographic primitives are BANNED unless the project is itself an authorized cryptographic implementation with the required specialized review and formal assurance.

Use reviewed cryptographic libraries. Verify key handling, nonce management, random-source requirements, constant-time behavior, and error handling.

Cryptographic code MUST NOT be optimized by weakening its algorithm, randomness, authentication, or validation contract.

## 32.4 Input validation

Input validation MUST be performed at trust boundaries. Validation MAY be fused with parsing or computation when the combined operation is demonstrably correct and still validates every required property.

Repeated validation of immutable validated data MAY be eliminated only when the validity invariant is maintained and the proof establishes that no mutation or boundary crossing invalidates it.

## 32.5 Resource exhaustion

Every externally influenced resource must have a declared policy where exhaustion can compromise availability or correctness. This includes memory, CPU work, recursion depth, queue entries, file descriptors, handles, connections, and outstanding tasks.

Resource limits MUST be enforced at the boundary. An optimization MUST NOT convert a bounded algorithm into an unbounded one or remove a required limit.

## 32.6 Dependency security

Dependency updates MUST trigger the necessary correctness, performance, security, and formal-verification review. Pinning a vulnerable dependency is not compliance. Updating a dependency without revalidating its ABI, behavior, and performance is also not compliance.

## 32.7 Least privilege

The application SHOULD request only the privileges needed for its declared function. Performance tuning MUST NOT silently broaden process privileges, disable mandatory protections, or bypass isolation.

---

# PART XXXIII — SEPARATE FORMAL-VERIFICATION WORKFLOW

# 33. FORMAL VERIFICATION IS MANDATORY, BUT IT IS NOT A COMPILER PHASE

This part operationalizes the requirements in Part XX. It does not replace, narrow, downgrade, or waive them. Lean 4, HOL4, and Z3 remain mandatory. Their use is separated from ordinary C++ compilation, linking, startup, and production execution.

## 33.1 Four distinct engineering activities

The project MUST distinguish the following activities:

1. **Specification and proof development:** formalize requirements, state spaces, contracts, invariants, and proof obligations.
2. **Native compilation and linking:** compile C++23 source and produce candidate native artifacts using the declared toolchain.
3. **Formal verification and translation validation:** run Lean 4, HOL4, Z3, proof checkers, and artifact correspondence checks in a separate verification workflow.
4. **Release certification:** evaluate proof status, benchmark status, security status, and artifact identity before authorizing release.

These activities are related through immutable identifiers and evidence. They MUST NOT be collapsed into one compiler invocation.

## 33.2 Prohibited integration points

Lean 4, HOL4, Z3, and other SMT or theorem-proving tools MUST NOT be:

- Invoked by the C++ compiler while compiling a translation unit.
- Invoked by the linker while producing an executable.
- Loaded as a compiler plugin or linker plugin that performs proof during compilation or linking.
- Required by a compiler wrapper to complete an ordinary C++ compile command.
- Executed as a preprocessor action or template-instantiation side effect.
- Linked into the production executable.
- Started by the production executable.
- Contacted through a network or remote service by the production executable.
- Used to decide ordinary runtime program behavior.

A build system MAY schedule a distinct formal-verification job as a separate workflow step. That job MUST be independently identified and MUST NOT alter the candidate binary. A tool's execution in a separate verification job is not a compiler phase merely because the same CI system orchestrates both jobs.

## 33.3 Required post-build relationship

The separation rule MUST NOT weaken the requirement to prove the exact release artifact.

The build workflow MUST emit an immutable candidate package containing:

- Source revision.
- Generated-source identity.
- Build-system manifest.
- Compiler and linker versions.
- Complete flags and target identity.
- Dependency identities.
- Object-file identities where required.
- Link map and relevant metadata.
- Executable identity and cryptographic hash.

The separate verification workflow MUST consume this package and establish the required source-to-executable relationship. It MUST NOT silently rebuild a different binary and then claim that the separately produced artifact is verified.

## 33.4 No online proof dependency

The mandatory verification workflow MUST be runnable without a remote solver or remote theorem-proving service. Required tools, libraries, checkers, models, and evidence MUST be locally available or reproducibly provisioned before the verification run.

Network access MAY be used to acquire pinned source artifacts in a controlled preparation phase. The actual certification run MUST use the declared, integrity-checked toolchain and MUST NOT trust an unverified remote solver answer.

The production executable MUST NOT contact a solver, theorem prover, proof repository, or formal-verification service.

## 33.5 Formal-verification scheduling

Formal verification MAY run:

- Before compilation for source-level specification and proof obligations that do not depend on the candidate binary.
- After compilation for object-code, linked-binary, ABI, or translation-validation obligations.
- In separate CI jobs isolated from the compiler process.
- As a dedicated offline certification run.

Regardless of scheduling, the exact final release artifact MUST be the artifact bound to the completed certification package. Any change to source, flags, compiler, linker, dependencies, generated code, target, or binary invalidates the affected proof and validation evidence.

## 33.6 Toolchain responsibilities remain unchanged

- Lean 4 remains the normative specification and proof environment.
- HOL4 remains the independent formal assurance environment.
- Z3 remains mandatory for applicable automated verification conditions.
- Z3 results MUST be checked as specified in Part XX.
- Other solvers MAY provide supplemental counterexamples or supporting analysis but MUST NOT replace required Lean, HOL4, or Z3 obligations.

The project MUST NOT interpret separation from compilation as permission to omit any tool, obligation, proof artifact, independent check, or release gate.

## 33.7 Formal tools do not optimize production code

The formal-verification workflow MUST NOT rewrite or tune the production executable as an unreviewed side effect.

A proof-guided source change MUST be proposed as a normal source change, reviewed, compiled through the ordinary AOT pipeline, benchmarked as a new candidate, and formally verified as a new artifact.

The proof tools establish properties. The compiler produces code. The benchmark system measures performance. The release gate combines their independent evidence.

---

# PART XXXIV — FORMAL VERIFICATION ENGINEERING DETAILS

# 34. SPECIFICATION, PROOF, SMT, AND ARTIFACT CORRESPONDENCE

The mandatory formal-verification toolchain MUST be engineered as a first-class project subsystem. This part expands the roles, traceability, and evidence required by Part XX without changing its mandatory status.

## 34.1 Requirement decomposition

Every requirement MUST receive a unique identifier and be decomposed into atomic proof obligations where practical.

Each obligation MUST identify:

- Requirement identifier.
- Component identifier.
- Formal state and input domains.
- Preconditions.
- Postconditions.
- Invariants.
- Relevant transition relation.
- Environmental assumptions.
- Failure outcomes.
- Required proof method.
- Required tool or tools.
- Dependencies on other obligations.
- Evidence artifact path and hash.
- Current status.

Statuses MUST be one of: `NOT_STARTED`, `IN_PROGRESS`, `PROVED`, `FAILED`, `INCONCLUSIVE`, or `INVALIDATED`. Only `PROVED` satisfies a mandatory obligation. `INCONCLUSIVE` includes timeout, solver `unknown`, interrupted proof, unsupported theory, resource exhaustion, and missing evidence.

## 34.2 Specification independence

Specifications MUST describe intended behavior rather than merely restate implementation steps.

The review MUST look for:

- Preconditions copied from the implementation without justification.
- Postconditions too weak to establish the requirement.
- Assumptions that exclude valid inputs.
- Missing failure transitions.
- Invariants that are never initialized or preserved.
- Circular definitions.
- A specification that changes whenever the implementation fails, without an independent requirements justification.

A specification MUST NOT be weakened solely to make a proof succeed.

## 34.3 Lean 4 project structure

The Lean project MUST be organized so that the formal model, implementation correspondence, proof theorems, and imported assumptions are reviewable.

Each component SHOULD have separate modules for:

- Abstract data types and mathematical definitions.
- Input and output domains.
- State and transition systems.
- Preconditions and postconditions.
- Invariants.
- Functional-correctness theorems.
- Termination and resource arguments.
- Numerical properties.
- Concurrency properties.
- Failure and recovery behavior.
- Refinement or correspondence to lower-level models.

Lean proofs MUST be checked by the approved Lean kernel. The use of tactics is allowed, but the resulting theorem must be accepted by the trusted kernel and its axiom dependencies audited.

`sorry`, `admit`, unapproved axioms, unsafe proof shortcuts, unchecked oracles, and untrusted kernel modifications remain BANNED in certification artifacts.

## 34.4 HOL4 independent model

HOL4 MUST be independently developed for the obligations specified by Part XX. Its model MUST not merely mirror Lean syntax or consume Lean proof output as an oracle.

The project MUST establish a semantic correspondence between the Lean and HOL4 models. That correspondence MUST be proved and independently reviewed.

The HOL4 proof package MUST record:

- HOL4 version and kernel identity.
- Imported theory versions.
- Axiom and definitional-extension dependencies.
- The independent model.
- Contract theorems.
- Critical invariant theorems.
- Correspondence theorem and assumptions.
- Reproducible proof commands.

HOL4 kernel checking is mandatory. A duplicate theorem name or copied proof statement is not independent assurance.

## 34.5 Z3 verification-condition generation

Every Z3 query MUST be traceable to a formal obligation. The verification-condition generator MUST record the mapping from the source-level property and formal model to the SMT-LIB query or equivalent exact solver input.

Each query record MUST include:

- Obligation identifier.
- Exact query text or binary input representation.
- SMT logic selected.
- Solver version and executable identity.
- Command-line options and parameters.
- Timeout and resource limits.
- Assumptions and declarations.
- Expected result class.
- Actual result.
- Proof object or certificate when applicable.
- Independent certificate-check result.
- Counterexample model when satisfiable and meaningful.

A generated query MUST be reviewed for missing assumptions, incorrect sorts, unintended integer/bit-vector coercions, and mismatch with C++ semantics.

## 34.6 Z3 result interpretation

For a verification condition that requires impossibility of a counterexample:

- `unsat` is a candidate proof result and is accepted only after the proof evidence is independently checked or reconstructed in Lean/HOL4 as required by Part XX.
- `sat` is a counterexample and MUST fail the obligation unless the query was intentionally asking for a witness.
- `unknown` is inconclusive and MUST fail the obligation.
- Timeout, interruption, resource exhaustion, unsupported theory, malformed query, or certificate-check failure MUST fail the obligation.

The project MUST NOT treat a textual `unsat` response as independently checked proof evidence.

## 34.7 Integer and bit-vector semantics

SMT queries MUST use the correct semantic domain.

- Mathematical integers are unbounded.
- C++ fixed-width unsigned integers have modulo behavior under the language rules.
- Signed integer overflow is undefined behavior and MUST NOT be modeled as ordinary wraparound unless the implementation uses a distinct defined representation or operation.
- Bit-vector arithmetic and integer arithmetic are not interchangeable.
- Shift operations have language-specific constraints.
- Narrowing conversions and sign conversions require explicit treatment.

Every arithmetic obligation MUST identify the exact C++ type width, signedness, conversion sequence, and overflow condition represented in the model.

## 34.8 Floating-point SMT semantics

Floating-point obligations MUST use a model appropriate to the operation and declared rounding behavior. Real arithmetic is not a substitute for IEEE-style floating-point semantics when rounding, NaN, infinity, signed zero, subnormal values, or FMA behavior matters.

Any abstraction from floating point to real arithmetic MUST include a proved error relation sufficient for the intended property. Unjustified real-number reasoning MUST NOT be accepted as proof of machine floating-point behavior.

## 34.9 Arrays, memory, and aliasing models

The formal memory model MUST represent the properties needed by the proof, including:

- Object identity.
- Object lifetime.
- Bounds.
- Alignment.
- Ownership.
- Read/write permissions.
- Aliasing relationships.
- Pointer validity.
- Allocation and deallocation.
- Concurrent access where applicable.

An abstract array model may be sufficient for an algorithmic property, but it does not automatically prove that the C++ implementation accesses valid objects. The refinement from concrete memory behavior to the abstract model MUST be established.

## 34.10 Concurrency formalization

Concurrent components MUST model the relevant state transitions and memory-ordering semantics.

The proof MUST address where applicable:

- Data-race freedom.
- Happens-before relations.
- Atomic modification order.
- Release/acquire synchronization.
- Sequentially consistent ordering where used.
- Lock invariants.
- Condition-variable predicates and wakeups.
- Cancellation and shutdown.
- Resource reclamation.
- ABA behavior.
- Deadlock freedom.
- Liveness and starvation conditions.
- Queue capacity and saturation.
- All permitted interleavings under the declared model.

Testing only a finite number of thread schedules is not an unbounded concurrency proof.

## 34.11 Termination and liveness

Every function or operation required to terminate MUST have a termination proof for all admissible inputs.

For service loops and intentionally long-lived processes, safety MUST hold for every finite execution prefix. Liveness properties MUST state fairness assumptions and the exact progress guarantee, such as whether every accepted task eventually completes or whether starvation is merely bounded under specified assumptions.

A timeout in a test does not prove termination or nontermination.

## 34.12 Resource proofs

Resource properties MUST be expressed as functions or invariants over input size and execution state where possible.

Examples include:

- Maximum number of live objects.
- Maximum queued work.
- Upper bound on temporary memory.
- Number of allocations as a function of operations.
- Maximum recursion depth where the domain is bounded.
- Upper bound on message count and payload size.
- Resource release on failure and cancellation.

A fixed capacity is legitimate only when it is part of the declared product contract and is enforced. An arbitrary capacity introduced solely to simplify a proof is not legitimate.

## 34.13 Source-to-binary refinement

The proof chain MUST bind the exact source and build configuration to the exact executable.

The chain MUST account for:

- Preprocessing and macro expansion.
- Templates and instantiated specializations.
- Modules and header units where used.
- Compiler front-end and language semantics.
- Optimization passes.
- LTO and PGO transformations.
- Instruction selection and register allocation.
- Assembly and object generation.
- Link-time transformations.
- Relocations and ABI behavior.
- Loader and runtime behavior relevant to the claim.

A successful compilation does not establish semantic preservation. A compiler version number does not establish translation correctness. A source-level Lean proof alone does not prove the emitted machine code has the same behavior.

## 34.14 Translation validation

Where a verified compiler is not used, the project MUST use an approved method to validate the translation of the exact artifact or invoke the strict impossibility exception process defined in Part XX.7 without misrepresenting the binary as fully verified.

Translation validation MUST identify:

- Input program and compilation manifest.
- Output object or executable.
- Formal source semantics.
- Target instruction semantics.
- Assumptions about the ABI and runtime.
- Transformation correspondence evidence.
- Checker identity and version.
- Validation result.

A diff of assembly, successful tests, compiler conformance results, or a reputation-based argument is not translation validation.

## 34.15 Trusted computing base

The proof package MUST list every trusted element, including:

- Lean kernel.
- HOL4 kernel.
- Z3 proof checker or certificate checker.
- Formal semantics libraries.
- Parsers for proof and solver formats.
- Compiler or translation-validation checker.
- Hardware and ISA models.
- Runtime and ABI assumptions.
- Any axioms, oracles, or external contracts.

The TCB MUST be minimized. Each element MUST have a purpose, exact version, integrity mechanism, and assurance argument. An element outside the TCB MUST be verified against a contract rather than trusted informally.

## 34.16 Proof artifact integrity

Every proof artifact MUST be bound to:

- Source revision.
- Specification revision.
- Formal model revision.
- Toolchain manifest.
- Dependency identities.
- Build manifest where relevant.
- Candidate artifact hash where relevant.
- Proof dependency graph.

Proof caches MAY be used only if the cache key and provenance include every relevant dependency and the theorem is checked by the approved kernel or certificate checker. A cache hit is not proof validation.

## 34.17 Independent review

Formal specifications, key proof strategies, solver encodings, axioms, and source-to-binary correspondence methods MUST receive independent review.

The reviewer MUST look for unsound assumptions, circularity, incomplete domains, accidental vacuity, mismatched bit widths, missing interleavings, omitted failures, and proof artifacts that are not bound to the candidate release.

## 34.18 Formal-verification failure policy

Every mandatory proof obligation MUST have exactly one final certification status: `PROVED` or `NOT PROVED`.

The following MUST NOT be represented as passing:

- A theorem that has not been kernel checked.
- An SMT query that has no independently checked proof evidence where required.
- A solver result of `unknown`.
- A proof that depends on an unapproved axiom.
- A stale proof artifact.
- A proof for a different source revision or binary.
- A bounded exploration offered in place of an unbounded proof.
- A test campaign offered in place of a proof.
- An unreviewed impossibility claim.

The release gate MUST fail closed.

---

# PART XXXV — PERFORMANCE OPTIMIZATION PROCEDURE AND REVIEW STANDARD

# 35. EVERY OPTIMIZATION MUST FOLLOW A TRACEABLE EXPERIMENT

Optimizations MUST be introduced as controlled engineering changes. The project MUST preserve the ability to explain why a change exists, what bottleneck it addresses, what evidence supports it, and what correctness obligations it affects.

## 35.1 Optimization proposal

A performance proposal MUST state:

- Target component and hot path.
- Measured baseline.
- Bottleneck hypothesis.
- Evidence supporting the hypothesis.
- Proposed change.
- Expected performance mechanism.
- Expected downside or regression risk.
- Correctness and numerical implications.
- Security implications.
- Binary-size impact.
- Memory impact.
- Build configuration impact.
- Formal proof obligations affected.
- Benchmark plan.

A proposal MUST NOT begin with “this code looks slow” as its only evidence.

## 35.2 Baseline capture

Before a material optimization, capture:

- Baseline binary hash.
- Baseline source revision.
- Build manifest.
- Benchmark commands and data.
- Raw measurement samples.
- Hardware and operating environment.
- Relevant performance counters.
- Current correctness and proof status.

## 35.3 One major variable at a time

Where practical, change one major performance variable per experiment. Combining unrelated algorithm, data-layout, compiler-flag, and concurrency changes makes causality difficult to establish.

Multiple changes MAY be combined when they are technically inseparable, but the rationale MUST be recorded and the resulting attribution limitations acknowledged.

## 35.4 Correctness before performance acceptance

A candidate MUST pass functional, boundary, sanitizer, static-analysis, security, numerical, and applicable formal checks before a performance improvement is accepted as compliant.

A faster incorrect program MUST be rejected.

## 35.5 Performance acceptance

An optimization is accepted only when:

- The benchmark is valid.
- The measured improvement exceeds uncertainty or is otherwise statistically supported.
- The result applies to the declared workload.
- No hard performance objective is violated elsewhere.
- Memory, binary size, startup, energy, and tail-latency trade-offs are understood.
- Correctness and numerical contracts are preserved.
- The formal proof graph is updated and complete.
- The release artifact is the artifact that was measured and verified.

## 35.6 Performance regression investigation

A regression investigation MUST determine whether the cause is:

- Algorithmic work increase.
- More memory traffic.
- Worse locality.
- More branch misses.
- Different instruction selection.
- Register spills.
- Code-size growth.
- Loss of vectorization.
- Increased synchronization.
- Thread oversubscription.
- Allocator behavior.
- System-call or I/O behavior.
- Compiler or dependency change.
- Hardware or operating-system drift.
- Benchmark noise or invalid measurement.

The team MUST NOT dismiss a real regression as noise without evidence.

## 35.7 Optimization removal

An optimization SHOULD be removed when:

- It no longer produces measurable benefit.
- The relevant workload has changed.
- The target hardware has changed.
- It adds more proof or maintenance burden than its value justifies.
- A compiler or library update makes it redundant.
- It causes regressions elsewhere.
- Its original performance claim cannot be reproduced.

Removal of an optimization is itself a change and MUST be tested and benchmarked.

## 35.8 Code review requirements

A performance-critical review MUST include:

- Algorithm and complexity review.
- Data-layout and allocation review.
- Generated-code review where applicable.
- Benchmark review.
- Numerical review.
- Concurrency review where applicable.
- Security review.
- Formal-proof impact review.
- Target-profile compatibility review.

Approval MUST be based on evidence rather than the seniority or confidence of the author.

---

# PART XXXVI — RELEASE CERTIFICATION MATRIX

# 36. PERFORMANCE AND FORMAL ASSURANCE ARE SEPARATE, JOINTLY REQUIRED GATES

A release is certified only when every applicable gate passes. Performance compliance and formal correctness are distinct properties. Neither substitutes for the other.

## 36.1 Independent gate model

| Gate | Question | Passing evidence |
|---|---|---|
| Specification | Is the intended behavior precise? | Approved requirements and formal contracts |
| Source correctness | Does the implementation satisfy the model? | Tests, analysis, and formal refinement proofs |
| Lean | Are normative theorems kernel checked? | Lean proof package and dependency audit |
| HOL4 | Is independent assurance complete? | HOL4 kernel-checked model and correspondence proof |
| SMT | Are applicable VCs discharged soundly? | Exact Z3 queries and independently checked proof evidence |
| Build | Was the candidate built as declared? | Reproducible build manifest and artifact identity |
| Binary correspondence | Is the exact executable tied to the specification? | Verified compiler or checked translation validation |
| Security | Are threat-model requirements satisfied? | Review, analysis, tests, and formal obligations |
| Numerical | Are numerical guarantees satisfied? | Error analysis, tests, and formal obligations |
| Performance | Does it meet its declared performance contract? | Reproducible benchmark package |
| Deployment | Does the release environment satisfy assumptions? | Deployment manifest and acceptance checks |

All mandatory gates MUST pass. A pass in one gate MUST NOT be used to excuse a failure in another.

## 36.2 Candidate artifact identity

The candidate executable MUST have a cryptographic hash. The release manager MUST verify that:

- The measured benchmark binary has the same hash as the candidate release binary.
- The formally verified binary has the same hash as the candidate release binary.
- The deployment package contains that binary and its declared dependencies.
- No post-verification rewriting, stripping, signing, patching, or repackaging changed executable content without rerunning the affected verification steps.

If signing or packaging modifies the executable or its loadable contents, the resulting artifact MUST be identified and validated accordingly.

## 36.3 Release decision

A candidate may be classified as:

- **PERFORMANCE VERIFIED:** all required performance measurements pass.
- **FORMALLY VERIFIED:** all mandatory formal obligations pass under Part XX.
- **SECURITY VERIFIED:** all mandatory security conditions pass.
- **RELEASE CERTIFIED:** all applicable gates pass for the exact artifact.
- **NOT CERTIFIED:** one or more mandatory obligations are absent, failed, inconclusive, stale, or invalidated.

The term “release certified” MUST NOT be used when any mandatory gate remains unresolved.

## 36.4 Post-release changes

Any change to source, compiler, linker, flags, PGO profile, dependency, target ISA, generated code, binary, or deployment assumption MUST be assessed for impact.

Where a change affects performance, the relevant benchmarks MUST be rerun. Where a change affects formal semantics or the artifact correspondence, the affected proof obligations MUST be regenerated and checked. Where a change affects security, numerical behavior, or external assumptions, the relevant gates MUST be repeated.

## 36.5 Post-release monitoring

Production monitoring MAY detect drift in latency, throughput, memory, allocation, error rates, resource usage, and hardware environment.

Monitoring is not a substitute for proof or pre-release benchmarking. A production observation MUST trigger investigation when it indicates a contract violation or unexplained regression.

---

# APPENDIX A — REQUIRED TARGET PROFILE TEMPLATE

The following is an illustrative structure. Projects MAY use another machine-readable format, but MUST preserve the information represented here.

```toml
[profile]
id = "<unique-profile-id>"
name = "<human-readable-name>"
release_class = "performance"
executable_kind = "native-aot"

[target]
architecture = "<architecture>"
isa_baseline = "<minimum-required-isa>"
microarchitecture_scope = "<exact-model-or-declared-family>"
os = "<operating-system>"
os_minimum = "<minimum-supported-version>"
abi = "<abi>"
object_format = "<object-format>"

[toolchain]
compiler = "<compiler-and-version>"
linker = "<linker-and-version>"
standard_library = "<implementation-and-version>"
build_system = "<build-system-and-version>"

[optimization]
optimization_level = "<measured-choice>"
lto = "<off-thin-full>"
pgo = "<off-or-profile-id>"
architecture_flags = "<exact-flags>"
floating_point_policy = "<strict-or-declared-contract>"

[workload]
name = "<workload-id>"
input_domain = "<formal-domain-reference>"
representative_corpus = "<corpus-id-or-generator-revision>"
input_distribution = "<distribution-description>"

[performance]
primary_metric = "<latency-throughput-startup-memory-energy>"
acceptance_rule = "<metric-threshold-and-statistic>"
secondary_metrics = ["<metric-1>", "<metric-2>"]

[numerical]
precision = "<required-precision>"
error_contract = "<formal-contract-reference>"
determinism = "<bitwise-deterministic-tolerance-or-permitted-variation>"

[formal]
lean_version = "<pinned-version>"
hol4_version = "<pinned-version>"
z3_version = "<pinned-version>"
proof_manifest = "<proof-manifest-id>"
```

---

# APPENDIX B — REQUIRED BENCHMARK RECORD TEMPLATE

Every material benchmark SHOULD emit a machine-readable record with at least:

```toml
[benchmark]
id = "<unique-benchmark-id>"
name = "<operation-or-workload>"
revision = "<source-revision>"
binary_sha256 = "<candidate-binary-hash>"
benchmark_source_sha256 = "<benchmark-source-hash>"
input_corpus_sha256 = "<corpus-hash-or-generator-identity>"

[environment]
cpu = "<cpu-model>"
microcode = "<microcode-if-available>"
os = "<os-and-kernel>"
compiler = "<compiler-version>"
linker = "<linker-version>"
isa = "<effective-isa>"
frequency_policy = "<policy>"
affinity = "<affinity-policy>"
numa_policy = "<numa-policy>"
hardware_smt = "<enabled-disabled-or-unknown>"
background_load = "<controlled-or-described>"

[method]
measurement = "<wall-time-cycles-throughput-tail-latency>"
setup_included = false
warmup_policy = "<description>"
cache_state = "<cold-warm-streaming-or-other>"
process_runs = 0
samples_per_run = 0
summary_statistic = "<median-p95-mean-or-other>"
outlier_policy = "<predeclared-rule>"

[result]
baseline = "<baseline-identity>"
candidate = "<candidate-identity>"
unit = "<unit>"
value = 0.0
uncertainty = "<interval-or-estimate>"
raw_data = "<artifact-reference>"
```

Zero values above are placeholders and MUST be replaced with measured values. A production benchmark record MUST NOT contain placeholder values.

---

# APPENDIX C — REQUIRED OPTIMIZATION REVIEW TEMPLATE

Every material optimization SHOULD answer the following questions in its review record:

1. What exact operation was slow?
2. What evidence establishes that it is a significant contributor to total cost?
3. Is the bottleneck algorithmic, compute-bound, memory-bound, branch-bound, synchronization-bound, I/O-bound, startup-bound, or unknown?
4. What is the current complexity and resource model?
5. What alternative algorithms or representations were considered?
6. What machine-level behavior is expected to change?
7. Which generated instructions or memory operations changed?
8. Did register pressure, code size, or dependency depth change?
9. Did memory traffic, cache behavior, or TLB behavior change?
10. Did branch prediction or synchronization behavior change?
11. What is the measured result across representative inputs?
12. What uncertainty remains in the result?
13. Did any workload class regress?
14. Did memory, binary size, startup, energy, or tail latency regress?
15. Did numerical behavior change?
16. Did concurrency behavior change?
17. Did security properties change?
18. Which formal obligations were added, invalidated, or regenerated?
19. Is the exact measured artifact the exact verified and released artifact?
20. What evidence supports retaining this optimization over the simpler prior implementation?

An optimization review that cannot answer the relevant questions MUST be marked incomplete.

---

# APPENDIX D — TERMINOLOGY AND DISAMBIGUATION

**AOT (ahead-of-time compilation):** Compilation that produces machine code before production execution.

**JIT (just-in-time compilation):** Runtime compilation or specialization of code during execution. BANNED in the production execution model.

**SMT solver:** A Satisfiability Modulo Theories engine, such as Z3, used to reason about logical constraints and verification conditions. Mandatory in the applicable formal-verification role defined by Part XX. It is not a compiler phase or production runtime dependency.

**CPU SMT:** Simultaneous multithreading, a processor capability that allows multiple hardware threads to share a physical core. It is distinct from SMT solving and is governed by Part XXVI.

**Lean 4:** The normative formal specification and proof environment required by Part XX.

**HOL4:** The independent formal assurance environment required by Part XX.

**Z3:** The SMT solver required for applicable verification-condition discharge under Part XX.

**Translation validation:** Independent validation that a particular compiler translation or produced artifact preserves the specified semantics. It is tied to the exact candidate artifact.

**TCB (trusted computing base):** The elements whose correct operation or axioms are trusted by the verification argument.

**Hot path:** A code path responsible for a material portion of execution cost or a strict latency requirement, identified by measurement or a justified execution model.

**Working set:** The set of data actively used during a relevant execution interval.

**False sharing:** Coherence traffic caused by independent data that share a cache-coherence unit, commonly a cache line.

**LTO:** Link-time optimization, an ahead-of-time optimization stage that can use information across translation units.

**PGO:** Profile-guided optimization, an ahead-of-time optimization process guided by recorded execution profiles.

**Performance evidence:** Reproducible measurements tied to a specific artifact, target, workload, and method.

---

# FINAL EDITION 5.2 DIRECTIVE

IC23-PX is a performance-first standard for native C++23 software. It requires the project to minimize unnecessary computation, data movement, dependency depth, instruction and front-end pressure, allocation, synchronization, system interaction, and deployment overhead for the declared workload and hardware target.

The production executable is ahead-of-time compiled native code. It does not JIT-compile, dynamically generate application machine code, invoke Lean 4, invoke HOL4, invoke Z3 or another SMT solver, run a proof assistant, or depend on a remote proof or optimization service.

Formal verification is nevertheless mandatory. Lean 4, HOL4, and Z3 retain their required responsibilities. They operate through a separate, offline verification and certification workflow, outside ordinary compilation and linking. Their proofs, solver evidence, independent checks, source-to-binary correspondence, and exact-artifact traceability remain mandatory release requirements under Part XX and Parts XXXIII–XXXIV.

The compiler produces the candidate executable. The formal-verification workflow proves the required properties and validates the correspondence of the exact candidate artifact. The benchmark system measures its performance. The release gate requires all three forms of evidence to agree on the same source revision, build configuration, target, and executable identity.

No performance claim is accepted without reproducible measurement. No correctness claim is accepted merely because a program passes tests. No formal claim is accepted merely because a solver prints `unsat`. No release is certified when a mandatory proof is missing, a result is inconclusive, the binary identity differs, or a required performance or security condition fails.

**THE OBJECTIVE IS MAXIMUM MEASURED NATIVE EXECUTION PERFORMANCE FOR THE DECLARED TARGET, UNDER THE ORIGINAL MANDATORY FORMAL-VERIFICATION REQUIREMENTS, WITH ZERO FORMAL-SOLVER OR THEOREM-PROVER EXECUTION DURING ORDINARY COMPILATION, LINKING, OR PRODUCTION RUNTIME.**

**END OF IC23-PX — EDITION 5.2 — EXPANDED PERFORMANCE-FIRST STANDARD**
