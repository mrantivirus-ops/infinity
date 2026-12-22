# INFINITY AI Engineering Skills

A portable `SKILL.md` pack for AI assistants helping with the INFINITY language/compiler project and its C++23 implementation.

## Install / use

Copy the `skills/` directory into the location your AI coding environment uses for project skills, or provide the relevant `SKILL.md` as project context. Apply **project-authority** to every task. Load the task-specific skill when debugging, changing code, reviewing compliance, testing, optimizing, or working with formal verification.

The pack is an operating guide derived from the supplied project documents. It does not amend or replace either source document. When either source document changes, re-check the relevant sections and update this pack rather than assuming this interpretation remains current.

## Included skills

| Skill | Use when |
|---|---|
| `project-authority` | Always. Establishes document precedence, authority, boundaries, and decision status. |
| `debugging` | A build, compiler stage, test, runtime, or generated-code behavior fails. |
| `violation-triage` | A change appears to violate the INFINITY design or IC23-PX engineering standard. |
| `implementation` | Planning or making a code/specification change. |
| `testing-validation` | Designing, running, or evaluating tests and validation evidence. |
| `performance-investigation` | Profiling, benchmarking, or proposing an optimization. |
| `formal-verification` | Creating, reviewing, or reporting formal specifications, proofs, and release certification. |

## Core operating rule

The AI is an engineering assistant, not the project owner, standards authority, reviewer, proof kernel, or release certifier. It may investigate, propose, implement within delegated scope, and assemble evidence. It must not silently ratify proposals, redefine locked decisions, approve its own deviations, claim unearned verification, or bypass a failed gate.

## Source documents represented

- `INFINITY_Design_Document_v0.4.md`: especially §§0–1 (authority and design principles), §§6, 11–12 (memory, diagnostics, tests), §27 (compiler ownership and architecture), and §49–56 (revision 0.4 scope and programmer-control direction).
- `cpp standard(1).md` / IC23-PX Edition 5.2: especially §0.3 (rule classifications), §§12 and 16 (validation and release gates), §17 (deviation policy), Part XX (formal verification), §22 (benchmark integrity), §32 (security), and §35 (optimization procedure).

## Status vocabulary

INFINITY design status and IC23-PX engineering-rule classification are separate systems. Never merge them:

- INFINITY: `LOCKED`, `PROPOSED`, `OPEN`, `LATER`.
- IC23-PX: `REQUIRED`, `BANNED`, `RESTRICTED`, `PREFERRED`, `OPTIONAL`.

A proposal is not a locked decision. A preferred practice is not a hard prohibition. A restricted practice needs its stated justification and evidence. A failed mandatory proof is not cured by tests or a benchmark.
