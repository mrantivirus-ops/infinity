// Machine finalization: frame lowering and final pseudo elimination.
// See finalize.hpp for the full contract basis (Design §27.4/§27.6, §33.2,
// §33.11/§33.12, §35.7/§35.16, §37, §38.3; docs/decisions.md "v0.4
// milestone" frame policy). This translation unit implements the pass; the
// frame arithmetic and every documented policy choice carry the governing
// section references at the point of the decision.
#include "compiler/passes/machine_finalization/finalize.hpp"

#include <algorithm>
#include <cstddef>
#include <set>
#include <cstdint>
#include <limits>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace infinity::codegen {

// Stage-namespace alias (the driver.cpp convention, §27.5 naming).
namespace lir = ir::lir;

namespace {

// Raw id views (the lir.cpp convention; ids.hpp keeps opaque wrappers).
constexpr std::uint32_t rawId(ir::FunctionId id) noexcept {
    return static_cast<std::uint32_t>(id);
}
constexpr std::int32_t rawId(ir::FrameIndex id) noexcept {
    return static_cast<std::int32_t>(id);
}
constexpr std::uint32_t rawId(ir::SymbolId id) noexcept {
    return static_cast<std::uint32_t>(id);
}
constexpr std::uint32_t rawId(ir::VRegId id) noexcept {
    return static_cast<std::uint32_t>(id);
}

// x86_64 text alignment of the reference profile (§35.14; the psABI's
// recommended function alignment). Function symbols carry alignment 16.
constexpr std::uint32_t kFunctionAlignment = 16;

// Callee-save slot geometry: one 8-byte stack slot per saved physical
// register (§33.11 CalleeSaveSlot; §37.6 callee-saved register saves).
constexpr std::uint32_t kCalleeSaveSlotSize = 8;

[[nodiscard]] std::uint64_t alignForward(std::uint64_t value,
                                          std::uint64_t alignment) noexcept {
    // Works for any nonzero alignment (no power-of-two assumption about
    // hand-built input); alignment 0 is treated as "no constraint".
    if (alignment == 0u) {
        return value;
    }
    return ((value + alignment - 1u) / alignment) * alignment;
}

[[nodiscard]] bool fitsInt32(std::int64_t value) noexcept {
    return value >= static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::min()) &&
           value <= static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max());
}

[[nodiscard]] bool fitsUint32(std::uint64_t value) noexcept {
    return value <= static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max());
}

// ---------------------------------------------------------------------------
// Symbol table construction (§38.3) ----------------------------------------
// ---------------------------------------------------------------------------

// Deterministic symbol interning with strong-name collision detection
// (§35.13: "Two distinct declarations cannot silently claim the same strong
// external symbol in one linked image"). Entities are keyed by kind + raw
// id, so the same entity encountered twice reuses one symbol index while
// two different entities claiming one name fail closed.
class SymbolTable {
public:
    static constexpr std::uint32_t kFail = 0xFFFFFFFFu;

    explicit SymbolTable(FinalModule& out) : out_(out) {}

    // Defined function body symbol (Text).
    [[nodiscard]] std::uint32_t internFunction(ir::FunctionId id,
                                               const std::string& name) {
        const std::string key = "f" + std::to_string(rawId(id));
        if (const auto known = byFunction_.find(rawId(id)); known != byFunction_.end()) {
            return known->second;
        }
        // v0.4 overload disambiguation (§35.13: mangling encodes the
        // overload signature; the full mangling scheme is an open owner
        // decision, so the minimal deterministic v0.4 form appends the
        // function identity to the second and later overloads of one
        // name — symbol identity stays per FunctionId).
        std::string symbolName =
            name.empty() ? "__inf_fn" + std::to_string(rawId(id)) : name;
        if (const auto known = byName_.find(symbolName);
            known != byName_.end() && entities_[known->second] != key) {
            symbolName += "." + std::to_string(rawId(id));
        }
        const std::uint32_t index = internName(symbolName, key);
        if (index != kFail) {
            byFunction_.emplace(rawId(id), index);
        }
        return index;
    }

    // Undefined external reference (resolved by the platform linker
    // against the runtime shim / libc; docs/decisions.md v0.4).
    [[nodiscard]] std::uint32_t internExternal(ir::FunctionId id,
                                                const std::string& name) {
        if (const auto known = byFunction_.find(rawId(id)); known != byFunction_.end()) {
            return known->second;  // same function entity: reuse
        }
        const std::string key = "f" + std::to_string(rawId(id));
        const std::string symbolName =
            name.empty() ? "__inf_ext" + std::to_string(rawId(id)) : name;
        if (const auto known = byName_.find(symbolName); known != byName_.end()) {
            return entities_[known->second] == key ? known->second : kFail;
        }
        ObjSymbol entry;
        entry.name = symbolName;
        entry.kind = ObjSymbol::Kind::External;
        entry.defined = false;  // undefined reference: section is ignored
        entry.section = ObjSection::Text;
        entry.alignment = 1;
        const std::uint32_t index = appendEntity(key, std::move(entry));
        if (index != kFail) {
            byFunction_.emplace(rawId(id), index);
        }
        return index;
    }

    // Zero-initialized global object (Bss; recorded v0.4 decision). The
    // name is the semantic declaration name when one is recorded, else a
    // deterministic synthesized constant name (a finalization naming
    // policy; kind/section/size/alignment are the pinned contract).
    [[nodiscard]] std::uint32_t internGlobal(
        ir::SymbolId symbol, const target::TypeLayout& layout,
        const std::string& declaredName) {
        const std::string key = "g" + std::to_string(rawId(symbol));
        if (const auto known = bySymbol_.find(rawId(symbol)); known != bySymbol_.end()) {
            return known->second;
        }
        const std::string symbolName =
            declaredName.empty() ? "__inf_g" + std::to_string(rawId(symbol))
                                 : declaredName;
        if (const auto known = byName_.find(symbolName); known != byName_.end()) {
            return entities_[known->second] == key ? known->second : kFail;
        }
        ObjSymbol entry;
        entry.name = symbolName;
        entry.kind = ObjSymbol::Kind::Object;
        entry.defined = true;
        entry.section = ObjSection::Bss;
        entry.size = layout.sizeBytes;
        entry.alignment = layout.abiAlignBytes;
        const std::uint32_t index = appendEntity(key, std::move(entry));
        if (index != kFail) {
            bySymbol_.emplace(rawId(symbol), index);
        }
        return index;
    }

    // String literal constant (Rodata). The stored convention: LModule
    // stringData bytes are the decoded literal content WITHOUT the
    // terminating NUL; the object is u8[len+1] — the interpreter writes
    // bytes plus the NUL (interpreter.cpp "String-literal data cells"),
    // so the object size is bytes + 1 and the alignment is 1 (u8 element
    // alignment; §36.5).
    [[nodiscard]] std::uint32_t internString(ir::SymbolId symbol, std::size_t bytes) {
        const std::string key = "s" + std::to_string(rawId(symbol));
        if (const auto known = bySymbol_.find(rawId(symbol)); known != bySymbol_.end()) {
            return known->second;
        }
        const std::string symbolName = "__inf_str" + std::to_string(rawId(symbol));
        if (const auto known = byName_.find(symbolName); known != byName_.end()) {
            return entities_[known->second] == key ? known->second : kFail;
        }
        ObjSymbol entry;
        entry.name = symbolName;
        entry.kind = ObjSymbol::Kind::Object;
        entry.defined = true;
        entry.section = ObjSection::Rodata;
        entry.size = static_cast<std::uint64_t>(bytes) + 1u;  // + trailing NUL
        entry.alignment = 1;
        const std::uint32_t index = appendEntity(key, std::move(entry));
        if (index != kFail) {
            bySymbol_.emplace(rawId(symbol), index);
        }
        return index;
    }

    [[nodiscard]] std::uint32_t functionIndex(ir::FunctionId id) const {
        const auto known = byFunction_.find(rawId(id));
        return known == byFunction_.end() ? kFail : known->second;
    }

    [[nodiscard]] std::uint32_t symbolIndex(ir::SymbolId id) const {
        const auto known = bySymbol_.find(rawId(id));
        return known == bySymbol_.end() ? kFail : known->second;
    }

    // Recorded symbol name of one table index (the disambiguated name for
    // overloaded functions; the FFunction::name contract cites the symbol).
    [[nodiscard]] const std::string& nameOf(std::uint32_t index) const {
        static const std::string kUnknown = "<unknown-symbol>";
        return index < out_.symbols.size() ? out_.symbols[index].name : kUnknown;
    }

private:
    // Defined function bodies (Text) share the FunctionId entity space with
    // extern declarations of the same function, so both route through the
    // byFunction_ identity map first.
    [[nodiscard]] std::uint32_t internName(const std::string& name,
                                           const std::string& entityKey) {
        if (const auto known = byName_.find(name); known != byName_.end()) {
            if (entities_[known->second] == entityKey) {
                return known->second;  // same entity: deduplicate
            }
            return kFail;  // two different entities claim one strong name
        }
        ObjSymbol entry;
        entry.name = name;
        entry.kind = ObjSymbol::Kind::Function;
        entry.defined = true;
        entry.section = ObjSection::Text;
        entry.alignment = kFunctionAlignment;  // size stays 0: encoder fills
        return appendEntity(entityKey, std::move(entry));
    }

    [[nodiscard]] std::uint32_t appendEntity(const std::string& entityKey,
                                             ObjSymbol entry) {
        const std::uint32_t index =
            static_cast<std::uint32_t>(out_.symbols.size());
        const std::string name = entry.name;  // copy before the move
        out_.symbols.push_back(std::move(entry));
        byName_.emplace(name, index);
        entities_.push_back(entityKey);
        return index;
    }

    FinalModule& out_;
    std::unordered_map<std::string, std::uint32_t> byName_;
    std::vector<std::string> entities_;  // entities_[symbolIndex]
    std::unordered_map<std::uint32_t, std::uint32_t> byFunction_;
    std::unordered_map<std::uint32_t, std::uint32_t> bySymbol_;
};

// ---------------------------------------------------------------------------
// Frame layout (§37; recorded v0.4 frame policy) ---------------------------
// ---------------------------------------------------------------------------

// Resolved frame geometry of one function. All offsets are byte
// displacements from the post-prologue rsp (the frame pointer is omitted
// per the recorded policy; every access is rsp-relative).
struct FrameLayout {
    // Offset of every existing frame object, keyed by raw FrameIndex.
    // IncomingArg homes carry positive offsets beyond the frame top
    // (return address + caller outgoing area; §33.11 IncomingArg).
    std::unordered_map<std::int32_t, std::int32_t> offsets;
    // Resolved callee-save slots in save order: physical register and the
    // displacement of its slot (§33.3 CalleeSaveRecord honored; fresh
    // slots are created for records without a usable existing slot).
    std::vector<std::pair<ir::RegisterId, std::int32_t>> saveSlots;
    std::uint32_t frameSize = 0;      // prologue 'sub rsp, frameSize'
    std::uint32_t outgoingBytes = 0;  // shared outgoing argument region
    bool hasCalls = false;
};

[[nodiscard]] bool reportIce(diag::DiagnosticEngine& diags, source::SourceSpan span,
                             const std::string& message) {
    diags.report(diag::Severity::Ice, diag::DiagCode::IrVerificationFailed, span,
                 "machine finalization: " + message);
    return false;
}

// Stack-argument pieces of the entry signature, in parameter order
// (used to place IncomingArg homes; §35.16 entry lowering). LFunction
// abiSignatures entry 0 is the function's own signature (lir.hpp §33.9);
// a defensive lookup accepts the first record whose function id matches
// (hand-built modules may carry only call sites).
[[nodiscard]] const std::vector<abi::ABIPiece>& entryStackPieces(
    const lir::LFunction& fn) {
    for (const abi::ABISignature& signature : fn.abiSignatures) {
        if (signature.function == fn.function) {
            return signature.params;
        }
    }
    static const std::vector<abi::ABIPiece> kEmpty;
    return kEmpty;
}

// Assigns offsets to every frame object and derives the frame size.
//
// Layout (lowest addresses first; §37.2 categories):
//   [rsp + 0 .. outgoingBytes)  ONE shared outgoing argument region,
//                               sized by the largest call site's outgoing
//                               bytes rounded to the call boundary
//   above it                    spill slots, then local slots, then
//                               callee-save slots (existing, then fresh),
//                               each aligned to its own alignment
//   incoming-arg homes          frameSize + 8 + caller stack offset
//                               (beyond the frame top; positive disp)
//
// Call-boundary arithmetic (§37.4; §35.14 SysV psABI): at function entry
// rsp ≡ -pointerSize (mod stackAlignment) because the call pushed the
// return address onto a 16-aligned stack; after 'sub rsp, frameSize' the
// stack must be 0 (mod stackAlignment) AT EVERY CALL, so
//   frameSize ≡ pointerSize (mod stackAlignment)   [8 mod 16 on x86_64]
// The epilogue restores rsp exactly by adding frameSize back, so the
// return path also preserves the caller's invariant. No red zone use: all
// frame accesses are inside the allocated frame (§35.14 note; kernel-safe
// policy).
[[nodiscard]] bool layoutFunction(const lir::LFunction& fn,
                                  const target::TargetMachine& machine,
                                  FrameLayout& layout,
                                  diag::DiagnosticEngine& diags) {
    // Largest call site's outgoing area, rounded to the call boundary
    // (recorded v0.4 decision; closes the wave 3 ABI rounding item).
    std::uint64_t outgoing = 0;
    for (const lir::LBlock& block : fn.blocks) {
        for (const lir::LInstr& instr : block.instrs) {
            if (instr.op != lir::LOp::Call) {
                continue;
            }
            layout.hasCalls = true;
            if (instr.abiSignature == lir::LInstr::kNoAbiSignature ||
                instr.abiSignature >= fn.abiSignatures.size()) {
                return reportIce(diags, instr.span, "call records no usable ABI signature");
            }
            const abi::ABISignature& signature =
                fn.abiSignatures[instr.abiSignature];
            outgoing = std::max<std::uint64_t>(
                outgoing,
                alignForward(signature.outgoingArgAreaBytes, machine.stackAlignment));
        }
    }
    // CallFrameSetup markers (§33.12, FrameLowering stage) contribute their
    // recorded outgoing bytes to the shared region, then vanish: the
    // argument stores themselves are materialized at the following Call.
    for (const lir::LBlock& block : fn.blocks) {
        for (const lir::LInstr& instr : block.instrs) {
            if (instr.op != lir::LOp::CallFrameSetup || instr.operands.empty()) {
                continue;
            }
            if (const auto* bytes = std::get_if<std::int64_t>(&instr.operands[0])) {
                const std::uint64_t recorded =
                    *bytes < 0 ? std::uint64_t{0}
                               : static_cast<std::uint64_t>(*bytes);
                outgoing = std::max<std::uint64_t>(
                    outgoing,
                    alignForward(recorded, machine.stackAlignment));
            }
        }
    }

    // Pre-existing OutgoingArg objects lay out from the region base in
    // frame order (the current producers pass stack arguments through the
    // Call signature, so this only covers foreign producers defensively).
    std::uint64_t cursor = 0;
    for (const lir::FrameObject& object : fn.frame) {
        if (object.category != lir::FrameCategory::OutgoingArg) {
            continue;
        }
        const std::uint64_t offset =
            alignForward(cursor, object.alignment == 0u ? 1u : object.alignment);
        if (offset > static_cast<std::uint64_t>(
                std::numeric_limits<std::int32_t>::max())) {
            return reportIce(diags, fn.span,
                             "outgoing-arg frame offset exceeds the 32-bit bound");
        }
        layout.offsets.emplace(rawId(object.index), static_cast<std::int32_t>(offset));
        cursor = offset + object.size;
    }
    outgoing = std::max<std::uint64_t>(
        outgoing, alignForward(cursor, machine.stackAlignment));
    cursor = outgoing;

    // Spill slots, then local slots (§33.11; allocator-created spill
    // objects have valid size/alignment by the §33.15 output contract).
    const lir::FrameCategory upperGroups[2] = {lir::FrameCategory::SpillSlot,
                                               lir::FrameCategory::LocalSlot};
    for (const lir::FrameCategory group : upperGroups) {
        for (const lir::FrameObject& object : fn.frame) {
            if (object.category != group || !ir::valid(object.index)) {
                continue;
            }
            const std::uint64_t offset =
                alignForward(cursor, object.alignment == 0u ? 1u : object.alignment);
            if (offset > static_cast<std::uint64_t>(
                    std::numeric_limits<std::int32_t>::max())) {
                return reportIce(diags, fn.span,
                                 "slot frame offset exceeds the 32-bit bound");
            }
            layout.offsets.emplace(rawId(object.index), static_cast<std::int32_t>(offset));
            cursor = offset + object.size;
        }
    }
    // Existing callee-save slots: 8-byte slots at 8-byte alignment; the
    // reserved extent is at least one slot even if a record understates
    // the object size (a save slot must hold a whole physical register).
    for (const lir::FrameObject& object : fn.frame) {
        if (object.category != lir::FrameCategory::CalleeSaveSlot ||
            !ir::valid(object.index)) {
            continue;
        }
        const std::uint64_t alignment = std::max<std::uint64_t>(object.alignment,
                                                                 kCalleeSaveSlotSize);
        const std::uint64_t offset = alignForward(cursor, alignment);
        if (offset > static_cast<std::uint64_t>(
                std::numeric_limits<std::int32_t>::max())) {
            return reportIce(diags, fn.span,
                             "callee-save slot offset exceeds the 32-bit bound");
        }
        layout.offsets.emplace(rawId(object.index), static_cast<std::int32_t>(offset));
        cursor = offset + std::max<std::uint64_t>(object.size, kCalleeSaveSlotSize);
    }
    // Fresh callee-save slots for records without a usable existing slot
    // (§37.6; memory-based callee-saves per the recorded frame policy).
    for (const lir::CalleeSaveRecord& record : fn.calleeSaves) {
        if (!ir::valid(record.reg)) {
            return reportIce(diags, fn.span,
                             "callee-save record carries no physical register");
        }
        const bool hasSlot =
            ir::valid(record.slot) && layout.offsets.count(rawId(record.slot)) != 0;
        std::int32_t slotOffset = 0;
        if (hasSlot) {
            slotOffset = layout.offsets.at(rawId(record.slot));
        } else {
            const std::uint64_t offset = alignForward(cursor, kCalleeSaveSlotSize);
            if (offset > static_cast<std::uint64_t>(
                    std::numeric_limits<std::int32_t>::max())) {
                return reportIce(diags, fn.span,
                                 "fresh callee-save slot offset exceeds the 32-bit bound");
            }
            slotOffset = static_cast<std::int32_t>(offset);
            if (ir::valid(record.slot)) {
                layout.offsets.emplace(rawId(record.slot), slotOffset);
            }
            cursor = offset + kCalleeSaveSlotSize;
        }
        layout.saveSlots.emplace_back(record.reg, slotOffset);
    }

    // Frame size: total must round up so frameSize ≡ pointerSize (mod
    // stackAlignment). A frame with no objects, no callee saves and no
    // calls needs no stack adjustment at all.
    const std::uint64_t total = cursor;
    if (total == 0u && !layout.hasCalls && layout.saveSlots.empty()) {
        layout.frameSize = 0;
        layout.outgoingBytes = 0;
    } else {
        const std::uint64_t boundary =
            machine.stackAlignment == 0u ? 1u : machine.stackAlignment;
        const std::uint64_t pad = (static_cast<std::uint64_t>(machine.pointerSize) -
                                   total % boundary + boundary) % boundary;
        const std::uint64_t frameSize = total + pad;
        if (!fitsUint32(frameSize) || !fitsInt32(static_cast<std::int64_t>(frameSize))) {
            return reportIce(diags, fn.span, "frame size exceeds the 32-bit encoding bound");
        }
        layout.frameSize = static_cast<std::uint32_t>(frameSize);
        // outgoing ≤ total ≤ frameSize, so the uint32 cast is safe here.
        layout.outgoingBytes = static_cast<std::uint32_t>(outgoing);
    }

    // Incoming stack-argument homes (§33.11 IncomingArg; §35.16): the
    // caller's outgoing slot at caller offset 'off' sits at
    // [entry rsp + pointerSize + off] = [rsp + frameSize + pointerSize +
    // off] after the prologue. FrameObjects were created one per
    // stack-classified parameter in parameter order, so the i-th home
    // matches the i-th Stack piece of the entry signature.
    const std::vector<abi::ABIPiece>& params = entryStackPieces(fn);
    std::vector<std::uint32_t> stackPieceOffsets;
    for (const abi::ABIPiece& piece : params) {
        if (piece.kind == abi::PieceLocationKind::Stack) {
            stackPieceOffsets.push_back(piece.index);
        }
    }
    std::size_t nextPiece = 0;
    for (const lir::FrameObject& object : fn.frame) {
        if (object.category != lir::FrameCategory::IncomingArg ||
            !ir::valid(object.index)) {
            continue;
        }
        if (nextPiece >= stackPieceOffsets.size()) {
            return reportIce(diags, fn.span,
                             "incoming-argument frame object has no matching stack "
                             "piece in the entry ABI signature");
        }
        const std::int64_t offset = static_cast<std::int64_t>(layout.frameSize) +
                                    static_cast<std::int64_t>(machine.pointerSize) +
                                    static_cast<std::int64_t>(
                                        stackPieceOffsets[nextPiece]);
        if (!fitsInt32(offset)) {
            return reportIce(diags, fn.span,
                             "incoming-argument offset exceeds the 32-bit bound");
        }
        layout.offsets.emplace(rawId(object.index), static_cast<std::int32_t>(offset));
        ++nextPiece;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Per-instruction rewrite into FInstrs ---------------------------------------
// ---------------------------------------------------------------------------

class FunctionRewriter {
public:
    FunctionRewriter(const lir::LFunction& fn, const FrameLayout& layout,
                     const target::TargetMachine& machine, const ir::TypeTable& types,
                     const SymbolTable& symbols, diag::DiagnosticEngine& diags)
        : fn_(fn), layout_(layout), machine_(machine), types_(types),
          symbols_(symbols), diags_(diags), rsp_(machine.registerByName("rsp")) {
        // Wave 4 measured optimization (Directive 001): raw-id index over the
        // (immutable during rewrite) vreg table. physOf/widthOfVReg/
        // widthBytes scanned the whole table per call (O(P*V) per function —
        // measured 3.9 s on the 200-local stress compile); the index makes
        // each lookup O(1) with identical results and failure paths.
        for (const lir::VRegInfo& vreg : fn_.vregs) {
            // emplace: first-wins, mirroring the linear scan's first match
            // (ids are unique per the §33.6 contract; defensive parity).
            vregIndex_.emplace(rawId(vreg.id), &vreg);
        }
    }

    [[nodiscard]] bool run(FFunction& out);

private:
    [[nodiscard]] bool fail(source::SourceSpan span, const std::string& message) {
        if (failed_) {
            return false;
        }
        failed_ = true;
        return reportIce(diags_, span, message);
    }

    // Physical register of a virtual register (§33.2 state 2: post-RA LIR
    // contains no unassigned virtual register; unassigned -> fail closed).
    [[nodiscard]] ir::RegisterId physOf(ir::VRegId vreg, source::SourceSpan span) {
        const lir::VRegInfo* info = lookupVReg(vreg);
        if (info == nullptr) {
            (void)fail(span, "virtual register v" + std::to_string(rawId(vreg)) +
                                " is not registered in the function");
            return ir::RegisterId::Invalid;
        }
        if (!ir::valid(info->assignedPhys)) {
            (void)fail(span, "virtual register v" + std::to_string(rawId(vreg)) +
                                 " has no physical assignment (post-RA state violated)");
            return ir::RegisterId::Invalid;
        }
        return info->assignedPhys;
    }

    // Storage width of a virtual register (§33.5 operand width; used by the
    // encoder's widening/narrowing forms where the register root carries no
    // width of its own).
    [[nodiscard]] std::uint16_t widthOfVReg(ir::VRegId vreg) const {
        const lir::VRegInfo* info = lookupVReg(vreg);
        return info == nullptr ? 0u
                               : static_cast<std::uint16_t>(info->widthBits);
    }

    // Raw-id index backing for physOf/widthOfVReg/widthBytes (see the
    // constructor).
    [[nodiscard]] const lir::VRegInfo* lookupVReg(ir::VRegId vreg) const {
        const auto it = vregIndex_.find(rawId(vreg));
        return it == vregIndex_.end() ? nullptr : it->second;
    }

    // A register operand in either variant form (pre-RA vreg / phys).
    [[nodiscard]] ir::RegisterId physOfOperand(const lir::LOperand& operand,
                                               source::SourceSpan span) {
        if (const auto* vreg = std::get_if<ir::VRegId>(&operand)) {
            return physOf(*vreg, span);
        }
        if (const auto* phys = std::get_if<ir::RegisterId>(&operand)) {
            return *phys;
        }
        (void)fail(span, "expected a register operand");
        return ir::RegisterId::Invalid;
    }

    [[nodiscard]] std::uint32_t widthBytes(ir::VRegId vreg) const {
        const lir::VRegInfo* info = lookupVReg(vreg);
        return info == nullptr ? 0u : info->widthBits / 8u;
    }

    // Block ordinal (blocks are laid out in fn.blocks order; BlockLabel
    // operands carry these ordinals, FFunction::blockCount fixes the range).
    [[nodiscard]] std::uint32_t ordinalOf(ir::BlockId block, source::SourceSpan span) {
        const auto known = ordinals_.find(static_cast<std::uint32_t>(block));
        if (known == ordinals_.end()) {
            (void)fail(span, "branch target block is not a block of the function");
            return 0u;
        }
        return known->second;
    }

    [[nodiscard]] static FOperand physOp(ir::RegisterId reg) {
        FOperand operand;
        operand.kind = FOperand::Kind::PhysReg;
        operand.reg = reg;
        return operand;
    }
    [[nodiscard]] static FOperand immOp(std::int64_t value) {
        FOperand operand;
        operand.kind = FOperand::Kind::IntImm;
        operand.intImm = value;
        return operand;
    }
    [[nodiscard]] static FOperand fpImmOp(double value) {
        FOperand operand;
        operand.kind = FOperand::Kind::FpImm;
        operand.fpImm = value;
        return operand;
    }
    [[nodiscard]] static FOperand labelOp(std::uint32_t ordinal) {
        FOperand operand;
        operand.kind = FOperand::Kind::BlockLabel;
        operand.blockLabel = ordinal;
        return operand;
    }
    [[nodiscard]] static FOperand symbolOp(std::uint32_t index) {
        FOperand operand;
        operand.kind = FOperand::Kind::SymbolRef;
        operand.symbolIndex = index;
        return operand;
    }
    [[nodiscard]] static FOperand memOp(FMemRef ref) {
        FOperand operand;
        operand.kind = FOperand::Kind::MemRef;
        operand.mem = ref;
        return operand;
    }

    // rsp-based frame reference (frame pointer omitted per the recorded
    // v0.4 policy).
    [[nodiscard]] FMemRef frameRef(std::int32_t disp, std::uint32_t accessSize) const {
        FMemRef ref;
        ref.base = rsp_;
        ref.index = ir::RegisterId::Invalid;
        ref.scale = 1;
        ref.disp = disp;
        ref.accessSize = accessSize;
        return ref;
    }

    // Memory operand conversion: base/index vregs resolve to their
    // assigned physical registers (§33.10 with the frame-index layer
    // already resolved per §33.2 state 2).
    [[nodiscard]] bool convertMem(const lir::MemOperand& mem, std::uint32_t fallbackSize,
                                  source::SourceSpan span, FMemRef& out) {
        out.base = physOf(mem.base, span);
        out.index = ir::RegisterId::Invalid;
        if (ir::valid(mem.index)) {
            out.index = physOf(mem.index, span);
        }
        out.scale = mem.scale;
        if (!fitsInt32(mem.byteOffset)) {
            return fail(span, "memory displacement exceeds the 32-bit bound");
        }
        out.disp = static_cast<std::int32_t>(mem.byteOffset);
        out.accessSize = mem.accessSize != 0u ? mem.accessSize : fallbackSize;
        if (out.accessSize == 0u) {
            return fail(span, "memory operand records no usable access size");
        }
        return true;
    }

    // Frame-object access helper: offset lookup + FMemRef construction.
    [[nodiscard]] bool frameRefOf(ir::FrameIndex index, std::int64_t extra,
                                 std::uint32_t accessSize, source::SourceSpan span,
                                 FMemRef& out) {
        const auto known = layout_.offsets.find(rawId(index));
        if (known == layout_.offsets.end()) {
            return fail(span, "frame object f" + std::to_string(rawId(index)) +
                                   " received no frame offset");
        }
        // The byte-offset operand is unbounded at the LIR boundary: reject
        // outside the int32 range BEFORE the addition (the sum of two
        // int32-bounded values cannot overflow int64; IC23-PX §12.1 — the
        // isel offset accumulator's checked-add twin).
        if (!fitsInt32(extra)) {
            return fail(span, "frame byte offset exceeds the 32-bit bound");
        }
        const std::int64_t disp = static_cast<std::int64_t>(known->second) + extra;
        if (!fitsInt32(disp)) {
            return fail(span, "frame object offset exceeds the 32-bit bound");
        }
        if (accessSize == 0u) {
            return fail(span, "frame object access records no access size");
        }
        out = frameRef(static_cast<std::int32_t>(disp), accessSize);
        return true;
    }

    FInstr& pushInstr(std::vector<FInstr>& out, lir::LOp op,
                     std::vector<FOperand> operands, source::SourceSpan span) {
        FInstr instr;
        instr.op = op;
        instr.operands = std::move(operands);
        instr.span = span;
        out.push_back(std::move(instr));
        return out.back();
    }

    // FrameLoad/FrameStore/FrameAddr operand shapes (lir.cpp descriptors):
    //   FrameLoad   [FrameIndex, IntImm byteOffset]   result
    //   FrameStore  [value, FrameIndex, IntImm byteOffset]
    //   FrameAddr   [FrameIndex]                      result
    [[nodiscard]] bool rewriteFrameAccess(const lir::LInstr& instr,
                                          std::vector<FInstr>& out) {
        if (instr.op == lir::LOp::FrameLoad || instr.op == lir::LOp::FrameAddr) {
            if (instr.operands.size() != (instr.op == lir::LOp::FrameLoad ? 2u : 1u)) {
                return fail(instr.span, "frame-access pseudo has a malformed operand count");
            }
            const auto* index = std::get_if<ir::FrameIndex>(&instr.operands[0]);
            if (index == nullptr) {
                return fail(instr.span, "frame-access pseudo carries no frame index");
            }
            std::int64_t extra = 0;
            if (instr.op == lir::LOp::FrameLoad) {
                const auto* offset = std::get_if<std::int64_t>(&instr.operands[1]);
                if (offset == nullptr) {
                    return fail(instr.span, "frameload carries no byte-offset operand");
                }
                extra = *offset;
            }
            const ir::RegisterId result = physOf(instr.result, instr.span);
            if (!ir::valid(result)) {
                return false;
            }
            const std::uint32_t objectSize = frameObjectSize(*index);
            if (instr.op == lir::LOp::FrameLoad) {
                FMemRef ref;
                if (!frameRefOf(*index, extra,
                                widthBytes(instr.result) != 0u
                                    ? widthBytes(instr.result)
                                    : objectSize,
                                instr.span, ref)) {
                    return false;
                }
                // frameload -> load [result, mem]
                pushInstr(out, lir::LOp::Load,
                          {physOp(result), memOp(ref)}, instr.span);
            } else {
                // frameaddr -> mov [result, mem]: the resolved rsp-based
                // memory reference IS the address; the encoder materializes
                // the lea form of a Mov whose source operand is a MemRef
                // (§33.12 documented pseudo elimination).
                FMemRef ref;
                if (!frameRefOf(*index, extra, machine_.pointerSize, instr.span, ref)) {
                    return false;
                }
                pushInstr(out, lir::LOp::Mov,
                          {physOp(result), memOp(ref)}, instr.span);
            }
            return true;
        }
        // FrameStore: [value, FrameIndex, byteOffset] -> store [value, mem]
        if (instr.operands.size() != 3u) {
            return fail(instr.span, "framestore has a malformed operand count");
        }
        const ir::RegisterId value = physOfOperand(instr.operands[0], instr.span);
        if (!ir::valid(value)) {
            return false;
        }
        const auto* index = std::get_if<ir::FrameIndex>(&instr.operands[1]);
        if (index == nullptr) {
            return fail(instr.span, "framestore carries no frame index");
        }
        const auto* offset = std::get_if<std::int64_t>(&instr.operands[2]);
        if (offset == nullptr) {
            return fail(instr.span, "framestore carries no byte-offset operand");
        }
        FMemRef ref;
        const std::uint32_t vregBytes =
            std::holds_alternative<ir::VRegId>(instr.operands[0])
                ? widthBytes(std::get<ir::VRegId>(instr.operands[0]))
                : 0u;
        if (!frameRefOf(*index, *offset, vregBytes != 0u ? vregBytes
                                                         : frameObjectSize(*index),
                        instr.span, ref)) {
            return false;
        }
        pushInstr(out, lir::LOp::Store, {physOp(value), memOp(ref)}, instr.span);
        return true;
    }

    [[nodiscard]] std::uint32_t frameObjectSize(ir::FrameIndex index) const {
        for (const lir::FrameObject& object : fn_.frame) {
            if (object.index == index) {
                return object.size;
            }
        }
        return 0u;
    }

    // Load/Store (machine memory operands).
    [[nodiscard]] bool rewriteMemory(const lir::LInstr& instr,
                                     std::vector<FInstr>& out) {
        if (instr.op == lir::LOp::Load) {
            if (instr.operands.size() != 1u) {
                return fail(instr.span, "load has a malformed operand count");
            }
            const auto* mem = std::get_if<lir::MemOperand>(&instr.operands[0]);
            if (mem == nullptr) {
                return fail(instr.span, "load operand is not a memory operand");
            }
            const ir::RegisterId result = physOf(instr.result, instr.span);
            if (!ir::valid(result)) {
                return false;
            }
            FMemRef ref;
            if (!convertMem(*mem, widthBytes(instr.result), instr.span, ref)) {
                return false;
            }
            pushInstr(out, lir::LOp::Load, {physOp(result), memOp(ref)}, instr.span);
            return true;
        }
        // Store: [value, MemOperand]
        if (instr.operands.size() != 2u) {
            return fail(instr.span, "store has a malformed operand count");
        }
        const ir::RegisterId value = physOfOperand(instr.operands[0], instr.span);
        if (!ir::valid(value)) {
            return false;
        }
        const auto* mem = std::get_if<lir::MemOperand>(&instr.operands[1]);
        if (mem == nullptr) {
            return fail(instr.span, "store operand is not a memory operand");
        }
        FMemRef ref;
        const std::uint32_t valueBytes =
            std::holds_alternative<ir::VRegId>(instr.operands[0])
                ? widthBytes(std::get<ir::VRegId>(instr.operands[0]))
                : 0u;
        if (!convertMem(*mem, valueBytes, instr.span, ref)) {
            return false;
        }
        pushInstr(out, lir::LOp::Store, {physOp(value), memOp(ref)}, instr.span);
        return true;
    }

    // GlobalAddr/FnAddr address materialization ([result, SymbolRef]; the
    // relocation is an encoder/object-writer concern per object_model.hpp).
    [[nodiscard]] bool rewriteSymbolAddr(const lir::LInstr& instr,
                                        std::vector<FInstr>& out) {
        const ir::RegisterId result = physOf(instr.result, instr.span);
        if (!ir::valid(result)) {
            return false;
        }
        std::uint32_t index = SymbolTable::kFail;
        if (instr.op == lir::LOp::FnAddr) {
            if (!ir::valid(instr.callee)) {
                return fail(instr.span, "fnaddr records no callee function");
            }
            index = symbols_.functionIndex(instr.callee);
            if (index == SymbolTable::kFail) {
                return fail(instr.span, "fnaddr callee has no symbol");
            }
        } else {
            if (instr.operands.size() != 1u) {
                return fail(instr.span, "globaladdr has a malformed operand count");
            }
            if (const auto* symbol = std::get_if<ir::SymbolId>(&instr.operands[0])) {
                index = symbols_.symbolIndex(*symbol);
                if (index == SymbolTable::kFail) {
                    return fail(instr.span, "globaladdr symbol has no object symbol");
                }
            } else if (const auto* reloc =
                           std::get_if<lir::RelocOperand>(&instr.operands[0])) {
                if (!ir::valid(reloc->symbol)) {
                    return fail(instr.span, "globaladdr relocation has no symbol");
                }
                if (reloc->addend != 0) {
                    // The recorded v0.4 link model materializes symbol
                    // addresses without addends; a nonzero addend would be
                    // silently dropped here, so the pass fails closed.
                    return fail(instr.span,
                                "globaladdr relocation addend is not supported by the "
                                "v0.4 static link model");
                }
                index = symbols_.symbolIndex(reloc->symbol);
                if (index == SymbolTable::kFail) {
                    return fail(instr.span,
                                "globaladdr relocation symbol has no object symbol");
                }
            } else {
                return fail(instr.span, "globaladdr operand is neither symbol nor relocation");
            }
        }
        pushInstr(out, instr.op, {physOp(result), symbolOp(index)}, instr.span);
        return true;
    }

    // Register/immediate generic ops: [result?, operands...] with every
    // register operand resolved to its physical register.
    [[nodiscard]] bool rewriteGeneric(const lir::LInstr& instr,
                                      std::vector<FInstr>& out) {
        std::vector<FOperand> operands;
        std::uint16_t dstWidth = 0u;
        std::uint16_t srcWidth = 0u;
        if (ir::valid(instr.result)) {
            const ir::RegisterId result = physOf(instr.result, instr.span);
            if (!ir::valid(result)) {
                return false;
            }
            operands.push_back(physOp(result));
            dstWidth = widthOfVReg(instr.result);
        }
        for (const lir::LOperand& operand : instr.operands) {
            if (const auto* vreg = std::get_if<ir::VRegId>(&operand)) {
                if (srcWidth == 0u) {
                    srcWidth = widthOfVReg(*vreg);
                }
                const ir::RegisterId phys = physOf(*vreg, instr.span);
                if (!ir::valid(phys)) {
                    return false;
                }
                operands.push_back(physOp(phys));
            } else if (const auto* phys = std::get_if<ir::RegisterId>(&operand)) {
                operands.push_back(physOp(*phys));
            } else if (const auto* imm = std::get_if<std::int64_t>(&operand)) {
                operands.push_back(immOp(*imm));
            } else if (const auto* fp = std::get_if<double>(&operand)) {
                operands.push_back(fpImmOp(*fp));
            } else {
                return fail(instr.span,
                           "operand kind does not survive machine finalization");
            }
        }
        FInstr& final = pushInstr(out, instr.op, std::move(operands), instr.span);
        final.dstWidthBits = dstWidth;
        final.srcWidthBits = srcWidth;
        final.cmpSigned = instr.cmpSigned;
        final.srcUnsigned = instr.srcUnsigned;  // v0.4 wave 3 IntToFp source
        final.dstF32 = instr.dstF32;  // v0.4 wave 5 IntToFp f32-target single rounding
        return true;
    }

    // Br/BrCond: block operands become BlockLabel ordinals. BrCond keeps
    // BOTH targets ([condition, true, false]) so the encoder can emit the
    // conditional branch to the true target and the complementary branch
    // or fallthrough to the false target.
    [[nodiscard]] bool rewriteBranch(const lir::LInstr& instr,
                                     std::vector<FInstr>& out) {
        if (instr.op == lir::LOp::Br) {
            if (instr.operands.size() != 1u) {
                return fail(instr.span, "br has a malformed operand count");
            }
            const auto* target = std::get_if<ir::BlockId>(&instr.operands[0]);
            if (target == nullptr) {
                return fail(instr.span, "br operand is not a block reference");
            }
            pushInstr(out, lir::LOp::Br, {labelOp(ordinalOf(*target, instr.span))},
                      instr.span);
            return true;
        }
        if (instr.operands.size() != 3u) {
            return fail(instr.span, "brcond has a malformed operand count");
        }
        const ir::RegisterId cond = physOfOperand(instr.operands[0], instr.span);
        if (!ir::valid(cond)) {
            return false;
        }
        const auto* trueBlock = std::get_if<ir::BlockId>(&instr.operands[1]);
        const auto* falseBlock = std::get_if<ir::BlockId>(&instr.operands[2]);
        if (trueBlock == nullptr || falseBlock == nullptr) {
            return fail(instr.span, "brcond operand is not a block reference");
        }
        std::vector<FOperand> operands;
        operands.push_back(physOp(cond));
        operands.push_back(labelOp(ordinalOf(*trueBlock, instr.span)));
        operands.push_back(labelOp(ordinalOf(*falseBlock, instr.span)));
        FInstr branch;
        branch.op = lir::LOp::BrCond;
        branch.operands = std::move(operands);
        branch.cmpKind = instr.cmpKind;
        branch.span = instr.span;
        out.push_back(std::move(branch));
        return true;
    }

    // Call expansion (§33.9/§35.6 caller side):
    //   1. stack-passed argument stores into the shared outgoing region
    //      (the callee reads them at [rsp_at_call + off]; §35.7),
    //   2. register-passed argument placement into the ABI argument
    //      registers (a Mov only when the allocator did not already pin
    //      the value there — post-RA LIR may carry either form),
    //   3. the Call FInstr: calleeSymbol = the callee's symbol index
    //      (direct) or kIndirectCall with operands[0] = the target
    //      register (indirect); register-passed argument registers follow
    //      in ABI order; the result physical register is recorded first
    //      for direct calls (object_model.hpp).
    [[nodiscard]] bool rewriteCall(const lir::LInstr& instr,
                                   std::vector<FInstr>& out) {
        if (instr.abiSignature == lir::LInstr::kNoAbiSignature ||
            instr.abiSignature >= fn_.abiSignatures.size()) {
            return fail(instr.span, "call records no usable ABI signature");
        }
        const abi::ABISignature& signature = fn_.abiSignatures[instr.abiSignature];
        const bool direct = ir::valid(instr.callee);
        const std::size_t argBase = direct ? 0u : 1u;
        // Operands: (target for indirect) + one argument register per ABI
        // piece + the trailing clobber mask (§33.9).
        if (instr.operands.size() != signature.params.size() + argBase + 1u) {
            return fail(instr.span, "call operand count does not match its ABI signature");
        }
        if (!std::holds_alternative<lir::RegMaskOperand>(
                instr.operands[instr.operands.size() - 1u])) {
            return fail(instr.span, "call carries no clobber-mask operand");
        }
        // The indirect form's operands[0] is the target register.
        ir::RegisterId target = ir::RegisterId::Invalid;
        if (!direct) {
            target = physOfOperand(instr.operands[0], instr.span);
            if (!ir::valid(target)) {
                return false;
            }
        }

        const std::vector<ir::RegisterId> gpArgs = machine_.gpArgRegisterIds();
        const std::vector<ir::RegisterId> fpArgs = machine_.fpArgRegisterIds();
        std::vector<FOperand> callOperands;
        ir::RegisterId result = ir::RegisterId::Invalid;
        if (ir::valid(instr.result)) {
            result = physOf(instr.result, instr.span);
            if (!ir::valid(result)) {
                return false;
            }
        }
        if (direct && ir::valid(result)) {
            callOperands.push_back(physOp(result));
        }

        // Argument placement (§35.16): the register-classified argument
        // moves form ONE parallel copy from the value registers to the ABI
        // argument registers — emitted per-argument in ABI order, a move
        // whose destination is a later move's source destroys that value
        // (wave 3: the same permutation-cycle defect as the entry moves).
        // Stack-argument stores write the outgoing region and are order-
        // independent; they emit inline.
        std::vector<PhysMove> argMoves;
        for (std::size_t i = 0; i < signature.params.size(); ++i) {
            const abi::ABIPiece& piece = signature.params[i];
            const ir::RegisterId value =
                physOfOperand(instr.operands[argBase + i], instr.span);
            if (!ir::valid(value)) {
                return false;
            }
            switch (piece.kind) {
                case abi::PieceLocationKind::GPReg: {
                    if (piece.index >= gpArgs.size()) {
                        return fail(instr.span,
                                    "GP argument register index is out of range");
                    }
                    const ir::RegisterId abiReg = gpArgs[piece.index];
                    if (value != abiReg) {
                        argMoves.push_back(
                            PhysMove{value, abiReg, instr.span});
                    }
                    callOperands.push_back(physOp(abiReg));
                    break;
                }
                case abi::PieceLocationKind::FPReg: {
                    if (piece.index >= fpArgs.size()) {
                        return fail(instr.span,
                                    "FP argument register index is out of range");
                    }
                    const ir::RegisterId abiReg = fpArgs[piece.index];
                    if (value != abiReg) {
                        argMoves.push_back(
                            PhysMove{value, abiReg, instr.span});
                    }
                    callOperands.push_back(physOp(abiReg));
                    break;
                }
                case abi::PieceLocationKind::Stack: {
                    // Outgoing-region store at the ABI stack byte offset;
                    // access width from the piece's source type (§35.7).
                    const target::TypeLayout layoutOfPiece =
                        machine_.layoutOfType(piece.sourceType, types_);
                    if (layoutOfPiece.sizeBytes == 0u ||
                        !fitsInt32(static_cast<std::int64_t>(piece.index))) {
                        return fail(instr.span,
                                    "stack argument piece has no usable layout");
                    }
                    pushInstr(out, lir::LOp::Store,
                              {physOp(value),
                               memOp(frameRef(static_cast<std::int32_t>(piece.index),
                                              layoutOfPiece.sizeBytes))},
                              instr.span);
                    break;
                }
                case abi::PieceLocationKind::RetReg:
                    return fail(instr.span,
                                "argument is classified into the result register");
            }
        }
        // Indirect-call target preservation (wave 3, same parallel-copy
        // class): the target register is READ at the transfer, but the
        // placement may write it — the target's live range ends at the
        // call, so the caller-clobber edges (which protect live-through
        // values only) do not protect it. When a placement move writes the
        // target's register, stage the target through an 8-byte window
        // before the placement and reload it afterwards into the integer
        // result register (caller-clobbered: at that point it holds no
        // live value — live-through values avoid caller-clobbered registers
        // and the dying values are the placed arguments); the call then
        // reads that register.
        bool stageTarget = false;
        if (!direct && ir::valid(target)) {
            stageTarget = std::any_of(argMoves.begin(), argMoves.end(),
                                       [&target](const PhysMove& move) {
                                           return move.dst == target;
                                       });
            if (stageTarget) {
                const ir::RegisterId reload = machine_.intResultRegisterId();
                if (reload == target) {
                    return fail(instr.span,
                                "indirect-call target staging register is the "
                                "target itself");
                }
                pushInstr(out, lir::LOp::Sub,
                          {physOp(rsp_), immOp(kCalleeSaveSlotSize)}, instr.span);
                pushInstr(out, lir::LOp::Store,
                          {physOp(target), memOp(frameRef(0, kCalleeSaveSlotSize))},
                          instr.span);
                target = reload;  // the reload below restores into this register
            }
        }
        emitParallelCopy(argMoves, out);
        if (stageTarget) {
            pushInstr(out, lir::LOp::Load,
                      {physOp(target), memOp(frameRef(0, kCalleeSaveSlotSize))},
                      instr.span);
            pushInstr(out, lir::LOp::Add,
                      {physOp(rsp_), immOp(kCalleeSaveSlotSize)}, instr.span);
        }

        FInstr call;
        call.op = lir::LOp::Call;
        call.span = instr.span;
        if (direct) {
            const std::uint32_t calleeSymbol = symbols_.functionIndex(instr.callee);
            if (calleeSymbol == SymbolTable::kFail) {
                return fail(instr.span, "call callee has no symbol");
            }
            call.calleeSymbol = calleeSymbol;
        } else {
            call.calleeSymbol = FInstr::kIndirectCall;
            callOperands.insert(callOperands.begin(), physOp(target));
            // The indirect form pins operands[0] to the target register
            // (object_model.hpp), so a result register, which the ABI
            // already fixes at the designated result register, is recorded
            // last instead of first for this one form.
            if (ir::valid(result)) {
                callOperands.push_back(physOp(result));
            }
        }
        // Outgoing bytes rounded to the call boundary (recorded v0.4
        // decision; the area is part of the fixed frame, not pushed).
        const std::uint64_t roundedOutgoing =
            alignForward(signature.outgoingArgAreaBytes, machine_.stackAlignment);
        if (roundedOutgoing > 0xFFFFFFFFull) {
            return fail(instr.span,
                        "call outgoing area exceeds the 32-bit frame bound");
        }
        call.stackArgBytes = static_cast<std::uint32_t>(roundedOutgoing);
        call.operands = std::move(callOperands);
        out.push_back(std::move(call));
        // Caller-side result recovery (§35.16 at function return: the
        // callee places scalar results in the designated result register):
        // the allocator's home for the result value is copied out of the
        // ABI result register when they differ. GP results come from the
        // int result register, FP results from the FP result register.
        if (ir::valid(result) && signature.hasResult &&
            signature.result.kind == abi::PieceLocationKind::RetReg) {
            const ir::TypeId effective = types_.isDistinct(signature.result.sourceType)
                ? types_.unwrapDistinct(signature.result.sourceType)
                : signature.result.sourceType;
            const ir::RegisterId abiResult =
                (ir::valid(effective) && types_.isFloat(effective))
                    ? machine_.fpResultRegisterId()
                    : machine_.intResultRegisterId();
            if (result != abiResult) {
                pushInstr(out, lir::LOp::Mov, {physOp(result), physOp(abiResult)},
                          instr.span);
            }
        }
        return true;
    }

    // Ret: emit the epilogue (callee-save reloads in reverse, frame
    // teardown), then the Ret itself with no operands (the return value
    // is already in its ABI result register; object_model.hpp).
    [[nodiscard]] bool rewriteRet(const lir::LInstr& instr,
                                  std::vector<FInstr>& out) {
        for (auto slot = layout_.saveSlots.rbegin(); slot != layout_.saveSlots.rend();
             ++slot) {
            pushInstr(out, lir::LOp::Load,
                      {physOp(slot->first),
                       memOp(frameRef(slot->second, kCalleeSaveSlotSize))},
                      instr.span);
        }
        if (layout_.frameSize != 0u) {
            pushInstr(out, lir::LOp::Add,
                      {physOp(rsp_), immOp(layout_.frameSize)}, instr.span);
        }
        pushInstr(out, lir::LOp::Ret, {}, instr.span);
        return true;
    }

    // Entry parallel copy (see run()): the collected entry moves become
    // one PhysMove list lowered by the shared emitParallelCopy.
    [[nodiscard]] bool emitEntryParallelCopy(std::size_t count,
                                             std::vector<FInstr>& out) {
        const ir::lir::LBlock& first = fn_.blocks.front();
        std::vector<PhysMove> pending;
        for (std::size_t i = 0; i < count; ++i) {
            const lir::LInstr& instr = first.instrs[i];
            const ir::RegisterId src =
                *std::get_if<ir::RegisterId>(&instr.operands[0]);
            const ir::RegisterId dst = physOf(instr.result, instr.span);
            if (!ir::valid(dst)) {
                return false;
            }
            if (src != dst) {  // the identity move needs no code
                pending.push_back(PhysMove{src, dst, instr.span});
            }
        }
        emitParallelCopy(pending, out);
        return true;
    }
    [[nodiscard]] std::size_t countEntryMoves() const {
        if (fn_.blocks.empty()) {
            return 0u;
        }
        const ir::lir::LBlock& first = fn_.blocks.front();
        std::size_t count = 0;
        while (count < first.instrs.size()) {
            const lir::LInstr& instr = first.instrs[count];
            const bool shape = instr.op == lir::LOp::Mov &&
                               instr.operands.size() == 1u &&
                               std::get_if<ir::RegisterId>(&instr.operands[0]) !=
                                   nullptr &&
                               ir::valid(instr.result);
            if (!shape) {
                break;
            }
            ++count;
        }
        return count;
    }

    // Parallel-copy lowering shared by the entry parameter moves and the
    // call-site argument placement (see run()/rewriteCall()): the moves
    // (src -> dst) represent ONE parallel copy — emitted sequentially in
    // the collection order, a move whose destination is a later move's
    // source destroys that value (wave 3: a seven-argument call lost its
    // fifth argument to exactly this permutation cycle). Lower them in a
    // topologically safe order while a move's destination is no remaining
    // move's source, and the remaining permutation cycle through a
    // save-all/restore-all stack window (8 bytes per value, the
    // scratch-window discipline — no call or frame access inside).
    struct PhysMove {
        ir::RegisterId src;
        ir::RegisterId dst;
        source::SourceSpan span;
    };

    void emitParallelCopy(std::vector<PhysMove>& pending,
                          std::vector<FInstr>& out) {
        bool progress = true;
        while (!pending.empty() && progress) {
            progress = false;
            for (std::size_t i = 0; i < pending.size();) {
                const bool dstBlocksSource =
                    std::any_of(pending.begin(), pending.end(),
                                [&pending, i](const PhysMove& other) {
                                    return other.src == pending[i].dst;
                                });
                if (!dstBlocksSource) {
                    pushInstr(out, lir::LOp::Mov,
                              {physOp(pending[i].dst), physOp(pending[i].src)},
                              pending[i].span);
                    pending.erase(pending.begin() +
                                  static_cast<std::ptrdiff_t>(i));
                    progress = true;
                } else {
                    ++i;
                }
            }
        }
        if (pending.empty()) {
            return;
        }
        // A permutation cycle remains: save every remaining source to a
        // stack window, then restore each into its destination.
        const std::uint32_t bytes =
            static_cast<std::uint32_t>(pending.size()) * kCalleeSaveSlotSize;
        {
            std::vector<FOperand> operands;
            operands.push_back(physOp(rsp_));
            operands.push_back(immOp(bytes));
            pushInstr(out, lir::LOp::Sub, std::move(operands), fn_.span);
        }
        for (std::size_t i = 0; i < pending.size(); ++i) {
            const FMemRef slot = frameRef(
                static_cast<std::int32_t>(i * kCalleeSaveSlotSize),
                kCalleeSaveSlotSize);
            std::vector<FOperand> store;
            store.push_back(physOp(pending[i].src));
            store.push_back(memOp(slot));
            pushInstr(out, lir::LOp::Store, std::move(store), fn_.span);
        }
        for (std::size_t i = 0; i < pending.size(); ++i) {
            const FMemRef slot = frameRef(
                static_cast<std::int32_t>(i * kCalleeSaveSlotSize),
                kCalleeSaveSlotSize);
            std::vector<FOperand> load;
            load.push_back(physOp(pending[i].dst));
            load.push_back(memOp(slot));
            pushInstr(out, lir::LOp::Load, std::move(load), fn_.span);
        }
        {
            std::vector<FOperand> operands;
            operands.push_back(physOp(rsp_));
            operands.push_back(immOp(bytes));
            pushInstr(out, lir::LOp::Add, std::move(operands), fn_.span);
        }
    }

    [[nodiscard]] bool rewriteInstr(const lir::LInstr& instr,
                                    std::vector<FInstr>& out) {
        switch (instr.op) {
            case lir::LOp::FrameLoad:
            case lir::LOp::FrameStore:
            case lir::LOp::FrameAddr:
                return rewriteFrameAccess(instr, out);
            case lir::LOp::Load:
            case lir::LOp::Store:
                return rewriteMemory(instr, out);
            case lir::LOp::GlobalAddr:
            case lir::LOp::FnAddr:
                return rewriteSymbolAddr(instr, out);
            case lir::LOp::Br:
            case lir::LOp::BrCond:
                return rewriteBranch(instr, out);
            case lir::LOp::Call:
                return rewriteCall(instr, out);
            case lir::LOp::Ret:
                return rewriteRet(instr, out);
            case lir::LOp::CallFrameSetup:
                // §33.12 call-frame marker: eliminated at frame lowering;
                // its argument stores are materialized at the following
                // Call from the call's own ABISignature.
                return true;
            case lir::LOp::Unreachable:
                pushInstr(out, lir::LOp::Unreachable, {}, instr.span);
                return true;
            case lir::LOp::Cmp: {
                // [result, lhs, rhs] with the carried relation (§33.12
                // test/setcc materialization happens at final encoding).
                // The comparator operands are register slots per the
                // descriptor; an immediate form is tolerated the same way
                // the encoder's immediate-width alternatives would.
                if (instr.operands.size() != 2u) {
                    return fail(instr.span, "cmp has a malformed operand count");
                }
                const ir::RegisterId result = physOf(instr.result, instr.span);
                if (!ir::valid(result)) {
                    return false;
                }
                std::vector<FOperand> operands;
                operands.push_back(physOp(result));
                for (const lir::LOperand& operand : instr.operands) {
                    if (const auto* vreg = std::get_if<ir::VRegId>(&operand)) {
                        const ir::RegisterId phys = physOf(*vreg, instr.span);
                        if (!ir::valid(phys)) {
                            return false;
                        }
                        operands.push_back(physOp(phys));
                    } else if (const auto* phys = std::get_if<ir::RegisterId>(&operand)) {
                        operands.push_back(physOp(*phys));
                    } else if (const auto* imm = std::get_if<std::int64_t>(&operand)) {
                        operands.push_back(immOp(*imm));
                    } else if (const auto* fp = std::get_if<double>(&operand)) {
                        operands.push_back(fpImmOp(*fp));
                    } else {
                        return fail(instr.span, "cmp operand is not a register");
                    }
                }
                FInstr cmp;
                cmp.op = lir::LOp::Cmp;
                cmp.operands = std::move(operands);
                cmp.cmpKind = instr.cmpKind;
                cmp.cmpSigned = instr.cmpSigned;  // v0.4 operand signedness
                // v0.4 semantic widths: the compared source value's storage
                // width decides the compare size (the register root alone
                // carries no width information).
                if (instr.operands.size() >= 1u) {
                    if (const auto* lhs = std::get_if<ir::VRegId>(&instr.operands[0])) {
                        cmp.srcWidthBits = widthOfVReg(*lhs);
                    }
                }
                if (ir::valid(instr.result)) {
                    cmp.dstWidthBits = widthOfVReg(instr.result);
                }
                cmp.span = instr.span;
                out.push_back(std::move(cmp));
                return true;
            }
            case lir::LOp::MovImm: {
                if (instr.operands.size() != 1u) {
                    return fail(instr.span, "movimm has a malformed operand count");
                }
                const ir::RegisterId result = physOf(instr.result, instr.span);
                if (!ir::valid(result)) {
                    return false;
                }
                if (const auto* imm = std::get_if<std::int64_t>(&instr.operands[0])) {
                    pushInstr(out, lir::LOp::MovImm, {physOp(result), immOp(*imm)},
                              instr.span);
                    return true;
                }
                if (const auto* fp = std::get_if<double>(&instr.operands[0])) {
                    pushInstr(out, lir::LOp::MovImm, {physOp(result), fpImmOp(*fp)},
                              instr.span);
                    return true;
                }
                return fail(instr.span, "movimm operand is not an immediate");
            }
            default:
                // Mov and the arithmetic/logic/shift/cast vocabulary
                // ([result, source operands...]) plus DivU/DivS
                // (implicit rax/rdx are encoder-side §33.8 facts).
                return rewriteGeneric(instr, out);
        }
    }

    const lir::LFunction& fn_;
    const FrameLayout& layout_;
    const target::TargetMachine& machine_;
    const ir::TypeTable& types_;
    const SymbolTable& symbols_;
    diag::DiagnosticEngine& diags_;
    ir::RegisterId rsp_;
    std::unordered_map<std::uint32_t, std::uint32_t> ordinals_;
    // Raw-id index over fn_.vregs (see the constructor; Directive 001).
    std::unordered_map<std::uint32_t, const lir::VRegInfo*> vregIndex_;
    bool failed_ = false;
};

[[nodiscard]] bool FunctionRewriter::run(FFunction& out) {
    for (std::size_t i = 0; i < fn_.blocks.size(); ++i) {
        ordinals_.emplace(static_cast<std::uint32_t>(fn_.blocks[i].id),
                          static_cast<std::uint32_t>(i));
    }
    out.name = fn_.name;
    out.span = fn_.span;
    out.blockCount = static_cast<std::uint32_t>(fn_.blocks.size());
    const std::uint32_t functionSymbol = symbols_.functionIndex(fn_.function);
    if (functionSymbol == SymbolTable::kFail) {
        return fail(fn_.span, "function has no symbol");
    }
    out.symbolIndex = functionSymbol;
    // The data contract names the SYMBOL (object_model.hpp: overloads
    // disambiguate as name.<FunctionId>), not the source-level name — a
    // future consumer reading FFunction::name must not read an unmangled
    // overload name.
    out.name = symbols_.nameOf(functionSymbol);

    // Prologue (§37.6; recorded v0.4 frame policy): stack adjustment first,
    // then memory-based callee-save stores into the allocated slots.
    if (layout_.frameSize != 0u) {
        std::vector<FOperand> operands;
        operands.push_back(physOp(rsp_));
        operands.push_back(immOp(layout_.frameSize));
        pushInstr(out.instrs, lir::LOp::Sub, std::move(operands), fn_.span);
    }
    for (const auto& slot : layout_.saveSlots) {
        std::vector<FOperand> operands;
        operands.push_back(physOp(slot.first));
        operands.push_back(memOp(frameRef(slot.second, kCalleeSaveSlotSize)));
        pushInstr(out.instrs, lir::LOp::Store, std::move(operands), fn_.span);
    }

    // Entry parameter moves (§35.16 entry lowering): block 0 opens with
    // one Mov per register-classified parameter — [vreg <- ABI argument
    // register] in parameter order. After allocation these are a PARALLEL
    // copy from the argument registers to the allocated homes; emitting
    // them sequentially in parameter order destroys a value whenever one
    // home equals a LATER move's source register (wave 3: a seven-argument
    // call lost its fifth argument exactly this way). Lower the group as
    // a parallel copy: a topologically safe order while a move's
    // destination is no remaining move's source, and the remaining cycle
    // (if any) through an 8-byte-per-value stack window.
    const std::size_t entryMoves = countEntryMoves();
    if (entryMoves != 0u) {
        if (!emitEntryParallelCopy(entryMoves, out.instrs)) {
            return false;
        }
    }

    // Body: blocks in order; Ret terminators inline their epilogue. Block
    // 0's entry-move prefix was rewritten above as a parallel copy.
    for (std::size_t b = 0; b < fn_.blocks.size(); ++b) {
        const lir::LBlock& block = fn_.blocks[b];
        const std::size_t skip = b == 0u ? entryMoves : 0u;
        for (std::size_t i = skip; i < block.instrs.size(); ++i) {
            if (!rewriteInstr(block.instrs[i], out.instrs)) {
                return false;
            }
        }
    }
    return !failed_;
}

// ---------------------------------------------------------------------------
// Module-level orchestration -------------------------------------------------
// ---------------------------------------------------------------------------

// Global variable name lookup by symbol id: the semantic layer keys
// VarInfo by AST node, so the id -> name view is rebuilt once (lookups
// only; iteration order never feeds output ordering).
[[nodiscard]] std::unordered_map<std::uint32_t, std::string> globalNamesById(
    const semantic::AnalysisResult& analysis) {
    std::unordered_map<std::uint32_t, std::string> names;
    for (const auto& entry : analysis.declaredVars) {
        const semantic::VarInfo& var = entry.second;
        if (var.kind == semantic::SymbolKind::Global && ir::valid(var.id) &&
            names.count(rawId(var.id)) == 0u) {
            names.emplace(rawId(var.id), var.name);
        }
    }
    return names;
}

// Collects every callee identity (direct Call callees and FnAddr callees)
// in deterministic walk order so externals enter the symbol table before
// the externFns sweep and before module data.
[[nodiscard]] bool collectCallees(const lir::LModule& postRA,
                                  const semantic::AnalysisResult& analysis,
                                  SymbolTable& symbols,
                                  diag::DiagnosticEngine& diags) {
    for (const lir::LFunction& fn : postRA.functions) {
        for (const lir::LBlock& block : fn.blocks) {
            for (const lir::LInstr& instr : block.instrs) {
                ir::FunctionId callee = ir::FunctionId::Invalid;
                if (instr.op == lir::LOp::Call || instr.op == lir::LOp::FnAddr) {
                    callee = instr.callee;
                }
                if (!ir::valid(callee)) {
                    continue;
                }
                const bool hasBody = std::any_of(
                    postRA.functions.begin(), postRA.functions.end(),
                    [callee](const lir::LFunction& candidate) {
                        return candidate.function == callee;
                    });
                if (hasBody) {
                    continue;  // defined function symbol already interned
                }
                const semantic::FuncInfo* info = analysis.findFunction(callee);
                if (info == nullptr) {
                    diags.report(diag::Severity::Ice,
                                 diag::DiagCode::IrVerificationFailed, instr.span,
                                 "machine finalization: external callee has no semantic "
                                 "function record");
                    return false;
                }
                if (symbols.internExternal(callee, info->name) ==
                    SymbolTable::kFail) {
                    diags.report(diag::Severity::Error,
                                 diag::DiagCode::IrLoweringError, instr.span,
                                 "machine finalization: symbol name '" + info->name +
                                     "' is claimed by two different entities");
                    return false;
                }
            }
        }
    }
    // Extern declarations in module order (FnAddr of an extern resolves
    // through the same FunctionId entity key).
    for (const ir::FunctionId externFn : postRA.externFns) {
        const bool hasBody = std::any_of(
            postRA.functions.begin(), postRA.functions.end(),
            [externFn](const lir::LFunction& candidate) {
                return candidate.function == externFn;
            });
        if (hasBody || symbols.functionIndex(externFn) != SymbolTable::kFail) {
            continue;
        }
        const semantic::FuncInfo* info = analysis.findFunction(externFn);
        if (info == nullptr) {
            diags.report(diag::Severity::Ice,
                         diag::DiagCode::IrVerificationFailed, source::SourceSpan{},
                         "machine finalization: extern function has no semantic record");
            return false;
        }
        if (symbols.internExternal(externFn, info->name) == SymbolTable::kFail) {
            diags.report(diag::Severity::Error, diag::DiagCode::IrLoweringError,
                         source::SourceSpan{},
                         "machine finalization: symbol name '" + info->name +
                             "' is claimed by two different entities");
            return false;
        }
    }
    return true;
}

// Post-construction invariant gate (§33.12/§44.3 style): no frame pseudo
// survives, every SymbolRef/BlockLabel/callee symbol index resolves, every
// PhysReg operand is a real register. Construction guarantees these; the
// gate is the documented check that the output contract holds.
[[nodiscard]] bool checkInvariants(const FinalModule& module,
                                   diag::DiagnosticEngine& diags) {
    for (const FFunction& fn : module.functions) {
        if (fn.symbolIndex >= module.symbols.size()) {
            return reportIce(diags, fn.span, "function symbol index is out of range");
        }
        for (const FInstr& instr : fn.instrs) {
            if (instr.op == lir::LOp::FrameLoad || instr.op == lir::LOp::FrameStore ||
                instr.op == lir::LOp::FrameAddr ||
                instr.op == lir::LOp::CallFrameSetup) {
                return reportIce(diags, instr.span,
                                 "frame pseudo survived machine finalization");
            }
            if (instr.op == lir::LOp::Call && instr.calleeSymbol != FInstr::kIndirectCall &&
                instr.calleeSymbol >= module.symbols.size()) {
                return reportIce(diags, instr.span, "call callee symbol is unresolved");
            }
            for (const FOperand& operand : instr.operands) {
                if (operand.kind == FOperand::Kind::PhysReg &&
                    !ir::valid(operand.reg)) {
                    return reportIce(diags, instr.span,
                                     "instruction operand carries no physical register");
                }
                if (operand.kind == FOperand::Kind::SymbolRef &&
                    operand.symbolIndex >= module.symbols.size()) {
                    return reportIce(diags, instr.span,
                                     "symbol reference is out of range");
                }
                if (operand.kind == FOperand::Kind::BlockLabel &&
                    operand.blockLabel >= fn.blockCount) {
                    return reportIce(diags, instr.span,
                                     "block label is out of range");
                }
            }
        }
    }
    for (const auto& entry : module.stringData) {
        if (entry.first >= module.symbols.size()) {
            return reportIce(diags, source::SourceSpan{},
                             "string constant symbol index is out of range");
        }
    }
    for (const FinalModule::GlobalObject& global : module.globals) {
        if (global.symbolIndex >= module.symbols.size()) {
            return reportIce(diags, source::SourceSpan{},
                             "global object symbol index is out of range");
        }
    }
    return true;
}

}  // namespace

std::unique_ptr<FinalModule> finalizeModule(const ir::lir::LModule& postRA,
                                            const semantic::AnalysisResult& analysis,
                                            ir::TypeTable& types,
                                            const target::TargetMachine& machine,
                                            diag::DiagnosticEngine& diags) {
    auto module = std::make_unique<FinalModule>();
    module->entrySymbol = "main";  // §38.8 language entry-point rule

    SymbolTable symbols(*module);
    // (a) function symbols in module order.
    for (const lir::LFunction& fn : postRA.functions) {
        if (symbols.internFunction(fn.function, fn.name) == SymbolTable::kFail) {
            diags.report(diag::Severity::Error, diag::DiagCode::IrLoweringError,
                         fn.span,
                         "machine finalization: symbol name '" + fn.name +
                             "' is claimed by two different entities");
            return nullptr;
        }
    }
    // (b) externals: call/FnAddr callees without a body, then externFns.
    if (!collectCallees(postRA, analysis, symbols, diags)) {
        return nullptr;
    }
    // (c) zero-initialized globals (recorded v0.4 decision; size/alignment
    // from the target data layout §34.3). A global whose SymbolId carries
    // stringData bytes is the SEMANTIC-synthesized string constant global
    // (semantic.cpp "__str.N") — it is interned as a Rodata object by the
    // string pass below and skipped here so the literal's bytes, not a
    // zero page, back the address (§28.6/§36.5).
    std::set<std::uint32_t> stringSymbols;
    for (const auto& entry : postRA.stringData) {
        stringSymbols.insert(rawId(entry.first));
    }
    const auto globalNames = globalNamesById(analysis);
    for (const auto& global : postRA.globals) {
        if (stringSymbols.count(rawId(global.first)) != 0u) {
            continue;  // interned by the string pass with its rodata bytes
        }
        const target::TypeLayout layout =
            machine.layoutOfType(global.second, types);
        if (layout.sizeBytes == 0u) {
            diags.report(diag::Severity::Error, diag::DiagCode::IrLoweringError,
                         source::SourceSpan{},
                         "machine finalization: global object has a zero data layout");
            return nullptr;
        }
        const auto name = globalNames.find(rawId(global.first));
        const std::string declaredName =
            name != globalNames.end() ? name->second : "";
        if (symbols.internGlobal(global.first, layout, declaredName) ==
            SymbolTable::kFail) {
            diags.report(
                diag::Severity::Error, diag::DiagCode::IrLoweringError,
                source::SourceSpan{},
                "machine finalization: symbol name '" +
                    (declaredName.empty()
                         ? "__inf_g" + std::to_string(rawId(global.first))
                         : declaredName) +
                    "' is claimed by two different entities");
            return nullptr;
        }
    }
    // (d) string constants (Rodata; size = bytes + trailing NUL).
    for (const auto& entry : postRA.stringData) {
        if (symbols.internString(entry.first, entry.second.size()) ==
            SymbolTable::kFail) {
            diags.report(diag::Severity::Error, diag::DiagCode::IrLoweringError,
                         source::SourceSpan{},
                         "machine finalization: duplicate string constant identity");
            return nullptr;
        }
    }

    // Per-function frame lowering and instruction rewrite.
    bool ok = true;
    for (const lir::LFunction& fn : postRA.functions) {
        FrameLayout layout;
        if (!layoutFunction(fn, machine, layout, diags)) {
            ok = false;
            continue;  // keep collecting findings; fail closed afterwards
        }
        FFunction finalized;
        FunctionRewriter rewriter(fn, layout, machine, types, symbols, diags);
        if (!rewriter.run(finalized)) {
            ok = false;
            continue;
        }
        module->functions.push_back(std::move(finalized));
    }
    if (!ok) {
        return nullptr;
    }

    // Module data records carry symbol indices into the shared table.
    std::set<std::uint32_t> stringSymbolIds;
    for (const auto& entry : postRA.stringData) {
        stringSymbolIds.insert(rawId(entry.first));
    }
    for (const auto& entry : postRA.stringData) {
        const std::uint32_t index = symbols.symbolIndex(entry.first);
        if (index == SymbolTable::kFail) {
            (void)reportIce(diags, source::SourceSpan{},
                            "string constant lost its symbol entry");
            return nullptr;
        }
        module->stringData.emplace_back(index, entry.second);
    }
    for (const auto& global : postRA.globals) {
        // String-const globals are interned into Rodata with their bytes;
        // listing them here too would double-count them into BSS and
        // shift the encoder's rodata symbol offsets (the wave-2 review
        // finding: .bss inflated and string addresses clobbered whenever
        // fp constants precede strings in .rodata).
        if (stringSymbolIds.count(rawId(global.first)) != 0u) {
            continue;
        }
        const std::uint32_t index = symbols.symbolIndex(global.first);
        if (index == SymbolTable::kFail) {
            (void)reportIce(diags, source::SourceSpan{},
                            "global object lost its symbol entry");
            return nullptr;
        }
        const target::TypeLayout layout = machine.layoutOfType(global.second, types);
        FinalModule::GlobalObject object;
        object.symbolIndex = index;
        object.size = layout.sizeBytes;
        object.alignment = layout.abiAlignBytes;
        module->globals.push_back(object);
    }

    if (!checkInvariants(*module, diags)) {
        return nullptr;
    }
    return module;
}

}  // namespace infinity::codegen
