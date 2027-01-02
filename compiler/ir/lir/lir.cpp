// LIR implementation: MIR -> pre-RA LIR lowering, deterministic dump, and the
// pre-RA / post-RA verifiers.
// Contract basis: INFINITY Design Document v0.4 §8.1/§33 (stage 5), §27.4
// (delegated lowering boundary), §27.3 rule 2 (every stage is verifiable),
// §28.5 (verification model: findings name the owning function, object class
// and ID, failed invariant, and source provenance), §28.6 (deterministic
// textual dump), §32.15 (dump style), §33.14 (pre-RA invariants), §33.8/
// §34.5 (instruction descriptors are declarative target data), §35.6
// (ABISignature is the single source of truth for caller and callee
// lowering).
//
// Boundary statement (Design §1.2, §27.2, §33.15-33.16, §46.1-2): this file
// performs only the DELEGATED part of target lowering: a mechanical 1:1
// mapping of the v0.1 MIR subset onto the reference profile's documented
// machine-op vocabulary (§33.8 descriptor database), plus mechanical
// legalization — frame objects for alloca slots, byte-offset pointer
// arithmetic, logical register classes from semantic types, ABI
// argument/result register copies, call-clobber masks, and the algebraic
// remainder expansion. It implements no instruction-selection and no
// register-allocation algorithm; those are owner-reserved and exposed only
// as interfaces in compiler/codegen/backend.hpp.
//
// v0.3 (Design §16.8/§16.10, PROPOSED; recorded in docs/decisions.md): the
// delegated subset additionally covers MIR FnAddr (a function's code
// address as a GPR64 value; the relocation belongs to final encoding),
// indirect calls (callee Invalid, the target vreg in operands[0], and an
// ABISignature record built from the fn-ptr type — the same one-record
// mechanism direct calls use, §33.9/§35.6), and distinct-typed values,
// whose vreg class/width, frame-object size/alignment, and cast decisions
// come from the UNWRAPPED representation (§16.8: layout = repr's layout;
// size/alignment queries delegate to the target layout service, which
// unwraps). A distinct <-> repr cast is a representation-preserving
// reinterpretation: equal representation widths lower to Mov.
//
// Value mapping (§33.6): every MIR ValueId of a function maps to one
// VRegId, allocated deterministically in first-encounter order over the
// block/parameter/instruction walk. Register classes come from the semantic
// type through the target data-layout service: f32 -> FPR32, f64 -> FPR64,
// pointers/i64/u64/size/uintptr -> GPR64 (width 64), <=4-byte integers and
// bool -> GPR32 with the exact storage width (bool occupies 8 storage bits;
// its logical width of 1 is a type-system fact, not a machine-operand
// width). Lowering temporaries (remainder expansion, width widening, the
// return-value pin) get fresh vregs in emission order after their cause.
#include "compiler/ir/lir/lir.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "compiler/frontend/token.hpp"

namespace infinity::ir::lir {
namespace {

using target::InstrDesc;
using target::OpdSlotKind;
using target::OpdSpec;
using target::RegBank;

// ---------------------------------------------------------------------------
// Small shared helpers
// ---------------------------------------------------------------------------

constexpr std::uint32_t raw(ir::VRegId id) noexcept {
    return static_cast<std::uint32_t>(id);
}
constexpr std::uint32_t raw(ir::ValueId id) noexcept {
    return static_cast<std::uint32_t>(id);
}
constexpr std::uint32_t raw(ir::BlockId id) noexcept {
    return static_cast<std::uint32_t>(id);
}
constexpr std::uint32_t raw(ir::InstructionId id) noexcept {
    return static_cast<std::uint32_t>(id);
}
constexpr std::uint32_t raw(ir::RegisterId id) noexcept {
    return static_cast<std::uint32_t>(id);
}
constexpr std::uint32_t raw(ir::SymbolId id) noexcept {
    return static_cast<std::uint32_t>(id);
}
constexpr std::uint32_t raw(ir::FunctionId id) noexcept {
    return static_cast<std::uint32_t>(id);
}
constexpr std::int32_t raw(ir::FrameIndex id) noexcept {
    return static_cast<std::int32_t>(id);
}

// Reference-profile mnemonics, mirroring the §33.8 descriptor database of
// target_model.cpp (the dump takes no TargetMachine, so the vocabulary is
// mirrored locally; both spell from the same documented table).
std::string_view mnemonic(LOp op) noexcept {
    switch (op) {
        case LOp::MovImm: return "movimm";
        case LOp::Mov: return "mov";
        case LOp::Add: return "add";
        case LOp::Sub: return "sub";
        case LOp::Mul: return "mul";
        case LOp::DivU: return "divu";
        case LOp::DivS: return "divs";
        case LOp::And: return "and";
        case LOp::Or: return "or";
        case LOp::Xor: return "xor";
        case LOp::Shl: return "shl";
        case LOp::ShrS: return "shrs";
        case LOp::ShrU: return "shru";
        case LOp::Neg: return "neg";
        case LOp::Not: return "not";
        case LOp::FAdd: return "fadd";
        case LOp::FSub: return "fsub";
        case LOp::FMul: return "fmul";
        case LOp::FDiv: return "fdiv";
        case LOp::Cmp: return "cmp";
        case LOp::BrCond: return "brcond";
        case LOp::Br: return "br";
        case LOp::Ret: return "ret";
        case LOp::Load: return "load";
        case LOp::Store: return "store";
        case LOp::Call: return "call";
        case LOp::FrameAddr: return "frameaddr";
        case LOp::FrameLoad: return "frameload";
        case LOp::FrameStore: return "framestore";
        case LOp::GlobalAddr: return "globaladdr";
        case LOp::FnAddr: return "fnaddr";
        case LOp::AdrAdd: return "adradd";
        case LOp::CallFrameSetup: return "callframesetup";
        case LOp::Unreachable: return "unreachable";
        case LOp::Sext: return "sext";
        case LOp::Zext: return "zext";
        case LOp::Trunc: return "trunc";
        case LOp::FpExt: return "fpext";
        case LOp::FpTrunc: return "fptrunc";
        case LOp::IntToFp: return "inttofp";
        case LOp::FpToInt: return "fptoint";
    }
    return "?op";
}

std::string_view cmpKindName(mir::CmpKind kind) noexcept {
    switch (kind) {
        case mir::CmpKind::Eq: return "eq";
        case mir::CmpKind::Ne: return "ne";
        case mir::CmpKind::Lt: return "lt";
        case mir::CmpKind::Le: return "le";
        case mir::CmpKind::Gt: return "gt";
        case mir::CmpKind::Ge: return "ge";
    }
    return "?cmp";
}

std::string_view regClassName(RegClass regClass) noexcept {
    switch (regClass) {
        case RegClass::GPR32: return "gpr32";
        case RegClass::GPR64: return "gpr64";
        case RegClass::FPR32: return "fpr32";
        case RegClass::FPR64: return "fpr64";
    }
    return "?class";
}

std::string_view frameCategoryName(FrameCategory category) noexcept {
    switch (category) {
        case FrameCategory::LocalSlot: return "local";
        case FrameCategory::OutgoingArg: return "outgoing";
        case FrameCategory::SpillSlot: return "spill";
        case FrameCategory::CalleeSaveSlot: return "calleesave";
        case FrameCategory::IncomingArg: return "incoming";
    }
    return "?frame";
}

std::string_view relocKindName(RelocKind kind) noexcept {
    switch (kind) {
        case RelocKind::Abs64: return "abs64";
        case RelocKind::PCRel32: return "pcrel32";
        case RelocKind::GotPCRel32: return "gotpcrel32";
        case RelocKind::PltRel32: return "pltrel32";
    }
    return "?reloc";
}

// Bank of a logical register class (§33.6/§33.7).
constexpr RegBank classBank(RegClass regClass) noexcept {
    switch (regClass) {
        case RegClass::GPR32:
        case RegClass::GPR64:
            return RegBank::GPR;
        case RegClass::FPR32:
        case RegClass::FPR64:
            return RegBank::FPR;
    }
    return RegBank::Any;
}

std::string_view slotKindName(OpdSlotKind kind) noexcept {
    switch (kind) {
        case OpdSlotKind::Reg: return "reg";
        case OpdSlotKind::Imm: return "imm";
        case OpdSlotKind::IntImm: return "intimm";
        case OpdSlotKind::FpImm: return "fpimm";
        case OpdSlotKind::BlockRef: return "blockref";
        case OpdSlotKind::FrameIdx: return "frameidx";
        case OpdSlotKind::SymbolRef: return "symbolref";
        case OpdSlotKind::SymbolOrReloc: return "symbolorreloc";
        case OpdSlotKind::RegMaskOp: return "regmask";
        case OpdSlotKind::MemOp: return "memop";
        case OpdSlotKind::RelocOp: return "relocop";
        case OpdSlotKind::MetadataOp: return "metadata";
    }
    return "?slot";
}

// Shortest round-trip rendering of a double (deterministic; <charconv>).
std::string formatFloat(double value) {
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    return std::string(buffer, result.ptr);
}

std::string formatHex(std::uint64_t value) {
    char buffer[24];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value, 16);
    return std::string(buffer, result.ptr);
}

// §33.9 call-clobber mask: one bit per root allocation register of the
// profile (bits 0..15 GPR roots, bits 32..47 XMM roots), set for every
// caller-clobbered root. Computed from the target's bank tables, never from
// host data (§34.2).
std::uint64_t computeClobberMask(const target::TargetMachine& machine) {
    const std::vector<ir::RegisterId> clobbered = machine.callerClobberedRegisterIds();
    std::uint64_t mask = 0;
    const std::vector<ir::RegisterId> gprRoots = machine.bankRegisters(RegBank::GPR, 64);
    for (std::size_t i = 0; i < gprRoots.size(); ++i) {
        if (i >= 16) {
            break;  // documented mask layout covers GPR root bits 0..15
        }
        if (std::find(clobbered.begin(), clobbered.end(), gprRoots[i]) != clobbered.end()) {
            mask |= std::uint64_t{1} << i;
        }
    }
    const std::vector<ir::RegisterId> fprRoots = machine.bankRegisters(RegBank::FPR, 128);
    for (std::size_t i = 0; i < fprRoots.size(); ++i) {
        if (i >= 32) {
            break;  // XMM root bits 32..47 stay inside the 64-bit mask
        }
        if (std::find(clobbered.begin(), clobbered.end(), fprRoots[i]) != clobbered.end()) {
            mask |= std::uint64_t{1} << (32 + i);
        }
    }
    return mask;
}

// ---------------------------------------------------------------------------
// MIR -> pre-RA LIR lowering (one function at a time)
// ---------------------------------------------------------------------------

class FnLowering {
public:
    FnLowering(const mir::MFunction& mf, const semantic::AnalysisResult& analysis,
               ir::TypeTable& types, const target::TargetMachine& machine,
               diag::DiagnosticEngine& diags)
        : mf_(mf), analysis_(analysis), types_(types), machine_(machine), diags_(diags) {
        clobberMask_ = computeClobberMask(machine);
    }

    // Lowers one MIR function into `out`. Collects every lowering defect
    // (never early-returns on the first); returns false when any was found.
    bool run(LFunction& out) {
        out_ = &out;
        out.function = mf_.function;
        const semantic::FuncInfo* info = analysis_.findFunction(mf_.function);
        out.name = info != nullptr ? info->name : mf_.name;
        out.span = info != nullptr ? info->span : mf_.span;
        fnSpan_ = out.span;
        returnType_ = info != nullptr ? info->returnType : mf_.returnType;
        const std::vector<ir::TypeId>& paramTypes =
            info != nullptr ? info->paramTypes : mf_.paramTypes;
        // §33.3/§35.6: entry 0 of the ABI signature table is the function's
        // own signature — the same record the driver classifies, so caller
        // and callee lower from one source of truth.
        out.abiSignatures.push_back(
            abi::classify(mf_.function, out.name, paramTypes, returnType_, types_, machine_));
        for (std::size_t b = 0; b < mf_.blocks.size(); ++b) {
            entry_ = b == 0;  // block 0 is the entry (§32.3)
            const mir::MBlock& block = mf_.blocks[b];
            out.blocks.emplace_back();
            block_ = &out.blocks.back();
            blockIndex_ = b;
            block_->id = block.id;
            if (entry_) {
                emitEntryPrelude(block);
            }
            // Side table for emitEdgeMoves: this block's param vregs, in
            // parameter order — the destination vregs the predecessor edges
            // write.
            std::vector<ir::VRegId>& blockParams = blockParams_[raw(block.id)];
            blockParams.clear();
            for (const std::pair<ir::ValueId, ir::TypeId>& param : block.params) {
                blockParams.push_back(defineValue(param.first, param.second, fnSpan_));
            }
            for (const mir::MInstr& instr : block.instrs) {
                lowerInstr(instr);
            }
            lowerTerm(block.term);
        }
        emitEdgeMoves();
        return !failed_;
    }

private:
    // --- diagnostics -------------------------------------------------------

    void fail(source::SourceSpan span, const std::string& message) {
        failed_ = true;
        diag::Diagnostic diagnostic;
        diagnostic.severity = diag::Severity::Error;
        diagnostic.code = diag::DiagCode::IrLoweringError;
        diagnostic.span = span;
        diagnostic.message = "lir lowering: " + message;
        diags_.report(std::move(diagnostic));
    }

    // --- vreg bookkeeping --------------------------------------------------

    ir::VRegId newVReg(RegClass regClass, std::uint32_t width, source::SourceSpan span) {
        VRegInfo info;
        info.id = ir::VRegId(nextVReg_);
        nextVReg_ += 1u;
        info.regClass = regClass;
        info.widthBits = width;
        info.span = span;
        out_->vregs.push_back(info);
        return info.id;
    }

    // First-encounter interning of a MIR value with its semantic type.
    ir::VRegId defineValue(ir::ValueId value, ir::TypeId type, source::SourceSpan span) {
        const auto it = valueVReg_.find(raw(value));
        if (it != valueVReg_.end()) {
            return it->second;
        }
        const ir::VRegId id = newVReg(classFor(type), widthFor(type), span);
        valueVReg_.emplace(raw(value), id);
        valueTypes_.emplace(raw(value), type);
        return id;
    }

    // Use-side lookup: interns unknown values with the default class (a
    // use without a prior definition is malformed MIR; the MIR verifier
    // owns that diagnosis, this keeps the lowering total).
    ir::VRegId vregOf(ir::ValueId value, source::SourceSpan span) {
        const auto it = valueVReg_.find(raw(value));
        if (it != valueVReg_.end()) {
            return it->second;
        }
        return newVReg(RegClass::GPR64, 64u, span);
    }

    ir::TypeId typeOfValue(ir::ValueId value) const {
        const auto it = valueTypes_.find(raw(value));
        return it == valueTypes_.end() ? ir::TypeId::Invalid : it->second;
    }

    std::uint32_t vregWidth(ir::VRegId id) const {
        return out_->vregs[static_cast<std::size_t>(raw(id)) - 1].widthBits;
    }

    RegClass vregClass(ir::VRegId id) const {
        return out_->vregs[static_cast<std::size_t>(raw(id)) - 1].regClass;
    }

    // --- emission ----------------------------------------------------------

    LInstr& emit(LOp op, source::SourceSpan span) {
        LInstr& instr = block_->instrs.emplace_back();
        instr.id = ir::InstructionId(nextInstr_);
        nextInstr_ += 1u;
        instr.op = op;
        instr.span = span;
        return instr;
    }

    void finishSimple(LOp op, ir::VRegId source, ir::VRegId result, RegClass resultClass,
                      source::SourceSpan span) {
        LInstr& instr = emit(op, span);
        instr.operands.push_back(LOperand{source});
        instr.result = result;
        instr.resultClass = resultClass;
    }

    void finishBinary(LOp op, ir::VRegId lhs, ir::VRegId rhs, ir::VRegId result,
                      RegClass resultClass, source::SourceSpan span) {
        LInstr& instr = emit(op, span);
        instr.operands.push_back(LOperand{lhs});
        instr.operands.push_back(LOperand{rhs});
        instr.result = result;
        instr.resultClass = resultClass;
    }

    // --- type facts (target data-layout service, §34.3) --------------------

    // v0.3 §16.8: a distinct-typed value carries its representation's
    // machine facts — class, width, bank, and signedness all derive from the
    // unwrapped repr (layout size/alignment flow through the target layout
    // service, which unwraps Distinct by delegation).
    ir::TypeId effectiveType(ir::TypeId type) const {
        return types_.isDistinct(type) ? types_.unwrapDistinct(type) : type;
    }

    RegClass classFor(ir::TypeId type) const {
        const ir::TypeId effective = effectiveType(type);
        if (types_.isFloat(effective)) {
            return types_.info(effective).prim == ir::PrimKind::F32 ? RegClass::FPR32
                                                                   : RegClass::FPR64;
        }
        if (types_.isPointer(effective)) {
            return RegClass::GPR64;
        }
        const std::uint32_t size = machine_.sizeOfScalar(types_.info(effective).prim);
        return size >= 8u ? RegClass::GPR64 : RegClass::GPR32;
    }

    std::uint32_t widthFor(ir::TypeId type) const {
        const ir::TypeId effective = effectiveType(type);
        if (types_.isPointer(effective)) {
            return 64u;  // LP64 address model (§34.3)
        }
        // Storage width: bool occupies 8 storage bits; the logical width of
        // 1 is a type-system fact, not a machine-operand width.
        return machine_.sizeOfScalar(types_.info(effective).prim) * 8u;
    }

    std::uint32_t sizeOfType(ir::TypeId type) const {
        // v0.2: layout queries route through the target data-layout service
        // (§34.3) so aggregate types (struct §36.3, union §36.4, array §36.5,
        // enum as its recorded i32 representation) report their full sizes.
        return machine_.layoutOfType(type, types_).sizeBytes;
    }

    std::uint32_t alignOfType(ir::TypeId type) const {
        return machine_.layoutOfType(type, types_).abiAlignBytes;
    }

    // --- instruction walk --------------------------------------------------

    void lowerInstr(const mir::MInstr& instr) {
        // Deterministic first-use interning: operands before results.
        for (const ir::ValueId operand : instr.operands) {
            (void)vregOf(operand, instr.span);
        }
        switch (instr.opcode) {
            case mir::MOpcode::Const: emitConst(instr); break;
            case mir::MOpcode::Param: emitParam(instr); break;
            case mir::MOpcode::GlobalRef: emitGlobalRef(instr); break;
            case mir::MOpcode::AddWrap: emitBinary(instr, LOp::Add, LOp::FAdd); break;
            // Float arithmetic (§32.7): the plain Add/Sub/Mul/Neg family is
            // the float-opcode set; the *.wrap family is integral-only and
            // the MIR verifier enforces the split.
            case mir::MOpcode::Add: emitBinary(instr, LOp::FAdd); break;
            case mir::MOpcode::Sub: emitBinary(instr, LOp::FSub); break;
            case mir::MOpcode::Mul: emitBinary(instr, LOp::FMul); break;
            case mir::MOpcode::Neg: emitNeg(instr); break;
            case mir::MOpcode::SubWrap: emitBinary(instr, LOp::Sub, LOp::FSub); break;
            case mir::MOpcode::MulWrap: emitBinary(instr, LOp::Mul, LOp::FMul); break;
            case mir::MOpcode::Div: emitDiv(instr); break;
            case mir::MOpcode::Rem: emitRem(instr); break;
            case mir::MOpcode::BitAnd: emitBinary(instr, LOp::And); break;
            case mir::MOpcode::BitOr: emitBinary(instr, LOp::Or); break;
            case mir::MOpcode::BitXor: emitBinary(instr, LOp::Xor); break;
            case mir::MOpcode::ShlWrap: emitBinary(instr, LOp::Shl); break;
            case mir::MOpcode::ShrWrap: emitShr(instr); break;
            case mir::MOpcode::NegWrap: emitNeg(instr); break;
            case mir::MOpcode::Not: emitLogicalNot(instr); break;
            case mir::MOpcode::BitNot: emitUnary(instr, LOp::Not); break;
            case mir::MOpcode::Cmp: emitCmp(instr); break;
            case mir::MOpcode::Cast: emitCast(instr, castFromType(instr)); break;
            case mir::MOpcode::PtrAddByte: emitPtrAddByte(instr); break;
            case mir::MOpcode::PtrDiff: emitBinary(instr, LOp::Sub); break;
            case mir::MOpcode::PtrToInt: emitCast(instr, ptrFromType(instr)); break;
            case mir::MOpcode::IntToPtr: emitCast(instr, intFromType(instr)); break;
            case mir::MOpcode::FnAddr: emitFnAddr(instr); break;
            case mir::MOpcode::Alloca: emitAlloca(instr); break;
            case mir::MOpcode::Load: emitLoad(instr); break;
            case mir::MOpcode::Store: emitStore(instr); break;
            case mir::MOpcode::Call: emitCall(instr); break;
            default:
                // Stage legality (§27.3 rule 2): a MIR opcode outside the
                // documented v0.1 subset — for instance a pre-MIR
                // element-scaled pointer-offset form — is not legalizable
                // here and is reported, never silently dropped.
                fail(instr.span, "MIR opcode " +
                                     std::to_string(static_cast<unsigned>(instr.opcode)) +
                                     " is outside the v0.1 lowering subset");
                break;
        }
    }

    // Cast source types: the operand's type is recorded at its definition.
    ir::TypeId castFromType(const mir::MInstr& instr) const {
        if (instr.operands.empty()) {
            return instr.type;
        }
        const ir::TypeId from = typeOfValue(instr.operands[0]);
        return ir::valid(from) ? from : instr.type;
    }

    ir::TypeId ptrFromType(const mir::MInstr& instr) const {
        // PtrToInt's operand is a pointer; a missing record falls back to
        // the 64-bit address model so the width logic still applies.
        if (!instr.operands.empty()) {
            const ir::TypeId from = typeOfValue(instr.operands[0]);
            if (ir::valid(from)) {
                return from;
            }
        }
        return types_.pointerTo(types_.prim(ir::PrimKind::I64), false);
    }

    ir::TypeId intFromType(const mir::MInstr& instr) const {
        if (!instr.operands.empty()) {
            const ir::TypeId from = typeOfValue(instr.operands[0]);
            if (ir::valid(from)) {
                return from;
            }
        }
        return types_.prim(ir::PrimKind::I64);
    }

    void emitConst(const mir::MInstr& instr) {
        const ir::VRegId result = defineValue(instr.result, instr.type, instr.span);
        LInstr& li = emit(LOp::MovImm, instr.span);
        // v0.3 §16.8: the immediate form follows the unwrapped repr — a
        // distinct-over-f64 constant materializes as a floating immediate.
        if (types_.isFloat(effectiveType(instr.type))) {
            li.operands.push_back(LOperand{instr.floatImm});
        } else {
            li.operands.push_back(LOperand{instr.intImm});
            if (ir::valid(instr.result)) {
                // Constant record for byte-offset resolution (PtrAddByte).
                valueConst_.emplace(raw(instr.result), instr.intImm);
            }
        }
        li.result = result;
        li.resultClass = classFor(instr.type);
    }

    void emitParam(const mir::MInstr& instr) {
        if (!entry_) {
            fail(instr.span, "param origin marker outside the entry block");
            return;
        }
        materializeParam(paramCounter_, instr.result, instr.type, instr.span);
        paramCounter_ += 1u;
    }

    // Entry prelude: the entry block's block parameters are the function's
    // parameters; parameters without an origin-marker instruction are
    // materialized from their ABI locations here (§33.9/§35.6).
    void emitEntryPrelude(const mir::MBlock& entry) {
        std::unordered_set<std::uint32_t> markers;
        for (const mir::MInstr& instr : entry.instrs) {
            if (instr.opcode == mir::MOpcode::Param && ir::valid(instr.result)) {
                markers.insert(raw(instr.result));
            }
        }
        for (std::size_t index = 0; index < entry.params.size(); ++index) {
            const std::pair<ir::ValueId, ir::TypeId>& param = entry.params[index];
            if (markers.count(raw(param.first)) != 0) {
                continue;
            }
            materializeParam(static_cast<std::uint32_t>(index), param.first, param.second,
                             fnSpan_);
        }
    }

    // ABI lowering (§33.9/§35.14): register-piece parameters are moved from
    // the incoming argument register; stack-piece parameters are loaded from
    // their incoming-argument home (§33.11 frame object). This is location
    // selection by the ABI record, not instruction selection.
    void materializeParam(std::uint32_t index, ir::ValueId value, ir::TypeId type,
                          source::SourceSpan span) {
        if (out_->abiSignatures.empty()) {
            fail(span, "function has no ABI signature record");
            return;
        }
        const abi::ABISignature& signature = out_->abiSignatures[0];
        if (static_cast<std::size_t>(index) >= signature.params.size()) {
            fail(span, "function parameter exceeds the ABI signature parameter list");
            return;
        }
        const abi::ABIPiece& piece = signature.params[index];
        switch (piece.kind) {
            case abi::PieceLocationKind::GPReg: {
                const std::vector<ir::RegisterId> regs = machine_.gpArgRegisterIds();
                if (static_cast<std::size_t>(piece.index) >= regs.size()) {
                    fail(span, "GP argument register index is out of range");
                    return;
                }
                const ir::VRegId result = defineValue(value, type, span);
                LInstr& li = emit(LOp::Mov, span);
                li.operands.push_back(LOperand{regs[piece.index]});
                li.result = result;
                li.resultClass = classFor(type);
                return;
            }
            case abi::PieceLocationKind::FPReg: {
                const std::vector<ir::RegisterId> regs = machine_.fpArgRegisterIds();
                if (static_cast<std::size_t>(piece.index) >= regs.size()) {
                    fail(span, "FP argument register index is out of range");
                    return;
                }
                const ir::VRegId result = defineValue(value, type, span);
                LInstr& li = emit(LOp::Mov, span);
                li.operands.push_back(LOperand{regs[piece.index]});
                li.result = result;
                li.resultClass = classFor(type);
                return;
            }
            case abi::PieceLocationKind::Stack: {
                // Incoming argument home (§33.11); the frame offset itself
                // is frame-lowering data, not pre-RA data.
                FrameObject object;
                object.index = ir::FrameIndex(nextFrame_);
                nextFrame_ += 1;
                object.size = sizeOfType(type);
                object.alignment = alignOfType(type);
                object.category = FrameCategory::IncomingArg;
                object.span = span;
                out_->frame.push_back(object);
                const ir::VRegId result = defineValue(value, type, span);
                LInstr& li = emit(LOp::FrameLoad, span);
                li.operands.push_back(LOperand{object.index});
                li.operands.push_back(LOperand{std::int64_t{0}});
                li.result = result;
                li.resultClass = classFor(type);
                return;
            }
            case abi::PieceLocationKind::RetReg:
                fail(span, "parameter is classified into the result register");
                return;
        }
    }

    void emitGlobalRef(const mir::MInstr& instr) {
        if (!ir::valid(instr.symbol)) {
            fail(instr.span, "global reference has no symbol");
            return;
        }
        // The address is a GPR64 value; the record keeps pointer form for
        // downstream type queries regardless of the MIR field convention.
        const ir::TypeId ptrType = types_.isPointer(instr.type)
                                       ? instr.type
                                       : types_.pointerTo(instr.type, false);
        const ir::VRegId result = defineValue(instr.result, ptrType, instr.span);
        LInstr& li = emit(LOp::GlobalAddr, instr.span);
        li.operands.push_back(LOperand{instr.symbol});
        li.result = result;
        li.resultClass = RegClass::GPR64;
    }

    void emitAlloca(const mir::MInstr& instr) {
        const ir::TypeId pointee = types_.isPointer(instr.type)
                                       ? types_.info(instr.type).pointee
                                       : instr.type;
        const std::uint32_t size = sizeOfType(pointee);
        if (size == 0u) {
            fail(instr.span, "alloca of a zero-size type");
            return;
        }
        FrameObject object;
        object.index = ir::FrameIndex(nextFrame_);
        nextFrame_ += 1;
        object.size = size;
        object.alignment = alignOfType(pointee);
        object.category = FrameCategory::LocalSlot;
        object.span = instr.span;
        out_->frame.push_back(object);
        const ir::TypeId ptrType = types_.isPointer(instr.type)
                                       ? instr.type
                                       : types_.pointerTo(pointee, false);
        const ir::VRegId result = defineValue(instr.result, ptrType, instr.span);
        LInstr& li = emit(LOp::FrameAddr, instr.span);
        li.operands.push_back(LOperand{object.index});
        li.result = result;
        li.resultClass = RegClass::GPR64;
    }

    void emitLoad(const mir::MInstr& instr) {
        if (instr.operands.empty()) {
            fail(instr.span, "load has no address operand");
            return;
        }
        MemOperand mem;
        mem.base = vregOf(instr.operands[0], instr.span);
        mem.accessSize = instr.accessSize;
        mem.accessAlign = instr.accessAlign;
        const ir::VRegId result = defineValue(instr.result, instr.type, instr.span);
        LInstr& li = emit(LOp::Load, instr.span);
        li.operands.push_back(LOperand{mem});
        li.result = result;
        li.resultClass = classFor(instr.type);
    }

    void emitStore(const mir::MInstr& instr) {
        if (instr.operands.size() < 2) {
            fail(instr.span, "store needs an address and a value operand");
            return;
        }
        // MIR store operands are [address, value]; the pointer-typed operand
        // is the address, so either operand convention survives the boundary.
        std::size_t addressIndex = 0;
        std::size_t valueIndex = 1;
        const ir::TypeId first = typeOfValue(instr.operands[0]);
        const ir::TypeId second = typeOfValue(instr.operands[1]);
        if (types_.isPointer(second) && !types_.isPointer(first)) {
            addressIndex = 1;
            valueIndex = 0;
        }
        MemOperand mem;
        mem.base = vregOf(instr.operands[addressIndex], instr.span);
        mem.accessSize = instr.accessSize;
        mem.accessAlign = instr.accessAlign;
        LInstr& li = emit(LOp::Store, instr.span);
        li.operands.push_back(LOperand{vregOf(instr.operands[valueIndex], instr.span)});
        li.operands.push_back(LOperand{mem});
    }

    void emitBinary(const mir::MInstr& instr, LOp op) {
        emitBinary(instr, op, op);
    }

    void emitBinary(const mir::MInstr& instr, LOp intOp, LOp floatOp) {
        if (instr.operands.size() < 2) {
            fail(instr.span, "binary operation needs two operands");
            return;
        }
        const ir::VRegId lhs = vregOf(instr.operands[0], instr.span);
        const ir::VRegId rhs = vregOf(instr.operands[1], instr.span);
        const ir::VRegId result = defineValue(instr.result, instr.type, instr.span);
        // Float-typed arithmetic takes the documented float vocabulary form
        // (§33.8: FAdd/FSub/FMul/FDiv); the mechanical mapping is still 1:1.
        // The bank test runs on the unwrapped repr (§16.8), so a distinct
        // over f32/f64 arithmetic also takes the float form.
        const LOp op = types_.isFloat(effectiveType(instr.type)) ? floatOp : intOp;
        finishBinary(op, lhs, rhs, result, classFor(instr.type), instr.span);
    }

    void emitDiv(const mir::MInstr& instr) {
        emitBinary(instr,
                   types_.isSigned(effectiveType(instr.type)) ? LOp::DivS : LOp::DivU,
                   LOp::FDiv);
    }

    void emitShr(const mir::MInstr& instr) {
        emitBinary(instr, types_.isSigned(effectiveType(instr.type)) ? LOp::ShrS : LOp::ShrU);
    }

    void emitRem(const mir::MInstr& instr) {
        if (instr.operands.size() < 2) {
            fail(instr.span, "remainder needs two operands");
            return;
        }
        if (types_.isFloat(effectiveType(instr.type))) {
            // Semantic analysis rejects float remainder (§32.7 integral-only
            // rule); a float-typed Rem is a stage-legality defect.
            fail(instr.span, "float remainder has no v0.1 machine-op legalization");
            return;
        }
        // Mechanical algebraic expansion: rem = a - (a / b) * b. The
        // reference vocabulary has no remainder op; the expansion is
        // legalization, not instruction selection.
        const ir::VRegId lhs = vregOf(instr.operands[0], instr.span);
        const ir::VRegId rhs = vregOf(instr.operands[1], instr.span);
        const RegClass resultClass = classFor(instr.type);
        const std::uint32_t width = widthFor(instr.type);
        const LOp divOp =
            types_.isSigned(effectiveType(instr.type)) ? LOp::DivS : LOp::DivU;
        const ir::VRegId quotient = newVReg(resultClass, width, instr.span);
        finishBinary(divOp, lhs, rhs, quotient, resultClass, instr.span);
        const ir::VRegId product = newVReg(resultClass, width, instr.span);
        finishBinary(LOp::Mul, quotient, rhs, product, resultClass, instr.span);
        const ir::VRegId result = defineValue(instr.result, instr.type, instr.span);
        finishBinary(LOp::Sub, lhs, product, result, resultClass, instr.span);
    }

    void emitNeg(const mir::MInstr& instr) {
        if (instr.operands.empty()) {
            fail(instr.span, "negation needs an operand");
            return;
        }
        if (types_.isFloat(effectiveType(instr.type))) {
            // The vocabulary has no float negation op; -x legalizes
            // mechanically as 0.0 - x (same algebraic-expansion class as the
            // remainder).
            const RegClass resultClass = classFor(instr.type);
            const std::uint32_t width = widthFor(instr.type);
            const ir::VRegId zero = newVReg(resultClass, width, instr.span);
            LInstr& imm = emit(LOp::MovImm, instr.span);
            imm.operands.push_back(LOperand{0.0});
            imm.result = zero;
            imm.resultClass = resultClass;
            const ir::VRegId operand = vregOf(instr.operands[0], instr.span);
            const ir::VRegId result = defineValue(instr.result, instr.type, instr.span);
            finishBinary(LOp::FSub, zero, operand, result, resultClass, instr.span);
            return;
        }
        emitUnary(instr, LOp::Neg);
    }

    void emitUnary(const mir::MInstr& instr, LOp op) {
        if (instr.operands.empty()) {
            fail(instr.span, "unary operation needs an operand");
            return;
        }
        const ir::VRegId operand = vregOf(instr.operands[0], instr.span);
        const ir::VRegId result = defineValue(instr.result, instr.type, instr.span);
        finishSimple(op, operand, result, classFor(instr.type), instr.span);
    }

    // Wave 4: the interpreter's '!' is LOGICAL (x == 0 -> the 0/1 bool),
    // not bitwise: the previous LOp::Not lowering left ~1 = 0xFE in the
    // byte view, so any truth test read !true as true (a bare `!bool` —
    // the short-circuit goldens never materialized the standalone form).
    // Lower '!' as the comparison against a same-typed zero (Cmp x, 0,
    // Eq) — exact for every integer width and the bool 0/1 convention.
    // BitNot stays the bitwise ~ (the interpreter's '~').
    void emitLogicalNot(const mir::MInstr& instr) {
        if (instr.operands.empty()) {
            fail(instr.span, "logical not needs an operand");
            return;
        }
        const ir::TypeId operandType = typeOfValue(instr.operands[0]);
        const RegClass operandClass =
            ir::valid(operandType) ? classFor(operandType) : RegClass::GPR64;
        const std::uint32_t operandWidth =
            ir::valid(operandType) ? widthFor(operandType) : 64u;
        const ir::VRegId operand = vregOf(instr.operands[0], instr.span);
        const ir::VRegId zero = newVReg(operandClass, operandWidth, instr.span);
        LInstr& imm = emit(LOp::MovImm, instr.span);
        imm.operands.push_back(LOperand{std::int64_t{0}});
        imm.result = zero;
        imm.resultClass = operandClass;
        const ir::VRegId result = defineValue(instr.result, instr.type, instr.span);
        LInstr& cmp = emit(LOp::Cmp, instr.span);
        cmp.operands.push_back(LOperand{operand});
        cmp.operands.push_back(LOperand{zero});
        cmp.result = result;
        cmp.resultClass = classFor(instr.type);
        cmp.cmpKind = mir::CmpKind::Eq;
        // Eq is sign-agnostic; carry the operand signedness anyway (the
        // additive record mirrors emitCmp).
        cmp.cmpSigned = ir::valid(operandType) &&
                        types_.isSigned(effectiveType(operandType));
    }

    void emitCmp(const mir::MInstr& instr) {
        if (instr.operands.size() < 2) {
            fail(instr.span, "comparison needs two operands");
            return;
        }
        const ir::VRegId lhs = vregOf(instr.operands[0], instr.span);
        const ir::VRegId rhs = vregOf(instr.operands[1], instr.span);
        const ir::VRegId result = defineValue(instr.result, instr.type, instr.span);
        LInstr& li = emit(LOp::Cmp, instr.span);
        li.operands.push_back(LOperand{lhs});
        li.operands.push_back(LOperand{rhs});
        li.result = result;
        li.resultClass = classFor(instr.type);
        li.cmpKind = instr.cmpKind;  // relation carried from MIR Cmp
        // v0.4: the compared values' signedness (semantic operand type;
        // interpreter semantics for 399_signed_compare) — additive record,
        // the dump format stays unchanged.
        const ir::TypeId lhsType = typeOfValue(instr.operands[0]);
        li.cmpSigned = ir::valid(lhsType) && types_.isSigned(effectiveType(lhsType));
    }

    // Cast legalization by (from, to) widths and banks (§32.7/§32.9): the
    // ConvKind record is subsumed by the type pair — pointer-to-pointer
    // conversions (VoidPtrToObjPtr, Qualification) are same-bank moves,
    // Identity/LiteralAdapt reduce to the width/bank rules, and ExplicitAs
    // is exactly these rules.
    //
    // v0.3 §16.8: distinct <-> representation casts are decided on the
    // UNWRAPPED types, so an equal-representation-width pair lowers to Mov
    // — the conversion is a representation-preserving reinterpretation, no
    // bit change. A cast between fn-ptr types with identical signatures is a
    // pointer-to-pointer pair on this path and also lowers to Mov.
    void emitCast(const mir::MInstr& instr, ir::TypeId from) {
        if (instr.operands.empty()) {
            fail(instr.span, "cast needs an operand");
            return;
        }
        const ir::TypeId to = instr.type;
        const ir::VRegId source = vregOf(instr.operands[0], instr.span);
        const ir::VRegId result = defineValue(instr.result, to, instr.span);
        const RegClass toClass = classFor(to);
        const ir::TypeId fromRepr = effectiveType(from);
        const ir::TypeId toRepr = effectiveType(to);
        const bool fromPointer = types_.isPointer(fromRepr);
        const bool toPointer = types_.isPointer(toRepr);
        const bool fromFloat = types_.isFloat(fromRepr);
        const bool toFloat = types_.isFloat(toRepr);
        if (fromPointer && toPointer) {
            finishSimple(LOp::Mov, source, result, toClass, instr.span);
            return;
        }
        if (fromPointer && !toFloat) {
            // ptr.to_int: LP64 identity or narrowing.
            if (widthFor(toRepr) == 64u) {
                finishSimple(LOp::Mov, source, result, toClass, instr.span);
            } else {
                finishSimple(LOp::Trunc, source, result, toClass, instr.span);
            }
            return;
        }
        if (fromPointer && toFloat) {
            fail(instr.span, "pointer-to-float cast is outside the v0.1 subset");
            return;
        }
        if (!fromFloat && toPointer) {
            // int.to_ptr: identity after widening narrow integers to the
            // pointer width.
            if (widthFor(fromRepr) == 64u) {
                finishSimple(LOp::Mov, source, result, RegClass::GPR64, instr.span);
                return;
            }
            const LOp widen = types_.isSigned(fromRepr) ? LOp::Sext : LOp::Zext;
            const ir::VRegId wide = newVReg(RegClass::GPR64, 64u, instr.span);
            finishSimple(widen, source, wide, RegClass::GPR64, instr.span);
            finishSimple(LOp::Mov, wide, result, RegClass::GPR64, instr.span);
            return;
        }
        if (fromFloat && toFloat) {
            const std::uint32_t fromWidth = widthFor(fromRepr);
            const std::uint32_t toWidth = widthFor(toRepr);
            if (toWidth > fromWidth) {
                finishSimple(LOp::FpExt, source, result, toClass, instr.span);
            } else if (toWidth < fromWidth) {
                finishSimple(LOp::FpTrunc, source, result, toClass, instr.span);
            } else {
                finishSimple(LOp::Mov, source, result, toClass, instr.span);
            }
            return;
        }
        if (fromFloat) {
            finishSimple(LOp::FpToInt, source, result, toClass, instr.span);
            return;
        }
        if (toFloat) {
            // v0.4 wave 3: carry the source signedness so the encoder can
            // reproduce the interpreter's unsigned conversion exactly
            // (u32 via cvtsi2sd e32 + addsd 2^32; wave 4: exact u64 via the
            // hi/lo split sequence — the wave-3 fail-closed gap is closed;
            // 8/16-bit sources widen to e32 in a borrowed scratch).
            LInstr& li = emit(LOp::IntToFp, instr.span);
            li.operands.push_back(LOperand{source});
            li.result = result;
            li.resultClass = toClass;
            li.srcUnsigned = !types_.isSigned(fromRepr);
            // Wave 5: the f32 target must single-round (the interpreter's
            // direct int -> f32 conversion); see the lir.hpp field record.
            li.dstF32 = widthFor(toRepr) == 32u;
            return;
        }
        // integer -> integer
        const std::uint32_t fromWidth = widthFor(fromRepr);
        const std::uint32_t toWidth = widthFor(toRepr);
        if (fromWidth == toWidth) {
            finishSimple(LOp::Mov, source, result, toClass, instr.span);
        } else if (fromWidth < toWidth) {
            finishSimple(types_.isSigned(fromRepr) ? LOp::Sext : LOp::Zext, source, result,
                         toClass, instr.span);
        } else {
            finishSimple(LOp::Trunc, source, result, toClass, instr.span);
        }
    }

    // §32.9 byte-offset pointer arithmetic. The offset is an immediate when
    // the MIR record carries one (intImm attribute or a constant operand);
    // a dynamic byte-offset value is widened to the pointer width and
    // added — mechanical legalization of the documented vocabulary form.
    void emitPtrAddByte(const mir::MInstr& instr) {
        if (instr.operands.empty()) {
            fail(instr.span, "byte-offset pointer arithmetic needs a base operand");
            return;
        }
        const ir::VRegId base = vregOf(instr.operands[0], instr.span);
        const ir::VRegId result = defineValue(instr.result, instr.type, instr.span);
        if (instr.operands.size() >= 2) {
            const auto it = valueConst_.find(raw(instr.operands[1]));
            if (it != valueConst_.end()) {
                LInstr& li = emit(LOp::AdrAdd, instr.span);
                li.operands.push_back(LOperand{base});
                li.operands.push_back(LOperand{it->second});
                li.result = result;
                li.resultClass = RegClass::GPR64;
                return;
            }
            const ir::VRegId offset = vregOf(instr.operands[1], instr.span);
            if (vregWidth(offset) < 64u) {
                const ir::TypeId offsetType = typeOfValue(instr.operands[1]);
                const bool signedOffset =
                    ir::valid(offsetType) &&
                    types_.isSigned(effectiveType(offsetType));
                const ir::VRegId wide = newVReg(RegClass::GPR64, 64u, instr.span);
                finishSimple(signedOffset ? LOp::Sext : LOp::Zext, offset, wide,
                             RegClass::GPR64, instr.span);
                finishBinary(LOp::Add, base, wide, result, RegClass::GPR64, instr.span);
                return;
            }
            finishBinary(LOp::Add, base, offset, result, RegClass::GPR64, instr.span);
            return;
        }
        // Single-operand form: the byte offset is the immediate attribute.
        LInstr& li = emit(LOp::AdrAdd, instr.span);
        li.operands.push_back(LOperand{base});
        li.operands.push_back(LOperand{instr.intImm});
        li.result = result;
        li.resultClass = RegClass::GPR64;
    }

    // v0.3 §16.10: MIR FnAddr -> LIR FnAddr. The function's code address is
    // a GPR64 value (an address: width 64 on the reference profile, §34.3);
    // the function identity lives in the callee field and the relocation
    // belongs to final encoding — no operands, span preserved.
    void emitFnAddr(const mir::MInstr& instr) {
        if (!ir::valid(instr.callee)) {
            fail(instr.span, "function address has no callee");
            return;
        }
        if (analysis_.findFunction(instr.callee) == nullptr) {
            fail(instr.span, "function address callee has no semantic signature record");
            return;
        }
        const ir::VRegId result = defineValue(instr.result, instr.type, instr.span);
        LInstr& li = emit(LOp::FnAddr, instr.span);
        li.callee = instr.callee;
        li.result = result;
        li.resultClass = RegClass::GPR64;
    }

    // §33.9/§35.6: the call site appends its ABISignature to the function's
    // table and carries the caller-clobber mask.
    void emitCall(const mir::MInstr& instr) {
        if (!ir::valid(instr.callee)) {
            // v0.3 §16.10: callee Invalid + operands[0] = target value is the
            // indirect call form (a call through a function pointer).
            emitIndirectCall(instr);
            return;
        }
        const semantic::FuncInfo* callee = analysis_.findFunction(instr.callee);
        if (callee == nullptr) {
            fail(instr.span, "call callee has no semantic signature record");
            return;
        }
        out_->abiSignatures.push_back(abi::classify(instr.callee, callee->name,
                                                    callee->paramTypes, callee->returnType,
                                                    types_, machine_));
        const std::uint32_t signatureIndex =
            static_cast<std::uint32_t>(out_->abiSignatures.size() - 1);
        LInstr& li = emit(LOp::Call, instr.span);
        li.callee = instr.callee;
        li.abiSignature = signatureIndex;
        for (const ir::ValueId arg : instr.operands) {
            li.operands.push_back(LOperand{vregOf(arg, instr.span)});
        }
        li.operands.push_back(LOperand{RegMaskOperand{clobberMask_}});
        if (!types_.isVoid(instr.type)) {
            const ir::VRegId result = defineValue(instr.result, instr.type, instr.span);
            li.result = result;
            li.resultClass = classFor(instr.type);
        }
    }

    // v0.3 §16.10/§33.9: the indirect call through a function-pointer value.
    // The signature record comes from the POINTER TYPE (fnPtrReturn/
    // fnPtrParams) and is appended to the same signature table direct calls
    // use (§35.6 one-record mechanism); the call lowers with callee Invalid
    // and the target vreg in operands[0], followed by the argument vregs.
    // A distinct target value unwraps to its fn-ptr representation first.
    void emitIndirectCall(const mir::MInstr& instr) {
        if (instr.operands.empty()) {
            fail(instr.span, "indirect call has no target operand");
            return;
        }
        const ir::TypeId targetType = effectiveType(typeOfValue(instr.operands[0]));
        if (!types_.isFnPtr(targetType)) {
            fail(instr.span, "indirect call target is not a function-pointer value");
            return;
        }
        const ir::TypeId fnReturn = types_.fnPtrReturn(targetType);
        const std::vector<ir::TypeId> fnParams = types_.fnPtrParams(targetType);
        // No source FunctionId exists for a pointer call; the signature's
        // function field stays Invalid (§35.6: the record is typed by the
        // fn-ptr signature, not by a named function).
        out_->abiSignatures.push_back(
            abi::classify(ir::FunctionId::Invalid, "", fnParams, fnReturn, types_, machine_));
        const std::uint32_t signatureIndex =
            static_cast<std::uint32_t>(out_->abiSignatures.size() - 1);
        LInstr& li = emit(LOp::Call, instr.span);
        li.callee = ir::FunctionId::Invalid;
        li.abiSignature = signatureIndex;
        li.operands.push_back(LOperand{vregOf(instr.operands[0], instr.span)});  // target
        for (std::size_t i = 1; i < instr.operands.size(); ++i) {
            li.operands.push_back(LOperand{vregOf(instr.operands[i], instr.span)});
        }
        li.operands.push_back(LOperand{RegMaskOperand{clobberMask_}});
        if (!types_.isVoid(instr.type)) {
            const ir::VRegId result = defineValue(instr.result, instr.type, instr.span);
            li.result = result;
            li.resultClass = classFor(instr.type);
        }
    }

    // --- terminators -------------------------------------------------------

    void lowerTerm(const mir::MTerm& term) {
        switch (term.kind) {
            case mir::TermKind::Br: {
                if (term.targets.empty()) {
                    fail(term.span, "br terminator has no target block");
                    break;
                }
                for (const auto& entry : term.targets) {
                    recordEdge(entry.first, entry.second, term.span);
                }
                LInstr& li = emit(LOp::Br, term.span);
                li.operands.push_back(LOperand{term.targets[0].first});
                break;
            }
            case mir::TermKind::CondBr: {
                const ir::VRegId cond = vregOf(term.cond, term.span);
                for (const auto& entry : term.targets) {
                    recordEdge(entry.first, entry.second, term.span);
                }
                LInstr& li = emit(LOp::BrCond, term.span);
                li.operands.push_back(LOperand{cond});
                if (term.targets.size() < 2) {
                    fail(term.span, "condbr terminator needs two target blocks");
                    if (term.targets.empty()) {
                        break;
                    }
                    li.operands.push_back(LOperand{term.targets[0].first});
                    break;
                }
                li.operands.push_back(LOperand{term.targets[0].first});
                li.operands.push_back(LOperand{term.targets[1].first});
                break;
            }
            case mir::TermKind::Return: {
                for (const ir::ValueId value : term.returnValues) {
                    (void)vregOf(value, term.span);
                }
                if (!term.returnValues.empty() && !types_.isVoid(returnType_)) {
                    emitReturn(term.returnValues[0], term.span);
                } else {
                    (void)emit(LOp::Ret, term.span);  // void return: no operand
                }
                break;
            }
            case mir::TermKind::Unreachable:
                (void)emit(LOp::Unreachable, term.span);
                break;
        }
    }

    // A branch edge deferred to emitEdgeMoves: the emitting block index, the
    // destination block, and the interned edge-argument vregs. The
    // destination's param vregs are created when their own block is lowered
    // (blocks are lowered in order), so the edge Movs cannot be emitted
    // while the predecessor is still the current block.
    struct PendingEdge {
        std::size_t predIndex{0};                  // index into out_->blocks
        ir::BlockId target{ir::BlockId::Invalid};  // branch destination
        std::vector<ir::VRegId> args;              // interned edge-argument vregs
        source::SourceSpan span{};                 // terminator provenance
    };

    // Interns a branch edge's argument values (first-encounter order, as
    // the operand walk did before) and records the edge for emitEdgeMoves.
    void recordEdge(ir::BlockId target, const std::vector<ir::ValueId>& args,
                    source::SourceSpan span) {
        PendingEdge edge;
        edge.predIndex = blockIndex_;
        edge.target = target;
        edge.span = span;
        for (const ir::ValueId arg : args) {
            edge.args.push_back(vregOf(arg, span));
        }
        pendingEdges_.push_back(std::move(edge));
    }

    // §33.9 result location: the return value is moved into the designated
    // result register (rax / xmm0 of the reference profile). The pin vreg
    // carries the fixed-register constraint (§33.6) — the representable
    // form of "Mov result-vreg -> physical result register" in the LIR
    // operand model. The result bank follows the unwrapped repr (§16.8): a
    // distinct-over-f64 return goes to xmm0 with an FPR64 pin.
    void emitReturn(ir::ValueId value, source::SourceSpan span) {
        const ir::VRegId val = vregOf(value, span);
        const bool floatResult = types_.isFloat(effectiveType(returnType_));
        const ir::RegisterId phys =
            floatResult ? machine_.fpResultRegisterId() : machine_.intResultRegisterId();
        const RegClass resultClass = classFor(returnType_);
        const std::uint32_t width = widthFor(returnType_);
        const ir::VRegId pin = newVReg(resultClass, width, span);
        out_->vregs.back().fixedPhysReg = phys;
        finishSimple(LOp::Mov, val, pin, resultClass, span);
        LInstr& li = emit(LOp::Ret, span);
        li.operands.push_back(LOperand{pin});
    }

    // Phi-lowering-at-predecessor (Design §27.6/§33 — the delegated
    // boundary): MIR block parameters (§32.2) lower to pre-defined
    // destination vregs, and every predecessor edge materializes its
    // argument into the corresponding destination vreg with an explicit Mov
    // emitted into the predecessor's instruction list immediately BEFORE the
    // terminator — the standard machine-IR lowering of block-parameter SSA.
    // Without these Movs a merged/loop-carried value would be a
    // used-but-never-defined vreg and the machine function would not compute
    // the source program. This is mechanical copy placement on the delegated
    // boundary, not instruction selection (§27.2, §46.1-2). A destination
    // block with zero parameters receives nothing.
    void emitEdgeMoves() {
        for (const PendingEdge& edge : pendingEdges_) {
            const std::vector<ir::VRegId>* params = nullptr;
            const auto it = blockParams_.find(raw(edge.target));
            if (it != blockParams_.end()) {
                params = &it->second;
            }
            std::size_t paramCount = 0;
            if (params != nullptr) {
                paramCount = params->size();
            }
            if (paramCount != edge.args.size()) {
                fail(edge.span,
                     "branch edge argument count does not match the target block's parameter "
                     "count");
                continue;
            }
            if (paramCount == 0u) {
                continue;  // zero destination params: nothing to move
            }
            LBlock& pred = out_->blocks[edge.predIndex];
            if (pred.instrs.empty()) {
                continue;  // terminator emission already failed and reported
            }
            // The Movs precede the terminator: pop it, emit the edge copies,
            // then restore it as the block's last instruction.
            LInstr term = std::move(pred.instrs.back());
            pred.instrs.pop_back();
            block_ = &pred;
            for (std::size_t i = 0; i < paramCount; ++i) {
                finishSimple(LOp::Mov, edge.args[i], (*params)[i], vregClass((*params)[i]),
                             edge.span);
            }
            pred.instrs.push_back(std::move(term));
        }
        renumberInstrs();
    }

    // Edge Movs are emitted into earlier blocks after those blocks'
    // terminators were numbered, so instruction ids are re-assigned
    // sequentially in the final block-then-instruction layout (the §33.14
    // sequential-id invariant). The dump renders no instruction ids
    // (§32.15), so the renumbering changes no dump output.
    void renumberInstrs() {
        nextInstr_ = 1;
        for (LBlock& block : out_->blocks) {
            for (LInstr& instr : block.instrs) {
                instr.id = ir::InstructionId(nextInstr_);
                nextInstr_ += 1u;
            }
        }
    }

    // --- state -------------------------------------------------------------

    const mir::MFunction& mf_;
    const semantic::AnalysisResult& analysis_;
    ir::TypeTable& types_;
    const target::TargetMachine& machine_;
    diag::DiagnosticEngine& diags_;
    std::uint64_t clobberMask_{0};
    LFunction* out_{nullptr};
    LBlock* block_{nullptr};
    std::size_t blockIndex_{0};
    bool entry_{false};
    bool failed_{false};
    std::uint32_t paramCounter_{0};
    std::uint32_t nextVReg_{1};
    std::uint32_t nextInstr_{1};
    std::int32_t nextFrame_{1};
    ir::TypeId returnType_{ir::TypeId::Invalid};
    source::SourceSpan fnSpan_{};
    std::unordered_map<std::uint32_t, ir::VRegId> valueVReg_;
    std::unordered_map<std::uint32_t, ir::TypeId> valueTypes_;
    std::unordered_map<std::uint32_t, std::int64_t> valueConst_;
    // Phi-lowering-at-predecessor bookkeeping (emitEdgeMoves).
    std::unordered_map<std::uint32_t, std::vector<ir::VRegId>> blockParams_;
    std::vector<PendingEdge> pendingEdges_;
};

// ---------------------------------------------------------------------------
// Dump (§28.6, §32.15 style)
// ---------------------------------------------------------------------------

std::string memText(const MemOperand& mem) {
    std::string text = "[v";
    text += std::to_string(raw(mem.base));
    if (ir::valid(mem.index)) {
        text += " + v";
        text += std::to_string(raw(mem.index));
        text += '*';
        text += std::to_string(mem.scale);
    }
    text += " + ";
    text += std::to_string(mem.byteOffset);
    text += ']';
    return text;
}

std::string relocText(const RelocOperand& reloc) {
    std::string text = "reloc(@s";
    text += std::to_string(raw(reloc.symbol));
    text += ", ";
    text += relocKindName(reloc.kind);
    text += ", +";
    text += std::to_string(reloc.addend);
    text += ')';
    return text;
}

std::string metaText(const MetadataOperand& meta) {
    std::string text = "meta(";
    text += meta.kind == LirMetadataKind::DebugLocation ? "debug" : "call";
    text += ") ";
    text += std::to_string(static_cast<std::uint32_t>(meta.span.file));
    text += ':';
    text += std::to_string(meta.span.offset);
    text += ':';
    text += std::to_string(meta.span.length);
    return text;
}

std::string operandText(const LOperand& operand) {
    if (const auto* vreg = std::get_if<ir::VRegId>(&operand)) {
        return "v" + std::to_string(raw(*vreg));
    }
    if (const auto* phys = std::get_if<ir::RegisterId>(&operand)) {
        return "r" + std::to_string(raw(*phys));
    }
    if (const auto* imm = std::get_if<std::int64_t>(&operand)) {
        return std::to_string(*imm);
    }
    if (const auto* floatImm = std::get_if<double>(&operand)) {
        return formatFloat(*floatImm);
    }
    if (const auto* block = std::get_if<ir::BlockId>(&operand)) {
        return "b" + std::to_string(raw(*block));
    }
    if (const auto* symbol = std::get_if<ir::SymbolId>(&operand)) {
        return "@s" + std::to_string(raw(*symbol));
    }
    if (const auto* frame = std::get_if<ir::FrameIndex>(&operand)) {
        return "f" + std::to_string(raw(*frame));
    }
    if (const auto* mem = std::get_if<MemOperand>(&operand)) {
        return memText(*mem);
    }
    if (const auto* mask = std::get_if<RegMaskOperand>(&operand)) {
        return "mask:0x" + formatHex(mask->clobbered);
    }
    if (const auto* reloc = std::get_if<RelocOperand>(&operand)) {
        return relocText(*reloc);
    }
    if (const auto* meta = std::get_if<MetadataOperand>(&operand)) {
        return metaText(*meta);
    }
    return "?operand";
}

std::string calleeText(ir::FunctionId callee,
                       const std::unordered_map<std::uint32_t, std::string>& names) {
    const auto it = names.find(raw(callee));
    if (it != names.end()) {
        return "@" + it->second;
    }
    return "@f" + std::to_string(raw(callee));
}

void dumpInstr(std::string& out, const LInstr& instr,
               const std::unordered_map<std::uint32_t, std::string>& names) {
    if (ir::valid(instr.result)) {
        out += 'v';
        out += std::to_string(raw(instr.result));
        out += " = ";
    }
    if (instr.op == LOp::Cmp) {
        out += "cmp.";
        out += cmpKindName(instr.cmpKind);
    } else {
        out += mnemonic(instr.op);
    }
    if (instr.op == LOp::FnAddr) {
        // v0.3 §16.10: the function identity lives in the callee field; the
        // address value itself has no operands.
        out += ' ';
        out += calleeText(instr.callee, names);
        return;
    }
    if (instr.op == LOp::Call) {
        // Direct call: callee, parenthesized argument registers, then the
        // trailing clobber-mask operand. Indirect call (v0.3 §33.9): callee
        // is Invalid and operands[0] is the target vreg, rendered after '*'
        // ahead of the argument list.
        out += ' ';
        std::size_t firstArg = 0;
        if (ir::valid(instr.callee)) {
            out += calleeText(instr.callee, names);
        } else if (!instr.operands.empty()) {
            out += '*';
            out += operandText(instr.operands[0]);
            firstArg = 1;
        }
        out += '(';
        bool first = true;
        for (std::size_t i = firstArg; i < instr.operands.size(); ++i) {
            const LOperand& operand = instr.operands[i];
            if (!std::holds_alternative<ir::VRegId>(operand) &&
                !std::holds_alternative<ir::RegisterId>(operand)) {
                break;  // arguments are the leading register prefix
            }
            if (!first) {
                out += ", ";
            }
            out += operandText(operand);
            first = false;
        }
        out += ')';
        for (const LOperand& operand : instr.operands) {
            if (std::holds_alternative<ir::VRegId>(operand) ||
                std::holds_alternative<ir::RegisterId>(operand)) {
                continue;
            }
            out += ", ";
            out += operandText(operand);
        }
        return;
    }
    if (!instr.operands.empty()) {
        out += ' ';  // mnemonic/operand separator
    }
    bool first = true;
    for (const LOperand& operand : instr.operands) {
        if (!first) {
            out += ", ";
        }
        out += operandText(operand);
        first = false;
    }
}

// ---------------------------------------------------------------------------
// Verifier (§28.5, §33.2, §33.14). Findings are context-free data so the
// boolean entry point can join them into a reason string while the
// VerifierContext entry points report each one at Ice severity.
// ---------------------------------------------------------------------------

struct Finding {
    std::string owner;      // owning function (or "module")
    std::string object;     // offending object class and ID
    std::string invariant;  // failed invariant text
    source::SourceSpan span;
};

std::string joinFindings(const std::vector<Finding>& findings) {
    std::string reason;
    for (std::size_t i = 0; i < findings.size(); ++i) {
        if (i != 0) {
            reason += '\n';
        }
        reason += findings[i].owner + ": " + findings[i].object + ": " +
                  findings[i].invariant;
    }
    return reason;
}

std::string ownerOf(const LFunction& fn) {
    return fn.name.empty() ? "function#" + std::to_string(raw(fn.function)) : fn.name;
}

class PreRAChecker {
public:
    // `declaredFunctions` (module scope) is the set of function ids the
    // LModule lowers; the function-scope entry point passes nullptr and
    // checks only callee validity (§28.5: report what the input admits).
    PreRAChecker(const LFunction& fn, const target::TargetMachine& machine,
                 const ir::TypeTable& types,
                 const std::unordered_set<std::uint32_t>* declaredFunctions)
        : fn_(fn), machine_(machine), types_(types),
          declaredFunctions_(declaredFunctions), owner_(ownerOf(fn)) {
        for (const VRegInfo& vreg : fn.vregs) {
            vregMap_.emplace(raw(vreg.id), &vreg);
        }
        for (const FrameObject& object : fn.frame) {
            frameIndices_.insert(raw(object.index));
        }
        for (const LBlock& block : fn.blocks) {
            blockIds_.insert(raw(block.id));
        }
    }

    void run() {
        if (!ir::valid(fn_.function)) {
            fail("function", "function record has no function id", fn_.span);
        }
        if (fn_.abiSignatures.empty()) {
            fail("function",
                 "function has no ABI signature record (entry 0 must be its own signature)",
                 fn_.span);
        }
        if (fn_.blocks.empty()) {
            fail("function", "function has no blocks (no entry block)", fn_.span);
        }
        checkVRegs();
        checkVRegDefUse();
        checkFrame();
        checkBlocks();
    }

    [[nodiscard]] std::vector<Finding> take() { return std::move(findings_); }

private:
    void fail(std::string_view object, std::string_view invariant,
              source::SourceSpan span) {
        findings_.push_back(Finding{owner_, std::string(object), std::string(invariant), span});
    }

    const VRegInfo* vregInfo(ir::VRegId id) const {
        const auto it = vregMap_.find(raw(id));
        return it == vregMap_.end() ? nullptr : it->second;
    }

    // Register bank implied by a source type: distinct types classify by
    // their UNWRAPPED representation (§16.8/§35.5) — the same rule the
    // lowering's classFor applies, so a distinct-typed call value must carry
    // its representation's register bank and width.
    RegBank bankOfType(ir::TypeId type) const {
        const ir::TypeId repr =
            types_.isDistinct(type) ? types_.unwrapDistinct(type) : type;
        return types_.isFloat(repr) ? RegBank::FPR : RegBank::GPR;
    }

    // §33.14: every virtual register has a valid register class, and the
    // §33.6 constraint records (fixed register, tied relation) are
    // well-formed.
    void checkVRegs() {
        std::unordered_set<std::uint32_t> seen;
        for (const VRegInfo& vreg : fn_.vregs) {
            const std::string object = "vreg v" + std::to_string(raw(vreg.id));
            if (!ir::valid(vreg.id)) {
                fail(object, "virtual register has an invalid id", vreg.span);
                continue;
            }
            if (!seen.insert(raw(vreg.id)).second) {
                fail(object, "virtual register id is not unique in the function", vreg.span);
            }
            bool widthOk = true;
            switch (vreg.regClass) {
                case RegClass::GPR64: widthOk = vreg.widthBits == 64u; break;
                case RegClass::GPR32:
                    widthOk = vreg.widthBits != 0u && vreg.widthBits <= 32u;
                    break;
                case RegClass::FPR32: widthOk = vreg.widthBits == 32u; break;
                case RegClass::FPR64: widthOk = vreg.widthBits == 64u; break;
            }
            if (!widthOk) {
                fail(object, "virtual register width is inconsistent with its register class",
                     vreg.span);
            }
            if (ir::valid(vreg.fixedPhysReg)) {
                const target::PhysReg* phys = machine_.tryRegInfo(vreg.fixedPhysReg);
                if (phys == nullptr) {
                    fail(object, "fixed physical register does not resolve in the target model",
                         vreg.span);
                } else {
                    if (phys->isReserved) {
                        fail(object, "fixed physical register is reserved", vreg.span);
                    }
                    if (phys->bank != classBank(vreg.regClass)) {
                        fail(object, "fixed physical register is not in the register's bank",
                             vreg.span);
                    }
                }
            }
            if (ir::valid(vreg.tiedTo)) {
                if (vreg.tiedTo == vreg.id) {
                    fail(object, "virtual register is tied to itself", vreg.span);
                } else {
                    const VRegInfo* other = vregInfo(vreg.tiedTo);
                    if (other == nullptr) {
                        fail(object, "tied-operand relation names an unregistered virtual "
                                     "register",
                             vreg.span);
                    } else if (other->regClass != vreg.regClass) {
                        fail(object, "tied-operand relation crosses register classes", vreg.span);
                    }
                }
            }
        }
    }

    // §33.14 def-use: every virtual register USED as an operand — plain
    // register operands, call arguments, return values, and the base/index
    // registers of memory operands — must be DEFINED in the function. A
    // definition is an instruction result; the entry prelude's
    // ABI-materialized parameter Movs/loads and the predecessor edge Movs
    // into block-parameter destinations are instruction results like any
    // other, so a used vreg with no defining instruction result is a
    // used-but-undefined defect.
    void checkVRegDefUse() {
        std::unordered_set<std::uint32_t> defined;
        for (const LBlock& block : fn_.blocks) {
            for (const LInstr& instr : block.instrs) {
                if (ir::valid(instr.result)) {
                    defined.insert(raw(instr.result));
                }
            }
        }
        std::unordered_set<std::uint32_t> reported;
        for (const LBlock& block : fn_.blocks) {
            for (const LInstr& instr : block.instrs) {
                for (const LOperand& operand : instr.operands) {
                    if (const auto* vreg = std::get_if<ir::VRegId>(&operand)) {
                        reportUndefinedUse(*vreg, instr, defined, reported);
                        continue;
                    }
                    if (const auto* mem = std::get_if<MemOperand>(&operand)) {
                        reportUndefinedUse(mem->base, instr, defined, reported);
                        if (ir::valid(mem->index)) {
                            reportUndefinedUse(mem->index, instr, defined, reported);
                        }
                    }
                }
            }
        }
    }

    // One finding per used-but-undefined vreg (deduplicated; the span is the
    // vreg's own provenance when it is registered).
    void reportUndefinedUse(ir::VRegId id, const LInstr& instr,
                            const std::unordered_set<std::uint32_t>& defined,
                            std::unordered_set<std::uint32_t>& reported) {
        if (!ir::valid(id) || defined.count(raw(id)) != 0) {
            return;
        }
        if (!reported.insert(raw(id)).second) {
            return;
        }
        const VRegInfo* info = vregInfo(id);
        fail("vreg v" + std::to_string(raw(id)),
             "virtual register is used as an operand but never defined",
             info != nullptr ? info->span : instr.span);
    }

    // §33.11/§33.14: frame objects are registered, sized, and aligned.
    void checkFrame() {
        std::unordered_set<std::int32_t> seen;
        for (const FrameObject& object : fn_.frame) {
            const std::string text = "frame f" + std::to_string(raw(object.index));
            if (!ir::valid(object.index)) {
                fail(text, "frame object has an invalid index", object.span);
                continue;
            }
            if (!seen.insert(raw(object.index)).second) {
                fail(text, "frame index is not unique in the function", object.span);
            }
            if (object.size == 0u) {
                fail(text, "frame object has zero size", object.span);
            }
            if (object.alignment == 0u) {
                fail(text, "frame object has zero alignment", object.span);
            }
            // §33.11 ABI constraints: alignment is a power of two and never
            // exceeds the machine's stack alignment.
            if (object.alignment != 0u &&
                (object.alignment & (object.alignment - 1u)) != 0u) {
                fail(text, "frame object alignment is not a power of two", object.span);
            }
            if (object.alignment > machine_.stackAlignment) {
                fail(text, "frame object alignment exceeds the machine stack alignment",
                     object.span);
            }
        }
    }

    // §33.14: every machine block terminates exactly once in a terminator;
    // instruction ids are sequential; every opcode exists in the target
    // description; operands satisfy their descriptors.
    void checkBlocks() {
        std::unordered_set<std::uint32_t> seen;
        for (const LBlock& block : fn_.blocks) {
            const std::string object = "block b" + std::to_string(raw(block.id));
            if (!ir::valid(block.id)) {
                fail(object, "block has an invalid id", source::SourceSpan{});
                continue;
            }
            if (!seen.insert(raw(block.id)).second) {
                fail(object, "block id is not unique in the function", source::SourceSpan{});
            }
        }
        std::uint32_t counter = 1;
        for (const LBlock& block : fn_.blocks) {
            const std::string object = "block b" + std::to_string(raw(block.id));
            if (block.instrs.empty()) {
                fail(object, "block has no instructions (no terminator)", source::SourceSpan{});
                continue;
            }
            const LInstr& last = block.instrs.back();
            const bool terminated = last.op == LOp::Br || last.op == LOp::BrCond ||
                                     last.op == LOp::Ret || last.op == LOp::Unreachable;
            if (!terminated) {
                fail(object, "block does not end in a terminator (br/brcond/ret/unreachable)",
                     last.span);
            }
            for (std::size_t i = 0; i < block.instrs.size(); ++i) {
                checkInstr(block.instrs[i], counter, i + 1u == block.instrs.size());
            }
        }
    }

    void checkInstr(const LInstr& instr, std::uint32_t& counter, bool isLast) {
        const std::string object =
            "#" + std::to_string(raw(instr.id)) + " " + std::string(mnemonic(instr.op));
        if (!ir::valid(instr.id)) {
            fail(object, "instruction has an invalid id", instr.span);
        } else if (raw(instr.id) != counter) {
            fail(object, "instruction id is not sequential (expected #" +
                             std::to_string(counter) + ")",
                 instr.span);
        }
        counter += 1u;
        if (!instr.span.valid()) {
            fail(object, "instruction has no source provenance", instr.span);
        }
        // §33.9/§33.14: calls carry complete ABI information via the
        // signature table.
        if (instr.op == LOp::Call) {
            const abi::ABISignature* signature = nullptr;
            if (instr.abiSignature == LInstr::kNoAbiSignature) {
                fail(object, "call carries no ABI signature reference", instr.span);
            } else if (static_cast<std::size_t>(instr.abiSignature) >=
                       fn_.abiSignatures.size()) {
                fail(object, "call ABI signature index is out of range", instr.span);
            } else {
                signature = &fn_.abiSignatures[instr.abiSignature];
            }
            if (signature != nullptr) {
                checkCallAgreement(instr, *signature, object);
            }
            // §33.9: the clobber-mask operand carries the machine's computed
            // caller-clobbered set (the same computeClobberMask the lowering
            // uses). The mask is a descriptor slot, so its absence or
            // misplacement is a checkOperands finding; the content check runs
            // only when the operand is present.
            for (const LOperand& operand : instr.operands) {
                const auto* mask = std::get_if<RegMaskOperand>(&operand);
                if (mask == nullptr) {
                    continue;
                }
                if (mask->clobbered != computeClobberMask(machine_)) {
                    fail(object,
                         "call clobber mask does not match the target's caller-clobbered set",
                         instr.span);
                }
                break;
            }
        }
        // v0.3 §16.10: FnAddr — the callee must resolve to a declared
        // function and the result is a GPR64 address value (descriptor
        // existence and the descriptor's result bank/width are checked
        // generically below).
        if (instr.op == LOp::FnAddr) {
            if (!ir::valid(instr.callee)) {
                fail(object, "fnaddr records no callee function", instr.span);
            } else if (declaredFunctions_ != nullptr &&
                       declaredFunctions_->count(raw(instr.callee)) == 0) {
                fail(object, "fnaddr callee does not resolve to a declared function",
                     instr.span);
            }
            if (ir::valid(instr.result)) {
                const VRegInfo* info = vregInfo(instr.result);
                if (info != nullptr && info->regClass != RegClass::GPR64) {
                    fail(object, "fnaddr result is not a GPR64 value", instr.span);
                }
            }
        }
        const InstrDesc* desc = machine_.tryInstrDesc(static_cast<std::uint16_t>(instr.op));
        if (desc == nullptr) {
            fail(object, "opcode has no target instruction descriptor", instr.span);
            return;
        }
        // §33.14: a terminator sits only in a block's final position.
        if (desc->isTerminator && !isLast) {
            fail(object, "terminator instruction is not the block's last instruction",
                 instr.span);
        }
        // §33.12: every pseudo records the stage it expands at.
        if (desc->isPseudo && desc->expansion == target::ExpansionStage::None) {
            fail(object, "pseudo instruction records no expansion stage", instr.span);
        }
        checkResult(instr, *desc, object);
        checkOperands(instr, *desc, object);
    }

    void checkResult(const LInstr& instr, const InstrDesc& desc, const std::string& object) {
        if (!ir::valid(instr.result)) {
            if (desc.hasResult) {
                fail(object, "descriptor requires a result but the instruction has none",
                     instr.span);
            }
            return;
        }
        const VRegInfo* info = vregInfo(instr.result);
        if (info == nullptr) {
            fail(object, "result virtual register is not registered in the function",
                 instr.span);
            return;
        }
        if (desc.resultBank != RegBank::Any && classBank(info->regClass) != desc.resultBank) {
            fail(object, "result register class does not match the descriptor result bank",
                 instr.span);
        }
        if (desc.resultWidthBits != 0u && info->widthBits != desc.resultWidthBits) {
            fail(object, "result register width does not match the descriptor result width",
                 instr.span);
        }
    }

    void checkOperands(const LInstr& instr, const InstrDesc& desc,
                        const std::string& object) {
        const std::size_t fixedSlots = desc.operands.size();
        const std::size_t count = instr.operands.size();
        std::size_t leading = 0;
        if (desc.variadic) {
            if (count < fixedSlots) {
                fail(object, "instruction has fewer operands than its descriptor's fixed slots",
                     instr.span);
                return;
            }
            leading = count - fixedSlots;
            for (std::size_t i = 0; i < leading; ++i) {
                checkRegisterOperand(instr, instr.operands[i], RegBank::Any, object, i, false);
            }
        } else if (count != fixedSlots) {
            fail(object, "instruction operand count does not match its descriptor (expected " +
                             std::to_string(fixedSlots) + ")",
                 instr.span);
            return;
        }
        for (std::size_t j = 0; j < fixedSlots; ++j) {
            checkSlot(instr, instr.operands[leading + j], desc.operands[j], object, j);
        }
    }

    void checkRegisterOperand(const LInstr& instr, const LOperand& operand, RegBank bank,
                              const std::string& object, std::size_t index, bool widthMatch) {
        const std::string nth = "operand " + std::to_string(index + 1) + " ";
        if (const auto* vreg = std::get_if<ir::VRegId>(&operand)) {
            const VRegInfo* info = vregInfo(*vreg);
            if (info == nullptr) {
                fail(object, nth + "virtual register is not registered in the function",
                     instr.span);
                return;
            }
            if (bank != RegBank::Any && classBank(info->regClass) != bank) {
                fail(object, nth + "virtual register class does not match the descriptor slot "
                                  "bank",
                     instr.span);
            }
            if (widthMatch && ir::valid(instr.result)) {
                const VRegInfo* resultInfo = vregInfo(instr.result);
                if (resultInfo != nullptr && resultInfo->widthBits != info->widthBits) {
                    fail(object, nth + "width does not match the instruction result width",
                         instr.span);
                }
            }
            return;
        }
        const auto* phys = std::get_if<ir::RegisterId>(&operand);
        if (phys == nullptr) {
            fail(object, nth + "is not a register operand", instr.span);
            return;
        }
        const target::PhysReg* info = machine_.tryRegInfo(*phys);
        if (info == nullptr) {
            fail(object, nth + "physical register does not resolve in the target model",
                 instr.span);
            return;
        }
        if (info->isReserved) {
            fail(object, nth + "physical register is reserved", instr.span);
        }
        if (bank != RegBank::Any && info->bank != bank) {
            fail(object, nth + "physical register bank does not match the descriptor slot bank",
                 instr.span);
        }
    }

    void checkSlot(const LInstr& instr, const LOperand& operand, const OpdSpec& slot,
                   const std::string& object, std::size_t index) {
        const std::string nth = "operand " + std::to_string(index + 1) + " ";
        const bool isVReg = std::holds_alternative<ir::VRegId>(operand);
        const bool isPhys = std::holds_alternative<ir::RegisterId>(operand);
        const bool isInt = std::holds_alternative<std::int64_t>(operand);
        const bool isDouble = std::holds_alternative<double>(operand);
        bool kindOk = false;
        switch (slot.kind) {
            case OpdSlotKind::Reg: kindOk = isVReg || isPhys; break;
            case OpdSlotKind::Imm: kindOk = isInt || isDouble; break;
            case OpdSlotKind::IntImm: kindOk = isInt; break;
            case OpdSlotKind::FpImm: kindOk = isDouble; break;
            case OpdSlotKind::BlockRef:
                kindOk = std::holds_alternative<ir::BlockId>(operand);
                break;
            case OpdSlotKind::FrameIdx:
                kindOk = std::holds_alternative<ir::FrameIndex>(operand);
                break;
            case OpdSlotKind::SymbolRef:
                kindOk = std::holds_alternative<ir::SymbolId>(operand);
                break;
            case OpdSlotKind::SymbolOrReloc:
                kindOk = std::holds_alternative<ir::SymbolId>(operand) ||
                         std::holds_alternative<RelocOperand>(operand);
                break;
            case OpdSlotKind::RegMaskOp:
                kindOk = std::holds_alternative<RegMaskOperand>(operand);
                break;
            case OpdSlotKind::MemOp:
                kindOk = std::holds_alternative<MemOperand>(operand);
                break;
            case OpdSlotKind::RelocOp:
                kindOk = std::holds_alternative<RelocOperand>(operand);
                break;
            case OpdSlotKind::MetadataOp:
                kindOk = std::holds_alternative<MetadataOperand>(operand);
                break;
        }
        if (!kindOk) {
            fail(object, nth + "kind does not match the descriptor slot (" +
                                std::string(slotKindName(slot.kind)) + ")",
                 instr.span);
            return;
        }
        if (slot.kind == OpdSlotKind::Reg) {
            checkRegisterOperand(instr, operand, slot.bank, object, index,
                                 slot.widthMustMatchResult);
            return;
        }
        if (slot.kind == OpdSlotKind::Imm) {
            // Imm slot: integer or floating immediate by the result class.
            const VRegInfo* resultInfo =
                ir::valid(instr.result) ? vregInfo(instr.result) : nullptr;
            const bool floatResult =
                resultInfo != nullptr && classBank(resultInfo->regClass) == RegBank::FPR;
            if (floatResult && !isDouble) {
                fail(object, nth + "floating result requires the floating immediate form",
                     instr.span);
            } else if (!floatResult && !isInt) {
                fail(object, nth + "integer result requires the integer immediate form",
                     instr.span);
            }
            return;
        }
        if (slot.kind == OpdSlotKind::FrameIdx) {
            const auto* frame = std::get_if<ir::FrameIndex>(&operand);
            if (frame == nullptr || frameIndices_.count(raw(*frame)) == 0) {
                fail(object, nth + "frame index is not registered in the function's frame",
                     instr.span);
            }
            return;
        }
        if (slot.kind == OpdSlotKind::BlockRef) {
            const auto* block = std::get_if<ir::BlockId>(&operand);
            if (block == nullptr || blockIds_.count(raw(*block)) == 0) {
                fail(object, nth + "branch target block does not exist", instr.span);
            }
            return;
        }
        if (slot.kind == OpdSlotKind::SymbolRef || slot.kind == OpdSlotKind::SymbolOrReloc) {
            if (const auto* symbol = std::get_if<ir::SymbolId>(&operand)) {
                if (!ir::valid(*symbol)) {
                    fail(object, nth + "symbol reference is invalid", instr.span);
                }
                return;
            }
            const auto* reloc = std::get_if<RelocOperand>(&operand);
            if (reloc != nullptr && !ir::valid(reloc->symbol)) {
                fail(object, nth + "relocation symbol reference is invalid", instr.span);
            }
            return;
        }
        if (slot.kind == OpdSlotKind::RelocOp) {
            const auto* reloc = std::get_if<RelocOperand>(&operand);
            if (reloc != nullptr && !ir::valid(reloc->symbol)) {
                fail(object, nth + "relocation symbol reference is invalid", instr.span);
            }
            return;
        }
        if (slot.kind == OpdSlotKind::MemOp) {
            // §33.10: base register registered, access size/alignment
            // recorded.
            const auto* mem = std::get_if<MemOperand>(&operand);
            if (mem == nullptr) {
                return;
            }
            if (!ir::valid(mem->base)) {
                fail(object, nth + "memory operand has no base register", instr.span);
                return;
            }
            if (vregInfo(mem->base) == nullptr) {
                fail(object, nth + "memory operand base is not a registered virtual register",
                     instr.span);
            }
            if (mem->accessSize == 0u) {
                fail(object, nth + "memory operand records no access size", instr.span);
            }
            if (mem->accessAlign == 0u) {
                fail(object, nth + "memory operand records no access alignment", instr.span);
            }
            if (ir::valid(mem->index)) {
                // §33.10: the index register is a registered GPR-class value
                // and the scale is one of 1/2/4/8.
                const VRegInfo* indexInfo = vregInfo(mem->index);
                if (indexInfo == nullptr) {
                    fail(object,
                         nth + "memory operand index is not a registered virtual register",
                         instr.span);
                } else if (classBank(indexInfo->regClass) != RegBank::GPR) {
                    fail(object, nth + "memory operand index is not a GPR-class register",
                         instr.span);
                }
                if (mem->scale != 1u && mem->scale != 2u && mem->scale != 4u &&
                    mem->scale != 8u) {
                    fail(object, nth + "memory operand scale is not one of 1/2/4/8",
                         instr.span);
                }
            }
            return;
        }
        // RegMaskOp / MetadataOp: no further structural checks in v0.1.
    }

    // §33.9/§33.14 call-shape agreement with the ABISignature record:
    // the indirect form carries its target vreg in operands[0] (callee
    // Invalid); the argument count, every argument's register class, and the
    // result vreg's bank agree with the signature's source types — distinct
    // types by their unwrapped representation, the same classFor rule the
    // lowering applies (this is the observable check that distinct-typed
    // call values carry the representation's class).
    void checkCallAgreement(const LInstr& instr, const abi::ABISignature& signature,
                            const std::string& object) {
        std::size_t argBase = 0;
        if (!ir::valid(instr.callee)) {
            if (instr.operands.empty()) {
                fail(object, "indirect call has no target operand", instr.span);
                return;
            }
            const auto* target = std::get_if<ir::VRegId>(&instr.operands[0]);
            if (target == nullptr) {
                fail(object, "indirect call target is not a virtual register operand",
                     instr.span);
            } else {
                const VRegInfo* info = vregInfo(*target);
                if (info == nullptr) {
                    fail(object, "indirect call target is not registered in the function",
                         instr.span);
                } else if (classBank(info->regClass) != RegBank::GPR) {
                    fail(object, "indirect call target is not a GPR-class value", instr.span);
                }
            }
            argBase = 1;
        }
        // Arguments: the leading register operands after the (indirect)
        // target; the trailing clobber-mask operand is not an argument.
        std::size_t argCount = 0;
        while (argBase + argCount < instr.operands.size() &&
               (std::holds_alternative<ir::VRegId>(instr.operands[argBase + argCount]) ||
                std::holds_alternative<ir::RegisterId>(instr.operands[argBase + argCount]))) {
            ++argCount;
        }
        if (argCount != signature.params.size()) {
            fail(object,
                 "call carries " + std::to_string(argCount) + " arguments but its ABI " +
                     "signature records " + std::to_string(signature.params.size()),
                 instr.span);
            return;
        }
        for (std::size_t i = 0; i < argCount; ++i) {
            const abi::ABIPiece& piece = signature.params[i];
            // The value's register bank comes from its source type — distinct
            // types by their UNWRAPPED representation (§16.8/§35.5), which is
            // the lowering's classFor rule. The location must agree with the
            // bank (GPReg pieces hold GPR-class values, FPReg pieces
            // FPR-class values); a stack slot legitimately holds either
            // bank's value (§35.5 stack fallback), so the operand check is
            // against the source-type bank, not the location.
            const RegBank valueBank = bankOfType(piece.sourceType);
            const bool locationMatchesBank =
                piece.kind == abi::PieceLocationKind::GPReg
                    ? valueBank == RegBank::GPR
                    : piece.kind == abi::PieceLocationKind::FPReg
                          ? valueBank == RegBank::FPR
                          : true;
            if (!locationMatchesBank) {
                fail(object, "argument " + std::to_string(i + 1) +
                                 " ABI piece location does not match its source-type bank",
                     instr.span);
            }
            const std::string nth = "argument " + std::to_string(i + 1) + " ";
            const LOperand& operand = instr.operands[argBase + i];
            if (const auto* vreg = std::get_if<ir::VRegId>(&operand)) {
                const VRegInfo* info = vregInfo(*vreg);
                if (info == nullptr) {
                    fail(object, nth + "virtual register is not registered in the function",
                         instr.span);
                    continue;
                }
                if (classBank(info->regClass) != valueBank) {
                    fail(object,
                         nth + "register class does not match its ABI source type's bank",
                         instr.span);
                }
            } else if (const auto* phys = std::get_if<ir::RegisterId>(&operand)) {
                const target::PhysReg* info = machine_.tryRegInfo(*phys);
                if (info != nullptr && info->bank != valueBank) {
                    fail(object,
                         nth + "physical register bank does not match its ABI source type's bank",
                         instr.span);
                }
            }
        }
        // Result: a signature with no result must not carry one, and the
        // result vreg's bank must agree with the result piece's source type
        // (distinct results by their unwrapped representation).
        if (signature.hasResult) {
            if (!ir::valid(instr.result)) {
                fail(object, "ABI signature records a result but the call defines none",
                     instr.span);
                return;
            }
            const VRegInfo* info = vregInfo(instr.result);
            if (info != nullptr &&
                classBank(info->regClass) != bankOfType(signature.result.sourceType)) {
                fail(object, "call result register bank does not match its ABI result piece",
                     instr.span);
            }
        } else if (ir::valid(instr.result)) {
            fail(object, "ABI signature records no result but the call defines one",
                 instr.span);
        }
    }

    const LFunction& fn_;
    const target::TargetMachine& machine_;
    const ir::TypeTable& types_;
    const std::unordered_set<std::uint32_t>* declaredFunctions_{nullptr};
    std::string owner_;
    std::unordered_map<std::uint32_t, const VRegInfo*> vregMap_;
    std::unordered_set<std::int32_t> frameIndices_;
    std::unordered_set<std::uint32_t> blockIds_;
    std::vector<Finding> findings_;
};

void collectModuleFindings(const LModule& module, std::vector<Finding>& findings,
                           std::unordered_set<std::uint32_t>& declaredFunctions) {
    std::unordered_set<std::uint32_t> ids;
    for (const LFunction& fn : module.functions) {
        const std::string owner = ownerOf(fn);
        if (!ir::valid(fn.function)) {
            findings.push_back(
                Finding{owner, "function", "function record has no function id", fn.span});
            continue;
        }
        if (!ids.insert(raw(fn.function)).second) {
            findings.push_back(
                Finding{owner, "function", "function id is not unique in the module", fn.span});
        }
        declaredFunctions.insert(raw(fn.function));
    }
    // v0.3: extern identities are declared functions for FnAddr
    // resolution (§16.10, §21.1); they have no body and never collide with
    // lowered LFunction ids (semantic assigns unique FunctionIds).
    for (const ir::FunctionId id : module.externFns) {
        if (ir::valid(id)) {
            declaredFunctions.insert(raw(id));
        }
    }
    if (module.isPostRA) {
        findings.push_back(Finding{"module", "module",
                                   "module is marked post-RA but the pre-RA verifier requires "
                                   "the pre-RA state",
                                   source::SourceSpan{}});
    }
}

void collectFunctionFindings(const LFunction& fn, const target::TargetMachine& machine,
                             const ir::TypeTable& types,
                             const std::unordered_set<std::uint32_t>* declaredFunctions,
                             std::vector<Finding>& findings) {
    PreRAChecker checker(fn, machine, types, declaredFunctions);
    checker.run();
    for (Finding& finding : checker.take()) {
        findings.push_back(std::move(finding));
    }
}

void reportFindings(const std::vector<Finding>& findings, const ir::VerifierContext& ctx) {
    for (const Finding& finding : findings) {
        ctx.fail(finding.owner, finding.object, finding.invariant, finding.span);
    }
}

// §33.2 post-RA state: every virtual register carries a physical assignment.
void collectFunctionPostRA(const LFunction& fn, const target::TargetMachine& machine,
                           std::vector<Finding>& findings) {
    const std::string owner = ownerOf(fn);
    for (const VRegInfo& vreg : fn.vregs) {
        if (vreg.assignedPhys == ir::RegisterId::Invalid) {
            findings.push_back(Finding{owner, "vreg v" + std::to_string(raw(vreg.id)),
                                       "post-RA virtual register has no physical assignment",
                                       vreg.span});
        }
        // §33.15 required output: fixed-register constraints are satisfied.
        // The pin may name a register view; the assignment is a root, so the
        // comparison resolves the pin through the target model first.
        if (vreg.fixedPhysReg != ir::RegisterId::Invalid &&
            vreg.assignedPhys != ir::RegisterId::Invalid) {
            const target::PhysReg* pin = machine.tryRegInfo(vreg.fixedPhysReg);
            const ir::RegisterId pinRoot =
                pin != nullptr && pin->root != ir::RegisterId::Invalid
                    ? pin->root
                    : vreg.fixedPhysReg;
            if (vreg.assignedPhys != pinRoot) {
                findings.push_back(Finding{owner,
                                           "vreg v" + std::to_string(raw(vreg.id)),
                                           "post-RA assignment violates the fixed-register "
                                           "constraint",
                                           vreg.span});
            }
        }
    }
}

}  // namespace

// ---------------------------------------------------------------------------
// Public entry points (header contract)
// ---------------------------------------------------------------------------

std::unique_ptr<LModule> lowerToLIR(const mir::MModule& module,
                                    const semantic::AnalysisResult& analysis,
                                    ir::TypeTable& types,
                                    const target::TargetMachine& machine,
                                    diag::DiagnosticEngine& diags) {
    auto out = std::make_unique<LModule>();
    out->globals = module.globals;
    out->stringData = module.stringData;  // v0.2 string-literal data
    out->isPostRA = false;  // v0.1 milestone state (§33.2, §46.1-2)
    // v0.3: extern declarations become addressable identities in function-
    // table order (deterministic) so `&extern` (LOp FnAddr) resolves in the
    // pre-RA verifier (§16.10, §21.1).
    for (const semantic::FuncInfo& info : analysis.functions) {
        if (info.isExtern) {
            out->externFns.push_back(info.id);
        }
    }
    bool failed = false;
    for (const mir::MFunction& mf : module.functions) {
        LFunction fn;
        FnLowering lowering(mf, analysis, types, machine, diags);
        if (!lowering.run(fn)) {
            failed = true;
        }
        out->functions.push_back(std::move(fn));
    }
    if (failed) {
        return nullptr;
    }
    return out;
}

std::string dump(const LModule& module, const ir::TypeTable&) {
    // Deterministic §32.15-style dump (§28.6). The dump receives no
    // TargetMachine and no analysis, so registers render by id (r<id>),
    // symbols by id (@s<id>), and callee names come from the module's own
    // function records. The format renders no semantic types, so the
    // type-table parameter is intentionally unused here.
    std::unordered_map<std::uint32_t, std::string> names;
    for (const LFunction& fn : module.functions) {
        names.emplace(raw(fn.function), fn.name);
    }
    std::string out;
    out.reserve(module.functions.size() * 512u + 64u);
    for (const auto& [symbol, bytes] : module.stringData) {
        out += "str @s" + std::to_string(raw(symbol)) + " = " +
               frontend::debugEscapeBytes(bytes) + "\n";
    }
    for (const LFunction& fn : module.functions) {
        out += "func @";
        out += fn.name.empty() ? std::string("?") : fn.name;
        out += " {\n";
        for (const VRegInfo& vreg : fn.vregs) {
            out += "vreg v";
            out += std::to_string(raw(vreg.id));
            out += ": ";
            out += regClassName(vreg.regClass);
            out += '\n';
        }
        for (const FrameObject& object : fn.frame) {
            out += "frame f";
            out += std::to_string(raw(object.index));
            out += ": ";
            out += frameCategoryName(object.category);
            out += ' ';
            out += std::to_string(object.size);
            out += " bytes align ";
            out += std::to_string(object.alignment);
            out += '\n';
        }
        for (const LBlock& block : fn.blocks) {
            out += "b";
            out += std::to_string(raw(block.id));
            out += ":\n";
            for (const LInstr& instr : block.instrs) {
                out += "    ";
                dumpInstr(out, instr, names);
                out += '\n';
            }
        }
        out += "}\n";
    }
    return out;
}

logical::VerificationResult verifyPreRA(const LModule& module,
                                       const target::TargetMachine& machine,
                                       const ir::TypeTable& types) {
    // Same finding set the VerifierContext verifiers report; the boolean
    // entry point has no diagnostics engine, so findings join into the
    // reason string (§28.5 model; logical.cpp precedent). The type table
    // backs the call-agreement checks (argument/result banks of ABI pieces
    // and distinct-typed values by their unwrapped representation).
    std::vector<Finding> findings;
    std::unordered_set<std::uint32_t> declaredFunctions;
    collectModuleFindings(module, findings, declaredFunctions);
    for (const LFunction& fn : module.functions) {
        collectFunctionFindings(fn, machine, types, &declaredFunctions, findings);
    }
    if (findings.empty()) {
        return logical::VerificationResult{true, ""};
    }
    return logical::VerificationResult{false, joinFindings(findings)};
}

logical::VerificationResult verifyPostRA(const LModule& module,
                                        const target::TargetMachine& machine) {
    if (!module.isPostRA) {
        return logical::VerificationResult{
            false, "module is not post-RA; the v0.1 milestone stops at pre-RA LIR"};
    }
    std::vector<Finding> findings;
    for (const LFunction& fn : module.functions) {
        collectFunctionPostRA(fn, machine, findings);
    }
    if (findings.empty()) {
        return logical::VerificationResult{true, ""};
    }
    return logical::VerificationResult{false, joinFindings(findings)};
}

void verifyModulePreRA(const LModule& module, const target::TargetMachine& machine,
                       const ir::TypeTable& types, const ir::VerifierContext& ctx) {
    // The type table backs the call-agreement checks; module scope also
    // supplies the declared-function set for the FnAddr callee check.
    std::vector<Finding> findings;
    std::unordered_set<std::uint32_t> declaredFunctions;
    collectModuleFindings(module, findings, declaredFunctions);
    reportFindings(findings, ctx);
    for (const LFunction& fn : module.functions) {
        std::vector<Finding> functionFindings;
        collectFunctionFindings(fn, machine, types, &declaredFunctions, functionFindings);
        reportFindings(functionFindings, ctx);
    }
}

void verifyFunctionPreRA(const LFunction& fn, const target::TargetMachine& machine,
                         const ir::TypeTable& types, const ir::VerifierContext& ctx) {
    // Function scope: no module, so no declared-function set — the FnAddr
    // callee check falls back to callee validity only (§28.5: report what
    // the input admits).
    std::vector<Finding> findings;
    collectFunctionFindings(fn, machine, types, nullptr, findings);
    reportFindings(findings, ctx);
}

void verifyModulePostRA(const LModule& module, const target::TargetMachine& machine,
                        const ir::VerifierContext& ctx) {
    if (!module.isPostRA) {
        ctx.fail("module", "module",
                 "module is not post-RA; the v0.1 milestone stops at pre-RA LIR",
                 source::SourceSpan{});
        return;
    }
    for (const LFunction& fn : module.functions) {
        std::vector<Finding> findings;
        collectFunctionPostRA(fn, machine, findings);
        reportFindings(findings, ctx);
    }
}

void verifyFunctionPostRA(const LFunction& fn, const target::TargetMachine& machine,
                          const ir::VerifierContext& ctx) {
    std::vector<Finding> findings;
    collectFunctionPostRA(fn, machine, findings);
    reportFindings(findings, ctx);
}

const target::InstrDesc* descriptorOf(const target::TargetMachine& machine, LOp op) {
    return machine.tryInstrDesc(static_cast<std::uint16_t>(op));
}

}  // namespace infinity::ir::lir
