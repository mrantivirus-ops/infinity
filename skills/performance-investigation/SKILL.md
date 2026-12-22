---
name: performance-investigation
description: Use when investigating slow behavior, profiling hot paths, designing benchmarks, or proposing performance changes in the C++23 implementation or INFINITY compiler. Require target-specific, reproducible evidence.
---

# Performance investigation

## Principle

The generated executable and its measured behavior determine performance. Source appearance, shorter code, intuition, and isolated anecdotes do not establish an optimization.

Correctness, security, numerical integrity, and resource constraints are hard constraints. A faster incorrect program is rejected.

## 1. Define the target contract

Before making a claim, identify:

- CPU architecture and minimum ISA.
- Target microarchitecture or supported family.
- OS and ABI.
- Compiler, linker, standard library, and exact versions.
- Relevant memory, alignment, page-size, and NUMA assumptions.
- Representative workload and input distributions.
- Primary objective: latency, throughput, real-time behavior, startup, memory, energy, or binary size.
- Numerical precision/error and determinism requirements.

Do not infer target capabilities from the machine running the AI or build process.

## 2. Establish a baseline

Capture the correct baseline before a material optimization:

- Source revision and build manifest.
- Baseline binary hash.
- Benchmark source and input corpus identity.
- Exact command and flags.
- CPU/OS/toolchain/ISA and relevant environment settings.
- Raw samples, sampling policy, summary statistic, and uncertainty.
- Existing correctness and formal-proof status.

Maintain microbenchmarks, component benchmarks, end-to-end workloads, cold/warm startup, and single-/multi-thread results as applicable. A microbenchmark improvement does not establish an end-to-end improvement.

## 3. Profile before changing code

Identify the actual hot path and bottleneck. Evaluate, as applicable:

- Cycles and instructions per operation.
- Dependency-chain depth and instruction-level parallelism.
- Cache/TLB behavior and memory bandwidth.
- Branch behavior.
- Allocations and memory traffic.
- SIMD utilization.
- Calls, dispatch, synchronization, and contention.
- Startup cost, code size, and instruction-cache footprint.

Inspect generated assembly or machine code for critical paths. Review spills, loads/stores, branches, vector lanes, address-generation work, call overhead, and code footprint.

## 4. Propose a controlled experiment

A material optimization proposal must state the hot path, measured baseline, bottleneck hypothesis, supporting evidence, proposed change, expected mechanism, downside/regression risks, correctness/numerical/security implications, binary-size and memory impact, build impact, affected proof obligations, and benchmark plan.

Change one major performance variable at a time where practical. Record when changes are technically inseparable.

## 5. Reject source-level superstition

Do not assert that any of these is inherently faster:

- Branchless code over a predictable branch.
- A table lookup over a branch.
- Inlining over a call.
- SIMD over scalar code.
- Wider vectors over narrower vectors.
- Custom allocators over the platform allocator.
- Lock-free code over simpler synchronization.
- Fewer source lines over a more explicit implementation.

Measure the declared workload and inspect generated code.

## 6. Acceptance rules

A performance improvement is acceptable only when the benchmark is valid and reproducible, the improvement is supported beyond measurement uncertainty, it applies to the declared workload, trade-offs are understood, hard objectives are preserved, correctness and numerical contracts pass, formal proof obligations remain complete, and the tested artifact is the artifact measured and released.

Every critical benchmark needs a recorded baseline. Investigate regressions beyond the project's noise-aware threshold. A regression may be accepted only with a documented reason such as a more important security, correctness, portability, binary-size, or resource improvement.

## Never optimize by

- Introducing undefined behavior, data races, invalid lifetimes, or weakened input validation.
- Relaxing floating-point semantics globally without an explicit numerical contract and approval.
- Adding hidden worker threads or implicit parallelism without evidence.
- Disabling security controls or broadening privileges to improve a score.
- Cherry-picking favorable runs or changing the baseline to make the patch appear faster.
- Accepting an optimization before correctness and applicable proof checks pass.

## Report format

- Target and workload.
- Baseline identity and metric.
- Profile evidence and bottleneck.
- Change and expected mechanism.
- Benchmark method, raw result summary, and uncertainty.
- Generated-code observations.
- Correctness, security, numerical, and formal validation.
- Trade-offs, regressions, and final recommendation.

## Source basis

IC23-PX §§0.1–0.3, 3–5, 7, 14, 21–22, 32, and 35.
