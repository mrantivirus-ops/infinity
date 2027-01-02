(*=============================================================================
  OB-HOL4-001: Independent HOL4 assurance for the INFINITY source manager
  and type table contracts (IC23-PX Edition 5.2 sections 20.3.2, 34.4).

  The propositions below are the OB-SM-001 and OB-TT-002 obligations of
  verification/obligations.json — the same propositions the Lean 4
  reconstruction (verification/lean/InfinityVerification/SourceManager.lean
  and TypeTable.lean) proves over the same models. The correspondence is
  the shared statement: two independent proof kernels (Lean 4.37.1 and
  this HOL4 kernel) each check the identical theorems over the identical
  model definitions; neither imports or trusts the other.

  Modeling assumptions (IC23-PX 34.5): uint32 arithmetic is unbounded
  arithmetic reduced mod 2^32 (exact C++ unsigned semantics);
  std::upper_bound over the strictly increasing line-starts range is
  modeled by firstGt; the PrimKind domain is exactly the 14 constructors;
  the width table is a literal transcription of TypeTable::scalarBits.
  The source-to-binary correspondence is obligation OB-CHAIN-001 and is
  not claimed here.
 =============================================================================*)

open HolKernel Parse boolLib bossLib arithmeticTheory listTheory metisLib

val _ = new_theory "InfinityVerification";

(* ------------------------------------------------------------------ *)
(* Part 1: the source-manager span bounds (OB-SM-001)                  *)
(* ------------------------------------------------------------------ *)

(* The two issuance assumptions imply the span end is within the file. *)
val span_end_le_size = store_thm(
  "span_end_le_size",
  ``!size offset length.
      offset <= size /\ length <= size - offset ==> offset + length <= size``,
  REPEAT STRIP_TAC >> DECIDE_TAC);

(* With the file size in uint32 range, the uint32 addition of the span
   end does not wrap around and stays within the file. *)
val span_end_u32_no_wraparound = store_thm(
  "span_end_u32_no_wraparound",
  ``!size offset length.
      size < 4294967296n /\ offset <= size /\ length <= size - offset ==>
      ((offset + length) MOD 4294967296n = offset + length /\
       offset + length <= size)``,
  REPEAT STRIP_TAC >- (
    `offset + length < 4294967296n` by DECIDE_TAC >>
    METIS_TAC [arithmeticTheory.LESS_MOD]
  ) >>
  DECIDE_TAC);

(* ------------------------------------------------------------------ *)
(* Part 2: locate() line/column totality (OB-SM-001)                   *)
(* ------------------------------------------------------------------ *)

(* Index of the first entry of `starts` strictly greater than `b` (0 if
   none): the index std::upper_bound returns on a sorted range. *)
val firstGt =
  Define `firstGt [] b = 0n /\
            (firstGt (s::rest) b =
               if b < s then 0n else 1n + firstGt rest b)`;

(* The nthD lookup with an out-of-range default 0 (never used under the
   firstGt_cons_zero_pos bound). *)
val nthD =
  Define `(nthD [] i = 0n) /\
          (nthD (s::rest) 0n = s) /\
          (nthD (s::rest) (SUC i) = nthD rest i)`;

(* locate() with `j` the upper_bound index and `lineIndex = j - 1`:
   line = lineIndex + 1 and column = bounded - starts[lineIndex] + 1,
   exactly as in SourceManager::locate. *)
val locateLine =
  Define `locateLine starts bounded = (firstGt starts bounded - 1n) + 1n`;

val locateColumn =
  Define `locateColumn starts bounded =
            bounded - nthD starts (firstGt starts bounded - 1n) + 1n`;

(* The upper_bound index over a nonempty range starting at 0 is >= 1. *)
val firstGt_cons_zero_pos = store_thm(
  "firstGt_cons_zero_pos",
  ``!rest b. 1n <= firstGt (0n::rest) b``,
  REPEAT STRIP_TAC >>
  `firstGt (0n::rest) b = if b < 0n then 0n else 1n + firstGt rest b` by
    (ONCE_REWRITE_TAC [firstGt] >> REFL_TAC) >>
  Cases_on `b < 0n` >| [
    FULL_SIMP_TAC arith_ss [firstGt] >> DECIDE_TAC
  , FULL_SIMP_TAC arith_ss [firstGt] >> DECIDE_TAC
  ]);

(* Every entry at an index strictly before the upper_bound index is
   <= b: the upper_bound postcondition for the selected line start. *)
val nthD_before_firstGt_le = store_thm(
  "nthD_before_firstGt_le",
  ``!starts b i. i < firstGt starts b ==> nthD starts i <= b``,
  Induct_on `starts` >- (
    REPEAT STRIP_TAC >>
    `firstGt [] b = 0n` by (ONCE_REWRITE_TAC [firstGt] >> REFL_TAC) >>
    FULL_SIMP_TAC arith_ss [] >> NO_TAC
  ) >>
  REPEAT STRIP_TAC >>
  `firstGt (h::starts) b = if b < h then 0n else 1n + firstGt starts b` by
    (ONCE_REWRITE_TAC [firstGt] >> REFL_TAC) >>
  Cases_on `b < h` >- (
    FULL_SIMP_TAC arith_ss [] >> NO_TAC
  ) >>
  Cases_on `i` >- (
    `nthD (h::starts) 0n = h` by (ONCE_REWRITE_TAC [nthD] >> REFL_TAC) >>
    FULL_SIMP_TAC arith_ss [] >> DECIDE_TAC
  ) >>
  `nthD (h::starts) (SUC n) = nthD starts n` by
    (ONCE_REWRITE_TAC [nthD] >> REFL_TAC) >>
  FULL_SIMP_TAC arith_ss [] >>
  `n < firstGt starts b` by DECIDE_TAC >>
  METIS_TAC []);

(* OB-SM-001 (locate totality, line): the upper_bound index is >= 1, so
   line = lineIndex + 1 = j >= 1. *)
val locate_line_total = store_thm(
  "locate_line_total",
  ``!rest b. 1n <= firstGt (0n::rest) b /\ 1n <= locateLine (0n::rest) b``,
  REPEAT STRIP_TAC >- METIS_TAC [firstGt_cons_zero_pos] >>
  `1n <= firstGt (0n::rest) b` by METIS_TAC [firstGt_cons_zero_pos] >>
  `locateLine (0n::rest) b = (firstGt (0n::rest) b - 1n) + 1n` by
    (ONCE_REWRITE_TAC [locateLine] >> REFL_TAC) >>
  FULL_SIMP_TAC arith_ss [] >> DECIDE_TAC);

(* OB-SM-001 (locate totality, column): the selected line start is
   <= bounded, so column = bounded - start + 1 >= 1. *)
val locate_column_total = store_thm(
  "locate_column_total",
  ``!rest b.
      nthD (0n::rest) (firstGt (0n::rest) b - 1n) <= b /\
      1n <= locateColumn (0n::rest) b``,
  REPEAT STRIP_TAC >- (
    `1n <= firstGt (0n::rest) b` by METIS_TAC [firstGt_cons_zero_pos] >>
    `firstGt (0n::rest) b - 1n < firstGt (0n::rest) b` by DECIDE_TAC >>
    METIS_TAC [nthD_before_firstGt_le]
  ) >>
  `1n <= firstGt (0n::rest) b` by METIS_TAC [firstGt_cons_zero_pos] >>
  `firstGt (0n::rest) b - 1n < firstGt (0n::rest) b` by DECIDE_TAC >>
  `nthD (0n::rest) (firstGt (0n::rest) b - 1n) <= b` by
    METIS_TAC [nthD_before_firstGt_le] >>
  `locateColumn (0n::rest) b =
     b - nthD (0n::rest) (firstGt (0n::rest) b - 1n) + 1n` by
    (ONCE_REWRITE_TAC [locateColumn] >> REFL_TAC) >>
  FULL_SIMP_TAC arith_ss [] >> DECIDE_TAC);

(* ------------------------------------------------------------------ *)
(* Part 3: the type-table primitive widths (OB-TT-002)                 *)
(* ------------------------------------------------------------------ *)

val _ = Datatype `
  PrimKind = Void | Bool | I8 | I16 | I32 | I64
           | U8 | U16 | U32 | U64 | F32 | F64 | Size | Uintptr`;

val _ = Datatype `
  TypeKind = Prim | Pointer`;

(* A literal transcription of TypeTable::scalarBits, including the
   target-independent address-model width 64 for pointers. *)
val scalarBits =
  Define `(scalarBits Prim Void = 0n) /\
          (scalarBits Prim Bool = 1n) /\
          (scalarBits Prim I8 = 8n) /\
          (scalarBits Prim I16 = 16n) /\
          (scalarBits Prim I32 = 32n) /\
          (scalarBits Prim I64 = 64n) /\
          (scalarBits Prim U8 = 8n) /\
          (scalarBits Prim U16 = 16n) /\
          (scalarBits Prim U32 = 32n) /\
          (scalarBits Prim U64 = 64n) /\
          (scalarBits Prim F32 = 32n) /\
          (scalarBits Prim F64 = 64n) /\
          (scalarBits Prim Size = 64n) /\
          (scalarBits Prim Uintptr = 64n) /\
          (scalarBits Pointer _ = 64n)`;

(* OB-TT-002: every PrimKind constructor maps to a defined width in the
   documented set {0, 1, 8, 16, 32, 64}. *)
val prim_scalar_bits_documented = store_thm(
  "prim_scalar_bits_documented",
  ``!k. scalarBits Prim k IN {0n; 1n; 8n; 16n; 32n; 64n}``,
  Cases >> RW_TAC std_ss [scalarBits] >> EVAL_TAC);

(* OB-TT-002 (pointer half): pointers report the address-model width 64,
   which lies in the documented set. *)
val pointer_scalar_bits = store_thm(
  "pointer_scalar_bits",
  ``!k. scalarBits Pointer k = 64n /\
       scalarBits Pointer k IN {0n; 1n; 8n; 16n; 32n; 64n}``,
  REPEAT STRIP_TAC >- (Cases_on `k` >> EVAL_TAC) >>
  Cases_on `k` >> EVAL_TAC);

val _ = export_theory();
