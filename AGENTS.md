# AI contribution instructions for INFINITY

Before working in this repository, load `skills/project-authority/SKILL.md`. Apply it to every task. Then load the relevant skill for the work:

- Debugging or failed behavior: `skills/debugging/SKILL.md`
- Suspected standards/design violation: `skills/violation-triage/SKILL.md`
- Source, compiler, build, or specification changes: `skills/implementation/SKILL.md`
- Test design or validation: `skills/testing-validation/SKILL.md`
- Profiling or optimization: `skills/performance-investigation/SKILL.md`
- Proofs or release certification: `skills/formal-verification/SKILL.md`

Use the supplied INFINITY design document and IC23-PX engineering standard as the sources of truth. Preserve their separate status vocabularies. Do not silently modify locked decisions, convert proposals into requirements, fill open design decisions by assumption, or work inside owner-reserved algorithm areas.

For every substantial change, report the governing sections, implementation scope, evidence, tests and analyses run, checks not run, unresolved assumptions, performance/security/numerical implications, and any approval or proof status still outstanding.

Never claim a change is fully compliant, formally verified, or release-ready unless the required evidence exists for the exact source revision, build configuration, target, and artifact.
