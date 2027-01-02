// Target description and machine model, x86_64-sysv-elf reference profile.
// Contract basis: INFINITY Design Document v0.4 §33.7 (physical register
// model), §34 (whole chapter), §35.14 (profile facts), §16.8/§16.10 (v0.3
// distinct-type layout delegation and the FnAddr opcode). All data below is
// descriptive target data for the selected profile; nothing is inferred from
// the build host (§27.3.3, §34.2). Instruction descriptors are declarative
// data (§33.8/§34.5); they never choose instructions for a MIR operation.
#include "compiler/target/target_model.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include "compiler/ir/lir/lir.hpp"

namespace infinity::target {
namespace {

// §33.7/§34.4 physical register table of the x86_64-sysv-elf profile.
// RegisterId N indexes regs_[N-1]; root registers alias their views
// (rax/eax, ...); XMM registers are 128-bit roots; rflags is the flags
// register (§33.7 special-purpose).
std::vector<PhysReg> buildRegisters() {
    std::vector<PhysReg> regs;
    const char* gpr64[16] = {"rax", "rbx", "rcx", "rdx", "rsi", "rdi",
                             "rbp", "rsp", "r8",  "r9",  "r10", "r11",
                             "r12", "r13", "r14", "r15"};
    const char* gpr32[16] = {"eax", "ebx", "ecx", "edx", "esi", "edi",
                             "ebp", "esp", "r8d", "r9d", "r10d", "r11d",
                             "r12d", "r13d", "r14d", "r15d"};
    for (std::uint32_t i = 0; i < 16; ++i) {
        PhysReg root;
        root.name = gpr64[i];
        root.encoding = i;
        root.bank = RegBank::GPR;
        root.widthBits = 64;
        regs.push_back(root);
    }
    for (std::uint32_t i = 0; i < 16; ++i) {
        PhysReg view;
        view.name = gpr32[i];
        view.encoding = i;
        view.bank = RegBank::GPR;
        view.widthBits = 32;
        view.root = ir::RegisterId{i + 1};  // 64-bit root of the same storage
        view.isReserved = (i == 6 || i == 7);  // ebp/esp views of reserved rbp/rsp
        regs.push_back(view);
    }
    for (std::uint32_t i = 0; i < 16; ++i) {
        PhysReg xmm;
        xmm.name = "xmm" + std::to_string(i);
        xmm.encoding = i;
        xmm.bank = RegBank::FPR;
        xmm.widthBits = 128;  // XMM roots; FPR32/FPR64 are operand widths
        regs.push_back(xmm);
    }
    PhysReg flags;
    flags.name = "rflags";
    flags.encoding = 0;
    flags.bank = RegBank::Flags;
    flags.widthBits = 64;
    flags.isReserved = true;
    regs.push_back(flags);
    // Reserved roots: rsp (stack pointer), rbp (frame pointer per the
    // profile's frame-pointer policy, §37.3), rflags.
    regs[6].isReserved = true;  // rbp
    regs[7].isReserved = true;  // rsp
    return regs;
}

const std::vector<PhysReg>& registersFor(const TargetMachine& machine) {
    static const std::vector<PhysReg> kX86Sysv = buildRegisters();
    // Selected explicitly by profile identity, never by the host (§34.2).
    if (machine.triple == "x86_64-sysv-elf") {
        return kX86Sysv;
    }
    static const std::vector<PhysReg> kEmpty;
    return kEmpty;
}

// §34.5 instruction database of the reference profile: one descriptor per
// lir::LOp value (opcode identity == static_cast<std::uint16_t>(LOp)).
using Opd = OpdSpec;
constexpr Opd reg(RegBank bank, bool widthMatch = false) {
    return Opd{OpdSlotKind::Reg, bank, widthMatch};
}

std::vector<InstrDesc> buildInstrDescs() {
    using LOp = ir::lir::LOp;
    std::vector<InstrDesc> descs;
    const auto add = [&descs](LOp op, InstrDesc desc) {
        desc.opcode = static_cast<std::uint16_t>(op);
        descs.push_back(desc);
    };
    const auto simpleGpr2 = [&](LOp op, const char* mnemonic) {
        InstrDesc d;
        d.mnemonic = mnemonic;
        d.resultBank = RegBank::GPR;
        d.hasResult = true;
        d.operands = {reg(RegBank::GPR, true), reg(RegBank::GPR, true)};
        add(op, d);
    };
    const auto simpleFpr2 = [&](LOp op, const char* mnemonic) {
        InstrDesc d;
        d.mnemonic = mnemonic;
        d.resultBank = RegBank::FPR;
        d.hasResult = true;
        d.operands = {reg(RegBank::FPR, true), reg(RegBank::FPR, true)};
        add(op, d);
    };

    {
        InstrDesc d;  // movimm: result <- immediate
        d.mnemonic = "movimm";
        d.resultBank = RegBank::Any;
        d.hasResult = true;
        d.operands = {Opd{OpdSlotKind::Imm, RegBank::Any, false}};
        add(LOp::MovImm, d);
    }
    {
        InstrDesc d;  // mov: register-to-register copy
        d.mnemonic = "mov";
        d.resultBank = RegBank::Any;
        d.hasResult = true;
        d.operands = {reg(RegBank::Any, true)};
        add(LOp::Mov, d);
    }
    simpleGpr2(LOp::Add, "add");
    simpleGpr2(LOp::Sub, "sub");
    simpleGpr2(LOp::Mul, "mul");
    simpleGpr2(LOp::And, "and");
    simpleGpr2(LOp::Or, "or");
    simpleGpr2(LOp::Xor, "xor");
    {
        // shl/shrs/shru: value/count explicit; the final-encoding expansion
        // stages a DYNAMIC count through rcx (mov ecx, count, or the
        // push/pop count-preservation sequence — x86's fixed count
        // register; §33.8 implicit uses/defs). Declaring rcx lets the
        // allocator keep live values out of it (wave 3: a live frame address
        // colored into rcx across a dynamic shift was silently destroyed by
        // the staging). Literal-count shifts take the C1 /ib form and never
        // touch rcx — the declaration is the conservative worst case of the
        // documented expansion.
        for (LOp op : {LOp::Shl, LOp::ShrS, LOp::ShrU}) {
            InstrDesc d;
            d.mnemonic = (op == LOp::Shl) ? "shl"
                        : (op == LOp::ShrS) ? "shrs"
                                             : "shru";
            d.resultBank = RegBank::GPR;
            d.hasResult = true;
            d.operands = {reg(RegBank::GPR, true), reg(RegBank::GPR, true)};
            d.implicitUses = {ir::RegisterId{3}};  // rcx
            d.implicitDefs = {ir::RegisterId{3}};  // rcx
            add(op, d);
        }
    }
    {
        // divu/divs: dividend/divisor explicit; quotient is the result, the
        // remainder is an implicit def in rdx (§33.8 implicit defs). Pseudo
        // with a defined final-encoding expansion (§33.12).
        for (LOp op : {LOp::DivU, LOp::DivS}) {
            InstrDesc d;
            d.mnemonic = (op == LOp::DivU) ? "divu" : "divs";
            d.resultBank = RegBank::GPR;
            d.hasResult = true;
            d.operands = {reg(RegBank::GPR, true), reg(RegBank::GPR, true)};
            d.implicitUses = {ir::RegisterId{1}, ir::RegisterId{4}};   // rax, rdx
            d.implicitDefs = {ir::RegisterId{1}, ir::RegisterId{4}};   // rax, rdx
            d.hasSideEffects = true;  // may trap on divide-by-zero
            d.isPseudo = true;
            d.expansion = ExpansionStage::FinalEncoding;
            add(op, d);
        }
    }
    {
        InstrDesc d;  // neg
        d.mnemonic = "neg";
        d.resultBank = RegBank::GPR;
        d.hasResult = true;
        d.operands = {reg(RegBank::GPR, true)};
        add(LOp::Neg, d);
    }
    {
        InstrDesc d;  // not (bitwise complement)
        d.mnemonic = "not";
        d.resultBank = RegBank::GPR;
        d.hasResult = true;
        d.operands = {reg(RegBank::GPR, true)};
        add(LOp::Not, d);
    }
    simpleFpr2(LOp::FAdd, "fadd");
    simpleFpr2(LOp::FSub, "fsub");
    simpleFpr2(LOp::FMul, "fmul");
    simpleFpr2(LOp::FDiv, "fdiv");
    {
        InstrDesc d;  // cmp: operands uniform among themselves; bool result
        d.mnemonic = "cmp";
        d.resultBank = RegBank::GPR;  // bool materialized as 0/1 GP value
        d.hasResult = true;
        d.uniformRegClass = false;  // operands int or float, together
        d.operands = {reg(RegBank::Any), reg(RegBank::Any)};
        d.isPseudo = true;  // test/setcc materialization at final encoding
        d.expansion = ExpansionStage::FinalEncoding;
        add(LOp::Cmp, d);
    }
    {
        InstrDesc d;  // brcond: bool, true-block, false-block
        d.mnemonic = "brcond";
        d.operands = {reg(RegBank::GPR), Opd{OpdSlotKind::BlockRef, RegBank::Any, false},
                      Opd{OpdSlotKind::BlockRef, RegBank::Any, false}};
        d.isBranch = true;
        d.isTerminator = true;
        d.isPseudo = true;
        d.expansion = ExpansionStage::FinalEncoding;
        add(LOp::BrCond, d);
    }
    {
        InstrDesc d;  // br: unconditional block reference
        d.mnemonic = "br";
        d.operands = {Opd{OpdSlotKind::BlockRef, RegBank::Any, false}};
        d.isBranch = true;
        d.isTerminator = true;
        add(LOp::Br, d);
    }
    {
        InstrDesc d;  // ret: zero or one result value (arity per ABISignature)
        d.mnemonic = "ret";
        d.variadic = true;
        d.isReturn = true;
        d.isTerminator = true;
        d.isPseudo = true;  // epilogue expansion at frame lowering
        d.expansion = ExpansionStage::FrameLowering;
        d.implicitUses = {ir::RegisterId{8}};  // rsp
        add(LOp::Ret, d);
    }
    {
        InstrDesc d;  // load: result <- MemOperand
        d.mnemonic = "load";
        d.resultBank = RegBank::Any;
        d.hasResult = true;
        d.operands = {Opd{OpdSlotKind::MemOp, RegBank::Any, false}};
        d.mayLoad = true;
        add(LOp::Load, d);
    }
    {
        InstrDesc d;  // store: value -> MemOperand
        d.mnemonic = "store";
        d.operands = {reg(RegBank::Any), Opd{OpdSlotKind::MemOp, RegBank::Any, false}};
        d.mayStore = true;
        d.hasSideEffects = true;
        add(LOp::Store, d);
    }
    {
        InstrDesc d;  // call: [args..., regmask]; direct form records the
        // callee in LInstr::callee, indirect form has a leading target vreg.
        d.mnemonic = "call";
        d.variadic = true;
        d.operands = {Opd{OpdSlotKind::RegMaskOp, RegBank::Any, false}};
        d.isCall = true;
        d.hasSideEffects = true;
        d.isPseudo = true;
        d.expansion = ExpansionStage::FinalEncoding;
        d.implicitUses = {ir::RegisterId{8}};   // rsp
        d.implicitDefs = {ir::RegisterId{8}};   // rsp (return address push)
        add(LOp::Call, d);
    }
    {
        InstrDesc d;  // frameaddr: FrameIndex -> GPR64 address
        d.mnemonic = "frameaddr";
        d.resultBank = RegBank::GPR;
        d.resultWidthBits = 64;
        d.hasResult = true;
        d.operands = {Opd{OpdSlotKind::FrameIdx, RegBank::Any, false}};
        d.isPseudo = true;
        d.expansion = ExpansionStage::FrameLowering;
        add(LOp::FrameAddr, d);
    }
    {
        InstrDesc d;  // frameload: FrameIndex + byte offset -> value
        d.mnemonic = "frameload";
        d.resultBank = RegBank::Any;
        d.hasResult = true;
        d.operands = {Opd{OpdSlotKind::FrameIdx, RegBank::Any, false},
                      Opd{OpdSlotKind::IntImm, RegBank::Any, false}};
        d.mayLoad = true;
        d.isPseudo = true;
        d.expansion = ExpansionStage::FrameLowering;
        add(LOp::FrameLoad, d);
    }
    {
        InstrDesc d;  // framestore: value -> FrameIndex + byte offset
        d.mnemonic = "framestore";
        d.operands = {reg(RegBank::Any), Opd{OpdSlotKind::FrameIdx, RegBank::Any, false},
                      Opd{OpdSlotKind::IntImm, RegBank::Any, false}};
        d.mayStore = true;
        d.hasSideEffects = true;
        d.isPseudo = true;
        d.expansion = ExpansionStage::FrameLowering;
        add(LOp::FrameStore, d);
    }
    {
        InstrDesc d;  // globaladdr: symbol or relocation -> GPR64
        d.mnemonic = "globaladdr";
        d.resultBank = RegBank::GPR;
        d.resultWidthBits = 64;
        d.hasResult = true;
        d.operands = {Opd{OpdSlotKind::SymbolOrReloc, RegBank::Any, false}};
        d.isPseudo = true;  // large/reloc materialization at final encoding
        d.expansion = ExpansionStage::FinalEncoding;
        add(LOp::GlobalAddr, d);
    }
    {
        // fnaddr (v0.3 §16.10): function code address -> GPR64. The function
        // identity lives in LInstr::callee, so the descriptor carries no
        // explicit operand slots; RelocOp-capable semantics are recorded here
        // (mirroring globaladdr's SymbolOrReloc form): final encoding
        // materializes the value through a relocation to the function's code
        // label. isCall/isBranch/isTerminator/mayLoad/mayStore are all false
        // — materializing an address has no control-flow or memory effect.
        InstrDesc d;
        d.mnemonic = "fnaddr";
        d.resultBank = RegBank::GPR;
        d.resultWidthBits = 64;
        d.hasResult = true;
        d.isPseudo = true;  // code-label relocation at final encoding
        d.expansion = ExpansionStage::FinalEncoding;
        add(LOp::FnAddr, d);
    }
    {
        InstrDesc d;  // adradd: GPR64 address + byte offset
        d.mnemonic = "adradd";
        d.resultBank = RegBank::GPR;
        d.resultWidthBits = 64;
        d.hasResult = true;
        d.operands = {reg(RegBank::GPR), Opd{OpdSlotKind::IntImm, RegBank::Any, false}};
        add(LOp::AdrAdd, d);
    }
    {
        InstrDesc d;  // callframesetup: §33.12 call-frame marker
        d.mnemonic = "callframesetup";
        d.operands = {Opd{OpdSlotKind::IntImm, RegBank::Any, false}};
        d.hasSideEffects = true;
        d.isPseudo = true;
        d.expansion = ExpansionStage::FrameLowering;
        add(LOp::CallFrameSetup, d);
    }
    {
        InstrDesc d;  // unreachable: trap/ud2 terminator (§32.5)
        d.mnemonic = "unreachable";
        d.isTerminator = true;
        d.hasSideEffects = true;
        d.isPseudo = true;
        d.expansion = ExpansionStage::FinalEncoding;
        add(LOp::Unreachable, d);
    }
    {
        // Cast legalizations (MIR Cast §32.7): widening/narrowing moves whose
        // result width differs from the operand width (uniformRegClass=false).
        const struct {
            LOp op;
            const char* mnemonic;
            RegBank bank;
            RegBank opdBank;
            bool pseudo;
        } casts[] = {
            {LOp::Sext, "sext", RegBank::GPR, RegBank::GPR, false},
            {LOp::Zext, "zext", RegBank::GPR, RegBank::GPR, false},
            {LOp::Trunc, "trunc", RegBank::GPR, RegBank::GPR, false},
            {LOp::FpExt, "fpext", RegBank::FPR, RegBank::FPR, false},
            {LOp::FpTrunc, "fptrunc", RegBank::FPR, RegBank::FPR, false},
            {LOp::IntToFp, "inttofp", RegBank::FPR, RegBank::GPR, true},
            {LOp::FpToInt, "fptoint", RegBank::GPR, RegBank::FPR, true},
        };
        for (const auto& c : casts) {
            InstrDesc d;
            d.mnemonic = c.mnemonic;
            d.resultBank = c.bank;
            d.hasResult = true;
            d.uniformRegClass = false;  // width/bank change by definition
            d.operands = {reg(c.opdBank)};
            d.isPseudo = c.pseudo;
            d.expansion = c.pseudo ? ExpansionStage::FinalEncoding
                                    : ExpansionStage::None;
            add(c.op, d);
        }
    }
    // Sorted by opcode so descs[opcode] is the descriptor (tryInstrDesc's
    // index lookup); checkConsistency enforces the density (§33.8: one
    // descriptor per target opcode) that makes that lookup sound.
    std::sort(descs.begin(), descs.end(),
              [](const InstrDesc& a, const InstrDesc& b) { return a.opcode < b.opcode; });
    return descs;
}

const std::vector<InstrDesc>& instrDescsFor(const TargetMachine& machine) {
    static const std::vector<InstrDesc> kX86Sysv = buildInstrDescs();
    if (machine.triple == "x86_64-sysv-elf") {
        return kX86Sysv;
    }
    static const std::vector<InstrDesc> kEmpty;
    return kEmpty;
}

std::uint32_t roundUp(std::uint32_t value, std::uint32_t align) {
    if (align == 0) {
        return value;
    }
    return ((value + align - 1) / align) * align;
}

}  // namespace

std::uint32_t TargetMachine::sizeOfScalar(ir::PrimKind kind) const {
    switch (kind) {
        case ir::PrimKind::Void: return 0;
        case ir::PrimKind::Bool:
        case ir::PrimKind::I8:
        case ir::PrimKind::U8: return 1;
        case ir::PrimKind::I16:
        case ir::PrimKind::U16: return 2;
        case ir::PrimKind::I32:
        case ir::PrimKind::U32:
        case ir::PrimKind::F32: return 4;
        case ir::PrimKind::I64:
        case ir::PrimKind::U64:
        case ir::PrimKind::F64:
        case ir::PrimKind::Size:
        case ir::PrimKind::Uintptr: return 8;
    }
    return 0;
}

std::uint32_t TargetMachine::alignOfScalar(ir::PrimKind kind) const {
    // LP64 System V: every scalar of the v0.1 subset is naturally aligned
    // to its size (psABI §3.1); preferred alignment equals ABI alignment
    // for all of them (no larger preferred alignment exists below 16 bytes).
    return sizeOfScalar(kind);
}

namespace {

// Layout recursion guard (Design §28.5: a defect is a diagnostic, not a
// crash). Semantic analysis rejects self-referential and mutually recursive
// composites before layout is queried, so real depth is small; the guard
// bounds the damage if that invariant is ever broken.
constexpr std::uint32_t kMaxLayoutDepth = 64;

TypeLayout layoutOfTypeImpl(const TargetMachine& machine, ir::TypeId type,
                            const ir::TypeTable& types, std::uint32_t depth) {
    TypeLayout layout;
    if (depth > kMaxLayoutDepth) {
        return layout;  // zero layout; the semantic layer rejects such input
    }
    const ir::TypeRecord& record = types.info(type);
    switch (record.kind) {
        case ir::TypeKind::Pointer: {
            layout.sizeBytes = machine.pointerSize;
            layout.abiAlignBytes = layout.sizeBytes;
            layout.preferredAlignBytes = layout.sizeBytes;
            layout.fields.push_back(FieldLayout{0, layout.sizeBytes, type});
            return layout;
        }
        case ir::TypeKind::Prim: {
            const std::uint32_t size = machine.sizeOfScalar(record.prim);
            layout.sizeBytes = size;
            layout.abiAlignBytes = size;
            layout.preferredAlignBytes = size;
            if (size != 0) {
                layout.fields.push_back(FieldLayout{0, size, type});
            }
            return layout;
        }
        case ir::TypeKind::Enum: {
            // Recorded v0.2 implementation decision: i32 representation.
            const std::uint32_t size = machine.sizeOfScalar(ir::PrimKind::I32);
            layout.sizeBytes = size;
            layout.abiAlignBytes = size;
            layout.preferredAlignBytes = size;
            layout.fields.push_back(FieldLayout{0, size, type});
            return layout;
        }
        case ir::TypeKind::Struct: {
            // §36.3 native default, identical to the C rule for the eligible
            // subset on this profile (recorded in docs/decisions.md):
            // declaration order preserved, each field at the next offset
            // satisfying its ABI alignment, aggregate alignment = strictest
            // field alignment, size rounded to the aggregate alignment.
            std::uint32_t offset = 0;
            std::uint32_t maxAlign = 1;
            for (const ir::TypeId member : record.members) {
                const TypeLayout memberLayout =
                    layoutOfTypeImpl(machine, member, types, depth + 1);
                const std::uint32_t align =
                    memberLayout.abiAlignBytes == 0 ? 1 : memberLayout.abiAlignBytes;
                offset = roundUp(offset, align);
                layout.fields.push_back(
                    FieldLayout{offset, memberLayout.sizeBytes, member});
                offset += memberLayout.sizeBytes;
                maxAlign = std::max(maxAlign, align);
            }
            const std::uint32_t rawEnd = offset;
            layout.sizeBytes = roundUp(rawEnd, maxAlign);
            layout.abiAlignBytes = maxAlign;
            layout.preferredAlignBytes = maxAlign;
            layout.tailPaddingBytes = layout.sizeBytes - rawEnd;
            return layout;
        }
        case ir::TypeKind::Union: {
            // §36.4: size sufficient for the largest member, rounded to the
            // union alignment; alignment = maximum member alignment; every
            // member sits at offset 0; no implicit runtime tag.
            std::uint32_t maxSize = 0;
            std::uint32_t maxAlign = 1;
            for (const ir::TypeId member : record.members) {
                const TypeLayout memberLayout =
                    layoutOfTypeImpl(machine, member, types, depth + 1);
                maxSize = std::max(maxSize, memberLayout.sizeBytes);
                const std::uint32_t align =
                    memberLayout.abiAlignBytes == 0 ? 1 : memberLayout.abiAlignBytes;
                maxAlign = std::max(maxAlign, align);
                layout.fields.push_back(
                    FieldLayout{0, memberLayout.sizeBytes, member});
            }
            layout.sizeBytes = roundUp(maxSize, maxAlign);
            layout.abiAlignBytes = maxAlign;
            layout.preferredAlignBytes = maxAlign;
            layout.tailPaddingBytes = layout.sizeBytes - maxSize;
            return layout;
        }
        case ir::TypeKind::Array: {
            // §36.5: stride = element allocation size; total size =
            // stride * count. u32-saturating; the semantic layer rejects
            // programs whose aggregate size overflows the u32 span model
            // (docs/decisions.md v0.2).
            const TypeLayout elem =
                layoutOfTypeImpl(machine, record.elem, types, depth + 1);
            const std::uint64_t total =
                static_cast<std::uint64_t>(elem.sizeBytes) * record.count;
            layout.strideBytes = elem.sizeBytes;
            layout.sizeBytes = total > 0xFFFFFFFFu
                                   ? 0xFFFFFFFFu
                                   : static_cast<std::uint32_t>(total);
            layout.abiAlignBytes =
                elem.abiAlignBytes == 0 ? 1 : elem.abiAlignBytes;
            layout.preferredAlignBytes = layout.abiAlignBytes;
            // One element-descriptor field at offset 0; per-element entries
            // are not materialized (the stride fully determines them).
            layout.fields.push_back(FieldLayout{0, elem.sizeBytes, record.elem});
            return layout;
        }
        case ir::TypeKind::Distinct: {
            // v0.3 §16.8: a distinct type's layout is exactly its
            // representation's layout — identical size, ABI/preferred
            // alignment, and stride. Delegation is by unwrapping first, so
            // fields appear exactly when the representation is a composite
            // (a scalar repr contributes its single field precisely as a
            // direct query of that scalar does).
            return layoutOfTypeImpl(machine, types.unwrapDistinct(type), types,
                                    depth + 1);
        }
        case ir::TypeKind::Function:
            // v0.3 §16.10: a function type is not an object type — it exists
            // only as the pointee of a function-pointer value, which the
            // Pointer branch above sizes as a plain 8-byte code address
            // without inspecting the pointee record (kind checks only). A
            // direct query therefore has no object representation: zero
            // layout (value-typed use of a function type is rejected
            // upstream).
            break;
    }
    return layout;
}

}  // namespace

TypeLayout TargetMachine::layoutOfType(ir::TypeId type, const ir::TypeTable& types) const {
    return layoutOfTypeImpl(*this, type, types, 0);
}

TypeLayout TargetMachine::layoutCompound(const std::vector<ir::TypeId>& members) const {
    // C-style sequential layout under the LP64 model (§34.3 aggregate
    // rules): each member placed at the next multiple of its ABI alignment,
    // total size rounded to the strictest member alignment.
    TypeLayout layout;
    std::uint32_t offset = 0;
    std::uint32_t maxAlign = 1;
    // Alignment facts are queried per member from the layout service; sizes
    // come from the same service.
    ir::TypeTable types;  // default-constructed table interns all primitives
    for (const ir::TypeId member : members) {
        const TypeLayout memberLayout = layoutOfType(member, types);
        const std::uint32_t align = memberLayout.abiAlignBytes;
        if (align == 0) {
            continue;  // void member contributes nothing
        }
        offset = roundUp(offset, align);
        layout.fields.push_back(FieldLayout{offset, memberLayout.sizeBytes, member});
        offset += memberLayout.sizeBytes;
        maxAlign = std::max(maxAlign, align);
    }
    const std::uint32_t rawEnd = offset;
    layout.sizeBytes = roundUp(rawEnd, maxAlign);
    layout.abiAlignBytes = maxAlign;
    layout.preferredAlignBytes = maxAlign;
    layout.tailPaddingBytes = layout.sizeBytes - rawEnd;
    return layout;
}

ir::RegisterId TargetMachine::registerByName(std::string_view name) const {
    const std::vector<PhysReg>& regs = registersFor(*this);
    for (std::size_t i = 0; i < regs.size(); ++i) {
        if (regs[i].name == name) {
            return ir::RegisterId{static_cast<std::uint32_t>(i + 1)};
        }
    }
    return ir::RegisterId::Invalid;
}

const PhysReg* TargetMachine::tryRegInfo(ir::RegisterId id) const {
    if (!ir::valid(id)) {
        return nullptr;
    }
    const std::vector<PhysReg>& regs = registersFor(*this);
    const std::uint32_t index = static_cast<std::uint32_t>(id) - 1;
    if (index >= regs.size()) {
        return nullptr;
    }
    return &regs[index];
}

bool TargetMachine::isReserved(ir::RegisterId id) const {
    const PhysReg* info = tryRegInfo(id);
    return info != nullptr && info->isReserved;
}

bool TargetMachine::aliases(ir::RegisterId a, ir::RegisterId b) const {
    const PhysReg* ra = tryRegInfo(a);
    const PhysReg* rb = tryRegInfo(b);
    if (ra == nullptr || rb == nullptr) {
        return false;
    }
    const ir::RegisterId rootA = ir::valid(ra->root) ? ra->root : a;
    const ir::RegisterId rootB = ir::valid(rb->root) ? rb->root : b;
    return rootA == rootB;  // §33.7 register-unit aliasing (overlapping views)
}

ir::RegisterId TargetMachine::subRegister(ir::RegisterId id, std::uint32_t widthBits) const {
    const PhysReg* info = tryRegInfo(id);
    if (info == nullptr) {
        return ir::RegisterId::Invalid;
    }
    const ir::RegisterId root = ir::valid(info->root) ? info->root : id;
    if (info->bank == RegBank::GPR && widthBits == 64) {
        return root;
    }
    if (info->bank == RegBank::GPR && widthBits == 32) {
        // 32-bit view of the same storage: root's d-register follows the
        // 64-bit roots in the table.
        const auto rootIndex = static_cast<std::uint32_t>(root);
        if (rootIndex >= 1 && rootIndex <= 16) {
            return ir::RegisterId{16 + rootIndex};
        }
        return id;  // already a 32-bit view
    }
    if (info->bank == RegBank::FPR) {
        return root;  // XMM width is an operand-size property, not a view
    }
    if (info->bank == RegBank::Flags) {
        return root;
    }
    return ir::RegisterId::Invalid;
}

bool TargetMachine::inBank(ir::RegisterId id, RegBank bank) const {
    const PhysReg* info = tryRegInfo(id);
    return info != nullptr && info->bank == bank;
}

std::vector<ir::RegisterId> TargetMachine::bankRegisters(RegBank bank,
                                                         std::uint32_t widthBits) const {
    std::vector<ir::RegisterId> result;
    const std::vector<PhysReg>& regs = registersFor(*this);
    for (std::size_t i = 0; i < regs.size(); ++i) {
        if (regs[i].bank == bank && regs[i].widthBits == widthBits) {
            result.push_back(ir::RegisterId{static_cast<std::uint32_t>(i + 1)});
        }
    }
    return result;
}

std::vector<ir::RegisterId> TargetMachine::reservedRegisters() const {
    std::vector<ir::RegisterId> result;
    const std::vector<PhysReg>& regs = registersFor(*this);
    for (std::size_t i = 0; i < regs.size(); ++i) {
        if (regs[i].isReserved) {
            result.push_back(ir::RegisterId{static_cast<std::uint32_t>(i + 1)});
        }
    }
    return result;
}

std::vector<ir::RegisterId> TargetMachine::gpArgRegisterIds() const {
    std::vector<ir::RegisterId> result;
    for (const std::string& name : gpArgRegs) {
        result.push_back(registerByName(name));
    }
    return result;
}

std::vector<ir::RegisterId> TargetMachine::fpArgRegisterIds() const {
    std::vector<ir::RegisterId> result;
    for (const std::string& name : fpArgRegs) {
        result.push_back(registerByName(name));
    }
    return result;
}

std::vector<ir::RegisterId> TargetMachine::calleeSavedRegisterIds() const {
    std::vector<ir::RegisterId> result;
    for (const std::string& name : calleeSaved) {
        result.push_back(registerByName(name));
    }
    return result;
}

std::vector<ir::RegisterId> TargetMachine::callerClobberedRegisterIds() const {
    // Roots that are neither reserved nor callee-saved (§33.7/§33.9):
    // the register mask a call must carry.
    std::vector<ir::RegisterId> result;
    const std::vector<ir::RegisterId> saved = calleeSavedRegisterIds();
    for (const ir::RegisterId reg : bankRegisters(RegBank::GPR, 64)) {
        if (isReserved(reg) || std::find(saved.begin(), saved.end(), reg) != saved.end()) {
            continue;
        }
        result.push_back(reg);
    }
    for (const ir::RegisterId reg : bankRegisters(RegBank::FPR, 128)) {
        if (isReserved(reg) || std::find(saved.begin(), saved.end(), reg) != saved.end()) {
            continue;
        }
        result.push_back(reg);
    }
    return result;
}

ir::RegisterId TargetMachine::intResultRegisterId() const {
    return registerByName(intResultReg);
}

ir::RegisterId TargetMachine::fpResultRegisterId() const {
    return registerByName(fpResultReg);
}

const InstrDesc* TargetMachine::tryInstrDesc(std::uint16_t opcode) const {
    const std::vector<InstrDesc>& descs = instrDescsFor(*this);
    if (opcode >= descs.size()) {
        return nullptr;
    }
    return &descs[opcode];
}

std::size_t TargetMachine::instrDescCount() const {
    return instrDescsFor(*this).size();
}

bool TargetMachine::checkConsistency(std::string* why) const {
    const std::vector<PhysReg>& regs = registersFor(*this);
    if (regs.empty()) {
        if (why != nullptr) {
            *why = "no register table for target triple '" + triple + "'";
        }
        return false;
    }
    const auto fail = [why](const std::string& reason) {
        if (why != nullptr) {
            *why = reason;
        }
        return false;
    };
    for (const std::string& name : gpArgRegs) {
        const ir::RegisterId id = registerByName(name);
        const PhysReg* info = tryRegInfo(id);
        if (info == nullptr || info->bank != RegBank::GPR || info->widthBits != 64) {
            return fail("GP argument register '" + name + "' is not a 64-bit GPR");
        }
        if (info->isReserved) {
            return fail("GP argument register '" + name + "' is reserved");
        }
    }
    for (const std::string& name : fpArgRegs) {
        const PhysReg* info = tryRegInfo(registerByName(name));
        if (info == nullptr || info->bank != RegBank::FPR) {
            return fail("FP argument register '" + name + "' is not an FPR");
        }
    }
    const std::vector<ir::RegisterId> gp = gpArgRegisterIds();
    const std::vector<ir::RegisterId> fp = fpArgRegisterIds();
    const std::vector<ir::RegisterId> saved = calleeSavedRegisterIds();
    for (const ir::RegisterId reg : saved) {
        const PhysReg* info = tryRegInfo(reg);
        if (info == nullptr) {
            return fail("callee-saved register does not resolve in the register table");
        }
        if (info->bank != RegBank::GPR || info->widthBits != 64) {
            return fail("callee-saved register '" + info->name + "' is not a 64-bit GPR");
        }
        if (info->isReserved && info->name == "rbp") {
            // The frame pointer register (rbp on the reference profile,
            // §35.14 callee-saved list per the SysV psABI) is BOTH
            // callee-saved and reserved: it is reserved as the frame
            // pointer (§33.11/§37.3) and the psABI still classifies it as
            // callee-saved. That one overlap is profile fact, not an
            // inconsistency. Wave-1 finding, fixed here.
        } else if (info->isReserved) {
            return fail("callee-saved register '" + info->name + "' is reserved");
        }
        if (std::find(gp.begin(), gp.end(), reg) != gp.end() ||
            std::find(fp.begin(), fp.end(), reg) != fp.end()) {
            return fail("callee-saved register '" + info->name + "' is also an argument register");
        }
    }
    for (const ir::RegisterId argReg : gp) {
        if (std::find(saved.begin(), saved.end(), argReg) != saved.end()) {
            return fail("argument register is callee-saved");
        }
    }
    if (tryRegInfo(intResultRegisterId()) == nullptr ||
        tryRegInfo(fpResultRegisterId()) == nullptr) {
        return fail("result register does not resolve");
    }
    if (stackAlignment != 16 || pointerSize != 8 || !littleEndian) {
        return fail("stack alignment / pointer size / endianness do not match the profile");
    }
    // Descriptors: dense over opcodes, implicit registers resolve.
    const std::vector<InstrDesc>& descs = instrDescsFor(*this);
    for (std::size_t i = 0; i < descs.size(); ++i) {
        if (descs[i].opcode != static_cast<std::uint16_t>(i)) {
            return fail("instruction descriptor table is not dense");
        }
        for (const ir::RegisterId reg : descs[i].implicitUses) {
            if (tryRegInfo(reg) == nullptr) {
                return fail("descriptor implicit use does not resolve");
            }
        }
        for (const ir::RegisterId reg : descs[i].implicitDefs) {
            if (tryRegInfo(reg) == nullptr) {
                return fail("descriptor implicit def does not resolve");
            }
        }
        if (descs[i].isPseudo && descs[i].expansion == ExpansionStage::None) {
            return fail(std::string(descs[i].mnemonic) +
                        " is a pseudo without a documented expansion stage");
        }
    }
    return true;
}

const TargetMachine& referenceTarget() {
    static const TargetMachine kReference;
    return kReference;
}

}  // namespace infinity::target
