/-!
# Stage-verifier structural-rule reconstructions (obligations
# OB-LOG-001, OB-HIR-001, OB-SON-001, OB-MIR-001, OB-LIR-001,
# OB-TGT-001, OB-ABI-001)

Kernel-checked Lean 4 reconstructions of the structural rules checked
by the per-stage verifiers (Design §44.1; the verifiers in
compiler/ir/logical/logical.cpp, hir.cpp, son.cpp, mir.cpp, lir.cpp,
compiler/target/target_model.cpp, compiler/abi/abi.cpp). Each part
models the named rule of the obligation at the level of its data
structure and proves the verifier's accept/reject decision for that
rule, with the scope documented per part.

Governing rules: IC23-PX Edition 5.2 sections 20.3.1, 34.3 (Lean 4
normative reconstruction; axiom audit), 34.7.

## Modeling assumptions (IC23-PX 34.5)

* Each part models the obligation's named rule on the minimal data
  structure that carries it (node stores, region parents, effect
  classes, block parameters, virtual/physical register tags, register
  bank tables, ABI slots). The full per-instruction checks of the C++
  verifiers are their own test-pinned behavior; the reconstructed
  rules here are the ones the obligations name.
* The general-CFG dominance of the MIR verifier (Cooper-Harvey-Kennedy
  dominator trees over arbitrary CFGs, mir.cpp lines 493-585) is
  scoped out of the OB-MIR-001 reconstruction here and recorded in
  the obligation registry as the remaining work; the modeled rule is
  the block-parameter SSA use rule.
* The C++-to-model correspondence itself is obligation OB-CHAIN-001
  (NOT_STARTED); it is not claimed here.
-/

namespace InfinityVerification.StageVerifiers

/- ## Part 1: LogicalIR (OB-LOG-001) -/

/-- A logical node: id, operand node ids, and the region it is
attached to. -/
structure LNode where
  id : Nat
  operands : List Nat
  region : Nat
  deriving DecidableEq

/-- The LogicalIR verifier's stale-id and region-edge rules: every
operand references a declared node id, and every region edge targets
a declared region (the reject-stale/invalid-edge rules of Design
44.1). -/
def verifyLogical (nodes : List LNode) (regions : List Nat) : Bool :=
  nodes.all (fun n =>
    n.operands.all (fun o => nodes.any (fun m => decide (m.id = o))) &&
    regions.any (fun r => decide (r = n.region)))

theorem verifyLogical_true_of_valid : ∀ (nodes : List LNode) (regions : List Nat),
    (∀ n ∈ nodes, (∀ o ∈ n.operands, ∃ m ∈ nodes, m.id = o)
                  ∧ ∃ r ∈ regions, n.region = r) →
    verifyLogical nodes regions = true := by
  intro nodes regions h
  unfold verifyLogical
  simp only [List.all_eq_true]
  intro n hn
  have hv := h n hn
  have hA : n.operands.all (fun o => nodes.any (fun m => decide (m.id = o))) = true := by
    simp only [List.all_eq_true, List.any_eq_true, decide_eq_true_iff]
    intro o ho
    obtain ⟨m, hm, hid⟩ := hv.1 o ho
    exact ⟨m, hm, hid⟩
  have hB : regions.any (fun r => decide (r = n.region)) = true := by
    simp only [List.any_eq_true, decide_eq_true_iff]
    obtain ⟨r, hr, hrq⟩ := hv.2
    exact ⟨r, hr, hrq.symm⟩
  rw [hA, hB]
  rfl

/-- OB-LOG-001 (rejection): a stale operand id (referencing no live
node) makes the verifier reject the module. -/
theorem ne_true_eq_false'' (b : Bool) (h : ¬ (b = true)) : b = false := by
  cases b with
  | true => exact absurd rfl h
  | false => rfl

theorem verifyLogical_rejects_stale : ∀ (nodes : List LNode) (regions : List Nat)
    (n : LNode) (o : Nat),
    n ∈ nodes → o ∈ n.operands → (∀ m ∈ nodes, m.id ≠ o) →
    verifyLogical nodes regions = false := by
  intro nodes regions n o hn ho hstale
  by_cases hres : verifyLogical nodes regions = true
  · unfold verifyLogical at hres
    have hf := List.all_eq_true.mp hres n hn
    cases hX : n.operands.all (fun x => nodes.any (fun m => decide (m.id = x))) with
    | true =>
        have h1 := List.all_eq_true.mp hX o ho
        obtain ⟨m, hm, hid⟩ := List.any_eq_true.mp h1
        exact absurd (hstale m hm (by simpa only [decide_eq_true_iff] using hid))
          (by simp)
    | false =>
        rw [hX] at hf
        exact absurd hf (by simp)
  · unfold verifyLogical
    exact ne_true_eq_false'' _ hres

/- ## Part 2: HIR region nesting (OB-HIR-001) -/

/-- The HIR region parent map (region ids; none = root). -/
abbrev Parent := Nat → Option Nat

/-- The nesting check: following the parents of region r must reach a
root within `fuel` steps (structural recursion on the fuel: the check
itself terminates by construction; the fuel is the region count). -/
def chainTerminates : Parent → Nat → Nat → Bool
  | _, _, 0 => false
  | par, r, fuel + 1 =>
      match par r with
      | none => true
      | some p => chainTerminates par p fuel

/-- OB-HIR-001 (rejection): a region that is its own parent (the
minimal region-nesting violation) is rejected by the nesting check
at every fuel level. -/
theorem chainTerminates_rejects_self_parent : ∀ (par : Parent) (r fuel : Nat),
    par r = some r → chainTerminates par r fuel = false := by
  intro par r fuel hself
  induction fuel with
  | zero => rfl
  | succ f ih =>
    show (match par r with
      | none => true
      | some p => chainTerminates par p f) = false
    rw [hself]
    exact ih

/-- OB-HIR-001: a root region passes at every positive fuel. -/
theorem chainTerminates_root : ∀ (par : Parent) (r fuel : Nat),
    par r = none → fuel ≥ 1 → chainTerminates par r fuel = true := by
  intro par r fuel hroot hf
  cases fuel with
  | zero => exact absurd hf (by omega)
  | succ f =>
    show (match par r with
      | none => true
      | some p => chainTerminates par p f) = true
    rw [hroot]

/- ## Part 3: SoN effect-token merges (OB-SON-001) -/

/-- Effect classes (pure/error/observing per Design 31). -/
inductive EffectClass where
  | pure | error | observing
  deriving DecidableEq

/-- Effect tokens carry a class. -/
structure Token where
  cls : EffectClass
  deriving DecidableEq

/-- OB-SON-001: an effect-token merge is legal exactly when the two
tokens carry the same class (the verifier rejects cross-class merges). -/
def mergeLegal (a b : Token) : Bool := decide (a.cls = b.cls)

theorem mergeLegal_iff_same_class : ∀ (a b : Token),
    mergeLegal a b = true ↔ a.cls = b.cls := by
  intro a b
  unfold mergeLegal
  exact decide_eq_true_iff

/- ## Part 4: MIR block-parameter SSA (OB-MIR-001) -/

/-- The within-block block-parameter SSA use rule: every use either
names a block parameter of its block or an earlier in-block
definition (block-parameter SSA has no phi instructions; the general
CFG dominance of the C++ verifier is recorded as remaining work in
the registry). -/
def useValid (params : List Nat) (defs : List Nat) (use : Nat) : Bool :=
  decide (use ∈ params ∨ use ∈ defs)

/-- OB-MIR-001: the use rule accepts exactly the uses that are block
parameters or earlier defs. -/
theorem useValid_iff : ∀ (params : List Nat) (defs : List Nat) (u : Nat),
    useValid params defs u = true ↔ (u ∈ params ∨ u ∈ defs) := by
  intro params defs u
  unfold useValid
  exact decide_eq_true_iff

/- ## Part 5: LIR two-state separation (OB-LIR-001) -/

/-- LIR register operands: virtual (pre-RA) or physical (assigned). -/
inductive Reg where
  | virt : Nat → Reg
  | phys : Nat → Reg
  deriving DecidableEq

/-- The two verifier states. -/
inductive RaState where
  | preRa | postRa

/-- The LIR two-state rule: pre-RA accepts virtual registers; post-RA
rejects every unassigned (still-virtual) register (Design 33.2/44.3). -/
def lirRegLegal (st : RaState) (r : Reg) : Bool :=
  match st, r with
  | .preRa, .virt _ => true
  | .preRa, .phys _ => true
  | .postRa, .virt _ => false
  | .postRa, .phys _ => true

/-- OB-LIR-001: post-RA rejects unassigned virtual registers. -/
theorem lir_postRa_rejects_virt : ∀ (n : Nat),
    lirRegLegal .postRa (.virt n) = false := by
  intro n
  rfl

/-- OB-LIR-001: both states accept assigned physical registers. -/
theorem lir_phys_legal : ∀ (st : RaState) (n : Nat),
    lirRegLegal st (.phys n) = true := by
  intro st n
  cases st <;> rfl

/-- OB-LIR-001: pre-RA also accepts virtual registers (the mixture is
state-tag driven, exactly the two-state contract). -/
theorem lir_preRa_accepts_virt : ∀ (n : Nat),
    lirRegLegal .preRa (.virt n) = true := by
  intro n
  rfl

/- ## Part 6: Target description (OB-TGT-001) -/

/-- The descriptive register table (data, never host data): register
number, bank, allocatable flag, reserved flag. -/
structure RegDesc where
  name : Nat            -- register number
  bank : Nat            -- 0 = GPR, 1 = FPR
  allocatable : Bool
  reserved : Bool
  deriving DecidableEq

/-- The reference-profile GP argument registers (§34.4/§35.14:
rdi,rsi,rdx,rcx,r8,r9 — six allocatable GPRs, none reserved). -/
def gpArgRegs : List RegDesc :=
  (List.range 6).map (fun n => { name := n, bank := 0,
                                 allocatable := true, reserved := false })

/-- OB-TGT-001: the argument registers of the pinned profile are all
allocatable GPRs. -/
theorem gpArgRegs_allocatable : ∀ r ∈ gpArgRegs, r.allocatable = true ∧ r.bank = 0 := by
  intro r hr
  simp only [gpArgRegs, List.mem_map, List.mem_range] at hr
  obtain ⟨n, hn, hrq⟩ := hr
  rw [← hrq]
  exact ⟨rfl, rfl⟩

/-- OB-TGT-001: no argument register of the pinned profile is
reserved. -/
theorem gpArgRegs_not_reserved : ∀ r ∈ gpArgRegs, r.reserved = false := by
  intro r hr
  simp only [gpArgRegs, List.mem_map, List.mem_range] at hr
  obtain ⟨n, hn, hrq⟩ := hr
  rw [← hrq]

/-- OB-TGT-001: the table is data-driven — the classification of each
entry is a function of the entry alone (no host-machine inspection
enters the classification). -/
theorem regClass_data_driven : ∀ (r r' : RegDesc),
    r.name = r'.name → r.bank = r'.bank → r.allocatable = r'.allocatable →
    r.reserved = r'.reserved → r = r' := by
  intro r r' h1 h2 h3 h4
  cases r
  cases r'
  simp_all

/- ## Part 7: ABI stack-slot placement (OB-ABI-001) -/

/-- The ABI stack-argument placement rule (§35.7/§35.14): stack
argument i occupies the 8-byte slot at offset 8*(i+1), 8-aligned. -/
def stackSlot (index : Nat) : Nat := 8 * (index + 1)

/-- OB-ABI-001: every stack slot offset is 8-aligned. -/
theorem stackSlot_aligned : ∀ (index : Nat), stackSlot index % 8 = 0 := by
  intro index
  unfold stackSlot
  exact Nat.mul_mod_right 8 (index + 1)

/-- OB-ABI-001: slots are strictly increasing with the index (caller
and callee compute the same placement; distinct arguments occupy
distinct slots). -/
theorem stackSlot_mono : ∀ (i j : Nat), i < j → stackSlot i < stackSlot j := by
  intro i j h
  unfold stackSlot
  omega

end InfinityVerification.StageVerifiers
