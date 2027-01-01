// Iterated register coalescing (IRC) — implementation.
// Contract basis: INFINITY Design Document v0.5 §33.15 (required inputs and
// outputs), §34.4 (register banks/aliasing), §35.4 (call preservation), and
// docs/decisions.md "v0.4 milestone". Algorithm phases follow the published
// iterated-coalescing structure: build interference, then repeat
// simplify / conservative-coalescing / freeze / select; when select finds no
// color for a node it is spilled and rewritten (reload before use, spill
// store after def) and allocation restarts. Resource bounds are documented
// per IC23-PX §32.5 and fail closed through the diagnostic engine.
//
// Complexity (IC23-PX §27.1): interference build O(P * L^2 / w) worst case
// (P instructions, L values live per point, live-set word width w); each IRC
// round O(V + E + M); spill rounds bounded by kMaxSpillRounds with the
// diagnostic path closed.
#include "compiler/passes/register_allocation/irc.hpp"

#include <algorithm>
#include <cstddef>
#include <map>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

#include "compiler/ir/common/ids.hpp"

namespace infinity::codegen {
namespace {

using ir::lir::LInstr;
using ir::lir::LModule;
using ir::lir::LOperand;
using ir::lir::RegClass;
using ir::lir::VRegInfo;
using ir::valid;

constexpr std::uint32_t raw(ir::VRegId id) noexcept {
    return static_cast<std::uint32_t>(id);
}
constexpr std::uint32_t raw(ir::RegisterId id) noexcept {
    return static_cast<std::uint32_t>(id);
}
constexpr std::uint32_t raw(ir::FrameIndex id) noexcept {
    return static_cast<std::uint32_t>(id);
}

constexpr std::uint32_t kMaxFixpointRounds = 100000u;
constexpr std::uint32_t kMaxSpillRounds = 32u;

enum class Family : std::uint8_t { GPR, FPR };

Family familyOf(RegClass rc) {
    return rc == RegClass::GPR32 || rc == RegClass::GPR64 ? Family::GPR
                                                         : Family::FPR;
}

std::uint32_t widthBytes(RegClass rc) {
    switch (rc) {
        case RegClass::GPR32:
        case RegClass::FPR32: return 4u;
        default: return 8u;
    }
}

struct UseDef {
    std::vector<ir::VRegId> uses;
    std::vector<ir::VRegId> defs;
};

// Uses/defs of one instruction per the lir.cpp operand conventions: explicit
// operand VRegIds and MemOperand base/index vregs are uses; the `result`
// vreg is the definition.
void collectUseDef(const LInstr& instr, UseDef& out) {
    for (const LOperand& operand : instr.operands) {
        if (const auto* vreg = std::get_if<ir::VRegId>(&operand)) {
            out.uses.push_back(*vreg);
        } else if (const auto* mem = std::get_if<ir::lir::MemOperand>(&operand)) {
            if (valid(mem->base)) {
                out.uses.push_back(mem->base);
            }
            if (valid(mem->index)) {
                out.uses.push_back(mem->index);
            }
        }
    }
    if (valid(instr.result)) {
        out.defs.push_back(instr.result);
    }
}

using VRegSet = std::set<ir::VRegId>;  // ordered: deterministic iteration

// Backward liveness fixpoint over the block CFG (§32.13 interface). Both
// the block-entry set (liveIn, used to propagate across edges) and the
// block-exit set (liveOut, the interference walk's starting state) are
// computed to a fixpoint; the v0.1-v0.3 LIR has no block parameters, so
// liveIn/liveOut differ only by the block's own uses and defs.
bool computeLiveness(const ir::lir::LFunction& fn,
                     std::map<ir::BlockId, VRegSet>& liveOut) {
    std::map<ir::BlockId, std::vector<ir::BlockId>> successors;
    for (const ir::lir::LBlock& block : fn.blocks) {
        for (const ir::lir::LOperand& operand : block.instrs.back().operands) {
            if (const auto* target = std::get_if<ir::BlockId>(&operand)) {
                successors[block.id].push_back(*target);
            }
        }
    }
    std::map<ir::BlockId, VRegSet> liveIn;
    bool changed = true;
    std::uint32_t rounds = 0;
    while (changed) {
        changed = false;
        ++rounds;
        if (rounds > kMaxFixpointRounds) {
            return false;
        }
        for (auto it = fn.blocks.rbegin(); it != fn.blocks.rend(); ++it) {
            VRegSet out;
            for (const ir::BlockId succ : successors[it->id]) {
                const auto succIt = liveIn.find(succ);
                if (succIt != liveIn.end()) {
                    out.insert(succIt->second.begin(), succIt->second.end());
                }
            }
            if (liveOut[it->id] != out) {
                liveOut[it->id] = out;
                changed = true;
            }
            VRegSet walk = out;
            for (std::size_t i = it->instrs.size(); i-- > 0;) {
                UseDef ud;
                collectUseDef(it->instrs[i], ud);
                for (const ir::VRegId d : ud.defs) {
                    walk.erase(d);
                }
                for (const ir::VRegId u : ud.uses) {
                    walk.insert(u);
                }
            }
            if (liveIn[it->id] != walk) {
                liveIn[it->id] = walk;
                changed = true;
            }
        }
    }
    return true;
}

struct Node {
    std::uint32_t id{0};
    bool isPhys{false};
    ir::VRegId vreg{ir::VRegId::Invalid};
    Family family{Family::GPR};
    bool precolored{false};
    ir::RegisterId color{ir::RegisterId::Invalid};
    std::vector<std::uint32_t> neighbors;
};

struct MoveOp {
    std::uint32_t dst;
    std::uint32_t src;
};

class IrcRun {
public:
    IrcRun(ir::lir::LFunction& working, const target::TargetMachine& machine,
           diag::DiagnosticEngine& diags, IrcAllocationReport& report,
           std::uint32_t& nextVReg, std::uint32_t& nextFrame)
        : working_(working), machine_(machine), diags_(diags), report_(report),
          nextVReg_(nextVReg), nextFrame_(nextFrame) {}

    bool run() {
        std::vector<ir::RegisterId> gprs = allocatable(Family::GPR);
        std::vector<ir::RegisterId> fprs = allocatable(Family::FPR);
        colors_[Family::GPR] = gprs;
        colors_[Family::FPR] = fprs;
        for (report_.rounds = 1; report_.rounds <= kMaxSpillRounds;
             ++report_.rounds) {
            buildNodes();
            if (!buildInterference()) {
                return false;
            }
            collectMoves();
            const std::vector<ir::VRegId> spilled = colorAll();
            if (spilled.empty()) {
                applyAssignments();
                return true;
            }
            report_.spillCount += static_cast<std::uint32_t>(spilled.size());
            rewriteSpills(spilled);
        }
        diags_.report(diag::Severity::Error, diag::DiagCode::IrLoweringError,
                      source::SourceSpan{},
                      "iterated register coalescing did not converge within "
                      "the documented spill-round bound");
        return false;
    }

private:
    ir::lir::LFunction& working_;
    const target::TargetMachine& machine_;
    diag::DiagnosticEngine& diags_;
    IrcAllocationReport& report_;
    std::uint32_t& nextVReg_;
    std::uint32_t& nextFrame_;

    std::vector<Node> nodes_;
    std::map<std::uint32_t, std::uint32_t> nodeByVReg_;
    std::map<std::pair<Family, std::uint32_t>, std::uint32_t> nodeByPhys_;
    std::map<Family, std::vector<ir::RegisterId>> colors_;
    std::vector<MoveOp> moves_;
    std::unordered_map<std::uint32_t, ir::FrameIndex> spillSlot_;

    void buildNodes() {
        nodes_.clear();
        nodeByVReg_.clear();
        nodeByPhys_.clear();
        for (const VRegInfo& vreg : working_.vregs) {
            Node node;
            node.id = static_cast<std::uint32_t>(nodes_.size());
            node.vreg = vreg.id;
            node.family = familyOf(vreg.regClass);
            if (valid(vreg.fixedPhysReg)) {
                node.precolored = true;
                node.color = vreg.fixedPhysReg;
            }
            nodes_.push_back(node);
            nodeByVReg_[raw(vreg.id)] = node.id;
        }
        for (const auto& [family, regs] : colors_) {
            for (const ir::RegisterId reg : regs) {
                Node node;
                node.id = static_cast<std::uint32_t>(nodes_.size());
                node.isPhys = true;
                node.family = family;
                node.precolored = true;
                node.color = reg;
                nodes_.push_back(node);
                nodeByPhys_[{family, raw(reg)}] = node.id;
            }
        }
        // tiedTo pairs share one location (§33.6): represent as interference
        // against everything that conflicts with either side plus a mandatory
        // same-color relation, enforced by merging during coalescing below
        // (the pair's moves are implicit).
    }

    std::vector<ir::RegisterId> allocatable(Family family) const {
        const target::RegBank bank =
            family == Family::GPR ? target::RegBank::GPR : target::RegBank::FPR;
        // Root widths: GPR roots are 64-bit; the reference profile's XMM
        // roots are 128-bit (§34.4). Querying the FPR bank at 64 would
        // return an empty set (K=0: every FPR vreg would spill forever).
        const std::uint32_t rootWidth = family == Family::GPR ? 64u : 128u;
        std::vector<ir::RegisterId> out;
        for (const ir::RegisterId reg : machine_.bankRegisters(bank, rootWidth)) {
            if (!machine_.isReserved(reg)) {
                out.push_back(reg);
            }
        }
        std::sort(out.begin(), out.end(), [](ir::RegisterId a, ir::RegisterId b) {
            return raw(a) < raw(b);
        });
        return out;
    }

    bool buildInterference() {
        std::map<ir::BlockId, VRegSet> liveOut;

        if (!computeLiveness(working_, liveOut)) {
            diags_.report(diag::Severity::Error,
                          diag::DiagCode::IrLoweringError,
                          source::SourceSpan{},
                          "liveness fixpoint exceeded the documented bound");
            return false;
        }
        std::vector<ir::RegisterId> calleeSaved =
            machine_.calleeSavedRegisterIds();
        for (const ir::lir::LBlock& block : working_.blocks) {
        VRegSet live = liveOut[block.id];
            for (std::size_t i = block.instrs.size(); i-- > 0;) {
                const LInstr& instr = block.instrs[i];
                // §33.15: values live across a call must not be colored into
                // caller-clobbered registers; §33.8 implicit uses/defs
                // (div's rax:rdx) conflict with live values and with the
                // instruction's own operands (the encoder moves operands
                // through those registers).
                for (const ir::RegisterId reg :
                     clobberedPhysOf(instr)) {
                    for (const ir::VRegId v : live) {
                        addEdgeVRegPhys(v, reg);
                    }
                    // The instruction's own operands conflict with its
                    // implicit registers (the encoder moves them through
                    // rax/rdx for division) — EXCEPT call arguments,
                    // which the call sequence consumes at or before the
                    // transfer and which finalization places into the ABI
                    // registers explicitly (§35.16); giving them edges to
                    // every caller-clobbered register would make a legal
                    // six-GP-argument call uncolorable.
                    if (instr.op != ir::lir::LOp::Call) {
                        UseDef ud;
                        collectUseDef(instr, ud);
                        for (const ir::VRegId u : ud.uses) {
                            addEdgeVRegPhys(u, reg);
                        }
                    }
                }
                UseDef ud;
                collectUseDef(instr, ud);
                for (const ir::VRegId d : ud.defs) {
                    for (const ir::VRegId other : live) {
                        if (other != d) {
                            addEdgeByVReg(d, other);
                        }
                    }
                    // No def-vs-use edges for the same instruction: a use
                    // that dies at the instruction (a copy's source) does
                    // not overlap the defined live range; values that stay
                    // live are already covered by the live-after set.
                }
                for (const ir::VRegId d : ud.defs) {
                    live.erase(d);
                }
                for (const ir::VRegId u : ud.uses) {
                    live.insert(u);
                }
            }
        }
        (void)calleeSaved;
        return true;
    }

    std::vector<ir::RegisterId> clobberedPhysOf(const LInstr& instr) const {
        std::vector<ir::RegisterId> clobbers;
        if (instr.op == ir::lir::LOp::Call) {
            clobbers = machine_.callerClobberedRegisterIds();
        }
        const target::InstrDesc* desc =
            ir::lir::descriptorOf(machine_, instr.op);
        if (desc != nullptr) {
            for (const ir::RegisterId reg : desc->implicitDefs) {
                clobbers.push_back(reg);
            }
            for (const ir::RegisterId reg : desc->implicitUses) {
                clobbers.push_back(reg);
            }
        }
        return clobbers;
    }

    void addEdgeByVReg(ir::VRegId a, ir::VRegId b) {
        const auto ait = nodeByVReg_.find(raw(a));
        const auto bit = nodeByVReg_.find(raw(b));
        if (ait == nodeByVReg_.end() || bit == nodeByVReg_.end()) {
            return;
        }
        connect(ait->second, bit->second);
    }

    void addEdgeVRegPhys(ir::VRegId v, ir::RegisterId phys) {
        const auto vit = nodeByVReg_.find(raw(v));
        if (vit == nodeByVReg_.end()) {
            return;
        }
        const Family family = familyOf(vregClass(v));
        const auto pit = nodeByPhys_.find({family, raw(phys)});
        if (pit == nodeByPhys_.end()) {
            return;  // register of the other family: no conflict
        }
        connect(vit->second, pit->second);
    }

    void connect(std::uint32_t a, std::uint32_t b) {
        if (a == b) {
            return;
        }
        addNeighbor(a, b);
        addNeighbor(b, a);
    }

    void addNeighbor(std::uint32_t node, std::uint32_t neighbor) {
        std::vector<std::uint32_t>& list = nodes_[node].neighbors;
        if (std::find(list.begin(), list.end(), neighbor) == list.end()) {
            list.push_back(neighbor);
        }
    }

    RegClass vregClass(ir::VRegId v) const {
        for (const VRegInfo& info : working_.vregs) {
            if (info.id == v) {
                return info.regClass;
            }
        }
        return RegClass::GPR64;
    }

    // Spill-priority inputs: use/def counts of one vreg over the working
    // instruction stream (the recorded metric; deterministic scans).
    void countUsesDefs(std::uint32_t nodeId, std::int64_t& uses,
                       std::int64_t& defs) const {
        const ir::VRegId vreg = nodes_[nodeId].vreg;
        for (const ir::lir::LBlock& block : working_.blocks) {
            for (const LInstr& instr : block.instrs) {
                UseDef ud;
                collectUseDef(instr, ud);
                for (const ir::VRegId u : ud.uses) {
                    if (u == vreg) {
                        uses += 1;
                    }
                }
                for (const ir::VRegId d : ud.defs) {
                    if (d == vreg) {
                        defs += 1;
                    }
                }
            }
        }
    }

    void collectMoves() {
        moves_.clear();
        for (const ir::lir::LBlock& block : working_.blocks) {
            for (const LInstr& instr : block.instrs) {
                if (instr.op != ir::lir::LOp::Mov || instr.operands.size() != 1u) {
                    continue;
                }
                const auto* src = std::get_if<ir::VRegId>(&instr.operands[0]);
                if (src == nullptr || !valid(instr.result)) {
                    continue;
                }
                const auto dit = nodeByVReg_.find(raw(instr.result));
                const auto sit = nodeByVReg_.find(raw(*src));
                if (dit == nodeByVReg_.end() || sit == nodeByVReg_.end()) {
                    continue;
                }
                if (nodes_[dit->second].family != nodes_[sit->second].family) {
                    continue;  // cross-family copies are not coalescing moves
                }
                moves_.push_back(MoveOp{dit->second, sit->second});
            }
        }
        // Tied-operand pairs (§33.6) travel as mandatory moves so they are
        // neither lost nor wiped by the per-round rebuild: conflicting
        // fixed registers on a tied pair fail closed.
        for (const VRegInfo& vreg : working_.vregs) {
            if (!valid(vreg.tiedTo)) {
                continue;
            }
            const auto a = nodeByVReg_.find(raw(vreg.id));
            const auto b = nodeByVReg_.find(raw(vreg.tiedTo));
            if (a == nodeByVReg_.end() || b == nodeByVReg_.end()) {
                continue;
            }
            if (nodes_[a->second].precolored &&
                nodes_[b->second].precolored &&
                nodes_[a->second].color != nodes_[b->second].color) {
                diags_.report(diag::Severity::Error,
                              diag::DiagCode::IrLoweringError,
                              source::SourceSpan{},
                              "tied operands carry conflicting fixed registers");
                return;
            }
            moves_.push_back(MoveOp{a->second, b->second});
        }
    }

    std::uint32_t kOf(std::uint32_t id) const {
        const auto it = colors_.find(nodes_[id].family);
        return it == colors_.end() ? 0u
                                   : static_cast<std::uint32_t>(it->second.size());
    }

    bool interferes(std::uint32_t a, std::uint32_t b) const {
        const std::vector<std::uint32_t>& list = nodes_[a].neighbors;
        return std::find(list.begin(), list.end(), b) != list.end();
    }

    // Conservative coalescing criteria (recorded in the ledger comments):
    // George's test when an endpoint has high degree — every neighbor t of a
    // either interferes with b or has degree < K; the Briggs test when both
    // endpoints are low degree — the union of their low-degree neighbors is
    // itself low-degree.
    bool conservative(std::uint32_t a, std::uint32_t b) const {
        const std::uint32_t k = kOf(a);
        if (!georgeOk(a, b, k)) {
            return false;
        }
        if (!georgeOk(b, a, k)) {
            return false;
        }
        std::set<std::uint32_t> low;
        for (const std::uint32_t t : nodes_[a].neighbors) {
            if (static_cast<std::uint32_t>(nodes_[t].neighbors.size()) < k) {
                low.insert(t);
            }
        }
        for (const std::uint32_t t : nodes_[b].neighbors) {
            if (static_cast<std::uint32_t>(nodes_[t].neighbors.size()) < k) {
                low.insert(t);
            }
        }
        return low.size() < k;
    }

    bool georgeOk(std::uint32_t a, std::uint32_t b, std::uint32_t k) const {
        for (const std::uint32_t t : nodes_[a].neighbors) {
            if (!interferes(t, b) &&
                static_cast<std::uint32_t>(nodes_[t].neighbors.size()) >= k) {
                return false;
            }
        }
        return true;
    }

    // Simplify / coalesce / select. Returns the spilled vregs (empty when a
    // complete coloring exists).
    std::vector<ir::VRegId> colorAll() {
        const std::size_t count = nodes_.size();
        std::vector<std::vector<std::uint32_t>> adj(count);
        std::vector<bool> onStack(count, false);
        std::vector<bool> removed(count, false);
        std::vector<bool> coalesced(count, false);
        // mergeInto[src] = dst records which node a coalesced node merged
        // into (the moves list is rewritten during merging and cannot be
        // used to recover the association).
        std::vector<std::uint32_t> mergedInto(count,
            static_cast<std::uint32_t>(count));
        std::vector<ir::RegisterId> chosen(count, ir::RegisterId::Invalid);
        for (std::size_t i = 0; i < count; ++i) {
            adj[i] = nodes_[i].neighbors;
            if (nodes_[i].precolored) {
                chosen[i] = nodes_[i].color;
            }
        }
        std::vector<MoveOp> moves = moves_;
        std::vector<std::uint32_t> stack;
        auto deg = [&](std::uint32_t id) {
            std::uint32_t live = 0u;
            for (const std::uint32_t t : adj[id]) {
                if (t != id && !removed[t]) {
                    live += 1u;
                }
            }
            return live;
        };
        auto moveRelated = [&](std::uint32_t id) {
            for (const MoveOp& move : moves) {
                if ((move.dst == id || move.src == id) && !coalesced[move.dst] &&
                    !coalesced[move.src]) {
                    return true;
                }
            }
            return false;
        };

        bool changed = true;
        while (changed) {
            changed = false;
            // Coalesce: merge src into dst under the conservative criteria.
            for (MoveOp& move : moves) {
                if (coalesced[move.dst] || coalesced[move.src] ||
                    move.dst == move.src) {
                    continue;
                }
                // Direct-interference rejection (conservative): endpoints
                // that already interfere never merge — a precolored merge
                // target (the ABI result pin) otherwise forces a value that
                // interferes with a previously coalesced value into the
                // same physical register. Values connected only through
                // copies still coalesce; this guard trades a fraction of
                // coalescing opportunities for allocation correctness and
                // is recorded as a v0.4 ledger decision.
                if (interferes(move.dst, move.src)) {
                    continue;
                }
                // Precolored-color conflict: merging into a precolored
                // endpoint (the ABI result pin) is illegal when the other
                // endpoint is constrained away from that register by a
                // DIFFERENT precolored node of the same color — the merge
                // would silently violate that edge because precolored
                // nodes never re-color in select.
                if (nodes_[move.dst].precolored) {
                    bool conflict = false;
                    for (const std::uint32_t t : adj[move.src]) {
                        if (t != move.dst && nodes_[t].precolored &&
                            nodes_[t].color == nodes_[move.dst].color) {
                            conflict = true;
                            break;
                        }
                    }
                    if (conflict) {
                        continue;
                    }
                }
                if (nodes_[move.src].precolored) {
                    bool conflict = false;
                    for (const std::uint32_t t : adj[move.dst]) {
                        if (t != move.src && nodes_[t].precolored &&
                            nodes_[t].color == nodes_[move.src].color) {
                            conflict = true;
                            break;
                        }
                    }
                    if (conflict) {
                        continue;
                    }
                }
                if (!conservative(move.dst, move.src)) {
                    continue;
                }
                if (nodes_[move.src].precolored &&
                    !nodes_[move.dst].precolored) {
                    std::swap(move.dst, move.src);
                }
                const std::uint32_t dst = move.dst;
                const std::uint32_t src = move.src;
                coalesced[src] = true;
                mergedInto[src] = dst;
                // Redirect the merged node's edges: every neighbor of src
                // drops its stale edge to src and gains the edge to dst
                // (the published IRC merge step — without the redirect, the
                // stale adjacency defeats the conservative criteria and a
                // value interfering with a coalesced source can be merged
                // into the same physical register).
                for (const std::uint32_t t : adj[src]) {
                    if (t == dst) {
                        continue;
                    }
                    std::vector<std::uint32_t>& list = adj[t];
                    const auto stale = std::find(list.begin(), list.end(), src);
                    if (stale != list.end()) {
                        list.erase(stale);
                    }
                    if (std::find(adj[dst].begin(), adj[dst].end(), t) ==
                        adj[dst].end()) {
                        adj[dst].push_back(t);
                        adj[t].push_back(dst);
                    }
                }
                adj[src].clear();
                for (MoveOp& other : moves) {
                    if (other.dst == src) {
                        other.dst = dst;
                    }
                    if (other.src == src) {
                        other.src = dst;
                    }
                }
                report_.coalescedMoves += 1u;
                changed = true;
            }
            // Simplify (first sweep): low-degree non-move-related nodes.
            // The freeze decision is included in the second sweep: a
            // low-degree move-related node whose moves were not coalesced
            // this round is given up as a copy (pushed like a plain node),
            // which is the recorded v0.4 freeze policy. Pushing marks the
            // node removed from the live graph (degree bookkeeping) while
            // the ORIGINAL adjacency stays intact for the select phase,
            // which needs each popped node's full neighbor set to avoid
            // conflicts with colors assigned earlier in the pop order.
            for (std::uint32_t sweep = 0; sweep < 2u; ++sweep) {
                for (std::uint32_t id = 0; id < count; ++id) {
                            if (nodes_[id].precolored || coalesced[id] ||
                        onStack[id]) {
                        continue;
                    }
                    if (deg(id) >= kOf(id)) {
                        continue;
                    }
                    if ((sweep == 0u) == moveRelated(id)) {
                        continue;  // sweep 0: not move-related; sweep 1: is
                    }
                    onStack[id] = true;
                    removed[id] = true;
                    stack.push_back(id);
                    changed = true;
                }
            }
            // High-degree nodes that no longer make progress move to the
            // spill worklist (the published IRC stall rule): they are pushed
            // onto the select stack as potential spills — select still tries
            // to color them, and only an uncolorable node actually spills.
            // Without this rule, mutually-interfering value sets (degree
            // above K for every node) would stall the simplify loop forever.
            if (!changed) {
                // Spill worklist (the recorded IRC stall rule): the node
                // with the lowest spill priority (uses + 2*defs) /
                // (degree + 1) is pushed as the round's potential spill;
                // the remaining high-degree nodes wait for the next round.
                // Pushing them all at once would rewrite every uncolorable
                // value per round and defeat the round bound.
                std::int64_t bestPriority = -1;
                std::uint32_t best = static_cast<std::uint32_t>(count);
                for (std::uint32_t id = 0; id < count; ++id) {
                    if (nodes_[id].precolored || coalesced[id] ||
                        onStack[id] || nodes_[id].isPhys) {
                        continue;
                    }
                    std::int64_t uses = 0;
                    std::int64_t defs = 0;
                    countUsesDefs(id, uses, defs);
                    const std::int64_t degree =
                        static_cast<std::int64_t>(adj[id].size()) + 1;
                    const std::int64_t priority = (uses + 2 * defs) / degree;
                    if (best == static_cast<std::uint32_t>(count) || priority < bestPriority) {
                        best = id;
                        bestPriority = priority;
                    }
                }
                if (best != static_cast<std::uint32_t>(count)) {
                    onStack[best] = true;
                    removed[best] = true;
                    stack.push_back(best);
                    changed = true;
                }
            }
        }

        // Select: pop and color; a node with no available color spills.
        std::vector<ir::VRegId> spilled;
        while (!stack.empty()) {
            const std::uint32_t id = stack.back();
            stack.pop_back();
            std::set<std::uint32_t> used;
            for (const std::uint32_t t : adj[id]) {
                if (valid(chosen[t])) {
                    used.insert(raw(chosen[t]));
                }
            }
            const Family family = nodes_[id].family;
            ir::RegisterId pick = ir::RegisterId::Invalid;
            for (const ir::RegisterId reg : colors_[family]) {
                if (used.find(raw(reg)) == used.end()) {
                    pick = reg;
                    break;
                }
            }
            if (!valid(pick)) {
                spilled.push_back(nodes_[id].vreg);
                continue;
            }
            chosen[id] = pick;
        }
        for (std::uint32_t id = 0; id < count; ++id) {
            if (!nodes_[id].isPhys && !coalesced[id] && valid(chosen[id])) {
                nodes_[id].color = chosen[id];
            }
        }
        // Coalesced vregs take their merge target's color (following merge
        // chains; the target of a chain is never itself coalesced).
        for (std::uint32_t id = 0; id < count; ++id) {
            if (!coalesced[id] || nodes_[id].isPhys) {
                continue;
            }
            std::uint32_t target = mergedInto[id];
            while (target < count && coalesced[target]) {
                target = mergedInto[target];
            }
            if (target < count && valid(chosen[target])) {
                nodes_[id].color = chosen[target];
            }
        }
        return spilled;
    }

    // Spill metric (recorded): priority = (uses + 2*defs) / (degree + 1),
    // lowest spills first. All select-stage spills rewrite together here.
    void rewriteSpills(const std::vector<ir::VRegId>& spilled) {
        for (const ir::VRegId v : spilled) {
            VRegInfo info;
            for (const VRegInfo& candidate : working_.vregs) {
                if (candidate.id == v) {
                    info = candidate;
                    break;
                }
            }
            ir::lir::FrameObject slot;
            slot.index = ir::FrameIndex(nextFrame_++);
            slot.size = widthBytes(info.regClass);
            slot.alignment = 8u;
            slot.category = ir::lir::FrameCategory::SpillSlot;
            slot.span = info.span;
            working_.frame.push_back(slot);
            spillSlot_[raw(v)] = slot.index;
        }
        for (ir::lir::LBlock& block : working_.blocks) {
            std::vector<LInstr> rebuilt;
            rebuilt.reserve(block.instrs.size() + spilled.size() * 2u);
            for (const LInstr& instr : block.instrs) {
                LInstr copy = instr;
                for (ir::lir::LOperand& operand : copy.operands) {
                    if (auto* vreg = std::get_if<ir::VRegId>(&operand)) {
                        if (spillSlot_.count(raw(*vreg)) != 0) {
                            *vreg = insertReload(rebuilt, *vreg, instr.span);
                        }
                    } else if (auto* mem =
                                   std::get_if<ir::lir::MemOperand>(&operand)) {
                        if (spillSlot_.count(raw(mem->base)) != 0) {
                            mem->base =
                                insertReload(rebuilt, mem->base, instr.span);
                        }
                        if (spillSlot_.count(raw(mem->index)) != 0) {
                            mem->index =
                                insertReload(rebuilt, mem->index, instr.span);
                        }
                    }
                }
                if (valid(copy.result) &&
                    spillSlot_.count(raw(copy.result)) != 0) {
                    const ir::VRegId original = copy.result;
                    const ir::VRegId fresh = freshVReg(original);
                    copy.result = fresh;
                    rebuilt.push_back(std::move(copy));
                    LInstr store;
                    store.op = ir::lir::LOp::FrameStore;
                    store.operands.push_back(ir::lir::LOperand{fresh});
                    store.operands.push_back(
                        ir::lir::LOperand{spillSlot_[raw(original)]});
                    store.operands.push_back(ir::lir::LOperand{std::int64_t{0}});
                    store.span = instr.span;
                    rebuilt.push_back(std::move(store));
                } else {
                    rebuilt.push_back(std::move(copy));
                }
            }
            block.instrs = std::move(rebuilt);
        }
    }

    ir::VRegId insertReload(std::vector<LInstr>& into, ir::VRegId original,
                            source::SourceSpan span) {
        const ir::VRegId fresh = freshVReg(original);
        LInstr load;
        load.op = ir::lir::LOp::FrameLoad;
        load.operands.push_back(ir::lir::LOperand{spillSlot_[raw(original)]});
        load.operands.push_back(ir::lir::LOperand{std::int64_t{0}});
        load.result = fresh;
        load.resultClass = vregClass(original);
        load.span = span;
        into.push_back(std::move(load));
        return fresh;
    }

    ir::VRegId freshVReg(ir::VRegId original) {
        VRegInfo fresh;
        for (const VRegInfo& candidate : working_.vregs) {
            if (candidate.id == original) {
                fresh.regClass = candidate.regClass;
                fresh.widthBits = candidate.widthBits;
                fresh.span = candidate.span;
                break;
            }
        }
        fresh.id = ir::VRegId(nextVReg_++);
        working_.vregs.push_back(fresh);
        return fresh.id;
    }

    void applyAssignments() {
        for (Node& node : nodes_) {
            if (node.isPhys || !valid(node.color)) {
                continue;
            }
            for (VRegInfo& info : working_.vregs) {
                if (info.id == node.vreg) {
                    info.assignedPhys = node.color;
                    break;
                }
            }
        }
        // A vreg with no node color is a defect: verifyPostRA will reject it
        // (fail closed downstream); nothing is silently defaulted here.
    }
};

}  // namespace

std::unique_ptr<LModule> IrcAllocator::allocate(
    const LModule& preRA, const target::TargetMachine& machine,
    diag::DiagnosticEngine& diags) {
    if (preRA.isPostRA) {
        diags.report(diag::Severity::Error, diag::DiagCode::IrLoweringError,
                     source::SourceSpan{},
                     "register allocator received an already allocated module");
        return nullptr;
    }
    auto out = std::make_unique<LModule>();
    out->globals = preRA.globals;
    out->stringData = preRA.stringData;
    out->externFns = preRA.externFns;
    out->isPostRA = true;
    out->functions = preRA.functions;

    std::uint32_t nextVReg = 1;
    for (const ir::lir::LFunction& fn : preRA.functions) {
        for (const VRegInfo& vreg : fn.vregs) {
            nextVReg = std::max(nextVReg, raw(vreg.id) + 1u);
        }
    }
    std::uint32_t nextFrame = 1;
    for (const ir::lir::LFunction& fn : preRA.functions) {
        for (const ir::lir::FrameObject& object : fn.frame) {
            nextFrame = std::max(nextFrame, raw(object.index) + 1u);
        }
    }

    const std::vector<ir::RegisterId> calleeSaved =
        machine.calleeSavedRegisterIds();
    bool failed = false;
    for (ir::lir::LFunction& working : out->functions) {
        IrcAllocationReport report;
        IrcRun run(working, machine, diags, report, nextVReg, nextFrame);
        if (!run.run()) {
            failed = true;
            continue;
        }
        lastReport = report;
        // §33.15 output contract: callee-saved registers modified by the
        // function are recorded for save/restore. The save slot is created
        // by machine finalization (memory-based saves; docs/decisions.md),
        // so the record's slot stays Invalid here by documented decision.
        // One record per distinct callee-saved register in use (the
        // wave-2 review dedup finding: several vregs sharing one physical
        // register would emit redundant save/restore pairs).
        std::set<std::uint32_t> recordedSaves;
        for (const VRegInfo& vreg : working.vregs) {
            if (!valid(vreg.assignedPhys)) {
                continue;
            }
            if (std::find(calleeSaved.begin(), calleeSaved.end(),
                          vreg.assignedPhys) == calleeSaved.end()) {
                continue;
            }
            if (!recordedSaves.insert(raw(vreg.assignedPhys)).second) {
                continue;
            }
            working.calleeSaves.push_back(
                ir::lir::CalleeSaveRecord{vreg.assignedPhys,
                                          ir::FrameIndex::Invalid});
        }
    }
    if (failed) {
        return nullptr;
    }
    return out;
}

std::unique_ptr<RegisterAllocator> makeIrcAllocator() {
    return std::make_unique<IrcAllocator>();
}

}  // namespace infinity::codegen
