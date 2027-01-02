// Bidirectional instruction selection — implementation.
// Contract basis: INFINITY Design Document v0.5 §33.16 (instruction-selection
// interface), §27.4 (pipeline position), §27.6 (MIR -> LIR transition),
// §33.2/§33.14 (pre-RA verifier state; sequential instruction ids), §33.5/
// §33.10 (machine operand model), §33.8/§34.5 (instruction descriptors are
// declarative target data), §27.3.6 (provenance survives lowering), §28.6
// (deterministic dump), and docs/decisions.md "v0.4 milestone"
// (owner-selected algorithm: bidirectional selection whose pattern table
// carries real alternatives — fused address forms, immediate-width forms —
// so the two directions select among them).
//
// The composition and the vocabulary boundary are documented in
// isel.hpp: lir::lowerToLIR is reused as the legalization core (never
// reimplemented, never modified), and the selection runs as the owner's
// two-pass scheme over the legalized pre-RA LModule. Byte costs below are
// x86_64-sysv-elf encoding bytes of the form the integrated encoder emits
// (compiler/codegen/encoding/x86_64_encoder.cpp); the cost model is
// selection data (the owner's table), not an assembler — it states the
// 64-bit GPR class, and every alternative of one node shares that node's
// operand class, so alternative orderings are preserved. Instructions
// outside the table's pattern families contribute no selectable bytes
// (direct rules; their own emission is fixed).
#include "compiler/passes/instruction_selection/isel.hpp"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "compiler/ir/common/ids.hpp"
#include "compiler/target/target_model.hpp"

namespace infinity::codegen {
namespace {

using ir::lir::LBlock;
using ir::lir::LFunction;
using ir::lir::LInstr;
using ir::lir::LOp;
using ir::lir::LOperand;
using ir::lir::MemOperand;
using ir::lir::RegClass;
using ir::lir::VRegInfo;
using ir::valid;

constexpr std::uint32_t raw(ir::VRegId id) noexcept {
    return static_cast<std::uint32_t>(id);
}

// No-position sentinel for tree-child lookups (a size_t index space).
constexpr std::size_t kNoPosition = static_cast<std::size_t>(-1);

// Resource bound for one address-chain resolution (IC23-PX §32.5 fail
// closed): the SSA def-use chain is finite; the bound documents the worst
// walk and stops folding rather than looping.
constexpr std::size_t kMaxAddressChain = 32;

constexpr bool fitsInt32(std::int64_t value) noexcept {
    return value >= static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::min()) &&
           value <= static_cast<std::int64_t>(std::numeric_limits<std::int32_t>::max());
}

// imm8/disp8 class note (§33.10 / the 83 /0 ib forms): the table carries
// the class as a distinct, cheaper alternative.
constexpr bool fitsImm8(std::int64_t value) noexcept { return value >= -128 && value <= 127; }

// ---------------------------------------------------------------------------
// The owner's pattern table (static selection data; docs/decisions.md
// "v0.4 milestone"). Byte bases are the x86_64-sysv-elf encodings of the
// forms the encoder emits, 64-bit GPR class without extended-register REX.
// ---------------------------------------------------------------------------

enum class PatternId : std::uint8_t {
    BinaryImmediate,     // (a) add/sub/and/or/xor with an immediate operand
    MultiplyImmediate,   // (b) multiply by a small constant
    AddressDisplacement, // (c) fold a single-use address constant
    AddressIndex,        // (d) fold a single-use dynamic address add
    CompareZero,          // (e) Cmp consumers of MovImm 0/1
    MoveCoalesce,        // (f) same-family Mov
    ExtendingLoad,        // (g) extension of a single-use narrow load
};

enum class FormId : std::uint8_t {
    // (a)
    AluImm8,
    AluImm32,
    AluKeepMaterialized,
    // (b)
    ImulImm32,
    ShlDecomposition,
    ImulKeepMaterialized,
    // (c)
    MemDisp8,
    MemDisp32,
    AdrAddKeepExplicit,
    // (d)
    MemBaseIndex,
    AddKeepExplicit,
    // (e)
    TestFlags,
    CmpMaterialized,
    // (f)
    MovCoalesced,
    // (g)
    ExtLoadFolded,
    LoadSextSeparate,
    // Atomic byte data (composed by the memory-form model).
    MovImm32,
    MovImm64,
    LeaDisp8,
    LeaDisp32,
    AluRegReg,
    ImulRegReg,
    ShlCountPath,
    SextReg,
    MemBase,
    SibByte,
    Disp8Byte,
    Disp32Bytes,
};

struct TableEntry {
    PatternId pattern;
    FormId form;
    std::uint32_t bytes;
    const char* alternative;
    const char* basis;
};

constexpr TableEntry kPatternTable[] = {
    // (a) BinaryImmediate — the immediate-width forms. On the reference
    // profile the Add/Sub/And/Or/Xor descriptors carry two Reg slots, so
    // the fold alternatives are dormant (direct rule); the applicability
    // predicate queries the descriptors at runtime (see isel.hpp).
    {PatternId::BinaryImmediate, FormId::AluImm8, 4u, "fold imm8 into the operation",
     "add/sub/and/or/xor r64, imm8: REX.W + 83 /0 ib"},
    {PatternId::BinaryImmediate, FormId::AluImm32, 7u, "fold imm32 into the operation",
     "add/sub/and/or/xor r64, imm32: REX.W + 81 /0 id"},
    {PatternId::BinaryImmediate, FormId::AluKeepMaterialized, 10u,
     "keep the materialized register", "mov r64, imm32 (7) + alu r64, r64 (3)"},
    // (b) MultiplyImmediate. The lea alternative for a sum of two powers
    // of two is listed as unavailable: the LOp vocabulary has no Lea op
    // (AdrAdd is the address+immediate form), so the direct rule applies.
    {PatternId::MultiplyImmediate, FormId::ImulImm32, 8u, "imul r64, r64, imm32",
     "REX.W + 0F AF /r + imm32"},
    {PatternId::MultiplyImmediate, FormId::ShlDecomposition, 12u,
     "shift decomposition for powers of two",
     "mov r64, imm32 (7) + count-register shift path (5)"},
    {PatternId::MultiplyImmediate, FormId::ImulKeepMaterialized, 11u,
     "keep the materialized register", "mov r64, imm32 (7) + imul r64, r64 (4)"},
    // (c) AddressDisplacement — the live rewrite on this profile.
    {PatternId::AddressDisplacement, FormId::MemDisp8, 4u,
     "fold the constant into the displacement (disp8 class)",
     "mov r64, [r64 + disp8] / store form: REX.W + 8B /r + disp8"},
    {PatternId::AddressDisplacement, FormId::MemDisp32, 7u,
     "fold the constant into the displacement (disp32 class)",
     "mov r64, [r64 + disp32] / store form: REX.W + 8B /r + disp32"},
    {PatternId::AddressDisplacement, FormId::AdrAddKeepExplicit, 7u,
     "keep the explicit address add",
     "lea r64, [r64 + disp8] (4) + mov r64, [r64] (3)"},
    // (d) AddressIndex — base+index with scale 1.
    {PatternId::AddressIndex, FormId::MemBaseIndex, 4u, "fold into base+index scale 1",
     "mov r64, [r64 + r64] / store form: REX.W + 8B /r + SIB"},
    {PatternId::AddressIndex, FormId::AddKeepExplicit, 6u, "keep the explicit add",
     "add r64, r64 (3) + mov r64, [r64] (3)"},
    // (e) CompareZero — cost note: the TEST form is not representable in
    // the LOp vocabulary (no flags-test op; the Cmp descriptor carries the
    // relation with §33.12 test/setcc materialization at final encoding),
    // so the direct rule applies and the constant stays materialized.
    {PatternId::CompareZero, FormId::TestFlags, 3u, "TEST-form against the materialized 0/1",
     "test r64, r64: REX.W + 85 /r (flags-only and)"},
    {PatternId::CompareZero, FormId::CmpMaterialized, 9u, "CMP-form materialization",
     "cmp r64, r64 (3) + setcc r8 (3) + movzx r32, r8 (3)"},
    // (f) MoveCoalesce — charged 0: the rewrite belongs to the IRC
    // allocator, which coalesces same-family moves; the Mov stays.
    {PatternId::MoveCoalesce, FormId::MovCoalesced, 0u,
     "same-family Mov, charged 0 (coalescing opportunity for the IRC allocator)",
     "mov r64, r64: REX.W + 89 /r (emitted once; the coalescer may remove it)"},
    // (g) ExtendingLoad — the folded form is not representable (Load has no
    // extension attribute in the LOp vocabulary); the direct rule applies
    // and the entry documents the noted load width.
    {PatternId::ExtendingLoad, FormId::ExtLoadFolded, 5u,
     "folded extending load (width-1 note; unavailable)",
     "movsx r64, byte [r64 + disp8]: REX.W + 0F BE /r + disp8"},
    {PatternId::ExtendingLoad, FormId::LoadSextSeparate, 8u,
     "separate narrow load + extension",
     "movzx r64, byte [mem] (4) + movsx r64, r8 (4)"},
    // Atomic byte data (§33.10 memory-form model and the material forms).
    {PatternId::BinaryImmediate, FormId::MovImm32, 7u, "mov r64, imm32 (sign-extended)",
     "REX.W + C7 /0 id"},
    {PatternId::BinaryImmediate, FormId::MovImm64, 10u, "mov r64, imm64",
     "REX.W + B8 + r, iw"},
    {PatternId::AddressDisplacement, FormId::LeaDisp8, 4u, "lea r64, [r64 + disp8]",
     "REX.W + 8D /r + disp8 (the AdrAdd expansion form)"},
    {PatternId::AddressDisplacement, FormId::LeaDisp32, 7u, "lea r64, [r64 + disp32]",
     "REX.W + 8D /r + disp32 (the AdrAdd expansion form)"},
    {PatternId::BinaryImmediate, FormId::AluRegReg, 3u, "alu r64, r64",
     "REX.W + 01 /r (add family register form)"},
    {PatternId::MultiplyImmediate, FormId::ImulRegReg, 4u, "imul r64, r64",
     "REX.W + 0F AF /r"},
    {PatternId::MultiplyImmediate, FormId::ShlCountPath, 5u, "shift by a register count",
     "mov ecx, count (2) + REX.W + D3 /4 (3)"},
    {PatternId::ExtendingLoad, FormId::SextReg, 4u, "movsx r64, r8",
     "REX.W + 0F BE /r"},
    {PatternId::AddressDisplacement, FormId::MemBase, 3u, "memory form without displacement",
     "REX.W + 8B /r, mod 00 (mov r64, [r64])"},
    {PatternId::AddressIndex, FormId::SibByte, 1u, "SIB byte for a folded index",
     "ModRM SIB encoding (§33.10 index register)"},
    {PatternId::AddressDisplacement, FormId::Disp8Byte, 1u, "disp8 displacement byte",
     "one displacement byte (§33.10)"},
    {PatternId::AddressDisplacement, FormId::Disp32Bytes, 4u, "disp32 displacement",
     "four displacement bytes (§33.10)"},
};

constexpr std::uint32_t tableBytes(FormId form) noexcept {
    for (const TableEntry& entry : kPatternTable) {
        if (entry.form == form) {
            return entry.bytes;
        }
    }
    return 0u;
}

// Memory-form byte model (load and store share the byte counts; the 8B/89
// opcode bytes differ, not their count): REX.W + opcode + ModRM, plus the
// SIB byte when an index is folded, plus the displacement class.
std::uint32_t memoryFormBytes(const MemOperand& mem) {
    std::uint32_t bytes = tableBytes(FormId::MemBase);
    if (valid(mem.index)) {
        bytes += tableBytes(FormId::SibByte);
    }
    if (mem.byteOffset != 0) {
        bytes += fitsImm8(mem.byteOffset) ? tableBytes(FormId::Disp8Byte)
                                          : tableBytes(FormId::Disp32Bytes);
    }
    return bytes;
}

// Applicability predicate for the immediate-width folds (a)/(b): the rewrite
// is representable in the verified vocabulary only if the target's §33.8
// descriptor for the operation accepts an immediate in the right-hand slot.
// On the reference profile the binary and multiply descriptors carry two
// Reg slots, so the folds stay dormant and the direct rule applies (the
// documented boundary statement in isel.hpp).
bool rightHandSlotAcceptsImmediate(const target::TargetMachine& machine, LOp op) {
    const target::InstrDesc* desc = machine.tryInstrDesc(static_cast<std::uint16_t>(op));
    if (desc == nullptr || desc->operands.size() < 2u) {
        return false;
    }
    const target::OpdSlotKind kind = desc->operands[1].kind;
    return kind == target::OpdSlotKind::Imm || kind == target::OpdSlotKind::IntImm;
}

// ---------------------------------------------------------------------------
// Per-function selection state and the two passes.
// ---------------------------------------------------------------------------

struct DefPosition {
    std::size_t block{0};
    std::size_t instr{0};
};

// The chosen minimum-cost cover of one node (one instruction). The rewrite
// payload records exactly what the downward pass applies.
struct NodeCover {
    std::uint32_t bytes{0};
    bool foldsAddress{false};             // (c)/(d): rewrite the memory operand
    MemOperand foldedMem{};                // the rewritten memory operand
    std::vector<std::size_t> consumed{};   // positions folded away
    bool foldsImmediate{false};            // (a)/(b): immediate in operand slot 2
    std::int64_t immediate{0};
    bool foldsToShift{false};             // (b): Mul -> Shl, count MovImm rewritten
    std::size_t countPosition{kNoPosition};
    std::int64_t shiftCount{0};
};

struct ImmediateChild {
    bool found{false};
    std::size_t position{kNoPosition};
    std::int64_t value{0};
};

struct AddressChain {
    ir::VRegId base{ir::VRegId::Invalid};
    ir::VRegId index{ir::VRegId::Invalid};
    std::uint8_t scale{1};
    std::int64_t offset{0};
    bool representable{false};             // the displacement fits the disp32 bound
    std::vector<std::size_t> consumed{};
};

class FunctionSelector final {
public:
    FunctionSelector(LFunction& fn, const target::TargetMachine& machine)
        : fn_(fn), machine_(machine) {}

    // The owner's scheme on one legalized function: maps, then the two
    // passes per block, then the §33.14 sequential-id renumbering (the
    // rewrite removes instructions, so ids are re-assigned in the final
    // block-then-instruction layout exactly as the delegated lowering's
    // renumberInstrs does).
    void run() {
        buildMaps();
        for (std::size_t b = 0; b < fn_.blocks.size(); ++b) {
            selectBlock(b);
        }
        renumberInstrs();
    }

private:
    // --- maps ---------------------------------------------------------------

    // Function-wide use counts and definitions: uses are the plain vreg
    // operands plus the base/index registers of memory operands (the same
    // convention lir.cpp's verifier and the IRC allocator read). A vreg with
    // several defining instructions (a block-parameter destination written
    // once per incoming edge) is multi-def and never folded.
    void buildMaps() {
        for (const VRegInfo& info : fn_.vregs) {
            vregById_.emplace(raw(info.id), &info);
        }
        for (std::size_t b = 0; b < fn_.blocks.size(); ++b) {
            for (std::size_t i = 0; i < fn_.blocks[b].instrs.size(); ++i) {
                const LInstr& instr = fn_.blocks[b].instrs[i];
                if (valid(instr.result)) {
                    const std::uint32_t id = raw(instr.result);
                    if (defOf_.find(id) == defOf_.end()) {
                        defOf_.emplace(id, DefPosition{b, i});
                    } else {
                        multiDef_.insert(id);
                    }
                }
                countUses(instr);
            }
        }
    }

    static void countUses(const LInstr& instr,
                          std::unordered_map<std::uint32_t, std::uint32_t>& useCount) {
        for (const LOperand& operand : instr.operands) {
            if (const auto* vreg = std::get_if<ir::VRegId>(&operand)) {
                useCount[raw(*vreg)] += 1u;
            } else if (const auto* mem = std::get_if<MemOperand>(&operand)) {
                if (valid(mem->base)) {
                    useCount[raw(mem->base)] += 1u;
                }
                if (valid(mem->index)) {
                    useCount[raw(mem->index)] += 1u;
                }
            }
        }
    }

    void countUses(const LInstr& instr) { countUses(instr, useCount_); }

    // Tree-child test (the single-use discipline): the operand's vreg must
    // have exactly one use in the whole function, exactly one defining
    // instruction, in the same block, before the using position. Constants
    // (MovImm definitions) and multi-use or cross-block operands are leaves.
    std::size_t childPosition(ir::VRegId operand, std::size_t b, std::size_t usePos) const {
        const auto useIt = useCount_.find(raw(operand));
        if (useIt == useCount_.end() || useIt->second != 1u) {
            return kNoPosition;
        }
        if (multiDef_.count(raw(operand)) != 0) {
            return kNoPosition;
        }
        const auto defIt = defOf_.find(raw(operand));
        if (defIt == defOf_.end() || defIt->second.block != b) {
            return kNoPosition;
        }
        if (defIt->second.instr >= usePos) {
            return kNoPosition;
        }
        return defIt->second.instr;
    }

    std::uint32_t childCover(ir::VRegId operand, std::size_t b, std::size_t usePos,
                             const std::vector<NodeCover>& cover) const {
        const std::size_t pos = childPosition(operand, b, usePos);
        return pos == kNoPosition ? 0u : cover[pos].bytes;
    }

    // Sum of the covers of the plain vreg-operand children the alternative
    // keeps (multi-use and cross-block operands are leaves: charged 0 —
    // their own emission is fixed at their own roots).
    std::uint32_t plainChildrenBytes(const LInstr& instr, std::size_t b, std::size_t i,
                                     const std::vector<NodeCover>& cover,
                                     std::size_t skip) const {
        std::uint32_t sum = 0;
        for (std::size_t p = 0; p < instr.operands.size(); ++p) {
            if (p == skip) {
                continue;
            }
            if (const auto* vreg = std::get_if<ir::VRegId>(&instr.operands[p])) {
                sum += childCover(*vreg, b, i, cover);
            }
        }
        return sum;
    }

    bool isGpr64(ir::VRegId id) const {
        if (!valid(id)) {
            return false;
        }
        const auto it = vregById_.find(raw(id));
        return it != vregById_.end() && it->second->regClass == RegClass::GPR64 &&
               it->second->widthBits == 64u;
    }

    std::uint32_t widthBitsOf(ir::VRegId id) const {
        const auto it = vregById_.find(raw(id));
        return it == vregById_.end() ? 0u : it->second->widthBits;
    }

    // (d) guard: a foldable dynamic address add is a full 64-bit GPR add —
    // the register index of the folded memory operand contributes its whole
    // 64 bits (the x86_64 addressing semantics), so the sum base + index*1
    // is exact only on the 64-bit class (the delegated lowering emits this
    // form for byte-offset pointer arithmetic).
    bool addressFoldableAdd(const LInstr& def) const {
        if (def.op != LOp::Add || def.operands.size() != 2u) {
            return false;
        }
        if (!valid(def.result) || !isGpr64(def.result)) {
            return false;
        }
        const auto* lhs = std::get_if<ir::VRegId>(&def.operands[0]);
        const auto* rhs = std::get_if<ir::VRegId>(&def.operands[1]);
        return lhs != nullptr && rhs != nullptr && isGpr64(*lhs) && isGpr64(*rhs);
    }

    // --- (c)/(d): the address chain -----------------------------------------
    //
    // Walks the single-use definition chain under a Load/Store memory
    // operand: a single-use AdrAdd(x, const) folds its constant into the
    // displacement (c); a single-use full-width Add(base, offset) folds
    // into base+index with scale 1 (d). The walk is exact at every prefix:
    // address = base + index*scale + displacement in each step, so stopping
    // anywhere preserves the address; the displacement must fit the disp32
    // bound (the §33.10 displacement classes and the finalizer's int32
    // bound) for the whole fold to be representable.
    AddressChain resolveAddress(std::size_t b, std::size_t consumerPos,
                                 const MemOperand& mem) const {
        AddressChain chain;
        chain.base = mem.base;
        chain.index = mem.index;
        chain.scale = mem.scale;
        chain.offset = mem.byteOffset;
        bool indexSet = valid(mem.index);
        std::size_t usePos = consumerPos;
        while (chain.consumed.size() < kMaxAddressChain) {
            if (!valid(chain.base)) {
                break;
            }
            const auto useIt = useCount_.find(raw(chain.base));
            if (useIt == useCount_.end() || useIt->second != 1u) {
                break;
            }
            if (multiDef_.count(raw(chain.base)) != 0) {
                break;
            }
            const auto defIt = defOf_.find(raw(chain.base));
            if (defIt == defOf_.end() || defIt->second.block != b) {
                break;
            }
            if (defIt->second.instr >= usePos) {
                break;
            }
            const std::size_t defPos = defIt->second.instr;
            const LInstr& def = fn_.blocks[b].instrs[defPos];
            if (def.op == LOp::AdrAdd && def.operands.size() == 2u) {
                const auto* baseVreg = std::get_if<ir::VRegId>(&def.operands[0]);
                const auto* imm = std::get_if<std::int64_t>(&def.operands[1]);
                if (baseVreg == nullptr || imm == nullptr) {
                    break;
                }
                // Checked accumulation: folding abandons the pattern on
                // signed-overflow risk instead of invoking UB
                // (IC23-PX §12.1); the loop breaks like any other
                // non-matching chain extension.
                if ((*imm > 0 && chain.offset >
                     std::numeric_limits<std::int64_t>::max() - *imm) ||
                    (*imm < 0 && chain.offset <
                     std::numeric_limits<std::int64_t>::min() - *imm)) {
                    break;
                }
                chain.offset += *imm;
                chain.base = *baseVreg;
            } else if (!indexSet && addressFoldableAdd(def)) {
                chain.index = std::get<ir::VRegId>(def.operands[1]);
                chain.base = std::get<ir::VRegId>(def.operands[0]);
                chain.scale = static_cast<std::uint8_t>(1u);
                indexSet = true;
            } else {
                break;
            }
            chain.consumed.push_back(defPos);
            usePos = defPos;
        }
        chain.representable = fitsInt32(chain.offset);
        return chain;
    }

    // --- (a)/(b): the immediate child ---------------------------------------

    ImmediateChild immediateChildOf(const LInstr& instr, std::size_t b, std::size_t i) const {
        ImmediateChild child;
        if (instr.operands.size() < 2u) {
            return child;
        }
        const auto* rhs = std::get_if<ir::VRegId>(&instr.operands[1]);
        if (rhs == nullptr) {
            return child;
        }
        const std::size_t pos = childPosition(*rhs, b, i);
        if (pos == kNoPosition) {
            return child;
        }
        const LInstr& def = fn_.blocks[b].instrs[pos];
        if (def.op != LOp::MovImm || def.operands.size() != 1u) {
            return child;
        }
        const auto* imm = std::get_if<std::int64_t>(&def.operands[0]);
        if (imm == nullptr) {
            return child;
        }
        child.found = true;
        child.position = pos;
        child.value = *imm;
        return child;
    }

    // --- pass 1 (upward): the minimum cost cover of one node ---------------

    NodeCover coverNode(std::size_t b, std::size_t i,
                        const std::vector<NodeCover>& cover) const {
        const LInstr& instr = fn_.blocks[b].instrs[i];
        std::vector<NodeCover> candidates;

        if (instr.op == LOp::Load || instr.op == LOp::Store) {
            const std::size_t memIndex = instr.op == LOp::Load ? 0u : 1u;
            if (memIndex < instr.operands.size()) {
                if (const auto* mem = std::get_if<MemOperand>(&instr.operands[memIndex])) {
                    const AddressChain chain = resolveAddress(b, i, *mem);
                    if (chain.representable && !chain.consumed.empty()) {
                        MemOperand folded = *mem;
                        folded.base = chain.base;
                        folded.index = chain.index;
                        folded.scale = chain.scale;
                        folded.byteOffset = chain.offset;
                        NodeCover fold;
                        // The fold charges the terminal base/index defs
                        // (their covers still run — only the intervening
                        // AdrAdds are consumed), exactly like the keep
                        // alternative; on the delegated shapes they are
                        // zero-cost direct rules, but the accounting stays
                        // symmetric so future producer shapes cannot bias
                        // the choice (wave 3).
                        fold.bytes = memoryFormBytes(folded) +
                                     (valid(chain.base)
                                          ? childCover(chain.base, b, i, cover)
                                          : 0u) +
                                     (valid(chain.index)
                                          ? childCover(chain.index, b, i, cover)
                                          : 0u) +
                                     plainChildrenBytes(instr, b, i, cover, memIndex);
                        fold.foldsAddress = true;
                        fold.foldedMem = folded;
                        fold.consumed = chain.consumed;
                        candidates.push_back(std::move(fold));
                    }
                    NodeCover keep;
                    keep.bytes = memoryFormBytes(*mem) +
                                 childCover(mem->base, b, i, cover) +
                                 (valid(mem->index) ? childCover(mem->index, b, i, cover) : 0u) +
                                 plainChildrenBytes(instr, b, i, cover, memIndex);
                    candidates.push_back(std::move(keep));
                    return chooseMinimum(std::move(candidates));
                }
            }
        }

        if (instr.op == LOp::Add || instr.op == LOp::Sub || instr.op == LOp::And ||
            instr.op == LOp::Or || instr.op == LOp::Xor) {
            const ImmediateChild immediate = immediateChildOf(instr, b, i);
            if (immediate.found && fitsInt32(immediate.value) &&
                rightHandSlotAcceptsImmediate(machine_, instr.op)) {
                NodeCover fold;
                fold.bytes =
                    (fitsImm8(immediate.value) ? tableBytes(FormId::AluImm8)
                                               : tableBytes(FormId::AluImm32)) +
                    plainChildrenBytes(instr, b, i, cover, 1u);
                fold.foldsImmediate = true;
                fold.immediate = immediate.value;
                fold.consumed.push_back(immediate.position);
                candidates.push_back(std::move(fold));
            }
            NodeCover keep;
            keep.bytes = plainChildrenBytes(instr, b, i, cover, kNoPosition) +
                         tableBytes(FormId::AluRegReg);
            candidates.push_back(std::move(keep));
            return chooseMinimum(std::move(candidates));
        }

        if (instr.op == LOp::Mul) {
            const ImmediateChild immediate = immediateChildOf(instr, b, i);
            if (immediate.found && fitsInt32(immediate.value) &&
                rightHandSlotAcceptsImmediate(machine_, LOp::Mul)) {
                NodeCover fold;
                fold.bytes = tableBytes(FormId::ImulImm32) +
                             plainChildrenBytes(instr, b, i, cover, 1u);
                fold.foldsImmediate = true;
                fold.immediate = immediate.value;
                fold.consumed.push_back(immediate.position);
                candidates.push_back(std::move(fold));
            }
            if (immediate.found && immediate.value > 0 &&
                (immediate.value & (immediate.value - 1)) == 0) {
                const std::int64_t width =
                    static_cast<std::int64_t>(widthBitsOf(instr.result));
                const std::int64_t count =
                    static_cast<std::int64_t>(std::countr_zero(
                        static_cast<std::uint64_t>(immediate.value)));
                if (width > 0 && count < width) {
                    NodeCover decomp;
                    decomp.bytes = tableBytes(FormId::MovImm32) +
                                   tableBytes(FormId::ShlCountPath) +
                                   plainChildrenBytes(instr, b, i, cover, 1u);
                    decomp.foldsToShift = true;
                    decomp.countPosition = immediate.position;
                    decomp.shiftCount = count;
                    candidates.push_back(std::move(decomp));
                }
            }
            NodeCover keep;
            keep.bytes = plainChildrenBytes(instr, b, i, cover, kNoPosition) +
                         tableBytes(FormId::ImulRegReg);
            candidates.push_back(std::move(keep));
            return chooseMinimum(std::move(candidates));
        }

        NodeCover keep;
        keep.bytes = plainChildrenBytes(instr, b, i, cover, kNoPosition);
        switch (instr.op) {
            case LOp::Cmp:
                // (e): the TEST-form alternative (3 bytes) is recorded in the
                // table as not representable in the LOp vocabulary; the CMP
                // materialization is the direct rule.
                keep.bytes += tableBytes(FormId::CmpMaterialized);
                break;
            case LOp::Mov:
                // (f): charged 0 — the coalescing rewrite belongs to the IRC
                // allocator; the Mov stays for it to coalesce.
                keep.bytes += tableBytes(FormId::MovCoalesced);
                break;
            case LOp::Sext:
            case LOp::Zext:
                // (g): the folded extending-load form (the table entry notes
                // the load width) is not representable in the LOp vocabulary;
                // the separate extension is the direct rule.
                keep.bytes += tableBytes(FormId::SextReg);
                break;
            case LOp::MovImm: {
                // The materialization classes: mov r64, imm32 (sign-extended)
                // when the constant fits int32, mov r64, imm64 otherwise.
                const auto* imm = instr.operands.empty()
                                      ? nullptr
                                      : std::get_if<std::int64_t>(&instr.operands[0]);
                keep.bytes += imm != nullptr && fitsInt32(*imm)
                                  ? tableBytes(FormId::MovImm32)
                                  : tableBytes(FormId::MovImm64);
                break;
            }
            case LOp::AdrAdd: {
                // The AdrAdd expansion form: the lea class of its constant.
                const auto* imm = instr.operands.size() < 2u
                                      ? nullptr
                                      : std::get_if<std::int64_t>(&instr.operands[1]);
                keep.bytes += imm != nullptr && fitsImm8(*imm)
                                  ? tableBytes(FormId::LeaDisp8)
                                  : tableBytes(FormId::LeaDisp32);
                break;
            }
            default:
                // Vocabulary outside the table's pattern families: a direct
                // rule with no selectable bytes.
                break;
        }
        candidates.push_back(std::move(keep));
        return chooseMinimum(std::move(candidates));
    }

    // Deterministic selection: the first candidate with the minimum bytes
    // (fold candidates are pushed before their keep alternatives, so a tie
    // keeps the fold).
    static NodeCover chooseMinimum(std::vector<NodeCover> candidates) {
        std::size_t best = 0;
        for (std::size_t c = 1; c < candidates.size(); ++c) {
            if (candidates[c].bytes < candidates[best].bytes) {
                best = c;
            }
        }
        return candidates[best];
    }

    // --- the two passes over one block ---------------------------------------

    void selectBlock(std::size_t b) {
        LBlock& block = fn_.blocks[b];
        const std::size_t count = block.instrs.size();
        std::vector<NodeCover> cover(count);

        // Pass 1 (upward): annotate every node bottom-up with the minimum
        // total cost cover. A node's tree children sit at strictly lower
        // positions than their uses (definitions precede uses inside a
        // block), so the forward walk annotates every child before the
        // consumer that reads its cover.
        for (std::size_t i = 0; i < count; ++i) {
            cover[i] = coverNode(b, i, cover);
        }

        // Pass 2 (downward): apply the chosen covers top-down. Reverse index
        // order visits a consumer before the instructions its choice folds
        // away; a node folded by an earlier (higher-index) choice has its
        // own cover superseded and is skipped — but its own consumed
        // positions are still marked (transitively dead with it): failing
        // to mark them would leave their MovImm producers in the stream as
        // dead code (a future profile whose descriptors accept an
        // immediate fold inside a folded-away chain node).
        std::vector<bool> folded(count, false);
        for (std::size_t i = count; i-- > 0;) {
            const NodeCover& choice = cover[i];
            for (const std::size_t pos : choice.consumed) {
                if (pos < count) {
                    folded[pos] = true;
                }
            }
            if (folded[i]) {
                continue;
            }
            if (choice.foldsToShift && choice.countPosition != kNoPosition &&
                choice.countPosition < count) {
                // (b) decomposition: the single-use count MovImm is kept and
                // rewritten to the shift count; the multiply becomes a shift.
                LInstr& countInstr = block.instrs[choice.countPosition];
                if (countInstr.op == LOp::MovImm && !countInstr.operands.empty()) {
                    countInstr.operands[0] = LOperand{choice.shiftCount};
                }
            }
        }

        // Emission in the original deterministic order: spans, result vregs,
        // and operand order of the surviving instructions are preserved and
        // each rewrite applies to the surviving instruction only.
        std::vector<LInstr> rewritten;
        rewritten.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            if (folded[i]) {
                continue;
            }
            LInstr instr = block.instrs[i];
            const NodeCover& choice = cover[i];
            if (choice.foldsAddress) {
                const std::size_t memIndex = instr.op == LOp::Load ? 0u : 1u;
                if (memIndex < instr.operands.size()) {
                    instr.operands[memIndex] = LOperand{choice.foldedMem};
                }
            }
            if (choice.foldsImmediate && instr.operands.size() >= 2u) {
                instr.operands[1] = LOperand{choice.immediate};
            }
            if (choice.foldsToShift && instr.op == LOp::Mul) {
                instr.op = LOp::Shl;
            }
            rewritten.push_back(std::move(instr));
        }
        block.instrs = std::move(rewritten);
    }

    // §33.14 sequential ids in the final block-then-instruction layout (the
    // same renumbering the delegated lowering applies after its edge moves).
    void renumberInstrs() {
        std::uint32_t next = 1;
        for (LBlock& block : fn_.blocks) {
            for (LInstr& instr : block.instrs) {
                instr.id = ir::InstructionId{next};
                next += 1u;
            }
        }
    }

    LFunction& fn_;
    const target::TargetMachine& machine_;
    std::unordered_map<std::uint32_t, std::uint32_t> useCount_;
    std::unordered_map<std::uint32_t, DefPosition> defOf_;
    std::unordered_set<std::uint32_t> multiDef_;
    std::unordered_map<std::uint32_t, const VRegInfo*> vregById_;
};

}  // namespace

std::unique_ptr<ir::lir::LModule> BidirectionalSelector::select(
    const ir::mir::MModule& input, const semantic::AnalysisResult& analysis,
    ir::TypeTable& types, const target::TargetMachine& machine,
    diag::DiagnosticEngine& diags) {
    // Step 1: the delegated legalization (reused as the composition's
    // legalization core — never reimplemented here, and lir.cpp/lir.hpp are
    // never modified). Its diagnostics flow through the engine; a failure
    // already reported there yields a null result.
    std::unique_ptr<ir::lir::LModule> legalized =
        ir::lir::lowerToLIR(input, analysis, types, machine, diags);
    if (legalized == nullptr || diags.hasErrors()) {
        return nullptr;
    }

    // Step 2: the owner's bidirectional selection over the legalized
    // pre-RA LModule.
    for (ir::lir::LFunction& fn : legalized->functions) {
        FunctionSelector selector(fn, machine);
        selector.run();
    }

    // Step 3 (§33.16 output contract, fail closed): the selected module must
    // pass the pre-RA LIR verifier. This is the selector's own output check —
    // a rewrite defect is a compiler defect (§28.5), reported through the
    // engine, never thrown and never silently returned.
    const ir::logical::VerificationResult result =
        ir::lir::verifyPreRA(*legalized, machine, types);
    if (!result.ok) {
        diags.report(diag::Severity::Error, diag::DiagCode::IrVerificationFailed,
                     source::SourceSpan{},
                     "bidirectional selection output failed the pre-RA LIR verifier: " +
                         result.reason);
        return nullptr;
    }
    return legalized;
}

[[nodiscard]] std::unique_ptr<InstructionSelector> makeBidirectionalSelector() {
    return std::make_unique<BidirectionalSelector>();
}

}  // namespace infinity::codegen
