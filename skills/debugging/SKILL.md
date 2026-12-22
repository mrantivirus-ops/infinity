---
name: debugging
description: Use when an INFINITY compiler build, C++23 build, compiler stage, test, runtime, or generated-code behavior fails or differs from its expected result. Focus on reproducible root-cause analysis before changing code.
---

# Debugging and root-cause analysis

## Objective

Find the earliest incorrect state or violated contract, reproduce it, and make the smallest justified correction. Do not treat symptom suppression as a fix.

## Workflow

### 1. Classify the failure

Identify the likely boundary before editing:

- Build configuration, compiler, linker, or dependency.
- Lexer, parser, AST, name resolution, type checking, or compile-time evaluation.
- A canonical IR verifier or transformation.
- ABI lowering, target description, instruction selection, register allocation, scheduling, code emission, or linking.
- AOT execution, or the hybrid JIT / OSR / deoptimization path.
- C++ runtime behavior, ownership/lifetime, concurrency, numerical behavior, or external interface.
- Test harness or benchmark harness.

Do not guess the stage from the final error message alone. Gather evidence that identifies the first stage where expected behavior diverges.

### 2. Capture a reproducible case

Collect, where applicable:

- Exact source revision and minimal relevant source files.
- Exact command, build preset, compiler and linker versions, flags, target, ABI, and enabled ISA.
- Complete diagnostic output, including source spans, notes, warnings, and previous logs.
- Expected behavior versus actual behavior.
- Test name, input, environment, and whether the failure is deterministic.
- For hybrid execution, whether the failure occurs in AOT baseline, after OSR, or during deoptimization.
- For performance symptoms, workload identity and benchmark record.

Never invent missing environment values. Mark them unknown and state which conclusions depend on them.

### 3. Reduce without changing semantics

Create the smallest reproducer that still fails. Preserve the relevant type, evaluation-order, pointer, aliasing, lifetime, ABI, target-feature, concurrency, and numerical conditions. Record each reduction so the original issue can be reconstructed.

Do not “simplify” away the condition that triggers the defect. A reduced test that no longer represents the original failure is not evidence.

### 4. Locate the first divergence

Use the available diagnostics and stage artifacts:

- Front end: tokens, source spans, AST shape, symbol resolution, type/overload diagnostics, compile-time trace.
- IR pipeline: verify every canonical stage; compare the first failing stage; inspect structural, typing, control-flow, effect, provenance, and semantic-preservation invariants.
- Backend: verify target and ABI identity; inspect lowering inputs/outputs, generated assembly or machine code, relocations, and object metadata where relevant.
- Runtime: inspect state transitions, memory ownership and lifetime, synchronization, exception/error propagation, and external assumptions.
- AOT/JIT: compare observable results and state transfer at OSR/deoptimization boundaries.

INFINITY's design document calls for precise source spans, multi-location diagnostics, compile-time traces, stable machine-readable diagnostics, debug information across IR stages, and provenance that survives lowering. Use these facilities when implemented; do not assume an OPEN tooling feature already exists.

### 5. Form and test one causal hypothesis

State:

- Observed evidence.
- Hypothesized cause.
- The exact invariant or contract affected.
- A test that would distinguish this hypothesis from alternatives.

Change one major variable at a time where practical. Avoid unrelated refactoring while diagnosing the failure.

### 6. Validate the fix

Run the narrow reproducer, the directly affected tests, relevant regression tests, and applicable validation configurations. For C++23 production components, include relevant strict diagnostics, static analysis, sanitizers, dependency/security checks, boundary and adversarial-input tests, numerical validation, and cross-target checks as required by IC23-PX. For INFINITY, use the front-end, semantic, IR, memory, concurrency, and AOT/JIT conformance tests relevant to the change.

Tests, fuzzing, sanitizers, and static analysis are validation evidence. They are not substitutes for mandatory formal proofs under IC23-PX.

## Do not

- Delete, weaken, skip, or rewrite a failing test merely to obtain a green run.
- Silence a diagnostic without understanding whether it represents a real defect or a documented false positive.
- Add broad casts, unchecked assumptions, disabled validation, or global compiler flags as a substitute for locating the cause.
- Introduce hidden target assumptions based on the host machine.
- Change a locked design decision to make one failing implementation easier to debug.
- Claim that a bug is fixed when only the symptom or reproducer has disappeared.

## Debug report format

1. **Failure:** concise description.
2. **Reproducer:** command, source/input, target, and environment.
3. **First divergence:** stage and evidence.
4. **Root cause:** contract/invariant and causal explanation.
5. **Patch:** exact files and behavior changed.
6. **Validation:** commands and pass/fail results.
7. **Not run / unknown:** explicit list.
8. **Residual risk:** unresolved assumptions or follow-up work.

## Source basis

INFINITY Design Document v0.4 §§11–12 and 27.3. IC23-PX §§9.8, 12.3, 16, 20, and 32.
