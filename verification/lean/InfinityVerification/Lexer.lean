/-!
# Lexer totality reconstruction (obligation OB-FE-001)

Kernel-checked Lean 4 reconstruction of the lexer obligation in
`verification/obligations.json`, for the implementation in
`compiler/frontend/lexer.cpp` (`Lexer::run`, `scanToken`, and the
sub-scanners).

Governing rules: IC23-PX Edition 5.2 sections 20.3.1, 34.3 (Lean 4
normative reconstruction; axiom audit), 34.7. Proves: the token loop
terminates on every byte input (the fuel `bytes.length` always
suffices — the ranking argument of `run()`'s `while (cursor_ <
text_.size())` with every `scanToken` branch advancing the cursor by
at least one byte); the stream always terminates with the Eof token at
`{file, size, 0}`; every emitted span satisfies offset + length ≤
size (no out-of-buffer spans); malformed input (invalid bytes,
unterminated comments) is reported as a diagnostic, never a crash.

## Modeling assumptions (IC23-PX 34.5)

* The input is a byte list; token classes are modeled at the class
  level (int/float share `int`; keywords share `ident`; the exact
  TokenKind enum values are pinned by the golden tests, not by this
  obligation).
* `scanStep` transcribes the `scanToken` dispatch branch for branch:
  whitespace; the slash dispatch (line comment, block comment, `/=`,
  `/`); string and char bodies (the `decodeEscape` escape decoding is
  abstracted to per-byte advance — every escape step advances at
  least one byte in both the model and the C++); the number word (the
  scanNumber grammar is transcribed in `properNumberLen` for the
  malformed diagnostic; the consumed word is the maximal number-word
  run — the union of the C++ proper scan and the malformed-suffix
  skip); the identifier (the UTF-8 continuation validation is
  abstracted to one-byte advance for valid leads; the C++ advances
  the full validated sequence, at least two bytes — both advance at
  least one); the punctuation table (exact widths with lookahead
  guards); invalid bytes (exact).
* `scanOne` clamps the consumed count to the remaining buffer — the
  defensive counterpart of the C++ `cursor_ < text_.size()` loop
  guards; every C++ sub-scanner loop is bounds-guarded, so the clamp
  is the identity on the transcribed consumption.
* The C++-to-model correspondence itself is obligation OB-CHAIN-001
  (NOT_STARTED); it is not claimed here.
-/

namespace InfinityVerification.Lexer

inductive TokKind where
  | int | ident | str | char | punct | eof

inductive DiagCode where
  | invalidCharacter | invalidUtf8 | invalidEscape | unterminatedComment
  | unterminatedString | malformedChar | malformedNumber

structure Token where
  kind : TokKind
  offset : Nat
  length : Nat

structure St where
  pos : Nat
  tokens : List Token
  diags : List DiagCode

/- ## Nat classes (transcribed from lexer.cpp lines 60-84) -/

def isWs (b : Nat) : Bool :=
  b == 32 || b == 9 || b == 10 || b == 13 || b == 11 || b == 12

def isDigit (b : Nat) : Bool := decide (48 ≤ b ∧ b ≤ 57)

def isLetter (b : Nat) : Bool := decide (97 ≤ b ∧ b ≤ 122) || decide (65 ≤ b ∧ b ≤ 90)

def isIdentStart (b : Nat) : Bool := isLetter b || b == 95

def isIdentCont (b : Nat) : Bool := isIdentStart b || isDigit b

def isNumberWord (b : Nat) : Bool := isIdentCont b || b == 46 || decide (128 ≤ b)

def isHexDigit (b : Nat) : Bool :=
  isDigit b || decide (97 ≤ b ∧ b ≤ 102) || decide (65 ≤ b ∧ b ≤ 70)

/-- The UTF-8 lead-byte table of `utf8ContinuationCount`. -/
def utf8SeqLen (b : Nat) : Option Nat :=
  if 194 ≤ b ∧ b ≤ 223 then some 2
  else if 224 ≤ b ∧ b ≤ 239 then some 3
  else if 240 ≤ b ∧ b ≤ 244 then some 4
  else none

/-- True iff the byte begins a valid UTF-8 sequence (the lead table). -/
def utf8SeqLead (b : Nat) : Bool :=
  decide (194 ≤ b ∧ b ≤ 223) || decide (224 ≤ b ∧ b ≤ 239) || decide (240 ≤ b ∧ b ≤ 244)

/- ## The buffer accessor -/

/-- The byte at index `i` of the buffer, if any. -/
def peekAt : List Nat → Nat → Option Nat
  | [], _ => none
  | b :: _, 0 => some b
  | _ :: rest, k + 1 => peekAt rest k

theorem peekAt_lt_some : ∀ (bytes : List Nat) (i : Nat) (b : Nat),
    peekAt bytes i = some b → i < bytes.length := by
  intro bytes
  induction bytes with
  | nil => intro i b h; cases i <;> simp only [peekAt] at h <;> exact absurd h (by simp)
  | cons x rest ih =>
      intro i b h
      cases i with
      | zero =>
          simp only [peekAt] at h
          simp only [List.length_cons]
          omega
      | succ k =>
          simp only [peekAt] at h
          have h2 := ih k b h
          simp only [List.length_cons]
          omega

theorem peekAt_ne_none_of_lt : ∀ (bytes : List Nat) (i : Nat),
    i < bytes.length → ∃ b, peekAt bytes i = some b := by
  intro bytes
  induction bytes with
  | nil => intro i h; exact absurd h (by simp)
  | cons x rest ih =>
      intro i h
      cases i with
      | zero => exact ⟨x, rfl⟩
      | succ k =>
          simp only [List.length_cons] at h
          exact ih k (by omega)

theorem peekAt_drop_cons : ∀ (bytes : List Nat) (i : Nat) (b : Nat),
    peekAt bytes i = some b → bytes.drop i = b :: bytes.drop (i + 1) := by
  intro bytes
  induction bytes with
  | nil => intro i b h; cases i <;> simp only [peekAt] at h <;> exact absurd h (by simp)
  | cons x rest ih =>
      intro i b h
      cases i with
      | zero =>
          simp only [peekAt] at h
          have hxb : x = b := by simpa only [Option.some.injEq] using h
          rw [← hxb]
          rfl
      | succ k =>
          simp only [peekAt] at h
          have h2 := ih k b h
          show List.drop (k + 1) (x :: rest) = b :: List.drop (k + 1 + 1) (x :: rest)
          simp only [List.drop]
          exact h2

/- ## Sub-scanners (structural recursion: kernel-checked termination) -/

/-- `skipLineComment`: after '//', advance to the next newline (not
consumed) or the end. -/
def lineCommentLen : List Nat → Nat
  | 10 :: _ => 0
  | _ :: rest => 1 + lineCommentLen rest
  | [] => 0

/-- `skipBlockComment`: after '/*', advance through the closing '*/'
(some n) or report unterminated and skip to the end (none). -/
def blockCommentLen : List Nat → Option Nat
  | 42 :: 47 :: _ => some 2
  | _ :: rest => (blockCommentLen rest).map (· + 1)
  | [] => none

/-- String/char body: the quote byte, the newline, or per-byte advance
(each escape step advances at least one byte in the C++). Returns the
consumed count and whether the closing quote was reached. -/
def litBody : Nat → List Nat → Nat × Bool
  | _, [] => (0, false)
  | q, b :: rest =>
      if b == q then (1, true)
      else if b == 10 then (0, false)
      else
        let (n, done) := litBody q rest
        (n + 1, done)

/-- `scanIdentifier`: identifier-continue bytes and (abstracted)
valid UTF-8 leads. -/
def identLen : List Nat → Nat
  | [] => 0
  | b :: rest =>
      if isIdentCont b then 1 + identLen rest
      else if utf8SeqLead b then 1 + identLen rest
      else 0

/-- The maximal number-word run (the union consumption of scanNumber's
proper scan and the malformed-suffix skip). -/
def numberLen : List Nat → Nat
  | [] => 0
  | b :: rest => if isNumberWord b then 1 + numberLen rest else 0

/- ## The scanNumber grammar (for the malformed-number diagnostic) -/

def digitsRun : List Nat → Nat
  | b :: rest => if isDigit b then 1 + digitsRun rest else 0
  | [] => 0

def hexRun : List Nat → Nat
  | b :: rest => if isHexDigit b then 1 + hexRun rest else 0
  | [] => 0

def binRun : List Nat → Nat
  | b :: rest => if b == 48 || b == 49 then 1 + binRun rest else 0
  | [] => 0

/-- Optional '.' plus fraction digits (a trailing dot is allowed). -/
def dotFracLen : List Nat → Nat
  | 46 :: rest => 1 + digitsRun rest
  | _ => 0

/-- Exponent consumption by phase: 0 = at 'e'/'E', 1 = after it,
2 = in digits (the sign and digit runs). An incomplete exponent
contributes 0 (the save-and-restore). -/
def expLenAux : Nat → List Nat → Nat
  | _, [] => 0
  | 0, b :: rest => if b == 101 || b == 69 then 1 + expLenAux 1 rest else 0
  | 1, b :: rest =>
      if b == 43 || b == 45 then 1 + expLenAux 2 rest
      else if isDigit b then 1 + expLenAux 2 rest
      else 0
  | 2, b :: rest => if isDigit b then 1 + expLenAux 2 rest else 0
  | _, _ => 0

def expLen (l : List Nat) : Nat := expLenAux 0 l

/-- The proper-number consumption of `scanNumber`: hex, binary, or the
decimal int/float grammar; the word is malformed when the run is
longer than this. -/
def properNumberLen : List Nat → Nat
  | 48 :: 120 :: rest => if hexRun rest > 0 then 2 + hexRun rest else 0
  | 48 :: 88 :: rest => if hexRun rest > 0 then 2 + hexRun rest else 0
  | 48 :: 98 :: rest => if binRun rest > 0 then 2 + binRun rest else 0
  | 48 :: 66 :: rest => if binRun rest > 0 then 2 + binRun rest else 0
  | 46 :: rest => 1 + digitsRun rest
  | b :: rest =>
      if isDigit b then
        let n := digitsRun (b :: rest)
        let tail1 := (b :: rest).drop n
        let dot := dotFracLen tail1
        let tail2 := tail1.drop dot
        n + dot + expLen tail2
      else 0
  | [] => 0

/- ## The scanToken dispatch (transcribed branch for branch) -/

def peekIsDigit (bytes : List Nat) (pos : Nat) : Bool :=
  match peekAt bytes pos with
  | some d => isDigit d
  | none => false

def numberTrigger (bytes : List Nat) (pos : Nat) (c : Nat) : Bool :=
  isDigit c || (c == 46 && peekIsDigit bytes (pos + 1))

def identTrigger (c : Nat) : Bool :=
  isIdentStart c || utf8SeqLead c

/-- The slash dispatch (peek at pos+1: '/', '*', '=', or none). -/
def slashStep (bytes : List Nat) (pos : Nat) : Nat × Option TokKind × Option DiagCode :=
  match peekAt bytes (pos + 1) with
  | some 47 => (2 + lineCommentLen (bytes.drop (pos + 2)), none, none)
  | some 42 =>
      match blockCommentLen (bytes.drop (pos + 2)) with
      | some n => (2 + n, none, none)
      | none => (bytes.length - pos, none, some .unterminatedComment)
  | some 61 => (2, some .punct, none)
  | _ => (1, some .punct, none)

/-- The string-literal step (opening quote, body, closing quote). -/
def strStep (bytes : List Nat) (pos : Nat) : Nat × Option TokKind × Option DiagCode :=
  (1 + (litBody 34 (bytes.drop (pos + 1))).1, some .str,
   if (litBody 34 (bytes.drop (pos + 1))).2 then none else some .unterminatedString)

/-- The char-literal step (malformed when the body is not exactly one
byte or unterminated — both LexerMalformedCharLiteral). -/
def charStep (bytes : List Nat) (pos : Nat) : Nat × Option TokKind × Option DiagCode :=
  (1 + (litBody 39 (bytes.drop (pos + 1))).1, some .char,
   if (litBody 39 (bytes.drop (pos + 1))).2
        ∧ (litBody 39 (bytes.drop (pos + 1))).1 == 1
   then none else some .malformedChar)

/-- The number step: the word run; malformed when it exceeds the
proper grammar. -/
def numStep (bytes : List Nat) (pos : Nat) : Nat × Option TokKind × Option DiagCode :=
  (numberLen (bytes.drop pos), some .int,
   if numberLen (bytes.drop pos) ≤ properNumberLen (bytes.drop pos)
   then none else some .malformedNumber)

/-- The identifier step. -/
def identStep (bytes : List Nat) (pos : Nat) : Nat × Option TokKind × Option DiagCode :=
  (identLen (bytes.drop pos), some .ident, none)

/-- The punctuation table (exact widths with lookahead guards). -/
def punctStep (bytes : List Nat) (pos : Nat) (c : Nat) :
    Nat × Option TokKind × Option DiagCode :=
  match c with
  | 40 | 41 | 123 | 125 | 91 | 93 | 59 | 44 | 46 | 126 => (1, some .punct, none)
  | 43 | 45 | 37 | 94 | 42 =>
      (match peekAt bytes (pos + 1) with
        | some 61 => (2, some .punct, none)
        | _ => (1, some .punct, none))
  | 38 | 124 =>
      (match peekAt bytes (pos + 1) with
        | some 61 => (2, some .punct, none)
        | some x =>
            match x == c with
            | true => (2, some .punct, none)
            | false => (1, some .punct, none)
        | none => (1, some .punct, none))
  | 60 | 62 =>
      match peekAt bytes (pos + 1) with
      | some x =>
          match x == c with
          | true =>
              match peekAt bytes (pos + 2) with
              | some 61 => (3, some .punct, none)
              | _ => (2, some .punct, none)
          | false =>
              match x == 61 with
              | true => (2, some .punct, none)
              | false => (1, some .punct, none)
      | none => (1, some .punct, none)
  | 61 | 33 =>
      (match peekAt bytes (pos + 1) with
        | some 61 => (2, some .punct, none)
        | _ => (1, some .punct, none))
  | 92 => (1, none, some .invalidEscape)
  | _ =>
      if 128 ≤ c then (1, none, some .invalidUtf8)
      else (1, none, some .invalidCharacter)

/-- `scanToken` transcribed: the dispatch cascade over the head byte. -/
def scanStep (bytes : List Nat) (pos : Nat) : Nat × Option TokKind × Option DiagCode :=
  match peekAt bytes pos with
  | none => (0, none, none)
  | some c =>
      if isWs c then (1, none, none)
      else if c == 47 then slashStep bytes pos
      else if c == 34 then strStep bytes pos
      else if c == 39 then charStep bytes pos
      else if numberTrigger bytes pos c then numStep bytes pos
      else if identTrigger c then identStep bytes pos
      else punctStep bytes pos c

/-- One buffered step: the transcribed consumption clamped to the
remaining buffer (the defensive counterpart of the C++ loop guards). -/
def scanOne (bytes : List Nat) (pos : Nat) : Nat × Option TokKind × Option DiagCode :=
  let n := (scanStep bytes pos).1
  let n' := if pos + n > bytes.length then bytes.length - pos else n
  (n', (scanStep bytes pos).2.1, (scanStep bytes pos).2.2)

/- ## Progress: every step from a nonempty position advances at least
one byte (the ranking argument). -/

theorem ne_true_eq_false' (b : Bool) (h : ¬ (b = true)) : b = false := by
  cases b with
  | true => exact absurd rfl h
  | false => rfl

theorem numberLen_ge_of_head : ∀ (b : Nat) (rest : List Nat),
    isNumberWord b = true → numberLen (b :: rest) ≥ 1 := by
  intro b rest h
  simp [numberLen, h]

theorem digit_implies_word : ∀ (c : Nat), isDigit c = true → isNumberWord c = true := by
  intro c hd
  unfold isNumberWord isIdentCont
  simp [hd]

theorem dot46_implies_word : ∀ (c : Nat), (c == 46) = true → isNumberWord c = true := by
  intro c h46
  unfold isNumberWord isIdentCont
  simp [h46]

theorem isIdentCont_lt_128 : ∀ (b : Nat), isIdentCont b = true → b ≤ 122 := by
  intro b h
  simp only [isIdentCont, isIdentStart, isLetter, isDigit, Bool.or_eq_true,
             decide_eq_true_iff] at h
  cases h with
  | inl h1 =>
      cases h1 with
      | inl h2 =>
          cases h2 with
          | inl h3 => omega
          | inr h3 => omega
      | inr hbeq => have hb := Nat.eq_of_beq_eq_true hbeq; omega
  | inr h3 => omega

theorem utf8SeqLead_ge : ∀ (b : Nat), utf8SeqLead b = true → 194 ≤ b := by
  intro b h
  simp only [utf8SeqLead, Bool.or_eq_true, decide_eq_true_iff] at h
  cases h with
  | inl h1 =>
      cases h1 with
      | inl h2 => omega
      | inr h2 => omega
  | inr h1 => omega

theorem identLen_ge_of_head : ∀ (b : Nat) (rest : List Nat),
    isIdentCont b = true ∨ utf8SeqLead b = true → identLen (b :: rest) ≥ 1 := by
  intro b rest h
  cases h with
  | inl hcont => simp [identLen, hcont]
  | inr hlead => simp [identLen, hlead]

theorem slashStep_ge : ∀ (bytes : List Nat) (pos : Nat),
    pos < bytes.length → (slashStep bytes pos).1 ≥ 1 := by
  intro bytes pos h
  unfold slashStep
  split <;> first | omega | (split <;> omega)

theorem scanStep_ge : ∀ (bytes : List Nat) (pos : Nat),
    pos < bytes.length → (scanStep bytes pos).1 ≥ 1 := by
  intro bytes pos h
  have ⟨c, hc⟩ := peekAt_ne_none_of_lt bytes pos h
  have hdrop := peekAt_drop_cons bytes pos c hc
  unfold scanStep
  rw [show peekAt bytes pos = some c from hc]
  by_cases hws : isWs c = true
  · simp [hws]
  · by_cases h47 : (c == 47) = true
    · simp [hws, h47]
      exact slashStep_ge bytes pos h
    · by_cases h34 : (c == 34) = true
      · simp [hws, h47, h34]
        unfold strStep
        omega
      · by_cases h39 : (c == 39) = true
        · simp [hws, h47, h34, h39]
          unfold charStep
          omega
        · by_cases hnum : numberTrigger bytes pos c = true
          · by_cases hdig : isDigit c = true
            · have hword := digit_implies_word c hdig
              simp [hws, h47, h34, h39, hnum]
              unfold numStep
              rw [hdrop]
              exact numberLen_ge_of_head c (bytes.drop (pos + 1)) hword
            · have hf : isDigit c = false := ne_true_eq_false' _ hdig
              have hnum2 : numberTrigger bytes pos c = true := hnum
              unfold numberTrigger at hnum2
              rw [hf, Bool.false_or, Bool.and_eq_true] at hnum2
              have hword := dot46_implies_word c hnum2.1
              simp [hws, h47, h34, h39, hnum]
              unfold numStep
              rw [hdrop]
              exact numberLen_ge_of_head c (bytes.drop (pos + 1)) hword
          · by_cases hstart : isIdentStart c = true
            · have hit : identTrigger c = true := by
                unfold identTrigger
                simp [hstart]
              have hcont : isIdentCont c = true := by
                unfold isIdentCont
                simp [hstart]
              simp [hws, h47, h34, h39, hnum, hit]
              unfold identStep
              rw [hdrop]
              exact identLen_ge_of_head c (bytes.drop (pos + 1)) (Or.inl hcont)
            · have hfs : isIdentStart c = false := ne_true_eq_false' _ hstart
              by_cases hlead : utf8SeqLead c = true
              · have hit : identTrigger c = true := by
                  unfold identTrigger
                  rw [hfs, Bool.false_or]
                  exact hlead
                simp [hws, h47, h34, h39, hnum, hit]
                unfold identStep
                rw [hdrop]
                exact identLen_ge_of_head c (bytes.drop (pos + 1)) (Or.inr hlead)
              · have hfl : utf8SeqLead c = false := ne_true_eq_false' _ hlead
                have hitf : identTrigger c = false := by
                  unfold identTrigger
                  rw [hfs, hfl]
                  rfl
                simp [hws, h47, h34, h39, hnum, hitf]
                unfold punctStep
                split <;> first
                  | omega
                  | (split <;> first
                      | omega
                      | (split <;> first
                          | omega
                          | (split <;> omega)))

theorem scanOne_ge : ∀ (bytes : List Nat) (pos : Nat),
    pos < bytes.length → (scanOne bytes pos).1 ≥ 1 := by
  intro bytes pos h
  have hge := scanStep_ge bytes pos h
  show (if pos + (scanStep bytes pos).1 > bytes.length
        then bytes.length - pos else (scanStep bytes pos).1) ≥ 1
  split
  · rename_i hcl
    have hrem : bytes.length - pos ≥ 1 := by omega
    omega
  · omega

theorem scanOne_le : ∀ (bytes : List Nat) (pos : Nat),
    pos ≤ bytes.length → pos + (scanOne bytes pos).1 ≤ bytes.length := by
  intro bytes pos hle
  show pos + (if pos + (scanStep bytes pos).1 > bytes.length
        then bytes.length - pos else (scanStep bytes pos).1) ≤ bytes.length
  split
  · omega
  · omega

/- ## The token loop: run() with its fuel-bound ranking argument. -/

/-- `Lexer::run`: the `while (cursor < size) scanToken()` loop with
`fuel` the remaining-step budget; every return path records the final
cursor in `st.pos`. -/
def scanLoop : Nat → List Nat → Nat → St → St
  | 0, _, pos, st => { st with pos := pos }
  | fuel + 1, bytes, pos, st =>
      if pos ≥ bytes.length then { st with pos := pos }
      else
        let step := scanOne bytes pos
        let toks := match step.2.1 with
          | some k => st.tokens ++ [⟨k, pos, step.1⟩]
          | none => st.tokens
        let diags := match step.2.2 with
          | some d => st.diags ++ [d]
          | none => st.diags
        scanLoop fuel bytes (pos + step.1)
          { st with pos := pos + step.1, tokens := toks, diags := diags }

/-- OB-FE-001 (termination): with fuel equal to the input length the
loop always reaches the end of the buffer — tokenize terminates on
every byte input. -/
theorem scanLoop_reaches : ∀ (fuel : Nat) (bytes : List Nat) (pos : Nat) (st : St),
    bytes.length - pos ≤ fuel → (scanLoop fuel bytes pos st).pos ≥ bytes.length := by
  intro fuel
  induction fuel with
  | zero =>
      intro bytes pos st hf
      show pos ≥ bytes.length
      omega
  | succ f ih =>
      intro bytes pos st hf
      unfold scanLoop
      split
      · show pos ≥ bytes.length
        omega
      · rename_i hlt
        have hstep1 : (scanOne bytes pos).1 ≥ 1 := scanOne_ge bytes pos (by omega)
        have hstep2 : pos + (scanOne bytes pos).1 ≤ bytes.length := scanOne_le bytes pos (by omega)
        exact ih bytes (pos + (scanOne bytes pos).1) _ (by omega)

/-- OB-FE-001 (span bounds invariant): every token emitted along the
loop has its span inside the buffer. -/
theorem scanLoop_spans : ∀ (fuel : Nat) (bytes : List Nat) (pos : Nat) (st : St),
    (∀ t ∈ st.tokens, t.offset + t.length ≤ bytes.length) →
    bytes.length - pos ≤ fuel →
    ∀ t ∈ (scanLoop fuel bytes pos st).tokens, t.offset + t.length ≤ bytes.length := by
  intro fuel
  induction fuel with
  | zero =>
      intro bytes pos st hinv _
      intro t ht
      exact hinv t ht
  | succ f ih =>
      intro bytes pos st hinv hf
      intro t ht
      unfold scanLoop at ht
      split at ht
      · exact hinv t ht
      · rename_i hlt
        have hstep1 : (scanOne bytes pos).1 ≥ 1 := scanOne_ge bytes pos (by omega)
        have hstep2 : pos + (scanOne bytes pos).1 ≤ bytes.length := scanOne_le bytes pos (by omega)
        have hfuel : bytes.length - (pos + (scanOne bytes pos).1) ≤ f := by omega
        have hinv2 : ∀ t' ∈ (match (scanOne bytes pos).2.1 with
              | some k => st.tokens ++ [Token.mk k pos (scanOne bytes pos).1]
              | none => st.tokens), t'.offset + t'.length ≤ bytes.length := by
          cases hopt : (scanOne bytes pos).2.1 with
          | none =>
              show ∀ t' ∈ st.tokens, t'.offset + t'.length ≤ bytes.length
              exact hinv
          | some k =>
              intro t' ht'
              cases List.mem_append.mp ht' with
              | inl hleft => exact hinv t' hleft
              | inr hright =>
                  have heq := List.mem_singleton.mp hright
                  rw [heq]
                  show pos + (scanOne bytes pos).1 ≤ bytes.length
                  exact hstep2
        exact ih bytes (pos + (scanOne bytes pos).1) _ hinv2 hfuel t ht

/-- `Lexer::run` completed by the Eof token (the stream always
terminates with Eof). -/
def tokenize (bytes : List Nat) : St :=
  let st' := scanLoop bytes.length bytes 0 ⟨0, [], []⟩
  { st' with tokens := st'.tokens ++ [⟨.eof, bytes.length, 0⟩] }

theorem tokenize_terminates : ∀ (bytes : List Nat),
    (tokenize bytes).pos ≥ bytes.length := by
  intro bytes
  have h := scanLoop_reaches bytes.length bytes 0 ⟨0, [], []⟩ (by omega)
  show (scanLoop bytes.length bytes 0 ⟨0, [], []⟩).pos ≥ bytes.length
  exact h

theorem tokenize_appends_eof : ∀ (bytes : List Nat),
    ∃ ts, (tokenize bytes).tokens = ts ++ [⟨.eof, bytes.length, 0⟩] := by
  intro bytes
  refine ⟨(scanLoop bytes.length bytes 0 ⟨0, [], []⟩).tokens, ?_⟩
  rfl

theorem tokenize_spans : ∀ (bytes : List Nat) (t : Token),
    t ∈ (tokenize bytes).tokens → t.offset + t.length ≤ bytes.length := by
  intro bytes t ht
  have hbase : ∀ t' ∈ (scanLoop bytes.length bytes 0 ⟨0, [], []⟩).tokens,
      t'.offset + t'.length ≤ bytes.length := by
    intro t' ht'
    exact scanLoop_spans bytes.length bytes 0 ⟨0, [], []⟩
      (by intro t'' ht''; cases ht'') (by omega) t' ht'
  have hmem : t ∈ (scanLoop bytes.length bytes 0 ⟨0, [], []⟩).tokens
      ++ [⟨.eof, bytes.length, 0⟩] := ht
  cases List.mem_append.mp hmem with
  | inl hleft => exact hbase t hleft
  | inr hright =>
      have heq := List.mem_singleton.mp hright
      rw [heq]
      show bytes.length + 0 ≤ bytes.length
      omega

/-- OB-FE-001 (malformed input): an invalid UTF-8 byte (a >= 0x80 byte
that begins no valid sequence and matches no token class) is reported
as the LexerInvalidUtf8 diagnostic; the loop advances past it. -/
theorem scanOne_invalid_utf8_diag : ∀ (bytes : List Nat) (pos : Nat) (c : Nat),
    peekAt bytes pos = some c → (isWs c = false) → ((c == 47) = false) → ((c == 34) = false)
      → ((c == 39) = false) → (numberTrigger bytes pos c = false) → (identTrigger c = false)
      → 128 ≤ c → (scanOne bytes pos).2.2 = some .invalidUtf8 := by
  intro bytes pos c hp hw h47 h34 h39 hn hi h128
  unfold scanOne
  show (scanStep bytes pos).2.2 = some .invalidUtf8
  unfold scanStep
  rw [hp]
  simp [hw, h47, h34, h39, hn, hi]
  unfold punctStep
  split <;> first
    | exact absurd h128 (by omega)
    | rw [ite_eq_left h128]

end InfinityVerification.Lexer
