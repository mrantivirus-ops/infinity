// Target description and machine model.
// Contract basis: INFINITY Design Document v0.4 §34. The target description
// is declarative target data, never inferred from the build host (§27.3.3,
// §34.2: "The compiler must not use the compiler host's features as the
// compilation target unless host-target mode is explicitly selected").
// The v0.1 milestone declares one reference profile, x86_64-sysv-elf (§35.14),
// selected explicitly on the command line.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "compiler/ir/common/type_table.hpp"

namespace infinity::target {

// §34.4 register banks of the reference profile.
enum class RegBank : std::uint8_t { GPR, FPR, Flags, Any };

// Logical register banks of the reference profile (§34.4 descriptive data).
struct PhysReg {
    std::string name;      // e.g. "rdi"
    std::uint32_t encoding{0};
    bool isReserved{false};
    RegBank bank{RegBank::GPR};                 // §33.7 bank membership
    std::uint32_t widthBits{64};                // §33.7 width
    ir::RegisterId root{ir::RegisterId::Invalid};  // widest aliasing view
};

// §34.3 data-layout query result.
struct FieldLayout {
    std::uint32_t offset{0};
    std::uint32_t size{0};
    ir::TypeId type{ir::TypeId::Invalid};
};
struct TypeLayout {
    std::uint32_t sizeBytes{0};
    std::uint32_t abiAlignBytes{0};
    std::uint32_t preferredAlignBytes{0};
    std::uint32_t tailPaddingBytes{0};
    // §36.1 array stride: element allocation size. Zero for non-arrays.
    // v0.2 additive field (recorded in docs/decisions.md).
    std::uint32_t strideBytes{0};
    std::vector<FieldLayout> fields;
};

// §33.8/§34.5 instruction-descriptor operand slots (declarative data).
enum class OpdSlotKind : std::uint8_t {
    Reg,           // virtual or physical register operand
    Imm,           // integer or floating immediate (by result class)
    IntImm,
    FpImm,
    BlockRef,      // machine basic-block reference
    FrameIdx,      // abstract stack-frame index (§33.11)
    SymbolRef,     // global/external symbol reference
    SymbolOrReloc, // symbol or relocation-bearing address operand
    RegMaskOp,     // register mask (§33.9)
    MemOp,         // machine memory operand (§33.10)
    RelocOp,       // relocation-bearing address operand
    MetadataOp,    // metadata/debug operand
};
struct OpdSpec {
    OpdSlotKind kind{OpdSlotKind::Reg};
    RegBank bank{RegBank::Any};        // required bank for Reg slots
    bool widthMustMatchResult{false};
};
enum class ExpansionStage : std::uint8_t {
    None,            // directly encodable machine op
    FrameLowering,   // expanded when frame indices become offsets
    FinalEncoding,   // expanded during final pseudo expansion (§33.12)
};
struct InstrDesc {
    std::uint16_t opcode{0};
    const char* mnemonic{""};
    RegBank resultBank{RegBank::Any};
    std::uint32_t resultWidthBits{0};  // 0 = any width
    bool hasResult{false};
    bool uniformRegClass{true};  // result and explicit Reg operands share one class
    bool variadic{false};        // leading Reg operands, arity from ABISignature
    std::vector<OpdSpec> operands;         // fixed slots after the variadic prefix
    std::vector<ir::RegisterId> implicitUses;  // §33.8 implicit uses
    std::vector<ir::RegisterId> implicitDefs;  // §33.8 implicit defs
    bool isCall{false};
    bool isReturn{false};
    bool isBranch{false};
    bool isTerminator{false};
    bool mayLoad{false};
    bool mayStore{false};
    bool hasSideEffects{false};
    bool isPseudo{false};
    ExpansionStage expansion{ExpansionStage::None};
};

struct TargetMachine {
    std::string triple{"x86_64-sysv-elf"};      // §35.14 profile identity
    std::string abiProfile{"x86_64-sysv-elf"};
    std::uint32_t pointerSize{8};               // LP64 data model
    bool littleEndian{true};
    std::uint32_t stackAlignment{16};           // 16-byte call-boundary align
    // GP argument register sequence (SysV psABI, §35.14): rdi, rsi, rdx,
    // rcx, r8, r9; result in rax. FP argument/result bank: xmm0-xmm7.
    // Callee-saved: rbx, rbp, r12-r15.
    std::vector<std::string> gpArgRegs{"rdi", "rsi", "rdx", "rcx", "r8", "r9"};
    std::vector<std::string> fpArgRegs{"xmm0", "xmm1", "xmm2", "xmm3",
                                       "xmm4", "xmm5", "xmm6", "xmm7"};
    std::string intResultReg{"rax"};
    std::string fpResultReg{"xmm0"};
    std::vector<std::string> calleeSaved{"rbx", "rbp", "r12", "r13", "r14", "r15"};

    // Layout service (§34.3). Sizes/alignments of the v0.1 scalar subset
    // under the reference profile's LP64 data model.
    [[nodiscard]] std::uint32_t sizeOfScalar(ir::PrimKind) const;
    [[nodiscard]] std::uint32_t alignOfScalar(ir::PrimKind) const;
    [[nodiscard]] std::uint32_t pointerAlign() const { return pointerSize; }

    // ---- §34 additive descriptive queries (target data, never host data) --
    // §34.3 layout queries: size, ABI alignment, preferred alignment, field
    // offsets, tail padding. v0.2: handles semantic composite types
    // (struct §36.3, union §36.4, array §36.5, enum as its recorded i32
    // representation).
    [[nodiscard]] TypeLayout layoutOfType(ir::TypeId, const ir::TypeTable&) const;
    // C-style sequential compound layout for ABI descriptors (kept as the
    // §34.3 aggregate service over an explicit member list; struct layout
    // follows the identical sequential rule).
    [[nodiscard]] TypeLayout layoutCompound(const std::vector<ir::TypeId>& members) const;

    // §33.7/§34.4 register model queries.
    [[nodiscard]] ir::RegisterId registerByName(std::string_view) const;
    [[nodiscard]] const PhysReg* tryRegInfo(ir::RegisterId) const;
    [[nodiscard]] bool isReserved(ir::RegisterId) const;
    [[nodiscard]] bool aliases(ir::RegisterId, ir::RegisterId) const;  // subregister aliasing
    [[nodiscard]] ir::RegisterId subRegister(ir::RegisterId, std::uint32_t widthBits) const;
    [[nodiscard]] bool inBank(ir::RegisterId, RegBank) const;
    [[nodiscard]] std::vector<ir::RegisterId> bankRegisters(RegBank, std::uint32_t widthBits) const;
    [[nodiscard]] std::vector<ir::RegisterId> reservedRegisters() const;
    [[nodiscard]] std::vector<ir::RegisterId> gpArgRegisterIds() const;
    [[nodiscard]] std::vector<ir::RegisterId> fpArgRegisterIds() const;
    [[nodiscard]] std::vector<ir::RegisterId> calleeSavedRegisterIds() const;
    [[nodiscard]] std::vector<ir::RegisterId> callerClobberedRegisterIds() const;
    [[nodiscard]] ir::RegisterId intResultRegisterId() const;
    [[nodiscard]] ir::RegisterId fpResultRegisterId() const;

    // §35.7/§35.14 profile stack facts.
    [[nodiscard]] std::uint32_t minStackArgAlign() const { return 8; }
    [[nodiscard]] std::uint32_t redZoneBytes() const { return 128; }

    // §34.5 instruction database (descriptors are data, not selection).
    [[nodiscard]] const InstrDesc* tryInstrDesc(std::uint16_t opcode) const;
    [[nodiscard]] std::size_t instrDescCount() const;

    // Descriptive-table integrity: every configured name resolves, argument
    // registers are allocatable and not callee-saved, callee-saved registers
    // are non-reserved GPR roots, reserved registers exist.
    [[nodiscard]] bool checkConsistency(std::string* why) const;
};

[[nodiscard]] const TargetMachine& referenceTarget();

}  // namespace infinity::target
