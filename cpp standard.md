
# IC23
# THE EXTREME C++23 PERFORMANCE, PORTABILITY, AND ENGINEERING STANDARD

**Edition:** 3.0  
**Classification:** Mandatory, Universal Engineering Specification  
**Language:** ISO C++23  
**Primary objective:** Maximum achievable performance with minimum computational overhead.  
**Secondary objectives:** Portability, hardware adaptability, memory safety, numerical correctness, scalability, and reproducibility.  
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

# FINAL ENGINEERING OBJECTIVE

IC23 requires every production implementation to achieve the lowest reasonably attainable computational cost while satisfying its correctness, security, portability, numerical, and resource requirements.

The software must adapt to the machine rather than assume the machine.

It must remain functional on constrained hardware while exploiting available capabilities on powerful hardware.

It must scale from one processor to large distributed systems where the workload and architecture justify distribution.

It must not waste instructions, memory, bandwidth, synchronization, or computational resources without a documented reason.

**The target is maximum verified performance, minimum unnecessary overhead, universal hardware adaptability, and zero tolerance for avoidable engineering defects.**

**END OF IC23 — EDITION 3.0**
