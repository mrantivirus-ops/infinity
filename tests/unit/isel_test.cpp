// Wave 1 instruction-selection unit tests (v0.4 native backend).
// Contract basis: INFINITY Design Document v0.5 §44.4 (instruction-selection
// contract tests grade the CONTRACT, not the selection algorithm: every
// legal MIR operation has a valid lowering for the target profile; selected
// instruction descriptors accept all operands; branches and control flow
// match MIR; provenance retained), §33.16 (selection interface: receives
// verified target-independent MIR plus the TargetMachine and emits verified
// pre-RA LIR), §27.6 (MIR -> LIR transition), §33.2 (pre-RA verifier state),
// §28.6 (deterministic textual dump), §27.3.6 (provenance survives
// lowering), and docs/decisions.md "v0.4 milestone" (owner-selected
// algorithm: bidirectional table-driven selection whose pattern table
// carries immediate-width forms; the algorithm itself is owner-reserved and
// these tests never grade it, per the project-authority ownership boundary).
// Tests are evidence about the tested cases, not proof (testing-validation
// skill); each case below can fail on its own assertions.
//
// Component header under construction by a parallel agent
// (compiler/passes/instruction_selection/isel.hpp); this file codes exactly
// the interface recorded in the v0.4 wave plan: class BidirectionalSelector
// final : public codegen::InstructionSelector (compiler/codegen/backend.hpp,
// §33.16 interface) plus factory makeBidirectionalSelector().
#include "compiler/diagnostics/diagnostics.hpp"

#include "compiler/codegen/backend.hpp"
#include "compiler/ir/mir/mir.hpp"
#include "compiler/semantic/semantic.hpp"
#include "compiler/target/target_model.hpp"

// Defensive global visibility (the convention used by tests/unit/
// finalize_test.cpp and encode_test.cpp for parallel-agent component
// headers): the ir::mir / ir::lir namespaces stay visible at global scope
// in case the component header references them unqualified inside
// namespace infinity::codegen.
using namespace infinity::ir;

#include "compiler/passes/instruction_selection/isel.hpp"
#include "test_framework.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

using namespace infinity;

namespace {

// Shared fixture: a real source manager (Design §10.3), a type table (§28.4),
// a minimal semantic analysis result (function records only — the selector's
// signature source of truth per §35.6), and spans off one real file.
struct IselFixture {
    source::SourceManager manager;
    ir::TypeTable types;
    semantic::AnalysisResult analysis;
    source::FileId file{source::FileId::Invalid};
    source::SourceSpan span{};

    IselFixture() {
        file = manager.addFile("t.inf", "i64 main(i64 a, i64 b) { return a; }\n");
        span = source::SourceSpan{file, 0, 4};
    }

    ir::TypeId i64() { return types.prim(ir::PrimKind::I64); }
    ir::TypeId boolean() { return types.prim(ir::PrimKind::Bool); }
};

// ---- hand-built MIR (mir.hpp data model, §32) ----------------------------

semantic::FuncInfo funcInfo(ir::FunctionId id, const char* name,
                            std::vector<ir::TypeId> params, ir::TypeId ret, bool isExtern,
                            const source::SourceSpan& span) {
    semantic::FuncInfo info;
    info.id = id;
    info.name = name;
    info.paramTypes = std::move(params);
    info.returnType = ret;
    info.isExtern = isExtern;
    info.span = span;
    return info;
}

mir::MInstr mInstr(mir::MOpcode opcode, ir::ValueId result, std::vector<ir::ValueId> operands,
                   ir::TypeId type, const source::SourceSpan& span) {
    mir::MInstr instr;
    instr.opcode = opcode;
    instr.result = result;
    instr.operands = std::move(operands);
    instr.type = type;
    instr.span = span;
    return instr;
}

// Memory op (§32.8): access type plus recorded byte size/alignment.
mir::MInstr mMem(mir::MOpcode opcode, ir::ValueId result, std::vector<ir::ValueId> operands,
                 ir::TypeId type, std::uint32_t accessSize, std::uint32_t accessAlign,
                 const source::SourceSpan& span) {
    mir::MInstr instr = mInstr(opcode, result, std::move(operands), type, span);
    instr.accessSize = accessSize;
    instr.accessAlign = accessAlign;
    return instr;
}

mir::MInstr mConst(ir::ValueId result, std::int64_t value, ir::TypeId type,
                   const source::SourceSpan& span) {
    mir::MInstr instr = mInstr(mir::MOpcode::Const, result, {}, type, span);
    instr.intImm = value;
    return instr;
}

mir::MInstr mCall(ir::ValueId result, ir::FunctionId callee, std::vector<ir::ValueId> args,
                 ir::TypeId type, const source::SourceSpan& span) {
    mir::MInstr instr = mInstr(mir::MOpcode::Call, result, std::move(args), type, span);
    instr.callee = callee;  // direct call (§32.10): callee names the function
    return instr;
}

mir::MTerm mReturn(ir::ValueId value, const source::SourceSpan& span) {
    mir::MTerm term;
    term.kind = mir::TermKind::Return;
    term.returnValues = {value};
    term.span = span;
    return term;
}

mir::MTerm mCondBr(ir::ValueId cond, ir::BlockId thenBlock, ir::BlockId elseBlock,
                   const source::SourceSpan& span) {
    mir::MTerm term;
    term.kind = mir::TermKind::CondBr;
    term.cond = cond;
    term.targets = {{thenBlock, {}}, {elseBlock, {}}};
    term.span = span;
    return term;
}

// The comprehensive module of §44.4-style coverage: two defined functions.
// `main(a: i64, b: i64) -> i64` uses an integer add of two values, a local
// alloca/store/load pair, an if/else condbr, a call to the second defined
// function, and returns; `callee(x: i64) -> i64` doubles its parameter.
std::unique_ptr<mir::MModule> buildComprehensive(IselFixture& fx) {
    const ir::TypeId i64 = fx.i64();
    const ir::TypeId boolT = fx.boolean();
    const ir::TypeId i64Ptr = fx.types.pointerTo(i64, false);

    fx.analysis.functions.push_back(
        funcInfo(ir::FunctionId{1}, "main", {i64, i64}, i64, false, fx.span));
    fx.analysis.functions.push_back(
        funcInfo(ir::FunctionId{2}, "callee", {i64}, i64, false, fx.span));

    auto module = std::make_unique<mir::MModule>();

    mir::MFunction mainFn;
    mainFn.function = ir::FunctionId{1};
    mainFn.name = "main";
    mainFn.paramTypes = {i64, i64};
    mainFn.returnType = i64;
    mainFn.span = fx.span;

    mir::MBlock entry;
    entry.id = ir::BlockId{1};
    entry.params = {{ir::ValueId{1}, i64}, {ir::ValueId{2}, i64}};
    // §32.3 entry-parameter origin markers, leading and in order.
    entry.instrs.push_back(mInstr(mir::MOpcode::Param, ir::ValueId{1}, {}, i64, fx.span));
    entry.instrs.push_back(mInstr(mir::MOpcode::Param, ir::ValueId{2}, {}, i64, fx.span));
    entry.instrs.push_back(mInstr(mir::MOpcode::AddWrap, ir::ValueId{3},
                                  {ir::ValueId{1}, ir::ValueId{2}}, i64, fx.span));
    entry.instrs.push_back(mInstr(mir::MOpcode::Alloca, ir::ValueId{4}, {}, i64Ptr, fx.span));
    entry.instrs.push_back(mMem(mir::MOpcode::Store, ir::ValueId::Invalid,
                                {ir::ValueId{4}, ir::ValueId{3}}, i64, 8, 8, fx.span));
    entry.instrs.push_back(
        mMem(mir::MOpcode::Load, ir::ValueId{5}, {ir::ValueId{4}}, i64, 8, 8, fx.span));
    mir::MInstr cmp =
        mInstr(mir::MOpcode::Cmp, ir::ValueId{6}, {ir::ValueId{3}, ir::ValueId{5}}, boolT, fx.span);
    cmp.cmpKind = mir::CmpKind::Ne;
    entry.instrs.push_back(std::move(cmp));
    entry.term = mCondBr(ir::ValueId{6}, ir::BlockId{2}, ir::BlockId{3}, fx.span);
    mainFn.blocks.push_back(std::move(entry));

    mir::MBlock thenBlock;
    thenBlock.id = ir::BlockId{2};
    thenBlock.instrs.push_back(
        mCall(ir::ValueId{7}, ir::FunctionId{2}, {ir::ValueId{5}}, i64, fx.span));
    thenBlock.term = mReturn(ir::ValueId{7}, fx.span);
    mainFn.blocks.push_back(std::move(thenBlock));

    mir::MBlock elseBlock;
    elseBlock.id = ir::BlockId{3};
    elseBlock.term = mReturn(ir::ValueId{5}, fx.span);
    mainFn.blocks.push_back(std::move(elseBlock));
    module->functions.push_back(std::move(mainFn));

    mir::MFunction calleeFn;
    calleeFn.function = ir::FunctionId{2};
    calleeFn.name = "callee";
    calleeFn.paramTypes = {i64};
    calleeFn.returnType = i64;
    calleeFn.span = fx.span;
    mir::MBlock calleeEntry;
    calleeEntry.id = ir::BlockId{1};
    calleeEntry.params = {{ir::ValueId{1}, i64}};
    calleeEntry.instrs.push_back(mInstr(mir::MOpcode::Param, ir::ValueId{1}, {}, i64, fx.span));
    calleeEntry.instrs.push_back(
        mInstr(mir::MOpcode::AddWrap, ir::ValueId{2}, {ir::ValueId{1}, ir::ValueId{1}}, i64,
               fx.span));
    calleeEntry.term = mReturn(ir::ValueId{2}, fx.span);
    calleeFn.blocks.push_back(std::move(calleeEntry));
    module->functions.push_back(std::move(calleeFn));
    return module;
}

// ---- output-side predicates (contract level only) ------------------------

const lir::LFunction* findLFunction(const lir::LModule& module, ir::FunctionId id) {
    for (const lir::LFunction& fn : module.functions) {
        if (fn.function == id) {
            return &fn;
        }
    }
    return nullptr;
}

const lir::LBlock* findLBlock(const lir::LFunction& fn, ir::BlockId id) {
    for (const lir::LBlock& block : fn.blocks) {
        if (block.id == id) {
            return &block;
        }
    }
    return nullptr;
}

// Distinct MIR values defined by the function: block parameters plus
// instruction results (§32.14 SSA definitions; entry Param markers alias the
// parameters, so the set deduplicates them).
std::size_t definedMIRValues(const mir::MFunction& fn) {
    std::unordered_set<std::uint32_t> defs;
    for (const mir::MBlock& block : fn.blocks) {
        for (const std::pair<ir::ValueId, ir::TypeId>& param : block.params) {
            defs.insert(static_cast<std::uint32_t>(param.first));
        }
        for (const mir::MInstr& instr : block.instrs) {
            if (ir::valid(instr.result)) {
                defs.insert(static_cast<std::uint32_t>(instr.result));
            }
        }
    }
    return defs.size();
}

// Terminator correspondence (§44.4 "branches and exceptional control flow
// match MIR"): each MIR terminator kind maps to its documented vocabulary
// terminator op.
lir::LOp expectedTermOp(mir::TermKind kind) {
    switch (kind) {
        case mir::TermKind::Br: return lir::LOp::Br;
        case mir::TermKind::CondBr: return lir::LOp::BrCond;
        case mir::TermKind::Return: return lir::LOp::Ret;
        case mir::TermKind::Unreachable: return lir::LOp::Unreachable;
    }
    return lir::LOp::Unreachable;
}

bool moduleHasOp(const lir::LModule& module, lir::LOp op) {
    for (const lir::LFunction& fn : module.functions) {
        for (const lir::LBlock& block : fn.blocks) {
            for (const lir::LInstr& instr : block.instrs) {
                if (instr.op == op) {
                    return true;
                }
            }
        }
    }
    return false;
}

bool allInstrSpansValid(const lir::LModule& module) {
    for (const lir::LFunction& fn : module.functions) {
        for (const lir::LBlock& block : fn.blocks) {
            for (const lir::LInstr& instr : block.instrs) {
                if (!instr.span.valid()) {
                    return false;
                }
            }
        }
    }
    return true;
}

// The opcode-level immediate-form witness: an Add whose operand list
// carries the constant as a direct integer immediate.
bool hasAddWithImmediate(const lir::LModule& module, std::int64_t value) {
    for (const lir::LFunction& fn : module.functions) {
        for (const lir::LBlock& block : fn.blocks) {
            for (const lir::LInstr& instr : block.instrs) {
                if (instr.op != lir::LOp::Add) {
                    continue;
                }
                for (const lir::LOperand& operand : instr.operands) {
                    const auto* imm = std::get_if<std::int64_t>(&operand);
                    if (imm != nullptr && *imm == value) {
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

}  // namespace

// (1) Selection completeness (§44.4): the comprehensive module's every MIR
// operation is implemented, control flow matches, and provenance survives.
INF_TEST(isel_selection_completeness) {
    IselFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();
    std::unique_ptr<mir::MModule> module = buildComprehensive(fx);

    // Input sanity: the selector's input contract is VERIFIED MIR (§33.16),
    // so the hand-built module must pass mir::verify (§32.14) first.
    INF_CHECK_MSG(mir::verify(*module, fx.types, fx.analysis).ok,
                  "hand-built MIR input must satisfy the MIR contract");

    diag::DiagnosticEngine engine;
    std::unique_ptr<codegen::InstructionSelector> selector = codegen::makeBidirectionalSelector();
    INF_CHECK(selector != nullptr);
    if (selector == nullptr) {
        return;  // a failed factory must fail the test, not crash it
    }
    std::unique_ptr<lir::LModule> out =
        selector->select(*module, fx.analysis, fx.types, machine, engine);
    INF_CHECK(out != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (out == nullptr) {
        return;
    }

    // §33.16 output contract: the pre-RA LIR verifier passes (§33.2/§33.14).
    const logical::VerificationResult preRA = lir::verifyPreRA(*out, machine, fx.types);
    INF_CHECK_MSG(preRA.ok, "selector output must pass the pre-RA LIR verifier");

    // Every MIR function is lowered — no dropped or empty functions.
    INF_CHECK_EQ(out->functions.size(), module->functions.size());
    for (const mir::MFunction& mfn : module->functions) {
        const lir::LFunction* lfn = findLFunction(*out, mfn.function);
        INF_CHECK_MSG(lfn != nullptr, "every MIR function has a lowered LFunction");
        if (lfn == nullptr) {
            continue;
        }
        INF_CHECK(!lfn->blocks.empty());
        for (const lir::LBlock& lblock : lfn->blocks) {
            INF_CHECK(!lblock.instrs.empty());
        }
        // §44.4 "every legal MIR operation has a valid lowering": every MIR
        // value (block parameter or instruction result) has a producing LIR
        // vreg. Selection may add temporaries (ABI pins, widening) but may
        // not implement fewer values than the MIR defines.
        INF_CHECK(lfn->vregs.size() >= definedMIRValues(mfn));
        // §44.4 "branches and control flow match MIR": each MIR block keeps
        // its identity and its terminator kind in the machine function.
        for (const mir::MBlock& mblock : mfn.blocks) {
            const lir::LBlock* lblock = findLBlock(*lfn, mblock.id);
            INF_CHECK_MSG(lblock != nullptr, "every MIR block keeps its block identity");
            if (lblock == nullptr) {
                continue;
            }
            INF_CHECK(!lblock->instrs.empty());
            INF_CHECK_EQ(lblock->instrs.back().op, expectedTermOp(mblock.term.kind));
        }
    }

    // Documented vocabulary coverage: each MIR operation kind present in
    // this module is implemented by its reference-profile machine-op family
    // (AddWrap -> Add, Alloca -> FrameAddr, Store, Load, Cmp, Call; the
    // lir.hpp boundary statement fixes the emitted op set to the documented
    // vocabulary, so absence means the operation was not implemented).
    INF_CHECK(moduleHasOp(*out, lir::LOp::Add));
    INF_CHECK(moduleHasOp(*out, lir::LOp::FrameAddr));
    INF_CHECK(moduleHasOp(*out, lir::LOp::Store));
    INF_CHECK(moduleHasOp(*out, lir::LOp::Load));
    INF_CHECK(moduleHasOp(*out, lir::LOp::Cmp));
    INF_CHECK(moduleHasOp(*out, lir::LOp::Call));

    // §27.3.6: source provenance survives selection on every instruction.
    INF_CHECK(allInstrSpansValid(*out));
}

// (2) Immediate-form preference: `x = a + 1` versus `x = a + BIGCONST`.
// Contract assertions carry the case; exactly one opcode-level assertion
// depends on the pattern table's documented immediate-width form.
INF_TEST(isel_immediate_form_preference) {
    IselFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();
    const ir::TypeId i64 = fx.i64();
    // Outside every documented immediate width of the profile.
    constexpr std::int64_t kBigConst = 0x1234'5678'90AB'CDEF;

    fx.analysis.functions.push_back(
        funcInfo(ir::FunctionId{1}, "main", {i64}, i64, false, fx.span));

    auto module = std::make_unique<mir::MModule>();
    mir::MFunction mainFn;
    mainFn.function = ir::FunctionId{1};
    mainFn.name = "main";
    mainFn.paramTypes = {i64};
    mainFn.returnType = i64;
    mainFn.span = fx.span;
    mir::MBlock entry;
    entry.id = ir::BlockId{1};
    entry.params = {{ir::ValueId{1}, i64}};
    entry.instrs.push_back(mInstr(mir::MOpcode::Param, ir::ValueId{1}, {}, i64, fx.span));
    entry.instrs.push_back(mConst(ir::ValueId{2}, 1, i64, fx.span));
    // x = a + 1
    entry.instrs.push_back(mInstr(mir::MOpcode::AddWrap, ir::ValueId{3},
                                  {ir::ValueId{1}, ir::ValueId{2}}, i64, fx.span));
    entry.instrs.push_back(mConst(ir::ValueId{4}, kBigConst, i64, fx.span));
    // x = a + BIGCONST
    entry.instrs.push_back(mInstr(mir::MOpcode::AddWrap, ir::ValueId{5},
                                  {ir::ValueId{3}, ir::ValueId{4}}, i64, fx.span));
    entry.term = mReturn(ir::ValueId{5}, fx.span);
    mainFn.blocks.push_back(std::move(entry));
    module->functions.push_back(std::move(mainFn));

    INF_CHECK_MSG(mir::verify(*module, fx.types, fx.analysis).ok,
                  "hand-built MIR input must satisfy the MIR contract");

    diag::DiagnosticEngine engine;
    std::unique_ptr<codegen::InstructionSelector> selector = codegen::makeBidirectionalSelector();
    INF_CHECK(selector != nullptr);
    if (selector == nullptr) {
        return;  // a failed factory must fail the test, not crash it
    }
    std::unique_ptr<lir::LModule> out =
        selector->select(*module, fx.analysis, fx.types, machine, engine);
    INF_CHECK(out != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (out == nullptr) {
        return;
    }

    // Contract: the result passes the pre-RA verifier and implements all
    // operations of the input (both adds, both constants).
    INF_CHECK_MSG(lir::verifyPreRA(*out, machine, fx.types).ok,
                  "selector output must pass the pre-RA LIR verifier");
    INF_CHECK_EQ(out->functions.size(), std::size_t{1});
    const lir::LFunction* lfn = findLFunction(*out, ir::FunctionId{1});
    INF_CHECK(lfn != nullptr);
    if (lfn != nullptr) {
        INF_CHECK(!lfn->vregs.empty());
        INF_CHECK(lfn->vregs.size() >= definedMIRValues(module->functions.front()));
        INF_CHECK(!lfn->blocks.empty() && !lfn->blocks.front().instrs.empty());
    }
    INF_CHECK(moduleHasOp(*out, lir::LOp::MovImm));  // the constants exist
    INF_CHECK(moduleHasOp(*out, lir::LOp::Add));      // the adds exist
    INF_CHECK(allInstrSpansValid(*out));

    // ONE opcode-level assertion, resolved by the integration lead against
    // the shipped isel.hpp VOCABULARY BOUNDARY note: on the reference
    // profile the Add descriptor carries two Reg slots, so the immediate
    // width alternative is not representable in the verified LOp vocabulary
    // and the direct rule applies — the small constant stays a MovImm
    // materialization feeding Add reg,reg (the immediate-width forms remain
    // documented pattern alternatives for descriptors that permit them).
    INF_CHECK_MSG(!hasAddWithImmediate(*out, 1),
                  "direct rule: a + 1 materializes the constant (vocabulary boundary)");
}

// (3) Bodyless callee (extern-style, §21.1): a call to a function with no
// MIR body must not crash, and the extern travels in the documented
// representation (LModule::externFns, the form the pre-RA verifier accepts).
INF_TEST(isel_bodyless_callee_extern_call) {
    IselFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();
    const ir::TypeId i64 = fx.i64();

    fx.analysis.functions.push_back(
        funcInfo(ir::FunctionId{1}, "main", {i64}, i64, false, fx.span));
    // Extern declaration: signature record, no body (isExtern per §21.1).
    fx.analysis.functions.push_back(
        funcInfo(ir::FunctionId{2}, "ext_fn", {i64}, i64, true, fx.span));

    auto module = std::make_unique<mir::MModule>();
    mir::MFunction mainFn;
    mainFn.function = ir::FunctionId{1};
    mainFn.name = "main";
    mainFn.paramTypes = {i64};
    mainFn.returnType = i64;
    mainFn.span = fx.span;
    mir::MBlock entry;
    entry.id = ir::BlockId{1};
    entry.params = {{ir::ValueId{1}, i64}};
    entry.instrs.push_back(mInstr(mir::MOpcode::Param, ir::ValueId{1}, {}, i64, fx.span));
    entry.instrs.push_back(
        mCall(ir::ValueId{2}, ir::FunctionId{2}, {ir::ValueId{1}}, i64, fx.span));
    entry.term = mReturn(ir::ValueId{2}, fx.span);
    mainFn.blocks.push_back(std::move(entry));
    module->functions.push_back(std::move(mainFn));

    // The MIR verifier accepts the call: the callee resolves through the
    // semantic record (the extern has no MIR body by design).
    INF_CHECK_MSG(mir::verify(*module, fx.types, fx.analysis).ok,
                  "extern-call MIR input must satisfy the MIR contract");

    diag::DiagnosticEngine engine;
    std::unique_ptr<codegen::InstructionSelector> selector = codegen::makeBidirectionalSelector();
    INF_CHECK(selector != nullptr);
    if (selector == nullptr) {
        return;  // a failed factory must fail the test, not crash it
    }
    std::unique_ptr<lir::LModule> out =
        selector->select(*module, fx.analysis, fx.types, machine, engine);
    INF_CHECK(out != nullptr);  // no crash and a real result
    INF_CHECK(!engine.hasErrors());
    if (out == nullptr) {
        return;
    }

    INF_CHECK_MSG(lir::verifyPreRA(*out, machine, fx.types).ok,
                  "extern-call selection output must pass the pre-RA LIR verifier");
    // Externs are addressable identities, not lowered bodies (lir.hpp v0.3
    // note): exactly one LFunction, and the extern FunctionId travels in the
    // documented externFns list.
    INF_CHECK_EQ(out->functions.size(), std::size_t{1});
    const bool externCarried = std::find(out->externFns.begin(), out->externFns.end(),
                                         ir::FunctionId{2}) != out->externFns.end();
    INF_CHECK(externCarried);
    INF_CHECK(moduleHasOp(*out, lir::LOp::Call));
}

// (4) Determinism (§28.6): two selections of the same input produce a
// byte-identical lir::dump.
INF_TEST(isel_deterministic_output) {
    IselFixture fx1;
    IselFixture fx2;
    const target::TargetMachine& machine = target::referenceTarget();
    std::unique_ptr<mir::MModule> input1 = buildComprehensive(fx1);
    std::unique_ptr<mir::MModule> input2 = buildComprehensive(fx2);
    INF_CHECK_MSG(mir::verify(*input1, fx1.types, fx1.analysis).ok, "input 1 verifies");
    INF_CHECK_MSG(mir::verify(*input2, fx2.types, fx2.analysis).ok, "input 2 verifies");

    diag::DiagnosticEngine engine1;
    diag::DiagnosticEngine engine2;
    std::unique_ptr<codegen::InstructionSelector> selector1 = codegen::makeBidirectionalSelector();
    std::unique_ptr<codegen::InstructionSelector> selector2 = codegen::makeBidirectionalSelector();
    INF_CHECK(selector1 != nullptr);
    INF_CHECK(selector2 != nullptr);
    if (selector1 == nullptr || selector2 == nullptr) {
        return;  // a failed factory must fail the test, not crash it
    }
    std::unique_ptr<lir::LModule> out1 =
        selector1->select(*input1, fx1.analysis, fx1.types, machine, engine1);
    std::unique_ptr<lir::LModule> out2 =
        selector2->select(*input2, fx2.analysis, fx2.types, machine, engine2);
    INF_CHECK(out1 != nullptr);
    INF_CHECK(out2 != nullptr);
    INF_CHECK(!engine1.hasErrors());
    INF_CHECK(!engine2.hasErrors());
    if (out1 == nullptr || out2 == nullptr) {
        return;
    }

    const std::string dump1 = lir::dump(*out1, fx1.types);
    const std::string dump2 = lir::dump(*out2, fx2.types);
    // Non-vacuous witness before the identity check.
    INF_CHECK(!dump1.empty());
    INF_CHECK_MSG(dump1 == dump2, "two runs must produce byte-identical dumps");
}
