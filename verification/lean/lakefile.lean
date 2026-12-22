import Lake
open Lake DSL

/- INFINITY offline verification project (IC23-PX Edition 5.2 Part
XX/XXXIII/XXXIV; verification/obligations.json). Minimal project, NO
external dependencies (core Lean only), so every theorem is kernel-checked
against at most the standard foundational axioms (propext,
Classical.choice, Quot.sound) - audited in
InfinityVerification/Audit.lean. This project is part of the separate
offline verification workflow (Part XXXIII 33.2): it is never invoked by
the compiler, the linker, or any build of the compiler itself. -/

package «infinity-verification» where
  defaultTargets := #[`InfinityVerification]

lean_lib «InfinityVerification»
