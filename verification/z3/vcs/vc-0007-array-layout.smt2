; obligation: OB-LAY-003
; description: Array layout rule (Design v0.4 §36.5) - the total size is
;   the element stride times the element count, and programs whose aggregate
;   size overflows the u32 span model are rejected (the layout service
;   saturates defensively only after that rejection): within the accepted
;   domain the product never exceeds the u32 bound.
; source: compiler/target/target_model.cpp (layoutOfType, array case) and
;   compiler/semantic/semantic.cpp (applyDims size guard)
; logic: QF_NIA
; expect: unsat
; assumptions: the stride is a positive integer (element allocation size),
;   the count is a positive integer, and the program is accepted only when
;   stride * count fits the u32 span model (2^32-1).
(set-logic QF_NIA)
(declare-const stride Int)
(declare-const count Int)
(declare-const total Int)
(assert (>= stride 1))
(assert (>= count 1))
; Accepted-domain premise: the product fits the u32 model.
(assert (<= (* stride count) 4294967295))
; The layout rule computes the product.
(assert (= total (* stride count)))
; Negation of the obligation: the computed total exceeds the u32 bound, or
; is smaller than one full row of elements.
(assert (or (> total 4294967295) (< total stride) (< total count)))
(check-sat)
