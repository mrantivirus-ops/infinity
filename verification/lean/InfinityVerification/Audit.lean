import InfinityVerification.SourceManager
import InfinityVerification.TypeTable
import InfinityVerification.Layout
import InfinityVerification.Diagnostics
import InfinityVerification.Interning
import InfinityVerification.Lexer
import InfinityVerification.StageVerifiers

/-!
# Axiom audit (IC23-PX Edition 5.2 sections 20.3.1 and 34.3)

`#print axioms` for every theorem of this verification project. The audit
criterion: a theorem is admissible as certification evidence only if it
depends on no axioms beyond the standard foundational ones `propext`,
`Classical.choice`, and `Quot.sound`. The output of this audit is captured
in `verification/lean/build-<date>.log` and `verification/lean/axioms-audit.txt`.
`sorry` and `admit` are banned and not used anywhere in this project.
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
-- OB-LAY-001 (struct layout: containment, non-overlap, multiples)
#print axioms InfinityVerification.Layout.roundUp_ge
#print axioms InfinityVerification.Layout.roundUp_lt_add
#print axioms InfinityVerification.Layout.roundUp_mod_zero
#print axioms InfinityVerification.Layout.roundUp_mono
#print axioms InfinityVerification.Layout.placed_nonOverlap
#print axioms InfinityVerification.Layout.placed_offset_ge
#print axioms InfinityVerification.Layout.placed_end_le_rawEnd
#print axioms InfinityVerification.Layout.struct_fields_inside
#print axioms InfinityVerification.Layout.struct_size_multiple
-- OB-LAY-002 (union layout)
#print axioms InfinityVerification.Layout.union_members_fit
#print axioms InfinityVerification.Layout.union_size_multiple
-- OB-LAY-003 (array layout)
#print axioms InfinityVerification.Layout.array_total_rule
-- OB-DIST-001 (distinct layout, representation-generic)
#print axioms InfinityVerification.Layout.distinct_layout_eq
#print axioms InfinityVerification.Layout.distinct_over_scalar
#print axioms InfinityVerification.Layout.distinct_over_pointer
#print axioms InfinityVerification.Layout.distinct_over_struct
#print axioms InfinityVerification.Layout.distinct_over_union
#print axioms InfinityVerification.Layout.distinct_over_array
#print axioms InfinityVerification.Layout.scalar_naturally_aligned
-- OB-DIAG-001 (budget invariant, count agreement, suppression, determinism)
#print axioms InfinityVerification.Diagnostics.report_inv
#print axioms InfinityVerification.Diagnostics.runReports_inv
#print axioms InfinityVerification.Diagnostics.report_count
#print axioms InfinityVerification.Diagnostics.runReports_count
#print axioms InfinityVerification.Diagnostics.report_noDup
#print axioms InfinityVerification.Diagnostics.runReports_noDup
#print axioms InfinityVerification.Diagnostics.formatMachine_det
#print axioms InfinityVerification.Diagnostics.runReports_det
-- OB-TT-001 (interning functionality, injectivity, totality)
#print axioms InfinityVerification.Interning.findPtrIdx_le
#print axioms InfinityVerification.Interning.findPtrIdx_snoc
#print axioms InfinityVerification.Interning.internPtr_idempotent
#print axioms InfinityVerification.Interning.internPtr_bounds
#print axioms InfinityVerification.Interning.primId_injective
#print axioms InfinityVerification.Interning.render_total
-- OB-FE-001 (lexer totality: termination, Eof, span bounds, diagnostics)
#print axioms InfinityVerification.Lexer.scanStep_ge
#print axioms InfinityVerification.Lexer.scanOne_ge
#print axioms InfinityVerification.Lexer.scanOne_le
#print axioms InfinityVerification.Lexer.scanLoop_reaches
#print axioms InfinityVerification.Lexer.scanLoop_spans
#print axioms InfinityVerification.Lexer.tokenize_terminates
#print axioms InfinityVerification.Lexer.tokenize_appends_eof
#print axioms InfinityVerification.Lexer.tokenize_spans
#print axioms InfinityVerification.Lexer.scanOne_invalid_utf8_diag

-- OB-LOG-001 (LogicalIR structural rules)
#print axioms InfinityVerification.StageVerifiers.verifyLogical_true_of_valid
#print axioms InfinityVerification.StageVerifiers.verifyLogical_rejects_stale
-- OB-HIR-001 (region nesting)
#print axioms InfinityVerification.StageVerifiers.chainTerminates_rejects_self_parent
#print axioms InfinityVerification.StageVerifiers.chainTerminates_root
-- OB-SON-001 (effect-token merge legality)
#print axioms InfinityVerification.StageVerifiers.mergeLegal_iff_same_class
-- OB-MIR-001 (block-parameter SSA use rule)
#print axioms InfinityVerification.StageVerifiers.useValid_iff
-- OB-LIR-001 (two-state separation)
#print axioms InfinityVerification.StageVerifiers.lir_postRa_rejects_virt
#print axioms InfinityVerification.StageVerifiers.lir_phys_legal
#print axioms InfinityVerification.StageVerifiers.lir_preRa_accepts_virt
-- OB-TGT-001 (target description)
#print axioms InfinityVerification.StageVerifiers.gpArgRegs_allocatable
#print axioms InfinityVerification.StageVerifiers.gpArgRegs_not_reserved
#print axioms InfinityVerification.StageVerifiers.regClass_data_driven
-- OB-ABI-001 (stack-slot alignment and monotonicity)
#print axioms InfinityVerification.StageVerifiers.stackSlot_aligned
#print axioms InfinityVerification.StageVerifiers.stackSlot_mono
