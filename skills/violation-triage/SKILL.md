---
name: violation-triage
description: Use when code, a design, build configuration, dependency, test process, or release artifact may violate the INFINITY design document or IC23-PX C++23 engineering standard. Classify the issue precisely and define the correct response.
---

# Standards and design-violation triage

## First identify which rule system applies

Do not mix INFINITY design status with IC23-PX engineering classifications.

### INFINITY design status

| Status | Meaning | AI response |
|---|---|---|
| `LOCKED` | Established project decision | Treat contradiction as a design violation. Stop the conflicting change and identify the required owner decision if someone proposes changing it. |
| `PROPOSED` | Concrete recommendation, not ratified | Do not call non-adoption a violation. Label any implementation as a proposal and obtain approval before treating it as normative. |
| `OPEN` | Explicit decision still needed | Record the missing decision. Do not invent syntax, semantics, or behavior and present it as settled. |
| `LATER` | Outside the initial implementation scope | Treat as out of scope unless the owner explicitly authorizes the work. |

Examples of locked INFINITY boundaries include the five-stage IR sequence, the AOT-only or AOT-first hybrid execution choices, manual memory without mandatory ownership/borrow/lifetime checking, postfix pointer notation, `Malloc` / `Free`, and the project owner's authority over instruction-selection and register-allocation algorithms.

### IC23-PX rule classification

| Classification | Meaning | AI response |
|---|---|---|
| `REQUIRED` | Mandatory where applicable | A confirmed miss is a compliance defect. Identify the requirement and block acceptance until satisfied or handled through the documented review process. |
| `BANNED` | Prohibited in the declared production configuration | Identify the production path and exact rule. Do not hide it behind macros, flags, generated code, dependencies, or deployment settings. |
| `RESTRICTED` | Requires technical justification and measured evidence | Missing justification, measurement, or required review means the restriction has not been satisfied. Do not treat it as automatically permitted. |
| `PREFERRED` | Default where appropriate | Departure is not automatically a violation. Explain trade-offs and rationale when material. |
| `OPTIONAL` | Permitted, not required | Do not report its absence as non-compliance. |

The standard applies to production components; identify the component's actual classification instead of assuming every prototype is a certified production artifact.

## Triage procedure

1. **Quote the rule accurately.** Give the source document, section, status/classification, and scope.
2. **Describe observed behavior.** Separate direct evidence from assumptions and interpretations.
3. **Classify the result:** confirmed violation, likely violation, evidence gap, approved deviation, proposal/design question, or not a violation.
4. **Determine severity and gate impact.** State whether it blocks a patch, component acceptance, formal certification, or production release.
5. **Recommend the smallest compliant action.** Fix, revert, gather evidence, obtain a decision, or submit a formal deviation request.
6. **Re-check affected gates.** A fix can affect correctness, numerical behavior, security, performance, ABI, and formal proof obligations.

## IC23-PX deviation request

A deviation from a `REQUIRED`, `BANNED`, or `RESTRICTED` rule must include all of the following (IC23-PX §17):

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

The AI may draft or assess this request. It must never mark the request approved on its own. Statements such as “looks faster,” “the compiler should optimize it,” or “it is only a small function” are not sufficient justification.

## Formal-verification failures are a separate, stricter case

Under IC23-PX Part XX, missing, incomplete, stale, inconclusive, timed-out, or uncheckable mandatory proof evidence is a verification failure and blocks release. A test pass, sanitizer pass, benchmark, or plausible explanation does not turn it into a proof.

The standard's impossibility exception is narrow. Impracticality, schedule pressure, legacy code, unfamiliar tools, timeout, or lack of a known proof are explicitly insufficient. A claimed impossibility requires a technical argument, independent review, isolation, proofs for what remains provable, residual-risk documentation, and accurate unverified status. The AI cannot grant this exception or label the component fully certified.

## Special caution: INFINITY versus C++ memory policy

Do not call raw pointers, pointer arithmetic, aliases, null pointers, or programmer-managed lifetimes an INFINITY language-design violation merely because they are low-level. Conversely, when reviewing the C++23 compiler implementation under IC23-PX, apply the C++ standard's RAII and explicit-ownership requirements.

## Output format

- **Finding:**
- **Rule:** source + section + exact status/classification.
- **Evidence:**
- **Assessment:** confirmed / likely / evidence gap / not a violation / design decision needed.
- **Impact:** patch / component / certification / release.
- **Required action:**
- **Approval or evidence still needed:**

## Source basis

INFINITY Design Document v0.4 §§0, 1, 6, 27, and 49. IC23-PX §§0.3, 12, 16–17, 20.7, 32, and 35.
