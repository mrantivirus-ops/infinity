// x86_64-sysv-elf integrated machine-code encoder, implementation.
// Contract basis: INFINITY Design Document v0.5 §27.4, §33.5/§33.8, §33.12
// (documented pseudo expansion at final encoding), §34.4 (physical register
// model), §35.14 (x86_64-sysv-elf profile facts), §38.4 (relocation kinds),
// §38.5 (static non-PIE code model), §27.3.6 (provenance to diagnostics).
// Recorded owner decisions: docs/decisions.md "v0.4 milestone" (integrated
// encoder, no external assembler; 32-bit relative branches only; PLT-form
// external calls; zero-initialized BSS globals; caller frame pointer
// omitted with rsp-relative addressing after a fixed frame size).
//
// ============================================================================
// ENCODING DECISIONS AND CONVENTIONS (recorded; determinism: identical
// input produces byte-identical output — every table below is ordered and
// no hashed container participates in emission)
// ============================================================================
//
// Registers (compiler/target/target_model.hpp):
//   GPR views are the 64-bit roots and the 32-bit views; an operand's view
//   width (widthBits 32/64) selects REX.W. The Intel hardware 4-bit register
//   number used in ModRM/SIB/REX is derived from the register NAME
//   (intelRegNumber below; see the recorded target-model discrepancy there:
//   PhysReg.encoding is the table row index, not the hardware number). Byte
//   and word views are not RegisterIds — the encoder derives an 8-bit view
//   from the hardware number: 0..3 are al/cl/dl/bl (no REX), 4..7 are
//   spl/bpl/sil/dil (a REX prefix is REQUIRED there, otherwise the field
//   decodes as the unrelated ah/ch/dh/bh high bytes), 8..15 are r8b..r15b
//   (REX.B). XMM numbers 0..15 equal the table's FPR encodings.
//
// ModRM/SIB:
//   mod from displacement presence: disp==0 -> mod=00 (no disp) EXCEPT the
//   two quirks — a base whose low bits are 100 (rsp/r12) always takes a SIB
//   (mod=00+SIB(base=100) IS the [rsp]/[r12] form, one byte shorter, but
//   the encoder uniformly takes mod=01+disp8(0x00) so the mod selection
//   needs no SIB-shape special case — one byte longer for [rsp+0]/[r12+0],
//   correct and deterministic), and a base whose low bits are 101 (rbp/r13)
//   cannot use mod=00 (RIP-relative /
//   no-base forms); both therefore take mod=01 disp8 (0x00 for disp 0).
//   -128<=disp<=127 -> disp8 (mod=01) else disp32 (mod=10). Index encodings
//   4 (rsp/r12) are illegal as an index (SIB index=100 means "no index").
//
// Per-LOp conventions beyond object_model.hpp:
//   * Two-address destructive expansion: binary ops (Add/Sub/Mul/And/Or/Xor,
//     shifts, Neg/Not, FAdd/FSub/FMul/FDiv) emit `mov dst, lhs` first when
//     dst and lhs are not the same register unit, then the destructive x86
//     op. Convention for the r/m<-r opcodes (01/29/21/09/31 /r, F7, 01-form
//     C1/D3, F2 0F 5x): reg field = SOURCE (rhs), rm field = DESTINATION.
//     FAdd-family uses reg = dst, rm = rhs (the SSE convention).
//   * MovImm into a GPR: imm32 sign-extended C7 /0 when the value fits a
//     signed int32; movabs (REX.W B8+rd imm64) otherwise. Into a 32-bit
//     view the low 32 bits are emitted (the interpreter truncates literals
//     to the value width; MIR already truncated in-range literals).
//   * FpImm: an 8-byte IEEE-754 double is appended to ObjModule::rodata,
//     deduplicated by bit pattern in first-appearance order (function order,
//     then instruction order — deterministic), backed by one created Object
//     symbol `.fpconst<N>` (defined, Rodata, size 8, align 8, appended after
//     the FinalModule symbol table so shared symbol indices stay valid).
//     Materialization is `movsd xmm, [rip+disp32]` with a PCRel32
//     relocation (addend -4: disp field at place P, RIP after the 8-byte
//     instruction at P+4, so the linker value S + A - P lands on S - next).
//   * Branches: rel32 forms are emitted first; after emission a relaxation
//     pass (wave 4, owner-delegated max-performance decision recorded in
//     docs/decisions.md "Wave 4") shrinks every in-range branch to its
//     2-byte rel8 form (jmp rel8 EB / jcc rel8 7x) through a fixpoint over
//     the shrunk layout — the classic assembler relaxation — and patches the
//     remaining rel32 displacements in the relocated layout. Semantics are
//     identical (same targets); code density improves (I-cache footprint).
//     Labels: per-function block ordinals; the block model is
//     terminator-delimited — block 0 starts at instruction 0 and every
//     Br/BrCond/Ret/Unreachable ends a block, so the next instruction starts
//     the next ordinal. The derived count must equal FFunction::blockCount
//     (fail closed otherwise).
//   * BrCond: the condition value is byte-materialized 0/1 by the Cmp
//     convention (setcc + movzx), so the encoder emits the generic
//     `test r8, r8` (84 /r on the 8-bit view) + `jne rel32` (branch when
//     true). FInstr::cmpKind is not consulted: at FinalModule granularity
//     the encoder cannot know whether a condition register is a bare Cmp
//     result, and the 0/1 convention makes the generic form exact.
//   * Cmp (mir::CmpKind Eq/Ne/Lt/Le/Gt/Ge, exactly the enum): GPR operands
//     emit `cmp lhs, rhs` (39 /r, reg=rhs, rm=lhs, REX.W by view width) and
//     the SIGNED setcc materialization (sete/setne/setl/setle/setg/setge)
//     into the 8-bit view of the result root, then `movzx r32, r8`
//     (0F B6) into the result's 32-bit view (zero-fills the root). FPR
//     operands emit `comisd lhs, rhs` (66 0F 2F /r); Gt/Ge use seta/setae
//     (flag-exact even unordered); Eq/Ne/Lt/Le need C++ semantics on NaN
//     (unordered: ==/<(=) false, != true), so they take a recorded
//     NaN-guarded sequence: jp Lnan / setcc / jmp Ldone / Lnan: 0 or 1 /
//     Ldone: movzx — matching the interpreter bit-exactly on NaN.
//   * DivS: mov rax,dividend; cqo (64) / cdq (32); idiv rhs; mov dst,rax
//     (trailing mov omitted when dst is rax, leading mov omitted when the
//     dividend is rax). DivU: xor rdx,rdx instead of the sign extension.
//   * Call: direct `call rel32` (E8) with a PltRel32 relocation
//     (R_X86_64_PLT32, addend -4) against the callee symbol — valid for both
//     defined and external callees under the recorded static non-PIE model
//     (a defined target resolves as the direct call; an external target
//     goes through the PLT slot). Indirect `call r64` (FF /2).
//     stackArgBytes is already reserved by finalization's fixed frame —
//     the encoder emits no rsp adjustment at the call.
//   * FnAddr/GlobalAddr: `movabs r64, 0` + Abs64 relocation (addend 0) at
//     the imm64 field (absolute symbol addressing per the code model).
//   * Load/Store widths come from FMemRef::accessSize: 1 -> movzx load;
//     2 -> movzx word; 4 -> mov r32 (zero-extends); 8 -> mov r64 (REX.W);
//     FPR: 8 -> movsd, 4 -> the f32 boundary pair movss + cvtss2sd on
//     loads (and the convert-write-restore sequence on stores; see the
//     float convention below).
//   * Sext is movsxd (63 /r, 64<-32). Zext (64<-32) is a plain 32-bit mov
//     (x86 zero-extension). Trunc (32<-64) is a plain 32-bit mov (the
//     implicit zero-extension is the IR's Trunc semantics). Widths other
//     than these pairs fail closed — the reference register model has no
//     8/16-bit RegisterIds (narrow loads zero-extend at the memory boundary
//     and narrow stores write the low bytes; signed widening is finalization's
//     explicit Sext op, mirroring the interpreter's sign-extend-at-use).
//   * Float register convention (v0.4 wave 3): FP register values are f64
//     (the FPR64 bank; mirroring the interpreter, which represents every
//     float as a double and rounds once at f32 stores). The f32 boundary is
//     fully converted: a 4-byte load emits movss + cvtss2sd (widen exactly,
//     like the interpreter's load); a 4-byte store rounds once via
//     cvtsd2ss performed in place through the 8-byte stack window and
//     restores the value's f64 bits; FpExt is the identity (movaps — the
//     source register already holds the exact double of its f32 value) and
//     FpTrunc is cvtsd2ss + cvtss2sd (round once, re-widen). IntToFp is
//     cvtsi2sd at the source view width for signed operands, an exact
//     u32 fixup sequence for unsigned u32, the exact hi/lo split for
//     unsigned u64 (wave 4), and — for the f32 target (FInstr::dstF32,
//     wave 5) — cvtsi2ss at the source width with single rounding (the
//     top-bit-set u64 case computes the correctly rounded f32 bits on the
//     2^40 integer grid); FpToInt is cvttsd2si at the result ROOT width
//     (see semantics notes).
//
// INTERPRETER SEMANTICS CROSS-CHECKED (compiler/driver/interpreter.cpp;
// the native encoding must reproduce the interpreter's observable
// semantics for the compiled subset — findings recorded):
//   * Shift counts: the interpreter masks the count to the operand width
//     (count & (width*8 - 1); interpreter.cpp Shl/Shr). The shift executes
//     at the SEMANTIC source width (srcWidthBits: an i32 shift takes the
//     32-bit operand form whose runtime mask is mod-32); the encoder
//     additionally pre-masks the imm8 to (shiftW-1) so oversized/negative
//     counts agree.
//   * Wrap arithmetic: Add/Sub/Mul wrap at the operand width (interpreter
//     truncateBits per width) — native register-width ops wrap identically.
//   * Signed division: idiv reproduces C truncation toward zero and the
//     interpreter's per-width sign extension. RECORDED DIVERGENCES (edge
//     operands only): i64-min / -1 wraps in the interpreter (recorded §32.7
//     choice) but raises #DE natively; division by zero traps in both
//     vehicles with different observable reports (interpreter E6001
//     diagnostic vs SIGFPE).
//   * IntToFp: the interpreter converts the SIGN-EXTENDED integer to
//     double (signed semantics) — cvtsi2sd at the source view width matches
//     exactly. UNSIGNED u32 converts exactly via the cvtsi2sd-e32 +
//     jns/addsd-2^32 fixup (FInstr::srcUnsigned, wave 3). UNSIGNED u64
//     converts exactly via the recorded hi/lo split (wave 4: two exact
//     half conversions + one addsd — the single rounding). The f32 TARGET
//     (FInstr::dstF32, wave 5): the interpreter converts int -> f32 with
//     ONE DIRECT rounding (interpreter.cpp convertValue) — routing through
//     the f64 payload and narrowing at the store rounds twice for |x| >
//     2^53 (closed counterexamples i64 0x00400000BFFFFFFE / u64
//     0x8000017FFFFFFC00) — so the encoder converts at f32 precision
//     directly (cvtsi2ss at the source width; u32 through a zero-extension;
//     top-bit-set u64 through the exact 2^40-grid bit computation).
//   * FpToInt: the interpreter's documented rule (NaN converts to 0,
//     otherwise clamp into the signed 64-bit range, truncate toward zero,
//     per-width truncate). The encoder reproduces NaN->0 exactly (comisd
//     src,src + jp -> zero), truncation exactly (cvttsd2si at the result
//     root width: the full 64-bit truncation then the implicit width
//     truncation equals the interpreter's truncateBits), and the d >= 2^63
//     clamp exactly (comisd + jae + movabs INT64_MAX, wave 4).
//   * Float comparisons: interpreter semantics are the C operators on
//     doubles (NaN unordered: relationals and == false, != true) — encoded
//     exactly per the Cmp convention above.
//   * f32 arithmetic: the interpreter computes in double and rounds once
//     (single rounding); the native convention (f64 registers + converted
//     movss boundaries + FpExt identity/FpTrunc round-once) preserves single
//     rounding exactly (wave 3: the boundaries now convert).
//
// Complexity: emission is O(instructions) with O(1) per-instruction byte
// work except the rodata constant pool (linear dedup scan, O(K^2) over K
// distinct constants — K is small and deterministic).
#include "compiler/codegen/encoding/x86_64_encoder.hpp"

#include <bit>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace infinity::codegen {
// Stage-namespace alias (driver.cpp convention) for the comparison kinds
// carried by FInstr.
namespace mir = ir::mir;
namespace {

// ---- diagnostics and failure (fail closed, never throw) -----------------

struct EncoderCtx {
    const target::TargetMachine& machine;
    diag::DiagnosticEngine& diags;
    bool failed{false};

    void fail(source::SourceSpan span, const std::string& what) {
        failed = true;
        diags.report(diag::Severity::Error, diag::DiagCode::IrLoweringError, span,
                     "x86_64 encoder: " + what);
    }
};

// ---- byte emission (safe integer ops only, no narrowing surprises) -------

void emitByte(std::vector<std::uint8_t>& out, std::uint8_t b) { out.push_back(b); }

void emitLE32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    for (std::size_t i = 0; i < 4; ++i) {
        emitByte(out, static_cast<std::uint8_t>((v >> (8u * static_cast<unsigned>(i))) & 0xFFu));
    }
}

void emitLE16(std::vector<std::uint8_t>& out, std::uint16_t v) {
    for (std::size_t i = 0; i < 2; ++i) {
        emitByte(out, static_cast<std::uint8_t>((v >> (8u * static_cast<unsigned>(i))) & 0xFFu));
    }
}

void emitLE64(std::vector<std::uint8_t>& out, std::uint64_t v) {
    for (std::size_t i = 0; i < 8; ++i) {
        emitByte(out, static_cast<std::uint8_t>((v >> (8u * static_cast<unsigned>(i))) & 0xFFu));
    }
}

// REX prefix. `force` covers the 8-bit-register cases where a REX is
// required to select spl/bpl/sil/dil (encodings 4..7) over ah/ch/dh/bh.
void emitRexIfAny(std::vector<std::uint8_t>& out, bool w, bool r, bool x, bool b,
                  bool force = false) {
    if (!(w || r || x || b || force)) {
        return;
    }
    std::uint32_t rex = 0x40u;
    if (w) {
        rex |= 0x08u;
    }
    if (r) {
        rex |= 0x04u;
    }
    if (x) {
        rex |= 0x02u;
    }
    if (b) {
        rex |= 0x01u;
    }
    emitByte(out, static_cast<std::uint8_t>(rex));
}

std::uint8_t modrmByte(std::uint32_t mod, std::uint32_t reg, std::uint32_t rm) {
    return static_cast<std::uint8_t>((mod << 6u) | ((reg & 7u) << 3u) | (rm & 7u));
}

// ---- register views --------------------------------------------------------

// Intel hardware 4-bit register numbers (ModRM/SIB/REX semantics):
// rax=0, rcx=1, rdx=2, rbx=3, rsp=4, rbp=5, rsi=6, rdi=7, r8..r15=8..15.
//
// RECORDED TARGET-MODEL DISCREPANCY: the reference profile's PhysReg.encoding
// (compiler/target/target_model.cpp buildRegisters) is the register-table ROW
// INDEX in {rax, rbx, rcx, rdx, rsi, rdi, rbp, rsp, r8..r15} order, which
// does NOT equal the Intel hardware numbering for rbx/rcx/rsi/rdi/rbp/rsp
// (e.g. row 1 is rbx but hardware rbx=3; row 7 is rsp but hardware rsp=4).
// Byte-level goldens in tests/unit/encode_test.cpp are Intel-correct (GNU as
// cross-checked), so this encoder derives the hardware number from the
// register NAME — deterministic data, no inference from this map's order —
// and the target-model encoding field mismatch is reported to the owner
// (fixing target_model.cpp is outside this task's two-file scope).
[[nodiscard]] std::uint32_t intelRegNumber(std::string_view name) {
    // rN / rNd names carry the hardware number directly (r8..r15).
    if (name.size() >= 2 && name[0] == 'r' && name[1] >= '0' && name[1] <= '9') {
        std::uint32_t value = 0;
        std::size_t i = 1;
        while (i < name.size() && name[i] >= '0' && name[i] <= '9') {
            value = value * 10u + static_cast<std::uint32_t>(name[i] - '0');
            ++i;
        }
        const bool exact = i == name.size() ||
                           (i + 1 == name.size() && (name[i] == 'd' || name[i] == 'w' ||
                                                     name[i] == 'b'));
        if (exact && value >= 8u && value <= 15u) {
            return value;
        }
        return 0xFFFFFFFFu;  // not a numbered register: fall through fails
    }
    static constexpr std::pair<std::string_view, std::uint32_t> kHardware[] = {
        {"rax", 0}, {"rcx", 1}, {"rdx", 2}, {"rbx", 3},
        {"rsp", 4}, {"rbp", 5}, {"rsi", 6}, {"rdi", 7},
        {"eax", 0}, {"ecx", 1}, {"edx", 2}, {"ebx", 3},
        {"esp", 4}, {"ebp", 5}, {"esi", 6}, {"edi", 7},
    };
    for (const auto& entry : kHardware) {
        if (entry.first == name) {
            return entry.second;
        }
    }
    return 0xFFFFFFFFu;
}

// GPR operand view: Intel hardware 4-bit number plus the view width (32-bit
// views vs 64-bit roots select REX.W) and the storage-unit root (for
// destructive expansion checks).
struct GprView {
    std::uint32_t enc{0};
    std::uint32_t widthBits{64};
    ir::RegisterId root{};
};

struct FprView {
    std::uint32_t enc{0};
};

bool gprViewOf(EncoderCtx& ctx, const FOperand& op, GprView& out,
               source::SourceSpan span, const char* what) {
    if (op.kind != FOperand::Kind::PhysReg) {
        ctx.fail(span, std::string(what) + " operand is not a physical register");
        return false;
    }
    const target::PhysReg* info = ctx.machine.tryRegInfo(op.reg);
    if (info == nullptr) {
        ctx.fail(span, std::string(what) + " operand is not a register of the target");
        return false;
    }
    if (info->bank != target::RegBank::GPR) {
        ctx.fail(span, std::string(what) + " operand must be a GPR");
        return false;
    }
    out.enc = intelRegNumber(info->name);
    if (out.enc == 0xFFFFFFFFu) {
        ctx.fail(span, std::string(what) + " operand is not an encodable GPR name");
        return false;
    }
    out.widthBits = info->widthBits;  // 64 for roots, 32 for d-views
    out.root = ir::valid(info->root) ? info->root : op.reg;
    return true;
}

// Wave 4: deterministic scratch-GPR borrower for the narrow IntToFp
// widening and the destination-in-rcx dynamic shift — a push/pop
// save/restore window around the instruction's own sequence (the FSub/FDiv
// stack-scratch discipline: no call, no frame access, no branch inside,
// so the momentary rsp shift and the borrowed register's momentary reuse
// are both unobservable). The candidate order is fixed (deterministic
// output); the excluded roots are the sequence's own operand registers.
bool borrowScratchGpr(EncoderCtx& ctx, ir::RegisterId excludeA,
                      ir::RegisterId excludeB, GprView& out,
                      source::SourceSpan span) {
    static const char* const candidates[] = {
        "rcx", "rdx", "rsi", "rdi", "rbx", "r8", "r9", "r10", "r11",
        "rax", "r12", "r13", "r14", "r15",
    };
    for (const char* name : candidates) {
        const ir::RegisterId reg = ctx.machine.registerByName(name);
        if (reg == excludeA || reg == excludeB) {
            continue;
        }
        FOperand op;
        op.kind = FOperand::Kind::PhysReg;
        op.reg = reg;
        if (gprViewOf(ctx, op, out, span, "scratch")) {
            return true;
        }
    }
    ctx.fail(span, "no scratch GPR is available for the borrowed sequence");
    return false;
}

bool fprViewOf(EncoderCtx& ctx, const FOperand& op, FprView& out,
               source::SourceSpan span, const char* what) {
    if (op.kind != FOperand::Kind::PhysReg) {
        ctx.fail(span, std::string(what) + " operand is not a physical register");
        return false;
    }
    const target::PhysReg* info = ctx.machine.tryRegInfo(op.reg);
    if (info == nullptr) {
        ctx.fail(span, std::string(what) + " operand is not a register of the target");
        return false;
    }
    if (info->bank != target::RegBank::FPR) {
        ctx.fail(span, std::string(what) + " operand must be an XMM register");
        return false;
    }
    out.enc = info->encoding;
    return true;
}

// Non-failing bank probe used to dispatch mixed-bank vocabularies (Mov,
// MovImm, Cmp, Load, Store) without emitting spurious diagnostics before
// the real form is selected.
enum class OpdBank { Gpr, Fpr, Invalid };

OpdBank bankOf(const EncoderCtx& ctx, const FOperand& op) {
    if (op.kind != FOperand::Kind::PhysReg) {
        return OpdBank::Invalid;
    }
    const target::PhysReg* info = ctx.machine.tryRegInfo(op.reg);
    if (info == nullptr) {
        return OpdBank::Invalid;
    }
    if (info->bank == target::RegBank::GPR) {
        return OpdBank::Gpr;
    }
    if (info->bank == target::RegBank::FPR) {
        return OpdBank::Fpr;
    }
    return OpdBank::Invalid;
}

// ---- memory operand planning (ModRM/SIB/disp) -----------------------------

struct MemPlan {
    std::uint32_t mod{0};          // 00/01/10
    bool needSib{false};
    std::uint32_t rmField{0};       // register/rm low bits when no SIB
    std::uint8_t sib{0};            // valid when needSib
    std::uint32_t dispBytes{0};     // 0, 1, 4
    std::int32_t disp{0};
    bool rexX{false};               // index encoding >= 8
    bool rexB{false};               // base encoding >= 8
};

bool planMem(EncoderCtx& ctx, const FMemRef& mem, source::SourceSpan span, MemPlan& out) {
    if (!ir::valid(mem.base)) {
        ctx.fail(span, "memory reference has no base register");
        return false;
    }
    const target::PhysReg* baseInfo = ctx.machine.tryRegInfo(mem.base);
    if (baseInfo == nullptr || baseInfo->bank != target::RegBank::GPR) {
        ctx.fail(span, "memory base must be a physical GPR");
        return false;
    }
    const std::uint32_t baseEnc = intelRegNumber(baseInfo->name);
    if (baseEnc == 0xFFFFFFFFu) {
        ctx.fail(span, "memory base is not an encodable GPR name");
        return false;
    }

    std::uint32_t indexEnc = 0;
    const bool hasIndex = ir::valid(mem.index);
    if (hasIndex) {
        const target::PhysReg* indexInfo = ctx.machine.tryRegInfo(mem.index);
        if (indexInfo == nullptr || indexInfo->bank != target::RegBank::GPR) {
            ctx.fail(span, "memory index must be a physical GPR");
            return false;
        }
        indexEnc = intelRegNumber(indexInfo->name);
        if (indexEnc == 0xFFFFFFFFu) {
            ctx.fail(span, "memory index is not an encodable GPR name");
            return false;
        }
        if ((indexEnc & 7u) == 4u) {
            // SIB index field 100 means "no index"; rsp/r12 cannot index.
            ctx.fail(span, "rsp/r12 cannot be used as a memory index register");
            return false;
        }
    }

    std::uint32_t ss = 0;
    bool scaleValid = true;
    switch (mem.scale) {
        case 1: ss = 0; break;
        case 2: ss = 1; break;
        case 4: ss = 2; break;
        case 8: ss = 3; break;
        default: scaleValid = false; break;
    }
    if (!scaleValid) {
        ctx.fail(span, "memory scale must be 1, 2, 4 or 8");
        return false;
    }

    // mod / displacement form. Base low bits 4 (rsp/r12: always SIB, and
    // mod=00+SIB(base=100) has no base) or 5 (rbp/r13: mod=00 would be
    // RIP-relative/no-base) require a displacement byte even for disp 0.
    const bool baseNeedsDisp = (baseEnc & 7u) == 4u || (baseEnc & 7u) == 5u;
    if (mem.disp == 0 && !baseNeedsDisp) {
        out.mod = 0;
        out.dispBytes = 0;
        out.disp = 0;
    } else if (mem.disp >= -128 && mem.disp <= 127) {
        out.mod = 1;
        out.dispBytes = 1;
        out.disp = mem.disp;
    } else {
        out.mod = 2;
        out.dispBytes = 4;
        out.disp = mem.disp;
    }

    out.needSib = hasIndex || (baseEnc & 7u) == 4u;
    if (out.needSib) {
        const std::uint32_t indexField = hasIndex ? (indexEnc & 7u) : 4u;
        out.sib = static_cast<std::uint8_t>((ss << 6u) | (indexField << 3u) | (baseEnc & 7u));
        out.rmField = 4;
    } else {
        out.rmField = baseEnc & 7u;
    }
    out.rexX = hasIndex && indexEnc >= 8u;
    out.rexB = baseEnc >= 8u;
    return true;
}

void emitMemFields(std::vector<std::uint8_t>& out, const MemPlan& plan,
                   std::uint32_t regEnc) {
    emitByte(out, modrmByte(plan.mod, regEnc, plan.rmField));
    if (plan.needSib) {
        emitByte(out, plan.sib);
    }
    if (plan.dispBytes == 1) {
        emitByte(out, static_cast<std::uint8_t>(static_cast<std::int8_t>(plan.disp)));
    } else if (plan.dispBytes == 4) {
        emitLE32(out, static_cast<std::uint32_t>(plan.disp));
    }
}

// ---- function encoder ------------------------------------------------------

struct FnSymRecord {
    std::uint32_t symbolIndex{0};
    std::uint64_t offset{0};
    std::uint64_t size{0};
};

class FnEmitter {
public:
    FnEmitter(EncoderCtx& ctx, const FinalModule& fm, const FFunction& fn,
              std::vector<std::uint8_t>& text, std::vector<ObjReloc>& relocs,
              std::vector<std::uint64_t>& constBits,
              std::vector<FnSymRecord>& fnSyms)
        : ctx_(ctx),
          fm_(fm),
          fn_(fn),
          text_(text),
          relocs_(relocs),
          constBits_(constBits),
          fnSyms_(fnSyms) {
        // Sentinel-initialized: an allocated-but-never-defined label
        // fails in resolveBranches' validation instead of silently patching
        // to offset 0 (label 0 at the function start is a legitimate
        // position, so 0 cannot serve as the "never defined" marker).
        labelPos_.resize(fn.blockCount, kNoLabel);
        nextLocalLabel_ = fn.blockCount;
    }

    bool run() {
        const std::size_t start = text_.size();
        const std::size_t relocBase = relocs_.size();
        std::uint32_t ordinal = 0;
        bool prevWasTerminator = false;
        for (std::size_t i = 0; i < fn_.instrs.size(); ++i) {
            const FInstr& instr = fn_.instrs[i];
            if (i == 0 || prevWasTerminator) {
                defineLabel(ordinal);
                ++ordinal;
            }
            if (!encodeInstr(instr)) {
                return false;
            }
            prevWasTerminator = isTerminator(instr.op);
        }
        if (ordinal != fn_.blockCount) {
            ctx_.fail(fn_.span,
                       "derived block count (" + std::to_string(ordinal) +
                           ") does not match the declared blockCount (" +
                           std::to_string(fn_.blockCount) + ") of function '" + fn_.name +
                           "' (terminator-delimited block model)");
            return false;
        }
        if (!resolveBranches(start, relocBase)) {
            return false;
        }
        fnSyms_.push_back(FnSymRecord{fn_.symbolIndex, static_cast<std::uint64_t>(start),
                                      static_cast<std::uint64_t>(text_.size() - start)});
        return true;
    }

private:
    // "Never defined" sentinel for label bookkeeping (see the
    // constructor).
    static constexpr std::size_t kNoLabel = static_cast<std::size_t>(-1);

    // -- label bookkeeping (forward references patched after emission) -----
    void defineLabel(std::uint32_t label) {
        if (static_cast<std::size_t>(label) >= labelPos_.size()) {
            labelPos_.resize(static_cast<std::size_t>(label) + 1, kNoLabel);
        }
        labelPos_[static_cast<std::size_t>(label)] = text_.size();
    }

    std::uint32_t newLocalLabel() {
        const std::uint32_t id = nextLocalLabel_;
        ++nextLocalLabel_;
        labelPos_.resize(labelPos_.size() + 1, kNoLabel);
        return id;
    }

    struct Fixup {
        // One branch instruction: the opcode starts at opcodePos (E9 / 0F 8x),
        // the rel32 displacement field at dispPos. shortOpcode is the 1-byte
        // short form (EB for jmp, 70+cc for jcc); longOpcodeLen is 1 (E9) or
        // 2 (0F 8x), so the long instruction spans [opcodePos, dispPos+4)
        // and the short rewrite spans 2 bytes.
        std::size_t opcodePos{0};
        std::size_t dispPos{0};
        std::uint32_t label{0};
        std::uint8_t shortOpcode{0xEB};
        std::uint8_t longOpcodeLen{1};
    };

    void emitJmp32(std::uint32_t label) {
        const std::size_t opcodePos = text_.size();
        emitByte(text_, 0xE9);
        fixups_.push_back(Fixup{opcodePos, text_.size(), label, 0xEB, 1});
        emitLE32(text_, 0);
    }

    void emitJcc32(std::uint32_t label, std::uint8_t cc) {
        // cc is the condition nibble (e.g. 5 for jne): long 0F (80+cc) rel32,
        // short (70+cc) rel8.
        const std::size_t opcodePos = text_.size();
        emitByte(text_, 0x0F);
        emitByte(text_, static_cast<std::uint8_t>(0x80u + cc));
        fixups_.push_back(Fixup{opcodePos, text_.size(), label,
                                static_cast<std::uint8_t>(0x70u + cc), 2});
        emitLE32(text_, 0);
    }

    // Branch relaxation (wave 4, owner-delegated max-performance decision;
    // see the file header). The emitted text uses rel32 for every branch;
    // this pass iteratively marks branches whose rel8 displacement fits
    // under the layout the current choices produce (distances only shrink
    // as branches shrink, so the mark set grows monotonically to a fixpoint),
    // then rebuilds the function's byte region once with the final choices,
    // patching the surviving rel32 fields in the relocated layout.
    // fnStart is the function's first byte in text_ (this function is the
    // last region appended during its own encoding, so the rebuild can
    // splice in place).
    bool resolveBranches(std::size_t fnStart, std::size_t relocBase) {
        const std::size_t count = fixups_.size();
        if (count == 0u) {
            return true;
        }
        // Validate labels first (the wave-3 fail-closed paths are kept).
        for (const Fixup& f : fixups_) {
            if (static_cast<std::size_t>(f.label) >= labelPos_.size()) {
                ctx_.fail(fn_.span, "internal label was allocated beyond the table");
                return false;
            }
            if (labelPos_[f.label] == kNoLabel) {
                ctx_.fail(fn_.span,
                           "internal label was allocated but never defined");
                return false;
            }
        }
        // Fixups are in emission order (opcodePos strictly increasing: each
        // branch emits exactly one fixup).
        std::vector<std::uint8_t> isShort(count, 0u);
        auto longSize = [&](std::size_t i) {
            return static_cast<std::size_t>(fixups_[i].longOpcodeLen) + 4u;
        };
        auto longEnd = [&](std::size_t i) {
            return fixups_[i].opcodePos + longSize(i);
        };
        // remap maps an ORIGINAL (pre-relaxation) position to its position
        // under the current choices: every shrunk branch i whose instruction
        // ends at or before p removes (longSize - 2) bytes before p.
        std::vector<std::size_t> ends(count);
        for (std::size_t i = 0; i < count; ++i) {
            ends[i] = longEnd(i);
        }
        std::vector<std::size_t> shrinkPrefix(count + 1u, 0u);
        auto layoutFixpoint = [&]() {
            for (std::size_t i = 0; i < count; ++i) {
                shrinkPrefix[i + 1u] = shrinkPrefix[i] +
                    (isShort[i] != 0u ? longSize(i) - 2u : 0u);
            }
        };
        auto remap = [&](std::size_t p) {
            // number of branch instructions entirely before p
            const auto it = std::upper_bound(ends.begin(), ends.end(), p);
            const std::size_t before =
                static_cast<std::size_t>(it - ends.begin());
            return p - shrinkPrefix[before];
        };
        bool grew = true;
        while (grew) {
            grew = false;
            layoutFixpoint();
            for (std::size_t i = 0; i < count; ++i) {
                if (isShort[i] != 0u) {
                    continue;
                }
                const std::size_t newOpcode = remap(fixups_[i].opcodePos);
                const std::size_t newShortEnd = newOpcode + 2u;
                // Review-wave fix (exact forward marking): a FORWARD target
                // (label at/after this branch's long end) will additionally
                // shift left by this branch's own (longSize - 2) once it is
                // marked — remap() cannot see that yet — so the mark test
                // subtracts it here; BACKWARD targets are unaffected by the
                // branch's own shrink. This makes the mark test exactly the
                // final-layout displacement instead of a conservative
                // over-measure that left 3-4 bytes of margin near the rel8
                // boundary.
                std::size_t target = remap(labelPos_[fixups_[i].label]);
                if (labelPos_[fixups_[i].label] >= longEnd(i)) {
                    target -= (longSize(i) - 2u);
                }
                const std::int64_t disp =
                    static_cast<std::int64_t>(target) -
                    static_cast<std::int64_t>(newShortEnd);
                if (disp >= -128 && disp <= 127) {
                    isShort[i] = 1u;
                    grew = true;
                    layoutFixpoint();
                }
            }
        }
        layoutFixpoint();
        // Final displacements under the final layout.
        std::vector<std::int64_t> finalDisp(count, 0);
        for (std::size_t i = 0; i < count; ++i) {
            const std::size_t newOpcode = remap(fixups_[i].opcodePos);
            const std::size_t newEnd =
                newOpcode + (isShort[i] != 0u ? 2u : longSize(i));
            const std::size_t target = remap(labelPos_[fixups_[i].label]);
            finalDisp[i] = static_cast<std::int64_t>(target) -
                           static_cast<std::int64_t>(newEnd);
            if (isShort[i] != 0u) {
                // Re-verify: a short choice must still fit in the final
                // layout (monotone distances make this an invariant, but the
                // recheck is cheap and fail-closed).
                if (finalDisp[i] < -128 || finalDisp[i] > 127) {
                    ctx_.fail(fn_.span,
                               "branch relaxation lost an in-range short form");
                    return false;
                }
            }
        }
        // Rebuild the function's region: the text up to this function is
        // untouched (labels/fixups are function-local; this function is the
        // last appended region of text_ during its own encoding).
        std::vector<std::uint8_t> rebuilt;
        rebuilt.reserve(text_.size() - fnStart);
        const auto copyRange = [&](std::size_t from, std::size_t to) {
            rebuilt.insert(
                rebuilt.end(),
                text_.begin() + static_cast<std::ptrdiff_t>(from),
                text_.begin() + static_cast<std::ptrdiff_t>(to));
        };
        std::size_t cursor = fnStart;
        for (std::size_t i = 0; i < count; ++i) {
            const Fixup& f = fixups_[i];
            copyRange(cursor, f.opcodePos);
            if (isShort[i] != 0u) {
                rebuilt.push_back(f.shortOpcode);
                rebuilt.push_back(static_cast<std::uint8_t>(
                    static_cast<std::int8_t>(finalDisp[i])));
            } else {
                rebuilt.push_back(text_[f.opcodePos]);
                if (f.longOpcodeLen == 2u) {
                    rebuilt.push_back(text_[f.opcodePos + 1u]);
                }
                if (finalDisp[i] <
                        static_cast<std::int64_t>(
                            std::numeric_limits<std::int32_t>::min()) ||
                    finalDisp[i] >
                        static_cast<std::int64_t>(
                            std::numeric_limits<std::int32_t>::max())) {
                    ctx_.fail(fn_.span,
                               "branch displacement exceeds the rel32 policy range");
                    return false;
                }
                emitLE32(rebuilt,
                         static_cast<std::uint32_t>(
                             static_cast<std::int32_t>(finalDisp[i])));
            }
            cursor = f.dispPos + 4u;
        }
        copyRange(cursor, text_.size());
        text_.resize(fnStart);
        text_.insert(text_.end(), rebuilt.begin(), rebuilt.end());
        // Relocations recorded during emission carry PRE-relaxation text
        // offsets; every reloc of this function is remapped through the same
        // layout mapping so each relocated field still names its instruction
        // (the byte-golden unit tests pin this). Relocs outside this
        // function are not touched (earlier functions were already
        // resolved; this function is the last region of text_).
        for (std::size_t r = relocBase; r < relocs_.size(); ++r) {
            if (relocs_[r].offset < static_cast<std::uint64_t>(fnStart)) {
                continue;  // defensive: never remap foreign records
            }
            relocs_[r].offset = static_cast<std::uint64_t>(
                remap(static_cast<std::size_t>(relocs_[r].offset)));
        }
        return true;
    }

    static bool isTerminator(ir::lir::LOp op) {
        switch (op) {
            case ir::lir::LOp::Br:
            case ir::lir::LOp::BrCond:
            case ir::lir::LOp::Ret:
            case ir::lir::LOp::Unreachable:
                return true;
            default:
                return false;
        }
    }

    bool ensureOperandCount(const FInstr& instr, std::size_t count, const char* what) {
        if (instr.operands.size() != count) {
            ctx_.fail(instr.span, std::string(what) + " expects " + std::to_string(count) +
                                      " operands, got " +
                                      std::to_string(instr.operands.size()));
            return false;
        }
        return true;
    }

    // -- shared emitters -----------------------------------------------------

    // mov dst, src at the view width (89 /r: reg = source, rm = destination).
    void emitMovGpr(const GprView& dst, const GprView& src) {
        emitRexIfAny(text_, src.widthBits == 64, src.enc >= 8, false, dst.enc >= 8);
        emitByte(text_, 0x89);
        emitByte(text_, modrmByte(3, src.enc, dst.enc));
    }

    // movaps dst, src (FPR register copy; 0F 28 /r).
    void emitMovaps(const FprView& dst, const FprView& src) {
        emitRexIfAny(text_, false, dst.enc >= 8, false, src.enc >= 8);
        emitByte(text_, 0x0F);
        emitByte(text_, 0x28);
        emitByte(text_, modrmByte(3, dst.enc, src.enc));
    }

    // Generic reg,rm two-byte instruction: [prefix] [REX] 0F op modrm(reg,rm).
    void emitRegRegFpu(std::uint8_t prefix, std::uint8_t op, std::uint32_t regEnc,
                       std::uint32_t rmEnc) {
        emitByte(text_, prefix);
        emitRexIfAny(text_, false, regEnc >= 8, false, rmEnc >= 8);
        emitByte(text_, 0x0F);
        emitByte(text_, op);
        emitByte(text_, modrmByte(3, regEnc, rmEnc));
    }

    // lea r64, [base + index*scale + disp] (REX.W + 8D /r with the standard
    // planned memory fields — the FrameAddr materialization).
    [[nodiscard]] bool emitLea(const GprView& dst, const FMemRef& mem,
                               source::SourceSpan span) {
        MemPlan plan;
        if (!planMem(ctx_, mem, span, plan)) {
            return false;
        }
        emitRexIfAny(text_, true, dst.enc >= 8, plan.rexX, plan.rexB);
        emitByte(text_, 0x8D);
        emitMemFields(text_, plan, dst.enc);
        return true;
    }

    // setcc into the 8-bit view of the result root (0F 9x /r). A REX is
    // forced for encodings 4..7 so the byte register is spl/bpl/sil/dil.
    void emitSetcc(std::uint32_t cc, std::uint32_t resultEnc) {
        emitRexIfAny(text_, false, false, false, resultEnc >= 8, resultEnc >= 4);
        emitByte(text_, 0x0F);
        emitByte(text_, static_cast<std::uint8_t>(0x90u + cc));
        emitByte(text_, modrmByte(3, 0, resultEnc));
    }

    // movzx r32/r64, r8 (0F B6 /r) into the result view; source is the 8-bit
    // view of the same root (REX forced for encodings 4..7).
    void emitMovzxByte(const GprView& result) {
        emitRexIfAny(text_, result.widthBits == 64, result.enc >= 8, false, result.enc >= 8,
                     result.enc >= 4);
        emitByte(text_, 0x0F);
        emitByte(text_, 0xB6);
        emitByte(text_, modrmByte(3, result.enc, result.enc));
    }

    // ---- per-LOp encoders --------------------------------------------------

    // AdrAdd [result, base, IntImm] (and the finalize-carried dynamic form
    // [result, base, index]): byte-offset address arithmetic, encoded as
    // lea r64, [base + index*scale + disp] (scale 1 for a plain register
    // offset; §32.9 byte-offset semantics).
    bool encodeAdrAdd(const FInstr& instr) {
        if (instr.operands.size() != 3u) {
            ctx_.fail(instr.span, "AdrAdd expects 3 operands");
            return false;
        }
        GprView dst;
        GprView base;
        if (!gprViewOf(ctx_, instr.operands[0], dst, instr.span, "AdrAdd result") ||
            !gprViewOf(ctx_, instr.operands[1], base, instr.span, "AdrAdd base")) {
            return false;
        }
        FMemRef ref;
        ref.base = physRegIdOf(instr.operands[1], instr.span);
        if (!ir::valid(ref.base)) {
            return false;
        }
        if (instr.operands[2].kind == FOperand::Kind::IntImm) {
            const std::int64_t offset = instr.operands[2].intImm;
            if (offset < -2147483648LL || offset > 2147483647LL) {
                ctx_.fail(instr.span, "AdrAdd displacement exceeds disp32");
                return false;
            }
            ref.disp = static_cast<std::int32_t>(offset);
            ref.scale = 1u;
        } else if (instr.operands[2].kind == FOperand::Kind::PhysReg) {
            ref.index = physRegIdOf(instr.operands[2], instr.span);
            if (!ir::valid(ref.index)) {
                return false;
            }
            ref.scale = 1u;
        } else {
            ctx_.fail(instr.span,
                      "AdrAdd offset must be an immediate or register operand");
            return false;
        }
        return emitLea(dst, ref, instr.span);
    }

    // Physical-register id of an operand (small view helper for address
    // arithmetic forms).
    [[nodiscard]] ir::RegisterId physRegIdOf(const FOperand& op,
                                            source::SourceSpan span) {
        if (op.kind != FOperand::Kind::PhysReg) {
            ctx_.fail(span, "address operand is not a physical register");
            return ir::RegisterId::Invalid;
        }
        return op.reg;
    }

    bool encodeMov(const FInstr& instr) {
        if (!ensureOperandCount(instr, 2, "Mov")) {
            return false;
        }
        const FOperand& dstOp = instr.operands[0];
        const FOperand& srcOp = instr.operands[1];
        // Mov [result, MemRef] is the finalized FrameAddr form: materialize
        // the effective address with lea r64, [base+index*scale+disp] (the
        // documented finalize->encoder convention; object_model.hpp leaves
        // the op generic so the encoder performs the §33.12 expansion).
        if (dstOp.kind == FOperand::Kind::PhysReg &&
            srcOp.kind == FOperand::Kind::MemRef) {
            GprView dst;
            if (!gprViewOf(ctx_, dstOp, dst, instr.span, "Mov result")) {
                return false;
            }
            return emitLea(dst, srcOp.mem, instr.span);
        }
        const OpdBank dstBank = bankOf(ctx_, dstOp);
        const OpdBank srcBank = bankOf(ctx_, srcOp);
        if (dstBank == OpdBank::Gpr && srcBank == OpdBank::Gpr) {
            GprView dst;
            GprView src;
            if (!gprViewOf(ctx_, dstOp, dst, instr.span, "Mov result") ||
                !gprViewOf(ctx_, srcOp, src, instr.span, "Mov source")) {
                return false;
            }
            if (dst.widthBits != src.widthBits) {
                ctx_.fail(instr.span,
                          "Mov between different GPR view widths (width changes use "
                          "Sext/Zext/Trunc)");
                return false;
            }
            emitMovGpr(dst, src);
            return true;
        }
        if (dstBank == OpdBank::Fpr && srcBank == OpdBank::Fpr) {
            FprView fpDst;
            FprView fpSrc;
            if (!fprViewOf(ctx_, dstOp, fpDst, instr.span, "Mov result") ||
                !fprViewOf(ctx_, srcOp, fpSrc, instr.span, "Mov source")) {
                return false;
            }
            emitMovaps(fpDst, fpSrc);
            return true;
        }
        ctx_.fail(instr.span, "Mov operands must share one register bank");
        return false;
    }

    bool encodeMovImm(const FInstr& instr) {
        if (!ensureOperandCount(instr, 2, "MovImm")) {
            return false;
        }
        const FOperand& dstOp = instr.operands[0];
        const FOperand& imm = instr.operands[1];
        const OpdBank dstBank = bankOf(ctx_, dstOp);
        GprView dst;
        if (imm.kind == FOperand::Kind::IntImm && dstBank == OpdBank::Gpr) {
            if (!gprViewOf(ctx_, dstOp, dst, instr.span, "MovImm result")) {
                return false;
            }
            const std::int64_t value = imm.intImm;
            // Semantic width (object_model.hpp dstWidthBits): a 32-bit
            // value's register root is 64-bit wide, so the view width alone
            // would emit 64-bit moves for i32 constants.
            const std::uint32_t dstW =
                instr.dstWidthBits != 0u ? instr.dstWidthBits : dst.widthBits;
            if (dstW == 64) {
                if (value >= static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::min()) &&
                    value <= static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max())) {
                    // mov r64, imm32 sign-extended: REX.W + C7 /0 id.
                    emitRexIfAny(text_, true, false, false, dst.enc >= 8);
                    emitByte(text_, 0xC7);
                    emitByte(text_, modrmByte(3, 0, dst.enc));
                    emitLE32(text_, static_cast<std::uint32_t>(static_cast<std::int32_t>(value)));
                } else {
                    // movabs r64, imm64: REX.W + B8+rd io.
                    emitRexIfAny(text_, true, false, false, dst.enc >= 8);
                    emitByte(text_, static_cast<std::uint8_t>(0xB8u + (dst.enc & 7u)));
                    emitLE64(text_, static_cast<std::uint64_t>(value));
                }
                return true;
            }
            if (dstW == 32) {
                // Low 32 bits; the interpreter truncates literals per width.
                emitRexIfAny(text_, false, false, false, dst.enc >= 8);
                emitByte(text_, 0xC7);
                emitByte(text_, modrmByte(3, 0, dst.enc));
                emitLE32(text_, static_cast<std::uint32_t>(value));
                return true;
            }
            // Wave 4: the 8/16-bit immediate forms (closing the recorded
            // v0.4 boundary). The interpreter truncates literals per width,
            // so the imm8/imm16 field carries the truncated value; only the
            // low byte/word of the root is written (the register-view
            // convention; a MovImm never zeroes the upper view).
            if (dstW == 8) {
                // mov r8, imm8 (B0+rb io; REX forced for spl..dil).
                emitRexIfAny(text_, false, false, false, dst.enc >= 8,
                             dst.enc >= 4);
                emitByte(text_,
                         static_cast<std::uint8_t>(0xB0u + (dst.enc & 7u)));
                emitByte(text_,
                         static_cast<std::uint8_t>(value & 0xFFu));
                return true;
            }
            if (dstW == 16) {
                // mov r16, imm16 (66 B8+rw iw).
                emitByte(text_, 0x66);
                emitRexIfAny(text_, false, false, false, dst.enc >= 8);
                emitByte(text_,
                         static_cast<std::uint8_t>(0xB8u + (dst.enc & 7u)));
                emitLE16(text_, static_cast<std::uint16_t>(value & 0xFFFFu));
                return true;
            }
            ctx_.fail(instr.span, "MovImm into a non-8/16/32/64 GPR view");
            return false;
        }
        FprView dstFp;
        if (imm.kind == FOperand::Kind::FpImm && dstBank == OpdBank::Fpr) {
            if (!fprViewOf(ctx_, dstOp, dstFp, instr.span, "MovImm result")) {
                return false;
            }
            return emitFpConstantLoad(dstFp, imm.fpImm);
        }
        ctx_.fail(instr.span, "MovImm needs a GPR result with IntImm or an XMM result with FpImm");
        return false;
    }

    // <prefix> 0F <opcode> xmm, [rip+disp32] against a deduplicated rodata
    // constant symbol (prefix+opcode pairs: F2 0F 10 movsd load for FpImm;
    // F2 0F 58 addsd from memory for the u32 IntToFp fixup's 2^32 constant;
    // 66 0F 2F comisd from memory for the FpToInt clamp bound 2^63).
    bool emitFpConstMemoryOp(std::uint8_t opcode, const FprView& dst, double value,
                             std::uint8_t prefix = 0xF2) {
        const std::uint64_t bits = std::bit_cast<std::uint64_t>(value);
        std::size_t index = constBits_.size();
        for (std::size_t i = 0; i < constBits_.size(); ++i) {
            if (constBits_[i] == bits) {
                index = i;
                break;
            }
        }
        if (index == constBits_.size()) {
            constBits_.push_back(bits);
        }
        const auto symbolIndex =
            static_cast<std::uint32_t>(fm_.symbols.size() + index);
        // [prefix] [REX.R] 0F <opcode> /r with mod=00, rm=101 (RIP-relative),
        // disp32 placeholder.
        emitByte(text_, prefix);
        emitRexIfAny(text_, false, dst.enc >= 8, false, false);
        emitByte(text_, 0x0F);
        emitByte(text_, opcode);
        emitByte(text_, modrmByte(0, dst.enc, 5));
        const std::uint64_t dispPos = static_cast<std::uint64_t>(text_.size());
        emitLE32(text_, 0);
        relocs_.push_back(ObjReloc{ObjSection::Text, dispPos, symbolIndex,
                                   ObjRelocKind::PCRel32, -4});
        return true;
    }

    // movsd xmm, [rip+disp32] against a deduplicated rodata constant symbol.
    bool emitFpConstantLoad(const FprView& dst, double value) {
        return emitFpConstMemoryOp(0x10, dst, value);
    }

    bool encodeBinaryInt(const FInstr& instr) {
        // Immediate form [result, IntImm] (prologue/epilogue frame
        // adjustment, folded constants): op dst, imm8/imm32 — 0x83 /ib
        // within the int8 range, 0x81 /id otherwise.
        if (instr.operands.size() == 2u &&
            instr.operands[1].kind == FOperand::Kind::IntImm) {
            GprView dst;
            if (!gprViewOf(ctx_, instr.operands[0], dst, instr.span,
                           "result")) {
                return false;
            }
            const std::int64_t value = instr.operands[1].intImm;
            std::uint8_t ext = 0x00;
            switch (instr.op) {
                case ir::lir::LOp::Add: ext = 0x00; break;
                case ir::lir::LOp::Sub: ext = 0x05; break;
                case ir::lir::LOp::And: ext = 0x04; break;
                case ir::lir::LOp::Or:  ext = 0x01; break;
                case ir::lir::LOp::Xor: ext = 0x06; break;
                default:
                    ctx_.fail(instr.span,
                              "immediate binary form of a non-ALU opcode");
                    return false;
            }
            const bool imm8 =
                value >= -128 && value <= 127;
            if (!imm8 && (value < static_cast<std::int64_t>(
                              std::numeric_limits<std::int32_t>::min()) ||
                          value > static_cast<std::int64_t>(
                              std::numeric_limits<std::int32_t>::max()))) {
                // Fail closed rather than silently truncating to the imm32
                // field (the AdrAdd disp32 range check's twin).
                ctx_.fail(instr.span, "ALU immediate exceeds the imm32 field");
                return false;
            }
            emitRexIfAny(text_, dst.widthBits == 64, false, false,
                         dst.enc >= 8);
            emitByte(text_, imm8 ? 0x83 : 0x81);
            emitByte(text_, modrmByte(3, ext, dst.enc));
            if (imm8) {
                emitByte(text_,
                         static_cast<std::uint8_t>(static_cast<std::int8_t>(value)));
            } else {
                emitLE32(text_,
                         static_cast<std::uint32_t>(static_cast<std::int32_t>(value)));
            }
            return true;
        }
        if (!ensureOperandCount(instr, 3, "binary arithmetic")) {
            return false;
        }
        GprView dst;
        GprView lhs;
        GprView rhs;
        if (!gprViewOf(ctx_, instr.operands[0], dst, instr.span, "result") ||
            !gprViewOf(ctx_, instr.operands[1], lhs, instr.span, "lhs") ||
            !gprViewOf(ctx_, instr.operands[2], rhs, instr.span, "rhs")) {
            return false;
        }
        if (dst.widthBits != lhs.widthBits || lhs.widthBits != rhs.widthBits) {
            ctx_.fail(instr.span, "binary arithmetic operand widths disagree");
            return false;
        }
        // Destructive two-address expansion with the dst==rhs hazard: when
        // the destination already holds the RHS, `mov dst, lhs` would
        // destroy it. xchg dst, lhs swaps them (dst = lhs, the lhs register
        // = rhs), after which `op rm=dst, reg=lhs` computes lhs OP rhs for
        // commutative AND non-commutative ops alike (Sub included: rm-reg
        // is the correct operand order).
        const bool hazard = dst.root == rhs.root && dst.root != lhs.root;
        if (hazard) {
            emitRexIfAny(text_, dst.widthBits == 64, lhs.enc >= 8, false,
                         dst.enc >= 8);
            emitByte(text_, 0x87);
            emitByte(text_, modrmByte(3, lhs.enc, dst.enc));  // xchg dst, lhs
        } else if (dst.root != lhs.root) {
            emitMovGpr(dst, lhs);  // documented destructive expansion
        }
        std::uint8_t opcode = 0x01;
        switch (instr.op) {
            case ir::lir::LOp::Add: opcode = 0x01; break;  // r/m <- r
            case ir::lir::LOp::Sub: opcode = 0x29; break;
            case ir::lir::LOp::And: opcode = 0x21; break;
            case ir::lir::LOp::Or: opcode = 0x09; break;
            case ir::lir::LOp::Xor: opcode = 0x31; break;
            default:
                ctx_.fail(instr.span,
                          "binary arithmetic encoding of a non-ALU opcode");
                return false;
        }
        const std::uint32_t regEnc = hazard ? lhs.enc : rhs.enc;
        emitRexIfAny(text_, dst.widthBits == 64, regEnc >= 8, false, dst.enc >= 8);
        emitByte(text_, opcode);
        emitByte(text_, modrmByte(3, regEnc, dst.enc));
        return true;
    }

    bool encodeMul(const FInstr& instr) {
        if (!ensureOperandCount(instr, 3, "Mul")) {
            return false;
        }
        GprView dst;
        GprView lhs;
        GprView rhs;
        if (!gprViewOf(ctx_, instr.operands[0], dst, instr.span, "result") ||
            !gprViewOf(ctx_, instr.operands[1], lhs, instr.span, "lhs") ||
            !gprViewOf(ctx_, instr.operands[2], rhs, instr.span, "rhs")) {
            return false;
        }
        if (dst.widthBits != lhs.widthBits || lhs.widthBits != rhs.widthBits) {
            ctx_.fail(instr.span, "Mul operand widths disagree");
            return false;
        }
        const bool mulHazard = dst.root == rhs.root && dst.root != lhs.root;
        if (mulHazard) {
            emitRexIfAny(text_, dst.widthBits == 64, lhs.enc >= 8, false,
                         dst.enc >= 8);
            emitByte(text_, 0x87);
            emitByte(text_, modrmByte(3, lhs.enc, dst.enc));  // xchg dst, lhs
        } else if (dst.root != lhs.root) {
            emitMovGpr(dst, lhs);
        }
        // imul r, r/m: 0F AF /r with reg = destination, rm = rhs. After
        // the xchg hazard swap the rhs value lives in the lhs register, so
        // the rm field reads lhs instead (dst = lhs * rhs preserved).
        const std::uint32_t rmEnc = mulHazard ? lhs.enc : rhs.enc;
        emitRexIfAny(text_, dst.widthBits == 64, dst.enc >= 8, false, rmEnc >= 8);
        emitByte(text_, 0x0F);
        emitByte(text_, 0xAF);
        emitByte(text_, modrmByte(3, dst.enc, rmEnc));
        return true;
    }

    bool encodeDiv(const FInstr& instr) {
        if (!ensureOperandCount(instr, 3, "division")) {
            return false;
        }
        GprView quot;
        GprView dividend;
        GprView divisor;
        if (!gprViewOf(ctx_, instr.operands[0], quot, instr.span, "quotient") ||
            !gprViewOf(ctx_, instr.operands[1], dividend, instr.span, "dividend") ||
            !gprViewOf(ctx_, instr.operands[2], divisor, instr.span, "divisor")) {
            return false;
        }
        if (quot.widthBits != dividend.widthBits || dividend.widthBits != divisor.widthBits) {
            ctx_.fail(instr.span, "division operand widths disagree");
            return false;
        }
        // Semantic width (object_model.hpp srcWidthBits): the register views
        // are 64-bit roots; an i32 division must execute at 32 bits
        // (cdq/idiv r32) or a zero-extended i32 root divides as u64.
        // Wave 4: the 8/16-bit forms (closing the recorded v0.4 boundary)
        // stage the dividend through AX (cbw/cwd or a zero-extension) and
        // divide with the byte/word idiv forms (AX / r/m8; DX:AX / r/m16).
        const std::uint32_t divW =
            instr.srcWidthBits != 0u ? instr.srcWidthBits : quot.widthBits;
        if (divW != 8u && divW != 16u && divW != 32u && divW != 64u) {
            ctx_.fail(instr.span, "division of an unsupported operand width");
            return false;
        }
        const bool w = divW == 64u;
        const bool narrow = divW == 8u || divW == 16u;
        const ir::RegisterId raxRoot = ctx_.machine.registerByName("rax");
        const ir::RegisterId rdxRoot = ctx_.machine.registerByName("rdx");
        // Fixed-register conflicts (mirroring the shift's rcx fail-closed):
        // the dividend staging moves the dividend through rax and
        // sign-extends/zeroes rdx BEFORE the division reads the divisor, so
        // a divisor pinned to either is destroyed. The allocator's
        // interference edges keep plain vreg divisors away from rax/rdx;
        // this is the encoder-side defense for pinned or future shapes
        // (the dividend==divisor==rax degenerate divide stays legal: no mov
        // runs and idiv rax,rax is correct).
        if ((divisor.root == raxRoot && dividend.root != raxRoot) ||
            divisor.root == rdxRoot) {
            ctx_.fail(instr.span,
                      "division divisor is pinned to rax/rdx, which the "
                      "dividend staging destroys");
            return false;
        }
        if (dividend.root != raxRoot) {
            // Dividend staging into the rax root's view of the width:
            // 32/64: mov rax, dividend (89 /r reg=dividend rm=rax);
            // 16: mov ax (66 89 /r); 8: mov al (88 /r, REX forced for
            // spl..dil sources).
            if (divW == 16u) {
                emitByte(text_, 0x66);
                emitRexIfAny(text_, false, dividend.enc >= 8, false, false);
                emitByte(text_, 0x89);
                emitByte(text_, modrmByte(3, dividend.enc, 0));
            } else if (divW == 8u) {
                // mov al, dividend8 (88 /r reg=dividend rm=al): the REX.R
                // bit selects the dividend encoding (spl..dil for 4..7 —
                // these byte views REQUIRE the REX), REX.B stays clear (al
                // is encoding 0).
                emitRexIfAny(text_, false, dividend.enc >= 8, false, false,
                             dividend.enc >= 4);
                emitByte(text_, 0x88);
                emitByte(text_, modrmByte(3, dividend.enc, 0));
            } else {
                emitRexIfAny(text_, w, dividend.enc >= 8, false, false);
                emitByte(text_, 0x89);
                emitByte(text_, modrmByte(3, dividend.enc, 0));
            }
        }
        // Wave 4 (owner-delegated conformance decision, docs/decisions.md
        // "Wave 4"): the interpreter defines the INT_MIN / -1 quotient as the
        // operand-width wrap (§32.7), and -INT_MIN == INT_MIN in two's
        // complement, so the quotient for EVERY divisor == -1 case equals
        // neg(dividend) — including the wrap case. Hardware idiv raises #DE
        // instead; guard the degenerate divisor and negate, closing the
        // recorded native/interpreter deviation at all four widths (the
        // remainder's algebraic expansion a - (a/b)*b stays exact under the
        // same wrap arithmetic). Unsigned division has no #DE overflow case
        // (division by zero reaches the shim's SIGFPE reporter).
        std::uint32_t divSkipLabel = 0;
        std::uint32_t divDoneLabel = 0;
        if (instr.op == ir::lir::LOp::DivS) {
            divSkipLabel = newLocalLabel();
            divDoneLabel = newLocalLabel();
            // cmp divisor, -1 (80 /7 ib at 8; 66 83 /7 ib at 16; 83 /7 ib
            // at 32/64 — the imm8 -1 sign-extends to the semantic width).
            if (divW == 8u) {
                emitRexIfAny(text_, false, false, false, divisor.enc >= 8,
                             divisor.enc >= 4);
                emitByte(text_, 0x80);
            } else {
                if (divW == 16u) {
                    emitByte(text_, 0x66);
                }
                emitRexIfAny(text_, w, false, false, divisor.enc >= 8);
                emitByte(text_, 0x83);
            }
            emitByte(text_, modrmByte(3, 7, divisor.enc));
            emitByte(text_, 0xFF);
            emitJcc32(divSkipLabel, 0x05);  // jne Ldiv
            // neg the staged dividend (quotient = -dividend, exact at every
            // width; al/ax/rax per the staging view).
            if (divW == 8u) {
                emitByte(text_, 0xF6);
            } else {
                if (divW == 16u) {
                    emitByte(text_, 0x66);
                } else {
                    emitRexIfAny(text_, w, false, false, false);
                }
                emitByte(text_, 0xF7);
            }
            emitByte(text_, modrmByte(3, 3, 0));
            emitJmp32(divDoneLabel);
            defineLabel(divSkipLabel);
        }
        if (instr.op == ir::lir::LOp::DivS) {
            // Sign-extend the staged dividend: cqo (REX.W 99) / cdq (99)
            // at 32/64; cwd (66 99) at 16; cbw (66 98) at 8 — the bare 0x98
            // in 64-bit mode is CWDE (AX->EAX), not CBW (AL->AX), so the
            // byte form REQUIRES the operand-size prefix.
            if (divW == 8u) {
                emitByte(text_, 0x66);
                emitByte(text_, 0x98);
            } else {
                if (divW == 16u) {
                    emitByte(text_, 0x66);
                } else if (w) {
                    emitByte(text_, 0x48);
                }
                emitByte(text_, 0x99);
            }
        } else if (narrow) {
            // Unsigned narrow dividends zero-extend: 8: movzx ax, al
            // (66 0F B6 C0); 16: xor dx, dx (66 31 D2).
            if (divW == 8u) {
                emitByte(text_, 0x66);
                emitByte(text_, 0x0F);
                emitByte(text_, 0xB6);
                emitByte(text_, modrmByte(3, 0, 0));
            } else {
                emitByte(text_, 0x66);
                emitByte(text_, 0x31);
                emitByte(text_, modrmByte(3, 2, 2));
            }
        } else {
            // xor rdx, rdx (31 /r reg=rdx rm=rdx).
            emitRexIfAny(text_, w, false, false, false);
            emitByte(text_, 0x31);
            emitByte(text_, modrmByte(3, 2, 2));
        }
        // idiv/div: F6 /7 (signed) or /6 (unsigned) at 8; 66 F7 at 16;
        // F7 at 32/64.
        const std::uint32_t ext = instr.op == ir::lir::LOp::DivS ? 7 : 6;
        if (divW == 8u) {
            emitRexIfAny(text_, false, false, false, divisor.enc >= 8,
                         divisor.enc >= 4);
            emitByte(text_, 0xF6);
        } else {
            if (divW == 16u) {
                emitByte(text_, 0x66);
            } else {
                emitRexIfAny(text_, w, false, false, divisor.enc >= 8);
            }
            emitByte(text_, 0xF7);
        }
        emitByte(text_, modrmByte(3, ext, divisor.enc));
        if (instr.op == ir::lir::LOp::DivS) {
            defineLabel(divDoneLabel);
        }
        if (quot.root != raxRoot) {
            // Quotient extraction from al/ax/rax into the result register.
            if (divW == 16u) {
                emitByte(text_, 0x66);
                emitRexIfAny(text_, false, false, false, quot.enc >= 8);
                emitByte(text_, 0x89);
            } else if (divW == 8u) {
                emitRexIfAny(text_, false, false, false, quot.enc >= 8,
                             quot.enc >= 4);
                emitByte(text_, 0x88);
            } else {
                emitRexIfAny(text_, w, false, false, quot.enc >= 8);
                emitByte(text_, 0x89);
            }
            emitByte(text_, modrmByte(3, 0, quot.enc));
        }
        return true;
    }

    bool encodeShift(const FInstr& instr) {
        if (!ensureOperandCount(instr, 3, "shift")) {
            return false;
        }
        GprView dst;
        GprView value;
        if (!gprViewOf(ctx_, instr.operands[0], dst, instr.span, "result") ||
            !gprViewOf(ctx_, instr.operands[1], value, instr.span, "value")) {
            return false;
        }
        if (dst.widthBits != value.widthBits) {
            ctx_.fail(instr.span, "shift operand widths disagree");
            return false;
        }
        // Semantic width (object_model.hpp srcWidthBits): the register views
        // are 64-bit roots; an i32 shift must execute at 32 bits or ShrS
        // sign-fills from bit 63 of the root and the hardware count mask
        // becomes mod-64 instead of the interpreter's mod-32 (the recorded
        // ledger rule: shift counts mask to the value's semantic width).
        // Wave 4: 8/16-bit forms (closing the recorded boundary) — the
        // hardware masks byte/word shift counts mod 32, so the dynamic form
        // adds an explicit and-cl/count-mask to reproduce the interpreter's
        // mod-width rule exactly.
        const std::uint32_t shiftW =
            instr.srcWidthBits != 0u ? instr.srcWidthBits : dst.widthBits;
        if (shiftW != 8u && shiftW != 16u && shiftW != 32u && shiftW != 64u) {
            ctx_.fail(instr.span, "shift of an unsupported operand width");
            return false;
        }
        std::uint32_t ext = 4;
        switch (instr.op) {
            case ir::lir::LOp::Shl: ext = 4; break;
            case ir::lir::LOp::ShrU: ext = 5; break;
            case ir::lir::LOp::ShrS: ext = 7; break;
            default:
                ctx_.fail(instr.span, "shift encoding of a non-shift opcode");
                return false;
        }
        // Destructive prep with the count-preservation order: the value
        // move may target the register holding the dynamic count, so that
        // case saves the count on the stack and pops it into rcx after the
        // move (x86's fixed count register).
        GprView amountReg;
        const FOperand& amount = instr.operands[2];
        const bool amountIsReg =
            amount.kind == FOperand::Kind::PhysReg &&
            gprViewOf(ctx_, amount, amountReg, instr.span, "shift amount");
        if (amount.kind == FOperand::Kind::PhysReg && !amountIsReg) {
            return false;  // the view probe above already reported
        }
        const bool countInDst = amountIsReg && amountReg.root == dst.root;
        const ir::RegisterId rcxRoot = ctx_.machine.registerByName("rcx");
        if (amountIsReg && dst.root == rcxRoot) {
            // Wave 4 (the recorded wave-2 deferred item): the
            // destination-in-rcx dynamic-count shape — `mov ecx, amount`
            // would destroy a value already staged in the destination. Stage
            // the VALUE in a push/pop-borrowed scratch instead (the IntToFp
            // widening's borrower discipline: no call, no frame access
            // inside), stage the count into ecx, shift the scratch, and
            // move the result into the destination.
            GprView scratch;
            if (!borrowScratchGpr(ctx_, dst.root, amountReg.root, scratch,
                                  instr.span)) {
                return false;
            }
            emitRexIfAny(text_, false, false, false, scratch.enc >= 8);
            emitByte(text_,
                     static_cast<std::uint8_t>(0x50u + (scratch.enc & 7u)));
            emitMovGpr(scratch, value);
            if (amountReg.root != rcxRoot) {
                // mov ecx, amount (the count into the fixed register).
                emitRexIfAny(text_, false, amountReg.enc >= 8, false, false);
                emitByte(text_, 0x89);
                emitByte(text_, modrmByte(3, amountReg.enc, 1));
            }
            if (shiftW == 8u || shiftW == 16u) {
                // Narrow counts mask to the semantic width (see the general
                // dynamic form below).
                emitByte(text_, 0x80);
                emitByte(text_, modrmByte(3, 4, 1));
                emitByte(text_, static_cast<std::uint8_t>(shiftW - 1u));
            }
            if (shiftW == 8u) {
                emitRexIfAny(text_, false, false, false, scratch.enc >= 8,
                             scratch.enc >= 4);
                emitByte(text_, 0xD2);
            } else {
                if (shiftW == 16u) {
                    emitByte(text_, 0x66);
                }
                emitRexIfAny(text_, shiftW == 64u, false, false,
                             scratch.enc >= 8);
                emitByte(text_, 0xD3);
            }
            emitByte(text_, modrmByte(3, ext, scratch.enc));
            emitMovGpr(dst, scratch);
            emitRexIfAny(text_, false, false, false, scratch.enc >= 8);
            emitByte(text_,
                     static_cast<std::uint8_t>(0x58u + (scratch.enc & 7u)));
            return true;
        }
        // Prep guard (wave 3): the count staged in the DESTINATION register
        // itself (dst == value == amount) still needs the push/pop staging —
        // otherwise cl is never loaded and D3 reads a stale count. The
        // dst==value mov inside the staging is a harmless no-op.
        if (countInDst || dst.root != value.root) {
            if (countInDst) {
                // push amount (the count), move the value into dst, pop
                // the count into rcx (58 / 5B + 59).
                emitRexIfAny(text_, false, false, false, amountReg.enc >= 8);
                emitByte(text_, 0x50 + (amountReg.enc & 7u));
                emitMovGpr(dst, value);
                emitRexIfAny(text_, true, false, false, false);
                emitByte(text_, 0x59);
            } else {
                emitMovGpr(dst, value);
            }
        }
        if (amount.kind == FOperand::Kind::IntImm) {
            // C1 /ext ib at 32/64; C0 /ext ib at 8; 66 C1 /ext ib at 16. The
            // interpreter masks the count to the operand width (count &
            // (width*8 - 1)); the pre-mask below keeps oversized/negative
            // counts in agreement (a masked 0 count is a legal no-op shift
            // that leaves the staged value, matching the interpreter).
            const std::uint64_t mask =
                static_cast<std::uint64_t>(shiftW) - 1ULL;
            const std::uint64_t count =
                static_cast<std::uint64_t>(amount.intImm) & mask;
            if (shiftW == 8u) {
                emitRexIfAny(text_, false, false, false, dst.enc >= 8,
                             dst.enc >= 4);
                emitByte(text_, 0xC0);
            } else {
                if (shiftW == 16u) {
                    emitByte(text_, 0x66);
                }
                emitRexIfAny(text_, shiftW == 64u, false, false, dst.enc >= 8);
                emitByte(text_, 0xC1);
            }
            emitByte(text_, modrmByte(3, ext, dst.enc));
            emitByte(text_, static_cast<std::uint8_t>(count));
            return true;
        }
        if (amountIsReg) {
            if (countInDst) {
                // The count was popped into rcx by the prep above.
            } else if (amountReg.root != rcxRoot) {
                // mov ecx, amount (32-bit copy; counts are masked to the
                // operand width anyway).
                emitRexIfAny(text_, false, amountReg.enc >= 8, false, false);
                emitByte(text_, 0x89);
                emitByte(text_, modrmByte(3, amountReg.enc, 1));
            }
            if (shiftW == 8u || shiftW == 16u) {
                // Wave 4: byte/word shift counts mask to the semantic width
                // (mod 8/16 — the interpreter's rule); hardware would mask
                // mod 32, so the explicit and cl, mask pins the count.
                emitByte(text_, 0x80);
                emitByte(text_, modrmByte(3, 4, 1));
                emitByte(text_, static_cast<std::uint8_t>(shiftW - 1u));
            }
            // shl/shr/sar r, cl: D3 /ext at 32/64; D2 /ext at 8; 66 D3 /ext
            // at 16 (count implicitly cl).
            if (shiftW == 8u) {
                emitRexIfAny(text_, false, false, false, dst.enc >= 8,
                             dst.enc >= 4);
                emitByte(text_, 0xD2);
            } else {
                if (shiftW == 16u) {
                    emitByte(text_, 0x66);
                }
                emitRexIfAny(text_, shiftW == 64, false, false, dst.enc >= 8);
                emitByte(text_, 0xD3);
            }
            emitByte(text_, modrmByte(3, ext, dst.enc));
            return true;
        }
        ctx_.fail(instr.span, "shift amount must be an immediate or register operand");
        return false;
    }

    bool encodeNegNot(const FInstr& instr, std::uint32_t ext) {
        if (!ensureOperandCount(instr, 2, "Neg/Not")) {
            return false;
        }
        GprView dst;
        GprView src;
        if (!gprViewOf(ctx_, instr.operands[0], dst, instr.span, "result") ||
            !gprViewOf(ctx_, instr.operands[1], src, instr.span, "operand")) {
            return false;
        }
        if (dst.widthBits != src.widthBits) {
            ctx_.fail(instr.span, "Neg/Not operand widths disagree");
            return false;
        }
        if (dst.root != src.root) {
            emitMovGpr(dst, src);
        }
        // F7 /3 (neg) or /2 (not).
        emitRexIfAny(text_, dst.widthBits == 64, false, false, dst.enc >= 8);
        emitByte(text_, 0xF7);
        emitByte(text_, modrmByte(3, ext, dst.enc));
        return true;
    }

    bool encodeBinaryFp(const FInstr& instr) {
        if (!ensureOperandCount(instr, 3, "FP arithmetic")) {
            return false;
        }
        FprView dst;
        FprView lhs;
        FprView rhs;
        if (!fprViewOf(ctx_, instr.operands[0], dst, instr.span, "result") ||
            !fprViewOf(ctx_, instr.operands[1], lhs, instr.span, "lhs") ||
            !fprViewOf(ctx_, instr.operands[2], rhs, instr.span, "rhs")) {
            return false;
        }
        std::uint8_t op = 0x58;
        switch (instr.op) {
            case ir::lir::LOp::FAdd: op = 0x58; break;  // addsd
            case ir::lir::LOp::FSub: op = 0x5C; break;  // subsd
            case ir::lir::LOp::FMul: op = 0x59; break;  // mulsd
            case ir::lir::LOp::FDiv: op = 0x5E; break;  // divsd
            default:
                ctx_.fail(instr.span,
                          "FP arithmetic encoding of a non-FP opcode");
                return false;
        }
        // SSE two-address hazard (dst == rhs): the destructive move
        // dst <- lhs would destroy the RHS. Commutative ops avoid it by
        // swapping the operand roles (dst already holds rhs: op dst, lhs
        // computes rhs OP lhs == lhs OP rhs). The non-commutative FSub/FDiv
        // shapes stage the RHS on the stack while the destructive move
        // runs — sub rsp,8; movsd [rsp],dst; movaps dst,lhs; op dst,[rsp];
        // add rsp,8 (the recorded wave-2 scratch window; the ledger's
        // "eight-byte stack-scratch" decision).
        const bool hazard = dst.enc == rhs.enc && dst.enc != lhs.enc;
        if (hazard) {
            if (instr.op == ir::lir::LOp::FAdd ||
                instr.op == ir::lir::LOp::FMul) {
                // Commutative: swap the operand roles (dst already holds
                // the RHS: op dst, lhs computes rhs OP lhs == lhs OP rhs).
                emitRegRegFpu(0xF2, op, dst.enc, lhs.enc);
                return true;
            }
            // Non-commutative (FSub/FDiv): stage the RHS on the stack
            // while the destructive move runs — sub rsp,8; movsd
            // [rsp],dst; movaps dst,lhs; op dst,[rsp]; add rsp,8. The
            // scratch window contains no call or frame access, so the
            // momentary rsp shift is unobservable; the 16-byte call
            // invariant is not touched inside the window.
            emitRexIfAny(text_, true, false, false, false);
            emitByte(text_, 0x81);  // sub rsp, imm32 (48 81 EC 08)
            emitByte(text_, modrmByte(3, 5, 4));
            emitLE32(text_, 8u);
            emitByte(text_, 0xF2);  // movsd [rsp], dst (F2 0F 11 04 24)
            emitRexIfAny(text_, false, dst.enc >= 8, false, false);
            emitByte(text_, 0x0F);
            emitByte(text_, 0x11);
            emitByte(text_, modrmByte(0, dst.enc, 4));
            emitByte(text_, 0x24);  // SIB: no index, base rsp
            emitRexIfAny(text_, false, dst.enc >= 8, false, lhs.enc >= 8);
            emitByte(text_, 0x0F);  // movaps dst, lhs (0F 28 /r)
            emitByte(text_, 0x28);
            emitByte(text_, modrmByte(3, dst.enc, lhs.enc));
            emitByte(text_, 0xF2);  // subsd/divsd dst, [rsp] (F2 0F op 04 24)
            emitRexIfAny(text_, false, dst.enc >= 8, false, false);
            emitByte(text_, 0x0F);
            emitByte(text_, op);
            emitByte(text_, modrmByte(0, dst.enc, 4));
            emitByte(text_, 0x24);  // SIB: no index, base rsp
            emitRexIfAny(text_, true, false, false, false);
            emitByte(text_, 0x81);  // add rsp, imm32 (48 81 C4 08)
            emitByte(text_, modrmByte(3, 0, 4));
            emitLE32(text_, 8u);
            return true;
        }
        if (dst.enc != lhs.enc) {
            emitMovaps(dst, lhs);
        }
        // F2 0F op /r: reg = destination, rm = rhs.
        emitRegRegFpu(0xF2, op, dst.enc, rhs.enc);
        return true;
    }

    bool encodeCmp(const FInstr& instr) {
        if (!ensureOperandCount(instr, 3, "Cmp")) {
            return false;
        }
        // The Cmp result is always the byte/word materialization target in
        // the GP bank (object_model.hpp; descriptor resultBank GPR).
        GprView result;
        if (!gprViewOf(ctx_, instr.operands[0], result, instr.span, "Cmp result")) {
            return false;
        }
        const FOperand& lhsOp = instr.operands[1];
        const FOperand& rhsOp = instr.operands[2];
        const mir::CmpKind kind = instr.cmpKind;
        const OpdBank lhsBank = bankOf(ctx_, lhsOp);
        const OpdBank rhsBank = bankOf(ctx_, rhsOp);

        if (lhsBank == OpdBank::Gpr && rhsBank == OpdBank::Gpr) {
            GprView lhs;
            GprView rhs;
            if (!gprViewOf(ctx_, lhsOp, lhs, instr.span, "Cmp lhs") ||
                !gprViewOf(ctx_, rhsOp, rhs, instr.span, "Cmp rhs")) {
                return false;
            }
            // Semantic compare width (srcWidthBits): both compared values
            // share the source width (the MIR Cmp is same-typed); a 32-bit
            // compare uses the low dwords so the zero-extended roots are
            // correct inputs for the signed/unsigned relation. Wave 4: the
            // 8/16-bit forms compare the byte/word views (closing the
            // recorded v0.4 boundary) — the relation flags come out of the
            // operand-size compare exactly as the interpreter's
            // width-truncated relation.
            const std::uint32_t cmpW =
                instr.srcWidthBits != 0u ? instr.srcWidthBits : lhs.widthBits;
            if (cmpW != 8u && cmpW != 16u && cmpW != 32u && cmpW != 64u) {
                ctx_.fail(instr.span, "Cmp of an unsupported operand width");
                return false;
            }
            // cmp lhs, rhs with reg = rhs, rm = lhs (the interpreter
            // direction: lhs <rel> rhs). 8-bit: 38 /r (REX forced for
            // spl..dil); 16-bit: 66 39 /r; 32/64: 39 /r with REX.W by width.
            if (cmpW == 8u) {
                emitRexIfAny(text_, false, rhs.enc >= 8, false, lhs.enc >= 8,
                             rhs.enc >= 4 || lhs.enc >= 4);
                emitByte(text_, 0x38);
                emitByte(text_, modrmByte(3, rhs.enc, lhs.enc));
            } else if (cmpW == 16u) {
                emitByte(text_, 0x66);
                emitRexIfAny(text_, false, rhs.enc >= 8, false, lhs.enc >= 8);
                emitByte(text_, 0x39);
                emitByte(text_, modrmByte(3, rhs.enc, lhs.enc));
            } else {
                emitRexIfAny(text_, cmpW == 64u, rhs.enc >= 8, false, lhs.enc >= 8);
                emitByte(text_, 0x39);
                emitByte(text_, modrmByte(3, rhs.enc, lhs.enc));
            }
            // The relation's signedness comes from the compared values'
            // semantic types (v0.4 cmpSigned carried from the front end;
            // the wave-3 interpreter fix for signed operands). Signed:
            // sete/setne/setl/setle/setg/setge; unsigned: setb/setbe/
            // seta/setae (Eq/Ne are shared).
            const bool useSigned = instr.cmpSigned;
            std::uint32_t cc = 0x04;  // sete
            switch (kind) {
                case mir::CmpKind::Eq: cc = 0x04; break;  // sete
                case mir::CmpKind::Ne: cc = 0x05; break;  // setne
                case mir::CmpKind::Lt: cc = useSigned ? 0x0C : 0x02; break;  // setl / setb
                case mir::CmpKind::Le: cc = useSigned ? 0x0E : 0x06; break;  // setle / setbe
                case mir::CmpKind::Gt: cc = useSigned ? 0x0F : 0x07; break;  // setg / seta
                case mir::CmpKind::Ge: cc = useSigned ? 0x0D : 0x03; break;  // setge / setae
            }
            emitSetcc(cc, result.enc);
            emitMovzxByte(result);
            return true;
        }
        if (lhsBank == OpdBank::Fpr && rhsBank == OpdBank::Fpr) {
            FprView fpLhs;
            FprView fpRhs;
            if (!fprViewOf(ctx_, lhsOp, fpLhs, instr.span, "Cmp lhs") ||
                !fprViewOf(ctx_, rhsOp, fpRhs, instr.span, "Cmp rhs")) {
                return false;
            }
            // comisd lhs, rhs: 66 0F 2F /r (reg = lhs, rm = rhs).
            emitRegRegFpu(0x66, 0x2F, fpLhs.enc, fpRhs.enc);
            // NaN/unordered semantics must match the interpreter (C
            // operators on doubles): Gt/Ge are flag-exact with seta/setae
            // (unordered sets CF so both read false); Eq/Ne/Lt/Le take the
            // recorded NaN-guarded sequence below.
            switch (kind) {
                case mir::CmpKind::Gt:
                    emitSetcc(0x07, result.enc);  // seta
                    emitMovzxByte(result);
                    return true;
                case mir::CmpKind::Ge:
                    emitSetcc(0x03, result.enc);  // setae
                    emitMovzxByte(result);
                    return true;
                default:
                    break;
            }
            std::uint32_t cc = 0x04;
            bool nanValue = false;  // unordered result: Eq/Lt/Le -> 0, Ne -> 1
            switch (kind) {
                case mir::CmpKind::Eq: cc = 0x04; nanValue = false; break;  // sete
                case mir::CmpKind::Ne: cc = 0x05; nanValue = true; break;   // setne
                case mir::CmpKind::Lt: cc = 0x02; nanValue = false; break;  // setb
                case mir::CmpKind::Le: cc = 0x06; nanValue = false; break;  // setbe
                default: break;
            }
            const std::uint32_t nanLabel = newLocalLabel();
            const std::uint32_t doneLabel = newLocalLabel();
            // jp Lnan (unordered -> the interpreter's NaN result).
            emitJcc32(nanLabel, 0x0A);
            emitSetcc(cc, result.enc);
            // jmp Ldone
            emitJmp32(doneLabel);
            defineLabel(nanLabel);
            if (nanValue) {
                // mov r8, 1 (B0+rb; REX forced for encodings 4..7).
                emitRexIfAny(text_, false, false, false, result.enc >= 8,
                             result.enc >= 4);
                emitByte(text_, static_cast<std::uint8_t>(0xB0u + (result.enc & 7u)));
                emitByte(text_, 0x01);
            } else {
                // xor r8, r8 (30 /r).
                emitRexIfAny(text_, false, result.enc >= 8, false, result.enc >= 8,
                             result.enc >= 4);
                emitByte(text_, 0x30);
                emitByte(text_, modrmByte(3, result.enc, result.enc));
            }
            defineLabel(doneLabel);
            emitMovzxByte(result);
            return true;
        }
        ctx_.fail(instr.span, "Cmp operands must share one register bank");
        return false;
    }

    bool encodeBr(const FInstr& instr) {
        if (!ensureOperandCount(instr, 1, "Br")) {
            return false;
        }
        const FOperand& target = instr.operands[0];
        if (target.kind != FOperand::Kind::BlockLabel) {
            ctx_.fail(instr.span, "Br target must be a BlockLabel operand");
            return false;
        }
        if (target.blockLabel >= fn_.blockCount) {
            ctx_.fail(instr.span, "Br target block ordinal is out of range");
            return false;
        }
        emitJmp32(target.blockLabel);  // jmp rel32
        return true;
    }

    bool encodeBrCond(const FInstr& instr) {
        // Two forms arrive from machine finalization: the two-operand form
        // [cond, trueLabel] (branch when true, fall through when false) and
        // the three-operand form [cond, trueLabel, falseLabel] (emit both
        // edges explicitly so block layout order cannot change semantics).
        if (instr.operands.size() != 2u && instr.operands.size() != 3u) {
            ctx_.fail(instr.span, "BrCond expects 2 or 3 operands");
            return false;
        }
        GprView cond;
        if (!gprViewOf(ctx_, instr.operands[0], cond, instr.span, "BrCond condition")) {
            return false;
        }
        const FOperand& target = instr.operands[1];
        if (target.kind != FOperand::Kind::BlockLabel) {
            ctx_.fail(instr.span, "BrCond target must be a BlockLabel operand");
            return false;
        }
        if (target.blockLabel >= fn_.blockCount) {
            ctx_.fail(instr.span, "BrCond target block ordinal is out of range");
            return false;
        }
        if (instr.operands.size() == 3u) {
            const FOperand& falseTarget = instr.operands[2];
            if (falseTarget.kind != FOperand::Kind::BlockLabel) {
                ctx_.fail(instr.span,
                          "BrCond false target must be a BlockLabel operand");
                return false;
            }
            if (falseTarget.blockLabel >= fn_.blockCount) {
                ctx_.fail(instr.span,
                          "BrCond false target block ordinal is out of range");
                return false;
            }
        }
        // The condition value is byte-materialized 0/1 by the Cmp
        // convention: test r8, r8 (84 /r on the 8-bit view) + jne rel32
        // (branch when true). REX forced for encodings 4..7 (spl..dil).
        emitRexIfAny(text_, false, cond.enc >= 8, false, cond.enc >= 8, cond.enc >= 4);
        emitByte(text_, 0x84);
        emitByte(text_, modrmByte(3, cond.enc, cond.enc));
        emitJcc32(target.blockLabel, 0x05);  // jne (true edge)
        if (instr.operands.size() == 3u) {
            // Explicit false edge: jmp rel32 (correct for every layout
            // order; the relaxation pass shrinks both edges when in range).
            emitJmp32(instr.operands[2].blockLabel);
        }
        return true;
    }

    bool encodeLoad(const FInstr& instr) {
        if (!ensureOperandCount(instr, 2, "Load")) {
            return false;
        }
        const FOperand& dstOp = instr.operands[0];
        const FOperand& srcOp = instr.operands[1];
        if (srcOp.kind != FOperand::Kind::MemRef) {
            ctx_.fail(instr.span, "Load source must be a MemRef operand");
            return false;
        }
        const FMemRef& mem = srcOp.mem;
        if (mem.accessSize == 0) {
            ctx_.fail(instr.span, "Load needs a nonzero access size");
            return false;
        }
        MemPlan plan;
        if (!planMem(ctx_, mem, instr.span, plan)) {
            return false;
        }
        const OpdBank dstBank = bankOf(ctx_, dstOp);
        GprView dst;
        if (dstBank == OpdBank::Gpr) {
            if (!gprViewOf(ctx_, dstOp, dst, instr.span, "Load result")) {
                return false;
            }
            switch (mem.accessSize) {
                case 1:  // movzx r, byte [mem] (0F B6 /r)
                    emitRexIfAny(text_, dst.widthBits == 64, dst.enc >= 8, plan.rexX,
                                 plan.rexB);
                    emitByte(text_, 0x0F);
                    emitByte(text_, 0xB6);
                    emitMemFields(text_, plan, dst.enc);
                    return true;
                case 2:  // movzx r, word [mem] (0F B7 /r)
                    emitRexIfAny(text_, dst.widthBits == 64, dst.enc >= 8, plan.rexX,
                                 plan.rexB);
                    emitByte(text_, 0x0F);
                    emitByte(text_, 0xB7);
                    emitMemFields(text_, plan, dst.enc);
                    return true;
                case 4:  // mov r32, [mem] (8B /r; zero-extends the root)
                    emitRexIfAny(text_, false, dst.enc >= 8, plan.rexX, plan.rexB);
                    emitByte(text_, 0x8B);
                    emitMemFields(text_, plan, dst.enc);
                    return true;
                case 8:
                    if (dst.widthBits != 64) {
                        ctx_.fail(instr.span,
                                  "8-byte load into a 32-bit view (use Trunc-form input "
                                  "or a 64-bit result)");
                        return false;
                    }
                    emitRexIfAny(text_, true, dst.enc >= 8, plan.rexX, plan.rexB);
                    emitByte(text_, 0x8B);
                    emitMemFields(text_, plan, dst.enc);
                    return true;
                default:
                    ctx_.fail(instr.span, "GPR load access size must be 1, 2, 4 or 8");
                    return false;
            }
        }
        FprView fpDst;
        if (dstBank == OpdBank::Fpr) {
            if (!fprViewOf(ctx_, dstOp, fpDst, instr.span, "Load result")) {
                return false;
            }
            switch (mem.accessSize) {
                case 8:  // movsd xmm, [mem] (F2 0F 10 /r)
                    emitByte(text_, 0xF2);
                    emitRexIfAny(text_, false, fpDst.enc >= 8, plan.rexX, plan.rexB);
                    emitByte(text_, 0x0F);
                    emitByte(text_, 0x10);
                    emitMemFields(text_, plan, fpDst.enc);
                    return true;
                case 4:
                    // f32 boundary (wave 3): the register convention holds
                    // f64, so the load widens exactly like the interpreter's
                    // load — movss xmm, [mem] (raw bits, zero-padded) then
                    // cvtss2sd xmm, xmm (the low 32 bits as f32 -> f64).
                    emitByte(text_, 0xF3);
                    emitRexIfAny(text_, false, fpDst.enc >= 8, plan.rexX, plan.rexB);
                    emitByte(text_, 0x0F);
                    emitByte(text_, 0x10);
                    emitMemFields(text_, plan, fpDst.enc);
                    // cvtss2sd xmm, xmm: F3 0F 5A /r (mod=3, reg=rm=dst).
                    emitByte(text_, 0xF3);
                    emitRexIfAny(text_, false, fpDst.enc >= 8, false, false);
                    emitByte(text_, 0x0F);
                    emitByte(text_, 0x5A);
                    emitByte(text_, modrmByte(3, fpDst.enc, fpDst.enc));
                    return true;
                default:
                    ctx_.fail(instr.span, "XMM load access size must be 4 or 8");
                    return false;
            }
        }
        ctx_.fail(instr.span, "Load result must be a GPR or an XMM register");
        return false;
    }

    bool encodeStore(const FInstr& instr) {
        if (!ensureOperandCount(instr, 2, "Store")) {
            return false;
        }
        const FOperand& valueOp = instr.operands[0];
        const FOperand& memOp = instr.operands[1];
        if (memOp.kind != FOperand::Kind::MemRef) {
            ctx_.fail(instr.span, "Store target must be a MemRef operand");
            return false;
        }
        const FMemRef& mem = memOp.mem;
        if (mem.accessSize == 0) {
            ctx_.fail(instr.span, "Store needs a nonzero access size");
            return false;
        }
        MemPlan plan;
        if (!planMem(ctx_, mem, instr.span, plan)) {
            return false;
        }
        const OpdBank valueBank = bankOf(ctx_, valueOp);
        GprView value;
        if (valueBank == OpdBank::Gpr) {
            if (!gprViewOf(ctx_, valueOp, value, instr.span, "Store value")) {
                return false;
            }
            switch (mem.accessSize) {
                case 1:  // mov byte [mem], r8 (88 /r; REX forced for 4..7)
                    emitRexIfAny(text_, false, value.enc >= 8, plan.rexX, plan.rexB,
                                 value.enc >= 4);
                    emitByte(text_, 0x88);
                    emitMemFields(text_, plan, value.enc);
                    return true;
                case 2:  // mov word [mem], r16 (66 89 /r)
                    emitByte(text_, 0x66);
                    emitRexIfAny(text_, false, value.enc >= 8, plan.rexX, plan.rexB);
                    emitByte(text_, 0x89);
                    emitMemFields(text_, plan, value.enc);
                    return true;
                case 4:  // mov dword [mem], r32 (89 /r; stores the low 32)
                    emitRexIfAny(text_, false, value.enc >= 8, plan.rexX, plan.rexB);
                    emitByte(text_, 0x89);
                    emitMemFields(text_, plan, value.enc);
                    return true;
                case 8:
                    if (value.widthBits != 64) {
                        ctx_.fail(instr.span,
                                  "8-byte store from a 32-bit view register");
                        return false;
                    }
                    emitRexIfAny(text_, true, value.enc >= 8, plan.rexX, plan.rexB);
                    emitByte(text_, 0x89);
                    emitMemFields(text_, plan, value.enc);
                    return true;
                default:
                    ctx_.fail(instr.span, "GPR store access size must be 1, 2, 4 or 8");
                    return false;
            }
        }
        FprView fpValue;
        if (valueBank == OpdBank::Fpr) {
            if (!fprViewOf(ctx_, valueOp, fpValue, instr.span, "Store value")) {
                return false;
            }
            switch (mem.accessSize) {
                case 8:  // movsd [mem], xmm (F2 0F 11 /r)
                    emitByte(text_, 0xF2);
                    emitRexIfAny(text_, false, fpValue.enc >= 8, plan.rexX, plan.rexB);
                    emitByte(text_, 0x0F);
                    emitByte(text_, 0x11);
                    emitMemFields(text_, plan, fpValue.enc);
                    return true;
                case 4:
                    // f32 boundary (wave 3): round once to f32 (cvtsd2ss in
                    // place), write the low 4 bytes, restore the value's f64
                    // bits. The conversion runs through an 8-byte stack
                    // window (the FSub/FDiv scratch discipline: no call or
                    // frame access inside; the 16-byte call boundary is
                    // untouched outside the window).
                    emitRexIfAny(text_, true, false, false, false);
                    emitByte(text_, 0x81);  // sub rsp, 8 (48 81 EC 08)
                    emitByte(text_, modrmByte(3, 5, 4));
                    emitLE32(text_, 8u);
                    // movsd [rsp], xmm: save the f64 bits (F2 0F 11 04 24).
                    emitByte(text_, 0xF2);
                    emitRexIfAny(text_, false, fpValue.enc >= 8, false, false);
                    emitByte(text_, 0x0F);
                    emitByte(text_, 0x11);
                    emitByte(text_, modrmByte(0, fpValue.enc, 4));
                    emitByte(text_, 0x24);  // SIB: no index, base rsp
                    // cvtsd2ss xmm, xmm: F2 0F 5A /r — round once (low 32).
                    emitByte(text_, 0xF2);
                    emitRexIfAny(text_, false, fpValue.enc >= 8, false, false);
                    emitByte(text_, 0x0F);
                    emitByte(text_, 0x5A);
                    emitByte(text_, modrmByte(3, fpValue.enc, fpValue.enc));
                    // movss [mem], xmm: F3 0F 11 /r (the 4 bytes).
                    emitByte(text_, 0xF3);
                    emitRexIfAny(text_, false, fpValue.enc >= 8, plan.rexX, plan.rexB);
                    emitByte(text_, 0x0F);
                    emitByte(text_, 0x11);
                    emitMemFields(text_, plan, fpValue.enc);
                    // movsd xmm, [rsp]: restore the f64 value (F2 0F 10 04 24).
                    emitByte(text_, 0xF2);
                    emitRexIfAny(text_, false, fpValue.enc >= 8, false, false);
                    emitByte(text_, 0x0F);
                    emitByte(text_, 0x10);
                    emitByte(text_, modrmByte(0, fpValue.enc, 4));
                    emitByte(text_, 0x24);  // SIB: no index, base rsp
                    emitRexIfAny(text_, true, false, false, false);
                    emitByte(text_, 0x81);  // add rsp, 8 (48 81 C4 08)
                    emitByte(text_, modrmByte(3, 0, 4));
                    emitLE32(text_, 8u);
                    return true;
                default:
                    ctx_.fail(instr.span, "XMM store access size must be 4 or 8");
                    return false;
            }
        }
        ctx_.fail(instr.span, "Store value must be a GPR or an XMM register");
        return false;
    }

    bool encodeCall(const FInstr& instr) {
        if (instr.calleeSymbol == FInstr::kIndirectCall) {
            if (instr.operands.empty()) {
                ctx_.fail(instr.span, "indirect Call needs a target register operand");
                return false;
            }
            GprView target;
            if (!gprViewOf(ctx_, instr.operands[0], target, instr.span,
                           "Call target")) {
                return false;
            }
            // call r64: FF /2 (64-bit operand size is the default, no REX.W).
            emitRexIfAny(text_, false, false, false, target.enc >= 8);
            emitByte(text_, 0xFF);
            emitByte(text_, modrmByte(3, 2, target.enc));
            return true;
        }
        if (static_cast<std::size_t>(instr.calleeSymbol) >= fm_.symbols.size()) {
            ctx_.fail(instr.span, "Call callee symbol index is out of range");
            return false;
        }
        // call rel32 (E8) with a PltRel32 relocation at the displacement
        // field; valid for defined and external symbols under the recorded
        // static non-PIE model. stackArgBytes was already reserved by
        // finalization's fixed frame: no rsp adjustment is emitted here.
        emitByte(text_, 0xE8);
        const std::uint64_t dispPos = static_cast<std::uint64_t>(text_.size());
        emitLE32(text_, 0);
        relocs_.push_back(ObjReloc{ObjSection::Text, dispPos, instr.calleeSymbol,
                                   ObjRelocKind::PltRel32, -4});
        return true;
    }

    bool encodeAddrMaterialize(const FInstr& instr) {
        if (!ensureOperandCount(instr, 2, "FnAddr/GlobalAddr")) {
            return false;
        }
        GprView dst;
        if (!gprViewOf(ctx_, instr.operands[0], dst, instr.span, "address result")) {
            return false;
        }
        if (dst.widthBits != 64) {
            ctx_.fail(instr.span, "FnAddr/GlobalAddr result must be a 64-bit register");
            return false;
        }
        const FOperand& symbol = instr.operands[1];
        if (symbol.kind != FOperand::Kind::SymbolRef) {
            ctx_.fail(instr.span, "FnAddr/GlobalAddr needs a SymbolRef operand");
            return false;
        }
        if (static_cast<std::size_t>(symbol.symbolIndex) >= fm_.symbols.size()) {
            ctx_.fail(instr.span, "FnAddr/GlobalAddr symbol index is out of range");
            return false;
        }
        // movabs r64, 0 + Abs64 relocation at the imm64 field.
        emitRexIfAny(text_, true, false, false, dst.enc >= 8);
        emitByte(text_, static_cast<std::uint8_t>(0xB8u + (dst.enc & 7u)));
        const std::uint64_t dispPos = static_cast<std::uint64_t>(text_.size());
        emitLE64(text_, 0);
        relocs_.push_back(ObjReloc{ObjSection::Text, dispPos, symbol.symbolIndex,
                                   ObjRelocKind::Abs64, 0});
        return true;
    }

    bool encodeSext(const FInstr& instr) {
        if (!ensureOperandCount(instr, 2, "Sext")) {
            return false;
        }
        GprView dst;
        GprView src;
        if (!gprViewOf(ctx_, instr.operands[0], dst, instr.span, "Sext result") ||
            !gprViewOf(ctx_, instr.operands[1], src, instr.span, "Sext source")) {
            return false;
        }
        // Widths come from the finalized cast widths (object_model.hpp
        // srcWidthBits/dstWidthBits; register roots carry no width).
        const std::uint32_t srcW = instr.srcWidthBits != 0u
                                       ? instr.srcWidthBits
                                       : src.widthBits;
        const std::uint32_t dstW = instr.dstWidthBits != 0u
                                       ? instr.dstWidthBits
                                       : dst.widthBits;
        if (dstW <= srcW) {
            ctx_.fail(instr.span, "Sext is a widening (dst width must exceed src)");
            return false;
        }
        if (srcW == 32u && dstW == 64u) {
            // movsxd r64, r/m32: 63 /r.
            emitRexIfAny(text_, true, dst.enc >= 8, false, src.enc >= 8);
            emitByte(text_, 0x63);
            emitByte(text_, modrmByte(3, dst.enc, src.enc));
            return true;
        }
        if (srcW == 8u || srcW == 16u) {
            // movsx r, r/m8 (0F BE) or r/m16 (0F BF); REX.W widens to 64.
            // Byte sources in encodings 4..7 REQUIRE the REX force
            // (spl/bpl/sil/dil vs ah/ch/dh/bh — the file-wide rule).
            emitRexIfAny(text_, dstW == 64u, dst.enc >= 8, false,
                         src.enc >= 8, srcW == 8u && src.enc >= 4);
            emitByte(text_, 0x0F);
            emitByte(text_, srcW == 8u ? 0xBE : 0xBF);
            emitByte(text_, modrmByte(3, dst.enc, src.enc));
            return true;
        }
        ctx_.fail(instr.span, "Sext of an unsupported width pair");
        return false;
    }

    bool encodeZext(const FInstr& instr) {
        if (!ensureOperandCount(instr, 2, "Zext")) {
            return false;
        }
        GprView dst;
        GprView src;
        if (!gprViewOf(ctx_, instr.operands[0], dst, instr.span, "Zext result") ||
            !gprViewOf(ctx_, instr.operands[1], src, instr.span, "Zext source")) {
            return false;
        }
        const std::uint32_t srcW = instr.srcWidthBits != 0u
                                       ? instr.srcWidthBits
                                       : src.widthBits;
        const std::uint32_t dstW = instr.dstWidthBits != 0u
                                       ? instr.dstWidthBits
                                       : dst.widthBits;
        if (dstW <= srcW) {
            ctx_.fail(instr.span, "Zext is a widening (dst width must exceed src)");
            return false;
        }
        if (srcW == 32u) {
            // Plain 32-bit mov into the destination's 32-bit view (x86
            // writes zero-extend into the root): 89 /r reg = src, rm = dst.
            emitRexIfAny(text_, false, src.enc >= 8, false, dst.enc >= 8);
            emitByte(text_, 0x89);
            emitByte(text_, modrmByte(3, src.enc, dst.enc));
            return true;
        }
        if (srcW == 8u || srcW == 16u) {
            // movzx r, r/m8 (0F B6) or r/m16 (0F B7); REX.W widens to 64.
            // Byte sources in encodings 4..7 REQUIRE the REX force
            // (spl/bpl/sil/dil vs ah/ch/dh/bh — the file-wide rule).
            emitRexIfAny(text_, dstW == 64u, dst.enc >= 8, false,
                         src.enc >= 8, srcW == 8u && src.enc >= 4);
            emitByte(text_, 0x0F);
            emitByte(text_, srcW == 8u ? 0xB6 : 0xB7);
            emitByte(text_, modrmByte(3, dst.enc, src.enc));
            return true;
        }
        ctx_.fail(instr.span, "Zext of an unsupported width pair");
        return false;
    }

    bool encodeTrunc(const FInstr& instr) {
        if (!ensureOperandCount(instr, 2, "Trunc")) {
            return false;
        }
        GprView dst;
        GprView src;
        if (!gprViewOf(ctx_, instr.operands[0], dst, instr.span, "Trunc result") ||
            !gprViewOf(ctx_, instr.operands[1], src, instr.span, "Trunc source")) {
            return false;
        }
        const std::uint32_t srcW = instr.srcWidthBits != 0u
                                       ? instr.srcWidthBits
                                       : src.widthBits;
        const std::uint32_t dstW = instr.dstWidthBits != 0u
                                       ? instr.dstWidthBits
                                       : dst.widthBits;
        if (dstW >= srcW) {
            ctx_.fail(instr.span, "Trunc is a narrowing (dst width must be below src)");
            return false;
        }
        // Plain mov at the narrow width: the write discards the high part
        // and zero-extends the root — the IR's Trunc semantics. Word moves
        // take the 0x66 operand-size prefix; byte moves use the 8-bit form
        // (a REX is forced for byte encodings 4..7: spl/bpl/sil/dil).
        if (dstW == 32u) {
            emitRexIfAny(text_, false, src.enc >= 8, false, dst.enc >= 8);
            emitByte(text_, 0x89);
            emitByte(text_, modrmByte(3, src.enc, dst.enc));
            return true;
        }
        if (dstW == 16u) {
            emitByte(text_, 0x66);
            emitRexIfAny(text_, false, src.enc >= 8, false, dst.enc >= 8);
            emitByte(text_, 0x89);
            emitByte(text_, modrmByte(3, src.enc, dst.enc));
            return true;
        }
        if (dstW == 8u) {
            emitRexIfAny(text_, false, src.enc >= 8, false, dst.enc >= 8,
                         src.enc >= 4 || dst.enc >= 4);
            emitByte(text_, 0x88);
            emitByte(text_, modrmByte(3, src.enc, dst.enc));
            return true;
        }
        ctx_.fail(instr.span, "Trunc to an unsupported width");
        return false;
    }

    // FpExt (f32 -> f64): under the f64-register convention (wave 3) the
    // source's register already holds the exact double of its f32 value
    // (loads widen at the memory boundary), so the widening is the
    // identity copy movaps dst, src (0F 28 /r).
    bool encodeFpExt(const FInstr& instr) {
        if (!ensureOperandCount(instr, 2, "FpExt")) {
            return false;
        }
        FprView dst;
        FprView src;
        if (!fprViewOf(ctx_, instr.operands[0], dst, instr.span, "result") ||
            !fprViewOf(ctx_, instr.operands[1], src, instr.span, "source")) {
            return false;
        }
        emitMovaps(dst, src);
        return true;
    }

    // FpTrunc (f64 -> f32): round once (cvtsd2ss, F2 0F 5A) and re-widen
    // exactly (cvtss2sd, F3 0F 5A) so the f32-typed destination register
    // holds the double of its ROUNDED value — the interpreter's
    // round-once convention (both steps are exact: the f32 value widens
    // back without loss).
    bool encodeFpTrunc(const FInstr& instr) {
        if (!ensureOperandCount(instr, 2, "FpTrunc")) {
            return false;
        }
        FprView dst;
        FprView src;
        if (!fprViewOf(ctx_, instr.operands[0], dst, instr.span, "result") ||
            !fprViewOf(ctx_, instr.operands[1], src, instr.span, "source")) {
            return false;
        }
        emitRegRegFpu(0xF2, 0x5A, dst.enc, src.enc);  // cvtsd2ss dst, src
        emitRegRegFpu(0xF3, 0x5A, dst.enc, dst.enc);  // cvtss2sd dst, dst
        return true;
    }

    bool encodeIntToFp(const FInstr& instr) {
        if (!ensureOperandCount(instr, 2, "IntToFp")) {
            return false;
        }
        FprView dst;
        GprView src;
        if (!fprViewOf(ctx_, instr.operands[0], dst, instr.span, "IntToFp result") ||
            !gprViewOf(ctx_, instr.operands[1], src, instr.span, "IntToFp source")) {
            return false;
        }
        // cvtsi2sd xmm, r/m (F2 0F 2A /r), signed conversion at the
        // SEMANTIC source width (srcWidthBits): an i32 source converts its
        // 32-bit value (the interpreter semantics); the register root alone
        // is 64-bit and would convert zero-extended garbage as u64.
        const std::uint32_t cvtW =
            instr.srcWidthBits != 0u ? instr.srcWidthBits : src.widthBits;
        if (cvtW != 8u && cvtW != 16u && cvtW != 32u && cvtW != 64u) {
            ctx_.fail(instr.span, "IntToFp of an unsupported operand width");
            return false;
        }
        // Wave 4: the 8/16-bit sources (closing the recorded boundary) —
        // the register's upper view bits are unspecified for byte/word
        // values, so the value is first widened to a full e32 in a
        // push/pop-borrowed scratch register (movsx/movzx), and the e32
        // conversion is then exact for BOTH signednesses: a zero-extended
        // 8/16-bit value is a positive e32, and a sign-extended one carries
        // its exact 32-bit value. The source register is never modified.
        // Wave 5: cvtPrefix selects the target precision — F2 (cvtsi2sd,
        // f64 target) or F3 (cvtsi2ss, f32 target; the |e32 view| <= 2^16
        // value is exact in f32 as well, so the widened conversion is
        // single-rounding for both signednesses either way).
        const std::uint8_t cvtPrefix = instr.dstF32 ? 0xF3u : 0xF2u;
        if (cvtW == 8u || cvtW == 16u) {
            GprView scratch;
            if (!borrowScratchGpr(ctx_, src.root, ir::RegisterId::Invalid,
                                  scratch, instr.span)) {
                return false;
            }
            // push scratch (50+rd; REX.B for encodings 8..15).
            emitRexIfAny(text_, false, false, false, scratch.enc >= 8);
            emitByte(text_, static_cast<std::uint8_t>(0x50u + (scratch.enc & 7u)));
            // movsx e32, r8/r16 (0F BE/BF /r) or movzx (0F B6/B7 /r);
            // REX.R for the scratch encoding, REX.B for the source, REX
            // forced for BYTE sources in spl..dil.
            const std::uint8_t widenOp = instr.srcUnsigned
                ? (cvtW == 8u ? 0xB6u : 0xB7u)
                : (cvtW == 8u ? 0xBEu : 0xBFu);
            emitRexIfAny(text_, false, scratch.enc >= 8, false, src.enc >= 8,
                         cvtW == 8u && src.enc >= 4);
            emitByte(text_, 0x0F);
            emitByte(text_, widenOp);
            emitByte(text_, modrmByte(3, scratch.enc, src.enc));
            // cvtsi2sd/cvtsi2ss dst, e32 (F2/F3 0F 2A /r, no REX.W — the
            // e32 view). Wave 5: an f32 target must then WIDEN the f32
            // to the register convention's f64 payload (cvtss2sd dst, dst
            // — cvtsi2ss writes only the destination's low 32 bits).
            emitByte(text_, cvtPrefix);
            emitRexIfAny(text_, false, dst.enc >= 8, false, false);
            emitByte(text_, 0x0F);
            emitByte(text_, 0x2A);
            emitByte(text_, modrmByte(3, dst.enc, scratch.enc));
            if (instr.dstF32) {
                emitByte(text_, 0xF3);
                emitRexIfAny(text_, false, dst.enc >= 8, false, dst.enc >= 8);
                emitByte(text_, 0x0F);
                emitByte(text_, 0x5A);
                emitByte(text_, modrmByte(3, dst.enc, dst.enc));
            }
            // pop scratch (58+rd).
            emitRexIfAny(text_, false, false, false, scratch.enc >= 8);
            emitByte(text_, static_cast<std::uint8_t>(0x58u + (scratch.enc & 7u)));
            return true;
        }
        // Wave 5: the f32 target converts at f32 precision on every path
        // (single rounding — the interpreter's DIRECT int -> f32 rule).
        if (instr.dstF32) {
            return encodeIntToF32Target(instr, dst, src, cvtW);
        }
        if (instr.srcUnsigned && cvtW == 64u) {
            // Wave 4: exact unsigned u64 -> f64 (closes the recorded gap).
            // Split x = hi·2^32 + lo with hi/lo the 32-bit halves; each
            // half is exactly representable (< 2^32), hi·2^32 is an exact
            // power-of-two scaling, and the final addsd performs the ONE
            // rounding of the exact sum — bit-identical to the interpreter's
            // static_cast<double>(u64) (and to C++). The 16-byte stack-scratch
            // window follows the recorded FSub/FDiv discipline (no call, no
            // frame access inside; 16-byte alignment preserved; the source
            // register is never modified):
            //   sub rsp,16; mov [rsp],src; mov [rsp+8],src
            //   shr qword [rsp],32        -> slot A = hi
            //   mov dword [rsp+12],0      -> slot B = lo (zero-extended)
            //   cvtsi2sd dst,[rsp]        -> d_hi (exact)
            //   mulsd dst,[rip+2^32]      -> d_hi·2^32 (exact)
            //   movsd [rsp],dst           -> keep it in slot A
            //   cvtsi2sd dst,[rsp+8]      -> d_lo (exact)
            //   addsd dst,[rsp]            -> the single rounding
            //   add rsp,16
            // Stack offsets are window-relative ([rsp] forms), so no frame
            // object can be named inside the window.
            emitRexIfAny(text_, true, false, false, false);
            emitByte(text_, 0x81);  // sub rsp, 16
            emitByte(text_, modrmByte(3, 5, 4));
            emitLE32(text_, 16u);
            // mov [rsp], src and mov [rsp+8], src (89 /r, mod=00/01 rm=100
            // + SIB base rsp). The SOURCE is the ModRM reg field — REX.R
            // extends it (REX.B must stay clear: it would flip the SIB base
            // rsp to r12); wave-5 audit of the r8+ source case.
            emitRexIfAny(text_, true, src.enc >= 8, false, false);
            emitByte(text_, 0x89);
            emitByte(text_, modrmByte(0, src.enc, 4));
            emitByte(text_, 0x24);
            emitRexIfAny(text_, true, src.enc >= 8, false, false);
            emitByte(text_, 0x89);
            emitByte(text_, modrmByte(1, src.enc, 4));
            emitByte(text_, 0x24);
            emitByte(text_, 8u);  // disp8 = 8
            // shr qword [rsp], 32 (C1 /5 ib — SHR is /5, SHL is /4).
            emitRexIfAny(text_, true, false, false, false);
            emitByte(text_, 0xC1);
            emitByte(text_, modrmByte(0, 5, 4));
            emitByte(text_, 0x24);
            emitByte(text_, 32u);
            // mov dword [rsp+12], 0 (C7 /0 id) zeroes slot B's high dword.
            emitByte(text_, 0xC7);
            emitByte(text_, modrmByte(1, 0, 4));
            emitByte(text_, 0x24);
            emitByte(text_, 12u);
            emitLE32(text_, 0u);
            // cvtsi2sd dst, qword [rsp] (F2 REX.W 0F 2A /r, r/m64).
            emitByte(text_, 0xF2);
            emitRexIfAny(text_, true, dst.enc >= 8, false, false);
            emitByte(text_, 0x0F);
            emitByte(text_, 0x2A);
            emitByte(text_, modrmByte(0, dst.enc, 4));
            emitByte(text_, 0x24);
            // mulsd dst, [rip + 2^32] (exact scaling).
            if (!emitFpConstMemoryOp(0x59, dst, 4294967296.0)) {
                return false;
            }
            // movsd [rsp], dst (F2 0F 11 /r m64).
            emitByte(text_, 0xF2);
            emitRexIfAny(text_, false, dst.enc >= 8, false, false);
            emitByte(text_, 0x0F);
            emitByte(text_, 0x11);
            emitByte(text_, modrmByte(0, dst.enc, 4));
            emitByte(text_, 0x24);
            // cvtsi2sd dst, qword [rsp+8] (d_lo).
            emitByte(text_, 0xF2);
            emitRexIfAny(text_, true, dst.enc >= 8, false, false);
            emitByte(text_, 0x0F);
            emitByte(text_, 0x2A);
            emitByte(text_, modrmByte(1, dst.enc, 4));
            emitByte(text_, 0x24);
            emitByte(text_, 8u);
            // addsd dst, [rsp] — the single rounding of x.
            emitByte(text_, 0xF2);
            emitRexIfAny(text_, false, dst.enc >= 8, false, false);
            emitByte(text_, 0x0F);
            emitByte(text_, 0x58);
            emitByte(text_, modrmByte(0, dst.enc, 4));
            emitByte(text_, 0x24);
            // add rsp, 16.
            emitRexIfAny(text_, true, false, false, false);
            emitByte(text_, 0x81);
            emitByte(text_, modrmByte(3, 0, 4));
            emitLE32(text_, 16u);
            return true;
        }
        if (!instr.srcUnsigned) {
            emitByte(text_, 0xF2);
            emitRexIfAny(text_, cvtW == 64u, dst.enc >= 8, false, src.enc >= 8);
            emitByte(text_, 0x0F);
            emitByte(text_, 0x2A);
            emitByte(text_, modrmByte(3, dst.enc, src.enc));
            return true;
        }
        // Unsigned u32 (wave 3), exact for every value: convert the low
        // dword as signed (cvtsi2sd e32 — values with bit 31 set convert
        // to v - 2^32 exactly), then add 2^32 from a rodata constant when
        // bit 31 was set (the sum is exact: both steps are representable).
        // test e32, e32 (85 /r; SF mirrors bit 31 of the value).
        emitByte(text_, 0xF2);
        emitRexIfAny(text_, false, dst.enc >= 8, false, src.enc >= 8);
        emitByte(text_, 0x0F);
        emitByte(text_, 0x2A);
        emitByte(text_, modrmByte(3, dst.enc, src.enc));
        emitRexIfAny(text_, false, src.enc >= 8, false, src.enc >= 8);
        emitByte(text_, 0x85);
        emitByte(text_, modrmByte(3, src.enc, src.enc));
        const std::uint32_t nonnegLabel = newLocalLabel();
        // jns Lnonneg: bit 31 clear — the signed conversion is already
        // the exact value.
        emitJcc32(nonnegLabel, 0x09);
        // addsd dst, [rip + .fpconst 2^32]: F2 0F 58 /r mod=00 rm=101.
        if (!emitFpConstMemoryOp(0x58, dst, 4294967296.0)) {
            return false;
        }
        defineLabel(nonnegLabel);
        return true;
    }

    // Wave 5: the f32 IntToFp target — single rounding on every path,
    // matching the interpreter's DIRECT int -> f32 conversion exactly (the
    // f64 payload route rounds twice for |x| > 2^53; the recorded
    // counterexamples: i64 0x00400000BFFFFFFE and u64 0x8000017FFFFFFC00
    // both give ...001 direct vs ...002 through f64).
    //
    // - signed 32: cvtsi2ss e32 — one instruction, one rounding.
    // - unsigned 32: mov e32 (the 32-bit move zero-extends the root) +
    //   cvtsi2ss r64 — the u32 value converted with one rounding (the
    //   f64-style e32+fixup route would double-round for u32 > 2^24).
    // - signed 64: cvtsi2ss r64 — one instruction, one rounding
    //   (negatives included: rounding is sign-symmetric).
    // - unsigned 64: bt src, 63; the top-bit-clear case converts directly
    //   (cvtsi2ss r64 of the nonneg value, one rounding). The top-bit-set
    //   case computes the correctly rounded f32 BITS with an exact
    //   integer-grid sequence: y = x - 2^63, q = y >> 40, tie = bit 39 of
    //   y, sticky = bits 0..38 of y, round-half-even on the 2^40 grid (the
    //   f32 spacing of the [2^63, 2^64) binade; x > 2^64 - 2^39 rolls
    //   over to the exactly representable 2^64):
    //     or e32, 0x5F000000 composes the bits — exponent field 190 (e=63)
    //     with the mantissa OR'd in, and q = 2^23 ORs bit 23 into the
    //     exponent field: 0x5F800000, the 2^64 rollover, exactly.
    //   The result payload is movd + cvtss2sd (the widened f32, matching
    //   the f64-register convention so downstream FpTrunc/stores are
    //   idempotent). The push/pop window and the internal branches are
    //   both sequence-local: every internal path sees the same shifted
    //   rsp (the jnc skips the window entirely), no frame access or call
    //   inside, and every displacement is a fixed local-label fixup that
    //   the shared relaxation pass shrinks.
    bool encodeIntToF32Target(const FInstr& instr, const FprView& dst,
                              const GprView& src, std::uint32_t cvtW) {
        if (cvtW == 32u) {
            if (!instr.srcUnsigned) {
                // cvtsi2ss dst, e32 (F3 0F 2A /r, no REX.W) + cvtss2sd
                // dst, dst — the f32 result widened to the register
                // convention's f64 payload (cvtsi2ss writes only the low
                // 32 bits of the destination).
                emitByte(text_, 0xF3);
                emitRexIfAny(text_, false, dst.enc >= 8, false, src.enc >= 8);
                emitByte(text_, 0x0F);
                emitByte(text_, 0x2A);
                emitByte(text_, modrmByte(3, dst.enc, src.enc));
                emitByte(text_, 0xF3);
                emitRexIfAny(text_, false, dst.enc >= 8, false, dst.enc >= 8);
                emitByte(text_, 0x0F);
                emitByte(text_, 0x5A);
                emitByte(text_, modrmByte(3, dst.enc, dst.enc));
                return true;
            }
            // Unsigned u32: zero-extend through a saved scratch, then the
            // 64-bit view converts the exact u32 with one rounding.
            GprView scratch;
            if (!borrowScratchGpr(ctx_, src.root, ir::RegisterId::Invalid, scratch,
                                 instr.span)) {
                return false;
            }
            emitRexIfAny(text_, false, false, false, scratch.enc >= 8);
            emitByte(text_, static_cast<std::uint8_t>(0x50u + (scratch.enc & 7u)));
            // mov scratch(e32), src(e32) (8B /r — zero-extends the root).
            emitRexIfAny(text_, false, scratch.enc >= 8, false, src.enc >= 8);
            emitByte(text_, 0x8B);
            emitByte(text_, modrmByte(3, scratch.enc, src.enc));
            // cvtsi2ss dst, scratch r64 (F3 REX.W 0F 2A /r) + cvtss2sd
            // dst, dst (the widened payload — see the signed path).
            emitByte(text_, 0xF3);
            emitRexIfAny(text_, true, dst.enc >= 8, false, scratch.enc >= 8);
            emitByte(text_, 0x0F);
            emitByte(text_, 0x2A);
            emitByte(text_, modrmByte(3, dst.enc, scratch.enc));
            emitByte(text_, 0xF3);
            emitRexIfAny(text_, false, dst.enc >= 8, false, dst.enc >= 8);
            emitByte(text_, 0x0F);
            emitByte(text_, 0x5A);
            emitByte(text_, modrmByte(3, dst.enc, dst.enc));
            emitRexIfAny(text_, false, false, false, scratch.enc >= 8);
            emitByte(text_, static_cast<std::uint8_t>(0x58u + (scratch.enc & 7u)));
            return true;
        }
        if (cvtW != 64u) {
            // The 8/16-bit widths were dispatched to the shared body in
            // the caller; anything else is unencodable. Fail closed.
            ctx_.fail(instr.span, "IntToFp f32 target of an unsupported operand width");
            return false;
        }
        if (!instr.srcUnsigned) {
            // cvtsi2ss dst, r64 (F3 REX.W 0F 2A /r) — signed i64, one
            // rounding, negatives included; cvtss2sd widens the payload.
            emitByte(text_, 0xF3);
            emitRexIfAny(text_, true, dst.enc >= 8, false, src.enc >= 8);
            emitByte(text_, 0x0F);
            emitByte(text_, 0x2A);
            emitByte(text_, modrmByte(3, dst.enc, src.enc));
            emitByte(text_, 0xF3);
            emitRexIfAny(text_, false, dst.enc >= 8, false, dst.enc >= 8);
            emitByte(text_, 0x0F);
            emitByte(text_, 0x5A);
            emitByte(text_, modrmByte(3, dst.enc, dst.enc));
            return true;
        }
        // Unsigned u64 -> f32: bt r/m64, imm8 (REX.W 0F BA /4 ib) —
        // CF = bit 63 of the value; jnc takes the direct conversion.
        emitRexIfAny(text_, true, false, false, src.enc >= 8);
        emitByte(text_, 0x0F);
        emitByte(text_, 0xBA);
        emitByte(text_, modrmByte(3, 4, src.enc));
        emitByte(text_, 63u);
        const std::uint32_t lowLabel = newLocalLabel();
        emitJcc32(lowLabel, 0x03);  // jnc Llow (top bit clear)
        // --- top bit set: the exact grid sequence ---
        GprView s1;
        GprView s2;
        if (!borrowScratchGpr(ctx_, src.root, ir::RegisterId::Invalid, s1,
                              instr.span) ||
            !borrowScratchGpr(ctx_, src.root, s1.root, s2, instr.span)) {
            return false;
        }
        // push s1; push s2.
        emitRexIfAny(text_, false, false, false, s1.enc >= 8);
        emitByte(text_, static_cast<std::uint8_t>(0x50u + (s1.enc & 7u)));
        emitRexIfAny(text_, false, false, false, s2.enc >= 8);
        emitByte(text_, static_cast<std::uint8_t>(0x50u + (s2.enc & 7u)));
        // movabs s1, 2^63 (REX.W B8+rd imm64).
        emitRexIfAny(text_, true, false, false, s1.enc >= 8);
        emitByte(text_, static_cast<std::uint8_t>(0xB8u + (s1.enc & 7u)));
        emitLE64(text_, 0x8000000000000000ULL);
        // mov s2, src (89 /r — reg = src, rm = s2).
        emitRexIfAny(text_, true, src.enc >= 8, false, s2.enc >= 8);
        emitByte(text_, 0x89);
        emitByte(text_, modrmByte(3, src.enc, s2.enc));
        // xor s2, s1 (31 /r — reg = s1, rm = s2): y = x ^ 2^63 = x - 2^63.
        emitRexIfAny(text_, true, s1.enc >= 8, false, s2.enc >= 8);
        emitByte(text_, 0x31);
        emitByte(text_, modrmByte(3, s1.enc, s2.enc));
        // mov s1, s2 (89 /r — reg = s2, rm = s1).
        emitRexIfAny(text_, true, s2.enc >= 8, false, s1.enc >= 8);
        emitByte(text_, 0x89);
        emitByte(text_, modrmByte(3, s2.enc, s1.enc));
        // shr s1, 40 (C1 /5 ib): q = y >> 40.
        emitRexIfAny(text_, true, false, false, s1.enc >= 8);
        emitByte(text_, 0xC1);
        emitByte(text_, modrmByte(3, 5, s1.enc));
        emitByte(text_, 40u);
        // shl s2, 24 (C1 /4 ib): bit 63 = the tie bit (bit 39 of y); bits
        // 24..62 = the sticky bits (bits 0..38 of y).
        emitRexIfAny(text_, true, false, false, s2.enc >= 8);
        emitByte(text_, 0xC1);
        emitByte(text_, modrmByte(3, 4, s2.enc));
        emitByte(text_, 24u);
        const std::uint32_t keepLabel = newLocalLabel();
        const std::uint32_t upLabel = newLocalLabel();
        // test s2, s2 (85 /r); jns Lkeep — no tie, keep q.
        emitRexIfAny(text_, true, s2.enc >= 8, false, s2.enc >= 8);
        emitByte(text_, 0x85);
        emitByte(text_, modrmByte(3, s2.enc, s2.enc));
        emitJcc32(keepLabel, 0x09);
        // add s2, s2 (01 /r): the doubling drops the tie bit — the result
        // is nonzero iff the sticky bits were set.
        emitRexIfAny(text_, true, s2.enc >= 8, false, s2.enc >= 8);
        emitByte(text_, 0x01);
        emitByte(text_, modrmByte(3, s2.enc, s2.enc));
        emitJcc32(upLabel, 0x05);  // jnz Lup
        // Exact tie: q odd rounds up (half-even). bt s1, 0; jnc Lkeep.
        emitRexIfAny(text_, true, false, false, s1.enc >= 8);
        emitByte(text_, 0x0F);
        emitByte(text_, 0xBA);
        emitByte(text_, modrmByte(3, 4, s1.enc));
        emitByte(text_, 0u);
        emitJcc32(keepLabel, 0x03);  // jnc Lkeep (q even stays)
        defineLabel(upLabel);
        // inc s1 (REX.W FF /0 — the 64-bit inc has no short form).
        emitRexIfAny(text_, true, false, false, s1.enc >= 8);
        emitByte(text_, 0xFF);
        emitByte(text_, modrmByte(3, 0, s1.enc));
        defineLabel(keepLabel);
        // or s1(e32), 0x5F000000 (81 /1 id — the 32-bit operand
        // zero-extends the root): the f32 bits, exponent 190 | mantissa q;
        // q = 2^23 ORs bit 23 into the exponent — the 2^64 rollover.
        emitRexIfAny(text_, false, false, false, s1.enc >= 8);
        emitByte(text_, 0x81);
        emitByte(text_, modrmByte(3, 1, s1.enc));
        emitLE32(text_, 0x5F000000u);
        // movd dst, s1(e32) (66 0F 6E /r) + cvtss2sd dst, dst (F3 0F 5A
        // /r): the exact f32 payload widened to the register convention.
        emitByte(text_, 0x66);
        emitRexIfAny(text_, false, dst.enc >= 8, false, s1.enc >= 8);
        emitByte(text_, 0x0F);
        emitByte(text_, 0x6E);
        emitByte(text_, modrmByte(3, dst.enc, s1.enc));
        emitByte(text_, 0xF3);
        emitRexIfAny(text_, false, dst.enc >= 8, false, dst.enc >= 8);
        emitByte(text_, 0x0F);
        emitByte(text_, 0x5A);
        emitByte(text_, modrmByte(3, dst.enc, dst.enc));
        // pop s2; pop s1.
        emitRexIfAny(text_, false, false, false, s2.enc >= 8);
        emitByte(text_, static_cast<std::uint8_t>(0x58u + (s2.enc & 7u)));
        emitRexIfAny(text_, false, false, false, s1.enc >= 8);
        emitByte(text_, static_cast<std::uint8_t>(0x58u + (s1.enc & 7u)));
        const std::uint32_t doneLabel = newLocalLabel();
        emitJmp32(doneLabel);
        defineLabel(lowLabel);
        // cvtsi2ss dst, src r64 (F3 REX.W 0F 2A /r): the nonneg value,
        // one rounding; cvtss2sd widens the payload.
        emitByte(text_, 0xF3);
        emitRexIfAny(text_, true, dst.enc >= 8, false, src.enc >= 8);
        emitByte(text_, 0x0F);
        emitByte(text_, 0x2A);
        emitByte(text_, modrmByte(3, dst.enc, src.enc));
        emitByte(text_, 0xF3);
        emitRexIfAny(text_, false, dst.enc >= 8, false, dst.enc >= 8);
        emitByte(text_, 0x0F);
        emitByte(text_, 0x5A);
        emitByte(text_, modrmByte(3, dst.enc, dst.enc));
        defineLabel(doneLabel);
        return true;
    }

    bool encodeFpToInt(const FInstr& instr) {
        if (!ensureOperandCount(instr, 2, "FpToInt")) {
            return false;
        }
        GprView dst;
        FprView src;
        if (!gprViewOf(ctx_, instr.operands[0], dst, instr.span, "FpToInt result") ||
            !fprViewOf(ctx_, instr.operands[1], src, instr.span, "FpToInt source")) {
            return false;
        }
        // Interpreter rule: NaN converts to 0; otherwise clamp into the
        // signed 64-bit range (wave 4 closes the recorded saturation
        // deviation: d >= 2^63 clamps to INT64_MAX instead of the x86
        // "integer indefinite" 0x8000...; d <= -2^63 already matches because
        // cvttsd2si's saturation value IS 0x8000...), truncate toward zero
        // with a per-width truncation. The NaN guard (comisd src,src + jp)
        // reproduces NaN->0 exactly; cvttsd2si at the result ROOT width
        // (REX.W + the root encoding, so a 32-bit view result receives the
        // full 64-bit truncation whose low half is the per-width truncation).
        emitRegRegFpu(0x66, 0x2F, src.enc, src.enc);  // comisd src, src
        const std::uint32_t zeroLabel = newLocalLabel();
        const std::uint32_t doneLabel = newLocalLabel();
        emitJcc32(zeroLabel, 0x0A);  // jp Lzero
        // Wave 4 clamp guard: comisd src, 2^63; jae Lclamp (d >= 2^63).
        const std::uint32_t clampLabel = newLocalLabel();
        if (!emitFpConstMemoryOp(0x2F, src, 9223372036854775808.0, 0x66)) {
            return false;
        }
        emitJcc32(clampLabel, 0x03);  // jae Lclamp
        // cvttsd2si r64, xmm: F2 [REX.W] 0F 2C /r.
        emitByte(text_, 0xF2);
        emitRexIfAny(text_, true, dst.enc >= 8, false, src.enc >= 8);
        emitByte(text_, 0x0F);
        emitByte(text_, 0x2C);
        emitByte(text_, modrmByte(3, dst.enc, src.enc));
        emitJmp32(doneLabel);  // jmp Ldone
        // Lclamp: movabs dst-root, 0x7FFFFFFFFFFFFFFF (the 64-bit clamp;
        // narrower results take its low half, matching the interpreter's
        // clamp-then-per-width-truncate rule).
        defineLabel(clampLabel);
        emitRexIfAny(text_, true, dst.enc >= 8, false, false);
        emitByte(text_, static_cast<std::uint8_t>(0xB8u + (dst.enc & 7u)));
        emitLE64(text_, 0x7FFFFFFFFFFFFFFFULL);
        emitJmp32(doneLabel);
        defineLabel(zeroLabel);
        // xor r, r (the 32-bit form zeroes the whole root as well).
        emitRexIfAny(text_, dst.widthBits == 64, dst.enc >= 8, false, dst.enc >= 8);
        emitByte(text_, 0x31);
        emitByte(text_, modrmByte(3, dst.enc, dst.enc));
        defineLabel(doneLabel);
        return true;
    }

    bool encodeInstr(const FInstr& instr) {
        switch (instr.op) {
            case ir::lir::LOp::Mov: return encodeMov(instr);
            case ir::lir::LOp::MovImm: return encodeMovImm(instr);
            case ir::lir::LOp::AdrAdd: return encodeAdrAdd(instr);
            case ir::lir::LOp::Add:
            case ir::lir::LOp::Sub:
            case ir::lir::LOp::And:
            case ir::lir::LOp::Or:
            case ir::lir::LOp::Xor: return encodeBinaryInt(instr);
            case ir::lir::LOp::Mul: return encodeMul(instr);
            case ir::lir::LOp::DivU:
            case ir::lir::LOp::DivS: return encodeDiv(instr);
            case ir::lir::LOp::Shl:
            case ir::lir::LOp::ShrU:
            case ir::lir::LOp::ShrS: return encodeShift(instr);
            case ir::lir::LOp::Neg: return encodeNegNot(instr, 3);
            case ir::lir::LOp::Not: return encodeNegNot(instr, 2);
            case ir::lir::LOp::FAdd:
            case ir::lir::LOp::FSub:
            case ir::lir::LOp::FMul:
            case ir::lir::LOp::FDiv: return encodeBinaryFp(instr);
            case ir::lir::LOp::Cmp: return encodeCmp(instr);
            case ir::lir::LOp::Br: return encodeBr(instr);
            case ir::lir::LOp::BrCond: return encodeBrCond(instr);
            case ir::lir::LOp::Ret:
                emitByte(text_, 0xC3);  // ret (epilogue is finalization's Mov/Sub/Store)
                return true;
            case ir::lir::LOp::Unreachable:
                emitByte(text_, 0x0F);
                emitByte(text_, 0x0B);  // ud2
                return true;
            case ir::lir::LOp::Load: return encodeLoad(instr);
            case ir::lir::LOp::Store: return encodeStore(instr);
            case ir::lir::LOp::Call: return encodeCall(instr);
            case ir::lir::LOp::FnAddr:
            case ir::lir::LOp::GlobalAddr: return encodeAddrMaterialize(instr);
            case ir::lir::LOp::Sext: return encodeSext(instr);
            case ir::lir::LOp::Zext: return encodeZext(instr);
            case ir::lir::LOp::Trunc: return encodeTrunc(instr);
            case ir::lir::LOp::FpExt: return encodeFpExt(instr);
            case ir::lir::LOp::FpTrunc: return encodeFpTrunc(instr);
            case ir::lir::LOp::IntToFp: return encodeIntToFp(instr);
            case ir::lir::LOp::FpToInt: return encodeFpToInt(instr);
            default:
                // Frame-lowering-stage pseudos (FrameAddr/FrameLoad/FrameStore/
                // AdrAdd/CallFrameSetup) must have been expanded by machine
                // finalization; anything else is unencodable here. Fail
                // closed, never silently skipped.
                ctx_.fail(instr.span,
                          "op reached final encoding unencodable (frame-stage pseudo or "
                          "unknown opcode " +
                              std::to_string(static_cast<unsigned>(
                                  static_cast<std::uint16_t>(instr.op))) +
                              ")");
                return false;
        }
    }

    EncoderCtx& ctx_;
    const FinalModule& fm_;
    const FFunction& fn_;
    std::vector<std::uint8_t>& text_;
    std::vector<ObjReloc>& relocs_;
    std::vector<std::uint64_t>& constBits_;
    std::vector<FnSymRecord>& fnSyms_;
    std::vector<std::size_t> labelPos_;
    std::uint32_t nextLocalLabel_{0};
    std::vector<Fixup> fixups_;
};

}  // namespace

[[nodiscard]] std::unique_ptr<ObjModule> encodeX86_64(
    const FinalModule& module, const target::TargetMachine& machine,
    diag::DiagnosticEngine& diags) {
    EncoderCtx ctx{machine, diags, false};
    if (machine.triple != "x86_64-sysv-elf") {
        ctx.fail(source::SourceSpan{},
                 "target '" + machine.triple +
                     "' has no x86_64 encoding (the reference profile is x86_64-sysv-elf)");
        return nullptr;
    }

    auto obj = std::make_unique<ObjModule>();
    std::vector<ObjReloc> relocs;
    std::vector<std::uint64_t> constBits;
    std::vector<FnSymRecord> fnSyms;

    // Text: functions in FinalModule order (deterministic); relocations are
    // appended in emission order (function order, then instruction order).
    for (const FFunction& fn : module.functions) {
        FnEmitter emitter(ctx, module, fn, obj->text, relocs, constBits, fnSyms);
        if (!emitter.run()) {
            return nullptr;
        }
    }

    obj->symbols = module.symbols;  // shared table; indices stay valid

    // Rodata: FP constants first (8 bytes each, naturally 8-aligned since
    // they start at offset 0 and are allocated back to back), then string
    // literals in FinalModule order with their NUL terminator.
    for (std::size_t i = 0; i < constBits.size(); ++i) {
        ObjSymbol sym;
        sym.name = ".fpconst" + std::to_string(i);
        sym.kind = ObjSymbol::Kind::Object;
        sym.defined = true;
        sym.section = ObjSection::Rodata;
        sym.offset = static_cast<std::uint64_t>(obj->rodata.size());
        sym.size = 8;
        sym.alignment = 8;
        obj->symbols.push_back(sym);
        emitLE64(obj->rodata, constBits[i]);
    }
    for (const std::pair<std::uint32_t, std::string>& entry : module.stringData) {
        if (static_cast<std::size_t>(entry.first) >= obj->symbols.size()) {
            ctx.fail(source::SourceSpan{}, "string literal symbol index is out of range");
            return nullptr;
        }
        ObjSymbol& sym = obj->symbols[entry.first];
        sym.offset = static_cast<std::uint64_t>(obj->rodata.size());
        sym.size = static_cast<std::uint64_t>(entry.second.size()) + 1ULL;
        for (char c : entry.second) {
            emitByte(obj->rodata, static_cast<std::uint8_t>(c));
        }
        emitByte(obj->rodata, 0x00);  // u8[len+1] object: the terminating NUL
    }

    // BSS: zero-initialized globals, alignment-aware sequential offsets and
    // sizes (the recorded v0.4 ledger decision; the ELF writer consumes the
    // offsets as given). .data stays empty in v0.4.
    std::uint64_t bss = 0;
    for (const FinalModule::GlobalObject& global : module.globals) {
        if (static_cast<std::size_t>(global.symbolIndex) >= obj->symbols.size()) {
            ctx.fail(source::SourceSpan{}, "global object symbol index is out of range");
            return nullptr;
        }
        const std::uint64_t align =
            global.alignment == 0 ? 1ULL : static_cast<std::uint64_t>(global.alignment);
        bss = (bss + align - 1ULL) / align * align;
        ObjSymbol& sym = obj->symbols[global.symbolIndex];
        sym.offset = bss;
        sym.size = global.size;
        bss += global.size;
    }
    obj->bssSize = bss;

    // Function symbols: exact encoded size and Text offset.
    for (const FnSymRecord& rec : fnSyms) {
        if (static_cast<std::size_t>(rec.symbolIndex) >= obj->symbols.size()) {
            ctx.fail(source::SourceSpan{}, "function symbol index is out of range");
            return nullptr;
        }
        ObjSymbol& sym = obj->symbols[rec.symbolIndex];
        sym.offset = rec.offset;
        sym.size = rec.size;
    }

    obj->relocs = std::move(relocs);
    obj->entrySymbol = module.entrySymbol;
    return obj;
}

}  // namespace infinity::codegen
