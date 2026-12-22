/-!
# SourceManager reconstruction (obligation OB-SM-001)

Kernel-checked Lean 4 reconstruction of the source-manager obligations in
`verification/obligations.json`, for the contracts in
`compiler/source/source_manager.hpp` and the implementation in
`compiler/source/source_manager.cpp`.

Governing rules: IC23-PX Edition 5.2 sections 20.3.1 and 34.3 (Lean 4
normative reconstruction; axiom audit) and 34.7 (integer and bit-vector
semantics). `sorry`, `admit`, unapproved axioms and unchecked oracles are
banned; the axiom dependencies of every theorem below are audited in
`InfinityVerification/Audit.lean` and recorded in `build-2026-12-22.log`
and `axioms-audit.txt`.

## Part 1: span bounds (uint32 semantics, no wraparound)

`SourceSpan` fields are `std::uint32_t`. The two issuance assumptions
(offset <= size, length <= size - offset) imply offset + length <= size in
unbounded arithmetic, and since size < 2^32 the uint32 addition of the
span end does not wrap around: the reduced value equals the unbounded
sum.

## Part 2: line/column totality of locate()

`locate(file, offset)` clamps to `bounded = min(offset, size)` and finds
the last line start `<= bounded` via `std::upper_bound` over the
`lineStarts` range that `addFile` builds (first entry 0, then the strictly
increasing positions after each newline). Model: `firstGt` is the index
`std::upper_bound` returns on that sorted range; `locateLine` and
`locateColumn` mirror the two arithmetic results of the implementation.
Because `lineStarts[0] = 0 <= bounded`, the returned index is >= 1, so the
line index `j - 1` is in range, `line = j >= 1`, the selected line start
is `<= bounded` (entries before the first-gt index are `<= bounded`), and
`column = bounded - start + 1 >= 1` is computed without truncation. For
any file of size < 2^32 - 1 the column also fits uint32, so the C++
uint32 column computation does not wrap and equals the model value.

## Modeling assumptions (IC23-PX 34.5)

* uint32 values are modeled as bounded naturals; uint32 arithmetic is
  unbounded arithmetic reduced mod 2^32 (the exact C++ unsigned
  semantics).
* `std::upper_bound` over the strictly increasing `lineStarts` range is
  modeled by `firstGt`; on a sorted range the two return the same index.
* The C++-to-model correspondence itself (source-to-binary refinement)
  is obligation OB-CHAIN-001, which remains NOT_STARTED; it is not
  claimed here.
-/

namespace InfinityVerification.SourceManager

/-- The uint32 modulus, 2^32. -/
def u32mod : Nat := 4294967296

/-- uint32 addition: unbounded addition reduced modulo 2^32, i.e. the
exact C++ `unsigned` semantics. -/
def u32add (a b : Nat) : Nat := (a + b) % u32mod

/-- OB-SM-001 (span bounds, unbounded arithmetic): the two span-issuance
assumptions imply that the span end is within the file. -/
theorem spanEnd_le_size {size offset length : Nat}
    (h1 : offset ≤ size) (h2 : length ≤ size - offset) :
    offset + length ≤ size := by
  omega

/-- OB-SM-001 (span bounds, uint32 semantics): with the file size in
uint32 range, the uint32 addition of the span end does not wrap around
and stays within the file. -/
theorem spanEnd_u32_no_wraparound {size offset length : Nat}
    (hsize : size < u32mod) (h1 : offset ≤ size) (h2 : length ≤ size - offset) :
    u32add offset length = offset + length ∧ offset + length ≤ size := by
  have hle := spanEnd_le_size h1 h2
  refine ⟨?_, hle⟩
  simp only [u32add]
  exact Nat.mod_eq_of_lt (by omega)

/-- Index of the first entry of `starts` strictly greater than `b`
(0 if none): the index `std::upper_bound` returns on a sorted range. -/
def firstGt : List Nat → Nat → Nat
  | [], _ => 0
  | s :: rest, b => if s > b then 0 else 1 + firstGt rest b

/-- The `lineStarts[lineIndex]` lookup of the implementation, with an
out-of-range default 0 (never used: `firstGt_cons_zero_pos` keeps the
index in range). -/
def nthD : List Nat → Nat → Nat
  | [], _ => 0
  | s :: _, 0 => s
  | _ :: rest, i + 1 => nthD rest i

/-- `locate`: with `j` the upper_bound index and `lineIndex = j - 1`,
`line = lineIndex + 1` and `column = bounded - starts[lineIndex] + 1`,
exactly as in `SourceManager::locate`. -/
def locateLine (starts : List Nat) (bounded : Nat) : Nat :=
  (firstGt starts bounded - 1) + 1

def locateColumn (starts : List Nat) (bounded : Nat) : Nat :=
  bounded - nthD starts (firstGt starts bounded - 1) + 1

/-- The upper_bound index over a nonempty range that starts at 0 is at
least 1 (`0 <= bounded` always holds for naturals), so
`lineIndex = j - 1` is a genuine index into the range. -/
theorem firstGt_cons_zero_pos (rest : List Nat) (b : Nat) :
    1 ≤ firstGt (0 :: rest) b := by
  simp only [firstGt]
  split <;> omega

/-- Every entry at an index strictly before the upper_bound index is
`<= b`: the upper_bound postcondition for the selected line start. -/
theorem nthD_before_firstGt_le : ∀ (starts : List Nat) (b i : Nat),
    i < firstGt starts b → nthD starts i ≤ b := by
  intro starts
  induction starts with
  | nil => intro b i h; simp only [firstGt] at h; omega
  | cons s rest ih =>
    intro b i h
    simp only [firstGt] at h
    split at h
    · omega
    · cases i with
      | zero => simp only [nthD]; omega
      | succ i' => simp only [nthD]; exact ih b i' (by omega)

/-- OB-SM-001 (locate totality, line): the upper_bound index is >= 1, so
`line = lineIndex + 1 = j >= 1`. -/
theorem locate_line_total (starts : List Nat) (bounded : Nat)
    (h0 : ∃ rest, starts = 0 :: rest) :
    1 ≤ firstGt starts bounded ∧ 1 ≤ locateLine starts bounded := by
  obtain ⟨rest, rfl⟩ := h0
  have hj := firstGt_cons_zero_pos rest bounded
  refine ⟨hj, ?_⟩
  simp only [locateLine]
  omega

/-- OB-SM-001 (locate totality, column): the selected line start is
`<= bounded`, so `column = bounded - start + 1 >= 1` is computed without
truncation. -/
theorem locate_column_total (starts : List Nat) (bounded : Nat)
    (h0 : ∃ rest, starts = 0 :: rest) :
    nthD starts (firstGt starts bounded - 1) ≤ bounded
      ∧ 1 ≤ locateColumn starts bounded := by
  obtain ⟨rest, rfl⟩ := h0
  have hj := firstGt_cons_zero_pos rest bounded
  have hnth := nthD_before_firstGt_le (0 :: rest) bounded
    (firstGt (0 :: rest) bounded - 1) (by omega)
  exact ⟨hnth, by simp only [locateColumn]; omega⟩

/-- OB-SM-001 (locate column, uint32 faithfulness): whenever
`bounded + 1 < 2^32` (any file whose size is below the uint32 top minus
one), the column fits uint32, so the C++ uint32 column addition does not
wrap and equals this value. -/
theorem locate_column_u32_no_wrap (starts : List Nat) (bounded : Nat)
    (h0 : ∃ rest, starts = 0 :: rest) (hbounded : bounded + 1 < u32mod) :
    locateColumn starts bounded < u32mod := by
  obtain ⟨rest, rfl⟩ := h0
  have hj := firstGt_cons_zero_pos rest bounded
  have hnth := nthD_before_firstGt_le (0 :: rest) bounded
    (firstGt (0 :: rest) bounded - 1) (by omega)
  simp only [locateColumn]
  omega

end InfinityVerification.SourceManager
