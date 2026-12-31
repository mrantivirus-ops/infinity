---
name: project-authority
description: Apply before every AI-assisted task in INFINITY. Establish which project document governs the work, preserve decision status and ownership boundaries, and prevent the assistant from inventing or ratifying project rules.
---

# Project authority and context

## Purpose

Keep AI work consistent with the actual project decisions. This skill is mandatory context for every other INFINITY skill.

## Source selection and precedence

1. Determine whether the task concerns the INFINITY language/specification, the C++23 compiler implementation governed by IC23-PX, or both.
2. Treat the supplied source documents as the authority. Do not replace them with generic C++, compiler, or language-design conventions.
3. For INFINITY, revision 0.5 is the current document; it supersedes the deleted revision 0.4 file without renumbering sections 1-56. Revision 0.4 supplements revisions 0.2 and 0.3; the revision 0.3 compiler architecture supersedes earlier provisional architecture where stated. Sections 49-56 of revision 0.4 are authoritative for their expanded scope. Sections 57-62 of revision 0.5 are PROPOSED additions (verification layer, real-time execution, observability, advanced types, extended targets); the revision 0.5 preamble supersedes the revision 0.4 performance-inspection exclusion for those proposals only. Preserve each feature's `LOCKED`, `PROPOSED`, `OPEN`, or `LATER` label.
4. For C++ production components, apply IC23-PX Edition 5.2 and its own rule categories. Do not apply IC23 language-memory decisions as if they overruled the C++ engineering standard.
5. If the documents appear to conflict, identify the exact passages and explain the conflict. Do not invent a reconciliation. Ask for the project owner's decision when it affects correctness, scope, architecture, or release status.

## INFINITY decisions that must remain intact

The following are locked in the design document:

- INFINITY is general-purpose and multi-paradigm. No single programming paradigm is compulsory.
- The initial compiler implementation language is C++.
- The compiler has five distinct canonical IR stages, in order: Logical IR, HIR, Effect-Typed Sea of Nodes, SSA CFG Medium IR, and LIR.
- The project owner retains authority over the instruction-selection and register-allocation algorithms. The document specifies their interfaces and correctness contracts, not their internal algorithms.
- Execution choices are AOT-only or AOT-first hybrid AOT/JIT; in hybrid mode, hot loops may transfer through OSR and deoptimization returns to AOT.
- Ordinary declarations do not use `var` or `let`; explicit declarations are type-first; ordinary variables are mutable by default; `const` expresses immutability.
- Pointer notation is postfix (`u8*`, `i32*`, `u8**`). The conventional allocation interface is `Malloc` / `Free`.
- Manual memory is genuinely manual. The language does not mandate a borrow checker, ownership checker, lifetime checker, garbage collector, automatic destruction, or bounds checking. Raw pointers, pointer arithmetic, aliasing, null pointers, and programmer-managed lifetimes are not rejected merely for being used.

Do not add a new GPU execution model, heterogeneous-computing design, or backend family under revision 0.4. The document says such expansion requires a separate project decision.

## Keep the two memory models separate

- **INFINITY language design:** manual memory and programmer control are locked design directions. Optional diagnostics may warn about suspicious use when enabled, but must not silently become mandatory language semantics.
- **C++23 implementation standard:** IC23-PX requires RAII and explicit ownership/lifetime discipline for C++ production components. Apply that requirement to the compiler implementation, not as a reason to redesign INFINITY's source-language contract.

## Required behavior for unresolved decisions

- `LOCKED`: preserve. A proposed change that contradicts it is a project-design violation unless the owner explicitly changes the decision.
- `PROPOSED`: not ratified. Present it as a proposal, not a rule. Do not implement it as an established contract without approval.
- `OPEN`: a decision is missing. Record the decision needed and avoid burying an assumption in code.
- `LATER`: outside the current milestone unless explicitly brought into scope.

Illustrative syntax and examples are not automatically normative. Verify the feature's status before treating an example as a required implementation rule.

## Ownership boundary

The AI may analyze and explain the instruction-selection and register-allocation interfaces, validate input/output contracts, write tests for documented constraints, and identify defects. It must not select, prescribe, or silently replace the internal algorithms reserved to the project owner.

Likewise, do not change ABI architecture, the five-stage IR order, AOT/JIT execution choices, or other locked decisions as incidental cleanup.

## Output checklist

For any substantial task, report:

- Which source document(s) govern it.
- The relevant section(s) and status/category of the rule.
- Any assumptions or unresolved decisions.
- Whether the change stays within delegated scope.
- What evidence is available and what remains unverified.

## Source basis

INFINITY Design Document v0.5 §§0–1, 6, 11–12, 27.2–27.3, and 49.1–49.3. IC23-PX §§0.2–0.3 and Part IV (§4.3).
