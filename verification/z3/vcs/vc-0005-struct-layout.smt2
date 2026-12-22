; obligation: OB-LAY-001
; description: Native struct layout rule (Design v0.4 §36.3) - under the
;   sequential placement rule (each field at the next offset satisfying its
;   ABI alignment, total size rounded to the strictest field alignment),
;   every field lies fully inside the struct, fields do not overlap, and the
;   total size is a multiple of the struct alignment. Modeled for three
;   fields as a representative arity; the rule is arity-generic and its
;   Lean reconstruction (still outstanding) covers the induction.
; source: compiler/target/target_model.cpp (layoutOfType, struct case) and
;   compiler/ir/mir/mir.cpp (pinnedTypeSize/pinnedMemberOffset, the same
;   rule as pinned profile data)
; logic: QF_NIA
; expect: unsat
; assumptions: field sizes are non-negative integers, field alignments are
;   in {1,2,4,8}, offsets are non-negative; roundUp(x, a) is the unique
;   multiple of a in [x, x+a-1] with the multiplier non-negative (captured
;   by the auxiliary k variables below).
(set-logic QF_NIA)
(declare-const s0 Int) (declare-const a0 Int)
(declare-const s1 Int) (declare-const s2 Int)
(declare-const a1 Int) (declare-const a2 Int)
(declare-const off0 Int) (declare-const off1 Int) (declare-const off2 Int)
(declare-const k0 Int) (declare-const k1 Int) (declare-const k2 Int)
(declare-const end Int)
(declare-const size Int) (declare-const maxA Int) (declare-const kS Int)
; Domain assumptions.
(assert (>= s0 0)) (assert (>= s1 0)) (assert (>= s2 0))
(assert (>= a0 1)) (assert (>= a1 1)) (assert (>= a2 1))
(assert (<= a0 8)) (assert (<= a1 8)) (assert (<= a2 8))
; Sequential placement: off0 = roundUp(0, a0), off_{i+1} = roundUp(off_i + s_i, a_{i+1}).
(assert (>= k0 0))
(assert (<= 0 (* a0 k0)))
(assert (<= (* a0 k0) 0))          ; off0 = a0*k0 = 0 forced: k0 = 0 works
(assert (= off0 (* a0 k0)))
(assert (>= k1 0))
(assert (<= (+ off0 s0) (* a1 k1)))
(assert (<= (* a1 k1) (+ (+ off0 s0) a1 -1)))
(assert (= off1 (* a1 k1)))
(assert (>= k2 0))
(assert (<= (+ off1 s1) (* a2 k2)))
(assert (<= (* a2 k2) (+ (+ off1 s1) a2 -1)))
(assert (= off2 (* a2 k2)))
(assert (= end (+ off2 s2)))
; The struct alignment is the strictest field alignment, and the size is
; the raw end rounded up to it.
(assert (>= maxA a0)) (assert (>= maxA a1)) (assert (>= maxA a2))
(assert (or (= maxA a0) (= maxA a1) (= maxA a2)))
(assert (>= kS 0))
(assert (<= end (* maxA kS)))
(assert (<= (* maxA kS) (+ end maxA -1)))
(assert (= size (* maxA kS)))
; Negation of the obligation: some field is not fully inside [0, size),
; or two adjacent fields overlap.
(assert (or (> (+ off0 s0) size)
           (> (+ off1 s1) size)
           (> end size)
           (< off0 0)
           (< off1 (+ off0 s0))
           (< off2 (+ off1 s1))))
(check-sat)
