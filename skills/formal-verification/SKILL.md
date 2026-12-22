---
name: formal-verification
description: Use when preparing, reviewing, or reporting formal specifications, Lean 4/HOL4 proofs, Z3 verification conditions, proof provenance, or IC23-PX release certification. Prevent false claims of verification.
---

# Formal verification and certification boundaries

## Non-negotiable distinction

Under IC23-PX, formal verification is mandatory for production artifacts, but it is a separate offline engineering/certification workflow. It is not an ordinary compiler or linker phase and is not part of production startup or execution.

The AI may help draft formal contracts, organize proof obligations, review assumptions, and inspect reported evidence. It is not a proof kernel, independent checker, or certification authority. Do not claim a theorem is verified merely because the proof text looks plausible or the AI says it is valid.

## Required tool responsibilities

IC23-PX Part XX assigns distinct jobs:

- **Lean 4:** primary normative specification and proof layer. The Lean kernel must check certification theorems. `sorry`, `admit`, unapproved axioms, unchecked external oracles, and untrusted kernel modifications are prohibited in certification artifacts.
- **HOL4:** independent formal assurance for the component contract and designated critical properties. It must be independently reviewable and semantically related to Lean by a proved correspondence; copying or translating an unverified result is not independent assurance.
- **Z3:** discharge applicable verification conditions. Each query must be traceable to an obligation and record the exact query, logic, solver version, options, assumptions, and result. `unknown`, timeout, interruption, unsupported theory, or resource-limit results are failures. An `unsat` result is proof evidence only when checked by an approved independent checker or reconstructed as a theorem in Lean/HOL4.

The responsibilities are not interchangeable. A report must explain which obligations each system handles and how unsupported obligations are handled.

## Workflow

1. Identify the production component and its exact specification, source revision, build inputs, dependencies, target model, and candidate artifact.
2. Enumerate contracts for externally callable functions, public interfaces, state transitions, internal paths, failure outcomes, invariants, ownership/lifetime, synchronization, numerical behavior, security, and resource constraints as applicable.
3. Connect requirements to formal specification, source semantics, object code, linked executable, and execution model.
4. Pin the required tool versions, libraries, proof scripts, and build inputs.
5. Run the proof workflow separately from ordinary compilation and linking.
6. Record each obligation's final status, proof artifact, assumptions, tool versions, and checker result.
7. Bind the evidence to the exact source revision and cryptographic identity of the exact candidate binary.
8. Re-run affected proofs and translation validation after relevant source, compiler, linker, dependency, target, or build-configuration changes.

## Prohibited shortcuts

Never treat any of the following as passing proof evidence:

- A finite test suite, fuzz campaign, sanitizer run, benchmark, or static-analysis report offered in place of an unbounded proof.
- A theorem not checked by the relevant kernel.
- A plain Z3 response where independent proof evidence is required.
- Z3 `unknown`, timeout, interrupted, incomplete, or unsupported result.
- Proof evidence with unapproved axioms or external oracles.
- Stale proof artifacts or proofs for a different source revision, build configuration, target, or binary.
- A bounded exploration without a proof that its bound is complete for the property.
- A claim that successful compilation or a compiler's reputation proves semantic preservation.

The ordinary compiler/linker and deployed executable must not invoke or depend on Lean 4, HOL4, Z3, or a remote proof/solver service. The separate certification workflow remains mandatory.

## Status reporting

Every mandatory proof obligation must have exactly one final certification status: `PROVED` or `NOT PROVED`.

If an obligation is missing, incomplete, stale, inconclusive, uncheckable, timed out, or otherwise unsupported, report `NOT PROVED`. Under IC23-PX this blocks release certification. Do not soften the label to “probably fine”, “covered by tests”, or “AI reviewed”.

## Impossibility exception

IC23-PX permits only a strict, demonstrated-impossibility exception to a particular proof obligation. Impracticality is not impossibility. Schedule pressure, legacy code, cost, tool unfamiliarity, timeout, or lack of a discovered proof are not valid grounds.

An impossibility claim needs a mathematical/technical argument under explicit assumptions, independent review, the smallest isolation boundary, proofs for all remaining properties, residual-risk and certification-status documentation, and evidence that feasible design changes or decomposition do not remove the issue. An exception does not turn the property into a proof; the affected component remains marked `FORMALLY UNVERIFIED — IMPOSSIBILITY EXCEPTION` and cannot be used where the missing property is release-critical.

The AI must not approve or grant this exception. It may only identify the required evidence and independent review.

## Report format

- Component and exact source/binary identity.
- Formal contract and obligation identifiers.
- Lean 4 status and kernel evidence.
- HOL4 independent assurance and correspondence status.
- Z3 query/result/checker evidence.
- Assumptions, axioms, TCB, and pinned versions.
- Unproved, stale, inconclusive, or unsupported obligations.
- Release impact and reviewer/certifier still required.

## Source basis

IC23-PX §§1.2, 12.4, 16.2–16.3, and Part XX (especially §§20.1–20.7 and Part XXXIII).
