// MIR implementation: SoN -> MIR lowering, deterministic dump, verifier.
// Contract basis: INFINITY Design Document v0.4 §27.6 (stage transition
// SoN -> MIR: materialize the explicit CFG and schedule graph operations
// into legal basic blocks, respecting all data, control, and effect
// dependencies; no scheduling-algorithm prescription applies, any legal
// schedule is conformant), §28 (typed IDs §28.1, type table §28.4,
// verification model §28.5, dumps §28.6), §32 (MIR: block-parameter SSA
// §32.2, function structure §32.3, blocks and terminators §32.4/§32.5,
// overflow semantics §32.7, memory attributes §32.8, pointer operations
// §32.9, calls §32.10, invariants §32.14, dump style §32.15). IC23-PX
// Edition 5.2 §8/§12/§15 apply (see the mir.hpp file header).
//
// Conventions implemented here (the tracked mir.hpp contract leaves them
// implicit; recorded in docs/decisions.md):
//   * BlockId values are dense and 1-based: blocks[i].id == i+1, blocks[0]
//     is the entry (§32.3). Dump labels are positional: "entry" for block
//     0 and "b<index>" otherwise (semantic then/else/merge names are not
//     recoverable from the SoN graph; determinism is what the §28.6 dump
//     contract requires).
//   * Function parameters are the entry block's block parameters (§32.3
//     "initial block arguments"); MOpcode::Param operations are leading
//     entry-block origin markers carrying the same ValueIds (the HIR
//     convention carried forward). They are markers, not definitions: the
//     block parameters are the single SSA definitions of those values.
//   * One block per SoN control-region node (Start, Region, LoopStart,
//     IfTrue, IfFalse). A block whose region owns an If ends in condbr to
//     the projection blocks; a block owning a Return ends in return; a
//     control node listed as a Region/LoopStart merge input (join, loop
//     entry, backedge, break) ends in br to that region's block carrying
//     the edge arguments of its Phis; a region with no continuation ends
//     in unreachable.
//   * SoN Phis become the join block's block parameters (§32.2); every
//     predecessor edge passes the corresponding Phi.mergeInputs entry as
//     its edge argument. v0.1 loop headers carry no value parameters.
//   * Effect tokens are not MIR instructions: intra-block memory order is
//     re-derived from the SoN Mem/Allocation/External token chains; token
//     merges are implicit in the CFG shape.
//   * Pure (control-less) nodes are scheduled at the latest common
//     dominator of all their use sites, so a single-use node lands in its
//     first-use block; dead pure nodes are dropped. The literal "first
//     use" placement cannot satisfy §32.14 dominance when one pure node
//     feeds two sibling branches, so the dominator-based placement is
//     used (it degenerates to first-use for the single-use case).
//   * SoN PtrOffset (element-scaled) lowers to PtrAddByte: the byte offset
//     is the index scaled by the element size, taken from the pinned
//     reference-profile scalar size table (docs/decisions.md row; identical
//     to target::TargetMachine::sizeOfScalar/alignOfScalar for
//     x86_64-sysv-elf — pinned profile data, not host data, Design §27.3
//     rule 3). Constant indexes fold into one byte-offset constant;
//     variable indexes multiply by an emitted scale constant.
//   * Lowering failures (stale ids, unresolvable graphs, signature
//     mismatches, unreachable control regions) report
//     diag::DiagCode::IrLoweringError and fail the whole module, following
//     hir.cpp's fail() pattern; no exceptions are thrown.
//   * v0.3 (§16.10): SoN FnAddr lowers to MOpcode::FnAddr — a constant-like
//     pure value (code identity) scheduled through the standard pure-node
//     placement; callee and the fn-ptr result type carry over. A SoN
//     indirect Call (callee Invalid, data[0] = target) lowers to a MIR Call
//     with callee Invalid and operands[0] = the target value ahead of the
//     arguments; effect scheduling is the direct-call path (the SoN
//     effect-token chains) with the extra leading operand.
//   * v0.3 (§16.8): distinct-typed values keep their distinct TypeId in the
//     type field; Cast distinct <-> representation lowers as an ordinary
//     Cast (same widths — the distinct's layout IS the representation's
//     layout, so no width conversion ever occurs). Memory ops with distinct
//     access types take their recorded accessSize/accessAlign as carried
//     from SoN; the local pinned scalar table does not unwrap distinct
//     types (distinct unwrapping is the target model's job at layout
//     time), so the verifier's scalar-table comparison is simply not
//     applicable to them.
//
// The verifier is a pure observer that collects ALL findings (§28.5): SSA
// single definitions, use dominance over real dominators of the term CFG,
// block termination and term shape, branch target existence with exact
// block-argument counts and types, CFG pred/succ consistency, memory
// size/alignment records, call signatures, and ValueId validity (the "no
// physical registers or machine opcodes present" invariant of §32.14: MIR
// has no register model at all, so the meaningful form of the check is
// that every operand is a defined SSA value exactly once). Provenance is
// required on every instruction and terminator.
#include "compiler/ir/mir/mir.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace infinity::ir::mir {

namespace {

using logical::VerificationResult;
using semantic::ConvKind;

constexpr std::size_t kNoBlock = static_cast<std::size_t>(-1);
constexpr std::size_t kNoIndex = static_cast<std::size_t>(-1);
constexpr std::size_t kEffectSlots = static_cast<std::size_t>(son::EffectDomain::DomainCount);

// ---------------------------------------------------------------------------
// Small shared helpers.
// ---------------------------------------------------------------------------

// Raw numeric views of the typed ids (rendering only; ids stay opaque).
constexpr std::uint32_t raw(ir::ValueId id) noexcept { return static_cast<std::uint32_t>(id); }
constexpr std::uint32_t raw(ir::SymbolId id) noexcept { return static_cast<std::uint32_t>(id); }
constexpr std::uint32_t raw(ir::FunctionId id) noexcept { return static_cast<std::uint32_t>(id); }
constexpr std::uint32_t raw(ir::BlockId id) noexcept { return static_cast<std::uint32_t>(id); }

std::string valueName(ir::ValueId v) {
    return "%v" + std::to_string(static_cast<unsigned long long>(v));
}
std::string symbolName(ir::SymbolId s) {
    return "@s" + std::to_string(static_cast<unsigned long long>(s));
}
std::string functionName(const MModule& m, ir::FunctionId f) {
    for (const MFunction& fn : m.functions) {
        if (fn.function == f) {
            return "@" + fn.name;
        }
    }
    return "@f" + std::to_string(static_cast<unsigned long long>(f));
}
// Deterministic positional block labels: entry is "entry" (§32.15 style);
// other blocks are "b<index>".
std::string blockLabel(std::size_t index) {
    return index == 0 ? "entry" : "b" + std::to_string(index);
}

// Deterministic double rendering (round-trippable %.17g, C locale default).
std::string formatDouble(double v) {
    char buffer[40];
    const int written = std::snprintf(buffer, sizeof(buffer), "%.17g", v);
    // written is the untruncated length: reject encoding errors (<= 0) and
    // truncation (>= the buffer bound) so a cut-off render can never
    // construct an out-of-bounds string.
    if (written <= 0 || static_cast<std::size_t>(written) >= sizeof(buffer)) {
        return "0";
    }
    return std::string(buffer, static_cast<std::size_t>(written));
}

// Checked signed 64-bit product (pointer-offset constant folding: the
// index times the element size). `multiplier` is a pinned element size,
// always positive. The bound is tested by division against
// INT64_MAX/INT64_MIN before the multiply: computing the product in the
// signed domain first would be UB whenever it leaves the int64 range (an
// unsigned-domain product cannot detect the wrap either — a large exact
// product can land anywhere in the wrapped bit pattern). Returns false
// when the exact product does not fit.
bool mulInt64Checked(std::int64_t index, std::int64_t multiplier, std::int64_t& out) {
    if (multiplier == 0) {
        out = 0;
        return true;
    }
    if (index >= 0) {
        if (index > INT64_MAX / multiplier) {
            return false;  // wraps above INT64_MAX
        }
    } else if (index < INT64_MIN / multiplier) {
        // C++ division truncates toward zero, so INT64_MIN / multiplier is
        // ceil of the real quotient — the exact lower bound.
        return false;
    }
    out = index * multiplier;  // in range by the bound check above
    return true;
}

// Local stand-in for AnalysisResult::findFunction (hir.cpp pattern: the
// functions vector is public data; scanning keeps this translation unit
// linkable on its own and returns the same records).
const semantic::FuncInfo* findFuncInfo(const semantic::AnalysisResult& a, ir::FunctionId id) {
    for (const semantic::FuncInfo& f : a.functions) {
        if (f.id == id) {
            return &f;
        }
    }
    return nullptr;
}

const son::SNode* nodeAt(const son::SGraph& graph, ir::NodeId id) {
    const std::size_t index = static_cast<std::size_t>(id);
    if (index == 0 || index > graph.nodes.size()) {
        return nullptr;
    }
    return &graph.nodes[index - 1];  // NodeId is 1-based per son.hpp.
}

// Pinned reference-profile scalar size table (docs/decisions.md
// "Reference-profile scalar size table" row): u8/i8/bool = 1, i16/u16 = 2,
// i32/u32/f32 = 4, i64/u64/f64/size/uintptr = 8, pointer = 8; alignment
// equals size. This is pinned profile data for x86_64-sysv-elf, not host
// data (Design §27.3 rule 3).
std::uint32_t pinnedScalarSize(const ir::TypeTable& types, ir::TypeId id) {
    const ir::TypeRecord& record = types.info(id);
    if (record.kind == ir::TypeKind::Pointer) {
        return 8;  // address-model width of the reference profile
    }
    switch (record.prim) {
        case ir::PrimKind::Bool:
        case ir::PrimKind::I8:
        case ir::PrimKind::U8:
            return 1;
        case ir::PrimKind::I16:
        case ir::PrimKind::U16:
            return 2;
        case ir::PrimKind::I32:
        case ir::PrimKind::U32:
        case ir::PrimKind::F32:
            return 4;
        case ir::PrimKind::I64:
        case ir::PrimKind::U64:
        case ir::PrimKind::F64:
        case ir::PrimKind::Size:
        case ir::PrimKind::Uintptr:
            return 8;
        case ir::PrimKind::Void:
            return 0;
    }
    return 0;
}

// Pinned reference-profile aggregate layout facts (v0.2; Design
// §36.3-36.5, identical to TargetMachine::layoutOfType for
// x86_64-sysv-elf — recorded in docs/decisions.md v0.2). These are
// profile data, not host data (Design §27.3 rule 3), and mirror the
// target-model rules: structs sequential in declaration order at natural
// alignment rounded to the strictest member alignment; unions the size of
// the largest member rounded to the union alignment; arrays stride *
// count. Semantic analysis rejects recursive composites, so the
// recursion is bounded by the declared nesting.
std::uint32_t pinnedTypeAlign(const ir::TypeTable& types, ir::TypeId id);

std::uint32_t pinnedTypeSize(const ir::TypeTable& types, ir::TypeId id) {
    const ir::TypeRecord& record = types.info(id);
    switch (record.kind) {
        case ir::TypeKind::Pointer:
            return 8;
        case ir::TypeKind::Prim:
        case ir::TypeKind::Enum:
            return pinnedScalarSize(types, id);
        case ir::TypeKind::Array: {
            const std::uint64_t total =
                static_cast<std::uint64_t>(pinnedTypeSize(types, record.elem)) *
                record.count;
            return total > 0xFFFFFFFFull ? 0xFFFFFFFFu
                                          : static_cast<std::uint32_t>(total);
        }
        case ir::TypeKind::Struct: {
            std::uint32_t offset = 0;
            std::uint32_t maxAlign = 1;
            for (const ir::TypeId member : record.members) {
                const std::uint32_t align = pinnedTypeAlign(types, member);
                offset = (offset + align - 1) / align * align;
                offset += pinnedTypeSize(types, member);
                if (align > maxAlign) {
                    maxAlign = align;
                }
            }
            return (offset + maxAlign - 1) / maxAlign * maxAlign;
        }
        case ir::TypeKind::Union: {
            std::uint32_t maxSize = 0;
            std::uint32_t maxAlign = 1;
            for (const ir::TypeId member : record.members) {
                const std::uint32_t size = pinnedTypeSize(types, member);
                const std::uint32_t align = pinnedTypeAlign(types, member);
                if (size > maxSize) {
                    maxSize = size;
                }
                if (align > maxAlign) {
                    maxAlign = align;
                }
            }
            return (maxSize + maxAlign - 1) / maxAlign * maxAlign;
        }
        // v0.3 §16.8: a distinct type's layout IS its representation's
        // layout — the pinned layout facts unwrap exactly as the target
        // layout model does (distinct aggregates, distinct pointee
        // element sizes, and distinct member offsets all resolve through
        // the representation). This is the layout-fact path only: memory-op
        // accessSize/align verification still does not unwrap (see the
        // file header notes).
        case ir::TypeKind::Distinct:
            return pinnedTypeSize(types, record.repr);
        // v0.3 §16.10: a function type is not an object type — only
        // pointers to it are values — so it has no object size.
        case ir::TypeKind::Function:
            return 0;
    }
    return 0;
}

std::uint32_t pinnedTypeAlign(const ir::TypeTable& types, ir::TypeId id) {
    const ir::TypeRecord& record = types.info(id);
    switch (record.kind) {
        case ir::TypeKind::Pointer:
            return 8;
        case ir::TypeKind::Prim:
        case ir::TypeKind::Enum:
            return pinnedScalarSize(types, id);
        case ir::TypeKind::Array:
            return pinnedTypeAlign(types, record.elem);
        case ir::TypeKind::Struct:
        case ir::TypeKind::Union: {
            std::uint32_t maxAlign = 1;
            for (const ir::TypeId member : record.members) {
                const std::uint32_t align = pinnedTypeAlign(types, member);
                if (align > maxAlign) {
                    maxAlign = align;
                }
            }
            return maxAlign;
        }
        // v0.3 §16.8: layout (alignment included) is the representation's.
        case ir::TypeKind::Distinct:
            return pinnedTypeAlign(types, record.repr);
        // v0.3 §16.10: not an object type; the byte alignment is 1.
        case ir::TypeKind::Function:
            return 1;
    }
    return 1;
}

// Byte offset of member `index` under the sequential §36.3 rule (union
// members all sit at offset 0; no implicit tag, §36.4).
std::uint32_t pinnedMemberOffset(const ir::TypeTable& types, ir::TypeId composite,
                                 std::int64_t index) {
    const ir::TypeRecord& record = types.info(composite);
    if (record.kind == ir::TypeKind::Union) {
        return 0;
    }
    if (record.kind != ir::TypeKind::Struct || index < 0 ||
        index >= static_cast<std::int64_t>(record.members.size())) {
        return 0;
    }
    std::uint32_t offset = 0;
    for (std::size_t i = 0; i <= static_cast<std::size_t>(index); ++i) {
        const std::uint32_t align = pinnedTypeAlign(types, record.members[i]);
        offset = (offset + align - 1) / align * align;
        if (i != static_cast<std::size_t>(index)) {
            offset += pinnedTypeSize(types, record.members[i]);
        }
    }
    return offset;
}

// SoN op classification (wave-1 conventions, docs/decisions.md).
bool isControlRegion(son::SOp op) {
    switch (op) {
        case son::SOp::Start:
        case son::SOp::Region:
        case son::SOp::LoopStart:
        case son::SOp::IfTrue:
        case son::SOp::IfFalse:
            return true;
        default:
            return false;
    }
}
// Nodes with control == Invalid that compute values from operands.
bool isPureNode(son::SOp op) {
    switch (op) {
        case son::SOp::Const:
        case son::SOp::Param:
        case son::SOp::GlobalAddr:
        case son::SOp::Alloca:
        case son::SOp::Add:
        case son::SOp::Sub:
        case son::SOp::Mul:
        case son::SOp::Div:
        case son::SOp::Rem:
        case son::SOp::BitAnd:
        case son::SOp::BitOr:
        case son::SOp::BitXor:
        case son::SOp::Shl:
        case son::SOp::Shr:
        case son::SOp::Neg:
        case son::SOp::Not:
        case son::SOp::BitNot:
        case son::SOp::Cmp:
        case son::SOp::Cast:
        case son::SOp::PtrOffset:
        case son::SOp::PtrDiff:
        case son::SOp::MemberAddr:
        case son::SOp::FnAddr:
            return true;
        default:
            return false;
    }
}
// Nodes that carry a control edge (wave-1 convention).
bool carriesControl(son::SOp op) {
    switch (op) {
        case son::SOp::If:
        case son::SOp::Load:
        case son::SOp::Store:
        case son::SOp::Call:
        case son::SOp::Return:
            return true;
        default:
            return false;
    }
}
bool isMemOp(son::SOp op) {
    switch (op) {
        case son::SOp::Load:
        case son::SOp::Store:
        case son::SOp::Call:
            return true;
        default:
            return false;
    }
}

std::string_view mOpName(MOpcode op) noexcept {
    switch (op) {
        case MOpcode::Const: return "const";
        case MOpcode::Param: return "param";
        case MOpcode::GlobalRef: return "globalref";
        case MOpcode::Add: return "add";
        case MOpcode::Sub: return "sub";
        case MOpcode::Mul: return "mul";
        case MOpcode::Neg: return "neg";
        case MOpcode::AddWrap: return "add.wrap";
        case MOpcode::SubWrap: return "sub.wrap";
        case MOpcode::MulWrap: return "mul.wrap";
        case MOpcode::Div: return "div";
        case MOpcode::Rem: return "rem";
        case MOpcode::BitAnd: return "bitand";
        case MOpcode::BitOr: return "bitor";
        case MOpcode::BitXor: return "bitxor";
        case MOpcode::ShlWrap: return "shl.wrap";
        case MOpcode::ShrWrap: return "shr.wrap";
        case MOpcode::NegWrap: return "neg.wrap";
        case MOpcode::Not: return "not";
        case MOpcode::BitNot: return "bitnot";
        case MOpcode::Cmp: return "cmp";
        case MOpcode::Cast: return "cast";
        case MOpcode::PtrAddByte: return "ptr.add.byte";
        case MOpcode::PtrDiff: return "ptrdiff";
        case MOpcode::PtrToInt: return "ptr.to.int";
        case MOpcode::IntToPtr: return "int.to.ptr";
        case MOpcode::FnAddr: return "fnaddr";
        case MOpcode::Alloca: return "alloca";
        case MOpcode::Load: return "load";
        case MOpcode::Store: return "store";
        case MOpcode::Call: return "call";
    }
    return "?";
}

std::string_view cmpName(CmpKind kind) noexcept {
    switch (kind) {
        case CmpKind::Eq: return "eq";
        case CmpKind::Ne: return "ne";
        case CmpKind::Lt: return "lt";
        case CmpKind::Le: return "le";
        case CmpKind::Gt: return "gt";
        case CmpKind::Ge: return "ge";
    }
    return "?";
}

std::string_view convName(ConvKind kind) noexcept {
    switch (kind) {
        case ConvKind::Identity: return "Identity";
        case ConvKind::LiteralAdapt: return "LiteralAdapt";
        case ConvKind::VoidPtrToObjPtr: return "VoidPtrToObjPtr";
        case ConvKind::Qualification: return "Qualification";
        case ConvKind::ExplicitAs: return "ExplicitAs";
        case ConvKind::ArrayToPointer: return "ArrayToPointer";
    }
    return "?";
}

std::string_view termName(TermKind kind) noexcept {
    switch (kind) {
        case TermKind::Br: return "br";
        case TermKind::CondBr: return "condbr";
        case TermKind::Return: return "return";
        case TermKind::Unreachable: return "unreachable";
    }
    return "?";
}

// ---------------------------------------------------------------------------
// Dominator tree over an index-based CFG (Cooper-Harvey-Kennedy). Shared by
// the lowering (pure-node placement) and the verifier (use dominance).
// ---------------------------------------------------------------------------

class DomTree {
public:
    void build(const std::vector<std::vector<std::size_t>>& succ) {
        const std::size_t count = succ.size();
        idom_.assign(count, kNoBlock);
        depth_.assign(count, 0);
        rpoIndex_.assign(count, 0);
        reachable_.assign(count, false);
        if (count == 0) {
            return;
        }
        // Reverse post-order via iterative depth-first search from block 0.
        std::vector<std::size_t> post;
        std::vector<std::size_t> stack{0};
        std::vector<bool> visited(count, false);
        visited[0] = true;
        while (!stack.empty()) {
            const std::size_t b = stack.back();
            bool descended = false;
            for (const std::size_t s : succ[b]) {
                if (s < count && !visited[s]) {
                    visited[s] = true;
                    stack.push_back(s);
                    descended = true;
                    break;
                }
            }
            if (!descended) {
                post.push_back(b);
                stack.pop_back();
            }
        }
        rpo_.assign(post.rbegin(), post.rend());
        for (std::size_t i = 0; i < rpo_.size(); ++i) {
            rpoIndex_[rpo_[i]] = i;
        }
        for (std::size_t b = 0; b < count; ++b) {
            reachable_[b] = visited[b];
        }
        std::vector<std::vector<std::size_t>> preds(count);
        for (std::size_t b = 0; b < count; ++b) {
            for (const std::size_t s : succ[b]) {
                if (s < count) {
                    preds[s].push_back(b);
                }
            }
        }
        idom_[0] = 0;
        bool changed = true;
        while (changed) {
            changed = false;
            for (std::size_t i = 1; i < rpo_.size(); ++i) {
                const std::size_t b = rpo_[i];
                std::size_t newIdom = kNoBlock;
                for (const std::size_t p : preds[b]) {
                    if (idom_[p] == kNoBlock) {
                        continue;  // not yet processed
                    }
                    newIdom = (newIdom == kNoBlock) ? p : intersect(newIdom, p);
                }
                if (newIdom != kNoBlock && idom_[b] != newIdom) {
                    idom_[b] = newIdom;
                    changed = true;
                }
            }
        }
        // Depths over the dominator tree; dominators precede blocks in RPO.
        for (const std::size_t b : rpo_) {
            depth_[b] = (b == 0) ? 0 : depth_[idom_[b]] + 1;
        }
    }

    [[nodiscard]] bool reachable(std::size_t b) const { return b < reachable_.size() && reachable_[b]; }

    // True when a dominates-or-equals b.
    [[nodiscard]] bool dominates(std::size_t a, std::size_t b) const {
        if (a == b) {
            return true;
        }
        if (a >= reachable_.size() || b >= reachable_.size() || !reachable_[a] || !reachable_[b]) {
            return false;
        }
        while (depth_[b] > depth_[a]) {
            b = idom_[b];
        }
        return b == a;
    }

    // Lowest common ancestor in the dominator tree (the deepest block that
    // dominates both); both blocks must be reachable.
    [[nodiscard]] std::size_t lca(std::size_t a, std::size_t b) const {
        while (depth_[a] > depth_[b]) {
            a = idom_[a];
        }
        while (depth_[b] > depth_[a]) {
            b = idom_[b];
        }
        while (a != b) {
            a = idom_[a];
            b = idom_[b];
        }
        return a;
    }

private:
    std::size_t intersect(std::size_t a, std::size_t b) const {
        while (a != b) {
            while (rpoIndex_[a] > rpoIndex_[b]) {
                a = idom_[a];
            }
            while (rpoIndex_[b] > rpoIndex_[a]) {
                b = idom_[b];
            }
        }
        return a;
    }

    std::vector<std::size_t> idom_;
    std::vector<std::size_t> depth_;
    std::vector<std::size_t> rpo_;
    std::vector<std::size_t> rpoIndex_;
    std::vector<bool> reachable_;
};

// ---------------------------------------------------------------------------
// SoN -> MIR lowering (§27.6, §32).
// ---------------------------------------------------------------------------

class FunctionLowering {
public:
    FunctionLowering(const son::SGraph& graph, const semantic::FuncInfo& info,
                     const semantic::AnalysisResult& analysis, ir::TypeTable& types,
                     diag::DiagnosticEngine& diags)
        : graph_(graph), info_(info), analysis_(analysis), types_(types), diags_(diags) {}

    bool run(MFunction& out);

private:
    struct UseSite {
        ir::NodeId user;
        std::size_t input;  // Phi merge-input index; kNoIndex for data uses
    };

    void fail(source::SourceSpan span, const std::string& message) {
        failed_ = true;
        diag::Diagnostic d;
        d.severity = diag::Severity::Error;
        d.code = diag::DiagCode::IrLoweringError;
        d.span = span;
        d.message = "mir lowering: " + message;
        diags_.report(std::move(d));
    }

    source::SourceSpan spanOf(const son::SNode& n) const {
        return n.span.valid() ? n.span : info_.span;
    }

    ir::ValueId newValue() { return ir::ValueId(nextValue_++); }
    ir::ValueId valueOfNode(ir::NodeId id) const {
        const auto it = valueOf_.find(id);
        return it == valueOf_.end() ? ir::ValueId::Invalid : it->second;
    }
    std::size_t blockIndex(ir::NodeId control) const {
        const auto it = blockOf_.find(control);
        return it == blockOf_.end() ? kNoBlock : it->second;
    }
    ir::BlockId blockIdOf(ir::NodeId control) const {
        const std::size_t index = blockIndex(control);
        return index == kNoBlock ? ir::BlockId::Invalid
                                 : ir::BlockId(static_cast<std::uint32_t>(index + 1));
    }
    void emitInstr(std::size_t b, MInstr op) {
        fn_->blocks[b].instrs.push_back(std::move(op));
    }

    // Phases (run() documents the order).
    bool checkBasics();
    void buildBlockSkeleton();
    bool validateControlEdges();
    void assignValues();
    bool buildParamsAndTerms();
    bool checkReachability();
    bool placePureNodes();
    bool emitBlocks();
    bool emitNode(std::size_t b, const son::SNode& n);
    bool emitPtrOffset(std::size_t b, const son::SNode& n);
    bool emitMemberAddr(std::size_t b, const son::SNode& n);
    bool operandValues(const son::SNode& n, std::vector<ir::ValueId>& out);

    // Placement helpers.
    void buildUsers();
    std::size_t placeOf(ir::NodeId id);
    std::size_t definitionBlockOf(ir::NodeId id) const;
    std::size_t assignedBlockOf(const son::SNode& n) const;

    // Terminator/parameter helpers.
    std::size_t predecessorCount(const son::SNode& region) const;
    std::vector<ir::ValueId> mergeEdgeArgs(const son::SNode& owner, ir::NodeId from);
    std::vector<ir::ValueId> projectionArgs(const son::SNode& projection);
    bool nodeReady(const son::SNode& n, const std::vector<bool>& done,
                   std::size_t block) const;

    const son::SGraph& graph_;
    const semantic::FuncInfo& info_;
    const semantic::AnalysisResult& analysis_;
    ir::TypeTable& types_;
    diag::DiagnosticEngine& diags_;
    MFunction* fn_{nullptr};
    bool failed_{false};
    std::uint32_t nextValue_{1};

    std::vector<ir::NodeId> controlNodes_;  // block b owns controlNodes_[b]
    std::unordered_map<ir::NodeId, std::size_t> blockOf_;
    std::vector<ir::NodeId> paramNodes_;     // id order == parameter order
    std::unordered_map<ir::NodeId, ir::ValueId> valueOf_;
    std::unordered_map<ir::NodeId, ir::ValueId> ptrByteValue_;   // PtrOffset byte-offset value
    std::unordered_map<ir::NodeId, ir::ValueId> ptrScaleValue_;  // PtrOffset scale constant
    std::unordered_map<ir::NodeId, std::size_t> placeOf_;        // pure-node placement
    std::unordered_map<ir::NodeId, std::vector<UseSite>> users_;
    std::unordered_set<ir::NodeId> placing_;
    std::vector<std::vector<std::size_t>> succ_;
    // Wave 4 measured optimization (Directive 001): dense sched-position
    // index for emitBlocks' Kahn pass. Node ids are contractually dense
    // (validated in checkBasics), so membership ("is this operand a not-yet-
    // emitted node of THIS block's schedule?") is two O(1) array reads —
    // the wave-3 pending() lambda rescanned the whole schedule per operand
    // per candidate per emission (O(sched^2) per emission; 8.4 s of the
    // measured stress compile). Same predicate, same emission order.
    std::vector<std::uint32_t> schedBlockOfNode_;
    std::vector<std::uint32_t> schedPosOfNode_;
    DomTree dom_;
};

bool FunctionLowering::run(MFunction& out) {
    fn_ = &out;
    out.function = info_.id;
    out.name = info_.name;
    out.paramTypes = info_.paramTypes;
    out.returnType = info_.returnType;
    out.span = info_.span;

    if (!checkBasics()) {
        return false;
    }
    buildBlockSkeleton();
    if (!validateControlEdges()) {
        return false;
    }
    assignValues();
    if (!buildParamsAndTerms()) {
        return false;
    }
    if (!checkReachability()) {
        return false;
    }
    dom_.build(succ_);
    if (!placePureNodes()) {
        return false;
    }
    if (!emitBlocks()) {
        return false;
    }
    return !failed_;
}

bool FunctionLowering::checkBasics() {
    const son::SNode* start = nodeAt(graph_, graph_.start);
    if (start == nullptr || start->op != son::SOp::Start) {
        fail(info_.span, "graph has no valid Start node");
        return false;
    }
    // NodeId contract: SNode.id == its NodeId (index + 1).
    for (std::size_t i = 0; i < graph_.nodes.size(); ++i) {
        const son::SNode& n = graph_.nodes[i];
        if (n.id != ir::NodeId(static_cast<std::uint32_t>(i) + 1)) {
            fail(n.span, "node #" + std::to_string(i + 1) + " violates the NodeId contract");
            return false;
        }
    }
    // Stale reference scan: data, control, merge, and effect edges.
    for (const son::SNode& n : graph_.nodes) {
        for (const ir::NodeId d : n.data) {
            if (nodeAt(graph_, d) == nullptr) {
                fail(n.span, "data operand is a stale NodeId");
                return false;
            }
        }
        if (ir::valid(n.control) && nodeAt(graph_, n.control) == nullptr) {
            fail(n.span, "control input is a stale NodeId");
            return false;
        }
        for (const ir::NodeId m : n.mergeInputs) {
            if (nodeAt(graph_, m) == nullptr) {
                fail(n.span, "merge input is a stale NodeId");
                return false;
            }
        }
        for (std::size_t d = 0; d < kEffectSlots; ++d) {
            if ((ir::valid(n.effectIn[d]) && nodeAt(graph_, n.effectIn[d]) == nullptr) ||
                (ir::valid(n.effectOut[d]) && nodeAt(graph_, n.effectOut[d]) == nullptr)) {
                fail(n.span, "effect edge is a stale NodeId");
                return false;
            }
        }
    }
    // Function parameters: one Param node per declared parameter, in order.
    for (const son::SNode& n : graph_.nodes) {
        if (n.op == son::SOp::Param) {
            paramNodes_.push_back(n.id);
        }
    }
    if (paramNodes_.size() != info_.paramTypes.size()) {
        fail(info_.span, "graph has " + std::to_string(paramNodes_.size()) +
                             " parameters, the signature declares " +
                             std::to_string(info_.paramTypes.size()));
        return false;
    }
    for (std::size_t k = 0; k < paramNodes_.size(); ++k) {
        const son::SNode& p = *nodeAt(graph_, paramNodes_[k]);
        if (!ir::valid(p.type) || p.type != info_.paramTypes[k]) {
            fail(p.span, "parameter #" + std::to_string(k + 1) +
                             " type differs from the signature");
            return false;
        }
    }
    return true;
}

void FunctionLowering::buildBlockSkeleton() {
    controlNodes_.clear();
    for (const son::SNode& n : graph_.nodes) {
        if (isControlRegion(n.op) && n.id != graph_.start) {
            controlNodes_.push_back(n.id);
        }
    }
    // Entry block first (Start); the remaining regions in node-id order.
    controlNodes_.insert(controlNodes_.begin(), graph_.start);
    fn_->blocks.assign(controlNodes_.size(), MBlock{});
    for (std::size_t b = 0; b < controlNodes_.size(); ++b) {
        fn_->blocks[b].id = ir::BlockId(static_cast<std::uint32_t>(b + 1));
        blockOf_.emplace(controlNodes_[b], b);
    }
}

bool FunctionLowering::validateControlEdges() {
    for (const son::SNode& n : graph_.nodes) {
        if (carriesControl(n.op)) {
            if (!ir::valid(n.control) || blockOf_.count(n.control) == 0) {
                fail(n.span, "control-dependent node has no control-region input");
                return false;
            }
        } else if (n.op == son::SOp::Phi) {
            const son::SNode* merge = nodeAt(graph_, n.control);
            if (merge == nullptr || (merge->op != son::SOp::Region &&
                                     merge->op != son::SOp::LoopStart)) {
                fail(n.span, "Phi has no control merge (Region/LoopStart) input");
                return false;
            }
        } else if (n.op == son::SOp::IfTrue || n.op == son::SOp::IfFalse) {
            const son::SNode* branch = nodeAt(graph_, n.control);
            if (branch == nullptr || branch->op != son::SOp::If) {
                fail(n.span, "control projection has no If input");
                return false;
            }
        } else if (n.op == son::SOp::Region || n.op == son::SOp::LoopStart) {
            if (n.mergeInputs.empty()) {
                fail(n.span, "control merge has no inputs");
                return false;
            }
            for (const ir::NodeId m : n.mergeInputs) {
                if (blockOf_.count(m) == 0) {
                    fail(n.span, "control merge input is not a control-region node");
                    return false;
                }
            }
        }
    }
    return true;
}

void FunctionLowering::assignValues() {
    // One ValueId per value-producing SoN node, allocated in node-id order
    // (deterministic). Calls produce a value only for a valid non-void
    // result type. PtrOffset expansions allocate the extra byte-offset (and
    // scale) values here so the numbering stays deterministic.
    nextValue_ = 1;
    for (const son::SNode& n : graph_.nodes) {
        switch (n.op) {
            case son::SOp::Call:
                if (ir::valid(n.type) && !types_.isVoid(n.type)) {
                    valueOf_[n.id] = newValue();
                }
                break;
            case son::SOp::PtrOffset: {
                valueOf_[n.id] = newValue();
                const son::SNode* idx = n.data.size() >= 2 ? nodeAt(graph_, n.data[1]) : nullptr;
                const bool fold = idx != nullptr && idx->op == son::SOp::Const &&
                                  !types_.isFloat(idx->type);
                if (fold) {
                    ptrByteValue_[n.id] = newValue();  // folded byte-offset constant
                } else {
                    ptrScaleValue_[n.id] = newValue();  // element-size constant
                    ptrByteValue_[n.id] = newValue();   // scale-multiply result
                }
                break;
            }
            case son::SOp::MemberAddr: {
                // v0.2: the field address expands to base + constant byte
                // offset (pinned layout facts); the offset gets its own value.
                valueOf_[n.id] = newValue();
                ptrByteValue_[n.id] = newValue();
                break;
            }
            case son::SOp::Const:
            case son::SOp::Param:
            case son::SOp::GlobalAddr:
            case son::SOp::Alloca:
            case son::SOp::FnAddr:
            case son::SOp::Add:
            case son::SOp::Sub:
            case son::SOp::Mul:
            case son::SOp::Div:
            case son::SOp::Rem:
            case son::SOp::BitAnd:
            case son::SOp::BitOr:
            case son::SOp::BitXor:
            case son::SOp::Shl:
            case son::SOp::Shr:
            case son::SOp::Neg:
            case son::SOp::Not:
            case son::SOp::BitNot:
            case son::SOp::Cmp:
            case son::SOp::Cast:
            case son::SOp::PtrDiff:
            case son::SOp::Load:
            case son::SOp::Phi:
                valueOf_[n.id] = newValue();
                break;
            default:
                break;  // structure, effect, and terminator nodes: no value
        }
    }
}

bool FunctionLowering::buildParamsAndTerms() {
    // The entry block's parameters are the function's parameters (§32.3).
    for (const ir::NodeId p : paramNodes_) {
        const son::SNode& param = *nodeAt(graph_, p);
        fn_->blocks.front().params.emplace_back(valueOfNode(p), param.type);
    }
    // Every other block's parameters are the Phis of its control merge
    // (block-parameter SSA, §32.2): the join block declares one parameter
    // per Phi and each incoming edge supplies the corresponding input.
    for (std::size_t b = 0; b < controlNodes_.size(); ++b) {
        const ir::NodeId regionId = controlNodes_[b];
        const son::SNode& region = *nodeAt(graph_, regionId);
        const std::size_t preds = predecessorCount(region);
        for (const son::SNode& n : graph_.nodes) {
            if (n.op != son::SOp::Phi || n.control != regionId) {
                continue;
            }
            if (n.mergeInputs.size() != preds) {
                fail(n.span, "Phi input count does not match its control merge");
                return false;
            }
            if (!ir::valid(n.type)) {
                fail(n.span, "Phi has no valid result type");
                return false;
            }
            fn_->blocks[b].params.emplace_back(valueOfNode(n.id), n.type);
        }
    }

    // Terminators and the block successor lists.
    succ_.assign(controlNodes_.size(), {});
    for (std::size_t b = 0; b < controlNodes_.size(); ++b) {
        const ir::NodeId regionId = controlNodes_[b];
        const son::SNode& region = *nodeAt(graph_, regionId);

        std::vector<ir::NodeId> branchIds;
        std::vector<ir::NodeId> returnIds;
        for (const son::SNode& n : graph_.nodes) {
            if (n.control != regionId) {
                continue;
            }
            if (n.op == son::SOp::If) {
                branchIds.push_back(n.id);
            } else if (n.op == son::SOp::Return) {
                returnIds.push_back(n.id);
            }
        }
        if (branchIds.size() > 1) {
            fail(region.span, "control region carries more than one branch node");
            return false;
        }
        if (returnIds.size() > 1) {
            fail(region.span, "control region carries more than one return node");
            return false;
        }
        if (!branchIds.empty() && !returnIds.empty()) {
            fail(region.span, "control region carries both a branch and a return");
            return false;
        }

        MTerm term;
        if (!branchIds.empty()) {
            const son::SNode& branch = *nodeAt(graph_, branchIds.front());
            if (branch.data.empty()) {
                fail(branch.span, "branch node has no condition");
                return false;
            }
            const son::SNode* condition = nodeAt(graph_, branch.data.front());
            if (condition == nullptr || !types_.isBool(condition->type)) {
                fail(branch.span, "branch condition is not a bool value");
                return false;
            }
            const ir::ValueId cond = valueOfNode(branch.data.front());
            if (!ir::valid(cond)) {
                fail(branch.span, "branch condition does not produce a value");
                return false;
            }
            const son::SNode* trueProj = nullptr;
            const son::SNode* falseProj = nullptr;
            for (const son::SNode& n : graph_.nodes) {
                if (n.control != branch.id) {
                    continue;
                }
                if (n.op == son::SOp::IfTrue) {
                    trueProj = &n;
                } else if (n.op == son::SOp::IfFalse) {
                    falseProj = &n;
                }
            }
            if (trueProj == nullptr || falseProj == nullptr) {
                fail(branch.span,
                     "branch node does not have one IfTrue and one IfFalse projection");
                return false;
            }
            term.kind = TermKind::CondBr;
            term.cond = cond;
            term.targets.emplace_back(blockIdOf(trueProj->id), projectionArgs(*trueProj));
            term.targets.emplace_back(blockIdOf(falseProj->id), projectionArgs(*falseProj));
            term.span = spanOf(branch);
            succ_[b] = {blockIndex(trueProj->id), blockIndex(falseProj->id)};
        } else if (!returnIds.empty()) {
            const son::SNode& ret = *nodeAt(graph_, returnIds.front());
            if (ret.data.size() > 1) {
                fail(ret.span, "return carries more than one value");
                return false;
            }
            for (const ir::NodeId d : ret.data) {
                const ir::ValueId v = valueOfNode(d);
                if (!ir::valid(v)) {
                    fail(ret.span, "returned node does not produce a value");
                    return false;
                }
                term.returnValues.push_back(v);
            }
            term.kind = TermKind::Return;
            term.span = spanOf(ret);
        } else {
            // Control flows onward into the region that lists this node as a
            // merge input (join, loop entry, backedge, or break).
            const son::SNode* owner = nullptr;
            for (const son::SNode& n : graph_.nodes) {
                if (n.op != son::SOp::Region && n.op != son::SOp::LoopStart) {
                    continue;
                }
                const bool lists = std::find(n.mergeInputs.begin(), n.mergeInputs.end(),
                                            regionId) != n.mergeInputs.end();
                if (!lists) {
                    continue;
                }
                if (owner != nullptr && owner->id != n.id) {
                    fail(region.span, "control region flows into multiple control merges");
                    return false;
                }
                owner = &n;
            }
            if (owner == nullptr) {
                // No continuation exists (e.g. a graph with no returns).
                term.kind = TermKind::Unreachable;
                term.span = info_.span;
            } else {
                term.kind = TermKind::Br;
                term.targets.emplace_back(blockIdOf(owner->id), mergeEdgeArgs(*owner, regionId));
                term.span = spanOf(region);
                succ_[b] = {blockIndex(owner->id)};
            }
        }
        fn_->blocks[b].term = std::move(term);
    }
    return !failed_;
}

std::size_t FunctionLowering::predecessorCount(const son::SNode& region) const {
    switch (region.op) {
        case son::SOp::IfTrue:
        case son::SOp::IfFalse:
            return 1;  // the single edge out of the owning branch
        case son::SOp::Region:
        case son::SOp::LoopStart:
            return region.mergeInputs.size();
        case son::SOp::Start:
        default:
            return 0;  // the entry block has no ordinary predecessor (§32.3)
    }
}

std::vector<ir::ValueId> FunctionLowering::mergeEdgeArgs(const son::SNode& owner,
                                                         ir::NodeId from) {
    std::size_t j = kNoIndex;
    for (std::size_t k = 0; k < owner.mergeInputs.size(); ++k) {
        if (owner.mergeInputs[k] == from) {
            j = k;
            break;
        }
    }
    std::vector<ir::ValueId> args;
    if (j == kNoIndex) {
        fail(owner.span, "merge does not list the incoming control region");
        return args;
    }
    for (const son::SNode& n : graph_.nodes) {
        if (n.op != son::SOp::Phi || n.control != owner.id) {
            continue;
        }
        const ir::ValueId v = valueOfNode(n.mergeInputs[j]);
        if (!ir::valid(v)) {
            fail(n.span, "Phi merge input does not produce a value");
            return args;
        }
        args.push_back(v);
    }
    return args;
}

std::vector<ir::ValueId> FunctionLowering::projectionArgs(const son::SNode& projection) {
    // A projection block's single incoming edge is the branch itself; Phis
    // there (if any) read merge input 0.
    std::vector<ir::ValueId> args;
    for (const son::SNode& n : graph_.nodes) {
        if (n.op != son::SOp::Phi || n.control != projection.id) {
            continue;
        }
        const ir::ValueId v =
            valueOfNode(n.mergeInputs.empty() ? ir::NodeId::Invalid : n.mergeInputs.front());
        if (!ir::valid(v)) {
            fail(n.span, "Phi merge input does not produce a value");
            return args;
        }
        args.push_back(v);
    }
    return args;
}

bool FunctionLowering::checkReachability() {
    std::vector<bool> seen(fn_->blocks.size(), false);
    std::vector<std::size_t> work{0};
    seen[0] = true;
    while (!work.empty()) {
        const std::size_t b = work.back();
        work.pop_back();
        for (const std::size_t s : succ_[b]) {
            if (s != kNoBlock && !seen[s]) {
                seen[s] = true;
                work.push_back(s);
            }
        }
    }
    for (std::size_t b = 0; b < seen.size(); ++b) {
        if (!seen[b]) {
            fail(spanOf(*nodeAt(graph_, controlNodes_[b])),
                 "control region is unreachable in the CFG");
            return false;
        }
    }
    return true;
}

void FunctionLowering::buildUsers() {
    // Use sites of every value: data operands of all nodes plus the merge
    // inputs of Phis (Region/LoopStart/End/EffectPhi merge inputs carry
    // control or token ids, never values, and are excluded).
    for (const son::SNode& n : graph_.nodes) {
        if (n.op == son::SOp::Phi) {
            for (std::size_t k = 0; k < n.mergeInputs.size(); ++k) {
                users_[n.mergeInputs[k]].push_back(UseSite{n.id, k});
            }
        } else {
            for (const ir::NodeId d : n.data) {
                users_[d].push_back(UseSite{n.id, kNoIndex});
            }
        }
    }
}

std::size_t FunctionLowering::placeOf(ir::NodeId id) {
    const auto memo = placeOf_.find(id);
    if (memo != placeOf_.end()) {
        return memo->second;
    }
    if (placing_.count(id) != 0) {
        fail(nodeAt(graph_, id)->span, "value dependency cycle through pure nodes");
        return kNoBlock;
    }
    placing_.insert(id);
    std::vector<std::size_t> needs;
    const auto sites = users_.find(id);
    if (sites != users_.end()) {
        for (const UseSite& site : sites->second) {
            const son::SNode& user = *nodeAt(graph_, site.user);
            if (carriesControl(user.op)) {
                const std::size_t useBlock = blockIndex(user.control);
                if (useBlock == kNoBlock) {
                    fail(user.span, "user control region is not a block");
                    return kNoBlock;
                }
                needs.push_back(useBlock);
            } else if (user.op == son::SOp::Phi) {
                const son::SNode& merge = *nodeAt(graph_, user.control);
                const std::size_t edge = blockIndex(merge.mergeInputs[site.input]);
                if (edge == kNoBlock) {
                    fail(user.span, "Phi merge input is not a control-region node");
                    return kNoBlock;
                }
                needs.push_back(edge);
            } else if (isPureNode(user.op) && user.op != son::SOp::Param) {
                const std::size_t userPlace = placeOf(user.id);
                if (userPlace != kNoBlock) {
                    needs.push_back(userPlace);
                }
            }
        }
    }
    std::size_t result = kNoBlock;
    if (!needs.empty()) {
        result = needs.front();
        for (std::size_t k = 1; k < needs.size(); ++k) {
            result = dom_.lca(result, needs[k]);
        }
    }
    placing_.erase(id);
    placeOf_[id] = result;
    return result;
}

std::size_t FunctionLowering::definitionBlockOf(ir::NodeId id) const {
    const son::SNode* def = nodeAt(graph_, id);
    if (def == nullptr || valueOf_.count(id) == 0) {
        return kNoBlock;  // not a value-producing node
    }
    switch (def->op) {
        case son::SOp::Param:
            return 0;
        case son::SOp::Phi:
        case son::SOp::Load:
        case son::SOp::Call:
            return blockIndex(def->control);
        default: {
            const auto it = placeOf_.find(id);
            return it == placeOf_.end() ? kNoBlock : it->second;
        }
    }
}

bool FunctionLowering::placePureNodes() {
    buildUsers();
    for (const son::SNode& n : graph_.nodes) {
        if (isPureNode(n.op) && n.op != son::SOp::Param) {
            placeOf(n.id);
            if (failed_) {
                return false;
            }
        }
    }
    // Defensive availability audit over the final placements: every operand
    // of a live pure node must be defined in a block dominating the node's
    // schedule point (guaranteed for well-formed graphs; a violation means
    // an unresolvable graph, and the module fails).
    for (const son::SNode& n : graph_.nodes) {
        if (!isPureNode(n.op) || n.op == son::SOp::Param) {
            continue;
        }
        const auto it = placeOf_.find(n.id);
        if (it == placeOf_.end() || it->second == kNoBlock) {
            continue;  // dead: dropped
        }
        for (const ir::NodeId d : n.data) {
            const std::size_t def = definitionBlockOf(d);
            if (def == kNoBlock || !dom_.dominates(def, it->second)) {
                fail(n.span, "operand is not available at the computed schedule point");
                return false;
            }
        }
    }
    return true;
}

std::size_t FunctionLowering::assignedBlockOf(const son::SNode& n) const {
    switch (n.op) {
        case son::SOp::Load:
        case son::SOp::Store:
        case son::SOp::Call:
            return blockIndex(n.control);
        case son::SOp::Param:
            return 0;  // entry-block origin marker
        default:
            break;
    }
    const auto it = placeOf_.find(n.id);
    return it == placeOf_.end() ? kNoBlock : it->second;
}

bool FunctionLowering::nodeReady(const son::SNode& n, const std::vector<bool>& done,
                                  std::size_t block) const {
    // Wave 4 (Directive 001): dense-index form of the wave-3 pending()
    // lambda — a candidate is pending iff it is an entry of THIS block's
    // schedule that is not emitted yet. Foreign/future-block operands are
    // not in this schedule and never pending (identical semantics).
    const auto pending = [&](ir::NodeId candidate) {
        const std::uint32_t r = static_cast<std::uint32_t>(candidate);
        if (r == 0u || r >= schedBlockOfNode_.size()) {
            return false;
        }
        if (schedBlockOfNode_[r] != static_cast<std::uint32_t>(block)) {
            return false;
        }
        return !done[schedPosOfNode_[r]];
    };
    for (const ir::NodeId d : n.data) {
        if (pending(d)) {
            return false;
        }
    }
    if (isMemOp(n.op)) {
        // Store/Call (and reads of Load) must follow their token producers
        // in the block (§31.6 token flow re-derived intra-block).
        for (const son::EffectDomain domain :
             {son::EffectDomain::Mem, son::EffectDomain::Allocation,
              son::EffectDomain::External}) {
            const ir::NodeId producer = n.effectIn[static_cast<std::size_t>(domain)];
            if (producer != n.id && ir::valid(producer) && pending(producer)) {
                return false;
            }
        }
    }
    return true;
}

bool FunctionLowering::emitBlocks() {
    // Wave 4 (Directive 001): the dense sched-position index over all blocks
    // (see nodeReady): a node appears in exactly one block's schedule
    // (assignedBlockOf is unique), so the per-block fills partition the ids.
    // kNoSchedBlock marks never-scheduled / not-yet-filled nodes — a foreign
    // or future-block operand is never pending, exactly like the scan form.
    constexpr std::uint32_t kNoSchedBlock = 0xFFFFFFFFu;
    schedBlockOfNode_.assign(graph_.nodes.size() + 1u, kNoSchedBlock);
    schedPosOfNode_.assign(graph_.nodes.size() + 1u, 0u);
    for (std::size_t b = 0; b < fn_->blocks.size(); ++b) {
        // Entry block: leading Param origin markers, one per function
        // parameter, in creation order (§32.3; the HIR convention).
        if (b == 0) {
            for (const ir::NodeId p : paramNodes_) {
                const son::SNode& param = *nodeAt(graph_, p);
                MInstr op;
                op.opcode = MOpcode::Param;
                op.result = valueOfNode(p);
                op.type = param.type;
                op.span = spanOf(param);
                emitInstr(b, std::move(op));
            }
        }
        // The block's schedulable nodes, in node-id order: memory operations
        // of this control region plus pure nodes placed at this block.
        std::vector<ir::NodeId> sched;
        for (const son::SNode& n : graph_.nodes) {
            const bool instrNode = isMemOp(n.op) || (isPureNode(n.op) && n.op != son::SOp::Param);
            if (instrNode && assignedBlockOf(n) == b) {
                sched.push_back(n.id);
            }
        }
        // Fill the dense sched-position index for this block (nodeReady's
        // O(1) pending lookups; see the class declaration).
        for (std::size_t k = 0; k < sched.size(); ++k) {
            schedBlockOfNode_[static_cast<std::uint32_t>(sched[k])] =
                static_cast<std::uint32_t>(b);
            schedPosOfNode_[static_cast<std::uint32_t>(sched[k])] =
                static_cast<std::uint32_t>(k);
        }
        // Kahn scheduling with smallest-id priority: legal intra-block order
        // respecting data operands and the effect-token chain.
        std::vector<bool> done(sched.size(), false);
        std::size_t remaining = sched.size();
        while (remaining > 0) {
            std::size_t pick = sched.size();
            for (std::size_t k = 0; k < sched.size(); ++k) {
                if (!done[k] && nodeReady(*nodeAt(graph_, sched[k]), done, b)) {
                    pick = k;
                    break;
                }
            }
            if (pick == sched.size()) {
                fail(spanOf(*nodeAt(graph_, sched.front())),
                     "intra-block dependency cycle cannot be scheduled");
                return false;
            }
            if (!emitNode(b, *nodeAt(graph_, sched[pick]))) {
                return false;
            }
            done[pick] = true;
            --remaining;
        }
    }
    return true;
}

bool FunctionLowering::operandValues(const son::SNode& n, std::vector<ir::ValueId>& out) {
    for (const ir::NodeId d : n.data) {
        const ir::ValueId v = valueOfNode(d);
        if (!ir::valid(v)) {
            fail(n.span, "operand does not produce a value");
            return false;
        }
        out.push_back(v);
    }
    return true;
}

bool FunctionLowering::emitNode(std::size_t b, const son::SNode& n) {
    switch (n.op) {
        case son::SOp::Const: {
            if (!ir::valid(n.type) || types_.isVoid(n.type)) {
                fail(n.span, "constant has no valid type");
                return false;
            }
            MInstr op;
            op.opcode = MOpcode::Const;
            op.result = valueOfNode(n.id);
            op.type = n.type;
            op.intImm = n.intImm;
            op.floatImm = n.floatImm;
            op.span = spanOf(n);
            emitInstr(b, std::move(op));
            return true;
        }
        case son::SOp::GlobalAddr: {
            if (!ir::valid(n.symbol) || !types_.isPointer(n.type)) {
                fail(n.span, "global address node lacks a symbol or pointer type");
                return false;
            }
            MInstr op;
            op.opcode = MOpcode::GlobalRef;
            op.result = valueOfNode(n.id);
            op.type = n.type;
            op.symbol = n.symbol;
            op.span = spanOf(n);
            emitInstr(b, std::move(op));
            return true;
        }
        case son::SOp::Alloca: {
            if (!types_.isPointer(n.type) || !ir::valid(types_.info(n.type).pointee)) {
                fail(n.span, "alloca type is not a pointer to a valid type");
                return false;
            }
            MInstr op;
            op.opcode = MOpcode::Alloca;
            op.result = valueOfNode(n.id);
            op.type = n.type;
            op.span = spanOf(n);
            emitInstr(b, std::move(op));
            return true;
        }
        case son::SOp::FnAddr: {
            // v0.3 §16.10: constant-like pure value (code identity).
            if (!ir::valid(n.callee) ||
                findFuncInfo(analysis_, n.callee) == nullptr) {
                fail(n.span, "function address callee has no semantic record");
                return false;
            }
            if (!types_.isFnPtr(n.type)) {
                fail(n.span,
                     "function address type is not a function-pointer type");
                return false;
            }
            MInstr op;
            op.opcode = MOpcode::FnAddr;
            op.result = valueOfNode(n.id);
            op.type = n.type;
            op.callee = n.callee;
            op.span = spanOf(n);
            emitInstr(b, std::move(op));
            return true;
        }
        case son::SOp::Load: {
            if (n.data.size() != 1) {
                fail(n.span, "load does not have exactly one address operand");
                return false;
            }
            if (!ir::valid(n.type) || types_.isVoid(n.type)) {
                fail(n.span, "load has no valid result type");
                return false;
            }
            std::vector<ir::ValueId> operands;
            if (!operandValues(n, operands)) {
                return false;
            }
            MInstr op;
            op.opcode = MOpcode::Load;
            op.result = valueOfNode(n.id);
            op.operands = std::move(operands);
            op.type = n.type;
            const std::uint32_t size = pinnedScalarSize(types_, n.type);
            op.accessSize = n.accessSize != 0 ? n.accessSize : size;
            op.accessAlign = n.accessAlign != 0 ? n.accessAlign : size;
            op.span = spanOf(n);
            emitInstr(b, std::move(op));
            return true;
        }
        case son::SOp::Store: {
            if (n.data.size() != 2) {
                fail(n.span, "store does not have address and value operands");
                return false;
            }
            const son::SNode& stored = *nodeAt(graph_, n.data[1]);
            if (!ir::valid(stored.type) || types_.isVoid(stored.type)) {
                fail(n.span, "stored value has no valid type");
                return false;
            }
            std::vector<ir::ValueId> operands;
            if (!operandValues(n, operands)) {
                return false;
            }
            MInstr op;
            op.opcode = MOpcode::Store;
            op.operands = std::move(operands);
            op.type = stored.type;
            const std::uint32_t size = pinnedScalarSize(types_, stored.type);
            op.accessSize = n.accessSize != 0 ? n.accessSize : size;
            op.accessAlign = n.accessAlign != 0 ? n.accessAlign : size;
            op.span = spanOf(n);
            emitInstr(b, std::move(op));
            return true;
        }
        case son::SOp::Call: {
            if (!ir::valid(n.callee)) {
                // Indirect call (v0.3, §16.10): data[0] is the function-
                // pointer target; the remaining data edges are the
                // arguments. Type/arity checks run against the target's
                // fn-ptr signature; effect scheduling is the direct path
                // (control block + the SoN token chains via nodeReady).
                if (n.data.empty()) {
                    fail(n.span, "indirect call has no target operand");
                    return false;
                }
                const son::SNode* targetNode = nodeAt(graph_, n.data[0]);
                if (targetNode == nullptr ||
                    !types_.isFnPtr(targetNode->type)) {
                    fail(n.span,
                         "indirect call target is not a function-pointer value");
                    return false;
                }
                const std::vector<ir::TypeId> params =
                    types_.fnPtrParams(targetNode->type);
                if (n.data.size() != params.size() + 1) {
                    fail(n.span,
                         "indirect call argument count does not match the "
                         "target signature");
                    return false;
                }
                for (std::size_t k = 1; k < n.data.size(); ++k) {
                    const son::SNode& arg = *nodeAt(graph_, n.data[k]);
                    if (!ir::valid(arg.type) || arg.type != params[k - 1]) {
                        fail(n.span,
                             "indirect call argument type does not match "
                             "the target signature");
                        return false;
                    }
                }
                std::vector<ir::ValueId> operands;
                if (!operandValues(n, operands)) {
                    return false;
                }
                MInstr op;
                op.opcode = MOpcode::Call;
                op.result = valueOfNode(n.id);  // Invalid for void/absent results
                op.operands = std::move(operands);
                op.type = n.type;  // the call's semantic result type
                op.callee = ir::FunctionId::Invalid;
                op.span = spanOf(n);
                emitInstr(b, std::move(op));
                return true;
            }
            const semantic::FuncInfo* callee = findFuncInfo(analysis_, n.callee);
            if (!ir::valid(n.callee) || callee == nullptr) {
                fail(n.span, "call callee has no semantic record");
                return false;
            }
            if (n.data.size() != callee->paramTypes.size()) {
                fail(n.span, "call argument count does not match the callee signature");
                return false;
            }
            for (std::size_t k = 0; k < n.data.size(); ++k) {
                const son::SNode& arg = *nodeAt(graph_, n.data[k]);
                if (!ir::valid(arg.type) || arg.type != callee->paramTypes[k]) {
                    fail(n.span, "call argument type does not match the parameter type");
                    return false;
                }
            }
            std::vector<ir::ValueId> operands;
            if (!operandValues(n, operands)) {
                return false;
            }
            MInstr op;
            op.opcode = MOpcode::Call;
            op.result = valueOfNode(n.id);  // Invalid for void/absent results
            op.operands = std::move(operands);
            op.type = n.type;
            op.callee = n.callee;
            op.span = spanOf(n);
            emitInstr(b, std::move(op));
            return true;
        }
        case son::SOp::Cmp: {
            if (n.data.size() != 2) {
                fail(n.span, "comparison does not have two operands");
                return false;
            }
            if (n.cmpKind > static_cast<std::uint8_t>(CmpKind::Ge)) {
                fail(n.span, "comparison kind is out of range");
                return false;
            }
            std::vector<ir::ValueId> operands;
            if (!operandValues(n, operands)) {
                return false;
            }
            MInstr op;
            op.opcode = MOpcode::Cmp;
            op.result = valueOfNode(n.id);
            op.operands = std::move(operands);
            op.type = types_.prim(ir::PrimKind::Bool);  // result type is bool
            op.cmpKind = static_cast<CmpKind>(n.cmpKind);
            op.span = spanOf(n);
            emitInstr(b, std::move(op));
            return true;
        }
        case son::SOp::Cast: {
            if (n.data.size() != 1) {
                fail(n.span, "cast does not have one operand");
                return false;
            }
            if (!ir::valid(n.type) || types_.isVoid(n.type)) {
                fail(n.span, "cast has no valid result type");
                return false;
            }
            if (n.castConvKind >
                static_cast<std::uint8_t>(ConvKind::ArrayToPointer)) {
                fail(n.span, "conversion kind is out of range");
                return false;
            }
            std::vector<ir::ValueId> operands;
            if (!operandValues(n, operands)) {
                return false;
            }
            MInstr op;
            op.opcode = MOpcode::Cast;
            op.result = valueOfNode(n.id);
            op.operands = std::move(operands);
            op.type = n.type;
            op.castConvKind = n.castConvKind;
            op.span = spanOf(n);
            emitInstr(b, std::move(op));
            return true;
        }
        case son::SOp::PtrDiff: {
            if (n.data.size() != 2) {
                fail(n.span, "pointer difference does not have two operands");
                return false;
            }
            std::vector<ir::ValueId> operands;
            if (!operandValues(n, operands)) {
                return false;
            }
            MInstr op;
            op.opcode = MOpcode::PtrDiff;
            op.result = valueOfNode(n.id);
            op.operands = std::move(operands);
            op.type = types_.prim(ir::PrimKind::I64);  // documented result type
            op.span = spanOf(n);
            emitInstr(b, std::move(op));
            return true;
        }
        case son::SOp::Add:
        case son::SOp::Sub:
        case son::SOp::Mul:
        case son::SOp::Div:
        case son::SOp::Rem:
        case son::SOp::BitAnd:
        case son::SOp::BitOr:
        case son::SOp::BitXor:
        case son::SOp::Shl:
        case son::SOp::Shr:
        case son::SOp::Neg:
        case son::SOp::Not:
        case son::SOp::BitNot: {
            const bool unary = n.op == son::SOp::Neg || n.op == son::SOp::Not ||
                               n.op == son::SOp::BitNot;
            if (n.data.size() != (unary ? 1u : 2u)) {
                fail(n.span, "arithmetic node has the wrong operand count");
                return false;
            }
            if (!ir::valid(n.type) || types_.isVoid(n.type)) {
                fail(n.span, "arithmetic node has no valid type");
                return false;
            }
            std::vector<ir::ValueId> operands;
            if (!operandValues(n, operands)) {
                return false;
            }
            MInstr op;
            // §32.7: the wrap vocabulary states a wraparound precondition
            // only integral arithmetic has; float arithmetic (the semantic
            // layer allows float operands) takes the plain non-wrap opcodes
            // so the opcode never lies about overflow semantics.
            const bool floatArithmetic = types_.isFloat(n.type);
            switch (n.op) {
                case son::SOp::Add:
                    op.opcode = floatArithmetic ? MOpcode::Add : MOpcode::AddWrap;
                    break;
                case son::SOp::Sub:
                    op.opcode = floatArithmetic ? MOpcode::Sub : MOpcode::SubWrap;
                    break;
                case son::SOp::Mul:
                    op.opcode = floatArithmetic ? MOpcode::Mul : MOpcode::MulWrap;
                    break;
                case son::SOp::Div: op.opcode = MOpcode::Div; break;
                case son::SOp::Rem: op.opcode = MOpcode::Rem; break;
                case son::SOp::BitAnd: op.opcode = MOpcode::BitAnd; break;
                case son::SOp::BitOr: op.opcode = MOpcode::BitOr; break;
                case son::SOp::BitXor: op.opcode = MOpcode::BitXor; break;
                case son::SOp::Shl: op.opcode = MOpcode::ShlWrap; break;
                case son::SOp::Shr: op.opcode = MOpcode::ShrWrap; break;
                case son::SOp::Neg:
                    op.opcode = floatArithmetic ? MOpcode::Neg : MOpcode::NegWrap;
                    break;
                case son::SOp::Not: op.opcode = MOpcode::Not; break;
                case son::SOp::BitNot: op.opcode = MOpcode::BitNot; break;
                default: return false;  // unreachable: op filtered above
            }
            op.result = valueOfNode(n.id);
            op.operands = std::move(operands);
            op.type = n.type;
            op.span = spanOf(n);
            emitInstr(b, std::move(op));
            return true;
        }
        case son::SOp::PtrOffset:
            return emitPtrOffset(b, n);
        case son::SOp::MemberAddr:
            return emitMemberAddr(b, n);
        default:
            // Structure/effect/terminator nodes are never scheduled here.
            fail(n.span, "node cannot be scheduled into a basic block");
            return false;
    }
}

bool FunctionLowering::emitPtrOffset(std::size_t b, const son::SNode& n) {
    if (n.data.size() != 2) {
        fail(n.span, "pointer offset does not have base and index operands");
        return false;
    }
    const ir::TypeRecord& record = types_.info(n.type);
    if (!types_.isPointer(n.type) || !ir::valid(record.pointee) ||
        types_.isVoid(record.pointee)) {
        fail(n.span, "pointer offset type is not a pointer to a complete type");
        return false;
    }
    // Element size by the pinned layout facts: scalars by their size,
    // composites by their full aggregate size (§4.4 complete object type).
    const std::uint32_t element = pinnedTypeSize(types_, record.pointee);
    if (element == 0) {
        fail(n.span, "pointer offset element size is unknown for the reference profile");
        return false;
    }
    const son::SNode* index = nodeAt(graph_, n.data[1]);
    if (index == nullptr || !ir::valid(index->type) || !types_.isIntegral(index->type)) {
        fail(n.span, "pointer offset index is not an integer value");
        return false;
    }
    const ir::ValueId base = valueOfNode(n.data[0]);
    if (!ir::valid(base)) {
        fail(n.span, "pointer offset base does not produce a value");
        return false;
    }
    const source::SourceSpan span = spanOf(n);
    const bool fold = index->op == son::SOp::Const;  // integral is validated
    if (fold) {
        // Constant index: the byte offset folds into one constant. The
        // product is checked: index->intImm * element can leave the int64
        // range for large constants, and a signed multiply there would be
        // UB; on overflow the lowering fails with the pointer-offset
        // overflow (an unrepresentable byte displacement).
        std::int64_t byteOffset = 0;
        if (!mulInt64Checked(index->intImm, static_cast<std::int64_t>(element),
                             byteOffset)) {
            fail(span, "pointer offset byte displacement overflows int64");
            return false;
        }
        MInstr constant;
        constant.opcode = MOpcode::Const;
        constant.result = ptrByteValue_.at(n.id);
        constant.type = index->type;
        constant.intImm = byteOffset;
        constant.span = span;
        emitInstr(b, std::move(constant));
    } else {
        // Variable index: multiply by an emitted element-size constant.
        MInstr scale;
        scale.opcode = MOpcode::Const;
        scale.result = ptrScaleValue_.at(n.id);
        scale.type = index->type;
        scale.intImm = static_cast<std::int64_t>(element);
        scale.span = span;
        emitInstr(b, std::move(scale));

        const ir::ValueId indexValue = valueOfNode(n.data[1]);
        if (!ir::valid(indexValue)) {
            fail(n.span, "pointer offset index does not produce a value");
            return false;
        }
        MInstr multiply;
        multiply.opcode = MOpcode::MulWrap;
        multiply.result = ptrByteValue_.at(n.id);
        multiply.operands = {indexValue, ptrScaleValue_.at(n.id)};
        multiply.type = index->type;
        multiply.span = span;
        emitInstr(b, std::move(multiply));
    }
    MInstr offset;
    offset.opcode = MOpcode::PtrAddByte;
    offset.result = valueOfNode(n.id);
    offset.operands = {base, ptrByteValue_.at(n.id)};
    offset.type = n.type;
    offset.span = span;
    emitInstr(b, std::move(offset));
    return true;
}

bool FunctionLowering::emitMemberAddr(std::size_t b, const son::SNode& n) {
    // v0.2 field address: base + pinned constant byte offset (§4.3; the
    // offsets are the §36.3-36.5 layout facts of the reference profile).
    if (n.data.size() != 1) {
        fail(n.span, "member address does not have one base operand");
        return false;
    }
    const son::SNode* baseNode = nodeAt(graph_, n.data[0]);
    if (baseNode == nullptr || !types_.isPointer(baseNode->type)) {
        fail(n.span, "member address base is not a pointer value");
        return false;
    }
    const ir::TypeId composite = types_.info(baseNode->type).pointee;
    if (!types_.isStruct(composite) && !types_.isUnion(composite)) {
        fail(n.span, "member address base does not point to a struct or union");
        return false;
    }
    const ir::TypeRecord& record = types_.info(composite);
    if (n.intImm < 0 ||
        n.intImm >= static_cast<std::int64_t>(record.members.size())) {
        fail(n.span, "member address index is out of range");
        return false;
    }
    const std::uint32_t offsetBytes =
        pinnedMemberOffset(types_, composite, n.intImm);
    const ir::ValueId base = valueOfNode(n.data[0]);
    if (!ir::valid(base)) {
        fail(n.span, "member address base does not produce a value");
        return false;
    }
    const source::SourceSpan span = spanOf(n);
    MInstr constant;
    constant.opcode = MOpcode::Const;
    constant.result = ptrByteValue_.at(n.id);
    constant.type = types_.prim(ir::PrimKind::I64);
    constant.intImm = static_cast<std::int64_t>(offsetBytes);
    constant.span = span;
    emitInstr(b, std::move(constant));
    MInstr offsetInstr;
    offsetInstr.opcode = MOpcode::PtrAddByte;
    offsetInstr.result = valueOfNode(n.id);
    offsetInstr.operands = {base, ptrByteValue_.at(n.id)};
    offsetInstr.type = n.type;
    offsetInstr.span = span;
    emitInstr(b, std::move(offsetInstr));
    return true;
}

}  // namespace

// ---------------------------------------------------------------------------
// Public entry points.
// ---------------------------------------------------------------------------

[[nodiscard]] std::unique_ptr<MModule> lowerToMIR(const son::SoNModule& son,
                                                 const semantic::AnalysisResult& analysis,
                                                 ir::TypeTable& types,
                                                 diag::DiagnosticEngine& diags) {
    auto out = std::make_unique<MModule>();
    out->globals = son.globals;
    out->stringData = son.stringData;  // v0.2 string-literal data
    bool failed = false;
    for (const auto& [id, graph] : son.functions) {
        // Names/types/spans come from the semantic record (the SoN module
        // carries only FunctionId + graph).
        const semantic::FuncInfo* info = findFuncInfo(analysis, id);
        if (info == nullptr) {
            diag::Diagnostic d;
            d.severity = diag::Severity::Error;
            d.code = diag::DiagCode::IrLoweringError;
            d.message = "mir lowering: function " + std::to_string(raw(id)) +
                        " graph has no semantic record";
            diags.report(std::move(d));
            failed = true;
            continue;
        }
        out->functions.emplace_back();
        FunctionLowering lowering(graph, *info, analysis, types, diags);
        if (!lowering.run(out->functions.back())) {
            failed = true;
        }
    }
    if (failed) {
        return nullptr;
    }
    return out;
}

namespace {

// ---------------------------------------------------------------------------
// Dump helpers (§28.6, §32.15 style).
// ---------------------------------------------------------------------------

std::string renderValues(const std::vector<ir::ValueId>& values) {
    std::string out;
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i != 0) {
            out += ", ";
        }
        out += valueName(values[i]);
    }
    return out;
}

std::size_t blockIndexOf(const MFunction& fn, ir::BlockId id) {
    for (std::size_t b = 0; b < fn.blocks.size(); ++b) {
        if (fn.blocks[b].id == id) {
            return b;
        }
    }
    return kNoBlock;
}

std::string renderTarget(const MTerm& term, const MFunction& fn, std::size_t which) {
    if (which >= term.targets.size()) {
        return "<missing>";
    }
    const auto& [target, args] = term.targets[which];
    const std::size_t index = blockIndexOf(fn, target);
    std::string label = index == kNoBlock ? "b" + std::to_string(raw(target))
                                          : blockLabel(index);
    if (args.empty()) {
        return label;
    }
    return label + "(" + renderValues(args) + ")";
}

// Scalar results use the typed-mnemonic prefix (`i32.add.wrap`); pointer
// results have no valid mnemonic prefix and render the type as a suffix
// (the hir.cpp dump convention carried forward).
std::string renderInstr(const MInstr& op, const MModule& module, const ir::TypeTable& types) {
    const bool hasResult = ir::valid(op.result);
    const bool scalar = ir::valid(op.type) && (types.isIntegral(op.type) ||
                                               types.isBool(op.type) ||
                                               types.isFloat(op.type));
    const std::string lhs = hasResult ? valueName(op.result) + " = " : "";
    std::string line;
    switch (op.opcode) {
        case MOpcode::Const: {
            std::string value;
            if (types.isBool(op.type)) {
                value = op.intImm != 0 ? "true" : "false";
            } else if (types.isFloat(op.type)) {
                value = formatDouble(op.floatImm);
            } else {
                value = std::to_string(op.intImm);
            }
            line = lhs + (scalar ? types.toString(op.type) + ".const " : "const ") + value;
            break;
        }
        case MOpcode::Param: {
            line = lhs + (scalar ? types.toString(op.type) + ".param" : "param");
            break;
        }
        case MOpcode::GlobalRef: {
            line = lhs + "globalref " + symbolName(op.symbol);
            break;
        }
        case MOpcode::Alloca: {
            line = lhs + "alloca";
            break;
        }
        case MOpcode::Load: {
            line = lhs + (scalar ? types.toString(op.type) + ".load " : "load ") +
                   renderValues(op.operands);
            break;
        }
        case MOpcode::Store: {
            line = (scalar ? types.toString(op.type) + ".store " : "store ") +
                   renderValues(op.operands);
            if (!scalar) {
                line += " : " + types.toString(op.type);
            }
            return line;
        }
        case MOpcode::Cmp: {
            line = lhs + "bool.cmp." + std::string(cmpName(op.cmpKind)) + " " +
                   renderValues(op.operands);
            break;
        }
        case MOpcode::Cast: {
            line = lhs + (scalar ? types.toString(op.type) + ".cast " : "cast ") +
                   renderValues(op.operands) + " <" +
                   std::string(convName(static_cast<ConvKind>(op.castConvKind))) + ">";
            break;
        }
        case MOpcode::FnAddr: {
            // v0.3: the callee in the function-name position, GlobalRef-style;
            // the rendering matches the HIR dump's FnAddr convention.
            line = lhs + "fnaddr " + functionName(module, op.callee);
            break;
        }
        case MOpcode::Call: {
            // v0.3 indirect form (§16.10): callee Invalid, operands[0] is the
            // target function-pointer value, and it renders inside the
            // argument list ("call @<indirect>(%target, args...)") — the HIR
            // dump's convention carried forward.
            line = lhs +
                   (hasResult && scalar ? types.toString(op.type) + ".call "
                                       : "call ") +
                   (ir::valid(op.callee) ? functionName(module, op.callee)
                                         : "@<indirect>") +
                   "(" + renderValues(op.operands) + ")";
            break;
        }
        case MOpcode::PtrAddByte: {
            line = lhs + "ptr.add.byte " + renderValues(op.operands);
            break;
        }
        default: {
            // Arithmetic: typed mnemonic with the wrapping suffixes (§32.7).
            line = lhs;
            if (hasResult && scalar) {
                line += types.toString(op.type) + ".";
            }
            line += std::string(mOpName(op.opcode)) + " " + renderValues(op.operands);
            break;
        }
    }
    if (hasResult && !scalar) {
        line += " : " + types.toString(op.type);
    }
    return line;
}

std::string renderTerm(const MTerm& term, const MFunction& fn) {
    switch (term.kind) {
        case TermKind::Br:
            return "br " + renderTarget(term, fn, 0);
        case TermKind::CondBr:
            return "condbr " + valueName(term.cond) + ", " + renderTarget(term, fn, 0) + ", " +
                   renderTarget(term, fn, 1);
        case TermKind::Return:
            if (term.returnValues.empty()) {
                return "return";
            }
            return "return " + renderValues(term.returnValues);
        case TermKind::Unreachable:
            return "unreachable";
    }
    return "?";
}

// ---------------------------------------------------------------------------
// Verifier (§28.5, §32.14). Pure observer; collects ALL findings.
// ---------------------------------------------------------------------------

struct Finding {
    std::string owner;
    std::string object;
    std::string invariant;
    source::SourceSpan span;
};

struct DefSite {
    std::size_t block{0};
    std::size_t index{0};      // instruction index; parameters use kNoIndex
    bool isParam{false};       // block parameter: defined at block entry
    ir::TypeId type{ir::TypeId::Invalid};
};
using DefMap = std::unordered_map<std::uint32_t, DefSite>;

bool operandCountOk(MOpcode op, std::size_t count) {
    switch (op) {
        case MOpcode::Const:
        case MOpcode::Param:
        case MOpcode::GlobalRef:
        case MOpcode::Alloca:
        case MOpcode::FnAddr:
            return count == 0;
        case MOpcode::Add:
        case MOpcode::Sub:
        case MOpcode::Mul:
        case MOpcode::AddWrap:
        case MOpcode::SubWrap:
        case MOpcode::MulWrap:
        case MOpcode::Div:
        case MOpcode::Rem:
        case MOpcode::BitAnd:
        case MOpcode::BitOr:
        case MOpcode::BitXor:
        case MOpcode::ShlWrap:
        case MOpcode::ShrWrap:
        case MOpcode::Cmp:
        case MOpcode::PtrAddByte:
        case MOpcode::PtrDiff:
        case MOpcode::Store:
            return count == 2;
        case MOpcode::Neg:
        case MOpcode::NegWrap:
        case MOpcode::Not:
        case MOpcode::BitNot:
        case MOpcode::Cast:
        case MOpcode::PtrToInt:
        case MOpcode::IntToPtr:
        case MOpcode::Load:
            return count == 1;
        case MOpcode::Call:
            return true;  // checked against the callee signature
    }
    return false;
}

class MirChecker {
public:
    MirChecker(const MModule& module, const ir::TypeTable& types,
               const semantic::AnalysisResult& analysis)
        : module_(module), types_(types), analysis_(analysis) {}

    void runModule() {
        // Module-level invariants: unique function identities and globals.
        std::unordered_set<std::uint32_t> functionIds;
        for (const MFunction& fn : module_.functions) {
            const std::string owner = "func @" + fn.name;
            if (!ir::valid(fn.function)) {
                add("module", owner, "function has no valid FunctionId", fn.span);
            } else if (!functionIds.insert(raw(fn.function)).second) {
                add("module", owner,
                    "duplicate function id " + std::to_string(raw(fn.function)), fn.span);
            }
            if (fn.name.empty()) {
                add("module", owner, "function has no name", fn.span);
            }
            if (!ir::valid(fn.returnType)) {
                add(owner, "func", "function has no valid return type", fn.span);
            }
            for (const ir::TypeId t : fn.paramTypes) {
                if (!ir::valid(t)) {
                    add(owner, "func", "parameter type has no valid TypeId", fn.span);
                }
            }
            runFunction(fn);
        }
        std::unordered_set<std::uint32_t> globalSymbols;
        for (const auto& [symbol, type] : module_.globals) {
            const std::string object = "global " + symbolName(symbol);
            if (!ir::valid(symbol)) {
                add("module", object, "global has no valid SymbolId", source::SourceSpan{});
                continue;
            }
            if (!globalSymbols.insert(raw(symbol)).second) {
                add("module", object,
                    "duplicate global symbol " + std::to_string(raw(symbol)),
                    source::SourceSpan{});
            }
            if (!ir::valid(type)) {
                add("module", object, "global has no valid TypeId", source::SourceSpan{});
            }
        }
    }

    std::vector<Finding> take() { return std::move(findings_); }

private:
    void add(const std::string& owner, const std::string& object, const std::string& invariant,
             source::SourceSpan span) {
        findings_.push_back(Finding{owner, object, invariant, span});
    }

    // Checks one value use at instruction `index` of block `block` (the
    // terminator passes index == instrs.size(), i.e. after every
    // instruction). Returns the definition type, Invalid when unknown.
    ir::TypeId checkUse(const std::string& owner, const DefMap& defs, const DomTree& dom,
                        std::size_t block, std::size_t index, ir::ValueId v,
                        const std::string& object, const std::string& what,
                        source::SourceSpan span) {
        if (!ir::valid(v)) {
            add(owner, object, what + " is not a valid ValueId", span);
            return ir::TypeId::Invalid;
        }
        const auto it = defs.find(raw(v));
        if (it == defs.end()) {
            add(owner, object,
                what + " use of " + valueName(v) + " has no SSA definition (stale value id)",
                span);
            return ir::TypeId::Invalid;
        }
        const DefSite& def = it->second;
        // §32.14 dominance: block parameters are defined at block entry;
        // uses in unreachable blocks are vacuously satisfied (the block is
        // already reported as having no predecessors).
        if (dom.reachable(block)) {
            if (def.block == block) {
                if (!def.isParam && def.index >= index) {
                    add(owner, object,
                        "use of " + valueName(v) + " is not dominated by its definition",
                        span);
                }
            } else if (!dom.dominates(def.block, block)) {
                add(owner, object,
                    "use of " + valueName(v) + " is not dominated by its definition", span);
            }
        }
        return def.type;
    }

    void checkMemoryAttrs(const std::string& owner, const std::string& object,
                          const MInstr& instr) {
        if (!ir::valid(instr.type) || types_.isVoid(instr.type)) {
            add(owner, object, "memory access type is invalid or void", instr.span);
        }
        if (instr.accessSize == 0) {
            add(owner, object, "memory operation records no byte size", instr.span);
        }
        if (instr.accessAlign == 0) {
            add(owner, object, "memory operation records no alignment", instr.span);
        } else if ((instr.accessAlign & (instr.accessAlign - 1)) != 0) {
            add(owner, object, "memory alignment is not a power of two", instr.span);
        }
        // Scalar accesses must record the pinned reference-profile size and
        // alignment of their type (§32.8).
        const std::uint32_t pinned =
            ir::valid(instr.type) ? pinnedScalarSize(types_, instr.type) : 0;
        if (pinned != 0) {
            if (instr.accessSize != 0 && instr.accessSize != pinned) {
                add(owner, object,
                    "recorded byte size does not match the scalar type of the access",
                    instr.span);
            }
            if (instr.accessAlign != 0 && instr.accessAlign != pinned) {
                add(owner, object,
                    "recorded alignment does not match the scalar type of the access",
                    instr.span);
            }
        }
    }

    // §32.7 operand-kind rules: the *.wrap family states a wraparound
    // precondition and the bitwise/shift ops state bitwise semantics, so
    // their result and operand types must be integral; the plain float
    // family (Add/Sub/Mul/Neg) is float arithmetic, which has no wraparound
    // precondition; Not is logical negation and requires bool. Div/Rem mix
    // integral trapping with IEEE float semantics and carry no kind rule.
    // A violation is a finding: the opcode's stated semantics would be
    // false (a wrap opcode over float types, or float arithmetic stated as
    // wrapping).
    void checkOperandKinds(const std::string& owner, const std::string& object,
                           const MInstr& instr,
                           const std::vector<ir::TypeId>& operandTypes) {
        enum class Required { Integral, Float, Bool };
        Required required;
        switch (instr.opcode) {
            case MOpcode::AddWrap:
            case MOpcode::SubWrap:
            case MOpcode::MulWrap:
            case MOpcode::NegWrap:
            case MOpcode::ShlWrap:
            case MOpcode::ShrWrap:
            case MOpcode::BitAnd:
            case MOpcode::BitOr:
            case MOpcode::BitXor:
            case MOpcode::BitNot:
                required = Required::Integral;
                break;
            case MOpcode::Add:
            case MOpcode::Sub:
            case MOpcode::Mul:
            case MOpcode::Neg:
                required = Required::Float;
                break;
            case MOpcode::Not:
                required = Required::Bool;
                break;
            default:
                return;  // Div/Rem: no pinned kind rule
        }
        const auto satisfies = [&](ir::TypeId t) {
            switch (required) {
                case Required::Integral: return types_.isIntegral(t);
                case Required::Float: return types_.isFloat(t);
                case Required::Bool: return types_.isBool(t);
            }
            return false;
        };
        const std::string want = required == Required::Integral ? "an integer"
                                : required == Required::Float ? "a float"
                                                               : "bool";
        if (ir::valid(instr.type) && !satisfies(instr.type)) {
            add(owner, object,
                std::string(mOpName(instr.opcode)) + " result type is not " + want,
                instr.span);
        }
        for (const ir::TypeId t : operandTypes) {
            if (ir::valid(t) && !satisfies(t)) {
                add(owner, object, "operand type is not " + want, instr.span);
            }
        }
    }

    void runFunction(const MFunction& fn) {
        const std::string owner = "func @" + fn.name;
        if (fn.blocks.empty()) {
            add(owner, "func", "function has no entry block", fn.span);
            return;
        }
        // Block ids valid and unique; blocks[0] is the entry (§32.3).
        std::unordered_map<std::uint32_t, std::size_t> blockIndex;
        for (std::size_t b = 0; b < fn.blocks.size(); ++b) {
            const MBlock& block = fn.blocks[b];
            const std::string object = "block " + blockLabel(b);
            if (!ir::valid(block.id)) {
                add(owner, object, "block has no valid BlockId", block.term.span);
                continue;
            }
            if (!blockIndex.emplace(raw(block.id), b).second) {
                add(owner, object,
                    "duplicate BlockId " + std::to_string(raw(block.id)), block.term.span);
            }
        }

        // Signature shape: the entry block's parameters are the function's
        // parameters (§32.3).
        const MBlock& entry = fn.blocks.front();
        if (entry.params.size() != fn.paramTypes.size()) {
            add(owner, "entry",
                "entry block parameter count does not match the function signature",
                fn.span);
        } else {
            for (std::size_t i = 0; i < entry.params.size(); ++i) {
                if (entry.params[i].second != fn.paramTypes[i]) {
                    add(owner, "param " + valueName(entry.params[i].first),
                        "entry block parameter type does not match the signature", fn.span);
                }
            }
        }

        // SSA definitions: block parameters + instruction results, exactly
        // one per ValueId (§32.14). Entry-block Param ops are origin markers
        // (§32.3), not definitions; they are checked below against the
        // entry parameters.
        DefMap defs;
        const auto define = [&](ir::ValueId value, ir::TypeId type, std::size_t block,
                                std::size_t index, bool isParam, const std::string& object,
                                source::SourceSpan span) {
            if (!ir::valid(value)) {
                add(owner, object, "definition has no valid ValueId", span);
                return;
            }
            if (!defs.emplace(raw(value), DefSite{block, index, isParam, type}).second) {
                add(owner, object,
                    "value " + valueName(value) + " defined more than once (SSA violation)",
                    span);
            }
            if (!ir::valid(type)) {
                add(owner, object, "definition has no valid TypeId", span);
            }
        };
        for (std::size_t b = 0; b < fn.blocks.size(); ++b) {
            const MBlock& block = fn.blocks[b];
            for (const auto& [value, type] : block.params) {
                define(value, type, b, kNoIndex, true, "block param", block.term.span);
            }
            for (std::size_t i = 0; i < block.instrs.size(); ++i) {
                const MInstr& instr = block.instrs[i];
                if (ir::valid(instr.result) && !(instr.opcode == MOpcode::Param && b == 0)) {
                    define(instr.result, instr.type, b, i, false,
                           "op " + std::string(mOpName(instr.opcode)), instr.span);
                }
            }
        }

        // Param origin markers: leading entry-block ops, one per parameter,
        // in order (the HIR convention).
        bool sawNonParam = false;
        std::size_t paramMarkers = 0;
        for (const MInstr& instr : entry.instrs) {
            if (instr.opcode != MOpcode::Param) {
                sawNonParam = true;
                continue;
            }
            if (sawNonParam) {
                add(owner, "op param",
                    "Param marker is not a leading entry-block operation", instr.span);
                continue;
            }
            if (paramMarkers >= entry.params.size()) {
                add(owner, "op param", "more Param markers than entry block parameters",
                    instr.span);
            } else if (instr.result != entry.params[paramMarkers].first ||
                       instr.type != entry.params[paramMarkers].second) {
                add(owner, "op param", "Param marker does not match the declared parameter",
                    instr.span);
            }
            ++paramMarkers;
        }
        if (paramMarkers != entry.params.size()) {
            add(owner, "entry", "entry block parameters and Param markers disagree", fn.span);
        }
        for (std::size_t b = 1; b < fn.blocks.size(); ++b) {
            for (const MInstr& instr : fn.blocks[b].instrs) {
                if (instr.opcode == MOpcode::Param) {
                    add(owner, "op param", "Param marker outside the entry block", instr.span);
                }
            }
        }

        // Pass A: term shape, target resolution, edge-argument counts and
        // types; builds the CFG used for the dominators.
        std::vector<std::vector<std::size_t>> succ(fn.blocks.size());
        for (std::size_t b = 0; b < fn.blocks.size(); ++b) {
            const MBlock& block = fn.blocks[b];
            const MTerm& term = block.term;
            const std::string object = "term " + std::string(termName(term.kind));
            if (!term.span.valid()) {
                add(owner, object, "terminator has no source provenance", source::SourceSpan{});
            }
            switch (term.kind) {
                case TermKind::Br:
                    if (term.targets.size() != 1) {
                        add(owner, object, "br does not have exactly one target", term.span);
                    }
                    if (ir::valid(term.cond)) {
                        add(owner, object, "br carries a condition", term.span);
                    }
                    break;
                case TermKind::CondBr:
                    if (term.targets.size() != 2) {
                        add(owner, object, "condbr does not have exactly two targets",
                            term.span);
                    }
                    break;
                case TermKind::Return: {
                    const bool voidReturn = types_.isVoid(fn.returnType);
                    if (voidReturn && !term.returnValues.empty()) {
                        add(owner, object, "void function returns a value", term.span);
                    }
                    if (!voidReturn && term.returnValues.size() != 1) {
                        add(owner, object,
                            "non-void function must return exactly one value", term.span);
                    }
                    if (!term.targets.empty()) {
                        add(owner, object, "return carries branch targets", term.span);
                    }
                    break;
                }
                case TermKind::Unreachable:
                    if (!term.targets.empty() || ir::valid(term.cond) ||
                        !term.returnValues.empty()) {
                        add(owner, object, "unreachable carries control or values", term.span);
                    }
                    break;
            }
            for (const auto& [target, args] : term.targets) {
                const auto it = blockIndex.find(raw(target));
                if (it == blockIndex.end()) {
                    add(owner, object,
                        "branch target b" + std::to_string(raw(target)) +
                            " does not exist",
                        term.span);
                    continue;
                }
                const std::size_t t = it->second;
                if (t == 0) {
                    add(owner, object, "entry block has a predecessor", term.span);
                }
                succ[b].push_back(t);
                const MBlock& dest = fn.blocks[t];
                if (args.size() != dest.params.size()) {
                    add(owner, object,
                        "edge to " + blockLabel(t) + " supplies " +
                            std::to_string(args.size()) +
                            " arguments, the block requires " +
                            std::to_string(dest.params.size()),
                        term.span);
                    continue;
                }
                for (std::size_t k = 0; k < args.size(); ++k) {
                    const auto def = defs.find(raw(args[k]));
                    const ir::TypeId argType =
                        def == defs.end() ? ir::TypeId::Invalid : def->second.type;
                    if (!ir::valid(args[k])) {
                        add(owner, object,
                            "edge argument #" + std::to_string(k + 1) +
                                " is not a valid ValueId",
                            term.span);
                    } else if (def == defs.end()) {
                        add(owner, object,
                            "edge argument " + valueName(args[k]) +
                                " has no SSA definition (stale value id)",
                            term.span);
                    } else if (argType != dest.params[k].second) {
                        add(owner, object,
                            "edge argument type does not match the block parameter type",
                            term.span);
                    }
                }
            }
        }
        // CFG pred/succ consistency: every non-entry block has predecessors
        // (§32.3: every reachable block has one or more).
        std::vector<std::size_t> predCount(fn.blocks.size(), 0);
        for (const std::vector<std::size_t>& targets : succ) {
            for (const std::size_t t : targets) {
                ++predCount[t];
            }
        }
        for (std::size_t b = 1; b < fn.blocks.size(); ++b) {
            if (predCount[b] == 0) {
                add(owner, "block " + blockLabel(b),
                    "block has no predecessors (unreachable from the entry)",
                    fn.blocks[b].term.span);
            }
        }

        DomTree dom;
        dom.build(succ);
        // §32.14 reachability: the predCount check above catches dangling
        // blocks, not disconnected cycles (a self-contained loop has
        // predecessors but no path from the entry); the dominator tree's
        // reachability flags every block the entry cannot reach.
        for (std::size_t b = 0; b < fn.blocks.size(); ++b) {
            if (!dom.reachable(b)) {
                add(owner, "block " + blockLabel(b),
                    "block " + blockLabel(b) + " is unreachable",
                    fn.blocks[b].term.span);
            }
        }

        // Pass B: dominance and per-opcode checks.
        for (std::size_t b = 0; b < fn.blocks.size(); ++b) {
            const MBlock& block = fn.blocks[b];
            const std::size_t end = block.instrs.size();  // terminator position
            for (std::size_t i = 0; i < block.instrs.size(); ++i) {
                const MInstr& instr = block.instrs[i];
                const std::string object =
                    "op " + std::string(mOpName(instr.opcode)) +
                    (ir::valid(instr.result) ? " " + valueName(instr.result) : "");
                if (!instr.span.valid()) {
                    add(owner, object, "instruction has no source provenance",
                        source::SourceSpan{});
                }
                if (!operandCountOk(instr.opcode, instr.operands.size())) {
                    add(owner, object, "instruction has the wrong operand count", instr.span);
                }
                std::vector<ir::TypeId> operandTypes;
                for (std::size_t k = 0; k < instr.operands.size(); ++k) {
                    operandTypes.push_back(checkUse(owner, defs, dom, b, i, instr.operands[k],
                                                   object,
                                                   "operand #" + std::to_string(k + 1),
                                                   instr.span));
                }
                switch (instr.opcode) {
                    case MOpcode::Const:
                        if (!ir::valid(instr.type) || types_.isVoid(instr.type)) {
                            add(owner, object, "constant type is invalid or void", instr.span);
                        }
                        break;
                    case MOpcode::Param:
                        break;  // origin marker, checked against the parameters
                    case MOpcode::GlobalRef: {
                        const std::pair<ir::SymbolId, ir::TypeId>* global = nullptr;
                        for (const auto& g : module_.globals) {
                            if (g.first == instr.symbol) {
                                global = &g;
                                break;
                            }
                        }
                        if (!ir::valid(instr.symbol) || global == nullptr) {
                            add(owner, object,
                                "global reference does not resolve in the module global table",
                                instr.span);
                        } else if (types_.isPointer(instr.type) &&
                                   types_.info(instr.type).pointee != global->second) {
                            add(owner, object,
                                "global reference type does not match the global's type",
                                instr.span);
                        }
                        if (!types_.isPointer(instr.type)) {
                            add(owner, object, "global reference type is not a pointer",
                                instr.span);
                        }
                        break;
                    }
                    case MOpcode::Alloca:
                        if (!types_.isPointer(instr.type) ||
                            !ir::valid(types_.info(instr.type).pointee)) {
                            add(owner, object,
                                "alloca type is not a pointer to a valid type", instr.span);
                        }
                        break;
                    case MOpcode::Load:
                        checkMemoryAttrs(owner, object, instr);
                        if (operandTypes.size() >= 1 && ir::valid(operandTypes[0]) &&
                            !types_.isPointer(operandTypes[0])) {
                            add(owner, object, "load address is not a pointer value",
                                instr.span);
                        }
                        // §32.8: the access type must equal the address
                        // pointee, with distinct unwrapped on both sides (the
                        // recorded v0.3 distinct-representation equivalence).
                        if (operandTypes.size() >= 1 && ir::valid(operandTypes[0]) &&
                            types_.isPointer(operandTypes[0]) && ir::valid(instr.type)) {
                            const ir::TypeId pointee =
                                types_.info(operandTypes[0]).pointee;
                            if (ir::valid(pointee) &&
                                types_.unwrapDistinct(pointee) !=
                                    types_.unwrapDistinct(instr.type)) {
                                add(owner, object,
                                    "load access type does not match the address pointee",
                                    instr.span);
                            }
                        }
                        break;
                    case MOpcode::Store:
                        checkMemoryAttrs(owner, object, instr);
                        if (ir::valid(instr.result)) {
                            add(owner, object, "store produces a result", instr.span);
                        }
                        if (operandTypes.size() >= 1 && ir::valid(operandTypes[0]) &&
                            !types_.isPointer(operandTypes[0])) {
                            add(owner, object, "store address is not a pointer value",
                                instr.span);
                        }
                        if (operandTypes.size() >= 2 && ir::valid(operandTypes[1]) &&
                            ir::valid(instr.type) && operandTypes[1] != instr.type) {
                            add(owner, object,
                                "stored value type does not match the store type", instr.span);
                        }
                        // §32.8: the access type must equal the address
                        // pointee, with distinct unwrapped on both sides (the
                        // recorded v0.3 distinct-representation equivalence).
                        if (operandTypes.size() >= 1 && ir::valid(operandTypes[0]) &&
                            types_.isPointer(operandTypes[0]) && ir::valid(instr.type)) {
                            const ir::TypeId pointee =
                                types_.info(operandTypes[0]).pointee;
                            if (ir::valid(pointee) &&
                                types_.unwrapDistinct(pointee) !=
                                    types_.unwrapDistinct(instr.type)) {
                                add(owner, object,
                                    "store access type does not match the address pointee",
                                    instr.span);
                            }
                        }
                        break;
                    case MOpcode::Cmp:
                        if (!types_.isBool(instr.type)) {
                            add(owner, object, "comparison result type is not bool",
                                instr.span);
                        }
                        if (operandTypes.size() >= 2 && ir::valid(operandTypes[0]) &&
                            ir::valid(operandTypes[1]) && operandTypes[0] != operandTypes[1]) {
                            add(owner, object, "comparison operand types differ", instr.span);
                        }
                        break;
                    case MOpcode::Cast:
                        if (instr.castConvKind >
                            static_cast<std::uint8_t>(ConvKind::ArrayToPointer)) {
                            add(owner, object, "unknown conversion kind", instr.span);
                        }
                        if (static_cast<ConvKind>(instr.castConvKind) ==
                            ConvKind::ArrayToPointer) {
                            // v0.2 §4.4: pointer-to-array -> element pointer.
                            if (instr.operands.size() == 1) {
                                if (operandTypes.size() == 1 &&
                                    ir::valid(operandTypes[0]) &&
                                    types_.isPointer(operandTypes[0]) &&
                                    types_.isPointer(instr.type) &&
                                    (!types_.isArray(types_.info(operandTypes[0]).pointee) ||
                                     types_.info(instr.type).pointee !=
                                         types_.info(
                                             types_.info(operandTypes[0]).pointee)
                                             .elem)) {
                                    add(owner, object,
                                        "array decay does not produce an element pointer",
                                        instr.span);
                                }
                            } else {
                                add(owner, object,
                                    "array decay does not take one operand", instr.span);
                            }
                        }
                        if (!ir::valid(instr.type) || types_.isVoid(instr.type)) {
                            add(owner, object, "cast has no valid result type", instr.span);
                        }
                        break;
                    case MOpcode::Add:
                    case MOpcode::Sub:
                    case MOpcode::Mul:
                    case MOpcode::Neg:
                    case MOpcode::AddWrap:
                    case MOpcode::SubWrap:
                    case MOpcode::MulWrap:
                    case MOpcode::Div:
                    case MOpcode::Rem:
                    case MOpcode::BitAnd:
                    case MOpcode::BitOr:
                    case MOpcode::BitXor:
                    case MOpcode::ShlWrap:
                    case MOpcode::ShrWrap:
                    case MOpcode::NegWrap:
                    case MOpcode::Not:
                    case MOpcode::BitNot:
                        if (!ir::valid(instr.type) || types_.isVoid(instr.type)) {
                            add(owner, object, "operation has no valid type", instr.span);
                        }
                        for (const ir::TypeId t : operandTypes) {
                            if (ir::valid(t) && ir::valid(instr.type) && t != instr.type) {
                                add(owner, object,
                                    "operand type does not match the operation type",
                                    instr.span);
                            }
                        }
                        checkOperandKinds(owner, object, instr, operandTypes);
                        break;
                    case MOpcode::PtrAddByte:
                        if (operandTypes.size() >= 1 && ir::valid(operandTypes[0]) &&
                            !types_.isPointer(operandTypes[0])) {
                            add(owner, object,
                                "byte pointer arithmetic base is not a pointer", instr.span);
                        }
                        if (operandTypes.size() >= 2 && ir::valid(operandTypes[1]) &&
                            !types_.isIntegral(operandTypes[1])) {
                            add(owner, object,
                                "byte pointer arithmetic offset is not an integer",
                                instr.span);
                        }
                        if (!types_.isPointer(instr.type)) {
                            add(owner, object,
                                "byte pointer arithmetic result is not a pointer",
                                instr.span);
                        }
                        break;
                    case MOpcode::PtrDiff:
                        for (std::size_t k = 0; k < operandTypes.size() && k < 2; ++k) {
                            if (ir::valid(operandTypes[k]) &&
                                !types_.isPointer(operandTypes[k])) {
                                add(owner, object,
                                    "pointer difference operand is not a pointer",
                                    instr.span);
                            }
                        }
                        if (instr.type != types_.prim(ir::PrimKind::I64)) {
                            add(owner, object,
                                "pointer difference result type is not i64", instr.span);
                        }
                        break;
                    case MOpcode::PtrToInt:
                        if (operandTypes.size() >= 1 && ir::valid(operandTypes[0]) &&
                            !types_.isPointer(operandTypes[0])) {
                            add(owner, object, "pointer-to-integer operand is not a pointer",
                                instr.span);
                        }
                        if (!types_.isIntegral(instr.type)) {
                            add(owner, object,
                                "pointer-to-integer result type is not an integer",
                                instr.span);
                        }
                        break;
                    case MOpcode::IntToPtr:
                        if (operandTypes.size() >= 1 && ir::valid(operandTypes[0]) &&
                            !types_.isIntegral(operandTypes[0])) {
                            add(owner, object,
                                "integer-to-pointer operand is not an integer", instr.span);
                        }
                        if (!types_.isPointer(instr.type)) {
                            add(owner, object,
                                "integer-to-pointer result type is not a pointer",
                                instr.span);
                        }
                        break;
                    case MOpcode::FnAddr: {
                        // v0.3 §16.10: callee must resolve and the result must
                        // be the function-pointer type of its signature.
                        const semantic::FuncInfo* callee =
                            findFuncInfo(analysis_, instr.callee);
                        if (!ir::valid(instr.callee) || callee == nullptr) {
                            add(owner, object,
                                "function address callee has no semantic record",
                                instr.span);
                            break;
                        }
                        if (!types_.isFnPtr(instr.type)) {
                            add(owner, object,
                                "function address type is not a function-pointer "
                                "type",
                                instr.span);
                            break;
                        }
                        if (types_.fnPtrReturn(instr.type) != callee->returnType ||
                            types_.fnPtrParams(instr.type) != callee->paramTypes) {
                            add(owner, object,
                                "function address signature does not match the callee",
                                instr.span);
                        }
                        break;
                    }
                    case MOpcode::Call: {
                        if (!ir::valid(instr.callee)) {
                            // Indirect call (v0.3, §16.10): operands[0] is the
                            // function-pointer target (its definition's result
                            // type is in operandTypes[0]); the remaining
                            // operands are the arguments.
                            if (instr.operands.empty() || operandTypes.empty() ||
                                !ir::valid(operandTypes[0]) ||
                                !types_.isFnPtr(operandTypes[0])) {
                                add(owner, object,
                                    "indirect call target is not a function-pointer "
                                    "value",
                                    instr.span);
                                break;
                            }
                            const std::vector<ir::TypeId> params =
                                types_.fnPtrParams(operandTypes[0]);
                            if (instr.operands.size() != params.size() + 1) {
                                add(owner, object,
                                    "indirect call argument count does not match "
                                    "the target signature",
                                    instr.span);
                                break;
                            }
                            for (std::size_t k = 1; k < instr.operands.size(); ++k) {
                                if (ir::valid(operandTypes[k]) &&
                                    operandTypes[k] != params[k - 1]) {
                                    add(owner, object,
                                        "indirect call argument type does not "
                                        "match the target signature",
                                        instr.span);
                                }
                            }
                            const ir::TypeId targetReturn =
                                types_.fnPtrReturn(operandTypes[0]);
                            if (ir::valid(instr.result)) {
                                if (types_.isVoid(targetReturn)) {
                                    add(owner, object,
                                        "void indirect call produces a result",
                                        instr.span);
                                } else if (ir::valid(instr.type) &&
                                           instr.type != targetReturn) {
                                    add(owner, object,
                                        "call result type does not match the target "
                                        "return type",
                                        instr.span);
                                }
                            }
                            break;
                        }
                        const semantic::FuncInfo* callee =
                            findFuncInfo(analysis_, instr.callee);
                        if (!ir::valid(instr.callee) || callee == nullptr) {
                            add(owner, object, "call callee has no semantic record", instr.span);
                            break;
                        }
                        if (instr.operands.size() != callee->paramTypes.size()) {
                            add(owner, object,
                                "call argument count does not match the callee signature",
                                instr.span);
                            break;
                        }
                        for (std::size_t k = 0; k < instr.operands.size(); ++k) {
                            if (ir::valid(operandTypes[k]) &&
                                operandTypes[k] != callee->paramTypes[k]) {
                                add(owner, object,
                                    "call argument type does not match the parameter type",
                                    instr.span);
                            }
                        }
                        if (ir::valid(instr.result)) {
                            if (types_.isVoid(callee->returnType)) {
                                add(owner, object, "void callee call produces a result",
                                    instr.span);
                            } else if (ir::valid(instr.type) &&
                                       instr.type != callee->returnType) {
                                add(owner, object,
                                    "call result type does not match the callee return type",
                                    instr.span);
                            }
                        }
                        break;
                    }
                }
            }

            // Terminator uses: dominance of the condition, returned values,
            // and edge arguments at the end of the source block.
            const MTerm& term = block.term;
            const std::string object = "term " + std::string(termName(term.kind));
            if (term.kind == TermKind::CondBr) {
                const ir::TypeId condType =
                    checkUse(owner, defs, dom, b, end, term.cond, object, "condition",
                             term.span);
                if (ir::valid(condType) && !types_.isBool(condType)) {
                    add(owner, object, "condbr condition type is not bool", term.span);
                }
            }
            if (term.kind == TermKind::Return) {
                for (std::size_t k = 0; k < term.returnValues.size(); ++k) {
                    const ir::TypeId t =
                        checkUse(owner, defs, dom, b, end, term.returnValues[k], object,
                                 "returned value", term.span);
                    if (ir::valid(t) && ir::valid(fn.returnType) && t != fn.returnType) {
                        add(owner, object,
                            "returned value type does not match the function return type",
                            term.span);
                    }
                }
            }
            for (const auto& [target, args] : term.targets) {
                const auto it = blockIndex.find(raw(target));
                if (it == blockIndex.end()) {
                    continue;  // already reported
                }
                for (std::size_t k = 0; k < args.size(); ++k) {
                    checkUse(owner, defs, dom, b, end, args[k], object,
                             "edge argument #" + std::to_string(k + 1), term.span);
                }
            }
        }
    }

    const MModule& module_;
    const ir::TypeTable& types_;
    const semantic::AnalysisResult& analysis_;
    std::vector<Finding> findings_;
};

}  // namespace

[[nodiscard]] std::string dump(const MModule& module, const ir::TypeTable& types) {
    // Deterministic form (§28.6/§32.15): globals first, then functions in
    // module order, blocks in index order, instructions in order.
    std::string out;
    out.reserve(64 * (module.functions.size() + module.globals.size() + 8));
    for (const auto& [symbol, type] : module.globals) {
        out += "global " + symbolName(symbol) + " : " + types.toString(type) + "\n";
    }
    for (const auto& [symbol, bytes] : module.stringData) {
        out += "str " + symbolName(symbol) + " = " +
               frontend::debugEscapeBytes(bytes) + "\n";
    }
    for (const MFunction& fn : module.functions) {
        out += "func @" + fn.name + "(";
        if (!fn.blocks.empty()) {
            for (std::size_t i = 0; i < fn.blocks.front().params.size(); ++i) {
                if (i != 0) {
                    out += ", ";
                }
                const auto& [value, type] = fn.blocks.front().params[i];
                out += types.toString(type) + " " + valueName(value);
            }
        }
        out += ") -> " + types.toString(fn.returnType) + " {\n";
        for (std::size_t b = 0; b < fn.blocks.size(); ++b) {
            const MBlock& block = fn.blocks[b];
            out += blockLabel(b);
            if (b != 0 && !block.params.empty()) {
                out += "(";
                for (std::size_t i = 0; i < block.params.size(); ++i) {
                    if (i != 0) {
                        out += ", ";
                    }
                    const auto& [value, type] = block.params[i];
                    out += valueName(value) + ": " + types.toString(type);
                }
                out += ")";
            }
            out += ":\n";
            for (const MInstr& instr : block.instrs) {
                out += "    " + renderInstr(instr, module, types) + "\n";
            }
            out += "    " + renderTerm(block.term, fn) + "\n";
        }
        out += "}\n";
    }
    return out;
}

[[nodiscard]] VerificationResult verify(const MModule& module, const ir::TypeTable& types,
                                         const semantic::AnalysisResult& analysis) {
    MirChecker checker(module, types, analysis);
    checker.runModule();
    std::vector<Finding> findings = checker.take();
    if (findings.empty()) {
        return VerificationResult{true, ""};
    }
    std::string reason;
    for (std::size_t i = 0; i < findings.size(); ++i) {
        if (i != 0) {
            reason += '\n';
        }
        reason += findings[i].owner + ": " + findings[i].object + ": " +
                  findings[i].invariant;
    }
    return VerificationResult{false, reason};
}

[[nodiscard]] VerificationResult verifyPassTransition(const son::SoNModule& input,
                                                       const MModule& output) {
    // §28.5 pass-transition check: every function graph of the input has an
    // MFunction (by FunctionId) with matching parameter shape and return
    // types, the globals survive with their declared types, and the v0.3
    // FnAddr / indirect-call inventory survives (below). The entry point has
    // no AnalysisResult parameter, so the parameter/return checks run
    // against the input graph's Param and Return nodes.
    std::vector<std::string> findings;

    for (const auto& [id, graph] : input.functions) {
        const MFunction* found = nullptr;
        for (const MFunction& fn : output.functions) {
            if (fn.function == id) {
                found = &fn;
                break;
            }
        }
        if (found == nullptr) {
            findings.push_back("module: function " + std::to_string(raw(id)) +
                               " of the input has no function in the output");
            continue;
        }
        const std::string name = "func @" + found->name;
        std::size_t params = 0;
        for (const son::SNode& n : graph.nodes) {
            if (n.op == son::SOp::Param) {
                ++params;
            }
        }
        if (params != found->paramTypes.size()) {
            findings.push_back(name + ": input has " + std::to_string(params) +
                              " parameters, output has " +
                              std::to_string(found->paramTypes.size()));
        }
        std::size_t k = 0;
        for (const son::SNode& n : graph.nodes) {
            if (n.op != son::SOp::Param) {
                continue;
            }
            if (k < found->paramTypes.size() && ir::valid(n.type) &&
                n.type != found->paramTypes[k]) {
                findings.push_back(name + ": parameter #" + std::to_string(k + 1) +
                                  " type differs between input and output");
            }
            ++k;
        }
        if (found->blocks.empty()) {
            findings.push_back(name + ": output function has no blocks");
        }
        if (!ir::valid(found->returnType)) {
            findings.push_back(name + ": output function has no valid return type");
        }
        for (const son::SNode& n : graph.nodes) {
            if (n.op != son::SOp::Return || n.data.empty()) {
                continue;
            }
            const son::SNode* value = nodeAt(graph, n.data.front());
            if (value != nullptr && ir::valid(value->type) && ir::valid(found->returnType) &&
                value->type != found->returnType) {
                findings.push_back(name +
                                  ": returned value type differs between input and output");
            }
        }
        // v0.3 pass-transition (§28.5): indirect calls survive one-to-one.
        // An indirect Call is effectful (control edge plus the conservative
        // Mem/Allocation/External tokens of §31.8), so any legal schedule
        // (§27.6) materializes each input indirect call exactly once and
        // fabricates none — the counts must be equal. FnAddr is pure, and
        // the recorded placement convention drops dead pure nodes, so only
        // containment is invariant here: every output FnAddr instruction
        // must have a same-callee input FnAddr node (no fabrication, no
        // duplication); dropping dead input FnAddr nodes is legal.
        std::map<ir::FunctionId, std::size_t> fnAddrIn;
        std::size_t indirectIn = 0;
        for (const son::SNode& n : graph.nodes) {
            if (n.op == son::SOp::FnAddr && ir::valid(n.callee)) {
                ++fnAddrIn[n.callee];
            } else if (n.op == son::SOp::Call && !ir::valid(n.callee)) {
                ++indirectIn;
            }
        }
        std::map<ir::FunctionId, std::size_t> fnAddrOut;
        std::size_t indirectOut = 0;
        for (const MBlock& block : found->blocks) {
            for (const MInstr& instr : block.instrs) {
                if (instr.opcode == MOpcode::FnAddr && ir::valid(instr.callee)) {
                    ++fnAddrOut[instr.callee];
                } else if (instr.opcode == MOpcode::Call && !ir::valid(instr.callee)) {
                    ++indirectOut;
                }
            }
        }
        if (indirectIn != indirectOut) {
            findings.push_back(name + ": input has " + std::to_string(indirectIn) +
                              " indirect calls, the output has " +
                              std::to_string(indirectOut));
        }
        for (const auto& [callee, count] : fnAddrOut) {
            const auto inCount = fnAddrIn.find(callee);
            if (inCount == fnAddrIn.end() || inCount->second < count) {
                findings.push_back(name + ": function " + std::to_string(raw(callee)) +
                                  " has more FnAddr instructions in the output than "
                                  "FnAddr nodes in the input");
            }
        }
    }

    for (const auto& [symbol, type] : input.globals) {
        const std::pair<ir::SymbolId, ir::TypeId>* found = nullptr;
        for (const auto& g : output.globals) {
            if (g.first == symbol) {
                found = &g;
                break;
            }
        }
        if (found == nullptr) {
            findings.push_back("module: global " + std::to_string(raw(symbol)) +
                               " of the input has no global in the output");
        } else if (found->second != type) {
            findings.push_back("global " + std::to_string(raw(symbol)) +
                               ": type differs between input and output");
        }
    }

    // v0.2 stringData survival: the output carries the input's string
    // literals with the same symbols, byte content, and order (the module
    // contract), compared entry-for-entry because the order is part of it.
    if (input.stringData.size() != output.stringData.size()) {
        findings.push_back("module: input has " +
                           std::to_string(input.stringData.size()) +
                           " string entries, the output has " +
                           std::to_string(output.stringData.size()));
    }
    const std::size_t strings =
        std::min(input.stringData.size(), output.stringData.size());
    for (std::size_t i = 0; i < strings; ++i) {
        const auto& [inSymbol, inBytes] = input.stringData[i];
        const auto& [outSymbol, outBytes] = output.stringData[i];
        if (inSymbol != outSymbol) {
            findings.push_back("module: string entry #" + std::to_string(i + 1) +
                               " symbol differs between input and output");
        } else if (inBytes != outBytes) {
            findings.push_back("module: string " + std::to_string(raw(inSymbol)) +
                               " bytes differ between input and output");
        }
    }

    // Reverse direction (the SoN transition's fabrication check): an
    // output function or global no input declares is fabricated, not lowered.
    for (const MFunction& fn : output.functions) {
        bool found = false;
        for (const auto& [id, graph] : input.functions) {
            if (id == fn.function) {
                found = true;
                break;
            }
        }
        if (!found) {
            findings.push_back("module: output function " +
                               std::to_string(raw(fn.function)) +
                               " has no function in the input");
        }
    }

    for (const auto& entry : output.globals) {
        bool found = false;
        for (const auto& [symbol, type] : input.globals) {
            if (symbol == entry.first) {
                found = true;
                break;
            }
        }
        if (!found) {
            findings.push_back("module: output global " +
                               std::to_string(raw(entry.first)) +
                               " has no global in the input");
        }
    }

    if (findings.empty()) {
        return VerificationResult{true, ""};
    }
    std::string reason;
    for (std::size_t i = 0; i < findings.size(); ++i) {
        if (i != 0) {
            reason += '\n';
        }
        reason += findings[i];
    }
    return VerificationResult{false, reason};
}

}  // namespace infinity::ir::mir
