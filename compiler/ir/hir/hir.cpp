// HIR implementation: LogicalIR -> HIR lowering, deterministic dump, verifier.
// Contract basis: INFINITY Design Document v0.4 §27.6 (stage-transition
// contracts: LogicalIR -> HIR lowers source constructs into typed operations
// and structured regions), §28 (common IR infrastructure: typed IDs §28.1,
// arenas §28.2, type table §28.4, verification model §28.5, dumps §28.6),
// §30 (HIR: region model §30.2, operation categories §30.3, structured
// control §30.4, SSA rules §30.5, effect summaries §30.7, calls §30.8,
// invariants §30.10), §32.15 (documented dump style). Representation choice
// recorded in docs/decisions.md: all mutable locals are explicit memory
// slots (Alloca/Load/Store) and loop-carried SSA sets are empty in v0.1.
// IC23-PX Edition 5.2 §8/§12/§15 apply (see file header of hir.hpp).
//
// Representation conventions implemented here (the tracked hir.hpp
// contract leaves them implicit):
//   * RegionId values are 1-based: HFunction::regions[i].id == i+1, and
//     region index 0 is the function body region. RegionId 0 is invalid.
//   * HOpcode::Param instructions appear only as the leading operations of
//     the body region, one per HFunction::params entry, in order, defining
//     exactly the listed (ValueId, TypeId) pairs.
//   * HInstr::intImm of a Cast carries the semantic::ConvKind of the
//     LogicalIR conversion record (§29.7), matching the castConvKind field
//     the SoN/MIR contracts carry forward.
//   * Effects are the exact descriptive class per opcode (§30.7): memory
//     ops are Reads/Writes/Allocates/Frees, calls are Calls except the
//     Malloc/Realloc builtins (Allocates) and Free (Frees); everything else
//     is Pure.
//   * HOpcode::Loop carries at most the two regions of the verified loop
//     shape: regionA is the body (condition test at its top), regionB the
//     optional for-step latch. The body's fall-through and every
//     hir.continue flow into the latch; the latch's valueless Yield is the
//     loop's single back edge, so the step executes exactly once per
//     iteration on both the fall-through and every continue path, and
//     never on break/return exits (the C family rule the interpreter
//     pins). A while loop (or a for without a step) has no latch.
//   * When an If's both sub-regions terminate in Return (recursively), the
//     owning region is closed at that point: statements after the If in
//     that region are unreachable and dropped, mirroring the post-
//     terminator rule for blocks. The region ends in the valueless
//     unreachable-join Yield marker (region 0 of a void function keeps its
//     implicit Return terminator).
//
// LogicalIR node-shape assumptions (the encoding is not fixed by the
// logical_ir.hpp contract; stated here for that reason):
//   * Module operands are top-level Function/GlobalDecl nodes. Function
//     operands are Param nodes followed by one body Block node; a Function
//     without a Block operand is a declaration and is skipped.
//   * VarDecl: symbol, type, operands = [] or [init]; category
//     ReadOnlyPlace means a const binding (SSA value), WritablePlace a
//     mutable slot. GlobalDecl: symbol, type, optional init (the HIR
//     contract has no global-initializer field; initial values are not
//     representable and are dropped, recorded as a contract gap).
//   * Assign operands are [target place, value]; target places are SymRead
//     (symbol), Deref (pointer value), Index/PtrOffset (base, index).
//   * If operands are [cond, thenBlock, elseBlock?]. While: [cond, body].
//     For: exactly [init, cond, step, body] with NodeId 0 (Invalid) marking
//     absent parts. Block operands are statements in order.
//   * Unary intImm carries frontend::UnaryOp; Binary intImm carries
//     frontend::BinaryOp (the only integer field the tracked contract
//     offers). Conv/CastAs carry convKind. Call: function field is the
//     callee, operands are the arguments.
//
// v0.3 additions (Design §16.8/§16.10, PROPOSED; recorded decisions):
//   * LOp::DistinctDecl (like StructDecl/UnionDecl/EnumDecl/ExternFn and
//     every other declaration node) has no HIR counterpart: HModule holds
//     only functions and globals, so the node is dropped here and the
//     function/global correspondence is unaffected (distinct decls are
//     neither). The distinct TypeId itself keeps flowing through results,
//     storeType, params, and returns — HIR never unwraps it (layout is
//     §30.9 a downstream concern; no byte sizes exist here).
//   * LOp::FnAddr lowers to HOpcode::FnAddr (callee = the FunctionId,
//     result type = the fn-ptr type, effect Pure: code identity, no
//     memory access).
//   * Indirect LOp::Call (function == Invalid, operands[0] = callee value)
//     lowers to a HIR Call with callee Invalid and the target value as
//     operands[0], arguments after it; the signature is taken from the
//     fn-ptr type of operands[0]; the effect summary is Calls, the same
//     conservative rule as a direct call (§30.7).
#include "compiler/ir/hir/hir.hpp"

#include <algorithm>
#include <cstdio>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace infinity::ir::hir {

namespace {

using logical::LNode;
using logical::LOp;
using semantic::ConvKind;

// ---------------------------------------------------------------------------
// Small shared helpers.
// ---------------------------------------------------------------------------

const LNode* getNode(const logical::LogicalModule& m, ir::NodeId id) {
    const std::size_t index = static_cast<std::size_t>(id);
    if (index == 0 || index > m.nodes.size()) {
        return nullptr;
    }
    return &m.nodes[index - 1];  // NodeId is 1-based per logical_ir.hpp.
}

ir::NodeId childAt(const LNode& n, std::size_t i) {
    if (i >= n.operands.size()) {
        return ir::NodeId::Invalid;
    }
    return n.operands[i];
}

// Local stand-ins for AnalysisResult::findFunction/findBuiltin: those member
// functions live in compiler/semantic/semantic.cpp (a concurrent wave-1
// deliverable that is not part of this stage's standalone build set). The
// functions vector is public data; scanning it here keeps this translation
// unit linkable on its own and returns the same records.
const semantic::FuncInfo* findFuncInfo(const semantic::AnalysisResult& a,
                                       ir::FunctionId id) {
    for (const semantic::FuncInfo& f : a.functions) {
        if (f.id == id) {
            return &f;
        }
    }
    return nullptr;
}

std::string valueName(ir::ValueId v) {
    return "%v" + std::to_string(static_cast<unsigned long long>(v));
}
std::string symbolName(ir::SymbolId s) {
    return "@s" + std::to_string(static_cast<unsigned long long>(s));
}
std::string functionName(const HModule& m, ir::FunctionId f) {
    for (const HFunction& fn : m.functions) {
        if (fn.function == f) {
            return "@" + fn.name;
        }
    }
    return "@f" + std::to_string(static_cast<unsigned long long>(f));
}

// Deterministic double rendering (round-trippable %.17g, C locale default).
std::string formatDouble(double v) {
    char buffer[40];
    const int written = std::snprintf(buffer, sizeof(buffer), "%.17g", v);
    if (written <= 0) {
        return "0";
    }
    return std::string(buffer, static_cast<std::size_t>(written));
}

// ---------------------------------------------------------------------------
// LogicalIR -> HIR lowering (§27.6, §30).
// ---------------------------------------------------------------------------

class FunctionLowering {
public:
    FunctionLowering(const logical::LogicalModule& m,
                     const semantic::AnalysisResult& a, ir::TypeTable& t,
                     diag::DiagnosticEngine& d)
        : module_(m), analysis_(a), types_(t), diags_(d) {}

    bool run(const LNode& fnNode, HFunction& out);

    // Globals visible to this function (symbol -> declared type), set by
    // lowerToHIR after the module-level pass, before run().
    void setGlobals(const std::unordered_map<ir::SymbolId, ir::TypeId>& globals) {
        globalTypes_ = globals;
    }

private:
    struct Binding {
        bool isSlot{false};
        ir::ValueId value{ir::ValueId::Invalid};
        ir::TypeId type{ir::TypeId::Invalid};
    };

    void fail(source::SourceSpan span, const std::string& message) {
        failed_ = true;
        diag::Diagnostic d;
        d.severity = diag::Severity::Error;
        d.code = diag::DiagCode::IrLoweringError;
        d.span = span;
        d.message = "hir lowering: " + message;
        diags_.report(std::move(d));
    }

    ir::ValueId newValue() { return ir::ValueId(nextValue_++); }
    std::size_t newRegion() {
        fn_->regions.emplace_back();
        fn_->regions.back().id =
            ir::RegionId(static_cast<std::uint32_t>(fn_->regions.size()));
        return fn_->regions.size() - 1;
    }
    void emit(std::size_t rIdx, HInstr op) {
        fn_->regions[rIdx].ops.push_back(std::move(op));
    }
    void setTerm(std::size_t rIdx, HTerm term) {
        fn_->regions[rIdx].term = std::move(term);
        terminated_.insert(rIdx);
    }
    bool terminated(std::size_t rIdx) const {
        return terminated_.count(rIdx) != 0;
    }
    ir::TypeId typeOf(ir::ValueId v) const {
        const auto it = valueTypes_.find(v);
        return it == valueTypes_.end() ? ir::TypeId::Invalid : it->second;
    }
    void defineValue(ir::ValueId v, ir::TypeId t) { valueTypes_[v] = t; }

    // --- op emitters -------------------------------------------------------
    ir::ValueId emitConstInt(std::size_t r, ir::TypeId t, std::int64_t imm,
                             source::SourceSpan span) {
        const ir::ValueId v = newValue();
        HInstr op;
        op.opcode = HOpcode::ConstInt;
        op.result = v;
        op.type = t;
        op.intImm = imm;
        op.effect = Effect::Pure;
        op.span = span;
        emit(r, op);
        defineValue(v, t);
        return v;
    }
    ir::ValueId emitConstBool(std::size_t r, bool imm, source::SourceSpan span) {
        const ir::ValueId v = newValue();
        HInstr op;
        op.opcode = HOpcode::ConstBool;
        op.result = v;
        op.type = types_.prim(ir::PrimKind::Bool);
        op.boolImm = imm;
        op.effect = Effect::Pure;
        op.span = span;
        emit(r, op);
        defineValue(v, types_.prim(ir::PrimKind::Bool));
        return v;
    }
    ir::ValueId emitLoad(std::size_t r, ir::ValueId addr, ir::TypeId elem,
                         source::SourceSpan span) {
        const ir::ValueId v = newValue();
        HInstr op;
        op.opcode = HOpcode::Load;
        op.result = v;
        op.operands = {addr};
        op.type = elem;
        op.storeType = elem;
        op.effect = Effect::Reads;
        op.span = span;
        emit(r, op);
        defineValue(v, elem);
        return v;
    }
    void emitStore(std::size_t r, ir::ValueId addr, ir::ValueId val,
                   ir::TypeId elem, source::SourceSpan span) {
        HInstr op;
        op.opcode = HOpcode::Store;
        op.operands = {addr, val};
        op.storeType = elem;
        op.effect = Effect::Writes;
        op.span = span;
        emit(r, op);
    }
    ir::ValueId emitGlobalRef(std::size_t r, ir::SymbolId sym, ir::TypeId t,
                              source::SourceSpan span) {
        const ir::ValueId v = newValue();
        HInstr op;
        op.opcode = HOpcode::GlobalRef;
        op.result = v;
        op.type = t;
        op.symbol = sym;
        op.effect = Effect::Pure;
        op.span = span;
        emit(r, op);
        defineValue(v, t);
        return v;
    }

    // --- statement and expression lowering ---------------------------------
    void lowerBlockInto(std::size_t rIdx, const LNode& block);
    bool allPathsReturned(std::size_t rIdx);
    bool regionClosedByReturn(std::size_t rIdx);
    void lowerStmt(std::size_t rIdx, const LNode& stmt);
    ir::ValueId lowerExpr(std::size_t rIdx, const LNode& expr);
    ir::ValueId lowerShortCircuit(std::size_t rIdx, const LNode& n, bool isAnd);
    ir::ValueId emitBinary(std::size_t rIdx, const LNode& n);
    ir::ValueId emitCall(std::size_t rIdx, const LNode& n);
    ir::ValueId emitIndirectCall(std::size_t rIdx, const LNode& n);
    ir::ValueId placeAddress(std::size_t rIdx, const LNode& place,
                             ir::TypeId& elemType);

    void prescanSymbolNeeds(const LNode& root);

    const logical::LogicalModule& module_;
    const semantic::AnalysisResult& analysis_;
    ir::TypeTable& types_;
    diag::DiagnosticEngine& diags_;
    HFunction* fn_{nullptr};
    std::uint32_t nextValue_{1};
    std::unordered_map<ir::ValueId, ir::TypeId> valueTypes_;
    std::unordered_map<ir::SymbolId, Binding> env_;
    std::unordered_map<ir::SymbolId, ir::TypeId> globalTypes_;
    std::unordered_set<std::size_t> terminated_;
    std::unordered_set<ir::SymbolId> assigned_;   // needs a slot (written)
    std::unordered_set<ir::SymbolId> addrTaken_;  // needs a slot (address-of)
    bool failed_{false};
};

bool FunctionLowering::run(const LNode& fnNode, HFunction& out) {
    fn_ = &out;
    const semantic::FuncInfo* info =
        findFuncInfo(analysis_, fnNode.function);
    if (info == nullptr) {
        fail(fnNode.span, "function id has no semantic record");
        return false;
    }
    out.function = fnNode.function;
    out.name = info->name;
    out.returnType = info->returnType;
    out.span = fnNode.span;

    // Separate Param operands from the trailing body Block.
    std::vector<const LNode*> params;
    const LNode* body = nullptr;
    for (const ir::NodeId id : fnNode.operands) {
        const LNode* child = getNode(module_, id);
        if (child == nullptr) {
            continue;
        }
        if (child->op == LOp::Param) {
            params.push_back(child);
        } else if (child->op == LOp::Block) {
            body = child;
        }
    }

    // Symbols written anywhere in the body, or whose address is taken, need
    // explicit memory slots (docs/decisions.md HIR row).
    if (body != nullptr) {
        prescanSymbolNeeds(fnNode);
    }

    out.regions.emplace_back();  // region 0: body region
    out.regions[0].id = ir::RegionId(1);

    for (const LNode* p : params) {
        const ir::ValueId v = newValue();
        out.params.emplace_back(v, p->type);
        HInstr op;
        op.opcode = HOpcode::Param;
        op.result = v;
        op.type = p->type;
        op.effect = Effect::Pure;
        op.span = p->span;
        emit(0, op);
        defineValue(v, p->type);
        if (assigned_.count(p->symbol) != 0 || addrTaken_.count(p->symbol) != 0) {
            const ir::ValueId slot = newValue();
            HInstr alloca;
            alloca.opcode = HOpcode::Alloca;
            alloca.result = slot;
            alloca.type = types_.pointerTo(p->type, false);
            alloca.storeType = p->type;
            alloca.effect = Effect::Allocates;
            alloca.span = p->span;
            emit(0, alloca);
            defineValue(slot, alloca.type);
            emitStore(0, slot, v, p->type, p->span);
            env_[p->symbol] = Binding{true, slot, p->type};
        } else {
            env_[p->symbol] = Binding{false, v, p->type};
        }
    }

    if (body == nullptr) {
        fail(fnNode.span, "function has no body block to lower");
        return false;
    }
    lowerBlockInto(0, *body);
    if (failed_) {
        return false;
    }
    if (!terminated(0)) {
        if (types_.isVoid(out.returnType)) {
            HTerm term;
            term.kind = TermKind::Return;
            term.span = body->span;
            setTerm(0, term);
        } else if (allPathsReturned(0)) {
            // Every control path already returned (e.g. an if/else whose both
            // regions end in Return): the join after the last op is
            // unreachable. Region 0 still needs exactly one terminator, so it
            // ends in a valueless Yield as the documented unreachable-join
            // marker (docs/decisions.md "HIR all-paths return"); downstream
            // stages lower it to Unreachable.
            HTerm term;
            term.kind = TermKind::Yield;
            term.span = body->span;
            setTerm(0, term);
        } else {
            fail(body->span,
                 "function may fall off its end without a return");
            return false;
        }
    }
    return true;
}

// True when every path through the region's ops terminates in a Return:
// the last op is an If whose both referenced regions terminate in Return
// (recursively; §30.4 structured control). Loops never prove termination
// of an enclosing region because they can fall through.
bool FunctionLowering::allPathsReturned(std::size_t rIdx) {
    const HRegion& region = fn_->regions[rIdx];
    if (region.ops.empty()) {
        return false;
    }
    const HInstr& last = region.ops.back();
    if (last.opcode != HOpcode::If) {
        return false;
    }
    // Region ids are index+1 in this lowering (newRegion() assigns them).
    const std::uint32_t idA =
        static_cast<std::uint32_t>(last.regionA);
    const std::size_t rA = idA >= 1 ? static_cast<std::size_t>(idA - 1) : 0;
    if (idA < 1 || rA >= fn_->regions.size()) {
        return false;
    }
    const bool both = ir::valid(last.regionB);
    const std::uint32_t idB =
        static_cast<std::uint32_t>(last.regionB);
    const std::size_t rB = idB >= 1 ? static_cast<std::size_t>(idB - 1) : 0;
    if (both && (idB < 1 || rB >= fn_->regions.size())) {
        return false;
    }
    const HRegion& thenRegion = fn_->regions[rA];
    const bool thenReturns = thenRegion.term.kind == TermKind::Return ||
                             (thenRegion.term.kind == TermKind::Yield &&
                              thenRegion.term.values.empty() &&
                              regionClosedByReturn(rA));
    if (!thenReturns) {
        return false;
    }
    if (!both) {
        return false;  // no else region: the join is reachable
    }
    const HRegion& elseRegion = fn_->regions[rB];
    return elseRegion.term.kind == TermKind::Return ||
           (elseRegion.term.kind == TermKind::Yield &&
            elseRegion.term.values.empty() && regionClosedByReturn(rB));
}

// True when the region's terminator is the valueless unreachable-join Yield
// emitted by allPathsReturned handling in a nested function walk (the
// recursive closure marker).
bool FunctionLowering::regionClosedByReturn(std::size_t rIdx) {
    return allPathsReturned(rIdx);
}

void FunctionLowering::prescanSymbolNeeds(const LNode& root) {
    std::vector<const LNode*> stack{&root};
    std::unordered_set<const LNode*> visited;
    while (!stack.empty()) {
        const LNode* n = stack.back();
        stack.pop_back();
        if (n == nullptr || !visited.insert(n).second) {
            continue;
        }
        if (n->op == LOp::Assign && n->operands.size() >= 1) {
            const LNode* target = getNode(module_, n->operands[0]);
            if (target != nullptr && target->op == LOp::SymRead &&
                ir::valid(target->symbol)) {
                assigned_.insert(target->symbol);
            }
        }
        if (n->op == LOp::AddrOf) {
            ir::SymbolId symbol = n->symbol;
            if (!ir::valid(symbol) && !n->operands.empty()) {
                const LNode* inner = getNode(module_, n->operands[0]);
                if (inner != nullptr && inner->op == LOp::SymRead) {
                    symbol = inner->symbol;
                }
            }
            if (ir::valid(symbol)) {
                addrTaken_.insert(symbol);
            }
        }
        for (const ir::NodeId id : n->operands) {
            const LNode* child = getNode(module_, id);
            if (child != nullptr) {
                stack.push_back(child);
            }
        }
    }
}

void FunctionLowering::lowerBlockInto(std::size_t rIdx, const LNode& block) {
    for (const ir::NodeId id : block.operands) {
        if (terminated(rIdx)) {
            break;  // statements after a terminator are unreachable; dropped
        }
        const LNode* stmt = getNode(module_, id);
        if (stmt == nullptr) {
            fail(block.span, "block references an invalid statement node");
            return;
        }
        lowerStmt(rIdx, *stmt);
        if (failed_) {
            return;
        }
    }
}

void FunctionLowering::lowerStmt(std::size_t rIdx, const LNode& stmt) {
    switch (stmt.op) {
        case LOp::Block: {
            lowerBlockInto(rIdx, stmt);
            return;
        }
        case LOp::VarDecl: {
            const ir::TypeId declared = stmt.type;
            if (!ir::valid(declared) || types_.isVoid(declared)) {
                fail(stmt.span, "local declaration has no usable type");
                return;
            }
            ir::ValueId init = ir::ValueId::Invalid;
            const LNode* initNode = getNode(module_, childAt(stmt, 0));
            if (initNode != nullptr) {
                init = lowerExpr(rIdx, *initNode);
                if (failed_) {
                    return;
                }
                if (typeOf(init) != declared) {
                    fail(stmt.span, "initializer type does not match the declared local type");
                    return;
                }
            }
            const bool isConst = stmt.category == logical::LValueCategory::ReadOnlyPlace;
            const bool needsSlot =
                !isConst || addrTaken_.count(stmt.symbol) != 0;
            if (needsSlot) {
                const ir::ValueId slot = newValue();
                HInstr op;
                op.opcode = HOpcode::Alloca;
                op.result = slot;
                op.type = types_.pointerTo(declared, false);
                op.storeType = declared;
                op.effect = Effect::Allocates;
                op.span = stmt.span;
                emit(rIdx, op);
                defineValue(slot, op.type);
                if (ir::valid(init)) {
                    emitStore(rIdx, slot, init, declared, stmt.span);
                }
                env_[stmt.symbol] = Binding{true, slot, declared};
            } else {
                if (!ir::valid(init)) {
                    fail(stmt.span, "const local requires an initializer");
                    return;
                }
                env_[stmt.symbol] = Binding{false, init, declared};
            }
            return;
        }
        case LOp::Assign: {
            const LNode* valueNode = getNode(module_, childAt(stmt, 1));
            const LNode* placeNode = getNode(module_, childAt(stmt, 0));
            if (valueNode == nullptr || placeNode == nullptr) {
                fail(stmt.span, "assignment is missing its place or value");
                return;
            }
            const ir::ValueId value = lowerExpr(rIdx, *valueNode);
            if (failed_) {
                return;
            }
            ir::TypeId elem = ir::TypeId::Invalid;
            const ir::ValueId addr = placeAddress(rIdx, *placeNode, elem);
            if (failed_ || !ir::valid(addr)) {
                return;
            }
            if (typeOf(value) != elem) {
                fail(stmt.span, "assignment value type does not match the place type");
                return;
            }
            emitStore(rIdx, addr, value, elem, stmt.span);
            return;
        }
        case LOp::ExprStmt: {
            const LNode* inner = getNode(module_, childAt(stmt, 0));
            if (inner == nullptr) {
                fail(stmt.span, "expression statement has no expression");
                return;
            }
            // The LogicalIR wraps assignments (and compound-assign
            // desugarings) in ExprStmt nodes; an assignment is a statement
            // (§29.5), so lower it as one instead of as an expression.
            if (inner->op == LOp::Assign) {
                lowerStmt(rIdx, *inner);
                return;
            }
            lowerExpr(rIdx, *inner);
            return;
        }
        case LOp::If: {
            const LNode* cond = getNode(module_, childAt(stmt, 0));
            const LNode* thenBlock = getNode(module_, childAt(stmt, 1));
            const LNode* elseBlock = getNode(module_, childAt(stmt, 2));
            if (cond == nullptr || thenBlock == nullptr) {
                fail(stmt.span, "if statement is missing its condition or then block");
                return;
            }
            const ir::ValueId c = lowerExpr(rIdx, *cond);
            if (failed_) {
                return;
            }
            if (!types_.isBool(typeOf(c))) {
                fail(stmt.span, "if condition is not a bool value");
                return;
            }
            const std::size_t rThen = newRegion();
            const std::size_t rElse = elseBlock != nullptr ? newRegion() : 0;
            HInstr op;
            op.opcode = HOpcode::If;
            op.operands = {c};
            op.effect = Effect::Pure;
            op.regionA =
                ir::RegionId(static_cast<std::uint32_t>(rThen + 1));
            op.regionB = elseBlock != nullptr
                             ? ir::RegionId(static_cast<std::uint32_t>(rElse + 1))
                             : ir::RegionId::Invalid;
            op.span = stmt.span;
            emit(rIdx, op);
            lowerBlockInto(rThen, *thenBlock);
            if (!terminated(rThen)) {
                HTerm term;
                term.kind = TermKind::Yield;
                term.span = thenBlock->span;
                setTerm(rThen, term);
            }
            if (elseBlock != nullptr) {
                lowerBlockInto(rElse, *elseBlock);
                if (!terminated(rElse)) {
                    HTerm term;
                    term.kind = TermKind::Yield;
                    term.span = elseBlock->span;
                    setTerm(rElse, term);
                }
            }
            if (allPathsReturned(rIdx)) {
                // Both sub-regions ended in Return (recursively): every path
                // out of this statement has already returned and the join
                // is unreachable. Close the region so statements after this
                // if are dropped as unreachable (lowerBlockInto's rule) —
                // the same valueless unreachable-join Yield marker run()
                // emits, except the function body of a void function, which
                // keeps its documented implicit Return terminator.
                HTerm term;
                term.span = stmt.span;
                term.kind = (rIdx == 0 && types_.isVoid(fn_->returnType))
                                 ? TermKind::Return
                                 : TermKind::Yield;
                setTerm(rIdx, term);
            }
            return;
        }
        case LOp::While:
        case LOp::For: {
            // While: [cond, body]. For: [init, cond, step, body], NodeId 0
            // marks an absent part. Both lower to one hir.loop whose body
            // region tests the condition at its top (§30.4). The for-step
            // lowers into a dedicated latch region, the loop's second
            // region (regionB): the body's fall-through and every
            // hir.continue in the body flow into the latch, and only the
            // latch's Yield is the back edge. The step therefore executes
            // exactly once per iteration on both the fall-through and every
            // continue path, and never on break/return exits — the C family
            // rule the interpreter pins. A while loop (or a for without a
            // step) has no latch region.
            const bool isFor = stmt.op == LOp::For;
            const LNode* initNode =
                isFor ? getNode(module_, childAt(stmt, 0)) : nullptr;
            const LNode* condNode =
                getNode(module_, isFor ? childAt(stmt, 1) : childAt(stmt, 0));
            const LNode* stepNode =
                isFor ? getNode(module_, childAt(stmt, 2)) : nullptr;
            const LNode* bodyBlock =
                getNode(module_, isFor ? childAt(stmt, 3) : childAt(stmt, 1));
            if (bodyBlock == nullptr) {
                fail(stmt.span, "loop is missing its body block");
                return;
            }
            if (initNode != nullptr && !terminated(rIdx)) {
                if (initNode->op == LOp::VarDecl || initNode->op == LOp::Assign ||
                    initNode->op == LOp::ExprStmt) {
                    lowerStmt(rIdx, *initNode);
                } else {
                    lowerExpr(rIdx, *initNode);
                }
                if (failed_) {
                    return;
                }
            }
            const std::size_t rBody = newRegion();
            const std::size_t rLatch =
                stepNode != nullptr ? newRegion() : std::size_t{0};
            HInstr loop;
            loop.opcode = HOpcode::Loop;
            loop.effect = Effect::Pure;
            loop.regionA =
                ir::RegionId(static_cast<std::uint32_t>(rBody + 1));
            loop.regionB = rLatch != 0
                               ? ir::RegionId(static_cast<std::uint32_t>(rLatch + 1))
                               : ir::RegionId::Invalid;
            loop.span = stmt.span;
            emit(rIdx, loop);
            if (condNode != nullptr) {
                const ir::ValueId c = lowerExpr(rBody, *condNode);
                if (failed_) {
                    return;
                }
                if (!types_.isBool(typeOf(c))) {
                    fail(stmt.span, "loop condition is not a bool value");
                    return;
                }
                // hir.if %c { } else { hir.break }
                const std::size_t rThen = newRegion();
                const std::size_t rElse = newRegion();
                fn_->regions[rThen].term.kind = TermKind::Yield;
                fn_->regions[rThen].term.span = stmt.span;
                fn_->regions[rElse].term.kind = TermKind::Break;
                fn_->regions[rElse].term.span = stmt.span;
                terminated_.insert(rThen);
                terminated_.insert(rElse);
                HInstr guard;
                guard.opcode = HOpcode::If;
                guard.operands = {c};
                guard.effect = Effect::Pure;
                guard.regionA =
                    ir::RegionId(static_cast<std::uint32_t>(rThen + 1));
                guard.regionB =
                    ir::RegionId(static_cast<std::uint32_t>(rElse + 1));
                guard.span = stmt.span;
                emit(rBody, guard);
            }
            lowerBlockInto(rBody, *bodyBlock);
            if (failed_) {
                return;
            }
            if (rLatch != 0) {
                // The latch holds the step. It is lowered unconditionally:
                // even when the body never falls through, a hir.continue
                // path can still reach the latch (the step must run there).
                if (stepNode->op == LOp::Assign || stepNode->op == LOp::ExprStmt ||
                    stepNode->op == LOp::VarDecl) {
                    lowerStmt(rLatch, *stepNode);
                } else {
                    lowerExpr(rLatch, *stepNode);
                }
                if (failed_) {
                    return;
                }
                if (!terminated(rLatch)) {
                    // The latch's valueless Yield is the loop's back edge.
                    HTerm term;
                    term.kind = TermKind::Yield;
                    term.span = stepNode->span;
                    setTerm(rLatch, term);
                }
            }
            if (!terminated(rBody)) {
                // The body's fall-through flows into the latch when one
                // exists, otherwise straight to the loop's back edge.
                HTerm term;
                term.kind = TermKind::Yield;
                term.span = bodyBlock->span;
                setTerm(rBody, term);
            }
            return;
        }
        case LOp::Return: {
            const LNode* valueNode = getNode(module_, childAt(stmt, 0));
            HTerm term;
            term.kind = TermKind::Return;
            term.span = stmt.span;
            if (valueNode != nullptr) {
                const ir::ValueId v = lowerExpr(rIdx, *valueNode);
                if (failed_) {
                    return;
                }
                if (typeOf(v) != fn_->returnType) {
                    fail(stmt.span, "return value type does not match the function return type");
                    return;
                }
                term.values = {v};
            }
            setTerm(rIdx, term);
            return;
        }
        case LOp::Break: {
            HTerm term;
            term.kind = TermKind::Break;
            term.span = stmt.span;
            setTerm(rIdx, term);
            return;
        }
        case LOp::Continue: {
            HTerm term;
            term.kind = TermKind::Continue;
            term.span = stmt.span;
            setTerm(rIdx, term);
            return;
        }
        default: {
            // Defensive: expression in statement position (e.g. a call).
            lowerExpr(rIdx, stmt);
            return;
        }
    }
}

ir::ValueId FunctionLowering::placeAddress(std::size_t rIdx, const LNode& place,
                                           ir::TypeId& elemType) {
    switch (place.op) {
        case LOp::SymRead: {
            const auto it = env_.find(place.symbol);
            if (it != env_.end()) {
                if (!it->second.isSlot) {
                    fail(place.span,
                         "assignment target is an immutable SSA binding");
                    return ir::ValueId::Invalid;
                }
                elemType = it->second.type;
                return it->second.value;
            }
            const auto global = globalTypes_.find(place.symbol);
            if (global != globalTypes_.end()) {
                const ir::TypeId ptr =
                    types_.pointerTo(global->second, false);
                const ir::ValueId addr =
                    emitGlobalRef(rIdx, place.symbol, ptr, place.span);
                elemType = global->second;
                return addr;
            }
            fail(place.span, "assignment target symbol is not bound");
            return ir::ValueId::Invalid;
        }
        case LOp::Deref: {
            const LNode* ptrNode = getNode(module_, childAt(place, 0));
            if (ptrNode == nullptr) {
                fail(place.span, "dereference place has no pointer operand");
                return ir::ValueId::Invalid;
            }
            const ir::ValueId p = lowerExpr(rIdx, *ptrNode);
            if (failed_) {
                return ir::ValueId::Invalid;
            }
            const ir::TypeId pt = typeOf(p);
            if (!types_.isPointer(pt)) {
                fail(place.span, "dereference place base is not a pointer");
                return ir::ValueId::Invalid;
            }
            elemType = types_.info(pt).pointee;
            return p;
        }
        case LOp::Index:
        case LOp::PtrOffset: {
            const LNode* baseNode = getNode(module_, childAt(place, 0));
            const LNode* indexNode = getNode(module_, childAt(place, 1));
            if (baseNode == nullptr || indexNode == nullptr) {
                fail(place.span, "indexed place needs a base and an index");
                return ir::ValueId::Invalid;
            }
            const ir::ValueId b = lowerExpr(rIdx, *baseNode);
            const ir::ValueId i = lowerExpr(rIdx, *indexNode);
            if (failed_) {
                return ir::ValueId::Invalid;
            }
            const ir::TypeId bt = typeOf(b);
            if (!types_.isPointer(bt) || !types_.isIntegral(typeOf(i))) {
                fail(place.span, "indexed place operands have wrong types");
                return ir::ValueId::Invalid;
            }
            const ir::ValueId addr = newValue();
            HInstr op;
            op.opcode = HOpcode::PtrOffset;
            op.result = addr;
            op.operands = {b, i};
            op.type = bt;
            op.effect = Effect::Pure;
            op.span = place.span;
            emit(rIdx, op);
            defineValue(addr, bt);
            elemType = types_.info(bt).pointee;
            return addr;
        }
        case LOp::Member: {
            // v0.2 `base.field` place: the field is addressed through the
            // base place's address (§29.5). Member identity resolves through
            // the TypeTable; the byte offset is a target-layout concern and
            // is computed downstream (pinned reference-profile facts).
            const LNode* baseNode = getNode(module_, childAt(place, 0));
            if (baseNode == nullptr) {
                fail(place.span, "member place has no base operand");
                return ir::ValueId::Invalid;
            }
            ir::TypeId baseElem = ir::TypeId::Invalid;
            const ir::ValueId baseAddr = placeAddress(rIdx, *baseNode, baseElem);
            if (failed_ || !ir::valid(baseAddr)) {
                return ir::ValueId::Invalid;
            }
            if (!types_.isStruct(baseElem) && !types_.isUnion(baseElem)) {
                fail(place.span, "member place base is not a struct or union");
                return ir::ValueId::Invalid;
            }
            const ir::TypeRecord& record = types_.info(baseElem);
            if (place.intImm < 0 ||
                place.intImm >= static_cast<std::int64_t>(record.members.size())) {
                fail(place.span, "member index is out of range for the base type");
                return ir::ValueId::Invalid;
            }
            const ir::TypeId memberType =
                record.members[static_cast<std::size_t>(place.intImm)];
            const ir::ValueId addr = newValue();
            HInstr op;
            op.opcode = HOpcode::MemberAddr;
            op.result = addr;
            op.operands = {baseAddr};
            op.type = types_.pointerTo(memberType, false);
            op.intImm = place.intImm;
            op.effect = Effect::Pure;
            op.span = place.span;
            emit(rIdx, op);
            defineValue(addr, op.type);
            elemType = memberType;
            return addr;
        }
        default:
            fail(place.span, "unsupported assignment place form");
            return ir::ValueId::Invalid;
    }
}

ir::ValueId FunctionLowering::emitCall(std::size_t rIdx, const LNode& n) {
    if (!ir::valid(n.function)) {
        // v0.3 indirect call (§16.10; logical_ir.hpp Call contract).
        return emitIndirectCall(rIdx, n);
    }
    const semantic::FuncInfo* info = findFuncInfo(analysis_, n.function);
    if (info == nullptr) {
        fail(n.span, "call callee has no semantic function record");
        return ir::ValueId::Invalid;
    }
    if (n.operands.size() != info->paramTypes.size()) {
        fail(n.span, "call argument count does not match the callee signature");
        return ir::ValueId::Invalid;
    }
    std::vector<ir::ValueId> args;
    args.reserve(n.operands.size());
    for (const ir::NodeId id : n.operands) {
        const LNode* argNode = getNode(module_, id);
        if (argNode == nullptr) {
            fail(n.span, "call argument references an invalid node");
            return ir::ValueId::Invalid;
        }
        const ir::ValueId a = lowerExpr(rIdx, *argNode);
        if (failed_) {
            return ir::ValueId::Invalid;
        }
        args.push_back(a);
    }
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (typeOf(args[i]) != info->paramTypes[i]) {
            fail(n.span, "call argument type does not match the parameter type");
            return ir::ValueId::Invalid;
        }
    }
    HInstr op;
    op.opcode = HOpcode::Call;
    op.operands = std::move(args);
    op.callee = n.function;
    op.effect = Effect::Calls;
    if (info->isBuiltin) {
        if (info->name == "Malloc" || info->name == "Realloc") {
            op.effect = Effect::Allocates;
        } else if (info->name == "Free") {
            op.effect = Effect::Frees;
        }
    }
    op.span = n.span;
    if (!types_.isVoid(info->returnType)) {
        op.result = newValue();
        op.type = info->returnType;
    }
    emit(rIdx, op);
    if (ir::valid(op.result)) {
        defineValue(op.result, op.type);
        return op.result;
    }
    // A void call produces no value; yield the sentinel only internally.
    return ir::ValueId::Invalid;
}

ir::ValueId FunctionLowering::emitIndirectCall(std::size_t rIdx, const LNode& n) {
    // v0.3 indirect call (§16.10): operands[0] is the callee fn-ptr value,
    // operands[1..] the arguments. The callee value lowers FIRST
    // (§29.6 evaluation order), then the arguments left-to-right. The
    // signature, argument types, and result type are taken from the fn-ptr
    // type of the callee value (the semantic layer's conversions were
    // materialized as LogicalIR Conv nodes upstream, so after lowering the
    // argument types match the signature exactly — no conversion
    // re-derivation happens here).
    if (n.operands.empty()) {
        fail(n.span, "indirect call has no callee operand");
        return ir::ValueId::Invalid;
    }
    const LNode* calleeNode = getNode(module_, n.operands[0]);
    if (calleeNode == nullptr) {
        fail(n.span, "indirect call callee references an invalid node");
        return ir::ValueId::Invalid;
    }
    const ir::ValueId callee = lowerExpr(rIdx, *calleeNode);
    if (failed_) {
        return ir::ValueId::Invalid;
    }
    const ir::TypeId calleeType = typeOf(callee);
    if (!ir::valid(calleeType) || !types_.isFnPtr(calleeType)) {
        fail(n.span, "indirect call callee is not a function-pointer value");
        return ir::ValueId::Invalid;
    }
    const std::vector<ir::TypeId> params = types_.fnPtrParams(calleeType);
    const ir::TypeId ret = types_.fnPtrReturn(calleeType);
    if (n.operands.size() != params.size() + 1) {
        fail(n.span, "indirect call argument count does not match the function-pointer signature");
        return ir::ValueId::Invalid;
    }
    std::vector<ir::ValueId> args;
    args.reserve(params.size());
    for (std::size_t i = 1; i < n.operands.size(); ++i) {
        const LNode* argNode = getNode(module_, n.operands[i]);
        if (argNode == nullptr) {
            fail(n.span, "indirect call argument references an invalid node");
            return ir::ValueId::Invalid;
        }
        const ir::ValueId a = lowerExpr(rIdx, *argNode);
        if (failed_) {
            return ir::ValueId::Invalid;
        }
        args.push_back(a);
    }
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (typeOf(args[i]) != params[i]) {
            fail(n.span, "indirect call argument type does not match the function-pointer parameter type");
            return ir::ValueId::Invalid;
        }
    }
    HInstr op;
    op.opcode = HOpcode::Call;
    op.operands.push_back(callee);
    op.operands.insert(op.operands.end(), args.begin(), args.end());
    op.callee = ir::FunctionId::Invalid;
    op.effect = Effect::Calls;  // same conservative summary as a direct call (§30.7)
    op.span = n.span;
    if (!types_.isVoid(ret)) {
        op.result = newValue();
        op.type = ret;
    }
    emit(rIdx, op);
    if (ir::valid(op.result)) {
        defineValue(op.result, op.type);
        return op.result;
    }
    // A void indirect call produces no value; sentinel only internally.
    return ir::ValueId::Invalid;
}

ir::ValueId FunctionLowering::emitBinary(std::size_t rIdx, const LNode& n) {
    const LNode* lhsNode = getNode(module_, childAt(n, 0));
    const LNode* rhsNode = getNode(module_, childAt(n, 1));
    if (lhsNode == nullptr || rhsNode == nullptr) {
        fail(n.span, "binary operation is missing an operand");
        return ir::ValueId::Invalid;
    }
    const ir::ValueId lhs = lowerExpr(rIdx, *lhsNode);
    const ir::ValueId rhs = lowerExpr(rIdx, *rhsNode);
    if (failed_) {
        return ir::ValueId::Invalid;
    }
    const auto code = static_cast<frontend::BinaryOp>(n.intImm);
    const ir::TypeId lt = typeOf(lhs);
    const ir::TypeId rt = typeOf(rhs);
    if (lt != rt) {
        fail(n.span, "binary operands have different types");
        return ir::ValueId::Invalid;
    }
    HInstr op;
    op.operands = {lhs, rhs};
    op.effect = Effect::Pure;
    op.span = n.span;
    switch (code) {
        case frontend::BinaryOp::Eq:
        case frontend::BinaryOp::Ne:
        case frontend::BinaryOp::Lt:
        case frontend::BinaryOp::Le:
        case frontend::BinaryOp::Gt:
        case frontend::BinaryOp::Ge: {
            op.opcode = HOpcode::Cmp;
            op.result = newValue();
            op.type = types_.prim(ir::PrimKind::Bool);
            switch (code) {
                case frontend::BinaryOp::Eq: op.cmpKind = CmpKind::Eq; break;
                case frontend::BinaryOp::Ne: op.cmpKind = CmpKind::Ne; break;
                case frontend::BinaryOp::Lt: op.cmpKind = CmpKind::Lt; break;
                case frontend::BinaryOp::Le: op.cmpKind = CmpKind::Le; break;
                case frontend::BinaryOp::Gt: op.cmpKind = CmpKind::Gt; break;
                default: op.cmpKind = CmpKind::Ge; break;
            }
            break;
        }
        case frontend::BinaryOp::Add: op.opcode = HOpcode::Add; break;
        case frontend::BinaryOp::Sub: op.opcode = HOpcode::Sub; break;
        case frontend::BinaryOp::Mul: op.opcode = HOpcode::Mul; break;
        case frontend::BinaryOp::Div: op.opcode = HOpcode::Div; break;
        case frontend::BinaryOp::Rem: op.opcode = HOpcode::Rem; break;
        case frontend::BinaryOp::BitAnd: op.opcode = HOpcode::BitAnd; break;
        case frontend::BinaryOp::BitOr: op.opcode = HOpcode::BitOr; break;
        case frontend::BinaryOp::BitXor: op.opcode = HOpcode::BitXor; break;
        case frontend::BinaryOp::Shl: op.opcode = HOpcode::Shl; break;
        case frontend::BinaryOp::Shr: op.opcode = HOpcode::Shr; break;
        default:
            fail(n.span, "short-circuit operators are handled separately");
            return ir::ValueId::Invalid;
    }
    if (op.opcode != HOpcode::Cmp) {
        op.result = newValue();
        op.type = lt;
    }
    emit(rIdx, op);
    defineValue(op.result, op.type);
    return op.result;
}

ir::ValueId FunctionLowering::lowerShortCircuit(std::size_t rIdx,
                                                const LNode& n, bool isAnd) {
    const LNode* lhsNode = getNode(module_, childAt(n, 0));
    const LNode* rhsNode = getNode(module_, childAt(n, 1));
    if (lhsNode == nullptr || rhsNode == nullptr) {
        fail(n.span, "short-circuit operation is missing an operand");
        return ir::ValueId::Invalid;
    }
    const ir::ValueId lhs = lowerExpr(rIdx, *lhsNode);
    if (failed_ || !types_.isBool(typeOf(lhs))) {
        fail(n.span, "short-circuit operand is not a bool value");
        return ir::ValueId::Invalid;
    }
    const std::size_t rThen = newRegion();
    const std::size_t rElse = newRegion();
    ir::ValueId rhs = ir::ValueId::Invalid;
    if (isAnd) {
        rhs = lowerExpr(rThen, *rhsNode);
        if (failed_) {
            return ir::ValueId::Invalid;
        }
        if (!types_.isBool(typeOf(rhs))) {
            fail(n.span, "short-circuit operand is not a bool value");
            return ir::ValueId::Invalid;
        }
        const ir::ValueId f = emitConstBool(rElse, false, n.span);
        HTerm t;
        t.kind = TermKind::Yield;
        t.values = {rhs};
        t.span = rhsNode->span;
        setTerm(rThen, t);
        HTerm e;
        e.kind = TermKind::Yield;
        e.values = {f};
        e.span = n.span;
        setTerm(rElse, e);
    } else {
        const ir::ValueId t = emitConstBool(rThen, true, n.span);
        rhs = lowerExpr(rElse, *rhsNode);
        if (failed_) {
            return ir::ValueId::Invalid;
        }
        if (!types_.isBool(typeOf(rhs))) {
            fail(n.span, "short-circuit operand is not a bool value");
            return ir::ValueId::Invalid;
        }
        HTerm tt;
        tt.kind = TermKind::Yield;
        tt.values = {t};
        tt.span = n.span;
        setTerm(rThen, tt);
        HTerm et;
        et.kind = TermKind::Yield;
        et.values = {rhs};
        et.span = rhsNode->span;
        setTerm(rElse, et);
    }
    const ir::ValueId result = newValue();
    HInstr op;
    op.opcode = HOpcode::If;
    op.result = result;
    op.operands = {lhs};
    op.type = types_.prim(ir::PrimKind::Bool);
    op.effect = Effect::Pure;
    op.regionA = ir::RegionId(static_cast<std::uint32_t>(rThen + 1));
    op.regionB = ir::RegionId(static_cast<std::uint32_t>(rElse + 1));
    op.span = n.span;
    emit(rIdx, op);
    defineValue(result, op.type);
    return result;
}

ir::ValueId FunctionLowering::lowerExpr(std::size_t rIdx, const LNode& expr) {
    switch (expr.op) {
        case LOp::LitInt: {
            // v0.2: enumerator constants fold to integer constants with
            // their nominal enum type (recorded decision).
            if (!types_.isIntegral(expr.type) && !types_.isEnum(expr.type)) {
                fail(expr.span, "integer literal has a non-integral type");
                return ir::ValueId::Invalid;
            }
            return emitConstInt(rIdx, expr.type, expr.intImm, expr.span);
        }
        case LOp::LitFloat: {
            if (!types_.isFloat(expr.type)) {
                fail(expr.span, "float literal has a non-float type");
                return ir::ValueId::Invalid;
            }
            const ir::ValueId v = newValue();
            HInstr op;
            op.opcode = HOpcode::ConstFloat;
            op.result = v;
            op.type = expr.type;
            op.floatImm = expr.floatImm;
            op.effect = Effect::Pure;
            op.span = expr.span;
            emit(rIdx, op);
            defineValue(v, expr.type);
            return v;
        }
        case LOp::LitBool:
            return emitConstBool(rIdx, expr.intImm != 0, expr.span);
        case LOp::LitNull: {
            if (!types_.isPointer(expr.type)) {
                fail(expr.span, "null literal has a non-pointer type");
                return ir::ValueId::Invalid;
            }
            const ir::ValueId v = newValue();
            HInstr op;
            op.opcode = HOpcode::ConstNull;
            op.result = v;
            op.type = expr.type;
            op.effect = Effect::Pure;
            op.span = expr.span;
            emit(rIdx, op);
            defineValue(v, expr.type);
            return v;
        }
        case LOp::SymRead: {
            const auto it = env_.find(expr.symbol);
            if (it != env_.end()) {
                if (it->second.isSlot) {
                    return emitLoad(rIdx, it->second.value, it->second.type,
                                    expr.span);
                }
                return it->second.value;
            }
            const auto global = globalTypes_.find(expr.symbol);
            if (global != globalTypes_.end()) {
                const ir::TypeId ptr = types_.pointerTo(global->second, false);
                const ir::ValueId addr =
                    emitGlobalRef(rIdx, expr.symbol, ptr, expr.span);
                return emitLoad(rIdx, addr, global->second, expr.span);
            }
            if (findFuncInfo(analysis_, expr.function) != nullptr ||
                ir::valid(expr.function)) {
                fail(expr.span,
                     "function references as values are outside the v0.1 subset");
                return ir::ValueId::Invalid;
            }
            fail(expr.span, "read of an unbound symbol");
            return ir::ValueId::Invalid;
        }
        case LOp::AddrOf: {
            ir::SymbolId symbol = expr.symbol;
            const LNode* inner = getNode(module_, childAt(expr, 0));
            if (!ir::valid(symbol) && inner != nullptr &&
                inner->op == LOp::SymRead) {
                symbol = inner->symbol;
            }
            if (!ir::valid(symbol)) {
                // &<place> whose place is not a symbol (&p[i], &s.f, &*q —
                // all legal places, §29.5): the place's address IS the
                // value. placeAddress already computes Deref/Index/
                // PtrOffset/Member addresses for assignment targets, so the
                // same machinery serves the address-of operand.
                if (inner == nullptr) {
                    fail(expr.span, "address-of has no operand");
                    return ir::ValueId::Invalid;
                }
                ir::TypeId placeElem = ir::TypeId::Invalid;
                const ir::ValueId addr =
                    placeAddress(rIdx, *inner, placeElem);
                if (failed_ || !ir::valid(addr)) {
                    return ir::ValueId::Invalid;
                }
                return addr;
            }
            const auto it = env_.find(symbol);
            if (it != env_.end()) {
                if (it->second.isSlot) {
                    return it->second.value;
                }
                fail(expr.span, "address of a non-slotted SSA binding");
                return ir::ValueId::Invalid;
            }
            const auto global = globalTypes_.find(symbol);
            if (global != globalTypes_.end()) {
                return emitGlobalRef(rIdx, symbol,
                                     types_.pointerTo(global->second, false),
                                     expr.span);
            }
            fail(expr.span, "address of an unbound symbol");
            return ir::ValueId::Invalid;
        }
        case LOp::Deref: {
            const LNode* ptrNode = getNode(module_, childAt(expr, 0));
            if (ptrNode == nullptr) {
                fail(expr.span, "dereference has no pointer operand");
                return ir::ValueId::Invalid;
            }
            const ir::ValueId p = lowerExpr(rIdx, *ptrNode);
            if (failed_) {
                return ir::ValueId::Invalid;
            }
            const ir::TypeId pt = typeOf(p);
            if (!types_.isPointer(pt)) {
                fail(expr.span, "dereference base is not a pointer");
                return ir::ValueId::Invalid;
            }
            const ir::TypeId elem = types_.info(pt).pointee;
            if (types_.isArray(elem)) {
                // v0.2: `*p` where p points to an array (e.g. a row of a
                // multi-dimensional array). The row's value is its address;
                // this form appears only under a decay Conv (§4.4).
                return p;
            }
            if (elem != expr.type) {
                fail(expr.span, "dereference result type mismatch");
                return ir::ValueId::Invalid;
            }
            return emitLoad(rIdx, p, elem, expr.span);
        }
        case LOp::PtrOffset: {
            // Element-scaled pointer arithmetic `p + n` (§4.4/§32.9): a
            // pointer plus an integer yields the offset pointer. Not a
            // same-typed binary op (emitBinary would reject pointer +
            // integer), so the op is emitted directly, mirroring the
            // working place path in placeAddress.
            const LNode* baseNode = getNode(module_, childAt(expr, 0));
            const LNode* indexNode = getNode(module_, childAt(expr, 1));
            if (baseNode == nullptr || indexNode == nullptr) {
                fail(expr.span, "pointer offset needs a base and an index");
                return ir::ValueId::Invalid;
            }
            const ir::ValueId b = lowerExpr(rIdx, *baseNode);
            const ir::ValueId i = lowerExpr(rIdx, *indexNode);
            if (failed_) {
                return ir::ValueId::Invalid;
            }
            const ir::TypeId bt = typeOf(b);
            if (!types_.isPointer(bt) || !types_.isIntegral(typeOf(i))) {
                fail(expr.span, "pointer offset operands have wrong types");
                return ir::ValueId::Invalid;
            }
            const ir::ValueId v = newValue();
            HInstr op;
            op.opcode = HOpcode::PtrOffset;
            op.result = v;
            op.operands = {b, i};
            op.type = bt;
            op.effect = Effect::Pure;
            op.span = expr.span;
            emit(rIdx, op);
            defineValue(v, bt);
            return v;
        }
        case LOp::PtrDiff: {
            // Element-scaled pointer difference `p - q` (§32.9): two
            // pointers in, i64 out (docs/decisions.md). emitBinary would
            // emit Add with a pointer result type, so the op is emitted
            // directly with the i64 result the HIR/SoN verifiers pin.
            const LNode* lhsNode = getNode(module_, childAt(expr, 0));
            const LNode* rhsNode = getNode(module_, childAt(expr, 1));
            if (lhsNode == nullptr || rhsNode == nullptr) {
                fail(expr.span, "pointer difference is missing an operand");
                return ir::ValueId::Invalid;
            }
            const ir::ValueId lhs = lowerExpr(rIdx, *lhsNode);
            const ir::ValueId rhs = lowerExpr(rIdx, *rhsNode);
            if (failed_) {
                return ir::ValueId::Invalid;
            }
            const ir::TypeId lt = typeOf(lhs);
            const ir::TypeId rt = typeOf(rhs);
            if (!types_.isPointer(lt) || !types_.isPointer(rt)) {
                fail(expr.span, "pointer difference requires pointer operands");
                return ir::ValueId::Invalid;
            }
            if (lt != rt) {
                fail(expr.span, "pointer difference operands have different types");
                return ir::ValueId::Invalid;
            }
            const ir::ValueId v = newValue();
            HInstr op;
            op.opcode = HOpcode::PtrDiff;
            op.result = v;
            op.operands = {lhs, rhs};
            op.type = types_.prim(ir::PrimKind::I64);
            op.effect = Effect::Pure;
            op.span = expr.span;
            emit(rIdx, op);
            defineValue(v, op.type);
            return v;
        }
        case LOp::Conv:
        case LOp::CastAs: {
            const LNode* inner = getNode(module_, childAt(expr, 0));
            if (inner == nullptr || !ir::valid(expr.type)) {
                fail(expr.span, "conversion is missing its operand or type");
                return ir::ValueId::Invalid;
            }
            ir::ValueId src = ir::ValueId::Invalid;
            if (expr.convKind == semantic::ConvKind::ArrayToPointer) {
                // v0.2 decay (§4.4): the operand is an array place; the
                // array's ADDRESS is the value (a pointer to the array),
                // and the Cast records the reinterpret as an element
                // pointer.
                if (inner->op == LOp::SymRead || inner->op == LOp::Member) {
                    // Symbol and member places are addressed directly;
                    // Index/Deref below already yield the array-typed
                    // address through their own lowering paths.
                    ir::TypeId arrayType = ir::TypeId::Invalid;
                    src = placeAddress(rIdx, *inner, arrayType);
                } else {
                    src = lowerExpr(rIdx, *inner);
                }
            } else {
                src = lowerExpr(rIdx, *inner);
            }
            if (failed_ || !ir::valid(src)) {
                return ir::ValueId::Invalid;
            }
            const ir::ValueId v = newValue();
            HInstr op;
            op.opcode = HOpcode::Cast;
            op.result = v;
            op.operands = {src};
            op.type = expr.type;
            op.intImm = static_cast<std::int64_t>(expr.convKind);
            op.effect = Effect::Pure;
            op.span = expr.span;
            emit(rIdx, op);
            defineValue(v, expr.type);
            return v;
        }
        case LOp::Unary: {
            const LNode* inner = getNode(module_, childAt(expr, 0));
            if (inner == nullptr) {
                fail(expr.span, "unary operation has no operand");
                return ir::ValueId::Invalid;
            }
            const auto code = static_cast<frontend::UnaryOp>(expr.intImm);
            if (code == frontend::UnaryOp::Deref) {
                // Defensive only: dereference reaches lowerExpr as its own
                // LOp::Deref node, never as a Unary. Recursing on this
                // same node would not terminate; fail like the default
                // case instead of looping.
                fail(expr.span,
                     "dereference appears in unary position instead of its own node");
                return ir::ValueId::Invalid;
            }
            const ir::ValueId v = lowerExpr(rIdx, *inner);
            if (failed_) {
                return ir::ValueId::Invalid;
            }
            HInstr op;
            op.opcode = code == frontend::UnaryOp::Not ? HOpcode::Not
                       : code == frontend::UnaryOp::BitNot ? HOpcode::BitNot
                                                          : HOpcode::Neg;
            op.result = newValue();
            op.operands = {v};
            op.type = expr.type;
            op.effect = Effect::Pure;
            op.span = expr.span;
            emit(rIdx, op);
            defineValue(op.result, expr.type);
            return op.result;
        }
        case LOp::Binary: {
            const auto code = static_cast<frontend::BinaryOp>(expr.intImm);
            if (code == frontend::BinaryOp::And) {
                return lowerShortCircuit(rIdx, expr, true);
            }
            if (code == frontend::BinaryOp::Or) {
                return lowerShortCircuit(rIdx, expr, false);
            }
            return emitBinary(rIdx, expr);
        }
        case LOp::LogicalAnd:
            return lowerShortCircuit(rIdx, expr, true);
        case LOp::LogicalOr:
            return lowerShortCircuit(rIdx, expr, false);
        case LOp::Call:
            return emitCall(rIdx, expr);
        case LOp::FnAddr: {
            // v0.3 (§16.10): the address of a named function as a value —
            // Pure address computation (code identity, no memory access,
            // hir.hpp contract); callee is the FunctionId; the result type
            // is the fn-ptr type carried by the LogicalIR node.
            if (!ir::valid(expr.function) || findFuncInfo(analysis_, expr.function) == nullptr) {
                fail(expr.span, "function address has no semantic function record");
                return ir::ValueId::Invalid;
            }
            if (!ir::valid(expr.type) || !types_.isFnPtr(expr.type)) {
                fail(expr.span, "function address has a non-function-pointer type");
                return ir::ValueId::Invalid;
            }
            const ir::ValueId v = newValue();
            HInstr op;
            op.opcode = HOpcode::FnAddr;
            op.result = v;
            op.callee = expr.function;
            op.type = expr.type;
            op.effect = Effect::Pure;
            op.span = expr.span;
            emit(rIdx, op);
            defineValue(v, expr.type);
            return v;
        }
        case LOp::Index: {
            const LNode* baseNode = getNode(module_, childAt(expr, 0));
            const LNode* indexNode = getNode(module_, childAt(expr, 1));
            if (baseNode == nullptr || indexNode == nullptr) {
                fail(expr.span, "indexing needs a base and an index");
                return ir::ValueId::Invalid;
            }
            const ir::ValueId b = lowerExpr(rIdx, *baseNode);
            const ir::ValueId i = lowerExpr(rIdx, *indexNode);
            if (failed_) {
                return ir::ValueId::Invalid;
            }
            const ir::TypeId bt = typeOf(b);
            if (!types_.isPointer(bt) || !types_.isIntegral(typeOf(i))) {
                fail(expr.span, "indexing operands have wrong types");
                return ir::ValueId::Invalid;
            }
            const ir::ValueId addr = newValue();
            HInstr op;
            op.opcode = HOpcode::PtrOffset;
            op.result = addr;
            op.operands = {b, i};
            op.type = bt;
            op.effect = Effect::Pure;
            op.span = expr.span;
            emit(rIdx, op);
            defineValue(addr, bt);
            const ir::TypeId elem = types_.info(bt).pointee;
            if (types_.isArray(elem)) {
                // v0.2: indexing a pointer to an array yields the row's
                // address (typed row*); this form appears only under a
                // decay Conv (§4.4), never as a load of the whole array.
                return addr;
            }
            if (elem != expr.type) {
                fail(expr.span, "indexed load result type mismatch");
                return ir::ValueId::Invalid;
            }
            return emitLoad(rIdx, addr, elem, expr.span);
        }
        case LOp::Member: {
            // v0.2 member value read: address of the field, then the load.
            ir::TypeId elem = ir::TypeId::Invalid;
            const ir::ValueId addr = placeAddress(rIdx, expr, elem);
            if (failed_ || !ir::valid(addr)) {
                return ir::ValueId::Invalid;
            }
            if (types_.isComposite(expr.type)) {
                // Composite member values appear only through decay
                // (arrays) or further member addressing (structs); both are
                // handled in place context. Reaching here is a defect.
                fail(expr.span, "composite member value read is not representable");
                return ir::ValueId::Invalid;
            }
            return emitLoad(rIdx, addr, expr.type, expr.span);
        }
        default:
            fail(expr.span, "unsupported LogicalIR node in expression position");
            return ir::ValueId::Invalid;
    }
}

}  // namespace

[[nodiscard]] std::unique_ptr<HModule> lowerToHIR(
    const logical::LogicalModule& m, const semantic::AnalysisResult& a,
    ir::TypeTable& t, diag::DiagnosticEngine& d) {
    auto out = std::make_unique<HModule>();
    bool failed = false;
    const LNode* root = getNode(m, m.root);
    if (root == nullptr || root->op != LOp::Module) {
        diag::Diagnostic diag;
        diag.severity = diag::Severity::Error;
        diag.code = diag::DiagCode::IrLoweringError;
        diag.message = "hir lowering: logical module has no Module root";
        d.report(std::move(diag));
        return nullptr;
    }
    // First pass: globals (symbol -> type), duplicated symbols rejected.
    // v0.3: DistinctDecl (like StructDecl/UnionDecl/EnumDecl/ExternFn) is
    // not matched here — HModule has no declaration nodes; distinct types
    // are not functions or globals, so the correspondence sets below are
    // unaffected (see the file comment).
    std::unordered_map<ir::SymbolId, ir::TypeId> globalTypes;
    for (const ir::NodeId id : root->operands) {
        const LNode* node = getNode(m, id);
        if (node == nullptr || node->op != LOp::GlobalDecl) {
            continue;
        }
        if (!ir::valid(node->symbol) || !ir::valid(node->type)) {
            diag::Diagnostic diag;
            diag.severity = diag::Severity::Error;
            diag.code = diag::DiagCode::IrLoweringError;
            diag.span = node->span;
            diag.message = "hir lowering: global declaration lacks a symbol or type";
            d.report(std::move(diag));
            failed = true;
            continue;
        }
        if (globalTypes.count(node->symbol) != 0) {
            diag::Diagnostic diag;
            diag.severity = diag::Severity::Error;
            diag.code = diag::DiagCode::IrLoweringError;
            diag.span = node->span;
            diag.message = "hir lowering: duplicate global symbol";
            d.report(std::move(diag));
            failed = true;
            continue;
        }
        globalTypes.emplace(node->symbol, node->type);
        out->globals.emplace_back(node->symbol, node->type);
    }
    // Second pass: functions with bodies.
    for (const ir::NodeId id : root->operands) {
        const LNode* node = getNode(m, id);
        if (node == nullptr || node->op != LOp::Function) {
            continue;
        }
        bool hasBody = false;
        for (const ir::NodeId childId : node->operands) {
            const LNode* child = getNode(m, childId);
            if (child != nullptr && child->op == LOp::Block) {
                hasBody = true;
                break;
            }
        }
        if (!hasBody) {
            continue;  // declaration or builtin; calls resolve via semantics
        }
        out->functions.emplace_back();
        FunctionLowering lowering(m, a, t, d);
        lowering.setGlobals(globalTypes);
        if (!lowering.run(*node, out->functions.back())) {
            failed = true;
        }
    }
    if (failed) {
        return nullptr;
    }
    // v0.2: string-literal data carries through unchanged (the globals
    // table references it by symbol).
    out->stringData = m.stringData;
    return out;
}


// ==== VERIFIER AND DUMP ====

namespace {

// Raw integer views of the typed ids (rendering only; ids remain opaque
// elsewhere). Same convention as the LogicalIR checker's local helpers.
constexpr std::uint32_t raw(ir::ValueId id) noexcept {
    return static_cast<std::uint32_t>(id);
}
constexpr std::uint32_t raw(ir::SymbolId id) noexcept {
    return static_cast<std::uint32_t>(id);
}
constexpr std::uint32_t raw(ir::FunctionId id) noexcept {
    return static_cast<std::uint32_t>(id);
}
constexpr std::uint32_t raw(ir::RegionId id) noexcept {
    return static_cast<std::uint32_t>(id);
}

// §28.5 finding record: owner (owning function), object (opcode and id),
// failed invariant, best-available source provenance. Same shape as the
// LogicalIR checker's.
struct Finding {
    std::string owner;
    std::string object;
    std::string invariant;
    source::SourceSpan span;
};

std::string_view hMnemonic(HOpcode op) noexcept {
    switch (op) {
        case HOpcode::ConstInt: return "const";
        case HOpcode::ConstFloat: return "const";
        case HOpcode::ConstBool: return "const";
        case HOpcode::ConstNull: return "const";
        case HOpcode::Param: return "param";
        case HOpcode::GlobalRef: return "globalref";
        case HOpcode::Alloca: return "alloca";
        case HOpcode::Load: return "load";
        case HOpcode::Store: return "store";
        case HOpcode::Add: return "add";
        case HOpcode::Sub: return "sub";
        case HOpcode::Mul: return "mul";
        case HOpcode::Div: return "div";
        case HOpcode::Rem: return "rem";
        case HOpcode::BitAnd: return "bitand";
        case HOpcode::BitOr: return "bitor";
        case HOpcode::BitXor: return "bitxor";
        case HOpcode::Shl: return "shl";
        case HOpcode::Shr: return "shr";
        case HOpcode::Neg: return "neg";
        case HOpcode::Not: return "not";
        case HOpcode::BitNot: return "bitnot";
        case HOpcode::Cmp: return "cmp";
        case HOpcode::Cast: return "cast";
        case HOpcode::PtrOffset: return "ptroffset";
        case HOpcode::PtrDiff: return "ptrdiff";
        case HOpcode::MemberAddr: return "memberaddr";
        case HOpcode::Call: return "call";
        case HOpcode::FnAddr: return "fnaddr";
        case HOpcode::If: return "hir.if";
        case HOpcode::Loop: return "hir.loop";
    }
    return "?";
}

std::string_view termNameOf(TermKind kind) noexcept {
    switch (kind) {
        case TermKind::Yield: return "hir.yield";
        case TermKind::Return: return "hir.return";
        case TermKind::Break: return "hir.break";
        case TermKind::Continue: return "hir.continue";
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

std::string_view convName(semantic::ConvKind kind) noexcept {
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

bool knownConv(std::int64_t kind) noexcept {
    switch (static_cast<semantic::ConvKind>(kind)) {
        case semantic::ConvKind::Identity:
        case semantic::ConvKind::LiteralAdapt:
        case semantic::ConvKind::VoidPtrToObjPtr:
        case semantic::ConvKind::Qualification:
        case semantic::ConvKind::ExplicitAs:
        case semantic::ConvKind::ArrayToPointer:
            return true;
    }
    return false;
}

// §28.6 dump helpers. Deterministic: one line per op, ops of nested regions
// printed inline (one indent step deeper) in encounter order.
std::string indentOf(std::size_t depth) {
    return std::string(depth * 4, ' ');
}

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

void dumpRegion(std::string& out, const HRegion* region, const HModule& module,
                const std::vector<HRegion>& regions,
                const ir::TypeTable& types, std::size_t depth);

// Scalar results use the §32.15 typed-mnemonic prefix (`i32.add`); pointer
// results use an explicit `: type` suffix because a pointer type name is not
// a valid mnemonic prefix.
void dumpOp(std::string& out, const HInstr& op, const HModule& module,
            const std::vector<HRegion>& regions,
            const ir::TypeTable& types, std::size_t depth) {
    const std::string indent = indentOf(depth);
    const bool hasResult = ir::valid(op.result);
    const bool scalar = hasResult &&
                        (types.isIntegral(op.type) || types.isBool(op.type) ||
                         types.isFloat(op.type));
    std::string line;
    switch (op.opcode) {
        case HOpcode::ConstInt: {
            line = valueName(op.result) + " = " +
                   (scalar ? types.toString(op.type) + ".const " : "const ") +
                   std::to_string(op.intImm);
            if (!scalar) {
                line += " : " + types.toString(op.type);
            }
            break;
        }
        case HOpcode::ConstFloat: {
            line = valueName(op.result) + " = " +
                   (scalar ? types.toString(op.type) + ".const " : "const ") +
                   formatDouble(op.floatImm);
            if (!scalar) {
                line += " : " + types.toString(op.type);
            }
            break;
        }
        case HOpcode::ConstBool: {
            line = valueName(op.result) + " = bool.const " +
                   (op.boolImm ? "true" : "false");
            break;
        }
        case HOpcode::ConstNull: {
            line = valueName(op.result) + " = const null : " +
                   types.toString(op.type);
            break;
        }
        case HOpcode::Param: {
            line = valueName(op.result) + " = " +
                   (scalar ? types.toString(op.type) + ".param" : "param");
            if (!scalar) {
                line += " : " + types.toString(op.type);
            }
            break;
        }
        case HOpcode::GlobalRef: {
            line = valueName(op.result) + " = globalref " +
                   symbolName(op.symbol) + " : " + types.toString(op.type);
            break;
        }
        case HOpcode::Alloca: {
            line = valueName(op.result) + " = alloca : " +
                   types.toString(op.type);
            break;
        }
        case HOpcode::Load: {
            line = valueName(op.result) + " = " +
                   (scalar ? types.toString(op.type) + ".load " : "load ") +
                   renderValues(op.operands);
            if (!scalar) {
                line += " : " + types.toString(op.type);
            }
            break;
        }
        case HOpcode::Store: {
            line = types.toString(op.storeType) + ".store " +
                   renderValues(op.operands);
            break;
        }
        case HOpcode::Cmp: {
            line = valueName(op.result) + " = bool.cmp." +
                   std::string(cmpName(op.cmpKind)) + " " +
                   renderValues(op.operands);
            break;
        }
        case HOpcode::Cast: {
            line = valueName(op.result) + " = " +
                   (scalar ? types.toString(op.type) + ".cast " : "cast ") +
                   renderValues(op.operands) + " <" +
                   std::string(convName(static_cast<semantic::ConvKind>(op.intImm))) +
                   ">";
            if (!scalar) {
                line += " : " + types.toString(op.type);
            }
            break;
        }
        case HOpcode::Call: {
            line = hasResult ? valueName(op.result) + " = " : "";
            line += (hasResult && scalar ? types.toString(op.type) + ".call "
                                         : "call ");
            if (ir::valid(op.callee)) {
                line += functionName(module, op.callee);
            } else {
                // v0.3 indirect call (§16.10): no callee id; the target
                // value is operands[0] and renders inside the argument
                // list ("call @<indirect>(%callee, args...)").
                line += "@<indirect>";
            }
            line += "(" + renderValues(op.operands) + ")";
            if (hasResult && !scalar) {
                line += " : " + types.toString(op.type);
            }
            break;
        }
        case HOpcode::FnAddr: {
            // v0.3 (§16.10): "fnaddr @f : fnptr-type" — pure code identity.
            line = valueName(op.result) + " = fnaddr " +
                   functionName(module, op.callee) + " : " +
                   types.toString(op.type);
            break;
        }
        case HOpcode::If: {
            line = "hir.if";
            if (!op.operands.empty()) {
                line += " " + valueName(op.operands[0]);
            }
            line += ", r" + std::to_string(raw(op.regionA));
            if (ir::valid(op.regionB)) {
                line += ", r" + std::to_string(raw(op.regionB));
            }
            break;
        }
        case HOpcode::Loop: {
            // The body region, then the latch region when the loop carries
            // one (the for-step latch; a while loop prints no second id).
            line = "hir.loop r" + std::to_string(raw(op.regionA));
            if (ir::valid(op.regionB)) {
                line += ", r" + std::to_string(raw(op.regionB));
            }
            break;
        }
        case HOpcode::MemberAddr: {
            // v0.2: pure address computation; the member index renders
            // inline (<idx>).
            line = valueName(op.result) + " = memberaddr " +
                   renderValues(op.operands) + " <" +
                   std::to_string(op.intImm) + "> : " +
                   types.toString(op.type);
            break;
        }
        default: {
            // Binary/unary arithmetic, Not/BitNot, PtrOffset, PtrDiff.
            line = hasResult ? valueName(op.result) + " = " : "";
            if (hasResult && scalar) {
                line += types.toString(op.type) + ".";
            }
            line += std::string(hMnemonic(op.opcode)) + " " +
                   renderValues(op.operands);
            if (hasResult && !scalar) {
                line += " : " + types.toString(op.type);
            }
            break;
        }
    }
    out += indent + line + "\n";

    // Nested structured regions print inline, one step deeper. If's second
    // region is the else region; Loop's is the latch (for-step) region.
    if (op.opcode == HOpcode::If || op.opcode == HOpcode::Loop) {
        for (const HRegion& candidate : regions) {
            if (candidate.id == op.regionA) {
                dumpRegion(out, &candidate, module, regions, types, depth + 1);
            }
        }
        if (ir::valid(op.regionB)) {
            for (const HRegion& candidate : regions) {
                if (candidate.id == op.regionB) {
                    dumpRegion(out, &candidate, module, regions, types, depth + 1);
                }
            }
        }
    }
}

void dumpRegion(std::string& out, const HRegion* region, const HModule& module,
                const std::vector<HRegion>& regions,
                const ir::TypeTable& types, std::size_t depth) {
    if (region == nullptr) {
        return;
    }
    out += indentOf(depth) + "r" + std::to_string(raw(region->id)) + ":\n";
    for (const HInstr& op : region->ops) {
        dumpOp(out, op, module, regions, types, depth + 1);
    }
    std::string term(termNameOf(region->term.kind));
    if (!region->term.values.empty()) {
        term += " " + renderValues(region->term.values);
    }
    out += indentOf(depth + 1) + term + "\n";
}

// ---------------------------------------------------------------------------
// Verifier (§28.5, §30.10). Pure observer; collects ALL findings; never
// returns early after the first failure.
// ---------------------------------------------------------------------------
class HirChecker {
public:
    HirChecker(const HModule& module, const ir::TypeTable& types,
               const semantic::AnalysisResult& analysis)
        : module_(module), types_(types), analysis_(analysis) {}

    void runModule() {
        // Module-level invariants: unique function identities, unique
        // globals with valid symbols and types.
        std::unordered_set<std::uint32_t> functionIds;
        for (const HFunction& fn : module_.functions) {
            const std::string owner = "func @" + fn.name;
            if (!ir::valid(fn.function)) {
                add("module", owner, "function has no valid FunctionId", fn.span);
            } else if (!functionIds.insert(raw(fn.function)).second) {
                add("module", owner,
                    "duplicate function id " + std::to_string(raw(fn.function)),
                    fn.span);
            }
            runFunction(fn);
        }
        std::unordered_set<std::uint32_t> globalSymbols;
        for (const auto& [symbol, type] : module_.globals) {
            const std::string object = "global @s" + std::to_string(raw(symbol));
            if (!ir::valid(symbol)) {
                add("module", object, "global has no valid SymbolId",
                    source::SourceSpan{});
                continue;
            }
            if (!globalSymbols.insert(raw(symbol)).second) {
                add("module", object,
                    "duplicate global symbol " + std::to_string(raw(symbol)),
                    source::SourceSpan{});
            }
            if (!ir::valid(type)) {
                add("module", object, "global has no valid TypeId",
                    source::SourceSpan{});
            }
        }
    }

    std::vector<Finding> take() { return std::move(findings_); }

private:
    void add(const std::string& owner, const std::string& object,
             const std::string& invariant, source::SourceSpan span) {
        findings_.push_back(Finding{owner, object, invariant, span});
    }

    const semantic::FuncInfo* functionInfo(ir::FunctionId id) const {
        for (const semantic::FuncInfo& f : analysis_.functions) {
            if (f.id == id) {
                return &f;
            }
        }
        return nullptr;
    }

    const std::pair<ir::SymbolId, ir::TypeId>* globalInfo(
        ir::SymbolId symbol) const {
        for (const auto& entry : module_.globals) {
            if (entry.first == symbol) {
                return &entry;
            }
        }
        return nullptr;
    }

    bool regionIndex(const HFunction& fn, std::uint32_t regionId,
                     std::size_t& index) const {
        for (std::size_t i = 0; i < fn.regions.size(); ++i) {
            if (raw(fn.regions[i].id) == regionId) {
                index = i;
                return true;
            }
        }
        return false;
    }

    void runFunction(const HFunction& fn) {
        const std::string owner = "func @" + fn.name;
        if (fn.name.empty()) {
            add(owner, "func", "function has no name", fn.span);
        }
        if (!ir::valid(fn.returnType)) {
            add(owner, "func", "function has no valid return type", fn.span);
        }
        if (fn.regions.empty()) {
            add(owner, "func", "function has no body region", fn.span);
            return;
        }

        // Region ids: valid and unique.
        std::unordered_set<std::uint32_t> regionIds;
        for (std::size_t r = 0; r < fn.regions.size(); ++r) {
            const HRegion& region = fn.regions[r];
            if (!ir::valid(region.id)) {
                add(owner, "region #" + std::to_string(r),
                    "region has no valid RegionId", region.term.span);
            } else if (!regionIds.insert(raw(region.id)).second) {
                add(owner, "region #" + std::to_string(r),
                    "duplicate RegionId " + std::to_string(raw(region.id)),
                    region.term.span);
            }
        }

        // SSA definitions: function params, region params, op results.
        // Exactly one definition per ValueId (§30 SSA invariant).
        std::unordered_map<ir::ValueId, ir::TypeId> defs;
        const auto define = [&](ir::ValueId value, ir::TypeId type,
                                const std::string& object,
                                source::SourceSpan span) {
            if (!ir::valid(value)) {
                add(owner, object, "operation result has no valid ValueId", span);
                return;
            }
            if (!defs.emplace(value, type).second) {
                add(owner, object,
                    "value " + valueName(value) +
                        " defined more than once (SSA violation)",
                    span);
            }
        };
        for (const auto& [value, type] : fn.params) {
            define(value, type, "param", fn.span);
            if (!ir::valid(type)) {
                add(owner, "param " + valueName(value),
                    "parameter has no valid TypeId", fn.span);
            }
        }
        for (const HRegion& region : fn.regions) {
            for (const auto& [value, type] : region.params) {
                define(value, type, "region param", region.term.span);
            }
            for (const HInstr& op : region.ops) {
                // A Param op's result is the same definition as the function
                // parameter entry it restates (the lowering records one value
                // in both places); counting it twice would be a false SSA
                // violation.
                if (op.opcode == HOpcode::Param) {
                    continue;
                }
                if (ir::valid(op.result)) {
                    define(op.result, op.type, std::string(hMnemonic(op.opcode)),
                           op.span);
                    if (!ir::valid(op.type)) {
                        add(owner,
                            "op " + std::string(hMnemonic(op.opcode)) + " " +
                                valueName(op.result),
                            "result has no valid TypeId", op.span);
                    }
                }
            }
        }

        // Param ops: region 0 carries one Param op per function parameter (in
        // order, interleaved with the slot Alloca/Store ops of earlier
        // params); the i-th Param must match the i-th declared parameter.
        const HRegion& body = fn.regions[0];
        std::size_t paramOps = 0;
        for (const HInstr& op : body.ops) {
            if (op.opcode != HOpcode::Param) {
                continue;
            }
            ++paramOps;
            if (paramOps <= fn.params.size()) {
                const auto& expected = fn.params[paramOps - 1];
                if (op.result != expected.first || op.type != expected.second) {
                    add(owner, "param " + valueName(op.result),
                        "Param op does not match the declared parameter", op.span);
                }
            }
        }
        if (paramOps != fn.params.size()) {
            add(owner, "param",
                "expected " + std::to_string(fn.params.size()) +
                    " Param ops in the body region, found " +
                    std::to_string(paramOps),
                fn.span);
        }

        // The body region terminates in Return (§30.2); nested regions may
        // end in early Return/Break/Continue. Documented exception (docs/
        // decisions.md "HIR all-paths return"): when every control path
        // already returned through an if/else whose both regions end in
        // Return, region 0 ends in a valueless Yield as the unreachable-join
        // marker (lowered downstream to Unreachable).
        if (body.term.kind != TermKind::Return &&
            !(body.term.kind == TermKind::Yield &&
              body.term.values.empty() && bodyClosedByAllPathsReturn(fn))) {
            add(owner, "region #0 term",
                "function body region does not terminate in Return",
                body.term.span);
        }

        // Recursive dominance walk from region 0.
        std::unordered_set<ir::ValueId> defined;
        for (const auto& [value, type] : fn.params) {
            defined.insert(value);
        }
        for (const HRegion& region : fn.regions) {
            for (const auto& [value, type] : region.params) {
                defined.insert(value);
            }
        }
        walkRegion(0, fn, defs, defined, nullptr, false);
    }

    // §28.5 checker-side all-paths-returned rule: region 0's last op is an
    // If whose both referenced regions terminate in Return (recursively via
    // the same rule). Mirrors FunctionLowering::allPathsReturned.
    bool bodyClosedByAllPathsReturn(const HFunction& fn) {
        const HRegion& body = fn.regions[0];
        if (body.ops.empty()) {
            return false;
        }
        const HInstr& last = body.ops.back();
        if (last.opcode != HOpcode::If) {
            return false;
        }
        std::size_t rA = 0;
        if (!regionIndex(fn, raw(last.regionA), rA)) {
            return false;
        }
        std::size_t rB = 0;
        if (!ir::valid(last.regionB) ||
            !regionIndex(fn, raw(last.regionB), rB)) {
            return false;  // no else region: the join is reachable
        }
        return regionAllPathsReturn(fn, rA) && regionAllPathsReturn(fn, rB);
    }

    bool regionAllPathsReturn(const HFunction& fn, std::size_t rIdx) {
        const HRegion& region = fn.regions[rIdx];
        if (region.term.kind == TermKind::Return) {
            return true;
        }
        if (region.term.kind != TermKind::Yield ||
            !region.term.values.empty()) {
            return false;
        }
        if (region.ops.empty()) {
            return false;
        }
        const HInstr& last = region.ops.back();
        if (last.opcode != HOpcode::If) {
            return false;
        }
        std::size_t rA = 0;
        std::size_t rB = 0;
        if (!regionIndex(fn, raw(last.regionA), rA) ||
            !ir::valid(last.regionB) ||
            !regionIndex(fn, raw(last.regionB), rB)) {
            return false;
        }
        return regionAllPathsReturn(fn, rA) && regionAllPathsReturn(fn, rB);
    }

    void walkRegion(std::size_t rIdx, const HFunction& fn,
                    const std::unordered_map<ir::ValueId, ir::TypeId>& defs,
                    std::unordered_set<ir::ValueId> defined,
                    const HInstr* merge, bool inLoop) {
        const std::string owner = "func @" + fn.name;
        const HRegion& region = fn.regions[rIdx];

        for (const HInstr& op : region.ops) {
            const std::string object =
                "op " + std::string(hMnemonic(op.opcode)) + " " +
                (ir::valid(op.result) ? valueName(op.result) : std::string("<none>"));

            // Provenance (§27.3.6): every op carries source provenance.
            if (!op.span.valid()) {
                add(owner, object, "operation has no source provenance",
                    source::SourceSpan{});
            }

            // Operand use helper: arity, validity, dominance, type lookup.
            const auto use = [&](std::size_t i,
                                 const char* what) -> const ir::TypeId* {
                if (i >= op.operands.size()) {
                    add(owner, object,
                        std::string(what) + " is missing (operand #" +
                            std::to_string(i + 1) + ")",
                        op.span);
                    return nullptr;
                }
                const ir::ValueId v = op.operands[i];
                if (!ir::valid(v)) {
                    add(owner, object,
                        std::string(what) + " is not a valid ValueId", op.span);
                    return nullptr;
                }
                if (defined.count(v) == 0) {
                    add(owner, object,
                        "use of " + valueName(v) +
                            " is not dominated by its definition",
                        op.span);
                    return nullptr;
                }
                const auto it = defs.find(v);
                if (it == defs.end()) {
                    add(owner, object,
                        "use of " + valueName(v) +
                            " has no recorded type (stale id)",
                        op.span);
                    return nullptr;
                }
                return &it->second;
            };

            switch (op.opcode) {
                case HOpcode::ConstInt: {
                    // v0.2: enumerator constants are integer constants of
                    // their nominal enum type (recorded decision).
                    if (!ir::valid(op.type) ||
                        (!types_.isIntegral(op.type) && !types_.isEnum(op.type)) ||
                        types_.isBool(op.type)) {
                        add(owner, object,
                            "integer constant has a non-integer result type", op.span);
                    }
                    break;
                }
                case HOpcode::ConstFloat: {
                    if (!ir::valid(op.type) || !types_.isFloat(op.type)) {
                        add(owner, object, "float constant has a non-float result type",
                            op.span);
                    }
                    break;
                }
                case HOpcode::ConstBool: {
                    if (!ir::valid(op.type) || !types_.isBool(op.type)) {
                        add(owner, object, "bool constant has a non-bool result type",
                            op.span);
                    }
                    break;
                }
                case HOpcode::ConstNull: {
                    if (!ir::valid(op.type) || !types_.isPointer(op.type)) {
                        add(owner, object, "null constant has a non-pointer result type",
                            op.span);
                    }
                    break;
                }
                case HOpcode::Param:
                    break;
                case HOpcode::GlobalRef: {
                    if (!ir::valid(op.symbol)) {
                        add(owner, object, "GlobalRef has no valid SymbolId", op.span);
                        break;
                    }
                    const auto* global = globalInfo(op.symbol);
                    if (global == nullptr) {
                        add(owner, object,
                            "GlobalRef symbol does not resolve to a module global (stale id)",
                            op.span);
                        break;
                    }
                    if (!ir::valid(op.type) || !types_.isPointer(op.type) ||
                        types_.info(op.type).pointee != global->second) {
                        add(owner, object,
                            "GlobalRef result type is not a pointer to the global's type",
                            op.span);
                    }
                    break;
                }
                case HOpcode::Alloca: {
                    if (!ir::valid(op.storeType)) {
                        add(owner, object, "Alloca has no valid stored type", op.span);
                    }
                    if (!ir::valid(op.type) || !types_.isPointer(op.type) ||
                        types_.info(op.type).pointee != op.storeType) {
                        add(owner, object,
                            "Alloca result type is not a pointer to its stored type",
                            op.span);
                    }
                    if (op.effect == Effect::Pure) {
                        add(owner, object,
                            "Alloca is marked Pure (must summarize its allocation effect)",
                            op.span);
                    }
                    break;
                }
                case HOpcode::Load: {
                    const ir::TypeId* addr = use(0, "load address");
                    if (addr == nullptr) {
                        break;
                    }
                    if (!types_.isPointer(*addr)) {
                        add(owner, object, "load address is not a pointer", op.span);
                        break;
                    }
                    if (types_.info(*addr).pointee != op.storeType ||
                        op.type != op.storeType) {
                        add(owner, object,
                            "load result type does not match the stored type", op.span);
                    }
                    if (op.effect == Effect::Pure) {
                        add(owner, object,
                            "Load is marked Pure (must summarize its read effect)",
                            op.span);
                    }
                    break;
                }
                case HOpcode::Store: {
                    const ir::TypeId* addr = use(0, "store address");
                    const ir::TypeId* value = use(1, "stored value");
                    if (addr != nullptr && !types_.isPointer(*addr)) {
                        add(owner, object, "store address is not a pointer", op.span);
                    }
                    if (value != nullptr && *value != op.storeType) {
                        add(owner, object,
                            "stored value type does not match the stored type",
                            op.span);
                    }
                    if (op.effect == Effect::Pure) {
                        add(owner, object,
                            "Store is marked Pure (must summarize its write effect)",
                            op.span);
                    }
                    break;
                }
                case HOpcode::Add:
                case HOpcode::Sub:
                case HOpcode::Mul:
                case HOpcode::Div:
                case HOpcode::Rem:
                case HOpcode::BitAnd:
                case HOpcode::BitOr:
                case HOpcode::BitXor:
                case HOpcode::Shl:
                case HOpcode::Shr: {
                    const ir::TypeId* lhs = use(0, "left operand");
                    const ir::TypeId* rhs = use(1, "right operand");
                    if (lhs != nullptr && rhs != nullptr) {
                        if (*lhs != *rhs) {
                            add(owner, object, "binary operands have different types",
                                op.span);
                        } else if (*lhs != op.type) {
                            add(owner, object,
                                "binary result type does not equal the operand type",
                                op.span);
                        }
                    }
                    break;
                }
                case HOpcode::Neg:
                case HOpcode::Not:
                case HOpcode::BitNot: {
                    const ir::TypeId* operand = use(0, "operand");
                    if (operand != nullptr && *operand != op.type) {
                        add(owner, object,
                            "unary result type does not equal the operand type",
                            op.span);
                    }
                    break;
                }
                case HOpcode::Cmp: {
                    const ir::TypeId* lhs = use(0, "comparison left");
                    const ir::TypeId* rhs = use(1, "comparison right");
                    if (lhs != nullptr && rhs != nullptr && *lhs != *rhs) {
                        add(owner, object, "comparison operands have different types",
                            op.span);
                    }
                    if (!ir::valid(op.type) || !types_.isBool(op.type)) {
                        add(owner, object, "comparison result is not bool", op.span);
                    }
                    break;
                }
                case HOpcode::Cast: {
                    use(0, "cast operand");
                    if (!knownConv(op.intImm)) {
                        add(owner, object, "cast records an unknown ConvKind", op.span);
                        break;
                    }
                    if (static_cast<semantic::ConvKind>(op.intImm) ==
                        semantic::ConvKind::ArrayToPointer) {
                        // v0.2 §4.4: the operand must be a pointer to an
                        // array and the result a pointer to its element.
                        const ir::TypeId* operand = use(0, "cast operand");
                        if (operand != nullptr && types_.isPointer(*operand) &&
                            types_.isPointer(op.type)) {
                            const ir::TypeRecord& from = types_.info(*operand);
                            const ir::TypeRecord& to = types_.info(op.type);
                            if (!types_.isArray(from.pointee) ||
                                to.pointee != types_.info(from.pointee).elem ||
                                to.pointeeConst) {
                                add(owner, object,
                                    "array decay must produce a pointer to the element type",
                                    op.span);
                            }
                        } else {
                            add(owner, object,
                                "array decay must operate on pointers", op.span);
                        }
                    }
                    break;
                }
                case HOpcode::MemberAddr: {
                    const ir::TypeId* base = use(0, "member address base");
                    if (base == nullptr) {
                        break;
                    }
                    if (!types_.isPointer(*base) ||
                        (!types_.isStruct(types_.info(*base).pointee) &&
                         !types_.isUnion(types_.info(*base).pointee))) {
                        add(owner, object,
                            "member address base must be a pointer to a struct or union",
                            op.span);
                        break;
                    }
                    const ir::TypeRecord& record = types_.info(types_.info(*base).pointee);
                    if (op.intImm < 0 ||
                        op.intImm >= static_cast<std::int64_t>(record.members.size())) {
                        add(owner, object, "member address index is out of range",
                            op.span);
                        break;
                    }
                    const ir::TypeId member =
                        record.members[static_cast<std::size_t>(op.intImm)];
                    if (!ir::valid(op.type) || !types_.isPointer(op.type) ||
                        types_.info(op.type).pointee != member) {
                        add(owner, object,
                            "member address result must be a pointer to the member type",
                            op.span);
                    }
                    break;
                }
                case HOpcode::PtrOffset: {
                    const ir::TypeId* base = use(0, "pointer offset base");
                    use(1, "pointer offset index");
                    if (base != nullptr) {
                        if (!types_.isPointer(*base)) {
                            add(owner, object, "pointer offset base is not a pointer",
                                op.span);
                        } else if (op.type != *base) {
                            add(owner, object,
                                "pointer offset result type must equal the base type",
                                op.span);
                        }
                    }
                    break;
                }
                case HOpcode::PtrDiff: {
                    const ir::TypeId* lhs = use(0, "pointer difference base");
                    const ir::TypeId* rhs = use(1, "pointer difference operand");
                    if (lhs != nullptr && rhs != nullptr && *lhs != *rhs) {
                        add(owner, object,
                            "pointer difference operands have different types",
                            op.span);
                    }
                    if (lhs != nullptr && !types_.isPointer(*lhs)) {
                        add(owner, object,
                            "pointer difference requires pointer operands", op.span);
                    }
                    if (ir::valid(op.type) &&
                        op.type != types_.prim(ir::PrimKind::I64)) {
                        add(owner, object,
                            "pointer difference result must be i64 (docs/decisions.md)",
                            op.span);
                    }
                    break;
                }
                case HOpcode::Call: {
                    if (!ir::valid(op.callee)) {
                        // v0.3 indirect call (§16.10; hir.hpp Call contract):
                        // operands[0] is the callee fn-ptr value; the count
                        // and types come from its fn-ptr signature (the
                        // semantic layer's conversions were materialized
                        // as Cast ops upstream, so argument types match the
                        // signature exactly; no conversion re-derivation).
                        if (op.operands.empty()) {
                            add(owner, object,
                                "indirect call must carry its callee value as operand #1",
                                op.span);
                            break;
                        }
                        const ir::TypeId* callee = use(0, "indirect call target");
                        if (callee == nullptr) {
                            break;
                        }
                        if (!types_.isFnPtr(*callee)) {
                            add(owner, object,
                                "indirect call target is not a function-pointer value",
                                op.span);
                            break;
                        }
                        const std::vector<ir::TypeId> params =
                            types_.fnPtrParams(*callee);
                        if (op.operands.size() != params.size() + 1) {
                            add(owner, object,
                                "indirect call argument count does not match the function-pointer signature",
                                op.span);
                            break;
                        }
                        for (std::size_t i = 0; i < params.size(); ++i) {
                            const ir::TypeId* arg =
                                use(i + 1, "indirect call argument");
                            if (arg != nullptr && *arg != params[i]) {
                                add(owner, object,
                                    "indirect call argument #" +
                                        std::to_string(i + 1) +
                                        " type does not match the function-pointer parameter type",
                                    op.span);
                            }
                        }
                        const ir::TypeId ret = types_.fnPtrReturn(*callee);
                        if (ir::valid(op.result)) {
                            if (types_.isVoid(ret) || op.type != ret) {
                                add(owner, object,
                                    "indirect call result type does not match the function-pointer return type",
                                    op.span);
                            }
                        } else if (!types_.isVoid(ret)) {
                            add(owner, object,
                                "non-void indirect call has no result value",
                                op.span);
                        }
                        if (op.effect == Effect::Pure) {
                            add(owner, object,
                                "Call is marked Pure (must summarize its call effect)",
                                op.span);
                        }
                        break;
                    }
                    const semantic::FuncInfo* info = functionInfo(op.callee);
                    if (info == nullptr) {
                        add(owner, object,
                            "call callee does not resolve in the analysis (stale FunctionId)",
                            op.span);
                        break;
                    }
                    if (op.operands.size() != info->paramTypes.size()) {
                        add(owner, object,
                            "call argument count does not match the callee signature",
                            op.span);
                        break;
                    }
                    for (std::size_t i = 0; i < op.operands.size(); ++i) {
                        const ir::TypeId* arg = use(i, "call argument");
                        if (arg != nullptr && *arg != info->paramTypes[i]) {
                            add(owner, object,
                                "call argument #" + std::to_string(i + 1) +
                                    " type does not match the callee parameter type",
                                op.span);
                        }
                    }
                    if (ir::valid(op.result)) {
                        if (types_.isVoid(info->returnType) ||
                            op.type != info->returnType) {
                            add(owner, object,
                                "call result type does not match the callee return type",
                                op.span);
                        }
                    } else if (!types_.isVoid(info->returnType)) {
                        add(owner, object, "non-void call has no result value", op.span);
                    }
                    if (op.effect == Effect::Pure) {
                        add(owner, object,
                            "Call is marked Pure (must summarize its call effect)",
                            op.span);
                    }
                    break;
                }
                case HOpcode::FnAddr: {
                    // v0.3 (§16.10): callee resolves in the analysis, the
                    // result type is a fn-ptr type, and the effect summary
                    // is Pure (code identity, no memory access). The
                    // callee id is the whole value: no operands.
                    if (!ir::valid(op.callee)) {
                        add(owner, object,
                            "FnAddr has no valid callee FunctionId", op.span);
                        break;
                    }
                    if (functionInfo(op.callee) == nullptr) {
                        add(owner, object,
                            "FnAddr callee does not resolve in the analysis (stale FunctionId)",
                            op.span);
                        break;
                    }
                    if (!ir::valid(op.type) || !types_.isFnPtr(op.type)) {
                        add(owner, object,
                            "FnAddr result type is not a function-pointer type",
                            op.span);
                    }
                    if (op.effect != Effect::Pure) {
                        add(owner, object,
                            "FnAddr must carry the Pure effect summary",
                            op.span);
                    }
                    if (!op.operands.empty()) {
                        add(owner, object,
                            "FnAddr must not have operands (callee field is the value)",
                            op.span);
                    }
                    break;
                }
                case HOpcode::If: {
                    if (op.operands.size() > 1) {
                        add(owner, object,
                            "hir.if takes at most one condition operand", op.span);
                    }
                    if (!op.operands.empty()) {
                        const ir::TypeId* cond = use(0, "if condition");
                        if (cond != nullptr && !types_.isBool(*cond)) {
                            add(owner, object, "if condition is not a bool value",
                                op.span);
                        }
                    }
                    const bool hasResult = ir::valid(op.result);
                    if (hasResult && !ir::valid(op.type)) {
                        add(owner, object, "value-producing if has no result type",
                            op.span);
                    }
                    std::size_t rA = 0;
                    std::size_t rB = 0;
                    const bool okA = regionIndex(fn, raw(op.regionA), rA);
                    const bool okB =
                        ir::valid(op.regionB)
                            ? regionIndex(fn, raw(op.regionB), rB)
                            : false;
                    if (!okA) {
                        add(owner, object,
                            "if then region does not resolve (stale RegionId)",
                            op.span);
                    }
                    if (ir::valid(op.regionB) && !okB) {
                        add(owner, object,
                            "if else region does not resolve (stale RegionId)",
                            op.span);
                    }
                    if (okA) {
                        walkRegion(rA, fn, defs, defined,
                                   hasResult ? &op : nullptr, inLoop);
                    }
                    if (okB) {
                        walkRegion(rB, fn, defs, defined,
                                   hasResult ? &op : nullptr, inLoop);
                    }
                    break;
                }
                case HOpcode::Loop: {
                    if (ir::valid(op.result)) {
                        add(owner, object,
                            "hir.loop must not produce a value in v0.1", op.span);
                    }
                    if (op.operands.size() > 1) {
                        add(owner, object, "hir.loop takes at most one operand",
                            op.span);
                    }
                    std::size_t rBody = 0;
                    if (!regionIndex(fn, raw(op.regionA), rBody)) {
                        add(owner, object,
                            "loop body region does not resolve (stale RegionId)",
                            op.span);
                        break;
                    }
                    walkRegion(rBody, fn, defs, defined, nullptr, true);
                    // The optional second region of a hir.loop is the
                    // for-step latch: the body fall-through and every
                    // hir.continue flow into it, its Yield is the single
                    // back edge, so the step runs exactly once per
                    // iteration and never on break/return exits. The
                    // verified shape: the latch resolves and its generic
                    // terminator rule (a value-producing loop is illegal, so
                    // a latch Yield carries no values) holds.
                    if (ir::valid(op.regionB)) {
                        std::size_t rLatch = 0;
                        if (!regionIndex(fn, raw(op.regionB), rLatch)) {
                            add(owner, object,
                                "loop latch region does not resolve (stale RegionId)",
                                op.span);
                            break;
                        }
                        walkRegion(rLatch, fn, defs, defined, nullptr, true);
                    }
                    break;
                }
            }

            // A value-producing op defines its result for all later uses in
            // this region and in regions nested below it. For If ops this is
            // after the nested-region walks, so the merge result is defined
            // exactly once the merge completes (the correct dominance point).
            if (ir::valid(op.result)) {
                defined.insert(op.result);
            }
        }

        // Terminator checks.
        const std::string object = "term " + std::string(termNameOf(region.term.kind));
        if (!region.term.span.valid()) {
            add(owner, object, "terminator has no source provenance",
                source::SourceSpan{});
        }
        const bool mergeHasResult = merge != nullptr && ir::valid(merge->result);
        switch (region.term.kind) {
            case TermKind::Yield: {
                if (region.term.values.size() !=
                    (mergeHasResult ? std::size_t{1} : std::size_t{0})) {
                    add(owner, object,
                        "region yields " +
                            std::to_string(region.term.values.size()) +
                            " values; the merge consumes " +
                            (mergeHasResult ? "1" : "0"),
                        region.term.span);
                }
                for (const ir::ValueId v : region.term.values) {
                    if (!ir::valid(v) || defined.count(v) == 0) {
                        add(owner, object,
                            "yielded value is not a dominated definition",
                            region.term.span);
                        continue;
                    }
                    const auto it = defs.find(v);
                    if (it != defs.end() && mergeHasResult &&
                        it->second != merge->type) {
                        add(owner, object,
                            "yielded value type does not match the if merge type",
                            region.term.span);
                    }
                }
                break;
            }
            case TermKind::Return: {
                const std::size_t expected =
                    types_.isVoid(fn.returnType) ? std::size_t{0} : std::size_t{1};
                if (region.term.values.size() != expected) {
                    add(owner, object,
                        "return carries " +
                            std::to_string(region.term.values.size()) +
                            " values; the function returns " +
                            std::to_string(expected),
                        region.term.span);
                }
                if (expected == 1 && region.term.values.size() == 1) {
                    const ir::ValueId v = region.term.values[0];
                    if (!ir::valid(v) || defined.count(v) == 0) {
                        add(owner, object,
                            "returned value is not a dominated definition",
                            region.term.span);
                    } else {
                        const auto it = defs.find(v);
                        if (it != defs.end() && it->second != fn.returnType) {
                            add(owner, object,
                                "returned value type does not match the function return type",
                                region.term.span);
                        }
                    }
                }
                break;
            }
            case TermKind::Break:
            case TermKind::Continue: {
                if (!region.term.values.empty()) {
                    add(owner, object, "break/continue carry no values",
                        region.term.span);
                }
                if (!inLoop) {
                    add(owner, object, "break/continue outside a loop body region",
                        region.term.span);
                }
                break;
            }
        }
    }

    const HModule& module_;
    const ir::TypeTable& types_;
    const semantic::AnalysisResult& analysis_;
    std::vector<Finding> findings_;
};

}  // namespace

std::string dump(const HModule& module, const ir::TypeTable& types) {
    // Deterministic form: globals first, then functions with regions printed
    // recursively (§28.6, §32.15 style).
    std::string out;
    out.reserve(64 * (module.functions.size() + module.globals.size() + 8));
    for (const auto& [symbol, type] : module.globals) {
        out += "global " + symbolName(symbol) + " : " + types.toString(type) + "\n";
    }
    // v0.2 string-literal data section (deterministic order).
    for (const auto& [symbol, bytes] : module.stringData) {
        out += "str " + symbolName(symbol) + " = " +
               frontend::debugEscapeBytes(bytes) + "\n";
    }
    for (const HFunction& fn : module.functions) {
        out += "func @" + fn.name + "(";
        for (std::size_t i = 0; i < fn.params.size(); ++i) {
            if (i != 0) {
                out += ", ";
            }
            out += valueName(fn.params[i].first) + ": " +
                   types.toString(fn.params[i].second);
        }
        out += ") -> " + types.toString(fn.returnType) + " {\n";
        dumpRegion(out, fn.regions.empty() ? nullptr : &fn.regions[0], module,
                   fn.regions, types, 1);
        out += "}\n";
    }
    return out;
}

logical::VerificationResult verify(const HModule& module,
                                   const ir::TypeTable& types,
                                   const semantic::AnalysisResult& analysis) {
    HirChecker checker(module, types, analysis);
    checker.runModule();
    std::vector<Finding> findings = checker.take();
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

logical::VerificationResult verifyPassTransition(
    const logical::LogicalModule& input, const HModule& output) {
    // §28.5 pass-transition check: every function/global of the input
    // survives into the output with matching shape.
    std::vector<std::string> findings;

    for (const LNode& node : input.nodes) {
        if (node.op == LOp::Function && ir::valid(node.function)) {
            const HFunction* found = nullptr;
            for (const HFunction& fn : output.functions) {
                if (fn.function == node.function) {
                    found = &fn;
                    break;
                }
            }
            if (found == nullptr) {
                findings.push_back(
                    "module: function " + std::to_string(raw(node.function)) +
                    " of the input has no function in the output");
                continue;
            }
            std::size_t paramCount = 0;
            for (const ir::NodeId child : node.operands) {
                const LNode* childNode = getNode(input, child);
                if (childNode != nullptr && childNode->op == LOp::Param) {
                    ++paramCount;
                }
            }
            if (paramCount != found->params.size()) {
                findings.push_back("func @" + found->name + ": input has " +
                                   std::to_string(paramCount) +
                                   " parameters, output has " +
                                   std::to_string(found->params.size()));
            }
            if (ir::valid(node.type) && node.type != found->returnType) {
                findings.push_back("func @" + found->name +
                                  ": return type differs between input and output");
            }
        }
        if (node.op == LOp::GlobalDecl && ir::valid(node.symbol)) {
            bool found = false;
            for (const auto& [symbol, type] : output.globals) {
                if (symbol == node.symbol) {
                    found = true;
                    if (ir::valid(node.type) && type != node.type) {
                        findings.push_back(
                            "global " + std::to_string(raw(node.symbol)) +
                            ": type differs between input and output");
                    }
                    break;
                }
            }
            if (!found) {
                findings.push_back("module: global " +
                                   std::to_string(raw(node.symbol)) +
                                   " of the input has no global in the output");
            }
        }
    }

    // v0.3 pass-transition (§28.5): the lowering is 1:1 for every FnAddr it
    // lowers — each LogicalIR FnAddr in a lowered position becomes exactly
    // one HIR FnAddr of the same callee, and each indirect Call exactly one
    // HIR indirect Call — so the counts must survive: per callee id for
    // FnAddr, in total for indirect calls. FnAddr nodes that sit inside
    // global initializers are excluded from the count: HModule represents
    // a global as (symbol, type) only and drops every initializer — a
    // pre-existing v0.1 contract gap (§27.6: information discarded without
    // a receiving representation) that is reported for the owner and NOT
    // silently blessed here; counting those nodes would demand a lowering
    // that does not exist. std::map keeps the finding order deterministic
    // (ascending callee id); the verifier is a cold-path validation
    // activity, so the ordered-map cost is acceptable (same trade-off as
    // the LogicalIR checker). DistinctDecl has no HIR counterpart (HModule
    // has no declaration nodes; see the file comment) and is intentionally
    // absent from this check.
    std::map<std::uint32_t, std::size_t> outputFnAddrs;
    std::size_t outputIndirectCalls = 0;
    for (const HFunction& fn : output.functions) {
        for (const HRegion& region : fn.regions) {
            for (const HInstr& op : region.ops) {
                if (op.opcode == HOpcode::FnAddr && ir::valid(op.callee)) {
                    ++outputFnAddrs[raw(op.callee)];
                }
                if (op.opcode == HOpcode::Call && !ir::valid(op.callee)) {
                    ++outputIndirectCalls;
                }
            }
        }
    }
    // Node ids carried as GlobalDecl operands are exactly the dropped
    // initializer nodes of the input.
    std::unordered_set<std::uint32_t> droppedInitializers;
    for (const LNode& node : input.nodes) {
        if (node.op == LOp::GlobalDecl) {
            for (const ir::NodeId id : node.operands) {
                droppedInitializers.insert(static_cast<std::uint32_t>(id));
            }
        }
    }
    std::map<std::uint32_t, std::size_t> inputFnAddrs;
    std::size_t inputIndirectCalls = 0;
    for (std::size_t i = 0; i < input.nodes.size(); ++i) {
        const LNode& node = input.nodes[i];
        const std::uint32_t nodeId = static_cast<std::uint32_t>(i + 1);
        if (node.op == LOp::FnAddr && ir::valid(node.function) &&
            droppedInitializers.count(nodeId) == 0) {
            ++inputFnAddrs[raw(node.function)];
        }
        if (node.op == LOp::Call && !ir::valid(node.function)) {
            ++inputIndirectCalls;
        }
    }
    for (const auto& [callee, count] : inputFnAddrs) {
        const auto outIt = outputFnAddrs.find(callee);
        const std::size_t outCount =
            outIt == outputFnAddrs.end() ? std::size_t{0} : outIt->second;
        if (outCount != count) {
            findings.push_back(
                "module: function address " + std::to_string(callee) +
                " appears " + std::to_string(count) +
                " time(s) in the input and " + std::to_string(outCount) +
                " time(s) in the output (the lowering is 1:1)");
        }
    }
    if (inputIndirectCalls != outputIndirectCalls) {
        findings.push_back("module: input has " +
                           std::to_string(inputIndirectCalls) +
                           " indirect calls, the output has " +
                           std::to_string(outputIndirectCalls));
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

void verifyModule(const HModule& module, const ir::TypeTable& types,
                  const semantic::AnalysisResult& analysis,
                  const ir::VerifierContext& context) {
    HirChecker checker(module, types, analysis);
    checker.runModule();
    for (const Finding& finding : checker.take()) {
        context.fail(finding.owner, finding.object, finding.invariant,
                     finding.span);
    }
}

void verifyFunction(const HModule& module, const HFunction& function,
                    const ir::TypeTable& types,
                    const semantic::AnalysisResult& analysis,
                    const ir::VerifierContext& context) {
    // Single-function scope (§28.5). GlobalRef resolution needs the module
    // globals, so the check runs over the full module view and reports the
    // findings owned by this function plus module-global resolution findings.
    HirChecker checker(module, types, analysis);
    checker.runModule();
    const std::string owner = "func @" + function.name;
    for (const Finding& finding : checker.take()) {
        if (finding.owner == owner || finding.owner == "module") {
            context.fail(finding.owner, finding.object, finding.invariant,
                         finding.span);
        }
    }
}

}  // namespace infinity::ir::hir
