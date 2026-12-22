---
name: testing-validation
description: Use when adding, selecting, running, or evaluating tests for INFINITY language behavior, compiler stages, C++23 implementation components, or release candidates. Distinguish test evidence from formal proof.
---

# Testing and validation

## General rule

Tests provide evidence about tested cases and behaviors. They do not automatically establish universal correctness, semantic preservation, or formal certification. Keep test results and proof status separate in every report.

## INFINITY compiler test map

Choose tests based on the changed stage and contract:

### Front end

- Lexer tests, including malformed and Unicode input.
- Parser tests for valid and invalid grammar.
- Golden tests for AST shape and diagnostics.
- Name-resolution and visibility tests.
- Type-checking and inference tests.
- Overload and generic-constraint tests.

### Language semantics

- Evaluation order.
- Integer and floating-point boundaries.
- Pointer, aliasing, and lifetime behavior.
- Object construction/destruction where the feature is part of the approved language profile.
- Inheritance and dispatch.
- Exceptions and control transfers.
- Compile-time evaluation determinism.

### IR pipeline

For each affected canonical stage, cover:

- Structural validation and invariant checking.
- Transformation behavior.
- Semantic preservation where practical.
- Cross-stage conformance.
- Provenance and debug metadata.

Do not invent internal IR schemas or verification formats outside the delegated design. Use the documented interfaces and owner-approved internals.

### AOT / JIT hybrid behavior

For supported features, compare observable behavior under AOT-only and hybrid execution. Include hot-loop detection, JIT success/failure, OSR entry, live-state transfer, deoptimization, side-effect preservation, exceptions/unwinding, synchronization boundaries, and repeated transitions as applicable.

### Memory and concurrency

Test allocation success/failure and `Malloc` / `Realloc` / `Free` contracts, pointer arithmetic and conversion rules, array layout, alignment, external memory, volatile/atomic operations, and target ABI behavior. Test memory ordering, atomics, thread lifecycle, suspension/resumption, cancellation, exception propagation, synchronization, and scheduler-independent semantics where applicable.

Optional sanitizers may be used in INFINITY testing, but they do not define mandatory language semantics.

## C++23 validation under IC23-PX

For production components, apply the required validation appropriate to the component and release gate, including:

- Strict compiler diagnostics.
- Static analysis.
- Unit and integration tests.
- Boundary and adversarial-input tests.
- Fuzzing for parsers and untrusted inputs.
- AddressSanitizer and UndefinedBehaviorSanitizer builds.
- ThreadSanitizer for applicable concurrent code.
- Dependency and security checks.
- Numerical validation.
- Cross-target correctness testing.

These tools are validation activities, not production runtime dependencies unless the product explicitly requires a diagnostic or safety mechanism.

## Test design rules

- Link each normative rule to one or more machine-runnable conformance tests where practical.
- Include negative tests for rejected syntax, invalid states, and invalid contracts.
- Preserve the original failing test when adding a regression fix.
- Test edge conditions and failure paths, not only success paths.
- Make target, toolchain, and environment dependencies explicit.
- Avoid tests that merely duplicate implementation details and therefore pass when the behavior is still wrong.
- Do not convert a test into a benchmark or a benchmark into a correctness test without explicitly validating both purposes.

## Release and evidence reporting

For release candidates, verify the applicable IC23-PX release gates: conformance build, target performance build, diagnostics, static analysis, tests, adversarial tests, sanitizers, dependency/security checks, numerical checks, cross-target validation, benchmark baseline, artifact identity/flags/binary-size recording, startup/deployment validation, and separate formal certification.

Report:

- Exact commands and configurations.
- Test list and pass/fail/skip status.
- Environment and target.
- Failures and known flaky tests.
- Coverage gaps and tests not run.
- Separate formal-proof status.
- Exact source/binary identity for release evidence.

A successful finite test suite is not a substitute for IC23-PX's required unbounded formal verification.

## Source basis

INFINITY Design Document v0.4 §§12 and 24. IC23-PX §§12.3–12.5, 16, and Part XX.
