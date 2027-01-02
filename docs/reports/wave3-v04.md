# v0.4 Wave 3: all-code standards review report

## Governing documents
INFINITY Design Document v0.5 (esp. §33.5-§33.16, §34.4, §35.14-§35.16,
§36.5, §38, §45 Phase H, §46); IC23-PX Edition 5.2 (§12, §15, §16.4,
§17, §27.1, §32.5); DOC-001; skills/; docs/decisions.md v0.4 sections.

## Scope and method
Ten review agents read every v0.4 component (instruction selection, IRC
allocator, machine finalization, both halves of the x86_64 encoder, the
ELF64 writer and producer contract, the linker driver/runtime shim/shared
contracts, the driver/CLI/Makefile wiring, the unit suite, the native e2e
harness and docs) against the governing documents and reported findings in
the violation-triage format. The lead verified every finding, applied all
fixes as the single writer (no review agent edited a file), and re-ran the
gates. Owner-reserved algorithms were NOT replaced: every allocator and
selector change is a defect fix inside the recorded owner decision
(bidirectional selection; iterated register coalescing), each recorded in
docs/decisions.md "Wave 3".

## Confirmed defects and fixes (20)
The full record with file-level evidence is docs/decisions.md "Wave 3".
Highlights: i32 shifts executed at the 64-bit register view (ShrS filled
from bit 63; count masks mod 64); the f32 native chain was silently wrong
(bare movss boundaries; FpExt/FpTrunc mis-converted); unsigned IntToFp
converted as signed; the allocator gave the call's own result
caller-clobber edges (every live FP call result forced to spill); the
tied-conflict diagnostic did not stop the allocation; the shift
descriptors declared no implicit rcx (a live value colored into rcx was
destroyed by the count staging — a wave-3 golden segfaulted on it); the
entry parameter moves and call-site argument placement are parallel copies
emitted sequentially (a seven-argument call lost its fifth argument to a
permutation cycle — now lowered topologically with a stack-window cycle
break, plus indirect-call target staging); --interpret with the two early
dump flags silently produced no execution; Sext/Zext byte sources missed
the mandatory REX; frameRefOf signed-overflow UB; the .bss recomputation
gained a bssSize cross-check; the linker driver gained leading-dash path
rejection and the identity-probe drain; the semantic layer now rejects
aggregate declarations that overflow the u32 span model (the layout
service saturates instead of detecting — a global array was silently
under-allocated).

## Deferred items
Closed this wave: the fp-const/string rodata regression test (golden 412
plus a strengthened unit test); the isel pattern-table alignment (verified
faithful; the record corrected to 28 entries); the frame/object offset
int32 pre-checks. Converted: earlyClobber/lateUse/subregOf now fail
closed at the allocator boundary. Unchanged: the O(V*E)-class allocator
scans (Directive 001) and the three recorded native/interpreter
deviations. New owner-visible records: the unsigned u64->f64 fail-closed
gap; the 8/16-bit native width boundary; the STB_GLOBAL symbol-subset
record; the E4002 borrow and the dedicated toolchain-failure code (OPEN);
the object-writer environment-failure exit class (3 vs 1). The complete
list is in docs/decisions.md "Wave 3".

## Evidence after fixes (this exact revision)
| Check | Result |
|---|---|
| Strict build (make, -Werror) | clean |
| Header standalone check (make verify-headers) | 27/27 |
| Unit tests (./bin/unit_tests) | 1518 checks, 0 failures, 96 tests |
| Golden suite (tests/run_tests.py) | 113 passed, 0 failed |
| Lexer fuzz (tests/fuzz_lexer.py) | 400 rounds, 0 failures (seed 20261222) |
| Native end-to-end (make native) | 47 passed, 0 failed, 67 skipped with recorded reasons |
| New differential goldens | f64 arithmetic + f64 call result, the f32 boundary, string/fpconst rodata interplay, i32 shifts, dynamic-count shifts, unsigned u32->f64, the seven-argument call, i32/u32 division, interpret+dump-tokens — all native == interpreter == recorded expectation |

## Formal status
No verification obligation is PROVED; Lean 4 and HOL4 work remains
outstanding. The native path is the AOT execution vehicle; the interpreter
remains the conformance vehicle. Not release certified.

## Reviewer / owner approval still required
Ratification of the recorded v0.4 wave 3 implementation choices
(docs/decisions.md "Wave 3") and owner decisions on the new OPEN items
(the dedicated linker-failure diagnostic code; the object-writer
environment-failure exit class).
