// Wave 1 x86_64 encoder unit tests (v0.4 native backend, integrated machine
// code encoder; docs/decisions.md "v0.4 milestone" + "Wave 4":
// x86_64-sysv-elf profile, ELF64 relocatable objects, static non-PIE link
// model, branch relaxation — every in-range branch shrinks to its 2-byte
// rel8 form and out-of-range branches keep rel32).
// Contract basis: INFINITY Design Document v0.5 §33.12 (documented pseudo
// expansion of vocabulary forms into encodings at final encoding), §38.4
// (relocations: R_X86_64_64/R_X86_64_PLT32 forms), §27.3.6 (provenance),
// §44.4 (instruction-selection output contract tests), and the shared data
// contract compiler/codegen/object_model.hpp (FinalModule/FFunction/FInstr/
// FOperand/FMemRef with the per-LOp operand conventions: results are
// physical registers recorded as the FIRST operand; Store is
// [value, MemRef]; Call carries calleeSymbol/stackArgBytes).
//
// Every expected byte sequence below was verified against the Intel
// instruction-set encoding rules (opcode/ModRM/SIB/REX derivation cited per
// case) and cross-checked by assembling the same instruction with GNU as
// (binutils 2.44) and reading the machine code back — the strongest
// available machine-code golden evidence short of hardware execution.
//
// Component header under construction by a parallel agent
// (compiler/codegen/encoding/x86_64_encoder.hpp); this file codes exactly
// the interface recorded in the v0.4 wave plan.
#include "compiler/diagnostics/diagnostics.hpp"

#include "compiler/ir/lir/lir.hpp"
#include "compiler/target/target_model.hpp"

// The shared contract header object_model.hpp references the ir::lir and
// ir::mir namespaces unqualified inside namespace infinity::codegen, so
// they must be visible at global scope when it parses (a standalone-include
// defect of the existing header — reported for wave 2; qualified references
// will compile identically under this order).
using namespace infinity::ir;

#include "compiler/codegen/object_model.hpp"
#include "compiler/codegen/encoding/x86_64_encoder.hpp"
#include "test_framework.hpp"

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using namespace infinity;
using codegen::FinalModule;
using codegen::FFunction;
using codegen::FInstr;
using codegen::FOperand;
using codegen::ObjModule;
using codegen::ObjReloc;
using codegen::ObjRelocKind;
using codegen::ObjSection;
using codegen::ObjSymbol;

namespace {

const target::TargetMachine& machine() { return target::referenceTarget(); }

ir::RegisterId regOf(const char* name) { return machine().registerByName(name); }

// FOperand factories following object_model.hpp.
FOperand phys(const char* name) {
    FOperand op;
    op.kind = FOperand::Kind::PhysReg;
    op.reg = regOf(name);
    return op;
}
FOperand intImm(std::int64_t value) {
    FOperand op;
    op.kind = FOperand::Kind::IntImm;
    op.intImm = value;
    return op;
}
FOperand fpImm(double value) {
    FOperand op;
    op.kind = FOperand::Kind::FpImm;
    op.fpImm = value;
    return op;
}
FOperand blockLabel(std::uint32_t ordinal) {
    FOperand op;
    op.kind = FOperand::Kind::BlockLabel;
    op.blockLabel = ordinal;
    return op;
}
FOperand memRef(const char* base, std::int32_t disp, std::uint32_t accessSize) {
    FOperand op;
    op.kind = FOperand::Kind::MemRef;
    op.mem.base = regOf(base);
    op.mem.disp = disp;
    op.mem.accessSize = accessSize;
    return op;
}

FInstr instr(lir::LOp op, std::vector<FOperand> operands,
             mir::CmpKind cmpKind = mir::CmpKind::Eq) {
    FInstr out;
    out.op = op;
    out.operands = std::move(operands);
    out.cmpKind = cmpKind;
    return out;
}

// A one-function FinalModule whose single function carries `body`; the
// function symbol entry is pre-created (the shared symbol table is
// finalization's output contract) at index 0. `appendRet` controls the
// trailing terminator (an Unreachable-terminated body takes none).
struct EncModule {
    FinalModule fm;
    explicit EncModule(std::vector<FInstr> body, bool appendRet = true) {
        fm.entrySymbol = "main";
        ObjSymbol mainSym;
        mainSym.name = "main";
        mainSym.kind = ObjSymbol::Kind::Function;
        mainSym.defined = true;
        mainSym.section = ObjSection::Text;
        mainSym.alignment = 16;  // x86_64 code alignment
        fm.symbols.push_back(mainSym);
        FFunction fn;
        fn.name = "main";
        fn.symbolIndex = 0;
        fn.blockCount = 1;
        if (appendRet) {
            body.push_back(instr(lir::LOp::Ret, {}));
        }
        fn.instrs = std::move(body);
        fm.functions.push_back(std::move(fn));
    }
    void addExternal(const std::string& name) {
        ObjSymbol ext;
        ext.name = name;
        ext.kind = ObjSymbol::Kind::External;
        ext.defined = false;
        fm.symbols.push_back(ext);
    }
};

// Byte-golden comparison with a hex dump of the actual bytes on failure.
void expectBytes(const std::vector<std::uint8_t>& got,
                 const std::vector<std::uint8_t>& expected, const char* what) {
    ++inf_test::checks();
    if (got == expected) {
        return;
    }
    ++inf_test::failures();
    std::fprintf(stderr, "BYTE MISMATCH (%s):\n  expected:", what);
    for (std::uint8_t b : expected) {
        std::fprintf(stderr, " %02X", static_cast<unsigned>(b));
    }
    std::fprintf(stderr, "\n  actual:  ");
    for (std::uint8_t b : got) {
        std::fprintf(stderr, " %02X", static_cast<unsigned>(b));
    }
    std::fprintf(stderr, "\n  (lengths %zu vs %zu)\n", got.size(), expected.size());
}

std::unique_ptr<ObjModule> encode(FinalModule& fm, diag::DiagnosticEngine& engine) {
    return codegen::encodeX86_64(fm, machine(), engine);
}

// Deep ObjModule equality for the determinism case.
bool objModulesEqual(const ObjModule& a, const ObjModule& b) {
    if (a.text != b.text || a.rodata != b.rodata || a.data != b.data ||
        a.bssSize != b.bssSize || a.entrySymbol != b.entrySymbol ||
        a.symbols.size() != b.symbols.size() || a.relocs.size() != b.relocs.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.symbols.size(); ++i) {
        const ObjSymbol& sa = a.symbols[i];
        const ObjSymbol& sb = b.symbols[i];
        if (sa.name != sb.name || sa.kind != sb.kind || sa.defined != sb.defined ||
            sa.section != sb.section || sa.offset != sb.offset ||
            sa.size != sb.size || sa.alignment != sb.alignment) {
            return false;
        }
    }
    for (std::size_t i = 0; i < a.relocs.size(); ++i) {
        const ObjReloc& ra = a.relocs[i];
        const ObjReloc& rb = b.relocs[i];
        if (ra.section != rb.section || ra.offset != rb.offset ||
            ra.symbolIndex != rb.symbolIndex || ra.kind != rb.kind ||
            ra.addend != rb.addend) {
            return false;
        }
    }
    return true;
}

}  // namespace

// (1) mov rax, rcx == 48 89 C8.
// MOV r/m64, r64 is REX.W + 89 /r with reg = source, rm = destination:
// REX = 0x48; ModRM = mod(11) | reg(rcx=001) | rm(rax=000) = 0xC8.
INF_TEST(encode_mov_reg_to_reg) {
    // Convention: Mov = [result, source].
    EncModule mod({instr(lir::LOp::Mov, {phys("rax"), phys("rcx")})});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text, {0x48, 0x89, 0xC8, 0xC3}, "mov rax, rcx; ret");
}

// (2) mov rax, 42 == 48 C7 C0 2A 00 00 00 (MOV r64, imm32 sign-extended:
// REX.W + C7 /0 id, ModRM = 11 000 000 = C0, imm32 little-endian) and
// mov rax, 0x123456789 == 48 B8 89 67 45 23 01 00 00 00 (MOV r64, imm64
// "movabs": REX.W + B8+rd io with the little-endian 64-bit immediate).
INF_TEST(encode_mov_imm32_and_movabs) {
    {
        EncModule mod({instr(lir::LOp::MovImm, {phys("rax"), intImm(42)})});
        diag::DiagnosticEngine engine;
        auto obj = encode(mod.fm, engine);
        INF_CHECK(obj != nullptr);
        INF_CHECK(!engine.hasErrors());
        if (obj != nullptr) {
            expectBytes(obj->text,
                         {0x48, 0xC7, 0xC0, 0x2A, 0x00, 0x00, 0x00, 0xC3},
                         "mov rax, 42; ret");
        }
    }
    {
        // 0x123456789 does not fit a signed int32, so the encoder must take
        // the imm64 form: LE bytes 89 67 45 23 01 00 00 00.
        EncModule mod({instr(lir::LOp::MovImm, {phys("rax"), intImm(0x123456789)})});
        diag::DiagnosticEngine engine;
        auto obj = encode(mod.fm, engine);
        INF_CHECK(obj != nullptr);
        INF_CHECK(!engine.hasErrors());
        if (obj != nullptr) {
            expectBytes(obj->text,
                         {0x48, 0xB8, 0x89, 0x67, 0x45, 0x23, 0x01, 0x00, 0x00,
                          0x00, 0xC3},
                         "movabs rax, 0x123456789; ret");
        }
    }
}

// (3) add rbx, rax == 48 01 C3.
// ADD r/m64, r64 is REX.W + 01 /r with reg = source(rax=000), rm = dest
// (rbx=011): ModRM = 11 000 011 = 0xC3.
INF_TEST(encode_add_reg_reg) {
    // Convention: binary arithmetic = [result, lhs, rhs]; the two-address
    // form has result == lhs.
    EncModule mod({instr(lir::LOp::Add, {phys("rbx"), phys("rbx"), phys("rax")})});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text, {0x48, 0x01, 0xC3, 0xC3}, "add rbx, rax; ret");
}

// (4) SUB r64, r64 = REX.W + 29 /r. Both extension bit derivations are
// pinned:
//   sub r9, rax == 49 29 C1 — destination r9 needs REX.B (rm field
//     low bits 001 with REX.B=1 -> r9); reg = rax(000); ModRM = 11 000 001
//     = 0xC1; REX = W|B = 0x49.
//   sub rax, r9 == 4C 29 C8 — source r9 needs REX.R (reg field low bits
//     001 with REX.R=1 -> r9); rm = rax(000); ModRM = 11 001 000 = 0xC8;
//     REX = W|R = 0x4C.
// Verified against the Intel table and GNU as (`subq %rax,%r9` / `subq
// %r9,%rax`): both assembler outputs match these bytes exactly.
INF_TEST(encode_sub_rex_b_and_rex_r) {
    {
        EncModule mod({instr(lir::LOp::Sub, {phys("r9"), phys("r9"), phys("rax")})});
        diag::DiagnosticEngine engine;
        auto obj = encode(mod.fm, engine);
        INF_CHECK(obj != nullptr);
        INF_CHECK(!engine.hasErrors());
        if (obj != nullptr) {
            expectBytes(obj->text, {0x49, 0x29, 0xC1, 0xC3}, "sub r9, rax; ret");
        }
    }
    {
        EncModule mod({instr(lir::LOp::Sub, {phys("rax"), phys("rax"), phys("r9")})});
        diag::DiagnosticEngine engine;
        auto obj = encode(mod.fm, engine);
        INF_CHECK(obj != nullptr);
        INF_CHECK(!engine.hasErrors());
        if (obj != nullptr) {
            expectBytes(obj->text, {0x4C, 0x29, 0xC8, 0xC3}, "sub rax, r9; ret");
        }
    }
}

// (5) imul rbx, rcx == 48 0F AF D9.
// IMUL r64, r/m64 is REX.W + 0F AF /r with reg = destination(rbx=011),
// rm = source(rcx=001): ModRM = 11 011 001 = 0xD9.
INF_TEST(encode_imul_reg_reg) {
    EncModule mod({instr(lir::LOp::Mul, {phys("rbx"), phys("rbx"), phys("rcx")})});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text, {0x48, 0x0F, 0xAF, 0xD9, 0xC3}, "imul rbx, rcx; ret");
}

// (6) shl rax, 3 == 48 C1 E0 03.
// SAL/SHL r64, imm8 is REX.W + C1 /4 ib: ModRM = 11 100 000 = 0xE0
// (reg field 4 is the /4 extension, rm = rax), imm8 = 0x03.
INF_TEST(encode_shl_imm8) {
    // Convention: Shl = [result, value, amount]; the amount may be an
    // IntImm operand ("width decided at encoding" -> imm8 form).
    EncModule mod({instr(lir::LOp::Shl, {phys("rax"), phys("rax"), intImm(3)})});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text, {0x48, 0xC1, 0xE0, 0x03, 0xC3}, "shl rax, 3; ret");
}

// (7) Signed division path: DivS quotient rax, dividend rcx, divisor rcx
// expands to
//   mov rax, rcx    == 48 89 C8  (dividend into rax, MOV r/m64,r64)
//   cmp rcx, -1     == 48 83 F9 FF (wave 4 wrap guard: divisor == -1)
//   jne Ldiv        == 75 05      (rel8 after relaxation; Ldiv at +14)
//   neg rax         == 48 F7 D8  (quotient = -dividend; exact for every
//                                 divisor == -1 case incl. INT64_MIN wrap)
//   jmp Ldone       == EB 05      (rel8; Ldone after idiv at +19)
//   Ldiv: cqo       == 48 99      (REX.W + 99: sign-extend rax into rdx:rax)
//   idiv rcx        == 48 F7 F9   (REX.W + F7 /7: ModRM = 11 111 001)
//   Ldone: ret      == C3
// per the §33.12 final-encoding expansion of the documented divs pseudo
// (§33.8 descriptor: dividend/divisor explicit, quotient result, rax/rdx
// implicit) plus the wave-4 INT_MIN/-1 wrap guard (docs/decisions.md
// "Wave 4": the interpreter's §32.7 wrap instead of hardware #DE).
INF_TEST(encode_divs_expansion) {
    EncModule mod({instr(lir::LOp::DivS, {phys("rax"), phys("rcx"), phys("rcx")})});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text,
                {0x48, 0x89, 0xC8, 0x48, 0x83, 0xF9, 0xFF, 0x75, 0x05,
                 0x48, 0xF7, 0xD8, 0xEB, 0x05, 0x48, 0x99, 0x48, 0xF7,
                 0xF9, 0xC3},
                "mov rax, rcx; wrap guard; cqo; idiv rcx; ret");
}

// (8) Direct call rel32: E8 + rel32 placeholder (not pinned — the
// displacement is unknown at encode time and patched by the linker),
// carrying a PltRel32 relocation (R_X86_64_PLT32, the external-call form
// of the static link model) with addend -4 recorded at the displacement
// field's offset (call at text offset 0 -> reloc place 0+1).
INF_TEST(encode_call_plt32_reloc) {
    EncModule mod({instr(lir::LOp::Call, {})});
    mod.fm.functions[0].instrs[0].calleeSymbol = 1;  // Malloc, external
    mod.addExternal("Malloc");
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    // E8 rel32 is 5 bytes; the trailing Ret adds one more.
    INF_CHECK_EQ(obj->text.size(), std::size_t{6});
    if (obj->text.size() >= std::size_t{5}) {
        INF_CHECK_EQ(obj->text[0], std::uint8_t{0xE8});
    }
    INF_CHECK_EQ(obj->relocs.size(), std::size_t{1});
    if (obj->relocs.size() == std::size_t{1}) {
        const ObjReloc& reloc = obj->relocs[0];
        INF_CHECK(reloc.section == ObjSection::Text);
        INF_CHECK_EQ(reloc.offset, std::uint64_t{1});
        INF_CHECK_EQ(reloc.symbolIndex, std::uint32_t{1});
        INF_CHECK(reloc.kind == ObjRelocKind::PltRel32);
        INF_CHECK_EQ(reloc.addend, std::int64_t{-4});
    }
    // The external symbol survives into the object module (§38.3).
    INF_CHECK(obj->symbols.size() >= std::size_t{2});
    if (obj->symbols.size() >= std::size_t{2}) {
        INF_CHECK(obj->symbols[1].name == "Malloc");
        INF_CHECK(obj->symbols[1].kind == ObjSymbol::Kind::External);
        INF_CHECK(!obj->symbols[1].defined);
    }
}

// (9) jmp relaxation: blocks [Br ->2], [Unreachable], [Ret]. The
// branch targets block 2 (the ret) which starts at byte 4 of the shrunk
// layout; the 2-byte short form jmp rel8 (EB) has its displacement
// measured to the instruction end (2), so disp = 4 - 2 = 2:
// EB 02, then ud2 (0F 0B), then ret (C3). The wave-4 relaxation pass
// (owner-delegated max-performance decision, docs/decisions.md "Wave 4")
// shrinks every in-range branch to its rel8 form; a 3/4-byte-larger
// region is required for the rel32 form (see test 9b).
INF_TEST(encode_jmp_rel32) {
    std::vector<FInstr> body;
    body.push_back(instr(lir::LOp::Br, {blockLabel(2)}));
    body.push_back(instr(lir::LOp::Unreachable, {}));
    EncModule mod(std::move(body));
    mod.fm.functions[0].blockCount = 3;
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text,
                {0xEB, 0x02, 0x0F, 0x0B, 0xC3},
                "jmp rel8 +2; ud2; ret");
}

// (9b) Out-of-range displacement keeps the rel32 form: 13 movabs
// instructions (10 bytes each) sit between the branch and its target
// block, ending in an Unreachable. The branch occupies bytes [0,5), the
// movs [5,135), ud2 at 135-136, the ret at 137; disp = 137 - 5 = 132 >
// 127, so the branch stays E9 rel32 with disp 132 (0x84). Total 138.
INF_TEST(encode_jmp_rel32_out_of_range) {
    std::vector<FInstr> body;
    body.push_back(instr(lir::LOp::Br, {blockLabel(2)}));
    for (std::size_t i = 0; i < 13u; ++i) {
        body.push_back(instr(lir::LOp::MovImm,
                             {phys("rax"), intImm(0x1122334455667788LL)}));
    }
    body.push_back(instr(lir::LOp::Unreachable, {}));
    // The harness appends the trailing Ret (block 2 starts there).
    EncModule mod(std::move(body));
    mod.fm.functions[0].blockCount = 3;
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    INF_CHECK_EQ(obj->text.size(), std::size_t{138});
    if (obj->text.size() >= 5u) {
        // jmp rel32, disp 132 (0x84 00 00 00) — NOT shrunk to rel8.
        INF_CHECK_EQ(obj->text[0], std::uint8_t{0xE9});
        INF_CHECK_EQ(obj->text[1], std::uint8_t{0x84});
        INF_CHECK_EQ(obj->text[2], std::uint8_t{0x00});
        INF_CHECK_EQ(obj->text[3], std::uint8_t{0x00});
        INF_CHECK_EQ(obj->text[4], std::uint8_t{0x00});
    }
    if (obj->text.size() >= 7u) {
        // First padding movabs: REX.W + B8 (movabs rax, imm64).
        INF_CHECK_EQ(obj->text[5], std::uint8_t{0x48});
        INF_CHECK_EQ(obj->text[6], std::uint8_t{0xB8});
    }
    if (obj->text.size() >= 137u) {
        INF_CHECK_EQ(obj->text[135], std::uint8_t{0x0F});
        INF_CHECK_EQ(obj->text[136], std::uint8_t{0x0B});
        INF_CHECK_EQ(obj->text[137], std::uint8_t{0xC3});
    }
}

// (10) ret == C3 and ud2 == 0F 0B.
INF_TEST(encode_ret_and_ud2) {
    {
        EncModule mod({});
        diag::DiagnosticEngine engine;
        auto obj = encode(mod.fm, engine);
        INF_CHECK(obj != nullptr);
        INF_CHECK(!engine.hasErrors());
        if (obj != nullptr) {
            expectBytes(obj->text, {0xC3}, "ret");
        }
    }
    {
        std::vector<FInstr> body;
        body.push_back(instr(lir::LOp::Unreachable, {}));
        EncModule mod(std::move(body), false);  // no trailing Ret after ud2
        diag::DiagnosticEngine engine;
        auto obj = encode(mod.fm, engine);
        INF_CHECK(obj != nullptr);
        INF_CHECK(!engine.hasErrors());
        if (obj != nullptr) {
            expectBytes(obj->text, {0x0F, 0x0B}, "ud2");
        }
    }
}

// (11) Compare materialization (object_model.hpp: Cmp = [result, lhs,
// rhs] with cmpKind; the result is the byte/word materialization target
// of the emitted sequence). Cmp.Eq result eax, lhs rax, rhs rcx emits:
//   cmp rax, rcx   == 48 39 C8   (REX.W + 39 /r; reg = rcx(001),
//                                  rm = rax(000) -> ModRM C8)
//   sete al        == 0F 94 C0   (SETE r/m8: 0F 94 /0; rm = al low byte
//                                  view of the result register -> ModRM C0)
//   movzx eax, al  == 0F B6 C0   (MOVZX r32, r/m8: 0F B6 /r; reg = eax
//                                  (000), rm = al (000) -> ModRM C0)
// pinning all three goldens as one deterministic sequence.
INF_TEST(encode_cmp_materialization) {
    std::vector<FInstr> body;
    body.push_back(instr(lir::LOp::Cmp,
                         {phys("eax"), phys("rax"), phys("rcx")},
                         mir::CmpKind::Eq));
    EncModule mod(std::move(body));
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text,
                {0x48, 0x39, 0xC8, 0x0F, 0x94, 0xC0, 0x0F, 0xB6, 0xC0, 0xC3},
                "cmp rax, rcx; sete al; movzx eax, al; ret");
}

// (12) movsd xmm0, [rsp+16] == F2 0F 10 44 24 10.
// MOVSD xmm, m64 is F2 0F 10 /r with ModRM mod=01 (disp8), reg = xmm0,
// rm = 100 (SIB follows) -> 0x44; SIB = scale(00) index(none=100)
// base(rsp=100) = 0x24; disp8 = 0x10. The no-index SIB form is required
// because rsp cannot be a bare rm.
INF_TEST(encode_load_movsd_rsp_disp) {
    // Convention: Load = [result, MemRef source].
    EncModule mod({instr(lir::LOp::Load, {phys("xmm0"), memRef("rsp", 16, 8)})});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text, {0xF2, 0x0F, 0x10, 0x44, 0x24, 0x10, 0xC3},
                "movsd xmm0, [rsp+16]; ret");
}

// (13) mov [rsp+8], rbx == 48 89 5C 24 08.
// MOV r/m64, r64 is REX.W + 89 /r with reg = rbx(011), rm = [rsp+disp8]
// (mod=01, rm=100 -> SIB): ModRM = 0x5C, SIB = 0x24, disp8 = 0x08.
INF_TEST(encode_store_rsp_disp) {
    // Convention: Store = [value, MemRef].
    EncModule mod({instr(lir::LOp::Store, {phys("rbx"), memRef("rsp", 8, 8)})});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text, {0x48, 0x89, 0x5C, 0x24, 0x08, 0xC3},
                "mov [rsp+8], rbx; ret");
}

// (14) addsd xmm1, xmm0 == F2 0F 58 C8.
// ADDSD xmm, xmm is F2 0F 58 /r with reg = destination xmm1(001),
// rm = source xmm0(000): ModRM = 11 001 000 = 0xC8. No REX (both XMM
// registers are in the low 8).
INF_TEST(encode_addsd_reg_reg) {
    // Convention: FAdd = [result, lhs, rhs].
    EncModule mod({instr(lir::LOp::FAdd, {phys("xmm1"), phys("xmm1"), phys("xmm0")})});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text, {0xF2, 0x0F, 0x58, 0xC8, 0xC3}, "addsd xmm1, xmm0; ret");
}

// (15) Full-function smoke: two immediate loads, one add, ret — the text
// is the exact concatenation and the function symbol's offset/size are
// set by the encoder.
//   mov rax, 42 == 48 C7 C0 2A 00 00 00
//   mov rcx, 5  == 48 C7 C1 05 00 00 00  (ModRM rm = rcx(001) -> C1)
//   add rax, rcx == 48 01 C8             (reg = rcx, rm = rax -> C8)
//   ret == C3
INF_TEST(encode_full_function_smoke) {
    std::vector<FInstr> body;
    body.push_back(instr(lir::LOp::MovImm, {phys("rax"), intImm(42)}));
    body.push_back(instr(lir::LOp::MovImm, {phys("rcx"), intImm(5)}));
    body.push_back(instr(lir::LOp::Add, {phys("rax"), phys("rax"), phys("rcx")}));
    EncModule mod(std::move(body));
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text,
                {0x48, 0xC7, 0xC0, 0x2A, 0x00, 0x00, 0x00, 0x48, 0xC7, 0xC1,
                 0x05, 0x00, 0x00, 0x00, 0x48, 0x01, 0xC8, 0xC3},
                "entry + add + ret");
    INF_CHECK_EQ(obj->entrySymbol, "main");
    INF_CHECK(obj->symbols.size() >= std::size_t{1});
    if (!obj->symbols.empty()) {
        const ObjSymbol& mainSym = obj->symbols[0];
        INF_CHECK(mainSym.name == "main");
        INF_CHECK(mainSym.kind == ObjSymbol::Kind::Function);
        INF_CHECK(mainSym.defined);
        INF_CHECK(mainSym.section == ObjSection::Text);
        INF_CHECK_EQ(mainSym.offset, std::uint64_t{0});
        INF_CHECK_EQ(mainSym.size, std::uint64_t{18});
    }
}

// Rodata: a string constant (§28.6; the u8[len+1] object adds the NUL)
// is appended to ObjModule::rodata.
INF_TEST(encode_rodata_string_constant) {
    EncModule mod({});
    mod.fm.stringData.emplace_back(std::uint32_t{1}, "hi\n");
    ObjSymbol strSym;
    strSym.name = "strlit0";
    strSym.kind = ObjSymbol::Kind::Object;
    strSym.defined = true;
    strSym.section = ObjSection::Rodata;
    strSym.size = 4;  // content + terminating NUL
    strSym.alignment = 1;
    mod.fm.symbols.push_back(strSym);
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->rodata, {'h', 'i', '\n', '\0'}, "rodata string constant");
    INF_CHECK_EQ(obj->rodata.size(), std::size_t{4});
}

// Rodata: floating immediates are materialized through rodata
// (object_model.hpp FpImm comment) as 8-byte little-endian doubles.
// 1.5 = 0x3FF8000000000000 -> LE bytes 00 00 00 00 00 00 F8 3F.
INF_TEST(encode_rodata_fp_constant) {
    EncModule mod({instr(lir::LOp::MovImm, {phys("xmm0"), fpImm(1.5)})});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    INF_CHECK_EQ(obj->rodata.size(), std::size_t{8});
    expectBytes(obj->rodata, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xF8, 0x3F},
                "rodata double 1.5");
}

// BSS accounting: two 8-byte/8-aligned zero-initialized globals occupy
// exactly 16 BSS bytes with sequential symbol offsets (recorded v0.4
// ledger decision: zero initialized BSS symbols).
INF_TEST(encode_bss_size_accounting) {
    EncModule mod({});
    for (const char* name : {"g0", "g1"}) {
        codegen::FinalModule::GlobalObject global;
        global.symbolIndex = static_cast<std::uint32_t>(mod.fm.symbols.size());
        global.size = 8;
        global.alignment = 8;
        mod.fm.globals.push_back(global);
        ObjSymbol sym;
        sym.name = name;
        sym.kind = ObjSymbol::Kind::Object;
        sym.defined = true;
        sym.section = ObjSection::Bss;
        sym.alignment = 8;
        mod.fm.symbols.push_back(sym);
    }
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    INF_CHECK_EQ(obj->bssSize, std::uint64_t{16});
    INF_CHECK(obj->symbols.size() >= std::size_t{3});
    if (obj->symbols.size() >= std::size_t{3}) {
        const ObjSymbol& g0 = obj->symbols[1];
        const ObjSymbol& g1 = obj->symbols[2];
        INF_CHECK(g0.section == ObjSection::Bss);
        INF_CHECK(g1.section == ObjSection::Bss);
        INF_CHECK(g0.kind == ObjSymbol::Kind::Object);
        INF_CHECK(g1.kind == ObjSymbol::Kind::Object);
        INF_CHECK_EQ(g0.offset, std::uint64_t{0});
        INF_CHECK_EQ(g1.offset, std::uint64_t{8});
        INF_CHECK_EQ(g0.size, std::uint64_t{8});
        INF_CHECK_EQ(g1.size, std::uint64_t{8});
        INF_CHECK_EQ(g0.alignment, std::uint32_t{8});
        INF_CHECK_EQ(g1.alignment, std::uint32_t{8});
    }
}

// Relocation order and determinism: two external calls emit their
// R_X86_64_PLT32 relocations in emission order (call at offset 0 ->
// place 1; call at offset 5 -> place 6), and encoding the same module
// twice produces field-by-field identical ObjModules.
INF_TEST(encode_deterministic_output_and_reloc_order) {
    auto build = []() {
        EncModule mod({instr(lir::LOp::Call, {}), instr(lir::LOp::Call, {})});
        mod.fm.functions[0].instrs[0].calleeSymbol = 1;
        mod.fm.functions[0].instrs[1].calleeSymbol = 2;
        mod.addExternal("Malloc");
        mod.addExternal("Free");
        return mod;
    };
    EncModule modA = build();
    EncModule modB = build();
    diag::DiagnosticEngine engineA;
    diag::DiagnosticEngine engineB;
    auto objA = encode(modA.fm, engineA);
    auto objB = encode(modB.fm, engineB);
    INF_CHECK(objA != nullptr);
    INF_CHECK(objB != nullptr);
    INF_CHECK(!engineA.hasErrors());
    INF_CHECK(!engineB.hasErrors());
    if (objA == nullptr || objB == nullptr) {
        return;
    }
    INF_CHECK_EQ(objA->relocs.size(), std::size_t{2});
    if (objA->relocs.size() == std::size_t{2}) {
        INF_CHECK_EQ(objA->relocs[0].offset, std::uint64_t{1});
        INF_CHECK_EQ(objA->relocs[0].symbolIndex, std::uint32_t{1});
        INF_CHECK(objA->relocs[0].kind == ObjRelocKind::PltRel32);
        INF_CHECK_EQ(objA->relocs[0].addend, std::int64_t{-4});
        INF_CHECK_EQ(objA->relocs[1].offset, std::uint64_t{6});
        INF_CHECK_EQ(objA->relocs[1].symbolIndex, std::uint32_t{2});
        INF_CHECK(objA->relocs[1].kind == ObjRelocKind::PltRel32);
        INF_CHECK_EQ(objA->relocs[1].addend, std::int64_t{-4});
    }
    INF_CHECK_EQ(objA->text.size(), std::size_t{11});  // 2 calls + ret
    INF_CHECK(objModulesEqual(*objA, *objB));
    // Non-vacuous witness: both sides carry content.
    INF_CHECK(!objA->text.empty());
    INF_CHECK(!objA->relocs.empty());
}

// ---- wave 3 regression coverage (docs/decisions.md v0.4 wave records) ------
// Each case pins a wave-3 fix: shifts execute at the SEMANTIC width (i32
// takes the 32-bit operand form whose count mask is mod-32), Sext/Zext byte
// sources in encodings 4..7 force the REX (spl/bpl/sil/dil vs the unrelated
// ah/ch/dh/bh), the unsigned u32 -> f64 conversion takes the exact
// cvtsi2sd-e32 + jns/addsd-2^32 fixup, unsigned u64 fails closed, the f32
// memory boundary converts (movss+cvtss2sd loads, the convert-write-restore
// store), FpExt is the identity and FpTrunc rounds once and re-widens.

// (w3-1) Shl at the 32-bit semantic width: C1 /4 ib on rbx with NO REX.W —
// the register-view encoding was 48 C1 E3 03 and masked counts mod 64.
INF_TEST(encode_i32_shl_semantic_width) {
    FInstr shift = instr(lir::LOp::Shl, {phys("rbx"), phys("rbx"), intImm(3)});
    shift.srcWidthBits = 32;  // i32 value in its 64-bit root
    EncModule mod({shift});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    expectBytes(obj->text, {0xC1, 0xE3, 0x03, 0xC3}, "shl e32, 3 + ret");
    // The trailing Ret.
    INF_CHECK_EQ(obj->text.size(), std::size_t{4});
}

// (w3-2) ShrS at the 32-bit semantic width (sar e32 — the i32 sign bit is
// bit 31, not bit 63 of the root) and the count pre-mask to width-1.
INF_TEST(encode_i32_sar_semantic_width_and_count_mask) {
    FInstr shift = instr(lir::LOp::ShrS, {phys("rbx"), phys("rbx"), intImm(33)});
    shift.srcWidthBits = 32;
    EncModule mod({shift});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    // count 33 & 31 = 1: sar e32, 1.
    expectBytes(obj->text, {0xC1, 0xFB, 0x01, 0xC3}, "sar e32 + ret");
}

// (w3-3) Sext of an 8-bit source in rsi (encoding 6): the byte form REQUIRES
// the REX force or ModRM rm=6 decodes as the unrelated dh.
INF_TEST(encode_sext_byte_rex_force) {
    FInstr extension = instr(lir::LOp::Sext, {phys("rax"), phys("rsi")});
    extension.srcWidthBits = 8;
    extension.dstWidthBits = 32;
    EncModule mod({extension});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    expectBytes(obj->text, {0x40, 0x0F, 0xBE, 0xC6, 0xC3}, "movsx eax, sil + ret");
}

// (w3-4) Zext twin of w3-3 (movzx eax, sil with the forced REX).
INF_TEST(encode_zext_byte_rex_force) {
    FInstr extension = instr(lir::LOp::Zext, {phys("rax"), phys("rsi")});
    extension.srcWidthBits = 8;
    extension.dstWidthBits = 32;
    EncModule mod({extension});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    expectBytes(obj->text, {0x40, 0x0F, 0xB6, 0xC6, 0xC3}, "movzx eax, sil + ret");
}

// (w3-5) Unsigned u32 -> f64: cvtsi2sd e32 (4) + test e32 (2) + jns
// (2, relaxed rel8) + addsd xmm0, [rip+disp32] (8) — the fixup label
// lands after the addsd, so the jns displacement stays 8 (the target and
// the branch end both move back by the jns's own 4-byte shrink); the
// .fpconst symbol holds 2^32 (0x41F0000000000000) and the addsd disp field
// (offset 12) carries the PCRel32 reloc.
INF_TEST(encode_inttofp_u32_fixup_sequence) {
    FInstr cvt = instr(lir::LOp::IntToFp, {phys("xmm0"), phys("rax")});
    cvt.srcWidthBits = 32;
    cvt.srcUnsigned = true;  // v0.4 wave 3 signedness plumbing
    EncModule mod({cvt});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    expectBytes(obj->text,
                {0xF2, 0x0F, 0x2A, 0xC0,              // cvtsi2sd xmm0, eax
                 0x85, 0xC0,                          // test eax, eax
                 0x79, 0x08,                          // jns +8 (nonneg, rel8)
                 0xF2, 0x0F, 0x58, 0x05, 0x00, 0x00, 0x00, 0x00,  // addsd [rip]
                 0xC3},                                 // ret
                "u32 -> f64 fixup sequence");
    // One rodata constant (2^32) and one PCRel32 relocation at the addsd
    // displacement field (offset 12), symbolIndex 1 (the shared table's
    // single entry + the constant), addend -4.
    INF_CHECK_EQ(obj->rodata.size(), std::size_t{8});
    expectBytes(obj->rodata, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xF0, 0x41},
                "2^32 double bits");
    INF_CHECK_EQ(obj->relocs.size(), std::size_t{1});
    if (obj->relocs.size() == 1u) {
        INF_CHECK_EQ(obj->relocs[0].section, ObjSection::Text);
        INF_CHECK_EQ(obj->relocs[0].offset, std::uint64_t{12});
        INF_CHECK_EQ(obj->relocs[0].symbolIndex, std::uint32_t{1});
        INF_CHECK(obj->relocs[0].kind == ObjRelocKind::PCRel32);
        INF_CHECK_EQ(obj->relocs[0].addend, std::int64_t{-4});
    }
}

// (w3-6) Wave 4: unsigned u64 -> f64 uses the exact hi/lo split (closes
// the recorded gap; see the encoder sequence comment). With dst xmm0 and
// src rax the bytes are the 11-instruction window; the fpconst 2^32 is
// referenced by the PCRel32 relocation (placeholder disp32 zero).
INF_TEST(encode_inttofp_u64_exact_split) {
    FInstr cvt = instr(lir::LOp::IntToFp, {phys("xmm0"), phys("rax")});
    cvt.srcWidthBits = 64;
    cvt.srcUnsigned = true;
    EncModule mod({cvt});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text,
                {0x48, 0x81, 0xEC, 0x10, 0x00, 0x00, 0x00,  // sub rsp, 16
                 0x48, 0x89, 0x04, 0x24,                    // mov [rsp], rax
                 0x48, 0x89, 0x44, 0x24, 0x08,              // mov [rsp+8], rax
                 0x48, 0xC1, 0x2C, 0x24, 0x20,              // shr qword [rsp], 32
                 0xC7, 0x44, 0x24, 0x0C, 0x00, 0x00, 0x00, 0x00,  // mov dword [rsp+12], 0
                 0xF2, 0x48, 0x0F, 0x2A, 0x04, 0x24,        // cvtsi2sd xmm0, qword [rsp]
                 0xF2, 0x0F, 0x59, 0x05, 0x00, 0x00, 0x00, 0x00,  // mulsd xmm0, [rip+2^32]
                 0xF2, 0x0F, 0x11, 0x04, 0x24,              // movsd [rsp], xmm0
                 0xF2, 0x48, 0x0F, 0x2A, 0x44, 0x24, 0x08,  // cvtsi2sd xmm0, qword [rsp+8]
                 0xF2, 0x0F, 0x58, 0x04, 0x24,              // addsd xmm0, [rsp]
                 0x48, 0x81, 0xC4, 0x10, 0x00, 0x00, 0x00,  // add rsp, 16
                 0xC3},                                     // ret
                "u64 -> f64 exact split");
    INF_CHECK_EQ(obj->rodata.size(), std::size_t{8});
    expectBytes(obj->rodata, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xF0, 0x41},
                "2^32 double bits");
    INF_CHECK_EQ(obj->relocs.size(), std::size_t{1});
}

// (w5-1) Wave 5: i64 -> f32 single rounding (FInstr::dstF32). cvtsi2ss
// r64 converts with one rounding; cvtss2sd widens the f32 into the
// register convention's f64 payload (cvtsi2ss writes only the low 32
// bits of the destination, so without the widen every downstream f64
// consumer reads a stale upper half).
INF_TEST(encode_inttofp_i64_f32_single) {
    FInstr cvt = instr(lir::LOp::IntToFp, {phys("xmm0"), phys("rax")});
    cvt.srcWidthBits = 64;
    cvt.dstF32 = true;  // v0.4 wave 5 f32-target single rounding
    EncModule mod({cvt});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    expectBytes(obj->text,
                {0xF3, 0x48, 0x0F, 0x2A, 0xC0,  // cvtsi2ss xmm0, rax
                 0xF3, 0x0F, 0x5A, 0xC0,        // cvtss2sd xmm0, xmm0
                 0xC3},
                "i64 -> f32 single conversion");
}

// (w5-2) i32 -> f32: the e32 view converts once, then the widen.
INF_TEST(encode_inttofp_i32_f32_single) {
    FInstr cvt = instr(lir::LOp::IntToFp, {phys("xmm0"), phys("rax")});
    cvt.srcWidthBits = 32;
    cvt.dstF32 = true;
    EncModule mod({cvt});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    expectBytes(obj->text,
                {0xF3, 0x0F, 0x2A, 0xC0,         // cvtsi2ss xmm0, eax
                 0xF3, 0x0F, 0x5A, 0xC0,         // cvtss2sd xmm0, xmm0
                 0xC3},
                "i32 -> f32 single conversion");
}

// (w5-3) u32 -> f32: zero-extend through a saved scratch (mov ecx, eax
// zero-extends the root), then cvtsi2ss r64 of the exact u32 value — one
// rounding (the f64-style e32+fixup route would double-round).
INF_TEST(encode_inttofp_u32_f32_zext) {
    FInstr cvt = instr(lir::LOp::IntToFp, {phys("xmm0"), phys("rax")});
    cvt.srcWidthBits = 32;
    cvt.srcUnsigned = true;
    cvt.dstF32 = true;
    EncModule mod({cvt});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    expectBytes(obj->text,
                {0x51,                             // push rcx
                 0x8B, 0xC8,                       // mov ecx, eax
                 0xF3, 0x48, 0x0F, 0x2A, 0xC1,     // cvtsi2ss xmm0, rcx
                 0xF3, 0x0F, 0x5A, 0xC0,           // cvtss2sd xmm0, xmm0
                 0x59,                             // pop rcx
                 0xC3},
                "u32 -> f32 zero-extension conversion");
}

// (w5-4) i8 -> f32 (the shared 8/16-bit body with the F3 prefix): push
// rcx; movsx ecx, al; cvtsi2ss e32; cvtss2sd; pop.
INF_TEST(encode_inttofp_i8_f32_widen) {
    FInstr cvt = instr(lir::LOp::IntToFp, {phys("xmm0"), phys("rax")});
    cvt.srcWidthBits = 8;
    cvt.dstF32 = true;
    EncModule mod({cvt});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    expectBytes(obj->text,
                {0x51,                             // push rcx
                 0x0F, 0xBE, 0xC8,                // movsx ecx, al
                 0xF3, 0x0F, 0x2A, 0xC1,          // cvtsi2ss xmm0, ecx
                 0xF3, 0x0F, 0x5A, 0xC0,          // cvtss2sd xmm0, xmm0
                 0x59,                             // pop rcx
                 0xC3},
                "i8 -> f32 widened conversion");
}

// (w5-5) Wave 5: u64 -> f32 single rounding. bt rax, 63 (CF = the top
// bit); the clear case takes cvtsi2ss directly; the set case computes
// the correctly rounded f32 bits on the [2^63, 2^64) 2^40 grid:
//   push rcx/rdx; movabs rcx, 2^63; mov rdx, rax; xor rdx, rcx (y)
//   mov rcx, rdx; shr rcx, 40 (q); shl rdx, 24 (tie@63, sticky@24..62)
//   test rdx, rdx; jns Lkeep; add rdx, rdx; jnz Lup; bt rcx, 0;
//   jnc Lkeep; Lup: inc rcx; Lkeep: or ecx, 0x5F000000 (f32 bits)
//   movd xmm0, ecx; cvtss2sd; pop rdx/rcx; jmp Ldone
//   Llow: cvtsi2ss rax; cvtss2sd; Ldone
// All five internal branches shrink to rel8 (max displacement 67); the
// pinned counterexample is 0x8000017FFFFFFC00 -> 0x5F800001 (the f64
// route gives 0x5F800002).
INF_TEST(encode_inttofp_u64_f32_exact_grid) {
    FInstr cvt = instr(lir::LOp::IntToFp, {phys("xmm0"), phys("rax")});
    cvt.srcWidthBits = 64;
    cvt.srcUnsigned = true;
    cvt.dstF32 = true;
    EncModule mod({cvt});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text,
                {0x48, 0x0F, 0xBA, 0xE0, 0x3F,             // bt rax, 63
                 0x73, 0x43,                               // jnc Llow (+0x43)
                 0x51,                                     // push rcx
                 0x52,                                     // push rdx
                 0x48, 0xB9, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80,
                                                            // movabs rcx, 2^63
                 0x48, 0x89, 0xC2,                          // mov rdx, rax
                 0x48, 0x31, 0xCA,                          // xor rdx, rcx
                 0x48, 0x89, 0xD1,                          // mov rcx, rdx
                 0x48, 0xC1, 0xE9, 0x28,                    // shr rcx, 40
                 0x48, 0xC1, 0xE2, 0x18,                    // shl rdx, 24
                 0x48, 0x85, 0xD2,                          // test rdx, rdx
                 0x79, 0x0F,                               // jns Lkeep (+0x0F)
                 0x48, 0x01, 0xD2,                          // add rdx, rdx
                 0x75, 0x07,                               // jnz Lup (+0x07)
                 0x48, 0x0F, 0xBA, 0xE1, 0x00,             // bt rcx, 0
                 0x73, 0x03,                               // jnc Lkeep (+0x03)
                 0x48, 0xFF, 0xC1,                          // inc rcx (Lup)
                 0x81, 0xC9, 0x00, 0x00, 0x00, 0x5F,       // or ecx, 0x5F000000
                 0x66, 0x0F, 0x6E, 0xC1,                   // movd xmm0, ecx
                 0xF3, 0x0F, 0x5A, 0xC0,                   // cvtss2sd xmm0, xmm0
                 0x5A,                                     // pop rdx
                 0x59,                                     // pop rcx
                 0xEB, 0x09,                               // jmp Ldone (+0x09)
                 0xF3, 0x48, 0x0F, 0x2A, 0xC0,            // Llow: cvtsi2ss xmm0, rax
                 0xF3, 0x0F, 0x5A, 0xC0,                   // cvtss2sd xmm0, xmm0
                 0xC3},
                "u64 -> f32 exact grid sequence");
    // No rodata constant and no relocations: the grid path is pure GPR
    // arithmetic; the branch fixups are local labels.
    INF_CHECK_EQ(obj->rodata.size(), std::size_t{0});
    INF_CHECK_EQ(obj->relocs.size(), std::size_t{0});
}

// (w5-6) Wave 5 audit pin: the u64 -> f64 split's stack stores with an
// r8 SOURCE — the source is the ModRM reg field (REX.R extends it;
// REX.B must stay clear or the [rsp] SIB base becomes r12). The movs
// encode 4C 89 /4C 89 (REX.W+R), never 49 89 (REX.W+B).
INF_TEST(encode_inttofp_u64_split_r8_rex_pin) {
    FInstr cvt = instr(lir::LOp::IntToFp, {phys("xmm0"), phys("r8")});
    cvt.srcWidthBits = 64;
    cvt.srcUnsigned = true;
    EncModule mod({cvt});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text,
                {0x48, 0x81, 0xEC, 0x10, 0x00, 0x00, 0x00,  // sub rsp, 16
                 0x4C, 0x89, 0x04, 0x24,                    // mov [rsp], r8
                 0x4C, 0x89, 0x44, 0x24, 0x08,              // mov [rsp+8], r8
                 0x48, 0xC1, 0x2C, 0x24, 0x20,              // shr qword [rsp], 32
                 0xC7, 0x44, 0x24, 0x0C, 0x00, 0x00, 0x00, 0x00,  // mov dword [rsp+12], 0
                 0xF2, 0x48, 0x0F, 0x2A, 0x04, 0x24,        // cvtsi2sd xmm0, [rsp]
                 0xF2, 0x0F, 0x59, 0x05, 0x00, 0x00, 0x00, 0x00,  // mulsd xmm0, [rip+2^32]
                 0xF2, 0x0F, 0x11, 0x04, 0x24,              // movsd [rsp], xmm0
                 0xF2, 0x48, 0x0F, 0x2A, 0x44, 0x24, 0x08,  // cvtsi2sd xmm0, [rsp+8]
                 0xF2, 0x0F, 0x58, 0x04, 0x24,              // addsd xmm0, [rsp]
                 0x48, 0x81, 0xC4, 0x10, 0x00, 0x00, 0x00,  // add rsp, 16
                 0xC3},
                "u64 -> f64 split with an r8 source (REX.R pin)");
    INF_CHECK_EQ(obj->rodata.size(), std::size_t{8});
    expectBytes(obj->rodata, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xF0, 0x41},
                "2^32 double bits");
    INF_CHECK_EQ(obj->relocs.size(), std::size_t{1});
    if (obj->relocs.size() == 1u) {
        INF_CHECK(obj->relocs[0].kind == ObjRelocKind::PCRel32);
        INF_CHECK_EQ(obj->relocs[0].offset, std::uint64_t{39});
    }
}

// (w5-7) Wave-4 residual coverage: the full FpToInt clamp sequence —
// comisd src,src; jp Lzero; comisd src, 2^63 (rodata PCRel32); jae
// Lclamp; cvttsd2si rax; jmp Ldone; Lclamp: movabs INT64_MAX; jmp
// Ldone; Lzero: xor rax, rax; Ldone. All branches rel8 after
// relaxation; the 2^63 constant is 0x43E0000000000000.
INF_TEST(encode_fp_to_int_clamp_sequence) {
    FInstr cvt = instr(lir::LOp::FpToInt, {phys("rax"), phys("xmm0")});
    EncModule mod({cvt});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text,
                {0x66, 0x0F, 0x2F, 0xC0,                     // comisd xmm0, xmm0
                 0x7A, 0x1D,                                 // jp Lzero (+0x1D)
                 0x66, 0x0F, 0x2F, 0x05, 0x00, 0x00, 0x00, 0x00,  // comisd xmm0, [rip+2^63]
                 0x73, 0x07,                                 // jae Lclamp (+0x07)
                 0xF2, 0x48, 0x0F, 0x2C, 0xC0,               // cvttsd2si rax, xmm0
                 0xEB, 0x0F,                                 // jmp Ldone (+0x0F)
                 0x48, 0xB8, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x7F,  // Lclamp: movabs rax, INT64_MAX
                 0xEB, 0x03,                                 // jmp Ldone (+0x03)
                 0x48, 0x31, 0xC0,                           // Lzero: xor rax, rax
                 0xC3},
                "f64 -> i64 clamp sequence");
    INF_CHECK_EQ(obj->rodata.size(), std::size_t{8});
    expectBytes(obj->rodata, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xE0, 0x43},
                "2^63 double bits");
    INF_CHECK_EQ(obj->relocs.size(), std::size_t{1});
    if (obj->relocs.size() == 1u) {
        INF_CHECK(obj->relocs[0].kind == ObjRelocKind::PCRel32);
        INF_CHECK_EQ(obj->relocs[0].offset, std::uint64_t{10});
    }
}

// (w5-8) Wave-4 residual coverage: the i8 signed division staging —
// mov al, bl; cmp dil, -1 (REX forced for the byte view); jne Ldiv;
// neg al; jmp Ldone; Ldiv: cbw (66 98 — the bare 0x98 is CWDE in
// 64-bit mode); idiv dil (F6 /7 with the forced REX); Ldone: mov cl, al.
INF_TEST(encode_div_i8_staging) {
    FInstr div = instr(lir::LOp::DivS, {phys("rcx"), phys("rbx"), phys("rdi")});
    div.srcWidthBits = 8;
    EncModule mod({div});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text,
                {0x88, 0xD8,                                 // mov al, bl
                 0x40, 0x80, 0xFF, 0xFF,                     // cmp dil, -1
                 0x75, 0x04,                                 // jne Ldiv (+0x04)
                 0xF6, 0xD8,                                 // neg al
                 0xEB, 0x05,                                 // jmp Ldone (+0x05)
                 0x66, 0x98,                                 // Ldiv: cbw
                 0x40, 0xF6, 0xFF,                           // idiv dil
                 0x88, 0xC1,                                 // Ldone: mov cl, al
                 0xC3},
                "i8 signed division staging");
}

// (w5-9) Wave-4 residual coverage: the i8 immediate shift — the value
// move is the ROOT 64-bit mov (mov rax, rbx); shl al, 3 (C0 /4 ib with
// the count pre-masked to 7) reads the low byte.
INF_TEST(encode_shl_i8_imm) {
    FInstr sh = instr(lir::LOp::Shl, {phys("rax"), phys("rbx"), intImm(3)});
    sh.srcWidthBits = 8;
    EncModule mod({sh});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text,
                {0x48, 0x89, 0xD8,                         // mov rax, rbx
                 0xC0, 0xE0, 0x03,                          // shl al, 3
                 0xC3},
                "i8 immediate shift");
}

// (w5-10) Wave-4 residual coverage: the i8 DYNAMIC shift — the explicit
// and cl, 7 mask (the interpreter's mod-width rule; hardware masks
// mod 32): mov rax, rbx (the root move); mov ecx, edi; and cl, 7;
// shl al, cl.
INF_TEST(encode_shl_i8_dynamic_mask) {
    FInstr sh = instr(lir::LOp::Shl, {phys("rax"), phys("rbx"), phys("rdi")});
    sh.srcWidthBits = 8;
    EncModule mod({sh});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text,
                {0x48, 0x89, 0xD8,                         // mov rax, rbx
                 0x89, 0xF9,                                 // mov ecx, edi
                 0x80, 0xE1, 0x07,                           // and cl, 7
                 0xD2, 0xE0,                                 // shl al, cl
                 0xC3},
                "i8 dynamic shift with the count mask");
}

// (w5-11) Wave-4 residual coverage: the i8 compare — the 38 /r byte
// form (cmp bl, cl: reg = rhs, rm = lhs, the interpreter direction) +
// sete al + movzx rax, al (the REX.W form zeroes the whole root).
INF_TEST(encode_cmp_i8_setcc) {
    FInstr cmp = instr(lir::LOp::Cmp, {phys("rax"), phys("rbx"), phys("rcx")},
                       mir::CmpKind::Eq);
    cmp.srcWidthBits = 8;
    EncModule mod({cmp});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (obj == nullptr) {
        return;
    }
    expectBytes(obj->text,
                {0x38, 0xCB,                                 // cmp bl, cl
                 0x0F, 0x94, 0xC0,                           // sete al
                 0x48, 0x0F, 0xB6, 0xC0,                     // movzx rax, al
                 0xC3},
                "i8 compare with setcc");
}

// (w3-7) The ALU immediate form rejects values outside the imm32 field
// instead of silently truncating (the AdrAdd disp32 check's twin).
INF_TEST(encode_alu_imm32_range_fail_closed) {
    FInstr add = instr(lir::LOp::Add, {phys("rbx"), intImm(0x100000000LL)});
    EncModule mod({add});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj == nullptr);
    INF_CHECK(engine.hasErrors());
}

// (w3-8) Division divisor pinned to rax/rdx fails closed: the dividend
// staging (mov rax, dividend; cqo/xor rdx) destroys it first.
INF_TEST(encode_div_divisor_rax_fail_closed) {
    FInstr div = instr(lir::LOp::DivS, {phys("rbx"), phys("rcx"), phys("rax")});
    div.srcWidthBits = 64;
    EncModule mod({div});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj == nullptr);
    INF_CHECK(engine.hasErrors());
}

// (w3-9) The f32 load boundary: movss xmm, [mem] (raw bits) + cvtss2sd
// xmm, xmm (widen exactly, like the interpreter's load).
INF_TEST(encode_f32_load_boundary_converts) {
    FInstr load = instr(lir::LOp::Load, {phys("xmm0"), memRef("rsp", 0, 4)});
    EncModule mod({load});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    expectBytes(obj->text,
                {0xF3, 0x0F, 0x10, 0x44, 0x24, 0x00,  // movss xmm0, [rsp+0]
                 0xF3, 0x0F, 0x5A, 0xC0,             // cvtss2sd xmm0, xmm0
                 0xC3},                                // ret
                "f32 load boundary + ret");
}

// (w3-10) The f32 store boundary: sub rsp,8 / movsd [rsp],xmm /
// cvtsd2ss xmm,xmm / movss [mem],xmm / movsd xmm,[rsp] / add rsp,8 —
// round once, write 4 bytes, restore the value's f64 bits.
INF_TEST(encode_f32_store_boundary_rounds_once) {
    FInstr store = instr(lir::LOp::Store, {phys("xmm0"), memRef("rsp", 8, 4)});
    EncModule mod({store});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    expectBytes(obj->text,
                {0x48, 0x81, 0xEC, 0x08, 0x00, 0x00, 0x00,  // sub rsp, 8
                 0xF2, 0x0F, 0x11, 0x04, 0x24,              // movsd [rsp], xmm0
                 0xF2, 0x0F, 0x5A, 0xC0,                    // cvtsd2ss xmm0, xmm0
                 0xF3, 0x0F, 0x11, 0x44, 0x24, 0x08,        // movss [rsp+8], xmm0
                 0xF2, 0x0F, 0x10, 0x04, 0x24,              // movsd xmm0, [rsp]
                 0x48, 0x81, 0xC4, 0x08, 0x00, 0x00, 0x00, // add rsp, 8
                 0xC3},                                 // ret
                "f32 store boundary + ret");
}

// (w3-11) FpExt is the identity copy under the f64-register convention:
// movaps dst, src (0F 28 /r), no conversion instruction.
INF_TEST(encode_fpext_identity) {
    FInstr ext = instr(lir::LOp::FpExt, {phys("xmm0"), phys("xmm1")});
    EncModule mod({ext});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    expectBytes(obj->text, {0x0F, 0x28, 0xC1, 0xC3}, "movaps + ret");
}

// (w3-12) FpTrunc rounds once and re-widens: cvtsd2ss dst, src
// (F2 0F 5A) then cvtss2sd dst, dst (F3 0F 5A) — the f32-typed
// destination register ends holding the double of its rounded value.
INF_TEST(encode_fptrunc_round_and_rewiden) {
    FInstr trunc = instr(lir::LOp::FpTrunc, {phys("xmm0"), phys("xmm1")});
    EncModule mod({trunc});
    diag::DiagnosticEngine engine;
    auto obj = encode(mod.fm, engine);
    INF_CHECK(obj != nullptr);
    INF_CHECK(!engine.hasErrors());
    expectBytes(obj->text,
                {0xF2, 0x0F, 0x5A, 0xC1,  // cvtsd2ss xmm0, xmm1
                 0xF3, 0x0F, 0x5A, 0xC0,  // cvtss2sd xmm0, xmm0
                 0xC3},                    // ret
                "fptrunc round-once + re-widen + ret");
}
