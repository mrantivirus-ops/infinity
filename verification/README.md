# INFINITY offline verification workflow

**Status vocabulary (IC23-PX Edition 5.2 §34.1):** `NOT_STARTED`,
`IN_PROGRESS`, `PROVED`, `FAILED`, `INCONCLUSIVE`, `INVALIDATED`. Only `PROVED`
satisfies a mandatory obligation.

**Governing rules:** IC23-PX Edition 5.2 Part XX (§20.1–20.12, directives
016–022), Part XXXIII (§33), Part XXXIV (§34); INFINITY Design Document v0.4
§27.3 rule 2, §28.5, §44; `skills/formal-verification/SKILL.md`.

## What this directory is

The mandatory formal-verification workflow for the INFINITY compiler project.
It is a separate offline engineering activity (Part XXXIII §33.2): the
compiler, the linker, and any compiled INFINITY program MUST NOT invoke Lean
4, HOL4, or Z3. The C++ tree never links, calls, or contacts these tools;
this directory never invokes the compiler.

## Tool responsibilities (Part XX §20.3)

| Tool | Responsibility | Evidence rule |
|---|---|---|
| Lean 4 | Normative specification and kernel-checked proofs | `sorry`, `admit`, unapproved axioms, unchecked oracles BANNED; axiom dependencies audited (§20.3.1, §34.3) |
| HOL4 | Independent assurance of component contracts and designated critical properties | Kernel-checked; proved correspondence to the Lean model, not copied output (§20.3.2, §34.4) |
| Z3 | Automated discharge of applicable verification conditions | Full query record per §34.5; `unsat` is a candidate result only (§34.6); `sat` on a required-unsat obligation, `unknown`, timeout, or missing evidence FAIL |

A tool's inability to express or solve an obligation does not waive the
obligation (§20.3.4); it is discharged by another approved method or recorded
as an unresolved verification failure.

## Layout

- `obligations.json` — obligation registry (§34.1: unique identifier, claim,
  domains, method, tools, evidence, status). Every status change must cite
  evidence recorded in this directory.
- `z3/` — VC harness (`run_vcs.py`), SMT-LIB query files (`vcs/`), run
  record (`results.json`).
- `lean/` — Lean 4 project: kernel-checked specifications and theorems.
- `hol4/` — HOL4 independent models; availability and status documented there.
- `ledger.md` — append-only human-readable evidence log.

## Z3 harness discipline (§20.3.3, §34.5, §34.6)

`python3 verification/z3/run_vcs.py` runs every `z3/vcs/*.smt2` with a pinned
timeout and options. For each query it records: obligation identifier, query
file and its SHA-256 (exact query identity), SMT logic, solver executable
path, version, and binary SHA-256, command-line options, timeout, assumptions,
expected result class, and actual result — into `z3/results.json`, and
appends a row to `ledger.md`. The SMT-LIB body encodes the **negation** of the
obligation, so `unsat` discharges it as **candidate evidence**: the obligation
moves to `IN_PROGRESS`, never `PROVED`. An obligation becomes `PROVED` only
after kernel-checked reconstruction in Lean 4 (or an independently checked
proof certificate). `sat` on a required-unsat obligation, `unknown`, timeout,
a missing solver, or a malformed query is a FAILURE: recorded and nonzero exit.

## Current honest status

See `obligations.json` and `ledger.md`. Nothing in this repository may be
described as "verified", "compliant", or "release-ready" unless the
corresponding registry entry is `PROVED` with evidence here. Test results are
test evidence, not proof (testing-validation skill; Part XX §20.1).
