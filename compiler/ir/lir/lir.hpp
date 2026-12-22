// LIR: Low-Level IR (target-specific machine-operation representation).
// Contract basis: INFINITY Design Document v0.4 §8.1/§33 (stage 5). LIR is
// produced after target/ABI lowering and instruction selection, using virtual
// registers before allocation. The v0.1 milestone produces and verifies
// PRE-RA LIR and stops: instruction selection and register allocation are
// the project owner's reserved algorithms (Design §1.2, §27.2, §46.1-2) and
// are exposed only as interfaces in compiler/codegen/backend.hpp.
// Two verifier states per §33.2; this milestone implements the pre-RA state
// (the post-RA verifier is provided for contract completeness and rejects
// pre-RA-only input).
#pragma once

#include <cstdint>
#include <string>
#include <variant>
#include <vector>

#include "compiler/diagnostics/diagnostics.hpp"
#include "compiler/ir/common/ids.hpp"
#include "compiler/ir/common/type_table.hpp"
#include "compiler/ir/mir/mir.hpp"
#include "compiler/source/source_manager.hpp"

namespace infinity::target {
struct TargetMachine;  // defined in compiler/target/target_model.hpp
}

namespace infinity::ir::lir {

enum class RegClass : std::uint8_t {
    GPR32, GPR64, FPR32, FPR64,  // logical register banks of the reference
                                  // target profile (§33.6 value-kind)
};

struct VRegInfo {
    ir::VRegId id{ir::VRegId::Invalid};
    RegClass regClass{RegClass::GPR64};
    std::uint32_t widthBits{64};
    source::SourceSpan span{};  // debug/source identity (§33.6)
};

enum class FrameCategory : std::uint8_t {
    LocalSlot,      // fixed local object (§33.11)
    OutgoingArg,    // outgoing argument area
    SpillSlot,      // allocator-created (not used pre-selection in v0.1)
};

struct FrameObject {
    ir::FrameIndex index{ir::FrameIndex::Invalid};
    std::uint32_t size{0};
    std::uint32_t alignment{0};
    FrameCategory category{FrameCategory::LocalSlot};
    source::SourceSpan span{};
};

// Machine operand model (§33.5 subset).
struct MemOperand {
    ir::VRegId base{ir::VRegId::Invalid};
    std::int64_t byteOffset{0};
    std::uint32_t accessSize{0};
    std::uint32_t accessAlign{0};
};

using LOperand = std::variant<ir::VRegId, ir::RegisterId, std::int64_t,
                              double, ir::BlockId, ir::SymbolId,
                              ir::FrameIndex, MemOperand>;

enum class LOp : std::uint16_t {
    // Pseudo-machine ops of the reference profile (descriptive target
    // descriptors live in the target model; §33.8 descriptors are data).
    MovImm, Mov,
    Add, Sub, Mul, DivU, DivS,   // width by vreg class; wrap recorded
    And, Or, Xor, Shl, ShrS, ShrU,
    Neg, Not,
    FAdd, FSub, FMul, FDiv,
    Cmp,
    BrCond, Br,
    Ret,
    Load,                       // MemOperand -> vreg
    Store,                      // vreg -> MemOperand
    Call,                       // callee + arg vregs + result vreg
    FrameAddr,                  // FrameIndex -> address vreg
    FrameLoad, FrameStore,      // frame-object access forms
    GlobalAddr,
    AdrAdd,                     // address + byte offset
    CallFrameSetup              // §33.12 pseudo: call-frame setup marker with
                                // defined expansion stage (frame lowering)
};

struct LInstr {
    ir::InstructionId id{ir::InstructionId::Invalid};
    LOp op{LOp::Mov};
    std::vector<LOperand> operands;
    ir::VRegId result{ir::VRegId::Invalid};
    RegClass resultClass{RegClass::GPR64};
    source::SourceSpan span{};   // provenance (§33.3)
};

struct LBlock {
    ir::BlockId id{ir::BlockId::Invalid};
    std::vector<LInstr> instrs;  // last instruction is the terminator
};

struct LFunction {
    ir::FunctionId function{ir::FunctionId::Invalid};
    std::string name;
    std::vector<VRegInfo> vregs;         // pre-RA virtual registers (§33.6)
    std::vector<FrameObject> frame;      // frame objects (§33.11)
    std::vector<LBlock> blocks;
    source::SourceSpan span{};
};

struct LModule {
    std::vector<LFunction> functions;
    std::vector<std::pair<ir::SymbolId, ir::TypeId>> globals;
    bool isPostRA{false};  // pre-RA in the v0.1 milestone (§33.2)
};

// MIR -> pre-RA LIR lowering. This is the delegated boundary of the pipeline:
// the lowering performs target-independent legalization of the v0.1 subset
// (byte-offset pointer arithmetic, frame objects for alloca slots, logical
// register classes) into machine-op form per §27.4, but does NOT perform
// the owner-reserved instruction-selection algorithm; the emitted op set is
// the reference profile's documented machine-op vocabulary.
[[nodiscard]] std::unique_ptr<LModule> lowerToLIR(const mir::MModule&,
                                                 const semantic::AnalysisResult&,
                                                 ir::TypeTable&,
                                                 const target::TargetMachine&,
                                                 diag::DiagnosticEngine&);

// Deterministic textual dump (§28.6) in the §32.15 LIR style.
[[nodiscard]] std::string dump(const LModule&, const ir::TypeTable&);

// Verifier, pre-RA state (§33.2/§33.14): every opcode exists in the target
// description; operands satisfy their descriptors; every vreg has a valid
// class; frame references use valid frame indices; blocks are terminated;
// calls carry complete ABI information via the ABISignature table; no
// generic MIR ops remain; provenance present.
[[nodiscard]] logical::VerificationResult verifyPreRA(const LModule&,
                                                      const target::TargetMachine&,
                                                      const ir::TypeTable&);

// Post-RA verifier (contract completeness, §33.2): rejects any function
// containing an unassigned virtual register.
[[nodiscard]] logical::VerificationResult verifyPostRA(const LModule&,
                                                       const target::TargetMachine&);

}  // namespace infinity::ir::lir
