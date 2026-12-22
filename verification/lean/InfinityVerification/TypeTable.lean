/-!
# TypeTable reconstruction (obligation OB-TT-002)

Kernel-checked Lean 4 reconstruction of the primitive-width obligation in
`verification/obligations.json`, for the contract in
`compiler/ir/common/type_table.hpp` and the implementation in
`compiler/ir/common/type_table.cpp` (`TypeTable::scalarBits`).

Governing rules: IC23-PX Edition 5.2 sections 20.3.1, 34.3 (Lean 4
normative reconstruction; axiom audit), 34.7 (semantic domain). Axiom
dependencies audited in `InfinityVerification/Audit.lean`.

Claim reconstructed: every `PrimKind` constructor maps to a defined scalar
bit width in the documented set {0, 1, 8, 16, 32, 64}, and pointer records
report the target-independent address-model width 64 (which is in the
set).

## Modeling assumptions (IC23-PX 34.5)

* The `PrimKind` domain is exactly the 14 constructors of the C++ enum
  (`PrimKind` is a scoped enum over `std::uint8_t`, but the C++ type
  system admits only these 14 named values; the unreachable fallthrough
  `return 0` of the switch covers out-of-domain scratch values only).
* The width table below is a literal transcription of the `scalarBits`
  switch in `compiler/ir/common/type_table.cpp`.
* The C++-to-model correspondence itself is obligation OB-CHAIN-001
  (NOT_STARTED); it is not claimed here.
-/

namespace InfinityVerification.TypeTable

/-- The 14 `PrimKind` constructors of the implemented v0.1 subset
(`compiler/ir/common/type_table.hpp`), in enum order. -/
inductive PrimKind where
  | void | bool | i8 | i16 | i32 | i64
  | u8 | u16 | u32 | u64
  | f32 | f64
  | size | uintptr

/-- `TypeTable::scalarBits` on primitive records: a literal transcription
of the switch in `compiler/ir/common/type_table.cpp`. -/
def primScalarBits : PrimKind → Nat
  | .void => 0
  | .bool => 1
  | .i8 => 8
  | .i16 => 16
  | .i32 => 32
  | .i64 => 64
  | .u8 => 8
  | .u16 => 16
  | .u32 => 32
  | .u64 => 64
  | .f32 => 32
  | .f64 => 64
  | .size => 64
  | .uintptr => 64

/-- The documented set of primitive scalar widths. -/
def DocumentedWidth (w : Nat) : Prop :=
  w = 0 ∨ w = 1 ∨ w = 8 ∨ w = 16 ∨ w = 32 ∨ w = 64

/-- The implemented `TypeKind` subset. -/
inductive TypeKind where
  | prim | pointer

/-- `TypeTable::scalarBits` including pointer records: pointers report
the target-independent address-model width 64. -/
def scalarBits : TypeKind → PrimKind → Nat
  | .prim, k => primScalarBits k
  | .pointer, _ => 64

/-- OB-TT-002: every PrimKind constructor maps to a defined width in the
documented set {0, 1, 8, 16, 32, 64}. -/
theorem primScalarBits_documented (k : PrimKind) :
    DocumentedWidth (primScalarBits k) := by
  cases k <;> simp [primScalarBits, DocumentedWidth]

/-- OB-TT-002 (pointer half): pointer records report the address-model
width 64, which lies in the documented set. -/
theorem pointerScalarBits (k : PrimKind) :
    scalarBits .pointer k = 64 ∧ DocumentedWidth (scalarBits .pointer k) := by
  simp [scalarBits, DocumentedWidth]

end InfinityVerification.TypeTable
