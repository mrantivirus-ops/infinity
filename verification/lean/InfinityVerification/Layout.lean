/-!
# Target layout rules reconstruction (obligations OB-LAY-001, OB-LAY-002,
# OB-LAY-003, OB-DIST-001)

Kernel-checked Lean 4 reconstruction of the layout obligations in
`verification/obligations.json`, for the rules implemented in
`compiler/target/target_model.cpp` (`layoutOfType`/`layoutCompound`:
struct §36.3, union §36.4, array §36.5, distinct §16.8) and pinned by the
golden layout tests.

Governing rules: IC23-PX Edition 5.2 sections 20.3.1 and 34.3 (Lean 4
normative reconstruction; axiom audit) and 34.7 (integer semantics). The
Z3 VCs vc-0005/vc-0006/vc-0007/vc-0008 discharge three-field
representative instances; this module proves the ARITY-GENERIC and
REPRESENTATION-GENERIC rules that the VC files and the obligation
registry explicitly leave open as the Lean reconstruction work.

## Part 1: struct layout (OB-LAY-001, Design v0.4 §36.3)

Sequential placement: field i is placed at `roundUp(rawEnd_{i-1},
align_i)` where `rawEnd_0 = 0` and `rawEnd_i = offset_i + size_i`; the
struct alignment is the strictest normalized field alignment (at least
1); the struct size is the raw end rounded up to the struct alignment.
Theorems: every field ends inside the struct; adjacent placed fields do
not overlap; the size is a multiple of the struct alignment; the struct
alignment dominates every field alignment.

## Part 2: union layout (OB-LAY-002, Design v0.4 §36.4)

Size = the largest member size rounded up to the strictest member
alignment; every member sits at offset 0 and fits; the size is a
multiple of the union alignment.

## Part 3: array layout (OB-LAY-003, Design v0.4 §36.5)

Within the accepted domain (the semantic layer rejects programs whose
aggregate size overflows the u32 span model before layout is queried;
the layout service saturates defensively only after that rejection),
the total size is the element stride times the element count, fits the
u32 model, and covers at least one full row of elements.

## Part 4: distinct layout (OB-DIST-001, Design v0.4 §16.8)

The layout of a distinct type is the layout of its representation, for
every representation: scalars (the pinned reference-profile table with
natural alignment), pointers, composites built from parts 1-3, and
distinct types themselves (representation-generic, beyond the
distinct-over-scalar table the Z3 VC ground-checks).

## Modeling assumptions (IC23-PX 34.5)

* Sizes and alignments are bounded naturals; the u32 arithmetic of
  the C++ is unbounded here, and the u32 bounds that the semantic layer
  enforces before layout are carried as explicit premises (the array
  accepted-domain premise) exactly as in the Z3 VCs.
* A member with ABI alignment 0 is normalized to alignment 1 by
  `normAlign`, matching the C++ `abiAlignBytes == 0 ? 1 :
  abiAlignBytes` normalization; member sizes may be 0.
* `roundUp` is the exact C++ `((value + align - 1) / align) * align`
  for nonzero align (with `value + (align+1) - 1` reduced to `value +
  align`).
* The C++-to-model correspondence itself is obligation OB-CHAIN-001
  (NOT_STARTED); it is not claimed here.
-/

namespace InfinityVerification.Layout

/- ## Shared arithmetic -/

/-- The C++ `roundUp(value, align)`; zero align is the identity branch. -/
def roundUp : Nat → Nat → Nat
  | value, 0 => value
  | value, align + 1 => (align + 1) * ((value + align) / (align + 1))

/-- The C++ alignment normalization `abiAlignBytes == 0 ? 1 :
abiAlignBytes` applied to a field alignment. -/
def normAlign : Nat → Nat
  | 0 => 1
  | align + 1 => align + 1

theorem normAlign_pos (a : Nat) : 1 ≤ normAlign a := by
  cases a <;> simp [normAlign]

/-- Linear arithmetic kernel used to transfer the div/mod facts below
without asking omega to see through the quotient term. -/
private theorem linear_le_of_add_eq (value a : Nat) :
    ∀ (X r : Nat), X + r = value + a → r ≤ a → value ≤ X := by
  intro X r he hr
  omega

private theorem linear_lt_of_add_eq (value a : Nat) :
    ∀ (X r : Nat), X + r = value + a → X < value + (a + 1) := by
  intro X r he
  omega

theorem roundUp_ge (value align : Nat) (h : 1 ≤ align) : value ≤ roundUp value align := by
  cases align with
  | zero => omega
  | succ a =>
    show value ≤ (a + 1) * ((value + a) / (a + 1))
    have h1 := Nat.div_add_mod (value + a) (a + 1)
    have h2 : (value + a) % (a + 1) < a + 1 :=
      Nat.mod_lt (value + a) (by omega : 0 < a + 1)
    have h2le : (value + a) % (a + 1) ≤ a := by omega
    exact linear_le_of_add_eq value a
      ((a + 1) * ((value + a) / (a + 1))) ((value + a) % (a + 1)) h1 h2le

theorem roundUp_lt_add (value align : Nat) (h : 1 ≤ align) :
    roundUp value align < value + align := by
  cases align with
  | zero => omega
  | succ a =>
    show (a + 1) * ((value + a) / (a + 1)) < value + (a + 1)
    have h1 := Nat.div_add_mod (value + a) (a + 1)
    exact linear_lt_of_add_eq value a
      ((a + 1) * ((value + a) / (a + 1))) ((value + a) % (a + 1)) h1

theorem roundUp_mod_zero (value align : Nat) (h : 1 ≤ align) :
    roundUp value align % align = 0 := by
  cases align with
  | zero => omega
  | succ a =>
    show (a + 1) * ((value + a) / (a + 1)) % (a + 1) = 0
    exact Nat.mul_mod_right (a + 1) ((value + a) / (a + 1))

theorem roundUp_mono {x y : Nat} (align : Nat) (h : x ≤ y) :
    roundUp x align ≤ roundUp y align := by
  cases align with
  | zero =>
    show x ≤ y
    omega
  | succ a =>
    show (a + 1) * ((x + a) / (a + 1)) ≤ (a + 1) * ((y + a) / (a + 1))
    have hxy : x + a ≤ y + a := Nat.add_le_add_right h a
    exact Nat.mul_le_mul_left (a + 1) (Nat.div_le_div_right hxy)

/- ## Part 1: struct layout (OB-LAY-001) -/

/-- One field's (size, ABI alignment) pair. -/
structure Field where
  size : Nat
  align : Nat

/-- The running raw end after placing `fields` from accumulator `acc`
(C++: `offset` after `offset += memberLayout.sizeBytes`). -/
def rawEndOf : List Field → Nat → Nat
  | [], acc => acc
  | f :: rest, acc =>
      rawEndOf rest (roundUp acc (normAlign f.align) + f.size)

/-- The placed (offset, size) pairs in declaration order (C++:
`layout.fields`). -/
def placedOf : List Field → Nat → List (Nat × Nat)
  | [], _ => []
  | f :: rest, acc =>
      (roundUp acc (normAlign f.align), f.size)
        :: placedOf rest (roundUp acc (normAlign f.align) + f.size)

/-- The struct alignment: the strictest normalized field alignment, at
least 1 (C++ `maxAlign` starting at 1). -/
def maxAlignOf : List Field → Nat
  | [] => 1
  | f :: rest => max (normAlign f.align) (maxAlignOf rest)

def structSize (fields : List Field) : Nat :=
  roundUp (rawEndOf fields 0) (maxAlignOf fields)

/-- Adjacent placed fields do not overlap: each placed pair's end is at
most the next pair's offset (pairwise, chained). -/
def NonOverlap : List (Nat × Nat) → Prop
  | [] => True
  | _ :: [] => True
  | p :: q :: rest => p.1 + p.2 ≤ q.1 ∧ NonOverlap (q :: rest)

theorem rawEndOf_ge (fields : List Field) : ∀ (acc : Nat), acc ≤ rawEndOf fields acc := by
  induction fields with
  | nil => intro acc; exact Nat.le_refl acc
  | cons f rest ih =>
    intro acc
    have h1 := roundUp_ge acc (normAlign f.align) (normAlign_pos f.align)
    have h2 : roundUp acc (normAlign f.align) ≤ roundUp acc (normAlign f.align) + f.size :=
      by omega
    have h3 := ih (roundUp acc (normAlign f.align) + f.size)
    simp only [rawEndOf]
    omega

theorem maxAlignOf_ge_one (fields : List Field) : 1 ≤ maxAlignOf fields := by
  induction fields with
  | nil => exact Nat.le_refl 1
  | cons f rest ih => simp only [maxAlignOf]; omega

theorem maxAlignOf_dominates : ∀ (fields : List Field) (f : Field), f ∈ fields →
    normAlign f.align ≤ maxAlignOf fields := by
  intro fields f
  induction fields with
  | nil => intro hf; cases hf
  | cons g rest ih =>
    intro hf
    cases List.mem_cons.mp hf with
    | inl heq =>
        subst heq
        simp only [maxAlignOf]
        omega
    | inr htail =>
        have ih2 := ih htail
        simp only [maxAlignOf]
        omega

/-- OB-LAY-001 (containment): every placed field ends no later than the
final raw end. -/
theorem placed_end_le_rawEnd (fields : List Field) : ∀ (acc : Nat) (p : Nat × Nat),
    p ∈ placedOf fields acc → p.1 + p.2 ≤ rawEndOf fields acc := by
  induction fields with
  | nil => intro acc p hp; cases hp
  | cons f rest ih =>
    intro acc p hp
    simp only [placedOf, rawEndOf] at hp ⊢
    cases List.mem_cons.mp hp with
    | inl heq =>
        subst heq
        show roundUp acc (normAlign f.align) + f.size
            ≤ rawEndOf rest (roundUp acc (normAlign f.align) + f.size)
        exact rawEndOf_ge rest _
    | inr htail =>
        exact ih (roundUp acc (normAlign f.align) + f.size) p htail

/-- OB-LAY-001 (offsets never precede the running start). -/
theorem placed_offset_ge (fields : List Field) : ∀ (acc : Nat) (p : Nat × Nat),
    p ∈ placedOf fields acc → acc ≤ p.1 := by
  induction fields with
  | nil => intro acc p hp; cases hp
  | cons f rest ih =>
    intro acc p hp
    simp only [placedOf] at hp
    cases List.mem_cons.mp hp with
    | inl heq =>
        subst heq
        show acc ≤ roundUp acc (normAlign f.align)
        exact roundUp_ge acc (normAlign f.align) (normAlign_pos f.align)
    | inr htail =>
        have h1 := roundUp_ge acc (normAlign f.align) (normAlign_pos f.align)
        have h2 := ih (roundUp acc (normAlign f.align) + f.size) p htail
        omega

/-- OB-LAY-001 (adjacent non-overlap): the placed list is NonOverlap. -/
theorem placed_nonOverlap (fields : List Field) : ∀ (acc : Nat),
    NonOverlap (placedOf fields acc) := by
  induction fields with
  | nil => intro acc; exact True.intro
  | cons f rest ih =>
    intro acc
    simp only [placedOf]
    cases h : placedOf rest (roundUp acc (normAlign f.align) + f.size) with
    | nil => exact True.intro
    | cons q tl =>
        have ihn := ih (roundUp acc (normAlign f.align) + f.size)
        rw [h] at ihn
        refine ⟨?_, ihn⟩
        have hq : q ∈ placedOf rest (roundUp acc (normAlign f.align) + f.size) := by
          rw [h]; exact List.Mem.head _
        exact placed_offset_ge rest (roundUp acc (normAlign f.align) + f.size) q hq

/-- OB-LAY-001 (main): every field lies fully inside the struct. -/
theorem struct_fields_inside (fields : List Field) (p : Nat × Nat)
    (hp : p ∈ placedOf fields 0) : p.1 + p.2 ≤ structSize fields := by
  have h1 := placed_end_le_rawEnd fields 0 p hp
  have h2 := roundUp_ge (rawEndOf fields 0) (maxAlignOf fields) (maxAlignOf_ge_one fields)
  unfold structSize
  omega

/-- OB-LAY-001: the struct size is a multiple of the struct alignment. -/
theorem struct_size_multiple (fields : List Field) :
    ∃ k, structSize fields = maxAlignOf fields * k := by
  have h1 := maxAlignOf_ge_one fields
  cases hma : maxAlignOf fields with
  | zero => exact absurd hma (by omega)
  | succ a =>
      refine ⟨(rawEndOf fields 0 + a) / (a + 1), ?_⟩
      unfold structSize
      rw [hma]
      rfl

/- ## Part 2: union layout (OB-LAY-002) -/

/-- The largest member size (C++ `maxSize` starting at 0). -/
def maxSizeOf : List Field → Nat → Nat
  | [], m => m
  | f :: rest, m => maxSizeOf rest (max m f.size)

def unionAlignOf : List Field → Nat
  | [] => 1
  | f :: rest => max (normAlign f.align) (unionAlignOf rest)

def unionSize (fields : List Field) : Nat :=
  roundUp (maxSizeOf fields 0) (unionAlignOf fields)

theorem maxSizeOf_ge (fields : List Field) : ∀ (m : Nat), m ≤ maxSizeOf fields m := by
  induction fields with
  | nil => intro m; exact Nat.le_refl m
  | cons f rest ih =>
    intro m
    have h := ih (max m f.size)
    simp only [maxSizeOf]
    omega

theorem maxSizeOf_member (fields : List Field) : ∀ (m : Nat) (f : Field), f ∈ fields →
    f.size ≤ maxSizeOf fields m := by
  induction fields with
  | nil => intro m f hf; cases hf
  | cons g rest ih =>
    intro m f hf
    cases List.mem_cons.mp hf with
    | inl heq =>
        subst heq
        have h := maxSizeOf_ge rest (max m f.size)
        simp only [maxSizeOf]
        omega
    | inr htail =>
        have h := ih (max m g.size) f htail
        simp only [maxSizeOf]
        omega

theorem unionAlignOf_ge_one (fields : List Field) : 1 ≤ unionAlignOf fields := by
  induction fields with
  | nil => exact Nat.le_refl 1
  | cons f rest ih => simp only [unionAlignOf]; omega

/-- OB-LAY-002 (main): every member fits in the union size. -/
theorem union_members_fit (fields : List Field) (f : Field) (hf : f ∈ fields) :
    f.size ≤ unionSize fields := by
  have h1 := maxSizeOf_member fields 0 f hf
  have h2 := roundUp_ge (maxSizeOf fields 0) (unionAlignOf fields) (unionAlignOf_ge_one fields)
  unfold unionSize
  omega

/-- OB-LAY-002: the union size is a multiple of the union alignment. -/
theorem union_size_multiple (fields : List Field) :
    ∃ k, unionSize fields = unionAlignOf fields * k := by
  have h1 := unionAlignOf_ge_one fields
  cases hua : unionAlignOf fields with
  | zero => exact absurd hua (by omega)
  | succ a =>
      refine ⟨(maxSizeOf fields 0 + a) / (a + 1), ?_⟩
      unfold unionSize
      rw [hua]
      rfl

/- ## Part 3: array layout (OB-LAY-003) -/

/-- The u32 span-model top bound (2^32 - 1) as the accepted-domain
frontier; the semantic layer rejects aggregates beyond it. -/
def u32max : Nat := 4294967295

def arraySize (stride count : Nat) : Nat := stride * count

/-- OB-LAY-003 (main): within the accepted domain the computed total is
the stride-count product, fits the u32 span model, and covers at least
one full row of elements. -/
theorem array_total_rule (stride count : Nat) (hs : 1 ≤ stride) (hc : 1 ≤ count)
    (hfit : stride * count ≤ u32max) :
    arraySize stride count = stride * count
      ∧ arraySize stride count ≤ u32max
      ∧ stride ≤ arraySize stride count
      ∧ count ≤ arraySize stride count := by
  unfold arraySize
  refine ⟨rfl, hfit, Nat.le_mul_of_pos_right stride (by omega), ?_⟩
  exact Nat.le_mul_of_pos_left count (by omega)

/- ## Part 4: distinct layout (OB-DIST-001) -/

/-- The 14 `PrimKind` constructors (as in TypeTable.lean). -/
inductive PrimKind where
  | void | bool | i8 | i16 | i32 | i64
  | u8 | u16 | u32 | u64
  | f32 | f64
  | size | uintptr

/-- The pinned reference-profile scalar size table
(`TargetMachine::sizeOfScalar`, LP64 System V); alignment = size on
this profile (`alignOfScalar` returns `sizeOfScalar`). -/
def sizeOfScalar : PrimKind → Nat
  | .void => 0
  | .bool => 1
  | .i8 => 1
  | .u8 => 1
  | .i16 => 2
  | .u16 => 2
  | .i32 => 4
  | .u32 => 4
  | .f32 => 4
  | .i64 => 8
  | .u64 => 8
  | .f64 => 8
  | .size => 8
  | .uintptr => 8

/-- Representation types for the layout service. -/
inductive Repr where
  | scalar : PrimKind → Repr
  | pointer : Repr
  | structR : List Field → Repr
  | unionR : List Field → Repr
  | arrayR : Repr → Nat → Repr
  | distinctR : Repr → Repr

/-- The layout service `layoutOfType` reduced to (size, ABI alignment).
The distinct case delegates by unwrapping, exactly as the C++ does. -/
def layoutOf : Repr → Nat × Nat
  | .scalar k => (sizeOfScalar k, sizeOfScalar k)
  | .pointer => (8, 8)
  | .structR fs => (structSize fs, maxAlignOf fs)
  | .unionR fs => (unionSize fs, unionAlignOf fs)
  | .arrayR elem count =>
      (arraySize (layoutOf elem).1 count, normAlign (layoutOf elem).2)
  | .distinctR r => layoutOf r

/-- OB-DIST-001 (representation-generic main theorem): the layout of a
distinct type equals the layout of its representation, for every
representation (scalar, pointer, composite, or distinct). -/
theorem distinct_layout_eq (r : Repr) : layoutOf (.distinctR r) = layoutOf r := rfl

/-- OB-DIST-001: distinct over every scalar of the pinned table. -/
theorem distinct_over_scalar (k : PrimKind) :
    layoutOf (.distinctR (.scalar k)) = (sizeOfScalar k, sizeOfScalar k) := rfl

/-- OB-DIST-001: distinct over a pointer representation. -/
theorem distinct_over_pointer :
    layoutOf (.distinctR .pointer) = (8, 8) := rfl

/-- OB-DIST-001: distinct over composite representations delegates to
parts 1-3. -/
theorem distinct_over_struct (fs : List Field) :
    layoutOf (.distinctR (.structR fs)) = layoutOf (.structR fs) := rfl

theorem distinct_over_union (fs : List Field) :
    layoutOf (.distinctR (.unionR fs)) = layoutOf (.unionR fs) := rfl

theorem distinct_over_array (elem : Repr) (count : Nat) :
    layoutOf (.distinctR (.arrayR elem count)) = layoutOf (.arrayR elem count) := rfl

/-- Every scalar of the pinned profile is naturally aligned to its
size (the `alignOfScalar = sizeOfScalar` profile fact). -/
theorem scalar_naturally_aligned (k : PrimKind) :
    (layoutOf (.scalar k)).1 = (layoutOf (.scalar k)).2 := by
  cases k <;> rfl

end InfinityVerification.Layout
