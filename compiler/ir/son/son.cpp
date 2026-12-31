// SoN implementation: HIR -> SoN lowering, deterministic dump, verifier.
// Contract basis: INFINITY Design Document v0.4 §8.1/§31 (stage 3). The
// lowering converts HIR's structured regions into the dependency-oriented
// graph (§27.6): structured control becomes graph control (If with
// IfTrue/IfFalse projections, Region/LoopStart control merges), and HIR's
// per-operation effect summaries become typed effect-token edges (§31.5/
// §31.6: a read depends on the current memory-state token without advancing
// it; a write consumes and produces; merges are explicit; loops carry
// loop-carried EffectPhi nodes). The dump implements §28.6 in the §32.15
// style; the verifier implements §28.5 and the §31.14 invariants.
// IC23-PX Edition 5.2 §8/§12/§15 apply (see file header of son.hpp).
//
// Representation conventions implemented here (tracked contract son.hpp plus
// docs/decisions.md wave-1 rows "SoN Alloca op", "SoN effect-domain set",
// "SoN control/merge conventions", "Reference-profile scalar size table";
// recorded in the same ledger discipline as hir.cpp's wave-1 notes):
//   * NodeId values are 1-based: SGraph.nodes[i].id == i+1. The Start node
//     is the first node (initial control and initial token producer of the
//     in-use domains) and the End node the last (mergeInputs collects every
//     Return). Exactly one of each per graph.
//   * The effect domains in use are Mem, Allocation, External. Calls
//     conservatively consume and advance all three (§31.8; docs/decisions.md
//     "SoN effect-domain set" row). Load reads the Mem token without
//     advancing it; Store consumes and produces Mem.
//   * Alloca is a pure data computation producing the slot address; the
//     Load/Store on that address carry the Mem-domain tokens (§31.7: the
//     address computation is not a memory effect).
//   * v0.3 (§16.10): FnAddr is a pure data computation of code identity,
//     scheduled exactly like GlobalAddr — callee set, fn-ptr result type,
//     no control edge and no effect-token edges. An indirect call leaves
//     callee Invalid, passes the target value as data[0] ahead of the
//     arguments, and follows the direct form's §31.8 conservative
//     consume+advance of Mem/Allocation/External.
//   * v0.3 (§16.8): distinct-typed values flow with their own TypeId;
//     storage-size queries unwrap to the representation (layout = the
//     representation's layout; identity does not unwrap).
//   * Cycles exist only through LoopStart/Phi/EffectPhi merge inputs, which
//     may reference later- or self-created nodes (loop backedges); every
//     other edge references an earlier-created node.
//   * A hir.loop whose HIR carries a second region (the for-step latch)
//     lowers to: latch Region merge over [body fall-through, continue
//     controls] (reused directly when a single input reaches it, the
//     statement-join convention), the step ops under that control, and the
//     latch exit as the loop's single backedge (LoopStart merge input and
//     EffectPhi backedge token). The step therefore runs exactly once per
//     iteration on both the fall-through and every continue path, and never
//     on break/return exits. A while loop keeps the direct backedges
//     (continue points plus the natural body fall-through).
//   * Reconciliation note (tracked contract, recorded for the ledger): the
//     conventions list Phi among the "pure data nodes with control Invalid",
//     while the value-producing-if rule states "Phi: control = the join
//     Region". The operational rule is followed: the short-circuit Phi
//     carries control = its join Region (the CFG consumer downstream needs
//     the tie); the verifier treats Phi as a merge node whose control, when
//     present, must point at a control producer.
#include "compiler/ir/son/son.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace infinity::ir::son {

namespace {

using hir::HInstr;
using hir::HOpcode;
using hir::HRegion;
using hir::TermKind;

// ---------------------------------------------------------------------------
// Shared helpers.
// ---------------------------------------------------------------------------

constexpr std::size_t kDomainCount =
    static_cast<std::size_t>(EffectDomain::DomainCount);

// The effect domains in use in v0.1 (docs/decisions.md "SoN effect-domain
// set" row); Start issues the initial token of each.
constexpr EffectDomain kInUseDomains[3] = {
    EffectDomain::Mem, EffectDomain::Allocation, EffectDomain::External,
};

constexpr std::size_t ix(EffectDomain domain) noexcept {
    return static_cast<std::size_t>(domain);
}

constexpr bool inUseIndex(std::size_t domainIndex) noexcept {
    return domainIndex == ix(EffectDomain::Mem) ||
           domainIndex == ix(EffectDomain::Allocation) ||
           domainIndex == ix(EffectDomain::External);
}

// Raw integer views of the typed ids (rendering only; ids remain opaque
// elsewhere). Same convention as the LogicalIR/HIR implementations.
constexpr std::uint32_t raw(ir::NodeId id) noexcept {
    return static_cast<std::uint32_t>(id);
}
constexpr std::uint32_t raw(ir::SymbolId id) noexcept {
    return static_cast<std::uint32_t>(id);
}
constexpr std::uint32_t raw(ir::FunctionId id) noexcept {
    return static_cast<std::uint32_t>(id);
}

// Local stand-in for AnalysisResult::findFunction (that member function
// lives in compiler/semantic/semantic.cpp, a separate deliverable; scanning
// the public functions vector here keeps this translation unit standalone
// and returns the same records, mirroring hir.cpp's pattern).
const semantic::FuncInfo* findFuncInfo(const semantic::AnalysisResult& analysis,
                                       ir::FunctionId id) {
    for (const semantic::FuncInfo& fn : analysis.functions) {
        if (fn.id == id) {
            return &fn;
        }
    }
    return nullptr;
}

// Reference-profile scalar size/alignment facts (docs/decisions.md
// "Reference-profile scalar size table" row; identical to
// TargetMachine::sizeOfScalar for the x86_64-sysv-elf reference profile).
// This is pinned profile data, not host data (Design §27.3 rule 3). A zero
// size marks an unsizable type (void or unresolved).
struct ScalarLayout {
    std::uint32_t size;
    std::uint32_t align;
};

ScalarLayout scalarLayoutOf(const ir::TypeTable& types, ir::TypeId type) {
    // v0.3 §16.8: a distinct type's layout is its representation's layout
    // (storage size unwraps; type identity does not — the frozen v0.3
    // shared-semantics decision in the wave-1 briefing).
    if (types.isDistinct(type)) {
        return scalarLayoutOf(types, types.unwrapDistinct(type));
    }
    if (types.isPointer(type)) {
        return ScalarLayout{8, 8};
    }
    switch (types.info(type).prim) {
        case ir::PrimKind::Bool:
        case ir::PrimKind::I8:
        case ir::PrimKind::U8:
            return ScalarLayout{1, 1};
        case ir::PrimKind::I16:
        case ir::PrimKind::U16:
            return ScalarLayout{2, 2};
        case ir::PrimKind::I32:
        case ir::PrimKind::U32:
        case ir::PrimKind::F32:
            return ScalarLayout{4, 4};
        case ir::PrimKind::I64:
        case ir::PrimKind::U64:
        case ir::PrimKind::F64:
        case ir::PrimKind::Size:
        case ir::PrimKind::Uintptr:
            return ScalarLayout{8, 8};
        case ir::PrimKind::Void:
            break;
    }
    return ScalarLayout{0, 0};
}

// Deterministic double rendering (round-trippable %.17g, C locale default).
std::string formatDouble(double value) {
    char buffer[40];
    const int written = std::snprintf(buffer, sizeof(buffer), "%.17g", value);
    if (written <= 0) {
        return "0";
    }
    return std::string(buffer, static_cast<std::size_t>(written));
}

std::string_view opName(SOp op) noexcept {
    switch (op) {
        case SOp::Start: return "start";
        case SOp::End: return "end";
        case SOp::Region: return "region";
        case SOp::If: return "if";
        case SOp::IfTrue: return "iftrue";
        case SOp::IfFalse: return "iffalse";
        case SOp::LoopStart: return "loopstart";
        case SOp::Const: return "const";
        case SOp::Param: return "param";
        case SOp::GlobalAddr: return "globaladdr";
        case SOp::Alloca: return "alloca";
        case SOp::Add: return "add";
        case SOp::Sub: return "sub";
        case SOp::Mul: return "mul";
        case SOp::Div: return "div";
        case SOp::Rem: return "rem";
        case SOp::BitAnd: return "bitand";
        case SOp::BitOr: return "bitor";
        case SOp::BitXor: return "bitxor";
        case SOp::Shl: return "shl";
        case SOp::Shr: return "shr";
        case SOp::Neg: return "neg";
        case SOp::Not: return "not";
        case SOp::BitNot: return "bitnot";
        case SOp::Cmp: return "cmp";
        case SOp::Cast: return "cast";
        case SOp::PtrOffset: return "ptroffset";
        case SOp::MemberAddr: return "memberaddr";
        case SOp::FnAddr: return "fnaddr";
        case SOp::PtrDiff: return "ptrdiff";
        case SOp::Phi: return "phi";
        case SOp::Load: return "load";
        case SOp::Store: return "store";
        case SOp::Call: return "call";
        case SOp::EffectPhi: return "effectphi";
        case SOp::Return: return "return";
    }
    return "?";
}

std::string_view cmpKindName(hir::CmpKind kind) noexcept {
    switch (kind) {
        case hir::CmpKind::Eq: return "eq";
        case hir::CmpKind::Ne: return "ne";
        case hir::CmpKind::Lt: return "lt";
        case hir::CmpKind::Le: return "le";
        case hir::CmpKind::Gt: return "gt";
        case hir::CmpKind::Ge: return "ge";
    }
    return "?";
}

std::string_view convKindName(semantic::ConvKind kind) noexcept {
    switch (kind) {
        case semantic::ConvKind::Identity: return "Identity";
        case semantic::ConvKind::LiteralAdapt: return "LiteralAdapt";
        case semantic::ConvKind::VoidPtrToObjPtr: return "VoidPtrToObjPtr";
        case semantic::ConvKind::Qualification: return "Qualification";
        case semantic::ConvKind::ExplicitAs: return "ExplicitAs";
        case semantic::ConvKind::ArrayToPointer: return "ArrayToPointer";
    }
    return "?";
}

std::string_view domainName(EffectDomain domain) noexcept {
    switch (domain) {
        case EffectDomain::Mem: return "Mem";
        case EffectDomain::MemUnknown: return "MemUnknown";
        case EffectDomain::Allocation: return "Allocation";
        case EffectDomain::IO: return "IO";
        case EffectDomain::Volatile: return "Volatile";
        case EffectDomain::Atomic: return "Atomic";
        case EffectDomain::Sync: return "Sync";
        case EffectDomain::External: return "External";
        case EffectDomain::Exception: return "Exception";
        case EffectDomain::Coroutine: return "Coroutine";
        case EffectDomain::Task: return "Task";
        case EffectDomain::FPEnv: return "FPEnv";
        case EffectDomain::World: return "World";
        case EffectDomain::DomainCount: break;
    }
    return "?";
}

// §28.5 finding record (same shape as the LogicalIR/HIR checkers').
struct Finding {
    std::string owner;      // "module" or "func @<name>" / "func #<id>"
    std::string object;     // "#<id> <op>" or "graph"/"module"
    std::string invariant;  // failed invariant text
    source::SourceSpan span;
};

// Safe node lookup by NodeId (1-based over the graph's node vector).
const SNode* nodeAt(const SGraph& graph, ir::NodeId id) noexcept {
    const std::uint32_t index = raw(id);
    if (index == 0 || index > static_cast<std::uint32_t>(graph.nodes.size())) {
        return nullptr;
    }
    return &graph.nodes[static_cast<std::size_t>(index) - 1];
}

// ---------------------------------------------------------------------------
// HIR -> SoN lowering (§27.6, §31).
// ---------------------------------------------------------------------------

// Effect-token state per domain (§31.5/§31.6); only the in-use domains are
// ever set. A token slot holds the NodeId of the node producing that
// domain's token.
struct TokenState {
    ir::NodeId token[kDomainCount] = {};
};

// Control + token state at a control-flow edge (branch end, break point,
// continue point).
struct EdgeState {
    ir::NodeId control{ir::NodeId::Invalid};
    TokenState tokens;
};

// State a region contributes to its continuation: whether control falls
// through to the join (Yield) and the control/token state at that point.
struct RegionExit {
    bool falls{false};
    ir::NodeId control{ir::NodeId::Invalid};
    TokenState tokens;
};

// Innermost-loop bookkeeping while walking a hir.loop body.
struct LoopCtx {
    ir::NodeId loopStart{ir::NodeId::Invalid};
    TokenState effectPhis;              // EffectPhi node id per domain
    std::vector<EdgeState> exits;        // break points (guard IfFalse included)
    std::vector<EdgeState> continues;    // continue points (backedges)
};

class GraphLowering {
public:
    GraphLowering(const hir::HModule& module, const hir::HFunction& fn,
                  SGraph& graph, const semantic::AnalysisResult& analysis,
                  ir::TypeTable& types, diag::DiagnosticEngine& diags)
        : module_(module), fn_(fn), graph_(graph), analysis_(analysis),
          types_(types), diags_(diags) {}

    bool run();

private:
    void fail(source::SourceSpan span, const std::string& message) {
        failed_ = true;
        diag::Diagnostic diagnostic;
        diagnostic.severity = diag::Severity::Error;
        diagnostic.code = diag::DiagCode::IrLoweringError;
        diagnostic.span = span;
        diagnostic.message = "son lowering: " + message;
        diags_.report(std::move(diagnostic));
    }

    ir::NodeId addNode(SOp op, source::SourceSpan span) {
        SNode fresh;
        fresh.op = op;
        fresh.span = span;
        graph_.nodes.push_back(std::move(fresh));
        SNode& stored = graph_.nodes.back();
        stored.id = ir::NodeId(static_cast<std::uint32_t>(graph_.nodes.size()));
        return stored.id;
    }
    SNode& node(ir::NodeId id) {
        return graph_.nodes[static_cast<std::size_t>(raw(id)) - 1];
    }
    void bind(ir::ValueId value, ir::NodeId id) {
        if (ir::valid(value)) {
            valueNode_[value] = id;
        }
    }
    ir::NodeId mapValue(ir::ValueId value, source::SourceSpan span) {
        const auto it = valueNode_.find(value);
        if (it == valueNode_.end()) {
            fail(span, "operand value has no SoN definition");
            return ir::NodeId::Invalid;
        }
        return it->second;
    }
    bool regionIndexOf(ir::RegionId id, std::size_t& out) const {
        const std::uint32_t index = static_cast<std::uint32_t>(id);
        if (!ir::valid(id) || index > static_cast<std::uint32_t>(fn_.regions.size())) {
            return false;
        }
        out = static_cast<std::size_t>(index) - 1;
        return true;
    }

    // --- walking -----------------------------------------------------------
    RegionExit walkRegion(std::size_t regionIndex, ir::NodeId entryControl,
                          TokenState entryTokens);
    void lowerOp(const HInstr& op);
    void lowerLoad(const HInstr& op);
    void lowerStore(const HInstr& op);
    void lowerCall(const HInstr& op);
    void lowerIf(const HInstr& op);
    void lowerLoop(const HInstr& op);
    ir::NodeId emitPure(const HInstr& op, SOp sop, ir::TypeId type);
    void emitReturn(const hir::HTerm& term);
    void mergeTokens(ir::NodeId join, const std::vector<TokenState>& inputs,
                     source::SourceSpan span);

    const hir::HModule& module_;
    const hir::HFunction& fn_;
    SGraph& graph_;
    const semantic::AnalysisResult& analysis_;
    ir::TypeTable& types_;
    diag::DiagnosticEngine& diags_;
    ir::NodeId control_{ir::NodeId::Invalid};
    TokenState tokens_;
    bool reachable_{true};
    bool failed_{false};
    std::map<ir::ValueId, ir::NodeId> valueNode_;
    std::vector<ir::NodeId> returns_;
    std::vector<LoopCtx> loops_;
};

bool GraphLowering::run() {
    if (fn_.regions.empty()) {
        fail(fn_.span, "function has no body region");
        return false;
    }
    // Start (first node): initial control and the initial token producer of
    // every in-use domain (§31.2 conventions).
    const ir::NodeId startId = addNode(SOp::Start, fn_.span);
    {
        SNode& start = node(startId);
        for (const EffectDomain domain : kInUseDomains) {
            start.effectOut[ix(domain)] = startId;
        }
    }
    graph_.start = startId;
    control_ = startId;
    for (const EffectDomain domain : kInUseDomains) {
        tokens_.token[ix(domain)] = startId;
    }

    const RegionExit body = walkRegion(0, startId, tokens_);
    if (failed_) {
        return false;
    }
    if (body.falls) {
        fail(fn_.span, "function body region falls through without a return");
        return false;
    }

    // End (last node): collects every Return node (§31.2 conventions).
    const ir::NodeId endId = addNode(SOp::End, fn_.span);
    node(endId).mergeInputs = returns_;
    return true;
}

RegionExit GraphLowering::walkRegion(std::size_t regionIndex,
                                      ir::NodeId entryControl,
                                      TokenState entryTokens) {
    control_ = entryControl;
    tokens_ = entryTokens;
    reachable_ = true;
    const HRegion& region = fn_.regions[regionIndex];

    for (const HInstr& op : region.ops) {
        if (!reachable_) {
            break;  // code after an endless loop is unreachable; dropped
        }
        lowerOp(op);
        if (failed_) {
            return RegionExit{};
        }
    }

    RegionExit exit;
    switch (region.term.kind) {
        case TermKind::Yield: {
            // Falls through to the join with the current control/token state.
            exit.falls = reachable_;
            exit.control = control_;
            exit.tokens = tokens_;
            return exit;
        }
        case TermKind::Return: {
            if (reachable_) {
                emitReturn(region.term);
            }
            return exit;  // never falls through
        }
        case TermKind::Break: {
            if (reachable_) {
                if (loops_.empty()) {
                    fail(region.term.span, "hir.break outside a loop body region");
                    return exit;
                }
                // The break point contributes its current control and token
                // state to the post-loop merge (the loop guard's IfFalse is
                // the else-Break of the guard if and takes this same path).
                loops_.back().exits.push_back(EdgeState{control_, tokens_});
            }
            return exit;
        }
        case TermKind::Continue: {
            if (reachable_) {
                if (loops_.empty()) {
                    fail(region.term.span, "hir.continue outside a loop body region");
                    return exit;
                }
                loops_.back().continues.push_back(EdgeState{control_, tokens_});
            }
            return exit;
        }
    }
    return exit;
}

void GraphLowering::lowerOp(const HInstr& op) {
    switch (op.opcode) {
        case HOpcode::ConstInt: {
            const ir::NodeId id = addNode(SOp::Const, op.span);
            SNode& constant = node(id);
            constant.type = op.type;
            constant.intImm = op.intImm;
            bind(op.result, id);
            return;
        }
        case HOpcode::ConstFloat: {
            const ir::NodeId id = addNode(SOp::Const, op.span);
            SNode& constant = node(id);
            constant.type = op.type;
            constant.floatImm = op.floatImm;
            bind(op.result, id);
            return;
        }
        case HOpcode::ConstBool: {
            const ir::NodeId id = addNode(SOp::Const, op.span);
            SNode& constant = node(id);
            constant.type = types_.prim(ir::PrimKind::Bool);
            constant.intImm = op.boolImm ? 1 : 0;
            bind(op.result, id);
            return;
        }
        case HOpcode::ConstNull: {
            const ir::NodeId id = addNode(SOp::Const, op.span);
            SNode& constant = node(id);
            constant.type = op.type;  // pointer type carried from the HIR literal
            constant.intImm = 0;
            bind(op.result, id);
            return;
        }
        case HOpcode::Param: {
            const ir::NodeId id = addNode(SOp::Param, op.span);
            node(id).type = op.type;
            bind(op.result, id);
            return;
        }
        case HOpcode::GlobalRef: {
            ir::TypeId globalType = ir::TypeId::Invalid;
            bool found = false;
            for (const auto& [symbol, type] : module_.globals) {
                if (symbol == op.symbol) {
                    globalType = type;
                    found = true;
                    break;
                }
            }
            if (!ir::valid(op.symbol) || !found) {
                fail(op.span, "global symbol is not present in the module global table");
                return;
            }
            const ir::NodeId id = addNode(SOp::GlobalAddr, op.span);
            SNode& address = node(id);
            address.symbol = op.symbol;
            address.type = types_.pointerTo(globalType, false);
            bind(op.result, id);
            return;
        }
        case HOpcode::Alloca: {
            // §31.7 / docs/decisions.md "SoN Alloca" row: the slot address is
            // a pure data computation; the accesses carry the memory effect.
            const ir::NodeId id = addNode(SOp::Alloca, op.span);
            node(id).type = op.type;  // pointer to the stored slot type
            bind(op.result, id);
            return;
        }
        case HOpcode::Load: {
            lowerLoad(op);
            return;
        }
        case HOpcode::Store: {
            lowerStore(op);
            return;
        }
        case HOpcode::Add:
            emitPure(op, SOp::Add, op.type);
            return;
        case HOpcode::Sub:
            emitPure(op, SOp::Sub, op.type);
            return;
        case HOpcode::Mul:
            emitPure(op, SOp::Mul, op.type);
            return;
        case HOpcode::Div:
            emitPure(op, SOp::Div, op.type);
            return;
        case HOpcode::Rem:
            emitPure(op, SOp::Rem, op.type);
            return;
        case HOpcode::BitAnd:
            emitPure(op, SOp::BitAnd, op.type);
            return;
        case HOpcode::BitOr:
            emitPure(op, SOp::BitOr, op.type);
            return;
        case HOpcode::BitXor:
            emitPure(op, SOp::BitXor, op.type);
            return;
        case HOpcode::Shl:
            emitPure(op, SOp::Shl, op.type);
            return;
        case HOpcode::Shr:
            emitPure(op, SOp::Shr, op.type);
            return;
        case HOpcode::Neg:
            emitPure(op, SOp::Neg, op.type);
            return;
        case HOpcode::Not:
            emitPure(op, SOp::Not, op.type);
            return;
        case HOpcode::BitNot:
            emitPure(op, SOp::BitNot, op.type);
            return;
        case HOpcode::Cmp: {
            const ir::NodeId id =
                emitPure(op, SOp::Cmp, types_.prim(ir::PrimKind::Bool));
            if (failed_) {
                return;
            }
            node(id).cmpKind = static_cast<std::uint8_t>(op.cmpKind);
            return;
        }
        case HOpcode::Cast: {
            const ir::NodeId id = emitPure(op, SOp::Cast, op.type);
            if (failed_) {
                return;
            }
            node(id).castConvKind = static_cast<std::uint8_t>(op.intImm);
            return;
        }
        case HOpcode::PtrOffset: {
            emitPure(op, SOp::PtrOffset, op.type);  // base pointer type
            return;
        }
        case HOpcode::PtrDiff: {
            emitPure(op, SOp::PtrDiff, types_.prim(ir::PrimKind::I64));
            return;
        }
        case HOpcode::MemberAddr: {
            // v0.2: pure field-address computation; the member index rides
            // in intImm (the byte offset is resolved downstream against the
            // pinned reference-profile layout facts).
            const ir::NodeId id = emitPure(op, SOp::MemberAddr, op.type);
            if (failed_) {
                return;
            }
            node(id).intImm = op.intImm;
            return;
        }
        case HOpcode::FnAddr: {
            // v0.3 §16.10: address of a named function as a value. Exactly
            // the GlobalAddr treatment (son.hpp contract): pure data
            // computation — no control edge, no effect-token edges; callee
            // set; result type is the function-pointer type of the callee's
            // signature (structural interning, so this equals HIR's type).
            const semantic::FuncInfo* info = findFuncInfo(analysis_, op.callee);
            if (!ir::valid(op.callee) || info == nullptr) {
                fail(op.span, "fnaddr callee has no semantic function record");
                return;
            }
            const ir::NodeId id = addNode(SOp::FnAddr, op.span);
            SNode& address = node(id);
            address.callee = op.callee;
            const ir::TypeId signature =
                types_.functionType(info->returnType, info->paramTypes);
            address.type = types_.pointerTo(signature, false);
            bind(op.result, id);
            return;
        }
        case HOpcode::Call: {
            lowerCall(op);
            return;
        }
        case HOpcode::If: {
            lowerIf(op);
            return;
        }
        case HOpcode::Loop: {
            lowerLoop(op);
            return;
        }
    }
    fail(op.span, "unsupported HIR opcode in SoN lowering");
}

ir::NodeId GraphLowering::emitPure(const HInstr& op, SOp sop, ir::TypeId type) {
    std::vector<ir::NodeId> inputs;
    inputs.reserve(op.operands.size());
    for (const ir::ValueId value : op.operands) {
        const ir::NodeId mapped = mapValue(value, op.span);
        if (failed_) {
            return ir::NodeId::Invalid;
        }
        inputs.push_back(mapped);
    }
    const ir::NodeId id = addNode(sop, op.span);
    SNode& pure = node(id);
    pure.data = std::move(inputs);
    pure.type = type;
    bind(op.result, id);
    return id;
}

void GraphLowering::lowerLoad(const HInstr& op) {
    if (op.operands.size() != 1) {
        fail(op.span, "load takes one address operand");
        return;
    }
    const ir::TypeId elem = ir::valid(op.storeType) ? op.storeType : op.type;
    const ScalarLayout layout = scalarLayoutOf(types_, elem);
    if (layout.size == 0) {
        fail(op.span, "load of a type with no reference-profile size");
        return;
    }
    const ir::NodeId address = mapValue(op.operands[0], op.span);
    if (failed_) {
        return;
    }
    const ir::NodeId id = addNode(SOp::Load, op.span);
    SNode& load = node(id);
    load.control = control_;
    load.data = {address};
    load.type = elem;
    // §31.6: a read depends on the current Mem token; it does not advance it.
    load.effectIn[ix(EffectDomain::Mem)] = tokens_.token[ix(EffectDomain::Mem)];
    load.accessSize = layout.size;
    load.accessAlign = layout.align;
    load.domain = EffectDomain::Mem;
    bind(op.result, id);
}

void GraphLowering::lowerStore(const HInstr& op) {
    if (op.operands.size() != 2) {
        fail(op.span, "store takes an address and a value operand");
        return;
    }
    const ScalarLayout layout = scalarLayoutOf(types_, op.storeType);
    if (layout.size == 0) {
        fail(op.span, "store of a type with no reference-profile size");
        return;
    }
    const ir::NodeId address = mapValue(op.operands[0], op.span);
    if (failed_) {
        return;
    }
    const ir::NodeId value = mapValue(op.operands[1], op.span);
    if (failed_) {
        return;
    }
    const ir::NodeId id = addNode(SOp::Store, op.span);
    SNode& store = node(id);
    store.control = control_;
    store.data = {address, value};
    // §31.6: a write consumes the current Mem token and produces a new one.
    store.effectIn[ix(EffectDomain::Mem)] = tokens_.token[ix(EffectDomain::Mem)];
    store.effectOut[ix(EffectDomain::Mem)] = id;
    store.accessSize = layout.size;
    store.accessAlign = layout.align;
    store.domain = EffectDomain::Mem;
    tokens_.token[ix(EffectDomain::Mem)] = id;
}

void GraphLowering::lowerCall(const HInstr& op) {
    if (!ir::valid(op.callee)) {
        // Indirect call through a function-pointer value (v0.3, §16.10):
        // operands[0] is the target value, the rest are the arguments. The
        // effect treatment is exactly the direct form's §31.8 unknown-effect
        // rule: conservatively consume+advance Mem, Allocation, External
        // (the recorded v0.1 conservative set; docs/decisions.md row).
        if (op.operands.empty()) {
            fail(op.span, "indirect call has no target operand");
            return;
        }
        const ir::NodeId target = mapValue(op.operands[0], op.span);
        if (failed_) {
            return;
        }
        std::vector<ir::NodeId> inputs{target};
        inputs.reserve(op.operands.size());
        for (std::size_t i = 1; i < op.operands.size(); ++i) {
            const ir::NodeId mapped = mapValue(op.operands[i], op.span);
            if (failed_) {
                return;
            }
            inputs.push_back(mapped);
        }
        const ir::NodeId id = addNode(SOp::Call, op.span);
        SNode& call = node(id);
        call.control = control_;
        call.data = std::move(inputs);
        call.type = ir::valid(op.result) ? op.type : ir::TypeId::Invalid;
        for (const EffectDomain domain : kInUseDomains) {
            const std::size_t k = ix(domain);
            call.effectIn[k] = tokens_.token[k];
            call.effectOut[k] = id;
            tokens_.token[k] = id;
        }
        bind(op.result, id);
        return;
    }
    if (findFuncInfo(analysis_, op.callee) == nullptr) {
        fail(op.span, "call callee has no semantic function record");
        return;
    }
    std::vector<ir::NodeId> args;
    args.reserve(op.operands.size());
    for (const ir::ValueId value : op.operands) {
        const ir::NodeId mapped = mapValue(value, op.span);
        if (failed_) {
            return;
        }
        args.push_back(mapped);
    }
    const ir::NodeId id = addNode(SOp::Call, op.span);
    SNode& call = node(id);
    call.control = control_;
    call.data = std::move(args);
    call.callee = op.callee;
    call.type = ir::valid(op.result) ? op.type : ir::TypeId::Invalid;
    // §31.8 conservative unknown-effect rule (docs/decisions.md row): the
    // call consumes and advances Mem, Allocation, and External.
    for (const EffectDomain domain : kInUseDomains) {
        const std::size_t k = ix(domain);
        call.effectIn[k] = tokens_.token[k];
        call.effectOut[k] = id;
        tokens_.token[k] = id;
    }
    bind(op.result, id);
}

void GraphLowering::emitReturn(const hir::HTerm& term) {
    if (term.values.size() > 1) {
        fail(term.span, "hir.return carries more than one value");
        return;
    }
    const ir::NodeId id = addNode(SOp::Return, term.span);
    SNode& ret = node(id);
    ret.control = control_;
    // Ordering evidence: the tokens in effect at the return point (§31.8).
    for (const EffectDomain domain : kInUseDomains) {
        ret.effectIn[ix(domain)] = tokens_.token[ix(domain)];
    }
    if (!term.values.empty()) {
        const ir::NodeId value = mapValue(term.values[0], term.span);
        if (failed_) {
            return;
        }
        ret.data = {value};
    }
    returns_.push_back(id);
}

// Explicit effect-token merge at a control join (§31.6): one EffectPhi per
// domain whose incoming token states differ; the merge becomes the current
// token of that domain.
void GraphLowering::mergeTokens(ir::NodeId join,
                                const std::vector<TokenState>& inputs,
                                source::SourceSpan span) {
    for (const EffectDomain domain : kInUseDomains) {
        const std::size_t k = ix(domain);
        bool identical = true;
        for (std::size_t i = 1; i < inputs.size(); ++i) {
            if (inputs[i].token[k] != inputs[0].token[k]) {
                identical = false;
                break;
            }
        }
        if (identical) {
            tokens_.token[k] = inputs[0].token[k];
            continue;
        }
        std::vector<ir::NodeId> inputsOfDomain;
        inputsOfDomain.reserve(inputs.size());
        for (const TokenState& state : inputs) {
            inputsOfDomain.push_back(state.token[k]);
        }
        const ir::NodeId phiId = addNode(SOp::EffectPhi, span);
        SNode& phi = node(phiId);
        phi.control = join;
        phi.domain = domain;
        phi.mergeInputs = std::move(inputsOfDomain);
        phi.effectOut[k] = phiId;
        tokens_.token[k] = phiId;
    }
}

void GraphLowering::lowerIf(const HInstr& op) {
    if (op.operands.size() != 1) {
        fail(op.span, "hir.if does not take exactly one condition operand");
        return;
    }
    const ir::NodeId condition = mapValue(op.operands[0], op.span);
    if (failed_) {
        return;
    }

    const TokenState before = tokens_;
    const ir::NodeId ifId = addNode(SOp::If, op.span);
    {
        SNode& branch = node(ifId);
        branch.control = control_;
        branch.data = {condition};
    }
    const ir::NodeId trueId = addNode(SOp::IfTrue, op.span);
    node(trueId).control = ifId;
    const ir::NodeId falseId = addNode(SOp::IfFalse, op.span);
    node(falseId).control = ifId;

    std::size_t thenIndex = 0;
    std::size_t elseIndex = 0;
    if (!regionIndexOf(op.regionA, thenIndex)) {
        fail(op.span, "hir.if then region does not resolve");
        return;
    }
    const bool hasElse = ir::valid(op.regionB);
    if (hasElse && !regionIndexOf(op.regionB, elseIndex)) {
        fail(op.span, "hir.if else region does not resolve");
        return;
    }

    // Each branch starts from the state at the If (§31.4).
    const RegionExit thenExit = walkRegion(thenIndex, trueId, before);
    if (failed_) {
        return;
    }
    RegionExit elseExit;
    if (hasElse) {
        elseExit = walkRegion(elseIndex, falseId, before);
        if (failed_) {
            return;
        }
    }

    if (ir::valid(op.result)) {
        // Value-producing if (short-circuit): both regions yield exactly one
        // value; they feed a Phi under the join Region (§31.4 diamond).
        if (!hasElse || !thenExit.falls || !elseExit.falls) {
            fail(op.span, "value-producing hir.if does not yield from both regions");
            return;
        }
        const std::vector<ir::ValueId>& thenValues =
            fn_.regions[thenIndex].term.values;
        const std::vector<ir::ValueId>& elseValues =
            fn_.regions[elseIndex].term.values;
        if (thenValues.size() != 1 || elseValues.size() != 1) {
            fail(op.span, "value-producing hir.if region does not yield exactly one value");
            return;
        }
        const ir::NodeId thenValue = mapValue(thenValues[0], op.span);
        if (failed_) {
            return;
        }
        const ir::NodeId elseValue = mapValue(elseValues[0], op.span);
        if (failed_) {
            return;
        }
        const ir::NodeId join = addNode(SOp::Region, op.span);
        node(join).mergeInputs = {thenExit.control, elseExit.control};
        const ir::NodeId phiId = addNode(SOp::Phi, op.span);
        {
            SNode& phi = node(phiId);
            phi.control = join;
            phi.mergeInputs = {thenValue, elseValue};
            phi.type = op.type;
        }
        bind(op.result, phiId);
        control_ = join;
        mergeTokens(join, {thenExit.tokens, elseExit.tokens}, op.span);
        return;
    }

    // Statement if: join the controls that fall through. With no else
    // region the false path always continues; when exactly one control
    // reaches the join it is reused directly (no single-input Region).
    std::vector<EdgeState> joins;
    if (thenExit.falls) {
        joins.push_back(EdgeState{thenExit.control, thenExit.tokens});
    }
    if (hasElse) {
        if (elseExit.falls) {
            joins.push_back(EdgeState{elseExit.control, elseExit.tokens});
        }
    } else {
        joins.push_back(EdgeState{falseId, before});
    }
    if (joins.size() >= 2) {
        std::vector<ir::NodeId> controls;
        std::vector<TokenState> tokenStates;
        controls.reserve(joins.size());
        tokenStates.reserve(joins.size());
        for (const EdgeState& edge : joins) {
            controls.push_back(edge.control);
            tokenStates.push_back(edge.tokens);
        }
        const ir::NodeId join = addNode(SOp::Region, op.span);
        node(join).mergeInputs = std::move(controls);
        control_ = join;
        mergeTokens(join, tokenStates, op.span);
        return;
    }
    if (joins.size() == 1) {
        control_ = joins[0].control;
        tokens_ = joins[0].tokens;
        return;
    }
    reachable_ = false;  // both branches terminated; the join is unreachable
}

void GraphLowering::lowerLoop(const HInstr& op) {
    if (ir::valid(op.result)) {
        fail(op.span, "hir.loop produces a value outside the v0.1 subset");
        return;
    }
    std::size_t bodyIndex = 0;
    if (!regionIndexOf(op.regionA, bodyIndex)) {
        fail(op.span, "hir.loop body region does not resolve");
        return;
    }
    // The optional second region of a hir.loop is the for-step latch
    // (hir.hpp contract): the body fall-through and every hir.continue flow
    // into it, and only its exit is the back edge.
    std::size_t latchIndex = 0;
    if (ir::valid(op.regionB) && !regionIndexOf(op.regionB, latchIndex)) {
        fail(op.span, "hir.loop latch region does not resolve");
        return;
    }

    const ir::NodeId entryControl = control_;
    const TokenState entryTokens = tokens_;

    // LoopStart: entry control now; the backedge control is appended after
    // the walk (the latch exit when a latch exists, otherwise the continue
    // points and the natural backedge at the body end).
    const ir::NodeId loopStartId = addNode(SOp::LoopStart, op.span);
    node(loopStartId).mergeInputs = {entryControl};

    // Loop-carried EffectPhi per in-use domain (§31.6): mergeInputs[0] is the
    // token before the loop; the backedge token is appended after the walk.
    // While walking the body these are the current tokens.
    TokenState bodyTokens;
    LoopCtx ctx;
    ctx.loopStart = loopStartId;
    for (const EffectDomain domain : kInUseDomains) {
        const std::size_t k = ix(domain);
        const ir::NodeId phiId = addNode(SOp::EffectPhi, op.span);
        SNode& phi = node(phiId);
        phi.control = loopStartId;
        phi.domain = domain;
        phi.mergeInputs = {entryTokens.token[k]};
        phi.effectOut[k] = phiId;
        bodyTokens.token[k] = phiId;
        ctx.effectPhis.token[k] = phiId;
    }
    loops_.push_back(ctx);

    const RegionExit bodyExit = walkRegion(bodyIndex, loopStartId, bodyTokens);
    const LoopCtx done = loops_.back();
    loops_.pop_back();
    if (failed_) {
        return;
    }

    if (ir::valid(op.regionB)) {
        // Latch backedge (for-step semantics, the interpreter-pinned rule):
        // the continue points and the body fall-through merge into the latch,
        // the step ops run under the latch's control and merged tokens, and
        // the latch's exit is the single back edge. The step therefore
        // executes exactly once per iteration on every non-exit path and
        // never on break/return exits (those contribute nothing here).
        std::vector<EdgeState> latchInputs;
        latchInputs.reserve(done.continues.size() + 1);
        for (const EdgeState& edge : done.continues) {
            latchInputs.push_back(edge);
        }
        if (bodyExit.falls) {
            latchInputs.push_back(
                EdgeState{bodyExit.control, bodyExit.tokens});
        }
        if (!latchInputs.empty()) {
            if (latchInputs.size() >= 2) {
                std::vector<ir::NodeId> controls;
                std::vector<TokenState> tokenStates;
                controls.reserve(latchInputs.size());
                tokenStates.reserve(latchInputs.size());
                for (const EdgeState& edge : latchInputs) {
                    controls.push_back(edge.control);
                    tokenStates.push_back(edge.tokens);
                }
                const ir::NodeId latchJoin = addNode(SOp::Region, op.span);
                node(latchJoin).mergeInputs = std::move(controls);
                control_ = latchJoin;
                mergeTokens(latchJoin, tokenStates, op.span);
            } else {
                control_ = latchInputs[0].control;
                tokens_ = latchInputs[0].tokens;
            }
            // The HIR lowering guarantees the latch ends in a valueless
            // Yield; a terminator that binds to this loop cannot be
            // produced there, so the walk runs outside the loop context.
            const RegionExit latchExit =
                walkRegion(latchIndex, control_, tokens_);
            if (failed_) {
                return;
            }
            if (latchExit.falls) {
                SNode& loopStart = node(loopStartId);
                loopStart.mergeInputs.push_back(latchExit.control);
                for (const EffectDomain domain : kInUseDomains) {
                    const std::size_t k = ix(domain);
                    SNode& phi = node(done.effectPhis.token[k]);
                    phi.mergeInputs.push_back(latchExit.tokens.token[k]);
                }
            }
        }
    } else {
        // Backedges without a latch: continue points in encounter order,
        // then the natural backedge when the body falls through to its
        // Yield.
        {
            SNode& loopStart = node(loopStartId);
            for (const EdgeState& edge : done.continues) {
                loopStart.mergeInputs.push_back(edge.control);
            }
            if (bodyExit.falls) {
                loopStart.mergeInputs.push_back(bodyExit.control);
            }
        }
        for (const EffectDomain domain : kInUseDomains) {
            const std::size_t k = ix(domain);
            SNode& phi = node(done.effectPhis.token[k]);
            for (const EdgeState& edge : done.continues) {
                phi.mergeInputs.push_back(edge.tokens.token[k]);
            }
            if (bodyExit.falls) {
                phi.mergeInputs.push_back(bodyExit.tokens.token[k]);
            }
        }
    }

    // Loop exits: the break points (the guard if's IfFalse projection is the
    // else-Break of the guard and takes the same path). With two or more
    // exits a post-loop Region merges them; a single exit is reused as the
    // current control; no exit means the code after the loop is unreachable.
    if (done.exits.size() >= 2) {
        std::vector<ir::NodeId> controls;
        std::vector<TokenState> tokenStates;
        controls.reserve(done.exits.size());
        tokenStates.reserve(done.exits.size());
        for (const EdgeState& edge : done.exits) {
            controls.push_back(edge.control);
            tokenStates.push_back(edge.tokens);
        }
        const ir::NodeId join = addNode(SOp::Region, op.span);
        node(join).mergeInputs = std::move(controls);
        control_ = join;
        mergeTokens(join, tokenStates, op.span);
        return;
    }
    if (done.exits.size() == 1) {
        control_ = done.exits[0].control;
        tokens_ = done.exits[0].tokens;
        return;
    }
    reachable_ = false;  // endless loop without exits
}

}  // namespace

std::unique_ptr<SoNModule> lowerToSoN(const hir::HModule& module,
                                      const semantic::AnalysisResult& analysis,
                                      ir::TypeTable& types,
                                      diag::DiagnosticEngine& diags) {
    auto out = std::make_unique<SoNModule>();
    out->globals = module.globals;  // carried over from the HIR module
    out->stringData = module.stringData;  // v0.2 string-literal data
    bool failed = false;
    for (const hir::HFunction& fn : module.functions) {
        SGraph graph;
        GraphLowering lowering(module, fn, graph, analysis, types, diags);
        if (!lowering.run()) {
            failed = true;
            continue;
        }
        out->functions.emplace_back(fn.function, std::move(graph));
    }
    if (failed) {
        return nullptr;
    }
    return out;
}

// ==== DUMP ==== (§28.6, §32.15 style)

namespace {

std::string joinIds(const std::vector<ir::NodeId>& ids) {
    std::string out;
    for (std::size_t i = 0; i < ids.size(); ++i) {
        if (i != 0) {
            out += ',';
        }
        out += std::to_string(raw(ids[i]));
    }
    return out;
}

// One node per line in id order; fields absent for a node are omitted. The
// dump takes no SourceManager (header contract), so spans render as raw
// file:offset:length numbers.
void dumpNode(std::string& out, const SNode& node, const ir::TypeTable& types) {
    out += '#';
    out += std::to_string(raw(node.id));
    out += ' ';
    out += opName(node.op);
    if (ir::valid(node.type)) {
        out += " type=";
        out += types.toString(node.type);
    }
    if (!node.data.empty()) {
        out += " data=";
        out += joinIds(node.data);
    }
    if (ir::valid(node.control)) {
        out += " ctrl=";
        out += std::to_string(raw(node.control));
    }
    for (const EffectDomain domain : kInUseDomains) {
        if (ir::valid(node.effectIn[ix(domain)])) {
            out += " effin[";
            out += domainName(domain);
            out += "]=";
            out += std::to_string(raw(node.effectIn[ix(domain)]));
        }
    }
    for (const EffectDomain domain : kInUseDomains) {
        if (ir::valid(node.effectOut[ix(domain)])) {
            out += " effout[";
            out += domainName(domain);
            out += "]=";
            out += std::to_string(raw(node.effectOut[ix(domain)]));
        }
    }
    if (!node.mergeInputs.empty()) {
        out += " merge=";
        out += joinIds(node.mergeInputs);
    }
    switch (node.op) {
        case SOp::Const: {
            if (types.isFloat(node.type)) {
                out += " fimm=";
                out += formatDouble(node.floatImm);
            } else {
                out += " imm=";
                out += std::to_string(node.intImm);
            }
            break;
        }
        case SOp::Cmp: {
            out += " cmp=";
            out += cmpKindName(static_cast<hir::CmpKind>(node.cmpKind));
            break;
        }
        case SOp::Cast: {
            out += " conv=";
            out += convKindName(static_cast<semantic::ConvKind>(node.castConvKind));
            break;
        }
        case SOp::Call: {
            if (ir::valid(node.callee)) {
                out += " fn=";
                out += std::to_string(raw(node.callee));
            } else {
                // v0.3 indirect form (§16.10): the target rides data[0];
                // the marker mirrors the HIR dump's "@<indirect>" callee
                // slot, in this file's raw-id field style.
                out += " fn=<indirect>";
            }
            break;
        }
        case SOp::GlobalAddr: {
            if (ir::valid(node.symbol)) {
                out += " sym=";
                out += std::to_string(raw(node.symbol));
            }
            break;
        }
        case SOp::FnAddr: {
            // v0.3: the callee id rides the same `fn=` field the direct
            // Call form uses for a FunctionId.
            if (ir::valid(node.callee)) {
                out += " fn=";
                out += std::to_string(raw(node.callee));
            }
            break;
        }
        default: {
            break;
        }
    }
    out += " span=";
    out += std::to_string(static_cast<std::uint32_t>(node.span.file));
    out += ':';
    out += std::to_string(node.span.offset);
    out += ':';
    out += std::to_string(node.span.length);
    out += '\n';
}

}  // namespace

std::string dump(const SoNModule& module, const ir::TypeTable& types) {
    // Deterministic form: globals first, then one block per function with
    // its nodes in id order (§28.6).
    std::string out;
    out.reserve(64 * (module.functions.size() + module.globals.size() + 8));
    for (const auto& [symbol, type] : module.globals) {
        out += "global @s" + std::to_string(raw(symbol)) + " : " +
               types.toString(type) + "\n";
    }
    for (const auto& [symbol, bytes] : module.stringData) {
        out += "str @s" + std::to_string(raw(symbol)) + " = " +
               frontend::debugEscapeBytes(bytes) + "\n";
    }
    for (const auto& [function, graph] : module.functions) {
        out += "func #" + std::to_string(raw(function)) + " {\n";
        for (std::size_t i = 0; i < graph.nodes.size(); ++i) {
            dumpNode(out, graph.nodes[i], types);
        }
        out += "}\n";
    }
    return out;
}

// ==== VERIFIER ==== (§28.5, §31.14)

namespace {

std::string objectOf(const SNode& node) {
    return "#" + std::to_string(raw(node.id)) + " " +
           std::string(opName(node.op));
}

// Pure observer: collects ALL findings, never stops at the first (§28.5).
// Findings are context-free data so verify() can join them into a reason
// string; the driver's VerifierContext reports would render each one at
// severity Ice.
class Checker {
public:
    Checker(const SoNModule& module, const ir::TypeTable& types,
            const semantic::AnalysisResult& analysis)
        : module_(module), types_(types), analysis_(analysis) {}

    void runModule();
    [[nodiscard]] std::vector<Finding> take() { return std::move(findings_); }

private:
    void runGraph(ir::FunctionId function, const SGraph& graph);
    void checkEdges(const SNode& node, std::uint32_t id);
    void checkOp(const SNode& node, const semantic::FuncInfo* info);
    void requireControl(const SNode& node);
    void requirePure(const SNode& node);

    void nfail(const SNode& node, const std::string& invariant) {
        findings_.push_back(
            Finding{owner_, objectOf(node), invariant, node.span});
    }
    void gfail(const std::string& object, const std::string& invariant,
               source::SourceSpan span) {
        findings_.push_back(Finding{owner_, object, invariant, span});
    }
    void mfail(const std::string& object, const std::string& invariant) {
        findings_.push_back(Finding{"module", object, invariant,
                                   source::SourceSpan{}});
    }

    [[nodiscard]] const SNode* nodeAt(ir::NodeId id) const noexcept {
        return ir::son::nodeAt(*graph_, id);
    }
    [[nodiscard]] ir::TypeId typeOfNode(ir::NodeId id) const noexcept {
        const SNode* producer = nodeAt(id);
        return (producer == nullptr) ? ir::TypeId::Invalid : producer->type;
    }
    [[nodiscard]] bool isControlProducer(const SNode& candidate) const noexcept {
        switch (candidate.op) {
            case SOp::Start:
            case SOp::Region:
            case SOp::IfTrue:
            case SOp::IfFalse:
            case SOp::LoopStart:
                return true;
            default:
                return false;
        }
    }
    [[nodiscard]] const std::pair<ir::SymbolId, ir::TypeId>* findGlobal(
        ir::SymbolId symbol) const {
        for (const auto& entry : module_.globals) {
            if (entry.first == symbol) {
                return &entry;
            }
        }
        return nullptr;
    }
    [[nodiscard]] std::string ownerNameOf(ir::FunctionId function) const {
        for (const semantic::FuncInfo& info : analysis_.functions) {
            if (info.id == function) {
                return "func @" + info.name;
            }
        }
        return "func #" + std::to_string(raw(function));
    }

    const SoNModule& module_;
    const ir::TypeTable& types_;
    const semantic::AnalysisResult& analysis_;
    const SGraph* graph_{nullptr};
    std::string owner_;
    std::vector<Finding> findings_;
};

void Checker::requireControl(const SNode& node) {
    if (!ir::valid(node.control)) {
        nfail(node, "effectful node has no control edge");
    }
}

void Checker::requirePure(const SNode& node) {
    if (ir::valid(node.control)) {
        nfail(node, "pure node carries a control edge");
    }
    if (!node.mergeInputs.empty()) {
        nfail(node, "pure node carries merge edges");
    }
    for (const EffectDomain domain : kInUseDomains) {
        if (ir::valid(node.effectIn[ix(domain)]) ||
            ir::valid(node.effectOut[ix(domain)])) {
            nfail(node, "pure node carries effect edges");
        }
    }
}

void Checker::checkEdges(const SNode& node, std::uint32_t id) {
    const std::uint32_t count =
        static_cast<std::uint32_t>(graph_->nodes.size());
    // Cycles only through merge inputs (§31.14): every edge references an
    // earlier-created node except mergeInputs of LoopStart/Phi/EffectPhi
    // (and effectIn of EffectPhi), which carry the loop backedges.
    const bool mergeNode = node.op == SOp::LoopStart || node.op == SOp::Phi ||
                           node.op == SOp::EffectPhi;

    for (std::size_t j = 0; j < node.data.size(); ++j) {
        const ir::NodeId target = node.data[j];
        if (!ir::valid(target)) {
            nfail(node, "data edge #" + std::to_string(j + 1) +
                            " is an invalid NodeId");
            continue;
        }
        if (raw(target) > count) {
            nfail(node, "data edge #" + std::to_string(j + 1) +
                            " references a stale NodeId");
            continue;
        }
        if (raw(target) >= id) {
            nfail(node, "data edge #" + std::to_string(j + 1) +
                            " is not to an earlier-created node (cycle "
                            "outside merge structures)");
        }
    }

    if (ir::valid(node.control)) {
        if (raw(node.control) > count) {
            nfail(node, "control edge references a stale NodeId");
        } else {
            if (raw(node.control) >= id) {
                nfail(node,
                      "control edge is not to an earlier-created node (cycle "
                      "outside merge structures)");
            }
            const SNode* producer = nodeAt(node.control);
            if (producer != nullptr) {
                // Control edges point at control-producing nodes: the current
                // control comes from Start/Region/IfTrue/IfFalse/LoopStart;
                // the IfTrue/IfFalse projections are the exception and point
                // at their If node (§31.4).
                if ((node.op == SOp::IfTrue || node.op == SOp::IfFalse)) {
                    if (producer->op != SOp::If) {
                        nfail(node, "control projection does not point at its "
                                     "If node");
                    }
                } else if (!isControlProducer(*producer)) {
                    nfail(node, "control edge does not point at a control-producing node");
                }
            }
        }
    }

    for (std::size_t d = 0; d < kDomainCount; ++d) {
        if (!inUseIndex(d)) {
            // Effect edges only for the three in-use domains (§31.5).
            if (ir::valid(node.effectIn[d]) || ir::valid(node.effectOut[d])) {
                nfail(node, "effect edge is set outside the in-use domain set "
                             "(Mem, Allocation, External)");
            }
            continue;
        }
        if (ir::valid(node.effectIn[d])) {
            if (raw(node.effectIn[d]) > count) {
                nfail(node, "effectIn edge references a stale NodeId");
            } else {
                if (raw(node.effectIn[d]) >= id && node.op != SOp::EffectPhi) {
                    nfail(node, "effectIn edge is not to an earlier-created node "
                                 "(cycle outside merge structures)");
                }
                const SNode* producer = nodeAt(node.effectIn[d]);
                if (producer != nullptr && producer->effectOut[d] != producer->id) {
                    nfail(node, "effectIn edge does not connect to a producer of "
                                 "that domain's token");
                }
            }
        }
        if (ir::valid(node.effectOut[d])) {
            if (raw(node.effectOut[d]) > count) {
                nfail(node, "effectOut edge references a stale NodeId");
            } else if (node.effectOut[d] != node.id) {
                nfail(node, "effectOut edge does not name this node as the token "
                             "producer of the domain");
            }
        }
    }

    for (std::size_t j = 0; j < node.mergeInputs.size(); ++j) {
        const ir::NodeId target = node.mergeInputs[j];
        if (!ir::valid(target)) {
            nfail(node, "merge edge #" + std::to_string(j + 1) +
                            " is an invalid NodeId");
            continue;
        }
        if (raw(target) > count) {
            nfail(node, "merge edge #" + std::to_string(j + 1) +
                            " references a stale NodeId");
            continue;
        }
        if (raw(target) >= id && !mergeNode) {
            nfail(node, "merge edge #" + std::to_string(j + 1) +
                            " is not to an earlier-created node (cycle "
                            "outside merge structures)");
        }
    }
}

void Checker::checkOp(const SNode& node, const semantic::FuncInfo* info) {
    switch (node.op) {
        case SOp::Start: {
            if (ir::valid(node.control)) {
                nfail(node, "Start carries a control edge");
            }
            if (!node.data.empty() || !node.mergeInputs.empty()) {
                nfail(node, "Start carries data or merge edges");
            }
            for (const EffectDomain domain : kInUseDomains) {
                if (ir::valid(node.effectIn[ix(domain)])) {
                    nfail(node, "Start consumes an effect token");
                }
                if (node.effectOut[ix(domain)] != node.id) {
                    nfail(node, "Start does not issue the initial token of an "
                                 "in-use domain");
                }
            }
            break;
        }
        case SOp::End: {
            if (ir::valid(node.control)) {
                nfail(node, "End carries a control edge");
            }
            if (!node.data.empty()) {
                nfail(node, "End carries data edges");
            }
            for (const EffectDomain domain : kInUseDomains) {
                if (ir::valid(node.effectIn[ix(domain)]) ||
                    ir::valid(node.effectOut[ix(domain)])) {
                    nfail(node, "End carries effect edges");
                }
            }
            // mergeInputs <-> Return collection is checked in runGraph.
            break;
        }
        case SOp::Region:
        case SOp::LoopStart: {
            if (ir::valid(node.control)) {
                nfail(node, "control merge carries a control edge");
            }
            if (!node.data.empty()) {
                nfail(node, "control merge carries data edges");
            }
            for (const EffectDomain domain : kInUseDomains) {
                if (ir::valid(node.effectIn[ix(domain)]) ||
                    ir::valid(node.effectOut[ix(domain)])) {
                    nfail(node, "control merge carries effect edges");
                }
            }
            if (node.mergeInputs.empty()) {
                nfail(node, "control merge has no control inputs");
            }
            for (const ir::NodeId target : node.mergeInputs) {
                const SNode* producer = nodeAt(target);
                if (producer != nullptr && !isControlProducer(*producer)) {
                    nfail(node, "merge input is not a control-producing node");
                }
            }
            break;
        }
        case SOp::If: {
            requireControl(node);
            if (!node.mergeInputs.empty()) {
                nfail(node, "If carries merge edges");
            }
            for (const EffectDomain domain : kInUseDomains) {
                if (ir::valid(node.effectIn[ix(domain)]) ||
                    ir::valid(node.effectOut[ix(domain)])) {
                    nfail(node, "If carries effect edges");
                }
            }
            if (node.data.size() != 1) {
                nfail(node, "If does not take exactly one condition operand");
            } else if (!types_.isBool(typeOfNode(node.data[0]))) {
                nfail(node, "If condition is not a bool value");
            }
            break;
        }
        case SOp::IfTrue:
        case SOp::IfFalse: {
            requireControl(node);
            if (!node.data.empty() || !node.mergeInputs.empty()) {
                nfail(node, "control projection carries data or merge edges");
            }
            for (const EffectDomain domain : kInUseDomains) {
                if (ir::valid(node.effectIn[ix(domain)]) ||
                    ir::valid(node.effectOut[ix(domain)])) {
                    nfail(node, "control projection carries effect edges");
                }
            }
            // The projection's control must name its If node; this is
            // checked in checkEdges together with the generic control rule.
            break;
        }
        case SOp::Const: {
            requirePure(node);
            if (!ir::valid(node.type) || types_.isVoid(node.type)) {
                nfail(node, "Const has no value type");
                break;
            }
            if (types_.isBool(node.type) && node.intImm != 0 && node.intImm != 1) {
                nfail(node, "bool constant is not 0 or 1");
            }
            if (types_.isPointer(node.type) && node.intImm != 0) {
                nfail(node, "pointer constant is not null (0)");
            }
            break;
        }
        case SOp::Param: {
            requirePure(node);
            if (!ir::valid(node.type) || types_.isVoid(node.type)) {
                nfail(node, "Param has no value type");
            }
            break;
        }
        case SOp::GlobalAddr: {
            requirePure(node);
            if (!ir::valid(node.symbol)) {
                nfail(node, "GlobalAddr has no symbol");
                break;
            }
            const std::pair<ir::SymbolId, ir::TypeId>* entry =
                findGlobal(node.symbol);
            if (entry == nullptr) {
                nfail(node, "GlobalAddr symbol does not resolve in the module "
                             "global table");
                break;
            }
            if (!types_.isPointer(node.type) ||
                types_.info(node.type).pointee != entry->second) {
                nfail(node, "GlobalAddr type is not a pointer to the global's "
                             "type");
            }
            break;
        }
        case SOp::Alloca: {
            requirePure(node);
            if (!types_.isPointer(node.type)) {
                nfail(node, "Alloca type is not a pointer to the slot type");
            }
            break;
        }
        case SOp::FnAddr: {
            // v0.3 §16.10: pure code-identity computation (same class as
            // GlobalAddr). The callee must resolve and the result must be
            // the function-pointer type of the callee's signature.
            requirePure(node);
            if (!ir::valid(node.callee)) {
                nfail(node, "FnAddr has no callee");
                break;
            }
            const semantic::FuncInfo* callee =
                findFuncInfo(analysis_, node.callee);
            if (callee == nullptr) {
                nfail(node, "FnAddr callee does not resolve in the semantic "
                             "analysis");
                break;
            }
            if (!types_.isFnPtr(node.type)) {
                nfail(node, "FnAddr result type is not a function-pointer "
                             "type");
                break;
            }
            if (types_.fnPtrReturn(node.type) != callee->returnType ||
                types_.fnPtrParams(node.type) != callee->paramTypes) {
                nfail(node, "FnAddr signature does not match the callee "
                             "signature");
            }
            break;
        }
        case SOp::Add:
        case SOp::Sub:
        case SOp::Mul:
        case SOp::Div:
        case SOp::Rem:
        case SOp::BitAnd:
        case SOp::BitOr:
        case SOp::BitXor:
        case SOp::Shl:
        case SOp::Shr: {
            requirePure(node);
            if (node.data.size() != 2) {
                nfail(node, "binary arithmetic does not take two operands");
                break;
            }
            if (!ir::valid(node.type)) {
                nfail(node, "arithmetic node has no result type");
                break;
            }
            for (const ir::NodeId operand : node.data) {
                if (typeOfNode(operand) != node.type) {
                    nfail(node, "arithmetic operand type does not match the "
                                 "result type");
                }
            }
            break;
        }
        case SOp::Neg:
        case SOp::Not:
        case SOp::BitNot: {
            requirePure(node);
            if (node.data.size() != 1) {
                nfail(node, "unary arithmetic does not take one operand");
                break;
            }
            if (!ir::valid(node.type)) {
                nfail(node, "arithmetic node has no result type");
                break;
            }
            if (typeOfNode(node.data[0]) != node.type) {
                nfail(node, "arithmetic operand type does not match the result "
                             "type");
            }
            break;
        }
        case SOp::Cmp: {
            requirePure(node);
            if (node.data.size() != 2) {
                nfail(node, "Cmp does not take two operands");
                break;
            }
            if (typeOfNode(node.data[0]) != typeOfNode(node.data[1])) {
                nfail(node, "Cmp operands have different types");
            }
            if (node.type != types_.prim(ir::PrimKind::Bool)) {
                nfail(node, "Cmp result is not bool");
            }
            if (node.cmpKind > static_cast<std::uint8_t>(hir::CmpKind::Ge)) {
                nfail(node, "Cmp carries an unknown comparison kind");
            }
            break;
        }
        case SOp::Cast: {
            requirePure(node);
            if (node.data.size() != 1) {
                nfail(node, "Cast does not take one operand");
                break;
            }
            if (!ir::valid(node.type) || types_.isVoid(node.type)) {
                nfail(node, "Cast has no target type");
            }
            if (node.castConvKind >
                static_cast<std::uint8_t>(semantic::ConvKind::ArrayToPointer)) {
                nfail(node, "Cast carries an unknown conversion kind");
            }
            if (static_cast<semantic::ConvKind>(node.castConvKind) ==
                semantic::ConvKind::ArrayToPointer) {
                // v0.2 §4.4: pointer-to-array -> pointer-to-element.
                const ir::TypeId from = typeOfNode(node.data[0]);
                if (!types_.isPointer(from) || !types_.isPointer(node.type) ||
                    !types_.isArray(types_.info(from).pointee) ||
                    types_.info(node.type).pointee !=
                        types_.info(types_.info(from).pointee).elem) {
                    nfail(node, "array decay does not produce an element pointer");
                }
            }
            break;
        }
        case SOp::PtrOffset: {
            requirePure(node);
            if (node.data.size() != 2) {
                nfail(node, "PtrOffset does not take a base and an index");
                break;
            }
            const ir::TypeId base = typeOfNode(node.data[0]);
            if (!types_.isPointer(base)) {
                nfail(node, "PtrOffset base is not a pointer");
                break;
            }
            if (node.type != base) {
                nfail(node, "PtrOffset result type is not the base pointer type");
            }
            if (!types_.isIntegral(typeOfNode(node.data[1]))) {
                nfail(node, "PtrOffset index is not an integer");
            }
            break;
        }
        case SOp::PtrDiff: {
            requirePure(node);
            if (node.data.size() != 2) {
                nfail(node, "PtrDiff does not take two operands");
                break;
            }
            if (!types_.isPointer(typeOfNode(node.data[0])) ||
                !types_.isPointer(typeOfNode(node.data[1]))) {
                nfail(node, "PtrDiff operands are not pointers");
            }
            if (node.type != types_.prim(ir::PrimKind::I64)) {
                nfail(node, "PtrDiff result is not i64");
            }
            break;
        }
        case SOp::MemberAddr: {
            requirePure(node);
            if (node.data.size() != 1) {
                nfail(node, "MemberAddr does not take one operand");
                break;
            }
            const ir::TypeId base = typeOfNode(node.data[0]);
            if (!types_.isPointer(base) ||
                (!types_.isStruct(types_.info(base).pointee) &&
                 !types_.isUnion(types_.info(base).pointee))) {
                nfail(node, "MemberAddr base is not a pointer to a struct or union");
                break;
            }
            const ir::TypeRecord& record = types_.info(types_.info(base).pointee);
            if (node.intImm < 0 ||
                node.intImm >= static_cast<std::int64_t>(record.members.size())) {
                nfail(node, "MemberAddr index is out of range");
                break;
            }
            const ir::TypeId member =
                record.members[static_cast<std::size_t>(node.intImm)];
            if (!types_.isPointer(node.type) ||
                types_.info(node.type).pointee != member) {
                nfail(node, "MemberAddr result is not a pointer to the member type");
            }
            break;
        }
        case SOp::Phi: {
            // Phi is a value merge (§31.6): its inputs live in mergeInputs;
            // its control, when present, is the join Region of the producing
            // if (the general control-producer rule applies, see the header
            // reconciliation note).
            if (!node.data.empty()) {
                nfail(node, "Phi carries data edges");
            }
            for (const EffectDomain domain : kInUseDomains) {
                if (ir::valid(node.effectIn[ix(domain)]) ||
                    ir::valid(node.effectOut[ix(domain)])) {
                    nfail(node, "Phi carries effect edges");
                }
            }
            if (node.mergeInputs.size() < 2) {
                nfail(node, "Phi merges fewer than two values");
            }
            if (!ir::valid(node.type)) {
                nfail(node, "Phi has no result type");
                break;
            }
            for (const ir::NodeId target : node.mergeInputs) {
                const SNode* producer = nodeAt(target);
                if (producer != nullptr && producer->type != node.type) {
                    nfail(node, "Phi input type does not match the merge type");
                }
            }
            break;
        }
        case SOp::Load: {
            requireControl(node);
            if (!node.mergeInputs.empty()) {
                nfail(node, "Load carries merge edges");
            }
            if (!ir::valid(node.effectIn[ix(EffectDomain::Mem)])) {
                nfail(node, "Load has no Mem effectIn token");
            }
            if (ir::valid(node.effectIn[ix(EffectDomain::Allocation)]) ||
                ir::valid(node.effectIn[ix(EffectDomain::External)])) {
                nfail(node, "Load reads tokens outside the Mem domain");
            }
            for (const EffectDomain domain : kInUseDomains) {
                if (ir::valid(node.effectOut[ix(domain)])) {
                    // §31.6: a read does not advance the memory-state token.
                    nfail(node, "Load advances an effect token (reads do not "
                                 "advance)");
                }
            }
            if (node.domain != EffectDomain::Mem) {
                nfail(node, "Load primary domain is not Mem");
            }
            if (node.data.size() != 1) {
                nfail(node, "Load does not take one address operand");
                break;
            }
            const ir::TypeId address = typeOfNode(node.data[0]);
            if (!types_.isPointer(address)) {
                nfail(node, "Load address is not a pointer");
            } else if (types_.info(address).pointee != node.type) {
                nfail(node, "Load address pointee does not match the loaded type");
            }
            if (!ir::valid(node.type) || types_.isVoid(node.type)) {
                nfail(node, "Load has no sized result type");
            } else {
                const ScalarLayout want = scalarLayoutOf(types_, node.type);
                if (want.size == 0 || node.accessSize != want.size ||
                    node.accessAlign != want.align) {
                    nfail(node, "Load access size/alignment does not match the "
                                 "reference-profile scalar table");
                }
            }
            break;
        }
        case SOp::Store: {
            requireControl(node);
            if (!node.mergeInputs.empty()) {
                nfail(node, "Store carries merge edges");
            }
            if (!ir::valid(node.effectIn[ix(EffectDomain::Mem)])) {
                nfail(node, "Store has no Mem effectIn token");
            }
            if (node.effectOut[ix(EffectDomain::Mem)] != node.id) {
                nfail(node, "Store does not produce the Mem token");
            }
            if (ir::valid(node.effectIn[ix(EffectDomain::Allocation)]) ||
                ir::valid(node.effectIn[ix(EffectDomain::External)]) ||
                ir::valid(node.effectOut[ix(EffectDomain::Allocation)]) ||
                ir::valid(node.effectOut[ix(EffectDomain::External)])) {
                nfail(node, "Store carries effect edges outside the Mem domain");
            }
            if (node.domain != EffectDomain::Mem) {
                nfail(node, "Store primary domain is not Mem");
            }
            if (node.data.size() != 2) {
                nfail(node, "Store does not take an address and a value");
                break;
            }
            const ir::TypeId address = typeOfNode(node.data[0]);
            const ir::TypeId value = typeOfNode(node.data[1]);
            if (!types_.isPointer(address)) {
                nfail(node, "Store address is not a pointer");
            } else if (types_.info(address).pointee != value) {
                nfail(node, "Store value type does not match the address pointee");
            }
            if (!ir::valid(value) || types_.isVoid(value)) {
                nfail(node, "Store has no sized value type");
            } else {
                const ScalarLayout want = scalarLayoutOf(types_, value);
                if (want.size == 0 || node.accessSize != want.size ||
                    node.accessAlign != want.align) {
                    nfail(node, "Store access size/alignment does not match the "
                                 "reference-profile scalar table");
                }
            }
            break;
        }
        case SOp::Call: {
            requireControl(node);
            if (!node.mergeInputs.empty()) {
                nfail(node, "Call carries merge edges");
            }
            for (const EffectDomain domain : kInUseDomains) {
                if (!ir::valid(node.effectIn[ix(domain)])) {
                    nfail(node, "Call has no effectIn token for an in-use domain");
                }
                if (node.effectOut[ix(domain)] != node.id) {
                    nfail(node, "Call does not produce the token of an in-use "
                                 "domain");
                }
            }
            if (!ir::valid(node.callee)) {
                // Indirect call (v0.3, §16.10): data[0] is the target
                // function-pointer value; effect-token rules are identical
                // to the direct form (checked above).
                if (node.data.empty()) {
                    nfail(node, "indirect Call has no target operand");
                    break;
                }
                const ir::TypeId target = typeOfNode(node.data[0]);
                if (!ir::valid(target) || !types_.isFnPtr(target)) {
                    nfail(node, "indirect Call target is not a "
                                 "function-pointer value");
                    break;
                }
                const std::vector<ir::TypeId> params =
                    types_.fnPtrParams(target);
                if (node.data.size() != params.size() + 1) {
                    nfail(node, "indirect Call argument count does not "
                                 "match the target signature");
                    break;
                }
                for (std::size_t j = 1; j < node.data.size(); ++j) {
                    if (typeOfNode(node.data[j]) != params[j - 1]) {
                        nfail(node, "indirect Call argument #" +
                                        std::to_string(j) +
                                        " type does not match the target "
                                        "signature");
                    }
                }
                const ir::TypeId result = types_.fnPtrReturn(target);
                if (types_.isVoid(result)) {
                    if (ir::valid(node.type)) {
                        nfail(node, "void indirect Call carries a result type");
                    }
                } else if (node.type != result) {
                    nfail(node, "indirect Call result type does not match "
                                 "the target return type");
                }
                break;
            }
            const semantic::FuncInfo* callee =
                findFuncInfo(analysis_, node.callee);
            if (callee == nullptr) {
                nfail(node, "Call callee does not resolve in the semantic "
                             "analysis");
                break;
            }
            if (node.data.size() != callee->paramTypes.size()) {
                nfail(node, "Call argument count does not match the callee "
                             "signature");
            }
            const std::size_t args =
                std::min(node.data.size(), callee->paramTypes.size());
            for (std::size_t j = 0; j < args; ++j) {
                if (typeOfNode(node.data[j]) != callee->paramTypes[j]) {
                    nfail(node, "Call argument #" + std::to_string(j + 1) +
                                    " type does not match the callee parameter "
                                    "type");
                }
            }
            if (types_.isVoid(callee->returnType)) {
                if (ir::valid(node.type)) {
                    nfail(node, "void call carries a result type");
                }
            } else if (node.type != callee->returnType) {
                nfail(node, "Call result type does not match the callee return "
                             "type");
            }
            break;
        }
        case SOp::EffectPhi: {
            requireControl(node);
            if (!node.data.empty()) {
                nfail(node, "EffectPhi carries data edges");
            }
            if (!inUseIndex(ix(node.domain))) {
                nfail(node, "EffectPhi primary domain is outside the in-use "
                             "domain set");
                break;
            }
            if (node.effectOut[ix(node.domain)] != node.id) {
                nfail(node, "EffectPhi does not produce its domain's token");
            }
            for (const EffectDomain domain : kInUseDomains) {
                if (domain != node.domain &&
                    ir::valid(node.effectOut[ix(domain)])) {
                    nfail(node, "EffectPhi produces a token outside its primary "
                                 "domain");
                }
            }
            if (node.mergeInputs.empty()) {
                nfail(node, "EffectPhi merges no tokens");
                break;
            }
            for (const ir::NodeId target : node.mergeInputs) {
                const SNode* producer = nodeAt(target);
                if (producer != nullptr &&
                    producer->effectOut[ix(node.domain)] != producer->id) {
                    nfail(node, "EffectPhi merge input is not a token producer "
                                 "of its domain");
                }
            }
            break;
        }
        case SOp::Return: {
            requireControl(node);
            if (!node.mergeInputs.empty()) {
                nfail(node, "Return carries merge edges");
            }
            for (const EffectDomain domain : kInUseDomains) {
                if (!ir::valid(node.effectIn[ix(domain)])) {
                    nfail(node, "Return has no effectIn token for an in-use "
                                 "domain");
                }
                if (ir::valid(node.effectOut[ix(domain)])) {
                    nfail(node, "Return produces an effect token");
                }
            }
            if (info != nullptr) {
                const std::size_t expected =
                    types_.isVoid(info->returnType) ? std::size_t{0}
                                                     : std::size_t{1};
                if (node.data.size() != expected) {
                    nfail(node, "Return value count does not match the function "
                                 "return type");
                } else if (expected == 1 &&
                           typeOfNode(node.data[0]) != info->returnType) {
                    nfail(node, "Return value type does not match the function "
                                 "return type");
                }
            }
            break;
        }
    }
}

void Checker::runGraph(ir::FunctionId function, const SGraph& graph) {
    graph_ = &graph;
    owner_ = ownerNameOf(function);
    if (findFuncInfo(analysis_, function) == nullptr) {
        gfail("graph", "function id has no semantic record", source::SourceSpan{});
    }
    const std::size_t count = graph.nodes.size();
    if (count == 0) {
        gfail("graph", "function graph has no nodes", source::SourceSpan{});
        return;
    }

    // Exactly one Start (first node) and one End (last node); the graph
    // start names the Start node (§31.2 conventions).
    std::size_t starts = 0;
    std::size_t ends = 0;
    for (const SNode& node : graph.nodes) {
        if (node.op == SOp::Start) {
            ++starts;
        }
        if (node.op == SOp::End) {
            ++ends;
        }
    }
    if (starts != 1) {
        gfail("graph", "graph does not carry exactly one Start node",
              source::SourceSpan{});
    }
    if (ends != 1) {
        gfail("graph", "graph does not carry exactly one End node",
              source::SourceSpan{});
    }
    if (graph.nodes[0].op != SOp::Start) {
        nfail(graph.nodes[0], "the first node is not the Start node");
    }
    if (graph.nodes[count - 1].op != SOp::End) {
        nfail(graph.nodes[count - 1], "the last node is not the End node");
    }
    if (graph.nodes[0].op == SOp::Start && graph.start != graph.nodes[0].id) {
        gfail("graph", "graph start does not name the Start node",
              graph.nodes[0].span);
    }

    const semantic::FuncInfo* info = findFuncInfo(analysis_, function);
    std::vector<ir::NodeId> returnIds;
    for (std::size_t i = 0; i < count; ++i) {
        const SNode& node = graph.nodes[i];
        if (raw(node.id) != static_cast<std::uint32_t>(i + 1)) {
            nfail(node, "node id does not equal its NodeId (index+1)");
        }
        if (!node.span.valid()) {
            nfail(node, "node has no source provenance");
        }
        checkEdges(node, static_cast<std::uint32_t>(i + 1));
        checkOp(node, info);
        if (node.op == SOp::Return) {
            returnIds.push_back(node.id);
        }
    }

    // End.mergeInputs collects exactly the Return nodes.
    const SNode& end = graph.nodes[count - 1];
    if (end.op == SOp::End) {
        for (const ir::NodeId target : end.mergeInputs) {
            const SNode* producer = nodeAt(target);
            if (producer == nullptr || producer->op != SOp::Return) {
                nfail(end, "End merge input is not a Return node");
            }
        }
        for (const ir::NodeId id : returnIds) {
            if (std::find(end.mergeInputs.begin(), end.mergeInputs.end(), id) ==
                end.mergeInputs.end()) {
                nfail(end, "Return node is not collected into the End merge "
                            "inputs");
            }
        }
    }
}

void Checker::runModule() {
    for (std::size_t i = 0; i < module_.functions.size(); ++i) {
        for (std::size_t j = i + 1; j < module_.functions.size(); ++j) {
            if (module_.functions[i].first == module_.functions[j].first) {
                mfail("function #" +
                          std::to_string(raw(module_.functions[i].first)),
                      "module carries more than one graph for a function");
            }
        }
    }
    for (std::size_t i = 0; i < module_.functions.size(); ++i) {
        runGraph(module_.functions[i].first, module_.functions[i].second);
    }
    for (std::size_t i = 0; i < module_.globals.size(); ++i) {
        const auto& entry = module_.globals[i];
        if (!ir::valid(entry.first)) {
            mfail("global #" + std::to_string(i + 1),
                  "global entry has no symbol id");
        }
        if (!ir::valid(entry.second)) {
            mfail("global #" + std::to_string(i + 1),
                  "global entry has no type");
        }
        for (std::size_t j = i + 1; j < module_.globals.size(); ++j) {
            if (module_.globals[j].first == entry.first) {
                mfail("global #" + std::to_string(i + 1),
                      "module global table has a duplicate symbol");
            }
        }
    }
}

}  // namespace

logical::VerificationResult verify(const SoNModule& module,
                                   const ir::TypeTable& types,
                                   const semantic::AnalysisResult& analysis) {
    Checker checker(module, types, analysis);
    checker.runModule();
    const std::vector<Finding> findings = checker.take();
    if (findings.empty()) {
        return logical::VerificationResult{true, ""};
    }
    std::string reason;
    for (std::size_t i = 0; i < findings.size(); ++i) {
        if (i != 0) {
            reason += '\n';
        }
        reason += findings[i].owner + ": " + findings[i].object + ": " +
                  findings[i].invariant;
    }
    return logical::VerificationResult{false, reason};
}

logical::VerificationResult verifyPassTransition(const hir::HModule& input,
                                                 const SoNModule& output) {
    // §28.5 pass-transition check: every function/global of the input
    // survives into the output with matching shape (param counts, return
    // types), and the output fabricates nothing the input does not declare.
    std::vector<std::string> findings;

    for (const hir::HFunction& fn : input.functions) {
        const SGraph* graph = nullptr;
        for (std::size_t i = 0; i < output.functions.size(); ++i) {
            if (output.functions[i].first == fn.function) {
                graph = &output.functions[i].second;
                break;
            }
        }
        if (graph == nullptr) {
            findings.push_back(
                "module: function " + std::to_string(raw(fn.function)) +
                " of the input has no graph in the output");
            continue;
        }
        std::size_t paramNodes = 0;
        for (const SNode& node : graph->nodes) {
            if (node.op == SOp::Param) {
                ++paramNodes;
            }
        }
        if (paramNodes != fn.params.size()) {
            findings.push_back(
                "func @" + fn.name + ": input has " +
                std::to_string(fn.params.size()) +
                " parameters, output graph has " +
                std::to_string(paramNodes) + " Param nodes");
        }
        // v0.3 pass-transition: HIR FnAddr ops survive as SoN FnAddr nodes
        // (same callee multiset) and indirect calls stay indirect (callee
        // still Invalid; the target rides data[0]).
        std::map<ir::FunctionId, std::size_t> fnAddrIn;
        std::size_t indirectIn = 0;
        for (const hir::HRegion& region : fn.regions) {
            for (const hir::HInstr& op : region.ops) {
                if (op.opcode == hir::HOpcode::FnAddr) {
                    ++fnAddrIn[op.callee];
                } else if (op.opcode == hir::HOpcode::Call &&
                           !ir::valid(op.callee)) {
                    ++indirectIn;
                }
            }
        }
        std::map<ir::FunctionId, std::size_t> fnAddrOut;
        std::size_t indirectOut = 0;
        for (const SNode& node : graph->nodes) {
            if (node.op == SOp::FnAddr) {
                ++fnAddrOut[node.callee];
            } else if (node.op == SOp::Call && !ir::valid(node.callee)) {
                ++indirectOut;
            }
        }
        if (fnAddrIn != fnAddrOut) {
            findings.push_back(
                "func @" + fn.name + ": FnAddr nodes differ between the input "
                "and the output");
        }
        if (indirectIn != indirectOut) {
            findings.push_back(
                "func @" + fn.name + ": indirect Call nodes differ between "
                "the input and the output");
        }
        for (const SNode& node : graph->nodes) {
            if (node.op != SOp::Return) {
                continue;
            }
            if (node.data.size() > 1) {
                findings.push_back("func @" + fn.name + ": return #" +
                                    std::to_string(raw(node.id)) +
                                    " carries more than one value");
                continue;
            }
            if (node.data.size() == 1) {
                const SNode* value = nodeAt(*graph, node.data[0]);
                if (value == nullptr || value->type != fn.returnType) {
                    findings.push_back(
                        "func @" + fn.name + ": return #" +
                        std::to_string(raw(node.id)) +
                        " value type differs from the function return type");
                }
            }
        }
    }

    for (std::size_t i = 0; i < output.functions.size(); ++i) {
        const ir::FunctionId function = output.functions[i].first;
        bool found = false;
        for (const hir::HFunction& fn : input.functions) {
            if (fn.function == function) {
                found = true;
                break;
            }
        }
        if (!found) {
            findings.push_back(
                "module: output graph for function " +
                std::to_string(raw(function)) +
                " has no function in the input");
        }
    }

    for (const auto& [symbol, type] : input.globals) {
        const std::pair<ir::SymbolId, ir::TypeId>* found = nullptr;
        for (const auto& entry : output.globals) {
            if (entry.first == symbol) {
                found = &entry;
                break;
            }
        }
        if (found == nullptr) {
            findings.push_back(
                "module: global " + std::to_string(raw(symbol)) +
                " of the input has no global in the output");
        } else if (found->second != type) {
            findings.push_back("global " + std::to_string(raw(symbol)) +
                               ": type differs between input and output");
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
            findings.push_back(
                "module: output global " + std::to_string(raw(entry.first)) +
                " has no global in the input");
        }
    }

    if (findings.empty()) {
        return logical::VerificationResult{true, ""};
    }
    std::string reason;
    for (std::size_t i = 0; i < findings.size(); ++i) {
        if (i != 0) {
            reason += '\n';
        }
        reason += findings[i];
    }
    return logical::VerificationResult{false, reason};
}

}  // namespace infinity::ir::son
