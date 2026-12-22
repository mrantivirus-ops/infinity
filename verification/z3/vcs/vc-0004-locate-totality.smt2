; obligation: OB-SM-001
; description: Line/column totality of SourceManager::locate - for every offset <= file size, locate returns line >= 1 and column >= 1, because lineStarts[0] = 0 (line 1 always starts at 0) and std::upper_bound returns the first index with a line start strictly greater than the clamped offset
; source: compiler/source/source_manager.cpp (SourceManager::locate, SourceManager::addFile)
; logic: UFLIA
; expect: unsat
; assumptions: Model of the arithmetic of locate(): the offset is clamped to bounded = min(offset, file size); with the premise offset <= size the clamp is the identity (bounded = offset >= 0). lineStarts is modeled as an uninterpreted function A : Int -> Int over indices 0..L-1 with L >= 1 and A(0) = 0 (addFile always pushes 0 first). The index returned by std::upper_bound(lineStarts.begin(), lineStarts.end(), bounded) is modeled as j, characterized relationally: every entry at an index i < j satisfies A(i) <= bounded, and j < L implies A(j) > bounded. This is exactly the upper_bound postcondition on the sorted (strictly increasing) range that addFile builds; the implementation then computes lineIndex = j - 1, line = lineIndex + 1 = j, and column = bounded - A(j-1) + 1. The VC is the negation of "line >= 1 and column >= 1", i.e. j < 1 or A(j-1) > bounded, which contradicts A(0) = 0 <= bounded (so j cannot be 0) and the upper_bound characterization (so A(j-1) <= bounded when j >= 1). Integer semantics, not bit-vector: the premises keep every quantity inside the uint32 range, and the column value stays < 2^32 for any file of size < 2^32 - 1 (see the Lean reconstruction for the no-wraparound argument).
(set-logic UFLIA)
(declare-fun A (Int) Int)
(declare-const L Int)
(declare-const size Int)
(declare-const offset Int)
(declare-const j Int)
; Premises: nonempty file, offset within the file, line 1 starts at 0.
(assert (>= L 1))
(assert (>= size 0))
(assert (>= offset 0))
(assert (<= offset size))
(assert (= (A 0) 0))
; std::upper_bound postcondition (relational characterization of j):
; j is a valid iterator position in [0, L];
; every entry strictly before index j is <= offset, and if j is in range it is > offset.
(assert (>= j 0))
(assert (<= j L))
(assert (forall ((i Int)) (=> (and (<= 0 i) (< i j)) (<= (A i) offset))))
(assert (=> (< j L) (> (A j) offset)))
; The implementation: lineIndex = j - 1; line = lineIndex + 1 = j;
; column = offset - A(j-1) + 1.
; Negation of the obligation: line < 1 or column < 1.
(assert (or (< j 1) (> (A (- j 1)) offset)))
(check-sat)
