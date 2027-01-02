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
#include <memory>
#include <string>
#include <variant>
#include <vector>

#include "compiler/abi/abi.hpp"
#include "compiler/diagnostics/diagnostics.hpp"
#include "compiler/ir/common/ids.hpp"
#include "compiler/ir/common/type_table.hpp"
#include "compiler/ir/common/verifier.hpp"
#include "compiler/ir/logical/logical_ir.hpp"
#include "compiler/ir/mir/mir.hpp"
#include "compiler/source/source_manager.hpp"
#include "compiler/target/target_model.hpp"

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
    // §33.6 additive constraint records. Defaults express "no constraint";
    // the verifiers check well-formedness (fixed register in class and not
    // reserved; tied relation acyclic-in-the-small, same class; widths
    // consistent with the class bank).
    ir::RegisterId fixedPhysReg{ir::RegisterId::Invalid};  // fixed-register requirement
    ir::VRegId tiedTo{ir::VRegId::Invalid};  // tied-operand relation: same location
    bool earlyClobber{false};                // §33.6 early-clobber constraint
    bool lateUse{false};                     // §33.6 late-use constraint
    ir::VRegId subregOf{ir::VRegId::Invalid};  // optional subregister view
    ir::RegisterId assignedPhys{ir::RegisterId::Invalid};  // §33.2 post-RA assignment
};

enum class FrameCategory : std::uint8_t {
    LocalSlot,      // fixed local object (§33.11)
    OutgoingArg,    // outgoing argument area
    SpillSlot,      // allocator-created (not used pre-selection in v0.1)
    CalleeSaveSlot, // callee-saved register save slot (§33.11)
    IncomingArg,    // incoming argument home (§33.11)
};

struct FrameObject {
    ir::FrameIndex index{ir::FrameIndex::Invalid};
    std::uint32_t size{0};
    std::uint32_t alignment{0};
    FrameCategory category{FrameCategory::LocalSlot};
    source::SourceSpan span{};
};

// Machine operand model (§33.5). The variant covers the full §33.5 set:
// virtual/physical register, integer and floating immediates, basic-block
// reference, global/external symbol reference, stack-frame index, register
// mask (§33.9 call clobbers), machine memory operand (§33.10),
// relocation-bearing address operand, and metadata/debug operand.
struct MemOperand {
    ir::VRegId base{ir::VRegId::Invalid};
    ir::VRegId index{ir::VRegId::Invalid};  // §33.10 index register (optional)
    std::uint8_t scale{1};                 // §33.10 scale (1/2/4/8)
    std::int64_t byteOffset{0};            // §33.10 displacement
    std::uint32_t accessSize{0};
    std::uint32_t accessAlign{0};
};

// Register mask (§33.5/§33.9): bit i set = the physical register with target
// model index i is clobbered by the call; the complement is the preserved
// set. Mask bits cover the root allocation registers of the profile
// (64-bit GPR roots and XMM roots; reference profile: bits 0..15 GPR,
// bits 32..47 XMM).
struct RegMaskOperand {
    std::uint64_t clobbered{0};
};

// Relocation-bearing address operand (§33.5, §33.10 relocation kind).
enum class RelocKind : std::uint8_t {
    Abs64,      // absolute 64-bit address (R_X86_64_64 form)
    PCRel32,    // 32-bit PC-relative displacement (R_X86_64_PC32 form)
    GotPCRel32, // 32-bit PC-relative through the GOT (R_X86_64_GOTPCREL)
    PltRel32,   // 32-bit PC-relative through the PLT (R_X86_64_PLT32)
};
struct RelocOperand {
    ir::SymbolId symbol{ir::SymbolId::Invalid};
    RelocKind kind{RelocKind::Abs64};
    std::int64_t addend{0};
};

// Metadata/debug operand (§33.5). The tracked common ID set has no
// MetadataId in v0.1, so the operand carries its kind and the source
// provenance record directly (recorded in docs/decisions.md).
enum class LirMetadataKind : std::uint8_t { DebugLocation, CallSite };
struct MetadataOperand {
    LirMetadataKind kind{LirMetadataKind::DebugLocation};
    source::SourceSpan span{};
};

using LOperand = std::variant<ir::VRegId, ir::RegisterId, std::int64_t,
                              double, ir::BlockId, ir::SymbolId,
                              ir::FrameIndex, MemOperand, RegMaskOperand,
                              RelocOperand, MetadataOperand>;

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
    Call,                       // callee + arg vregs + result vreg. callee set
                                // = direct call; callee Invalid with
                                // operands[0] = target vreg = indirect call
                                // through a function pointer (v0.3, §16.10)
    FrameAddr,                  // FrameIndex -> address vreg
    FrameLoad, FrameStore,      // frame-object access forms
    GlobalAddr,
    FnAddr,                     // v0.3: function address as a GPR64 value
                                // (callee field set); relocation to the
                                // function's code label at final encoding
    AdrAdd,                     // address + byte offset
    CallFrameSetup,             // §33.12 pseudo: call-frame setup marker with
                                // defined expansion stage (frame lowering)
    Unreachable,                // §32.5 terminator: no defined continuation
    // Cast legalizations of MIR Cast (§32.7): fixed mechanical forms, each a
    // documented vocabulary op; pseudos carry their expansion stage in the
    // target descriptor (§33.12).
    Sext, Zext, Trunc,          // integer widen/narrow moves
    FpExt, FpTrunc,             // floating widen/narrow moves
    IntToFp, FpToInt            // bank-crossing conversions (pseudos)
};

struct LInstr {
    ir::InstructionId id{ir::InstructionId::Invalid};
    LOp op{LOp::Mov};
    std::vector<LOperand> operands;
    ir::VRegId result{ir::VRegId::Invalid};
    RegClass resultClass{RegClass::GPR64};
    mir::CmpKind cmpKind{mir::CmpKind::Eq};  // relation carried from MIR Cmp
    // v0.4 additive: operand signedness of the compared values (the MIR
    // Cmp relation is signedness-agnostic; the semantic operand types
    // decide — interpreter/wave-3 399_signed_compare). false = unsigned or
    // unknown; the encoders signed setcc forms require it. Not printed by
    // the dump (the dump format stays pinned by the goldens).
    bool cmpSigned{false};
    // v0.4 wave 3 additive: operand signedness of the IntToFp source (the
    // MIR conversion is signedness-agnostic; the semantic source type
    // decides — the interpreter converts unsigned operands as u64/u32).
    // false = signed or unknown. Not printed by the dump (the dump format
    // stays pinned by the goldens).
    bool srcUnsigned{false};
    // v0.4 wave 5 additive: the IntToFp TARGET is f32 (the cast destination
    // repr is f32 — widthFor(toRepr) == 32). The interpreter converts
    // int -> f32 with ONE direct rounding; routing through the f64 payload
    // and narrowing at the store rounds twice (observable for |x| > 2^53 —
    // the recorded counterexamples: i64 0x00400000BFFFFFFE and u64
    // 0x8000017FFFFFFC00). The encoder uses the flag to convert at the
    // f32 precision directly (cvtsi2ss; an exact integer-grid sequence for
    // u64 with the top bit set). Not printed by the dump (the dump format
    // stays pinned by the goldens).
    bool dstF32{false};
    ir::FunctionId callee{ir::FunctionId::Invalid};  // direct-call callee
    // §33.9: calls reference their ABISignature (index into
    // LFunction::abiSignatures) so caller and callee lower from one record.
    static constexpr std::uint32_t kNoAbiSignature = 0xFFFFFFFFu;
    std::uint32_t abiSignature{kNoAbiSignature};
    source::SourceSpan span{};   // provenance (§33.3)
};

struct LBlock {
    ir::BlockId id{ir::BlockId::Invalid};
    std::vector<LInstr> instrs;  // last instruction is the terminator
};

// §33.3 callee-saved register information: which physical register was saved
// in which frame slot (post-RA record; §33.15 allocator output contract).
struct CalleeSaveRecord {
    ir::RegisterId reg{ir::RegisterId::Invalid};
    ir::FrameIndex slot{ir::FrameIndex::Invalid};
};

struct LFunction {
    ir::FunctionId function{ir::FunctionId::Invalid};
    std::string name;
    std::vector<VRegInfo> vregs;         // pre-RA virtual registers (§33.6)
    std::vector<FrameObject> frame;      // frame objects (§33.11)
    std::vector<LBlock> blocks;
    // ABI signature table (§33.3/§33.9): entry 0 is the function's own
    // signature; call sites append theirs. Single source of truth for
    // caller/callee lowering (§35.6).
    std::vector<abi::ABISignature> abiSignatures;
    std::vector<CalleeSaveRecord> calleeSaves;  // §33.3/§33.15 output
    source::SourceSpan span{};
};

struct LModule {
    std::vector<LFunction> functions;
    std::vector<std::pair<ir::SymbolId, ir::TypeId>> globals;
    bool isPostRA{false};  // pre-RA in the v0.1 milestone (§33.2)
    // v0.2 string-literal data backing the synthesized const-global
    // symbols; same content and order as the MIR module's stringData.
    std::vector<std::pair<ir::SymbolId, std::string>> stringData;
    // v0.3: extern "C" declarations (§21.1) carried as addressable function
    // identities (function-table order, deterministic) so FnAddr of an
    // extern (`&puts`) resolves in the pre-RA verifier. Externs have no
    // body and are not lowered as LFunctions; direct calls reference them
    // by FunctionId exactly as before (no ABI change).
    std::vector<ir::FunctionId> externFns;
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

// §28.5/§33.2 VerifierContext-based verifiers (additive declarations): the
// canonical verification model. They collect ALL findings through
// ctx.fail() (never early-return, never throw), are pure observers, and
// report the owning function, object class and ID, failed invariant, and
// best available source provenance. The boolean verifyPreRA/verifyPostRA
// entry points above are thin wrappers over these.
void verifyModulePreRA(const LModule&, const target::TargetMachine&,
                       const ir::TypeTable&, const ir::VerifierContext&);
void verifyFunctionPreRA(const LFunction&, const target::TargetMachine&,
                         const ir::TypeTable&, const ir::VerifierContext&);
void verifyModulePostRA(const LModule&, const target::TargetMachine&,
                        const ir::VerifierContext&);
void verifyFunctionPostRA(const LFunction&, const target::TargetMachine&,
                          const ir::VerifierContext&);

// Maps a reference-profile machine opcode to its §33.8 descriptor in the
// selected target description (null if the target has no such opcode).
[[nodiscard]] const target::InstrDesc* descriptorOf(const target::TargetMachine&,
                                                    LOp);

}  // namespace infinity::ir::lir
