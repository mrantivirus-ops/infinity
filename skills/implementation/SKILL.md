---
name: implementation
description: Use when planning or making a source-code, compiler, test, build, or specification change for INFINITY. Keep changes within delegated scope and preserve documented semantics and engineering constraints.
---

# Implementation discipline

## Before editing

1. Load `project-authority` and identify whether the task is an INFINITY language/specification task, a C++23 compiler implementation task, or both.
2. Read the relevant source sections. Do not rely on file names, memory, or earlier summaries when the exact rule matters.
3. Identify the requested behavior, current behavior, intended contract, affected component, and tests.
4. List relevant locked decisions, open questions, and any owner-reserved work.
5. If a required semantic decision is `OPEN`, stop short of silently choosing one. Present the narrowest decision request or implement only a portion independent of that decision.

## Change policy

- Make the smallest complete change that fixes the stated issue or implements the approved requirement.
- Preserve public contracts, source semantics, ABI identity, target assumptions, IR invariants, debug provenance, and AOT/JIT consistency.
- Keep language semantics, compiler implementation policy, build configuration, and test-harness changes distinct in the patch where practical.
- Do not introduce a feature merely because it is conventional in another language or compiler.
- Do not change locked architecture, IR order, ABI architecture, execution choices, or owner-reserved backend algorithms as incidental cleanup.
- Keep programmer-supplied optimizer assumptions distinguishable from compiler-proven facts.
- Preserve inline-assembly operand constraints, tied operands, clobbers, effects, volatility, and control-flow contracts through all relevant IR lowering, if such a feature is authorized and implemented.
- Validate target-specific operations against the selected target, ABI, privilege level, and enabled processor features; never infer deployment capabilities from the build host.

## INFINITY language implementation guardrails

- Respect the locked syntax and memory decisions: no `var` / `let`, type-first explicit declarations, mutable-by-default ordinary variables, postfix pointer notation, `Malloc` / `Free`, and manual memory.
- Do not insert mandatory borrow checking, ownership checking, lifetime checking, garbage collection, automatic destruction, or bounds checks into the language merely as an AI safety preference.
- Optional diagnostics and sanitizer-style instrumentation may be proposed as tooling/configuration, not silently redefined as core language semantics.
- Keep all five canonical IR stages distinct and in the specified order. Each canonical stage must be verifiable against its structural and semantic invariants.
- Do not take over the internal instruction-selection or register-allocation algorithms reserved to the project owner.

## C++23 implementation guardrails

For production C++ components governed by IC23-PX:

- Use C++23 and the declared target/toolchain contract.
- Apply RAII and explicit ownership/lifetime discipline.
- Preserve correctness, memory safety, security, numerical integrity, and resource bounds as hard constraints.
- Do not rely on undefined behavior, data races, invalid object lifetimes, or invalid conversions as optimizations.
- Keep formal-verification tools in the separate offline workflow; do not add Lean 4, HOL4, or Z3 to ordinary compilation, linking, startup, or production execution.
- Avoid undocumented bypasses through flags, macros, generated code, dependencies, or deployment settings.

## Patch acceptance checklist

Before reporting completion:

- Explain the change and why it is required.
- Identify changed files and externally observable behavior.
- List the exact tests/builds/analyses run and their results.
- List relevant checks not run and why.
- Identify changes to performance, binary size, memory, startup, numerical behavior, security, ABI, or proof obligations.
- State unresolved assumptions and whether owner/reviewer approval remains necessary.

Do not claim full compliance or release readiness unless all applicable gates have actually passed.

## Source basis

INFINITY Design Document v0.4 §§0–1, 6, 27, and 49–56. IC23-PX §§0–1, 4, 9, 12, 16–17, 20, and 32.
