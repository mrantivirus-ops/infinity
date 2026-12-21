# IC23
# THE EXTREME C++23 PERFORMANCE, PORTABILITY, AND ENGINEERING STANDARD

**Edition:** 4.0  
**Classification:** Mandatory, Universal Engineering Specification  
**Language:** ISO C++23  
**Primary objective:** Maximum formally verified performance with minimum computational overhead.  
**Secondary objectives:** Unbounded formal verification, complete failure-condition accounting, portability, hardware adaptability, memory safety, numerical correctness, scalability, and reproducibility.  
**Enforcement:** Mandatory for every production component.

---

# 0. THE FUNDAMENTAL PHILOSOPHY

IC23 is not a conventional coding style guide.

It is a set of engineering restrictions designed to prevent programmers from introducing unnecessary computational costs, inefficient algorithms, poor memory layouts, unsafe operations, and unoptimized implementations.

The standard applies universally.

There are:
- No performance tiers.
- No privileged functions.
- No unimportant production code.
- No automatic exemptions for small components.
- No permission to write inefficient code because optimization is supposedly unnecessary.
- No permission to assume that a compiler will fix poor source code.
- No permission to assume that faster-looking source code generates faster machine code.

Every production component must satisfy the same requirements.

## 0.1 Target hardware

The standard must accommodate:

| Hardware | Required objective |
|---|---|
| Extremely low-powered computers | Minimize resource requirements and remain functional. |
| Older CPUs | Avoid unsupported instructions and unnecessary hardware assumptions. |
| Modern desktops | Exploit available instruction-level and memory-level performance. |
| Workstations | Use available parallelism and memory bandwidth effectively. |
| Servers | Maximize throughput and control resource contention. |
| Multi-socket systems | Account for NUMA and memory locality. |
| HPC systems | Support large-scale computation and parallel execution. |
| Computing clusters | Support distributed workloads and communication-efficient algorithms. |
| Heterogeneous systems | Use available CPUs, GPUs, and other supported accelerators. |

The program must not require the most powerful hardware to function.

The program must not unnecessarily restrict itself to the weakest hardware when faster capabilities are available.

## 0.2 The universal optimization principle

Every implementation must minimize:

1. Algorithmic complexity.
2. Instruction count.
3. Dependency-chain length.
4. Memory traffic.
5. Unnecessary cache misses.
6. Branch mispredictions.
7. Dynamic allocations.
8. Data copying.
9. Pointer indirection.
10. Synchronization overhead.
11. System-call overhead.
12. Unnecessary abstraction overhead.
13. Resource contention.
14. Communication overhead.
15. Binary size where it affects deployment or execution.

These are optimization objectives, not excuses to compromise correctness.

## 0.3 Rule classification

| Classification | Meaning |
|---|---|
| BANNED | Prohibited in production code. |
| RESTRICTED | Requires explicit technical justification and review. |
| ALLOWED | Permitted when its documented conditions are satisfied. |
| REQUIRED | Mandatory. |
| PREFERRED | Default choice unless evidence supports another approach. |

No rule may be bypassed through undocumented compiler settings, macros, external scripts, or dependencies.

---

# PART I: PORTABILITY AND HARDWARE ADAPTATION

# 1. UNIVERSAL EXECUTION ARCHITECTURE

## 1.1 Portable baseline

Every application must have a valid portable implementation.

The portable implementation must:
- Use standard C++23 facilities.
- Avoid mandatory architecture-specific instructions.
- Avoid assumptions about processor vendor.
- Avoid assumptions about cache size.
- Avoid assumptions about memory capacity.
- Avoid assumptions about core count.
- Avoid assumptions about operating-system scheduling.
- Avoid assumptions about hardware vector width.
- Avoid assumptions about endianness.
- Avoid assumptions about pointer width.
- Avoid assumptions about alignment beyond documented guarantees.

The portable implementation establishes the minimum supported execution environment.

## 1.2 Runtime hardware detection

Hardware-specific optimizations must be selected according to verified capabilities.

Permitted detection mechanisms include:

- Standard-library facilities where available.
- Operating-system capability interfaces.
- Compiler-supported CPU feature detection.
- Architecture-specific feature detection.
- Device discovery interfaces.

Hardware detection must never execute an unsupported instruction merely to determine whether that instruction is supported.

## 1.3 Runtime dispatch

The implementation may contain multiple implementations of an algorithm.

For example:

```cpp
enum class ComputeBackend {
    Portable,
    ScalarOptimized,
    Vectorized,
    Accelerator
};
```

The selection must be based on:

- Hardware support.
- Workload size.
- Memory availability.
- Execution cost.
- Required numerical behavior.
- Available parallelism.

The selection mechanism must itself be efficient.

Repeatedly performing expensive hardware detection inside an inner computational loop is BANNED.

## 1.4 No hardware assumptions

The following are BANNED:

```cpp
constexpr std::size_t CPU_CORES = 16;
constexpr std::size_t CACHE_SIZE = 32 * 1024;
constexpr std::size_t SIMD_WIDTH = 8;
```

These values must not be treated as universal hardware properties.

Configuration constants are allowed when they represent actual application requirements rather than fabricated hardware facts.

## 1.5 Graceful capability degradation

If an optimized implementation is unavailable, the application must use a valid alternative.

Missing SIMD support must not prevent execution.

Missing accelerator support must not prevent execution.

Missing distributed-computing infrastructure must not prevent execution in the supported standalone configuration.

## 1.6 Operating-system portability

Platform-specific code must be isolated behind clearly defined interfaces.

Platform-specific implementations must not leak assumptions into portable application code.

Required supported platform configurations must be declared by the project.

Portability does not mean claiming support for an operating system on which the application has never been built or tested.

---

# PART II: ABSOLUTE PROHIBITIONS

# 2. UNIVERSAL BANNED PRACTICES

The following are prohibited unless a specific rule explicitly authorizes an exception.

## 2.1 Language and syntax

| Practice | Status |
|---|---|
| Undefined behavior | BANNED |
| Unspecified behavior relied upon for correctness | BANNED |
| Implementation-defined behavior relied upon without a documented platform contract | BANNED |
| C-style casts | BANNED |
| `goto` | BANNED |
| Variable-length arrays | BANNED |
| Uncontrolled macros | BANNED |
| Macro-based functions | BANNED |
| Macro-based generic algorithms | BANNED |
| `const_cast` | BANNED |
| Unsafe type punning | BANNED |
| Unnecessary `volatile` | BANNED |
| Uncontrolled inline assembly | BANNED |
| Unnecessary compiler-specific extensions | BANNED |
| Unjustified forced inlining | BANNED |
| Unnecessary template complexity | BANNED |
| Unnecessary template instantiation | BANNED |
| Hidden control flow | BANNED |
| Unexplained compiler attributes | BANNED |
| Compiler-specific assumptions without validation | BANNED |

## 2.2 Memory management

| Practice | Status |
|---|---|
| Use-after-free | BANNED |
| Double free | BANNED |
| Double destruction | BANNED |
| Dangling references | BANNED |
| Dangling views | BANNED |
| Out-of-bounds access | BANNED |
| Buffer overflow | BANNED |
| Uninitialized reads | BANNED |
| Invalid object lifetime | BANNED |
| Invalid pointer arithmetic | BANNED |
| Invalid alignment | BANNED |
| Unnecessary allocations | BANNED |
| Unnecessary memory copies | BANNED |
| Unbounded memory growth | BANNED |
| Uncontrolled resource ownership | BANNED |
| Memory leaks | BANNED |
| Unnecessary pointer chasing | BANNED |
| Unnecessary temporary buffers | BANNED |

## 2.3 Algorithms

| Practice | Status |
|---|---|
| Unnecessarily inferior algorithmic complexity | BANNED |
| Redundant computation | BANNED |
| Repeated identical lookups | BANNED when safely avoidable |
| Repeated unnecessary conversions | BANNED |
| Unnecessary sorting | BANNED |
| Repeated sorting of unchanged data | BANNED |
| Repeated reconstruction of unchanged objects | BANNED |
| Unnecessary nested iteration | BANNED |
| Unnecessary intermediate collections | BANNED |
| Unbounded recursion | BANNED |
| Unnecessary work inside loops | BANNED |
| Unjustified algorithmic duplication | BANNED |
| Unverified algorithmic optimizations | BANNED |

## 2.4 Concurrency

- Data races.
- Uncontrolled thread creation.
- Unnecessary locking.
- Deadlocks.
- Lock-order ambiguity.
- Unbounded synchronization waits.
- Unjustified busy waiting.
- Incorrect atomic memory ordering.
- Unsafe shared mutable state.
- Unnecessary thread migration.
- Uncontrolled task queues.
- Unbounded work submission.
- Unverified lock-free algorithms.

All are BANNED.

## 2.5 Build and engineering

- Unexplained compiler warnings.
- Suppressed failing tests.
- Unpinned production dependencies.
- Unreviewed build flags.
- Unreproducible release configurations.
- Unverified performance claims.
- Unreviewed security exceptions.
- Undocumented hardware assumptions.
- Silent performance regressions.
- Uncontrolled third-party code.
- Unnecessary runtime dependencies.
- Hardcoded secrets.
- Hardcoded environment-specific paths.
- Hardcoded machine-specific assumptions.

All are BANNED.

---

# PART III: C++23 FEATURE AUTHORIZATION

# 3. FEATURE PERMISSION MATRIX

No C++ feature is automatically good merely because it belongs to the language.

Every feature must be used according to its semantics, costs, and requirements.

## 3.1 Core language features

| Feature | Permission | Conditions |
|---|---|---|
| Classes and structs | ALLOWED | Clear ownership and layout. |
| Functions | REQUIRED | Explicit contracts. |
| Function overloading | ALLOWED | No ambiguous or surprising behavior. |
| Constructors | ALLOWED | Avoid unnecessary work. |
| Destructors | ALLOWED | Correct RAII. |
| Inheritance | RESTRICTED | Justified polymorphic or structural design. |
| Virtual functions | ALLOWED | Cost and dispatch requirements understood. |
| Multiple inheritance | RESTRICTED | Avoid unnecessary complexity. |
| Templates | REQUIRED when appropriate | Constrained and efficient. |
| Concepts | PREFERRED | Constrain generic interfaces. |
| Variadic templates | ALLOWED | No unnecessary instantiation. |
| Fold expressions | ALLOWED | Correct compile-time behavior. |
| `constexpr` | PREFERRED | Genuine compile-time evaluation. |
| `consteval` | ALLOWED | Compile-time execution is required. |
| `constinit` | ALLOWED | Static initialization requirements. |
| `const` | REQUIRED | Where mutation is unnecessary. |
| `mutable` | RESTRICTED | Explicitly justified. |
| `friend` | RESTRICTED | Minimize access privileges. |
| Lambdas | ALLOWED | Avoid expensive captures. |
| Generic lambdas | ALLOWED | Appropriate generic use. |
| Coroutines | RESTRICTED | Allocation and scheduling costs understood. |
| Modules | ALLOWED | Build and dependency behavior verified. |
| Namespaces | REQUIRED | Avoid global namespace pollution. |
| Anonymous namespaces | ALLOWED | Internal linkage. |
| Exceptions | ALLOWED | Controlled error-boundary policy. |
| RTTI | ALLOWED | Actual runtime type identification required. |
| Operator overloading | RESTRICTED | Natural, predictable semantics. |
| User-defined literals | RESTRICTED | Clear semantic benefit. |
| Bit-fields | RESTRICTED | Layout and ABI considerations understood. |
| Unions | RESTRICTED | Object lifetime and active-member rules respected. |
| Placement construction | RESTRICTED | Correct alignment and lifetime management. |
| `thread_local` | RESTRICTED | Initialization and per-thread storage costs understood. |
| `volatile` | RESTRICTED | Hardware or specifically documented interface use only. |
| Inline assembly | RESTRICTED | Proven requirement and review. |
| `goto` | BANNED | No production use. |

## 3.2 Standard library features

| Facility | Permission | Conditions |
|---|---|---|
| `std::array` | PREFERRED | Fixed-size contiguous storage. |
| `std::vector` | PREFERRED | Dynamic contiguous storage. |
| `std::string` | PREFERRED | Owned text. |
| `std::string_view` | PREFERRED | Valid borrowed text. |
| `std::span` | PREFERRED | Valid borrowed contiguous memory. |
| `std::expected` | PREFERRED | Explicit success/error results. |
| `std::optional` | ALLOWED | Genuine optional values. |
| `std::variant` | ALLOWED | Explicit alternative types. |
| `std::tuple` | ALLOWED | Meaningful heterogeneous grouping. |
| `std::pair` | ALLOWED | Appropriate two-value representation. |
| `std::unique_ptr` | ALLOWED | Explicit exclusive ownership. |
| `std::shared_ptr` | RESTRICTED | Genuine shared ownership. |
| `std::weak_ptr` | RESTRICTED | Genuine observation of shared ownership. |
| `std::allocator` | ALLOWED | Appropriate allocation. |
| `std::pmr` | ALLOWED | Measured allocator strategy. |
| `std::map` | RESTRICTED | Justified ordered node-based lookup. |
| `std::set` | RESTRICTED | Justified ordered unique storage. |
| `std::unordered_map` | ALLOWED | Hashing and memory costs understood. |
| `std::unordered_set` | ALLOWED | Hashing and memory costs understood. |
| `std::flat_map` | PREFERRED when appropriate | Contiguous ordered storage. |
| `std::flat_set` | PREFERRED when appropriate | Contiguous ordered storage. |
| `std::list` | RESTRICTED | Node stability or insertion semantics justify it. |
| `std::forward_list` | RESTRICTED | Specific storage requirements justify it. |
| `std::deque` | ALLOWED | Segmented storage is suitable. |
| `std::vector<bool>` | BANNED | Use explicit bit or byte storage. |
| `std::bitset` | ALLOWED | Compile-time fixed bit storage. |
| `std::spanstream` | ALLOWED | Suitable bounded stream operations. |
| `std::format` | ALLOWED | Appropriate formatting. |
| `std::print` | ALLOWED | Appropriate output. |
| `std::regex` | RESTRICTED | Parsing and performance costs evaluated. |
| `std::function` | RESTRICTED | Type erasure and potential allocation evaluated. |
| `std::move_only_function` | ALLOWED | Appropriate move-only type erasure. |
| `std::bind` | RESTRICTED | Prefer explicit lambdas when clearer. |
| `std::chrono` | PREFERRED | Type-safe time operations. |
| `std::filesystem` | ALLOWED | Filesystem semantics and overhead understood. |
| `std::ranges` | ALLOWED | No unnecessary abstraction overhead. |
| `std::execution` | ALLOWED | Backend behavior and determinism verified. |
| `std::atomic` | ALLOWED | Correct memory ordering. |
| `std::mutex` | ALLOWED | Necessary synchronization. |
| `std::jthread` | PREFERRED | Managed thread lifetime. |
| `std::future` | RESTRICTED | Scheduling and synchronization costs understood. |
| `std::async` | RESTRICTED | Execution policy must be understood. |
| `std::coroutine_handle` | RESTRICTED | Lifetime and ownership explicitly managed. |
| `std::mdspan` | PREFERRED for suitable multidimensional views | Correct layout and lifetime. |
| `std::mdarray` | Not standard C++23 | Do not assume availability. |

## 3.3 C++23-specific features

The following C++23 features should be evaluated and used where they provide genuine value:

- `std::expected`
- `std::print`
- `std::println`
- `std::flat_map`
- `std::flat_multimap`
- `std::flat_set`
- `std::flat_multiset`
- `std::mdspan`
- `std::move_only_function`
- `std::byteswap`
- `std::to_underlying`
- `std::unreachable`
- `std::stacktrace`
- `std::start_lifetime_as`
- `std::is_scoped_enum`
- `std::forward_like`
- `std::invoke_r`
- `if consteval`
- Multidimensional subscript operators.
- Explicit object parameters.
- Deducing `this`.
- Static call operators.
- Static subscript operators.
- Extended `constexpr` functionality.
- Relaxed `constexpr` restrictions.
- `[[assume]]` where supported by the implementation and valid under its contract.

The project must verify actual compiler and standard-library support.

A feature being part of C++23 does not guarantee that every compiler implementation supports it completely.

---

# PART IV: NO MAGIC, NO HARDCODING

# 4. CONSTANT AND CONFIGURATION POLICY

## 4.1 Magic numbers

BANNED:

```cpp
if (count > 128) {
    // ...
}
```

Preferred:

```cpp
inline constexpr std::size_t MAX_BATCH_SIZE = 128;

if (count > MAX_BATCH_SIZE) {
    // ...
}
```

However, naming a number does not make an arbitrary number legitimate.

Every nontrivial constant must have an identifiable origin.

## 4.2 Permitted constant origins

Constants may originate from:

1. Mathematical definitions.
2. Application requirements.
3. Protocol specifications.
4. File format specifications.
5. Hardware capability detection.
6. User configuration.
7. Deployment configuration.
8. Measured workload characteristics.
9. Explicit safety limits.
10. Standard-defined requirements.

## 4.3 Banned hardcoding

BANNED:

- Machine-specific CPU counts.
- Machine-specific cache sizes.
- Fixed SIMD widths presented as universal.
- Environment-specific file paths.
- Credentials.
- Hostnames.
- Cluster addresses.
- Deployment-specific configuration.
- Arbitrary timeout values.
- Arbitrary retry counts.
- Arbitrary memory limits.
- Unexplained buffer sizes.
- Arbitrary thread counts.
- Unexplained performance thresholds.

## 4.4 Configuration

Configuration must be explicit and validated.

Configuration values must have:
- A defined type.
- A defined unit.
- A defined range.
- A defined default where appropriate.
- A documented source.
- Defined invalid-value behavior.

## 4.5 Compile-time configuration

`constexpr` configuration is allowed when values are genuinely invariant for the build.

Hardware properties that vary between machines must not be falsely represented as universal compile-time constants.

---

# PART V: ALGORITHMIC DOMINANCE

# 5. ALGORITHM REQUIREMENTS

Every significant algorithm must be selected through complexity analysis.

## 5.1 Required complexity documentation

Every significant algorithm must document:

- Best-case time complexity.
- Average-case time complexity.
- Worst-case time complexity.
- Space complexity.
- Allocation complexity.
- Input assumptions.
- Data distribution assumptions.
- Parallelization characteristics.

## 5.2 Algorithm selection

A theoretically superior algorithm is not automatically faster for every input size.

Selection must account for:

- Actual workload.
- Input distribution.
- Constant factors.
- Cache behavior.
- Memory bandwidth.
- Branch prediction.
- Allocation behavior.
- Parallelization overhead.
- Communication costs.

The chosen implementation must minimize total execution cost under the declared workload.

## 5.3 Banned algorithmic behavior

- Repeated linear lookup when a suitable indexed structure is demonstrably superior.
- Quadratic algorithms where a suitable asymptotically superior alternative exists for the required workload.
- Sorting unchanged data repeatedly.
- Recalculating immutable results.
- Repeatedly allocating temporary collections.
- Unnecessary nested loops.
- Unnecessary conversions between representations.
- Repeatedly processing identical input.
- Unnecessary intermediate representations.

## 5.4 Algorithm alternatives

When multiple algorithms are viable, the implementation must evaluate alternatives using realistic benchmarks.

The fastest implementation is not necessarily the most mathematically complicated one.

---

# PART VI: MEMORY AND DATA LAYOUT

# 6. MEMORY ENGINEERING

## 6.1 Allocation

Every allocation must be justified.

Avoid:

- Repeated heap allocation.
- Unnecessary container growth.
- Excessive allocator metadata.
- Unnecessary temporary objects.
- Excessive fragmentation.
- Per-element allocations when contiguous storage is appropriate.
- Allocation in repeated operations when reusable storage is possible.

There is no universal prohibition on dynamic allocation. The prohibition is against avoidable allocation and uncontrolled memory consumption.

## 6.2 Ownership

RAII is REQUIRED.

Prefer exclusive ownership.

Use raw pointers only for non-owning access with explicit lifetime guarantees.

Shared ownership requires a demonstrated ownership requirement.

## 6.3 Data-oriented design

Data structures must be designed around access patterns.

Evaluate:

- Array of Structures.
- Structure of Arrays.
- Array of Structures of Arrays.
- Packed representations.
- Contiguous storage.
- Segmented storage.
- Sparse storage.
- Compressed representations.

No representation is universally mandatory.

## 6.4 Cache optimization

Consider:

- Spatial locality.
- Temporal locality.
- Cache-line utilization.
- Memory bandwidth.
- TLB behavior.
- False sharing.
- Prefetching.
- NUMA locality.

Do not introduce manual cache optimizations without evidence.

## 6.5 Memory limits

Memory requirements must be measurable.

The program must expose or otherwise permit measurement of:

- Current memory consumption.
- Peak memory consumption.
- Allocation frequency.
- Allocation volume.
- Major data structure sizes.

The application must remain within its declared resource constraints.

---

# PART VII: SIMD AND MACHINE CODE

# 7. INSTRUCTION-LEVEL OPTIMIZATION

## 7.1 Mandatory optimization investigation

Relevant computational loops must be evaluated for:

- Compiler auto-vectorization.
- SIMD utilization.
- Instruction dependencies.
- Register pressure.
- Branch behavior.
- Memory access efficiency.
- Loop overhead.
- Function-call overhead.

## 7.2 SIMD

Portable scalar implementations are REQUIRED.

Optimized implementations may use:

- SSE.
- AVX.
- AVX2.
- AVX-512.
- ARM NEON.
- SVE.
- Other supported architecture-specific instruction sets.

The program must never assume these instruction sets are universally available.

## 7.3 Runtime dispatch

Optimized implementations must be selected only after verifying support.

Dispatch must not add substantial overhead to repeated operations.

## 7.4 Vectorization

Compiler optimization reports must be examined when vectorization is expected to benefit an algorithm.

Unexpected failure to vectorize must be investigated.

## 7.5 Branch optimization

Branchless code is not automatically faster.

Branch prediction behavior must be measured.

## 7.6 Inline assembly

Inline assembly is RESTRICTED to cases where compiler intrinsics and ordinary C++ cannot provide the required implementation.

## 7.7 Prefetching

Manual prefetching is RESTRICTED.

It must demonstrate a repeatable performance improvement.

## 7.8 Inlining

Artificial inlining is RESTRICTED.

Code size, instruction-cache behavior, register pressure, and call overhead must all be considered.

---

# PART VIII: PARALLEL AND DISTRIBUTED COMPUTING

# 8. SCALABILITY REQUIREMENTS

The standard must support both standalone and distributed execution.

## 8.1 CPU parallelism

Parallel algorithms must:

- Avoid unnecessary synchronization.
- Minimize task scheduling overhead.
- Avoid oversubscription.
- Account for available processing resources.
- Avoid excessive task fragmentation.
- Minimize shared mutable state.
- Preserve correctness.

## 8.2 Thread pools

Repeated thread creation is BANNED where a suitable managed execution model can eliminate that overhead.

Thread pools must not assume a fixed processor count.

## 8.3 NUMA

Multi-socket deployments must evaluate:

- Local memory allocation.
- Remote memory access.
- Thread affinity.
- Data placement.
- Work partitioning.
- Cross-socket communication.

NUMA optimization must be capability-driven.

## 8.4 Distributed memory

Cluster execution must minimize:

- Network transfers.
- Serialization.
- Message count.
- Synchronization barriers.
- Unnecessary data replication.
- Communication imbalance.

Distributed computing is not automatically faster than local execution.

The cost of moving data must be included in performance measurements.

## 8.5 MPI

MPI is permitted through an explicitly configured backend.

C++23 itself does not provide a standard distributed-memory cluster API.

An MPI implementation must have:

- Explicit initialization and finalization.
- Defined communication ownership.
- Valid message sizes.
- Error handling.
- Correct collective-operation semantics.
- Reproducible configuration.

## 8.6 GPU and accelerators

Accelerator backends may use:

- CUDA.
- HIP.
- SYCL.
- OpenCL.
- Other supported execution environments.

These are external technologies, not standard C++23 features.

The portable implementation must remain available where the accelerator is unavailable.

## 8.7 Scalability measurement

Cluster benchmarks must record:

- Number of compute nodes.
- Number of processors.
- Number of participating threads.
- Memory configuration.
- Network characteristics.
- Communication volume.
- Execution time.
- Parallel efficiency.
- Scaling behavior.

Strong scaling and weak scaling must be evaluated where relevant.

---

# PART IX: NUMERICAL AND DETERMINISTIC COMPUTING

# 9. NUMERICAL REQUIREMENTS

## 9.1 Floating-point behavior

Floating-point optimizations must account for:

- Rounding.
- Precision.
- NaN.
- Infinity.
- Signed zero.
- Overflow.
- Underflow.
- Subnormal values.
- Fused multiply-add.
- Floating-point environment.
- Accumulation error.

## 9.2 Fast math

The following are BANNED unless a numerical contract explicitly permits their behavior:

- `-ffast-math`
- `-Ofast`
- Equivalent relaxed floating-point transformations.

## 9.3 Reproducibility

Parallel reductions can produce different floating-point results because addition is not associative.

The project must explicitly define whether it requires:

- Bitwise reproducibility.
- Numerical reproducibility within a documented tolerance.
- Maximum throughput with permitted numerical variation.

## 9.4 Integer safety

Signed integer overflow is BANNED.

All potentially overflowing arithmetic must be proven safe or checked.

## 9.5 Deterministic algorithms

Where deterministic output is required, algorithms must not rely on unspecified execution ordering or nondeterministic scheduling effects.

---

# PART X: ERROR HANDLING

# 10. ERROR POLICY

## 10.1 Exceptions

Exceptions are ALLOWED.

Conditions:

- Resource ownership must remain correct during stack unwinding.
- Exceptions must not be used for ordinary expected control flow.
- Exception boundaries must be documented.
- Exceptions must not escape interfaces that promise `noexcept`.
- Third-party exception behavior must be understood.

A project may disable exceptions where its dependency and error-handling architecture supports doing so.

Exceptions are not automatically banned because their performance cost depends on the implementation and execution path.

## 10.2 std::expected

PREFERRED for explicit recoverable error results.

```cpp
#include <expected>

enum class Error {
    InvalidInput,
    Overflow,
    ResourceUnavailable
};

std::expected<int, Error> calculate(int input);
```

## 10.3 Error handling

BANNED:

- Silent error suppression.
- Ignored return values when the result matters.
- Invalid assumptions after failure.
- Unchecked external input.
- Unbounded retries.
- Uncontrolled recovery behavior.

## 10.4 noexcept

`noexcept` must accurately describe the function's failure contract.

It must not be applied indiscriminately.

---

# PART XI: SECURITY

# 11. IC23-SEC

Security requirements apply to all code.

## 11.1 Memory safety

BANNED:

- Buffer overflows.
- Use-after-free.
- Double destruction.
- Invalid pointer arithmetic.
- Dangling references.
- Invalid object lifetimes.
- Out-of-bounds access.
- Uninitialized memory reads.
- Unsafe aliasing.
- Data races.
- Unchecked memory sizes.

## 11.2 Input validation

All external input must be treated as untrusted.

Validate:

- Length.
- Encoding.
- Structure.
- Numeric ranges.
- Indexes.
- Resource requirements.
- Format versions.
- Ownership boundaries.

## 11.3 Resource exhaustion

Unbounded memory, computation, and task creation are BANNED.

Applications must define appropriate resource limits.

## 11.4 Cryptography

Custom cryptographic algorithms are BANNED.

Use established, reviewed implementations.

Do not assume ordinary random-number facilities provide cryptographic security.

## 11.5 Dependency security

Dependencies must be:

- Pinned.
- Reviewed.
- Scanned.
- Audited.
- Reproducibly acquired.

Known exploitable vulnerabilities must be addressed before release.

---

# PART XII: COMPILER AND BUILD SYSTEM

# 12. IC23-TOOL

## 12.1 Compiler configuration

Supported compiler families:

- GCC.
- Clang/LLVM.
- MSVC.

Exact compiler and standard-library versions must be pinned per supported platform.

A version must not be declared supported without successful conformance and CI testing.

## 12.2 Language mode

Required:

```cmake
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
```

## 12.3 Release optimization

GCC and Clang:

```text
-O3
-DNDEBUG
-flto
```

MSVC:

```text
/O2
/GL
/LTCG
```

These are starting configurations, not universal guarantees of the fastest binary.

## 12.4 Debug configurations

Debug configurations must include:

- Debug symbols.
- Appropriate diagnostics.
- Assertions.
- Static analysis.
- Suitable instrumentation.

## 12.5 Sanitizers

Maintain dedicated builds using supported combinations of:

- AddressSanitizer.
- UndefinedBehaviorSanitizer.
- ThreadSanitizer.
- MemorySanitizer.

Sanitizer builds are validation configurations, not performance benchmarks.

## 12.6 PGO

Profile-guided optimization must be evaluated for relevant applications.

Profiles must represent real workloads.

## 12.7 Compiler diagnostics

Required baseline:

```text
-Wall
-Wextra
-Wpedantic
-Werror
-Wconversion
-Wsign-conversion
-Wshadow
-Wformat=2
-Wundef
-Wdouble-promotion
```

Enable applicable compiler-specific diagnostics.

## 12.8 Static analysis

Required:

- clang-tidy.
- Clang Static Analyzer.
- Cppcheck.
- Compiler diagnostics.
- Dependency scanning.
- Automated formatting.

## 12.9 Build reproducibility

Builds must record:

- Compiler identity.
- Compiler version.
- Standard library.
- Build flags.
- Dependency versions.
- Target architecture.
- Target operating system.
- Build configuration.

The same declared build inputs must produce reproducible outputs to the extent supported by the toolchain and build environment.

---

# PART XIII: PERFORMANCE VALIDATION

# 13. BENCHMARKING

## 13.1 Universal benchmarking

Every significant performance-sensitive change must be benchmarked.

The standard applies regardless of the component's size or perceived importance.

## 13.2 Required measurements

| Metric | Required |
|---|---|
| Execution time | YES |
| Throughput | Where relevant |
| Memory consumption | YES |
| Allocation count | Where relevant |
| Allocated bytes | Where relevant |
| CPU utilization | Where relevant |
| Instruction count | Where relevant |
| Cache misses | Where relevant |
| Branch misses | Where relevant |
| Binary size | Where relevant |
| Energy consumption | Where relevant |

## 13.3 Benchmark integrity

BANNED:

- Dead-code-eliminated benchmark operations.
- Unrealistic input distributions.
- Inconsistent compiler settings.
- Hidden initialization costs.
- Ignoring memory allocation.
- Ignoring data movement.
- Ignoring synchronization.
- Uncontrolled background workload.
- Cherry-picked benchmark results.

## 13.4 Regression enforcement

Every benchmark must have a recorded baseline.

Performance regressions must be investigated.

A default regression threshold may be established by the project, but measurement noise must be considered.

No performance regression may be dismissed without a documented explanation.

## 13.5 Hardware matrix

The test matrix must include:

- Lowest supported hardware.
- Representative ordinary hardware.
- Modern high-performance hardware.
- Representative multi-core hardware.
- Distributed hardware where applicable.

The same source-level requirements apply to every target.

---

# PART XIV: DEPENDENCIES AND LIBRARY POLICY

# 14. THIRD-PARTY CODE

## 14.1 Dependency minimization

Dependencies introduce:

- Binary size.
- Compilation time.
- Runtime overhead.
- Memory overhead.
- Security exposure.
- Compatibility requirements.
- Maintenance obligations.

Every dependency must justify its existence.

## 14.2 BANNED dependencies

- Unmaintained dependencies with unresolved security issues.
- Unpinned dependencies.
- Dependencies with unexplained runtime behavior.
- Duplicate libraries providing the same unnecessary functionality.
- Dependencies included solely for convenience when a suitable standard-library feature exists.

## 14.3 Custom implementations

Writing a custom implementation is not automatically better.

A custom allocator, container, parser, scheduler, or numerical algorithm must demonstrate value over an established implementation.

---

# PART XV: CODE QUALITY

# 15. MAINTAINABILITY REQUIREMENTS

Maintainability is mandatory because incorrect optimization and difficult-to-understand code create long-term performance and correctness problems.

## 15.1 Naming

| Element | Convention |
|---|---|
| Types | PascalCase |
| Functions | snake_case |
| Variables | snake_case |
| Constants | UPPER_SNAKE_CASE |
| Namespaces | snake_case |
| Template parameters | PascalCase |

## 15.2 Functions

Functions must:

- Have defined responsibilities.
- Avoid hidden allocations.
- Avoid hidden synchronization.
- Avoid unnecessary copies.
- Have documented complexity where significant.
- Have documented ownership and lifetime where relevant.

## 15.3 Classes

Classes must have clear invariants.

Unnecessary inheritance is prohibited.

Composition should be evaluated before introducing inheritance.

## 15.4 Headers

Headers must minimize unnecessary dependencies.

Use forward declarations where appropriate.

Avoid exposing implementation details unnecessarily.

## 15.5 Formatting

Use automated clang-format enforcement.

Manual formatting disagreements must not create inconsistent source files.

---

# PART XVI: REQUIRED CI ENFORCEMENT

# 16. CONTINUOUS INTEGRATION

Every pull request must pass:

1. C++23 conformance build.
2. Strict warning build.
3. Static analysis.
4. Formatting validation.
5. Unit tests.
6. Integration tests.
7. Boundary tests.
8. Sanitizer tests.
9. Security dependency scanning.
10. Performance regression checks.
11. Reproducibility checks where supported.
12. Hardware compatibility tests for affected optimized implementations.

A failed required check blocks merging.

A test cannot be deleted merely because it exposes a defect.

---

# PART XVII: DEVIATION POLICY

# 17. NO INFORMAL EXEMPTIONS

Every restricted practice requires:

- Exact rule identifier.
- Technical justification.
- Alternatives considered.
- Correctness analysis.
- Performance evidence where relevant.
- Security analysis.
- Portability analysis.
- Reviewer approval.
- Scope limitation.
- Reevaluation criteria.

A deviation applies only to the specific implementation reviewed.

Convenience is not justification.

A developer's personal preference is not justification.

An assumption that the compiler will optimize something is not performance evidence.

---

# PART XVIII: MASTER COMPLIANCE CHECKLIST

# 18. IC23 CERTIFICATION

## Portability

- [ ] Portable implementation exists.
- [ ] Hardware-specific instructions are guarded.
- [ ] Runtime dispatch is validated.
- [ ] No universal CPU assumptions.
- [ ] No hardcoded machine configuration.
- [ ] Required operating systems are tested.
- [ ] Low-resource operation is validated.

## Performance

- [ ] Algorithms are complexity-reviewed.
- [ ] Unnecessary operations eliminated.
- [ ] Unnecessary allocations eliminated.
- [ ] Unnecessary copies eliminated.
- [ ] Data layouts evaluated.
- [ ] Cache behavior evaluated.
- [ ] SIMD opportunities evaluated.
- [ ] Generated code inspected where required.
- [ ] Release optimization enabled.
- [ ] LTO evaluated.
- [ ] PGO evaluated.
- [ ] Benchmarks available.
- [ ] Regression checks enabled.

## Security

- [ ] No known memory safety defects.
- [ ] No known undefined behavior.
- [ ] No known data races.
- [ ] Input validation complete.
- [ ] Resource limits established.
- [ ] Dependencies reviewed.
- [ ] Ownership documented.
- [ ] Lifetimes validated.

## Scalability

- [ ] Threading behavior documented.
- [ ] Synchronization justified.
- [ ] Oversubscription controlled.
- [ ] NUMA behavior evaluated where relevant.
- [ ] Distributed communication evaluated where relevant.
- [ ] Parallel correctness validated.

## Tooling

- [ ] C++23 enabled.
- [ ] Compiler pinned.
- [ ] Standard library documented.
- [ ] CMake configuration controlled.
- [ ] Warnings treated as errors.
- [ ] clang-tidy enabled.
- [ ] Sanitizers configured.
- [ ] CI enforcement active.
- [ ] Dependencies pinned.

---

# PART XIX: THE FINAL IC23 DIRECTIVES

# 19. NON-NEGOTIABLE PRINCIPLES

**DIRECTIVE 001: NO UNNECESSARY WORK.**

Every unnecessary computation is a performance defect.

**DIRECTIVE 002: NO UNNECESSARY MEMORY MOVEMENT.**

Memory traffic must be minimized.

**DIRECTIVE 003: NO UNJUSTIFIED ABSTRACTION COST.**

Every abstraction must have an appropriate purpose and acceptable generated implementation.

**DIRECTIVE 004: NO HARDWARE ASSUMPTIONS.**

Hardware capabilities must be detected or explicitly configured.

**DIRECTIVE 005: NO MAGIC VALUES.**

Every meaningful constant must have an identifiable origin.

**DIRECTIVE 006: NO UNNECESSARY DEPENDENCIES.**

Every dependency must justify its cost.

**DIRECTIVE 007: NO UNNECESSARY SYNCHRONIZATION.**

Concurrency must be designed rather than improvised.

**DIRECTIVE 008: NO INFERIOR ALGORITHMS.**

Use the most appropriate algorithm for the actual workload.

**DIRECTIVE 009: NO UNSUPPORTED INSTRUCTIONS.**

Optimized implementations must be capability-checked.

**DIRECTIVE 010: NO UNMEASURED PERFORMANCE CLAIMS.**

Performance is established through evidence.

**DIRECTIVE 011: NO UNDEFINED BEHAVIOR.**

Undefined behavior is never an optimization.

**DIRECTIVE 012: NO SECURITY COMPROMISES.**

Security requirements cannot be bypassed for performance.

**DIRECTIVE 013: NO UNCONTROLLED RESOURCE CONSUMPTION.**

Memory, CPU, threads, and communication must be bounded appropriately.

**DIRECTIVE 014: NO UNEXPLAINED COMPLEXITY.**

Complexity must provide measurable or necessary engineering value.

**DIRECTIVE 015: NO EXEMPT PRODUCTION CODE.**

The same engineering standard applies everywhere.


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

# FINAL ENGINEERING OBJECTIVE

IC23 requires every production implementation to achieve the lowest reasonably attainable computational cost while satisfying its correctness, security, portability, numerical, and resource requirements. Every production artifact must also satisfy Part XX: its correctness and complete failure behavior must be established by unbounded formal verification, with the exact executable tied to its formal specification.

The software must adapt to the machine rather than assume the machine.

It must remain functional on constrained hardware while exploiting available capabilities on powerful hardware.

It must scale from one processor to large distributed systems where the workload and architecture justify distribution.

It must not waste instructions, memory, bandwidth, synchronization, or computational resources without a documented reason.

**The target is maximum formally verified performance, minimum unnecessary overhead, universal hardware adaptability, exhaustive failure accounting within a declared system model, and zero tolerance for unproved production behavior except a rigorously demonstrated impossibility exception.**

**END OF IC23 — EDITION 4.0**
