// Object and final-machine emission model shared by the v0.4 native
// backend chain.
// Contract basis: INFINITY Design Document v0.5 §27.4 (pipeline after
// allocated LIR), §33.2 (post-RA state; frame indices resolve during frame
// lowering), §38 (object files, relocation, linking), §43.1 (source tree),
// §45 Phase H, §46 (owner-selected algorithms recorded in
// docs/decisions.md: bidirectional instruction selection; iterated
// register coalescing).
//
// Component responsibilities over this model:
//   machine finalization (compiler/passes/machine_finalization/) produces
//     FinalModule from the allocated post-RA LModule: frame offsets
//     assigned, prologue/epilogue inserted, call frames expanded, pseudo
//     operands resolved into encodable form.
//   the x86_64 encoder (compiler/codegen/encoding/) consumes FinalModule
//     and produces ObjModule bytes and relocations.
//   the ELF64 object writer (compiler/codegen/object_writer/) consumes
//     ObjModule and writes the relocatable object file.
//   the linker driver (compiler/codegen/linker_driver/) links the object
//     with the runtime shim through the documented driver interface
//     (§38.6 step 1) and records the platform linker command.
//
// This header defines ONLY data contracts. It contains no target data and
// no algorithms (§27.3.5: stable input contracts; the owner's selected
// algorithms live behind the codegen::InstructionSelector and
// codegen::RegisterAllocator interfaces in backend.hpp).
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "compiler/ir/common/ids.hpp"
#include "compiler/ir/lir/lir.hpp"
#include "compiler/ir/mir/mir.hpp"
#include "compiler/source/source_manager.hpp"

namespace infinity::codegen {

// ---- Final machine function (after frame lowering; §27.4) --------------
//
// Operand conventions per lir::LOp (post-RA; results are physical
// registers recorded as the FIRST operand wherever the vocabulary op has
// a result):
//   Mov/MovImm/Add/Sub/Mul/DivU/DivS/And/Or/Xor/Shl/ShrS/ShrU/Neg/Not/
//   FAdd/FSub/FMul/FDiv/Sext/Zext/Trunc/FpExt/FpTrunc/IntToFp/FpToInt/
//   Load: [result, source operands...].
//   Store: [value, MemRef] (no result).
//   Cmp: [result, lhs, rhs] with cmpKind; result is the byte/word
//        materialization target of the emitted compare sequence.
//   Br: [BlockLabel]. BrCond: [condition reg, BlockLabel(true),
//        BlockLabel(false)] — both edges explicit so block layout order
//        cannot change semantics (the encoder emits test/jne + jmp).
//   Ret: [] (the epilogue is emitted by finalization).
//   Call (direct): [result?, argument registers...] with calleeSymbol set;
//   Call (indirect): [target reg, argument registers..., result?] with
//   calleeSymbol = kIndirectCall — the result records LAST for this form
//   because operands[0] is pinned to the target register.
//   FnAddr: [result, SymbolRef].
//   GlobalAddr: [result, SymbolRef] (relocation at encoding).
//   Unreachable: [].

// Resolved memory reference: physical base register, optional physical
// index register with scale 1/2/4/8, and byte displacement (§33.10 with the
// frame index resolved per §33.2 state 2).
struct FMemRef {
    ir::RegisterId base{ir::RegisterId::Invalid};
    ir::RegisterId index{ir::RegisterId::Invalid};
    std::uint8_t scale{1};
    std::int32_t disp{0};
    std::uint32_t accessSize{0};  // byte width of the access
};

// Operand of a final machine instruction.
struct FOperand {
    enum class Kind : std::uint8_t {
        PhysReg,     // ir::RegisterId view (width carried by the opcode
                     // and the register's bank; see the target database)
        IntImm,      // integer immediate (width decided at encoding)
        FpImm,      // floating immediate (materialized through rodata)
        BlockLabel,  // intra-function branch target (block ordinal)
        SymbolRef,   // index into FinalModule::symbols
        MemRef,      // resolved memory reference
    };
    Kind kind{Kind::PhysReg};
    ir::RegisterId reg{ir::RegisterId::Invalid};
    std::int64_t intImm{0};
    double fpImm{0.0};
    std::uint32_t blockLabel{0};
    std::uint32_t symbolIndex{0};
    FMemRef mem;
};

// One final machine instruction. `op` stays in the lir::LOp vocabulary;
// the encoder interprets the opcode/operand combination and performs the
// documented pseudo expansion (§33.12) of vocabulary forms into x86_64
// encodings. The owner's instruction selection algorithm has already run
// (it produced the pre-RA LModule this stream derives from).
struct FInstr {
    ir::lir::LOp op{ir::lir::LOp::Mov};
    std::vector<FOperand> operands;
    ir::mir::CmpKind cmpKind{ir::mir::CmpKind::Eq};
    // Direct call: symbol index of the callee; kIndirectCall marks an
    // indirect call whose first operand is the target register.
    static constexpr std::uint32_t kIndirectCall = 0xFFFFFFFFu;
    std::uint32_t calleeSymbol{0};
    // Stack argument bytes the call site reserves, outgoing area rounded
    // to the 16 byte call boundary (§35.7/§37.4; recorded ledger decision).
    std::uint32_t stackArgBytes{0};
    // Value widths in bits (§33.5 operand "machine-level type/width"):
    // dstWidthBits from the result vreg, srcWidthBits from the first vreg
    // operand. Zero means "unspecified" (widths derive from the opcode and
    // the register bank). Cast/extension forms (Sext/Zext/Trunc, bank
    // crossings) REQUIRE both widths; loads/stores carry accessSize on the
    // memory reference instead.
    std::uint16_t dstWidthBits{0};
    std::uint16_t srcWidthBits{0};
    // Operand signedness of the compared values (v0.4: the MIR relation is
    // signedness-agnostic; the semantic operand types decide). False =
    // unsigned or unknown.
    bool cmpSigned{false};
    // Operand signedness of the IntToFp source (v0.4 wave 3): the MIR
    // conversion is signedness-agnostic; the semantic source type decides
    // (interpreter int-to-float converts the unsigned bits as u64/u32).
    // False = signed or unknown (the pre-existing default keeps the signed
    // cvtsi2sd convention).
    bool srcUnsigned{false};
    // IntToFp target is f32 (v0.4 wave 5): the encoder converts at f32
    // precision directly (single rounding, matching the interpreter);
    // false = f64 target (or unspecified) keeps the f64 convention.
    bool dstF32{false};
    source::SourceSpan span{};  // provenance (§27.3.6)
};

struct FFunction {
    std::string name;  // symbol name in FinalModule::symbols
    std::uint32_t symbolIndex{0};
    // Block ordinals referenced by BlockLabel operands appear in this
    // order in the instruction stream; labels are per function.
    std::uint32_t blockCount{0};
    std::vector<FInstr> instrs;  // prologue first, epilogue last
    source::SourceSpan span{};
};

// ---- Shared symbol/relocation/object model (§38.2-§38.4) --------------

enum class ObjSection : std::uint8_t { Text, Rodata, Data, Bss };

struct ObjSymbol {
    enum class Kind : std::uint8_t { Function, Object, External };
    std::string name;
    Kind kind{Kind::External};
    bool defined{true};              // false: undefined external reference
    ObjSection section{ObjSection::Text};
    std::uint64_t offset{0};        // within its section (defined only)
    std::uint64_t size{0};
    std::uint32_t alignment{1};
};

// Relocation kinds of the x86_64-sysv-elf profile (§38.4; mapped to
// R_X86_64_64 / R_X86_64_PC32 / R_X86_64_GOTPCREL / R_X86_64_PLT32 by
// the object writer).
enum class ObjRelocKind : std::uint8_t {
    Abs64,
    PCRel32,
    GotPCRel32,
    PltRel32,
};

struct ObjReloc {
    ObjSection section{ObjSection::Text};
    std::uint64_t offset{0};        // place of the relocation within section
    std::uint32_t symbolIndex{0};   // index into the symbol table
    ObjRelocKind kind{ObjRelocKind::Abs64};
    std::int64_t addend{0};
};

// Final module: finalized machine functions plus module-level data.
struct FinalModule {
    std::vector<FFunction> functions;
    // String literal storage (§28.6 textual forms; const globals).
    std::vector<std::pair<std::uint32_t, std::string>> stringData;
    // Zero initialized global objects (initializers remain the recorded
    // v0.1 HIR contract gap; see docs/decisions.md).
    struct GlobalObject {
        std::uint32_t symbolIndex{0};
        std::uint64_t size{0};
        std::uint32_t alignment{8};
    };
    std::vector<GlobalObject> globals;
    std::vector<ObjSymbol> symbols;  // shared table; index = symbolIndex
    std::string entrySymbol{"main"};
};

// Encoded module: the object writer's complete input.
struct ObjModule {
    std::vector<std::uint8_t> text;
    std::vector<std::uint8_t> rodata;
    std::vector<std::uint8_t> data;
    std::uint64_t bssSize{0};
    std::vector<ObjSymbol> symbols;
    std::vector<ObjReloc> relocs;
    std::string entrySymbol{"main"};
};

}  // namespace infinity::codegen
