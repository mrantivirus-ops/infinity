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
// Complexity (IC23-PX §27.1, wave 3 corrected; wave 4 measured and
// restructured — the measured hot paths are now indexed, see docs/
// decisions.md "Wave 4"): interference build walks each instruction over
// the live set (std::set-based live sets, so each membership/insert is
// logarithmic; O(P * L log L) with P instructions and L values live at a
// point). The wave-3 O(V*P) spill-metric scan (countUsesDefs rescanning
// the whole stream per stall candidate) was 64.5% of a measured stress
// compile; use/def counts are now computed once per round by one O(P)
// walk and the metric lookup is O(1). The vreg table is indexed by raw
// id (vregIndex_), so vregClass/applyAssignments/freshVReg lookups are
// O(1) instead of O(V)/O(V^2). The adjacency lists and every tie-break
// and selection order are unchanged (owner-selected algorithm, IRC, with
// the recorded specifics intact).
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
// liveIn/liveOut differ only by the block's own uses and defs. Fails
// closed through diags (empty block without a terminator, or the round
// bound exceeded — the pre-RA verifier normally rejects both first, but
// --no-verify must not reach UB).
bool computeLiveness(const ir::lir::LFunction& fn, diag::DiagnosticEngine& diags,
                     std::map<ir::BlockId, VRegSet>& liveOut) {
    std::map<ir::BlockId, std::vector<ir::BlockId>> successors;
    for (const ir::lir::LBlock& block : fn.blocks) {
        if (block.instrs.empty()) {
            diags.report(diag::Severity::Error, diag::DiagCode::IrLoweringError,
                         source::SourceSpan{},
                         "liveness input has an empty block (no terminator)");
            return false;
        }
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
        colors_[familyIdx(Family::GPR)] = std::move(gprs);
        colors_[familyIdx(Family::FPR)] = std::move(fprs);
        // §33.15 constraint inputs the v0.4 allocator does not consume
        // (recorded deferred item): reject them explicitly at the trust
        // boundary instead of silently ignoring them (IC23-PX fail-closed;
        // the v0.1-v0.3 front end emits none of them, so the guard is
        // behavior-neutral today).
        for (const VRegInfo& vreg : working_.vregs) {
            if (vreg.earlyClobber || vreg.lateUse || valid(vreg.subregOf)) {
                diags_.report(diag::Severity::Error,
                              diag::DiagCode::IrLoweringError, vreg.span,
                              "register-allocation constraint input is not "
                              "implemented in the v0.4 allocator "
                              "(earlyClobber/lateUse/subregOf)");
                return false;
            }
        }
        for (report_.rounds = 1; report_.rounds <= kMaxSpillRounds;
             ++report_.rounds) {
            if (!buildNodes()) {
                return false;
            }
            if (!buildInterference()) {
                return false;
            }
            if (!collectMoves()) {
                return false;
            }
            const std::vector<ir::VRegId> spilled = colorAll();
            if (spilled.empty()) {
                // §33.15 required output: tied-operand pairs share one
                // location. The pair merges as moves; a pair whose merge
                // failed the conservative criteria would silently land in
                // two registers, so verify the colors and fail closed.
                for (const VRegInfo& vreg : working_.vregs) {
                    if (!valid(vreg.tiedTo)) {
                        continue;
                    }
                    const auto a = nodeByVReg_.find(raw(vreg.id));
                    const auto b = nodeByVReg_.find(raw(vreg.tiedTo));
                    if (a == nodeByVReg_.end() || b == nodeByVReg_.end() ||
                        !valid(nodes_[a->second].color) ||
                        nodes_[a->second].color != nodes_[b->second].color) {
                        diags_.report(diag::Severity::Error,
                                      diag::DiagCode::IrLoweringError, vreg.span,
                                      "tied operands did not share one "
                                      "physical register after coloring");
                        return false;
                    }
                }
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
    // Wave 4 measured optimization (Directive 001): lookup-only hash
    // indexes (never iterated; determinism is unaffected). The wave-3
    // std::map forms cost a cache-miss-heavy tree walk per edge during
    // interference build (60.4% of the measured 200-local stress compile,
    // see docs/decisions.md "Wave 4").
    std::unordered_map<std::uint32_t, std::uint32_t> nodeByVReg_;
    std::unordered_map<std::uint64_t, std::uint32_t> nodeByPhys_;
    std::array<std::vector<ir::RegisterId>, 2> colors_;
    std::vector<MoveOp> moves_;
    std::unordered_map<std::uint32_t, ir::FrameIndex> spillSlot_;
    // Wave 4 measured optimization (Directive 001): raw-vreg-id index over
    // working_.vregs, rebuilt at each round start (buildNodes) and extended
    // by freshVReg. Kills the O(V)/O(V^2) scans of vregClass, applyAssignments
    // and the spill-rewrite info lookups without changing any decision.
    std::unordered_map<std::uint32_t, std::size_t> vregIndex_;

    static constexpr std::size_t familyIdx(Family family) {
        return family == Family::GPR ? 0u : 1u;
    }

    static constexpr std::uint64_t physKey(Family family,
                                           std::uint32_t rawReg) {
        return (static_cast<std::uint64_t>(familyIdx(family)) << 32) |
               static_cast<std::uint64_t>(rawReg);
    }

    bool buildNodes() {
        nodes_.clear();
        nodeByVReg_.clear();
        nodeByPhys_.clear();
        nodeByPhys_.reserve(64u);
        vregIndex_.clear();
        vregIndex_.reserve(working_.vregs.size() * 2u + 1u);
        for (std::size_t i = 0; i < working_.vregs.size(); ++i) {
            vregIndex_[raw(working_.vregs[i].id)] = i;
        }
        for (const VRegInfo& vreg : working_.vregs) {
            Node node;
            node.id = static_cast<std::uint32_t>(nodes_.size());
            node.vreg = vreg.id;
            node.family = familyOf(vreg.regClass);
            if (valid(vreg.fixedPhysReg)) {
                node.precolored = true;
                // §34.4 aliasing: the pin may name a register VIEW; the
                // graph, the color sets and the interference edges are
                // keyed by storage-unit ROOTS, so resolve the pin through
                // the target model (a pin that does not resolve to an
                // allocatable root of the vreg's family fails closed — a
                // raw view id would silently never match the root-keyed
                // tables and the pin would be ignored).
                const target::PhysReg* pin = machine_.tryRegInfo(vreg.fixedPhysReg);
                if (pin == nullptr) {
                    diags_.report(diag::Severity::Error,
                                  diag::DiagCode::IrLoweringError, vreg.span,
                                  "fixed-register constraint names a register "
                                  "that is not in the target model");
                    return false;
                }
                const ir::RegisterId pinRoot = valid(pin->root)
                                                   ? pin->root
                                                   : vreg.fixedPhysReg;
                const auto& regs = colors_[familyIdx(node.family)];
                if (std::find(regs.begin(), regs.end(), pinRoot) == regs.end()) {
                    diags_.report(diag::Severity::Error,
                                  diag::DiagCode::IrLoweringError, vreg.span,
                                  "fixed-register constraint resolves to a "
                                  "register outside the vreg's allocatable "
                                  "bank");
                    return false;
                }
                node.color = pinRoot;
            }
            nodes_.push_back(node);
            nodeByVReg_[raw(vreg.id)] = node.id;
        }
        for (std::size_t i = 0; i < colors_.size(); ++i) {
            for (const ir::RegisterId reg : colors_[i]) {
                Node node;
                node.id = static_cast<std::uint32_t>(nodes_.size());
                node.isPhys = true;
                node.family = static_cast<Family>(i);
                node.precolored = true;
                node.color = reg;
                nodes_.push_back(node);
                nodeByPhys_[physKey(static_cast<Family>(i), raw(reg))] =
                    node.id;
            }
        }
        // tiedTo pairs share one location (§33.6): represent as interference
        // against everything that conflicts with either side plus a mandatory
        // same-color relation, enforced by merging during coalescing below
        // (the pair's moves are implicit).
        return true;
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

        if (!computeLiveness(working_, diags_, liveOut)) {
            return false;
        }
        for (const ir::lir::LBlock& block : working_.blocks) {
            VRegSet live = liveOut[block.id];
            for (std::size_t i = block.instrs.size(); i-- > 0;) {
                const LInstr& instr = block.instrs[i];
                UseDef ud;
                collectUseDef(instr, ud);
                // §33.15: values live across a call must not be colored into
                // caller-clobbered registers; §33.8 implicit uses/defs
                // (div's rax:rdx) conflict with live values and with the
                // instruction's own operands (the encoder moves operands
                // through those registers).
                for (const ir::RegisterId reg :
                     clobberedPhysOf(instr)) {
                    for (const ir::VRegId v : live) {
                        // The instruction's own DEFINITIONS take no
                        // caller-clobber edges: the recorded rule gives
                        // edges to live-through values and non-call implicit
                        // operands only (a call's result is recovered from
                        // the ABI result register into its home, so any
                        // register is legal — giving the result edges to all
                        // 16 XMM nodes forces every live FP call result to
                        // spill).
                        if (std::find(ud.defs.begin(), ud.defs.end(), v) !=
                            ud.defs.end()) {
                            continue;
                        }
                        addEdgeVRegPhys(v, reg);
                    }
                    // The instruction's own operand uses conflict with its
                    // implicit registers (the encoder moves them through
                    // rax/rdx for division) — EXCEPT call arguments,
                    // which the call sequence consumes at or before the
                    // transfer and which finalization places into the ABI
                    // registers explicitly (§35.16); giving them edges to
                    // every caller-clobbered register would make a legal
                    // six-GP-argument call uncolorable.
                    if (instr.op != ir::lir::LOp::Call) {
                        for (const ir::VRegId u : ud.uses) {
                            addEdgeVRegPhys(u, reg);
                        }
                    }
                }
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
        // Restore the sorted duplicate-free adjacency invariant (see
        // addNeighbor): one sort+unique pass per node replaces the wave-3
        // per-insert membership dedup. Duplicate edges arise legitimately —
        // a vreg redefined at several points re-attempts the pairs against
        // the same live neighbors.
        for (Node& node : nodes_) {
            std::sort(node.neighbors.begin(), node.neighbors.end());
            node.neighbors.erase(
                std::unique(node.neighbors.begin(), node.neighbors.end()),
                node.neighbors.end());
        }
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
        const auto pit = nodeByPhys_.find(physKey(family, raw(phys)));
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

    // Wave 4 measured optimization (Directive 001): during the interference
    // walk the neighbor lists are APPEND-ONLY (O(1) amortized, no membership
    // check); buildInterference finishes with one sort+unique pass per node,
    // restoring the sorted duplicate-free invariant every later consumer
    // (interferes binary search, colorAll adjacency copy, conservative/
    // george degree reads) relies on. The wave-3 sorted-insert form paid a
    // ~degree/2 memmove per edge — measured 19.5 GB of memmove traffic on
    // the 200-local stress compile (18.6 s of the 21.4 s interference walk).
    void addNeighbor(std::uint32_t node, std::uint32_t neighbor) {
        nodes_[node].neighbors.push_back(neighbor);
    }

    RegClass vregClass(ir::VRegId v) {
        const auto it = vregIndex_.find(raw(v));
        if (it != vregIndex_.end()) {
            return working_.vregs[it->second].regClass;
        }
        // Unregistered vreg: fail closed through the diagnostic engine
        // (the pre-RA verifier rejects this first; --no-verify must not
        // reach a silent default family).
        diags_.report(diag::Severity::Error, diag::DiagCode::IrLoweringError,
                      source::SourceSpan{},
                      "register allocation references an unregistered vreg");
        return RegClass::GPR64;
    }

    // Collects the coalescing moves. Returns false when the tied-pair
    // fixed-register conflict fires (the run must fail, not continue —
    // IC23-PX §16.4 fail-closed: the object must not be written while
    // the engine carries an Error).
    bool collectMoves() {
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
                return false;
            }
            moves_.push_back(MoveOp{a->second, b->second});
        }
        return true;
    }

    std::uint32_t kOf(std::uint32_t id) const {
        return static_cast<std::uint32_t>(
            colors_[familyIdx(nodes_[id].family)].size());
    }

    bool interferes(std::uint32_t a, std::uint32_t b) const {
        const std::vector<std::uint32_t>& list = nodes_[a].neighbors;
        return std::binary_search(list.begin(), list.end(), b);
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
        // Wave 4 measured optimization (Directive 001): the spill metric's
        // use/def inputs are computed ONCE per round by a single O(P) walk
        // over the working stream (the stream is frozen for this round —
        // rewriteSpills only runs after colorAll returns spilled). The
        // wave-3 form rescanned the whole stream per stall candidate
        // (O(V*P) — 64.5% of the measured stress compile). The recorded
        // metric formula and the first-wins tie-break are unchanged.
        std::unordered_map<std::uint32_t, std::pair<std::int64_t, std::int64_t>>
            useDefCounts;
        useDefCounts.reserve(working_.vregs.size() * 2u + 1u);
        for (const ir::lir::LBlock& block : working_.blocks) {
            for (const LInstr& instr : block.instrs) {
                UseDef ud;
                collectUseDef(instr, ud);
                for (const ir::VRegId u : ud.uses) {
                    ++useDefCounts[raw(u)].first;
                }
                for (const ir::VRegId d : ud.defs) {
                    ++useDefCounts[raw(d)].second;
                }
            }
        }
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
        // Wave 4 measured optimization (Directive 001): currentDegree[i]
        // incrementally maintains exactly the value the wave-3 dynamic
        // deg(i) recomputed by scanning adj[i] (count of non-removed
        // neighbors): pushed (removed) nodes decrement their neighbors,
        // merge redirects adjust the affected endpoints. Every consultation
        // point sees the same number as the rescan form, so the simplify/
        // freeze decisions are unchanged; the O(V*E) rescan per sweep was
        // the second measured hot path of the stress compile.
        std::vector<std::uint32_t> currentDegree(count, 0u);
        for (std::size_t i = 0; i < count; ++i) {
            currentDegree[i] = static_cast<std::uint32_t>(adj[i].size());
        }
        auto deg = [&](std::uint32_t id) { return currentDegree[id]; };
        // moveRelatedFlag caches the per-node move-related predicate; it is
        // recomputed after each successful merge (the only event that
        // rewrites move endpoints or coalesces endpoints). The wave-3 form
        // rescanned the whole moves list per node per sweep (O(V*M) per
        // iteration). Same predicate, same truth value at consultation time.
        std::vector<std::uint8_t> moveRelatedFlag(count, 0u);
        auto rebuildMoveRelated = [&]() {
            for (std::uint8_t& flag : moveRelatedFlag) {
                flag = 0u;
            }
            for (const MoveOp& move : moves) {
                if (coalesced[move.dst] || coalesced[move.src]) {
                    continue;
                }
                moveRelatedFlag[move.dst] = 1u;
                moveRelatedFlag[move.src] = 1u;
            }
        };
        rebuildMoveRelated();
        auto moveRelated = [&](std::uint32_t id) {
            return moveRelatedFlag[id];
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
                // Current-adjacency guard (wave 3): an earlier merge in this
                // round may have redirected a neighbor's edge so the two
                // endpoints now interfere in adj even though the ORIGINAL
                // graph (nodes_.neighbors) shows no edge — test the merged
                // graph the published IRC rule operates on.
                if (std::find(adj[move.dst].begin(), adj[move.dst].end(),
                              move.src) != adj[move.dst].end()) {
                    continue;
                }
                // Both endpoints precolored with DIFFERENT colors can never
                // merge: the swap below only handles the one-sided case, so
                // without this guard the source's pin would be silently
                // overridden (§33.15 fixed-register constraints satisfied).
                if (nodes_[move.dst].precolored && nodes_[move.src].precolored &&
                    nodes_[move.dst].color != nodes_[move.src].color) {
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
                        // Degree bookkeeping (review-wave fix): only the
                        // removal of a node that was still counted — src
                        // not yet pushed — removes a live neighbor from t.
                        // If src was already on the select stack, the push
                        // itself already decremented t, and wave-3's rescan
                        // form never counted it.
                        if (!removed[src] && currentDegree[t] > 0u) {
                            currentDegree[t] -= 1u;
                        }
                    }
                    if (std::find(adj[dst].begin(), adj[dst].end(), t) ==
                        adj[dst].end()) {
                        adj[dst].push_back(t);
                        adj[t].push_back(dst);
                        // Review-wave fix: increment the endpoint counters
                        // only for endpoints the rescan form would count —
                        // a pushed (removed) endpoint is never a live
                        // neighbor, so its degree is dead and must not be
                        // inflated (wave-3 deg() excluded removed nodes).
                        if (!removed[t]) {
                            currentDegree[dst] += 1u;
                        }
                        if (!removed[dst]) {
                            currentDegree[t] += 1u;
                        }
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
                rebuildMoveRelated();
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
                    // The pushed node leaves the live graph: every remaining
                    // neighbor loses one live neighbor (deg bookkeeping).
                    for (const std::uint32_t t : adj[id]) {
                        if (t != id && currentDegree[t] > 0u) {
                            currentDegree[t] -= 1u;
                        }
                    }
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
                    const auto counts = useDefCounts.find(
                        raw(nodes_[id].vreg));
                    const std::int64_t uses =
                        counts == useDefCounts.end() ? 0 : counts->second.first;
                    const std::int64_t defs =
                        counts == useDefCounts.end() ? 0 : counts->second.second;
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
                    for (const std::uint32_t t : adj[best]) {
                        if (t != best && currentDegree[t] > 0u) {
                            currentDegree[t] -= 1u;
                        }
                    }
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
            for (const ir::RegisterId reg : colors_[familyIdx(family)]) {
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
            const auto vit = vregIndex_.find(raw(v));
            // The spilled node was built from a registered vreg this round;
            // a miss is a defect (verifyPostRA rejects a missing color
            // downstream; nothing is silently defaulted here).
            const VRegInfo& info =
                vit != vregIndex_.end()
                    ? working_.vregs[vit->second]
                    : VRegInfo{};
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
        const auto it = vregIndex_.find(raw(original));
        if (it != vregIndex_.end()) {
            const VRegInfo& candidate = working_.vregs[it->second];
            fresh.regClass = candidate.regClass;
            fresh.widthBits = candidate.widthBits;
            fresh.span = candidate.span;
        }
        fresh.id = ir::VRegId(nextVReg_++);
        working_.vregs.push_back(fresh);
        vregIndex_[raw(fresh.id)] = working_.vregs.size() - 1u;
        return fresh.id;
    }

    void applyAssignments() {
        for (Node& node : nodes_) {
            if (node.isPhys || !valid(node.color)) {
                continue;
            }
            const auto it = vregIndex_.find(raw(node.vreg));
            if (it == vregIndex_.end()) {
                continue;
            }
            working_.vregs[it->second].assignedPhys = node.color;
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
