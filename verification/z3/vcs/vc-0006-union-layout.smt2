; obligation: OB-LAY-002
; description: Native union layout rule (Design v0.4 §36.4) - the union
;   size is the largest member size rounded up to the union alignment (the
;   strictest member alignment): every member fits, and the size is a
;   multiple of the alignment.
; source: compiler/target/target_model.cpp (layoutOfType, union case)
; logic: QF_NIA
; expect: unsat
; assumptions: member sizes are non-negative integers; member alignments are
;   in {1,2,4,8}; the largest member size and strictest alignment are
;   selected by the max constraints below.
(set-logic QF_NIA)
(declare-const sA Int) (declare-const aA Int)
(declare-const sB Int) (declare-const aB Int)
(declare-const maxS Int) (declare-const maxA Int)
(declare-const size Int) (declare-const k Int)
(assert (>= sA 0)) (assert (>= sB 0))
(assert (>= aA 1)) (assert (<= aA 8))
(assert (>= aB 1)) (assert (<= aB 8))
(assert (>= maxS sA)) (assert (>= maxS sB))
(assert (or (= maxS sA) (= maxS sB)))
(assert (>= maxA aA)) (assert (>= maxA aB))
(assert (or (= maxA aA) (= maxA aB)))
; size = roundUp(maxS, maxA): the unique multiple of maxA in [maxS, maxS+maxA-1].
(assert (>= k 0))
(assert (<= maxS (* maxA k)))
(assert (<= (* maxA k) (+ maxS maxA -1)))
(assert (= size (* maxA k)))
; Negation: some member does not fit in the union size.
(assert (or (> sA size) (> sB size)))
(check-sat)
