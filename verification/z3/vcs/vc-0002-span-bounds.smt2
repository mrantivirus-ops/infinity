; obligation: OB-SM-001
; description: SourceManager span invariant - for every issued span, offset+length <= file size, with no uint32 wraparound, given the two issuance assumptions
; source: compiler/source/source_manager.hpp (SourceSpan)
; logic: QF_BV
; expect: unsat
; assumptions: offsets and lengths are unsigned 32-bit values; a span is issued only when (a) offset <= file size and (b) length <= size - offset; file size fits in uint32. Bit-vector semantics are the exact C++ unsigned semantics (modulo is irrelevant here because the premises prevent wraparound).
(set-logic QF_BV)
(declare-const size (_ BitVec 32))
(declare-const offset (_ BitVec 32))
(declare-const length (_ BitVec 32))
(assert (bvule offset size))
(assert (bvule length (bvsub size offset)))
; Negation of the obligation: the end of the span exceeds the file size.
(assert (bvugt (bvadd offset length) size))
(check-sat)
