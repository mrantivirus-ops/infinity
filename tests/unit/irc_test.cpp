// Wave 1 register-allocation unit tests (v0.4 native backend).
// Contract basis: INFINITY Design Document v0.5 §44.3 (allocator contract
// tests: the allocator is replaceable, so its tests check the CONTRACT, not
// the internal algorithm — every virtual register receives a legal
// location, fixed-register operands are satisfied, call-clobbered values are
// preserved or spilled/reloaded, callee-saved modifications are recorded,
// spill slots meet size/alignment constraints, and post-RA LIR contains no
// unassigned virtual registers), §33.15 (register-allocation interface and
// required outputs; algorithm deliberately open), §33.2 (post-RA verifier
// state), §33.6 (virtual-register records: class, width, fixed-register
// constraints), §33.9 (calls carry the clobber mask), §33.11 (frame objects
// and spill slots), §33.14 (pre-RA invariants), and docs/decisions.md "v0.4
// milestone" (owner-selected algorithm: iterated register coalescing under
// conservative Briggs and George tests; the algorithm is owner-reserved and
// these tests never grade it, per the project-authority ownership boundary).
// Tests are evidence about the tested cases, not proof (testing-validation
// skill); each case below can fail on its own assertions.
//
// Component header under construction by a parallel agent
// (compiler/passes/register_allocation/irc.hpp); this file codes exactly the
// interface recorded in the v0.4 wave plan: class IrcAllocator final : public
// codegen::RegisterAllocator (compiler/codegen/backend.hpp, §33.15
// interface) plus factory makeIrcAllocator().
//
// Inputs are hand-built pre-RA LModules following the lir.cpp operand
// conventions exactly (MovImm [imm]->result; Mov [src]->result; Add
// [lhs,rhs]->result; Call [args..., regmask] with callee + ABI-signature
// table index; Ret [value]; sequential instruction ids from 1; entry-0 ABI
// signature per §33.3/§35.6), and each test first asserts lir::verifyPreRA on
// its own input so a drifted fixture fails loudly as a precondition.
#include "compiler/diagnostics/diagnostics.hpp"

#include "compiler/abi/abi.hpp"
#include "compiler/codegen/backend.hpp"
#include "compiler/ir/lir/lir.hpp"
#include "compiler/target/target_model.hpp"

// Defensive global visibility (the convention used by tests/unit/
// finalize_test.cpp and encode_test.cpp for parallel-agent component
// headers): the ir::lir namespace stays visible at global scope in case the
// component header references it unqualified inside namespace
// infinity::codegen.
using namespace infinity::ir;

#include "compiler/passes/register_allocation/irc.hpp"
#include "test_framework.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

using namespace infinity;

namespace {

// Shared fixture: a real source manager (Design §10.3), a type table
// (§28.4), spans off one real file, and the reference target
// x86_64-sysv-elf (§35.14; never host data, §34.2).
struct IrcFixture {
    source::SourceManager manager;
    ir::TypeTable types;
    source::FileId file{source::FileId::Invalid};
    source::SourceSpan span{};

    IrcFixture() {
        file = manager.addFile("t.inf", "i64 main() { return 0; }\n");
        span = source::SourceSpan{file, 0, 4};
    }
};

// §33.9 caller-clobber mask replicated from the documented layout (GPR root
// bits 0..15, XMM root bits 32..47; the complement of callee-saved and
// reserved) — the exact value the pre-RA verifier requires on every Call
// operand.
std::uint64_t clobberMaskOf(const target::TargetMachine& machine) {
    std::uint64_t mask = 0;
    const std::vector<ir::RegisterId> clobbered = machine.callerClobberedRegisterIds();
    const std::vector<ir::RegisterId> gprs = machine.bankRegisters(target::RegBank::GPR, 64);
    for (std::size_t i = 0; i < gprs.size() && i < 16; ++i) {
        if (std::find(clobbered.begin(), clobbered.end(), gprs[i]) != clobbered.end()) {
            mask |= std::uint64_t{1} << i;
        }
    }
    const std::vector<ir::RegisterId> fprs = machine.bankRegisters(target::RegBank::FPR, 128);
    for (std::size_t i = 0; i < fprs.size() && i < 32; ++i) {
        if (std::find(clobbered.begin(), clobbered.end(), fprs[i]) != clobbered.end()) {
            mask |= std::uint64_t{1} << (32 + i);
        }
    }
    return mask;
}

// Hand-built pre-RA machine function: one straight-line block, GPR64 vregs,
// and the §33.3 ABI signature table (entry 0 = the function's own i64()
// -> i64 signature).
class PreRAFn {
public:
    PreRAFn(ir::FunctionId id, const char* name, const source::SourceSpan& span,
            ir::TypeTable& types, const target::TargetMachine& machine)
        : span_(span), types_(types), machine_(machine) {
        fn_.function = id;
        fn_.name = name;
        fn_.span = span;
        fn_.abiSignatures.push_back(
            abi::classify(id, name, {}, types.prim(ir::PrimKind::I64), types, machine));
        block_.id = ir::BlockId{1};
    }

    // Fresh GPR64 vreg (§33.6 record; optional fixed-register constraint).
    ir::VRegId vreg(ir::RegisterId fixed = ir::RegisterId::Invalid) {
        lir::VRegInfo info;
        info.id = ir::VRegId(nextVReg_);
        nextVReg_ += 1u;
        info.regClass = lir::RegClass::GPR64;
        info.widthBits = 64u;
        info.span = span_;
        info.fixedPhysReg = fixed;
        fn_.vregs.push_back(info);
        return info.id;
    }

    // Appends a callee signature (§33.9 call-site record) and returns its
    // table index.
    std::uint32_t addCalleeSignature(ir::FunctionId callee, const char* name) {
        fn_.abiSignatures.push_back(abi::classify(
            callee, name, {}, types_.prim(ir::PrimKind::I64), types_, machine_));
        return static_cast<std::uint32_t>(fn_.abiSignatures.size() - 1u);
    }

    // Wave 3: a callee signature carrying `paramCount` i64 parameters
    // (the §33.9 call-operand-count check needs matching shapes).
    std::uint32_t addCalleeSignatureN(ir::FunctionId callee, const char* name,
                                       std::size_t paramCount) {
        std::vector<ir::TypeId> params(paramCount, types_.prim(ir::PrimKind::I64));
        fn_.abiSignatures.push_back(abi::classify(
            callee, name, params, types_.prim(ir::PrimKind::I64), types_, machine_));
        return static_cast<std::uint32_t>(fn_.abiSignatures.size() - 1u);
    }

    void movImm(ir::VRegId result, std::int64_t value) {
        lir::LInstr& li = emit(lir::LOp::MovImm);
        li.operands.push_back(lir::LOperand{value});
        li.result = result;
        li.resultClass = lir::RegClass::GPR64;
    }

    void mov(ir::VRegId source, ir::VRegId result) {
        lir::LInstr& li = emit(lir::LOp::Mov);
        li.operands.push_back(lir::LOperand{source});
        li.result = result;
        li.resultClass = lir::RegClass::GPR64;
    }

    void add(ir::VRegId lhs, ir::VRegId rhs, ir::VRegId result) {
        lir::LInstr& li = emit(lir::LOp::Add);
        li.operands.push_back(lir::LOperand{lhs});
        li.operands.push_back(lir::LOperand{rhs});
        li.result = result;
        li.resultClass = lir::RegClass::GPR64;
    }

    void call(ir::FunctionId callee, std::uint32_t signatureIndex, ir::VRegId result) {
        lir::LInstr& li = emit(lir::LOp::Call);
        li.callee = callee;
        li.abiSignature = signatureIndex;  // §33.9 index into the table
        li.operands.push_back(lir::LOperand{lir::RegMaskOperand{clobberMaskOf(machine_)}});
        li.result = result;
        li.resultClass = lir::RegClass::GPR64;
    }

    void ret(ir::VRegId value) {
        lir::LInstr& li = emit(lir::LOp::Ret);
        li.operands.push_back(lir::LOperand{value});
    }

    // Wave-3 fixture extensions: a raw Call the test populates (argument
    // vregs are inserted before the trailing regmask), the §33.6
    // tied-operand relation, and the early-clobber constraint flag.
    lir::LInstr& rawCall(ir::FunctionId callee, std::uint32_t signatureIndex,
                         ir::VRegId result) {
        lir::LInstr& li = emit(lir::LOp::Call);
        li.callee = callee;
        li.abiSignature = signatureIndex;
        li.operands.push_back(
            lir::LOperand{lir::RegMaskOperand{clobberMaskOf(machine_)}});
        li.result = result;
        li.resultClass = lir::RegClass::GPR64;
        return li;
    }
    void setTied(ir::VRegId a, ir::VRegId b) {
        for (lir::VRegInfo& info : fn_.vregs) {
            if (info.id == a) {
                info.tiedTo = b;
            }
            if (info.id == b) {
                info.tiedTo = a;
            }
        }
    }
    void setEarlyClobber(ir::VRegId v) {
        for (lir::VRegInfo& info : fn_.vregs) {
            if (info.id == v) {
                info.earlyClobber = true;
            }
        }
    }

    std::unique_ptr<lir::LModule> finish() {
        fn_.blocks.push_back(std::move(block_));
        auto module = std::make_unique<lir::LModule>();
        module->isPostRA = false;  // §33.2 pre-RA state input
        module->functions.push_back(std::move(fn_));
        return module;
    }

private:
    lir::LInstr& emit(lir::LOp op) {
        lir::LInstr instr;
        instr.id = ir::InstructionId(nextInstr_);  // §33.14 sequential ids
        nextInstr_ += 1u;
        instr.op = op;
        instr.span = span_;
        block_.instrs.push_back(std::move(instr));
        return block_.instrs.back();
    }

    source::SourceSpan span_;
    ir::TypeTable& types_;
    const target::TargetMachine& machine_;
    lir::LFunction fn_;
    lir::LBlock block_;
    std::uint32_t nextVReg_{1};
    std::uint32_t nextInstr_{1};
};

// ---- output-side predicates (contract level only) ------------------------

const lir::VRegInfo* vregById(const lir::LFunction& fn, ir::VRegId id) {
    for (const lir::VRegInfo& vreg : fn.vregs) {
        if (vreg.id == id) {
            return &vreg;
        }
    }
    return nullptr;
}

const lir::VRegInfo* vregWithFixedPhys(const lir::LFunction& fn, ir::RegisterId reg) {
    for (const lir::VRegInfo& vreg : fn.vregs) {
        if (vreg.fixedPhysReg == reg) {
            return &vreg;
        }
    }
    return nullptr;
}

const lir::FrameObject* frameByIndex(const lir::LFunction& fn, ir::FrameIndex index) {
    for (const lir::FrameObject& object : fn.frame) {
        if (object.index == index) {
            return &object;
        }
    }
    return nullptr;
}

bool isCallerClobbered(const target::TargetMachine& machine, ir::RegisterId reg) {
    const std::vector<ir::RegisterId> clobbered = machine.callerClobberedRegisterIds();
    return std::find(clobbered.begin(), clobbered.end(), reg) != clobbered.end();
}

bool isPowerOfTwo(std::uint32_t value) {
    return value != 0u && (value & (value - 1u)) == 0u;
}

// §33.15/§44.3 "every virtual register receives a legal location": the
// assignment resolves in the target model, is not reserved, and sits in the
// vreg's register family (GPR64 values get 64-bit GPR roots; FPR values get
// FPR-bank registers).
bool allAssignedLegal(const lir::LFunction& fn, const target::TargetMachine& machine) {
    for (const lir::VRegInfo& vreg : fn.vregs) {
        if (!ir::valid(vreg.assignedPhys)) {
            return false;
        }
        const target::PhysReg* info = machine.tryRegInfo(vreg.assignedPhys);
        if (info == nullptr || info->isReserved) {
            return false;
        }
        switch (vreg.regClass) {
            case lir::RegClass::GPR64:
                if (info->bank != target::RegBank::GPR || info->widthBits != 64u) {
                    return false;
                }
                break;
            case lir::RegClass::GPR32:
                if (info->bank != target::RegBank::GPR) {
                    return false;  // root or 32-bit view both hold a 32-bit value
                }
                break;
            case lir::RegClass::FPR32:
            case lir::RegClass::FPR64:
                if (info->bank != target::RegBank::FPR) {
                    return false;
                }
                break;
        }
    }
    return true;
}

bool hasSpillSlot(const lir::LFunction& fn) {
    for (const lir::FrameObject& object : fn.frame) {
        if (object.category == lir::FrameCategory::SpillSlot) {
            return true;
        }
    }
    return false;
}

// Collects the vregs live across a call: defined strictly before the call
// and used strictly after it (§33.15 "no value survives a call in a
// caller-clobbered register unless preserved or reloaded"). Positions are
// the linearized block/instruction order; these inputs are straight-line
// single-block functions and the allocation rewrite preserves that block
// structure, so the linear order is exact for them.
void liveAcrossCalls(const lir::LFunction& fn, std::vector<ir::VRegId>& live) {
    struct Event {
        std::size_t pos;
        bool isDef;
        ir::VRegId id;
    };
    std::vector<Event> events;
    std::vector<std::size_t> callPositions;
    std::size_t pos = 0;
    for (const lir::LBlock& block : fn.blocks) {
        for (const lir::LInstr& instr : block.instrs) {
            pos += 1u;
            if (instr.op == lir::LOp::Call) {
                callPositions.push_back(pos);
            }
            if (ir::valid(instr.result)) {
                events.push_back(Event{pos, true, instr.result});
            }
            for (const lir::LOperand& operand : instr.operands) {
                if (const auto* vregId = std::get_if<ir::VRegId>(&operand)) {
                    events.push_back(Event{pos, false, *vregId});
                } else if (const auto* mem = std::get_if<lir::MemOperand>(&operand)) {
                    events.push_back(Event{pos, false, mem->base});
                    if (ir::valid(mem->index)) {
                        events.push_back(Event{pos, false, mem->index});
                    }
                }
            }
        }
    }
    // First definition position of each vreg (emplace keeps the first).
    std::unordered_map<std::uint32_t, std::size_t> firstDef;
    for (const Event& event : events) {
        if (event.isDef) {
            firstDef.emplace(static_cast<std::uint32_t>(event.id), event.pos);
        }
    }
    std::unordered_set<std::uint32_t> emitted;
    for (const Event& event : events) {
        if (event.isDef) {
            continue;
        }
        const auto it = firstDef.find(static_cast<std::uint32_t>(event.id));
        if (it == firstDef.end()) {
            continue;
        }
        for (const std::size_t callPos : callPositions) {
            if (it->second < callPos && event.pos > callPos &&
                emitted.insert(static_cast<std::uint32_t>(event.id)).second) {
                live.push_back(event.id);
            }
        }
    }
}

}  // namespace

// (1) Basic coloring: a three-value function (plus the §33.9 result pin the
// lir.cpp convention emits) gets every vreg a legal in-family, unreserved
// physical register; the ABI return pin keeps its fixed register exactly;
// the post-RA verifier passes.
INF_TEST(irc_basic_coloring_assigns_legal_registers) {
    IrcFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();

    PreRAFn b(ir::FunctionId{1}, "main", fx.span, fx.types, machine);
    const ir::VRegId v1 = b.vreg();
    b.movImm(v1, 42);
    const ir::VRegId v2 = b.vreg();
    b.mov(v1, v2);  // register-to-register copy
    const ir::VRegId v3 = b.vreg();
    b.add(v1, v2, v3);
    // Return-value pin (the lir.cpp emitReturn convention): the result moves
    // into a vreg fixed to the designated integer result register.
    const ir::VRegId pin = b.vreg(machine.intResultRegisterId());
    b.mov(v3, pin);
    b.ret(pin);
    std::unique_ptr<lir::LModule> pre = b.finish();

    // Precondition: the hand-built input satisfies the pre-RA contract
    // (§33.14) — the allocator's input contract is a verified pre-RA module.
    INF_CHECK_MSG(lir::verifyPreRA(*pre, machine, fx.types).ok,
                  "hand-built pre-RA input must verify");

    diag::DiagnosticEngine engine;  // collecting/silenced engine
    std::unique_ptr<codegen::RegisterAllocator> allocator = codegen::makeIrcAllocator();
    INF_CHECK(allocator != nullptr);
    if (allocator == nullptr) {
        return;  // a failed factory must fail the test, not crash it
    }
    std::unique_ptr<lir::LModule> out = allocator->allocate(*pre, machine, engine);
    INF_CHECK(out != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (out == nullptr) {
        return;
    }

    INF_CHECK(out->isPostRA);  // §33.2 post-RA state
    INF_CHECK_EQ(out->functions.size(), std::size_t{1});
    const lir::LFunction& ofn = out->functions.front();
    INF_CHECK(!ofn.vregs.empty());

    // §33.15/§44.3: every virtual register receives a legal location and
    // post-RA LIR contains no unassigned virtual register.
    INF_CHECK_MSG(lir::verifyPostRA(*out, machine).ok, "post-RA verifier must pass");
    INF_CHECK_MSG(allAssignedLegal(ofn, machine),
                  "every vreg is assigned a legal in-family unreserved register");

    // Fixed-register operand satisfied: the ABI result pin is assigned
    // exactly its fixed physical register (§44.3).
    const lir::VRegInfo* resultPin = vregWithFixedPhys(ofn, machine.intResultRegisterId());
    INF_CHECK(resultPin != nullptr);
    if (resultPin != nullptr) {
        INF_CHECK(resultPin->assignedPhys == machine.intResultRegisterId());
    }
}

// (2) Fixed-register constraint (§33.6/§44.3): a vreg pinned to a valid
// GPR64 root is assigned exactly that register — both an explicit non-ABI
// pin and the ABI return pin.
INF_TEST(irc_fixed_register_assignment_exact) {
    IrcFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();
    const ir::RegisterId fixedRoot = machine.registerByName("r10");  // GPR64 root

    PreRAFn b(ir::FunctionId{1}, "main", fx.span, fx.types, machine);
    const ir::VRegId v1 = b.vreg();
    b.movImm(v1, 9);
    const ir::VRegId v2 = b.vreg(fixedRoot);  // explicit fixed-register pin
    b.mov(v1, v2);
    const ir::VRegId v3 = b.vreg();
    b.add(v1, v2, v3);
    const ir::VRegId pin = b.vreg(machine.intResultRegisterId());
    b.mov(v3, pin);
    b.ret(pin);
    std::unique_ptr<lir::LModule> pre = b.finish();
    INF_CHECK_MSG(lir::verifyPreRA(*pre, machine, fx.types).ok,
                  "hand-built pre-RA input must verify");

    diag::DiagnosticEngine engine;
    std::unique_ptr<codegen::RegisterAllocator> allocator = codegen::makeIrcAllocator();
    INF_CHECK(allocator != nullptr);
    if (allocator == nullptr) {
        return;  // a failed factory must fail the test, not crash it
    }
    std::unique_ptr<lir::LModule> out = allocator->allocate(*pre, machine, engine);
    INF_CHECK(out != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (out == nullptr) {
        return;
    }
    INF_CHECK(out->isPostRA);
    INF_CHECK_EQ(out->functions.size(), std::size_t{1});
    const lir::LFunction& ofn = out->functions.front();
    INF_CHECK_MSG(lir::verifyPostRA(*out, machine).ok, "post-RA verifier must pass");
    INF_CHECK_MSG(allAssignedLegal(ofn, machine), "every vreg receives a legal location");

    const lir::VRegInfo* pinned = vregWithFixedPhys(ofn, fixedRoot);
    INF_CHECK(pinned != nullptr);
    if (pinned != nullptr) {
        INF_CHECK(pinned->assignedPhys == fixedRoot);
    }
    const lir::VRegInfo* resultPin = vregWithFixedPhys(ofn, machine.intResultRegisterId());
    INF_CHECK(resultPin != nullptr);
    if (resultPin != nullptr) {
        INF_CHECK(resultPin->assignedPhys == machine.intResultRegisterId());
    }
}

// (3) Call-clobber contract (§33.15: no value survives a call in a
// caller-clobbered register unless preserved or spilled/reloaded): two
// values defined before a Call and consumed after it stay out of the
// target's caller-clobbered registers, or live in spill slots.
INF_TEST(irc_call_clobber_preserves_live_values) {
    IrcFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();

    PreRAFn b(ir::FunctionId{1}, "main", fx.span, fx.types, machine);
    const ir::VRegId v1 = b.vreg();
    b.movImm(v1, 1);
    const ir::VRegId v2 = b.vreg();
    b.movImm(v2, 2);
    // Minimal valid Call form: callee + ABI-signature table index + the
    // §33.9 clobber-mask operand + result (§33.3 signature table entry 1).
    const std::uint32_t helperSig = b.addCalleeSignature(ir::FunctionId{2}, "helper");
    const ir::VRegId callResult = b.vreg();
    b.call(ir::FunctionId{2}, helperSig, callResult);
    // v1 and v2 are live ACROSS the call (used after it).
    const ir::VRegId v4 = b.vreg();
    b.add(v1, v2, v4);
    const ir::VRegId v5 = b.vreg();
    b.add(callResult, v4, v5);
    const ir::VRegId pin = b.vreg(machine.intResultRegisterId());
    b.mov(v5, pin);
    b.ret(pin);
    std::unique_ptr<lir::LModule> pre = b.finish();
    INF_CHECK_MSG(lir::verifyPreRA(*pre, machine, fx.types).ok,
                  "hand-built pre-RA input must verify");

    diag::DiagnosticEngine engine;
    std::unique_ptr<codegen::RegisterAllocator> allocator = codegen::makeIrcAllocator();
    INF_CHECK(allocator != nullptr);
    if (allocator == nullptr) {
        return;  // a failed factory must fail the test, not crash it
    }
    std::unique_ptr<lir::LModule> out = allocator->allocate(*pre, machine, engine);
    INF_CHECK(out != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (out == nullptr) {
        return;
    }
    INF_CHECK(out->isPostRA);
    INF_CHECK_EQ(out->functions.size(), std::size_t{1});
    const lir::LFunction& ofn = out->functions.front();
    INF_CHECK_MSG(lir::verifyPostRA(*out, machine).ok, "post-RA verifier must pass");
    INF_CHECK_MSG(allAssignedLegal(ofn, machine), "every vreg receives a legal location");

    // Non-vacuous witness: either values stayed register-resident across the
    // call (then none may sit in a caller-clobbered register) or the
    // spill/reload path was taken (SpillSlot frame objects exist).
    std::vector<ir::VRegId> live;
    liveAcrossCalls(ofn, live);
    INF_CHECK(!live.empty() || hasSpillSlot(ofn));
    for (const ir::VRegId id : live) {
        const lir::VRegInfo* info = vregById(ofn, id);
        INF_CHECK(info != nullptr);
        if (info == nullptr) {
            continue;
        }
        INF_CHECK_MSG(!isCallerClobbered(machine, info->assignedPhys),
                      "value live across the call must not sit in a caller-clobbered register");
    }
}

// (4) Spill path (§33.15 spill/reload rewrite; §33.11 spill slots): more
// simultaneously-live values than allocatable GPR64 roots forces spilling —
// 20 live values against 14 allocatable roots (16 GPR roots minus reserved
// rsp/rbp). The allocator must terminate, give every vreg a legal location,
// and record correctly sized/aligned SpillSlot frame objects.
INF_TEST(irc_spill_path_with_frame_objects) {
    IrcFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();

    PreRAFn b(ir::FunctionId{1}, "main", fx.span, fx.types, machine);
    constexpr int kValueCount = 20;
    std::vector<ir::VRegId> values;
    for (int i = 0; i < kValueCount; ++i) {
        const ir::VRegId v = b.vreg();
        values.push_back(v);
        b.movImm(v, static_cast<std::int64_t>(i + 1));
    }
    // Consume all twenty at the end of a chain so they truly interfere.
    ir::VRegId acc = values.front();
    for (std::size_t i = 1; i < values.size(); ++i) {
        const ir::VRegId next = b.vreg();
        b.add(acc, values[i], next);
        acc = next;
    }
    const ir::VRegId pin = b.vreg(machine.intResultRegisterId());
    b.mov(acc, pin);
    b.ret(pin);
    std::unique_ptr<lir::LModule> pre = b.finish();
    INF_CHECK_MSG(lir::verifyPreRA(*pre, machine, fx.types).ok,
                  "hand-built pre-RA input must verify");

    diag::DiagnosticEngine engine;
    std::unique_ptr<codegen::RegisterAllocator> allocator = codegen::makeIrcAllocator();
    INF_CHECK(allocator != nullptr);
    if (allocator == nullptr) {
        return;  // a failed factory must fail the test, not crash it
    }
    std::unique_ptr<lir::LModule> out = allocator->allocate(*pre, machine, engine);
    // Reaching here at all pins that the allocator TERMINATES on
    // over-pressure input.
    INF_CHECK(out != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (out == nullptr) {
        return;
    }
    INF_CHECK(out->isPostRA);
    INF_CHECK_EQ(out->functions.size(), std::size_t{1});
    const lir::LFunction& ofn = out->functions.front();
    INF_CHECK_MSG(lir::verifyPostRA(*out, machine).ok, "post-RA verifier must pass");
    INF_CHECK_MSG(allAssignedLegal(ofn, machine), "every vreg receives a legal location");

    // Pigeonhole: 20 simultaneously-live values exceed the 14 allocatable
    // GPR64 roots, so at least one value must have been rewritten through a
    // spill slot (§33.15 output contract).
    std::size_t spillCount = 0;
    for (const lir::FrameObject& object : ofn.frame) {
        if (object.category != lir::FrameCategory::SpillSlot) {
            continue;
        }
        spillCount += 1u;
        // §33.11/§44.3: spill slots have valid size/alignment — 64-bit
        // values need at least 8 bytes and a power-of-two alignment within
        // the machine stack alignment.
        INF_CHECK(object.size >= 8u);
        INF_CHECK(isPowerOfTwo(object.alignment));
        INF_CHECK(object.alignment <= machine.stackAlignment);
    }
    INF_CHECK(spillCount >= std::size_t{1});
}

// (5) Move coalescing: a Mov whose source dies at the move (the canonical
// non-interfering move). Per docs/decisions.md "v0.4 milestone" the owner's
// allocator performs move coalescing under conservative Briggs and George
// tests; this canonical low-degree move is accepted by those tests, so both
// ends receive the same physical register.
INF_TEST(irc_move_coalescing_noninterfering) {
    IrcFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();

    PreRAFn b(ir::FunctionId{1}, "main", fx.span, fx.types, machine);
    const ir::VRegId v1 = b.vreg();
    b.movImm(v1, 7);
    const ir::VRegId v2 = b.vreg();
    b.mov(v1, v2);  // v1's only use — the non-interfering move
    const ir::VRegId pin = b.vreg(machine.intResultRegisterId());
    b.mov(v2, pin);
    b.ret(pin);
    std::unique_ptr<lir::LModule> pre = b.finish();
    INF_CHECK_MSG(lir::verifyPreRA(*pre, machine, fx.types).ok,
                  "hand-built pre-RA input must verify");

    diag::DiagnosticEngine engine;
    std::unique_ptr<codegen::RegisterAllocator> allocator = codegen::makeIrcAllocator();
    INF_CHECK(allocator != nullptr);
    if (allocator == nullptr) {
        return;  // a failed factory must fail the test, not crash it
    }
    std::unique_ptr<lir::LModule> out = allocator->allocate(*pre, machine, engine);
    INF_CHECK(out != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (out == nullptr) {
        return;
    }
    INF_CHECK(out->isPostRA);
    INF_CHECK_EQ(out->functions.size(), std::size_t{1});
    const lir::LFunction& ofn = out->functions.front();
    INF_CHECK_MSG(lir::verifyPostRA(*out, machine).ok, "post-RA verifier must pass");
    INF_CHECK_MSG(allAssignedLegal(ofn, machine), "every vreg receives a legal location");

    // Identify the two ends of the move in the output stream: the MovImm
    // materializing 7 defines its source; the Mov copying that vreg defines
    // its destination.
    ir::VRegId source = ir::VRegId::Invalid;
    ir::VRegId destination = ir::VRegId::Invalid;
    for (const lir::LBlock& block : ofn.blocks) {
        for (const lir::LInstr& instr : block.instrs) {
            if (instr.op == lir::LOp::MovImm && !instr.operands.empty()) {
                const auto* imm = std::get_if<std::int64_t>(&instr.operands.front());
                if (imm != nullptr && *imm == 7) {
                    source = instr.result;
                }
            }
            if (instr.op == lir::LOp::Mov && !instr.operands.empty() &&
                ir::valid(instr.result)) {
                const auto* operand = std::get_if<ir::VRegId>(&instr.operands.front());
                if (operand != nullptr && *operand == source && ir::valid(source)) {
                    destination = instr.result;
                }
            }
        }
    }
    const lir::VRegInfo* srcInfo = vregById(ofn, source);
    const lir::VRegInfo* dstInfo = vregById(ofn, destination);
    INF_CHECK(srcInfo != nullptr);
    INF_CHECK(dstInfo != nullptr);
    // Depends on the documented conservative-coalescing acceptance for
    // this non-interfering move (docs/decisions.md v0.4: Briggs and George
    // tests); the integration lead flips this to the documented decline
    // alternative if irc.hpp documents a decline path/report instead.
    if (srcInfo != nullptr && dstInfo != nullptr) {
        INF_CHECK_MSG(srcInfo->assignedPhys == dstInfo->assignedPhys,
                      "coalesced move ends share one physical register");
    }
}

// (6) Callee-saved recording (§33.15: callee-saved registers modified by the
// function are recorded for save/restore; §33.3 CalleeSaveRecord): a vreg
// fixed to rbx is assigned exactly rbx and appears in calleeSaves.
INF_TEST(irc_callee_saved_recorded) {
    IrcFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();
    const ir::RegisterId rbx = machine.registerByName("rbx");  // callee-saved GPR64

    PreRAFn b(ir::FunctionId{1}, "main", fx.span, fx.types, machine);
    const ir::VRegId v1 = b.vreg();
    b.movImm(v1, 5);
    const ir::VRegId v2 = b.vreg(rbx);  // fixed to the callee-saved register
    b.mov(v1, v2);
    const ir::VRegId v3 = b.vreg();
    b.add(v1, v2, v3);
    const ir::VRegId pin = b.vreg(machine.intResultRegisterId());
    b.mov(v3, pin);
    b.ret(pin);
    std::unique_ptr<lir::LModule> pre = b.finish();
    INF_CHECK_MSG(lir::verifyPreRA(*pre, machine, fx.types).ok,
                  "hand-built pre-RA input must verify");

    diag::DiagnosticEngine engine;
    std::unique_ptr<codegen::RegisterAllocator> allocator = codegen::makeIrcAllocator();
    INF_CHECK(allocator != nullptr);
    if (allocator == nullptr) {
        return;  // a failed factory must fail the test, not crash it
    }
    std::unique_ptr<lir::LModule> out = allocator->allocate(*pre, machine, engine);
    INF_CHECK(out != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (out == nullptr) {
        return;
    }
    INF_CHECK(out->isPostRA);
    INF_CHECK_EQ(out->functions.size(), std::size_t{1});
    const lir::LFunction& ofn = out->functions.front();
    INF_CHECK_MSG(lir::verifyPostRA(*out, machine).ok, "post-RA verifier must pass");
    INF_CHECK_MSG(allAssignedLegal(ofn, machine), "every vreg receives a legal location");

    // The fixed callee-saved register is honored exactly.
    const lir::VRegInfo* pinned = vregWithFixedPhys(ofn, rbx);
    INF_CHECK(pinned != nullptr);
    if (pinned != nullptr) {
        INF_CHECK(pinned->assignedPhys == rbx);
    }

    // §33.3/§33.15 output record: the used callee-saved register is recorded
    // in calleeSaves for the prologue/epilogue save/restore.
    const lir::CalleeSaveRecord* record = nullptr;
    for (const lir::CalleeSaveRecord& save : ofn.calleeSaves) {
        if (save.reg == rbx) {
            record = &save;
        }
    }
    INF_CHECK(record != nullptr);
    if (record != nullptr && ir::valid(record->slot)) {
        // When the record is paired with its slot, the slot is a registered
        // CalleeSaveSlot frame object of the right size/alignment (the form
        // machine finalization consumes). A record whose slot is still
        // invalid would defer pairing to frame lowering — recorded as an
        // integration question, not failed here.
        const lir::FrameObject* slot = frameByIndex(ofn, record->slot);
        INF_CHECK(slot != nullptr);
        if (slot != nullptr) {
            INF_CHECK(slot->category == lir::FrameCategory::CalleeSaveSlot);
            INF_CHECK(slot->size >= 8u);
            INF_CHECK(isPowerOfTwo(slot->alignment));
        }
    }
}

// ---- wave 3 regression coverage (docs/decisions.md v0.4 wave records) ------
// Fixture extension: FPR vregs and argument-carrying call sites.

// (w3-irc-1) The recorded IRC specific (wave-2 fix, now regression-pinned):
// a call's own RESULT takes no caller-clobber edges — it is recovered from
// the ABI result register into its home, so a caller-clobbered color is
// legal. With the pre-fix over-constraint, the result forced a callee-saved
// color (a CalleeSaveRecord + prologue traffic for any call result).
INF_TEST(irc_call_result_takes_no_clobber_edges) {
    IrcFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();
    PreRAFn fn(FunctionId{1}, "main", fx.span, fx.types, machine);
    const ir::VRegId result = fn.vreg();
    const std::uint32_t calleeSig = fn.addCalleeSignature(FunctionId{2}, "get");
    fn.call(FunctionId{2}, calleeSig, result);
    fn.ret(result);
    auto module = fn.finish();
    INF_CHECK(lir::verifyPreRA(*module, machine, fx.types).ok);
    diag::DiagnosticEngine engine;
    auto out = codegen::makeIrcAllocator()->allocate(*module, machine, engine);
    INF_CHECK(out != nullptr);
    INF_CHECK(!engine.hasErrors());
    INF_CHECK(allAssignedLegal(out->functions.front(), machine));
    // The crisp regression pin: the only post-call value is the result, so
    // no callee-saved register is in use and no save record is emitted.
    INF_CHECK(out->functions.front().calleeSaves.empty());
}

// (w3-irc-2) Six GP call arguments (consumed at the transfer — no
// caller-clobber interference per the recorded rule) plus one live-through
// value: the call stays colorable with no spill (the wave-2 fix, now
// regression-pinned at the unit level).
INF_TEST(irc_six_gp_call_arguments_colorable) {
    IrcFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();
    PreRAFn fn(FunctionId{1}, "main", fx.span, fx.types, machine);
    const ir::VRegId live = fn.vreg();
    fn.movImm(live, 11);
    const ir::VRegId a = fn.vreg();
    const ir::VRegId b = fn.vreg();
    const ir::VRegId c = fn.vreg();
    const ir::VRegId d = fn.vreg();
    const ir::VRegId e = fn.vreg();
    const ir::VRegId f = fn.vreg();
    fn.movImm(a, 1);
    fn.movImm(b, 2);
    fn.movImm(c, 3);
    fn.movImm(d, 4);
    fn.movImm(e, 5);
    fn.movImm(f, 6);
    const std::uint32_t calleeSig =
        fn.addCalleeSignatureN(FunctionId{2}, "sum6", 6);
    // A call carrying six argument vregs before the regmask, defining its
    // recorded result (the verifier checks the result agreement).
    const ir::VRegId sum = fn.vreg();
    lir::LInstr& callInstr = fn.rawCall(FunctionId{2}, calleeSig, sum);
    callInstr.operands.insert(callInstr.operands.begin(),
                              {lir::LOperand{a}, lir::LOperand{b},
                               lir::LOperand{c}, lir::LOperand{d},
                               lir::LOperand{e}, lir::LOperand{f}});
    const ir::VRegId total = fn.vreg();
    fn.add(live, sum, total);
    fn.ret(total);
    auto module = fn.finish();
    INF_CHECK(lir::verifyPreRA(*module, machine, fx.types).ok);
    diag::DiagnosticEngine engine;
    auto out = codegen::makeIrcAllocator()->allocate(*module, machine, engine);
    INF_CHECK(out != nullptr);
    INF_CHECK(!engine.hasErrors());
    INF_CHECK(allAssignedLegal(out->functions.front(), machine));
    INF_CHECK(!hasSpillSlot(out->functions.front()));
}

// (w3-irc-3) Tied operands with CONFLICTING fixed registers fail the run
// (IC23-PX §16.4: the diagnostic must actually stop the allocation — the
// object must not be written).
INF_TEST(irc_tied_conflicting_fixed_registers_fail_closed) {
    IrcFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();
    PreRAFn fn(FunctionId{1}, "main", fx.span, fx.types, machine);
    const ir::RegisterId r10 = machine.registerByName("r10");
    const ir::RegisterId r11 = machine.registerByName("r11");
    const ir::VRegId a = fn.vreg(r10);
    const ir::VRegId b = fn.vreg(r11);
    fn.setTied(a, b);
    fn.movImm(a, 1);
    fn.mov(b, a);
    fn.ret(a);
    auto module = fn.finish();
    diag::DiagnosticEngine engine;
    auto out = codegen::makeIrcAllocator()->allocate(*module, machine, engine);
    INF_CHECK(out == nullptr);
    INF_CHECK(engine.hasErrors());
}

// (w3-irc-4) The §33.15 constraint inputs the v0.4 allocator does not
// consume are rejected at the trust boundary (recorded wave-3 decision).
INF_TEST(irc_early_clobber_constraint_rejected) {
    IrcFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();
    PreRAFn fn(FunctionId{1}, "main", fx.span, fx.types, machine);
    const ir::VRegId a = fn.vreg();
    fn.setEarlyClobber(a);
    fn.movImm(a, 1);
    fn.ret(a);
    auto module = fn.finish();
    diag::DiagnosticEngine engine;
    auto out = codegen::makeIrcAllocator()->allocate(*module, machine, engine);
    INF_CHECK(out == nullptr);
    INF_CHECK(engine.hasErrors());
}

// (w3-irc-5) Callee-save dedup (the wave-2 fix, now regression-pinned):
// two vregs pinned to the SAME callee-saved register over disjoint live
// ranges produce exactly ONE save record.
INF_TEST(irc_callee_save_record_dedup) {
    IrcFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();
    PreRAFn fn(FunctionId{1}, "main", fx.span, fx.types, machine);
    const ir::RegisterId rbx = machine.registerByName("rbx");
    // Two vregs pinned to the same callee-saved register over DISJOINT
    // live ranges: both color rbx, and the save record deduplicates.
    const ir::VRegId a = fn.vreg(rbx);
    const ir::VRegId r1 = fn.vreg();
    fn.movImm(a, 1);
    fn.add(a, a, r1);  // a dies here
    const ir::VRegId b = fn.vreg(rbx);
    const ir::VRegId r2 = fn.vreg();
    fn.movImm(b, 2);
    fn.add(b, b, r2);  // b dies here
    fn.ret(r2);
    auto module = fn.finish();
    INF_CHECK(lir::verifyPreRA(*module, machine, fx.types).ok);
    diag::DiagnosticEngine engine;
    auto out = codegen::makeIrcAllocator()->allocate(*module, machine, engine);
    INF_CHECK(out != nullptr);
    INF_CHECK(!engine.hasErrors());
    INF_CHECK_EQ(out->functions.front().calleeSaves.size(), std::size_t{1});
    if (!out->functions.front().calleeSaves.empty()) {
        INF_CHECK(out->functions.front().calleeSaves[0].reg == rbx);
        INF_CHECK(!ir::valid(out->functions.front().calleeSaves[0].slot));
    }
}
