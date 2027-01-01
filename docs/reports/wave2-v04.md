# v0.4 Wave 2: all-code standards review report

## Governing documents
INFINITY Design Document v0.5 (esp. §27, §33-§38, §43-§47); IC23-PX
Edition 5.2; DOC-001; skills/; docs/decisions.md v0.4 sections.

## Scope and method
Ten review agents read every v0.4 component (IRC allocator, bidirectional
selector, machine finalization, x86_64 encoder, ELF64 writer, linker
driver and runtime shim, driver/CLI/Makefile wiring, unit tests, native
e2e suite, shared contracts) against the governing documents. The lead
verified each finding, applied the fixes, and re-ran the gates. No file
was edited by a review agent; the lead is the single writer (single-writer
discipline preserved the green tree throughout).

## Confirmed defects and fixes
1. IRC FPR color set queried at 64 bits against 128-bit XMM roots: empty
   color set, K=0, unbounded spill rounds; any f64 program hung with no
   diagnostic. Fixed (128-bit root width query).
2. Call arguments received caller-clobber interference edges: a legal
   six-GP-argument call was uncolorable. Fixed (only live-through values
   and non-call implicit-register operands take the edges).
3. The recorded spill metric was not implemented; the stall rule pushed
   every remaining node. Fixed (one metric-lowest node per stall round).
4. Tied-operand moves were wiped by the per-round collection. Fixed
   (collected with the moves; conflicting fixed registers fail closed).
5. Duplicate callee-save records. Fixed (deduplication by register).
6. Module globals double-counted string constants into BSS and clobbered
   rodata symbol offsets. Fixed (skipped in both passes).
7. Div/Shift/IntToFp used the 64-bit register-view width for i32 values
   (i32 -5/2 returned 253 as unsigned 64-bit division). Fixed (semantic
   widths from finalization; verified against the interpreter).
8. The FP two-address hazard was unhandled (FSub with result == RHS
   computed lhs*lhs). Fixed (role swap for commutative ops; an eight-byte
   stack-scratch window for FSub/FDiv).
9. The dynamic-count shift could destroy its count register. Fixed
   (push/pop rcx ordering; the degenerate rcx-destination shape fails
   closed with a diagnostic).
10. isel offset accumulation risked signed-overflow UB. Fixed (checked,
    pattern abandoned on overflow risk).
11. run_native.py misclassified programmatic interpreter exits 2/3/4 as
    usage/ICE/trap outcomes. Fixed (an error diagnostic on stderr is
    additionally required).

## Not fixed and recorded (see docs/decisions.md wave records)
Frame/object offset int32 casts without pre-checks at their source;
earlyClobber/lateUse/subregOf allocator inputs unconsumed (latent);
the fp-const/string rodata offset interplay (producer-shaped regression
test pending); O(V*E) allocator scans (measured optimization deferred);
isel immediate-slot predicate and shift-decomposition cost entries;
native-vs-interpreter observable deviations (SIGFPE, #DE, cvttsd2si
saturation).

## Evidence after fixes
| Check | Result |
|---|---|
| Strict build (make) | clean (-Werror) |
| Header standalone check | 27/27 |
| Unit tests | 1376 checks, 0 failures, 67 tests |
| Golden suite | 104 passed, 0 failed |
| Lexer fuzz | 400 rounds, 0 failures (seed 20261222) |
| Native end-to-end | 39 passed, 0 failed, 66 skipped with recorded reasons |
| f64 spot checks | native == interpreter (arithmetic, compares, FSub/FDiv hazard path, i32 signed division, shift masking) |

## Formal status
No obligation is PROVED; Lean 4 and HOL4 work remains outstanding. The
native path is the AOT execution vehicle; the interpreter remains the
conformance vehicle. Not release certified.
