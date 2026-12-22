import InfinityVerification.SourceManager
import InfinityVerification.TypeTable

/-!
# Axiom audit (IC23-PX Edition 5.2 sections 20.3.1 and 34.3)

`#print axioms` for every theorem of this verification project. The audit
criterion: a theorem is admissible as certification evidence only if it
depends on no axioms beyond the standard foundational ones `propext`,
`Classical.choice`, and `Quot.sound`. The output of this audit is captured
in `verification/lean/build-2026-12-22.log` and
`verification/lean/axioms-audit.txt`. `sorry` and `admit` are banned and
not used anywhere in this project.
-/

-- OB-SM-001 (span bounds, bounded naturals / uint32 semantics)
#print axioms InfinityVerification.SourceManager.spanEnd_le_size
#print axioms InfinityVerification.SourceManager.spanEnd_u32_no_wraparound
-- OB-SM-001 (locate totality, supporting lemmas and main theorems)
#print axioms InfinityVerification.SourceManager.firstGt_cons_zero_pos
#print axioms InfinityVerification.SourceManager.nthD_before_firstGt_le
#print axioms InfinityVerification.SourceManager.locate_line_total
#print axioms InfinityVerification.SourceManager.locate_column_total
#print axioms InfinityVerification.SourceManager.locate_column_u32_no_wrap
-- OB-TT-002 (primitive widths and pointer width)
#print axioms InfinityVerification.TypeTable.primScalarBits_documented
#print axioms InfinityVerification.TypeTable.pointerScalarBits
