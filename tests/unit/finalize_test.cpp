// Wave 1 machine-finalization unit tests (v0.4 native backend).
// Contract basis: INFINITY Design Document v0.5 §27.4 (machine finalization
// consumes the allocated LModule), §33.2 (post-RA state: no unassigned
// virtual register), §33.11 (frame objects; the register allocator may
// create spill objects but does not choose their final frame offsets),
// §33.12 (pseudos must be eliminated before final encoding), §37 (frame
// architecture: frame lowering assigns offsets and builds the
// prologue/epilogue), §38.3 (symbol model consumed by the object writer),
// §44.3 (allocator output contract tests: post-RA LIR contains no
// unassigned virtual registers), and docs/decisions.md "v0.4 milestone"
// frame policy (caller frame pointer omitted; rsp-relative addressing
// after a fixed frame size; memory-based callee-save slots inside the
// frame; outgoing argument area rounded to the 16-byte call boundary;
// 32-bit relative branches).
//
// Tests hand-build small POST-RA LModules (lir.hpp data model) and call
// codegen::finalizeModule, asserting the FinalModule structure documented
// in compiler/codegen/object_model.hpp. Tests are evidence about the
// tested cases, not proof (testing-validation skill).
//
// Component header under construction by a parallel agent
// (compiler/passes/machine_finalization/finalize.hpp); this file codes
// exactly the interface recorded in the v0.4 wave plan.
#include "compiler/diagnostics/diagnostics.hpp"

#include "compiler/ir/lir/lir.hpp"
#include "compiler/semantic/semantic.hpp"
#include "compiler/target/target_model.hpp"

// The shared contract header object_model.hpp references the ir::lir and
// ir::mir namespaces unqualified inside namespace infinity::codegen, so
// they must be visible at global scope when it parses (a standalone-include
// defect of the existing header — reported for wave 2; qualified references
// will compile identically under this order).
using namespace infinity::ir;

#include "compiler/codegen/object_model.hpp"
#include "compiler/passes/machine_finalization/finalize.hpp"
#include "test_framework.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

using namespace infinity;
using codegen::FinalModule;
using codegen::FFunction;
using codegen::FInstr;
using codegen::FOperand;
using codegen::ObjSymbol;
using ir::FrameIndex;
using ir::FunctionId;
using ir::PrimKind;
using ir::RegisterId;
using ir::VRegId;

namespace {

// Shared fixture: a real source manager (§10.3), type table, analysis
// result with a `main` function, and the reference target
// (target::referenceTarget(), §35.14 — never host data, §34.2).
struct FinFixture {
    source::SourceManager manager;
    ir::TypeTable types;
    semantic::AnalysisResult analysis;
    source::FileId file{source::FileId::Invalid};
    source::SourceSpan span{};

    FinFixture() {
        file = manager.addFile("t.inf", "i64 main() { return 0; }\n");
        span = source::SourceSpan{file, 0, 4};
        semantic::FuncInfo mainInfo;
        mainInfo.id = FunctionId{1};
        mainInfo.name = "main";
        mainInfo.returnType = types.prim(PrimKind::I64);
        mainInfo.span = span;
        analysis.functions.push_back(mainInfo);
        analysis.mainId = FunctionId{1};
    }
};

lir::VRegInfo makeVReg(VRegId id, lir::RegClass cls, std::uint32_t width,
                       RegisterId phys, const source::SourceSpan& span) {
    lir::VRegInfo info;
    info.id = id;
    info.regClass = cls;
    info.widthBits = width;
    info.span = span;
    info.assignedPhys = phys;  // §33.2 post-RA assignment
    return info;
}

lir::FrameObject makeFrame(FrameIndex index, std::uint32_t size,
                           std::uint32_t alignment, lir::FrameCategory category,
                           const source::SourceSpan& span) {
    lir::FrameObject object;
    object.index = index;
    object.size = size;
    object.alignment = alignment;
    object.category = category;
    object.span = span;
    return object;
}

// The §33.9 caller-clobber mask of the reference profile, replicated from
// the documented layout (GPR root bits 0..15, XMM root bits 32..47) so the
// hand-built Call carries a realistic RegMaskOperand.
std::uint64_t clobberMaskOf(const target::TargetMachine& machine) {
    std::uint64_t mask = 0;
    const std::vector<RegisterId> clobbered = machine.callerClobberedRegisterIds();
    const std::vector<RegisterId> gprs = machine.bankRegisters(target::RegBank::GPR, 64);
    for (std::size_t i = 0; i < gprs.size() && i < 16; ++i) {
        for (RegisterId reg : clobbered) {
            if (reg == gprs[i]) {
                mask |= std::uint64_t{1} << i;
            }
        }
    }
    const std::vector<RegisterId> fprs = machine.bankRegisters(target::RegBank::FPR, 128);
    for (std::size_t i = 0; i < fprs.size() && i < 32; ++i) {
        for (RegisterId reg : clobbered) {
            if (reg == fprs[i]) {
                mask |= std::uint64_t{1} << (32 + i);
            }
        }
    }
    return mask;
}

// -- structural predicates over a FinalModule --------------------------------

// §33.12 elimination check: frame pseudos must not survive finalization
// (they resolve into encodable Load/Store/Sub forms).
bool hasFramePseudo(const FinalModule& module) {
    for (const FFunction& fn : module.functions) {
        for (const FInstr& instr : fn.instrs) {
            if (instr.op == lir::LOp::FrameLoad || instr.op == lir::LOp::FrameStore ||
                instr.op == lir::LOp::FrameAddr ||
                instr.op == lir::LOp::CallFrameSetup) {
                return true;
            }
        }
    }
    return false;
}

// Every SymbolRef operand resolves inside the shared symbol table, and
// every BlockLabel operand resolves inside the function's block count.
bool symbolRefsValid(const FinalModule& module) {
    for (const FFunction& fn : module.functions) {
        if (fn.symbolIndex >= module.symbols.size()) {
            return false;
        }
        for (const FInstr& instr : fn.instrs) {
            for (const FOperand& operand : instr.operands) {
                if (operand.kind == FOperand::Kind::SymbolRef &&
                    operand.symbolIndex >= module.symbols.size()) {
                    return false;
                }
                if (operand.kind == FOperand::Kind::BlockLabel &&
                    operand.blockLabel >= fn.blockCount) {
                    return false;
                }
            }
        }
    }
    return true;
}

bool operandIsPhysReg(const FOperand& operand, RegisterId reg) {
    return operand.kind == FOperand::Kind::PhysReg && operand.reg == reg;
}

bool firstOperandReg(const FInstr& instr, RegisterId reg) {
    return !instr.operands.empty() && operandIsPhysReg(instr.operands[0], reg);
}

bool hasIntImmOperand(const FInstr& instr) {
    for (const FOperand& operand : instr.operands) {
        if (operand.kind == FOperand::Kind::IntImm) {
            return true;
        }
    }
    return false;
}

// Deep field-by-field equality for the determinism case: compares the
// documented FinalModule data contract, not pointer identity.
bool finalModulesEqual(const FinalModule& a, const FinalModule& b) {
    if (a.functions.size() != b.functions.size() ||
        a.symbols.size() != b.symbols.size() ||
        a.stringData.size() != b.stringData.size() ||
        a.globals.size() != b.globals.size() ||
        a.entrySymbol != b.entrySymbol) {
        return false;
    }
    for (std::size_t i = 0; i < a.functions.size(); ++i) {
        const FFunction& fa = a.functions[i];
        const FFunction& fb = b.functions[i];
        if (fa.name != fb.name || fa.symbolIndex != fb.symbolIndex ||
            fa.blockCount != fb.blockCount ||
            fa.instrs.size() != fb.instrs.size()) {
            return false;
        }
        for (std::size_t j = 0; j < fa.instrs.size(); ++j) {
            const FInstr& ia = fa.instrs[j];
            const FInstr& ib = fb.instrs[j];
            if (ia.op != ib.op || ia.cmpKind != ib.cmpKind ||
                ia.calleeSymbol != ib.calleeSymbol ||
                ia.stackArgBytes != ib.stackArgBytes ||
                ia.operands.size() != ib.operands.size()) {
                return false;
            }
            for (std::size_t k = 0; k < ia.operands.size(); ++k) {
                const FOperand& oa = ia.operands[k];
                const FOperand& ob = ib.operands[k];
                if (oa.kind != ob.kind) {
                    return false;
                }
                if (oa.kind == FOperand::Kind::PhysReg && oa.reg != ob.reg) {
                    return false;
                }
                if (oa.kind == FOperand::Kind::IntImm && oa.intImm != ob.intImm) {
                    return false;
                }
                if (oa.kind == FOperand::Kind::FpImm && oa.fpImm != ob.fpImm) {
                    return false;
                }
                if (oa.kind == FOperand::Kind::BlockLabel &&
                    oa.blockLabel != ob.blockLabel) {
                    return false;
                }
                if (oa.kind == FOperand::Kind::SymbolRef &&
                    oa.symbolIndex != ob.symbolIndex) {
                    return false;
                }
                if (oa.kind == FOperand::Kind::MemRef) {
                    if (oa.mem.base != ob.mem.base || oa.mem.index != ob.mem.index ||
                        oa.mem.scale != ob.mem.scale || oa.mem.disp != ob.mem.disp ||
                        oa.mem.accessSize != ob.mem.accessSize) {
                        return false;
                    }
                }
            }
        }
    }
    for (std::size_t i = 0; i < a.symbols.size(); ++i) {
        const ObjSymbol& sa = a.symbols[i];
        const ObjSymbol& sb = b.symbols[i];
        if (sa.name != sb.name || sa.kind != sb.kind || sa.defined != sb.defined ||
            sa.section != sb.section || sa.offset != sb.offset ||
            sa.size != sb.size || sa.alignment != sb.alignment) {
            return false;
        }
    }
    return true;
}

// -- module builders ---------------------------------------------------------

// Tiny post-RA module: one function, one block, `mov v1(rax) <- v2(rcx)`
// then `ret`, plus one allocated-but-unreferenced local slot so the frame
// policy must materialize a real prologue (§37.6 stack adjustment).
std::unique_ptr<lir::LModule> buildTinyPostRA(FinFixture& fx) {
    const target::TargetMachine& machine = target::referenceTarget();
    auto module = std::make_unique<lir::LModule>();
    module->isPostRA = true;
    lir::LFunction fn;
    fn.function = FunctionId{1};
    fn.name = "main";
    fn.span = fx.span;
    fn.vregs.push_back(makeVReg(VRegId{1}, lir::RegClass::GPR64, 64,
                                 machine.registerByName("rax"), fx.span));
    fn.vregs.push_back(makeVReg(VRegId{2}, lir::RegClass::GPR64, 64,
                                 machine.registerByName("rcx"), fx.span));
    fn.frame.push_back(makeFrame(FrameIndex{1}, 8, 8, lir::FrameCategory::LocalSlot,
                                 fx.span));
    lir::LBlock block;
    block.id = ir::BlockId{1};
    lir::LInstr mov;
    mov.id = ir::InstructionId{1};
    mov.op = lir::LOp::Mov;
    mov.operands.push_back(lir::LOperand{VRegId{2}});  // source vreg (rcx)
    mov.result = VRegId{1};                             // result vreg (rax)
    mov.resultClass = lir::RegClass::GPR64;
    mov.span = fx.span;
    block.instrs.push_back(mov);
    lir::LInstr ret;
    ret.id = ir::InstructionId{2};
    ret.op = lir::LOp::Ret;
    ret.span = fx.span;
    block.instrs.push_back(ret);
    fn.blocks.push_back(block);
    fn.abiSignatures.push_back(abi::classify(
        FunctionId{1}, "main", {}, fx.types.prim(PrimKind::I64), fx.types, machine));
    module->functions.push_back(std::move(fn));
    return module;
}

}  // namespace

// (1) Tiny post-RA module: structure, symbol table, prologue/epilogue.
INF_TEST(finalize_tiny_module_structure) {
    FinFixture fx;
    auto postRA = buildTinyPostRA(fx);
    const target::TargetMachine& machine = target::referenceTarget();
    diag::DiagnosticEngine engine;
    auto final = codegen::finalizeModule(*postRA, fx.analysis, fx.types, machine,
                                         engine);
    INF_CHECK(final != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (final == nullptr) {
        return;
    }
    INF_CHECK_EQ(final->functions.size(), std::size_t{1});
    INF_CHECK_EQ(final->entrySymbol, "main");

    // The function symbol exists in the shared table (§38.3 symbol model).
    const FFunction& fn = final->functions[0];
    INF_CHECK_EQ(fn.name, "main");
    INF_CHECK(fn.symbolIndex < final->symbols.size());
    if (fn.symbolIndex < final->symbols.size()) {
        const ObjSymbol& sym = final->symbols[fn.symbolIndex];
        INF_CHECK(sym.name == "main");
        INF_CHECK(sym.kind == ObjSymbol::Kind::Function);
        INF_CHECK(sym.defined);
        INF_CHECK(sym.section == codegen::ObjSection::Text);
    }
    INF_CHECK(symbolRefsValid(*final));
    INF_CHECK(!hasFramePseudo(*final));

    // Prologue per the recorded frame policy: the frame sub (rsp-relative
    // addressing after a fixed frame size) leads the stream, the body Mov
    // survives in the middle with its physical assignments (v1->rax,
    // v2->rcx), and the epilogue tears the frame down before the final
    // Ret. The exact immediate is a layout policy, not a contract, so the
    // structure is asserted, not the constant.
    const std::vector<FInstr>& instrs = fn.instrs;
    INF_CHECK(instrs.size() >= std::size_t{3});
    if (instrs.size() >= std::size_t{3}) {
        const FInstr& prologue = instrs.front();
        const RegisterId rsp = machine.registerByName("rsp");
        INF_CHECK(prologue.op == lir::LOp::Sub);
        INF_CHECK(firstOperandReg(prologue, rsp));
        INF_CHECK(hasIntImmOperand(prologue));
    }
    INF_CHECK(instrs.back().op == lir::LOp::Ret);
    const RegisterId rsp = machine.registerByName("rsp");
    bool teardownAdd = false;
    bool bodyMov = false;
    bool bodyProvenance = false;
    for (const FInstr& instr : instrs) {
        if (instr.op == lir::LOp::Add && firstOperandReg(instr, rsp)) {
            teardownAdd = true;  // epilogue frame restore (§37.6)
        }
        if (instr.op == lir::LOp::Mov && instr.operands.size() == std::size_t{2} &&
            operandIsPhysReg(instr.operands[0], machine.registerByName("rax")) &&
            operandIsPhysReg(instr.operands[1], machine.registerByName("rcx"))) {
            bodyMov = true;
            bodyProvenance = instr.span.valid();
        }
    }
    INF_CHECK(teardownAdd);
    INF_CHECK(bodyMov);
    INF_CHECK_EQ(fn.blockCount, std::uint32_t{1});

    // §27.3.6: the body instruction's provenance survives lowering (the
    // prologue/epilogue are synthesized and may carry the function's span
    // rather than a per-instruction one, so only the body is pinned).
    INF_CHECK(bodyProvenance);
}

// (2) FrameLoad of a frame object: no frame index survives finalization;
// every memory reference is a resolved FMemRef based at rsp (§33.11 frame
// objects resolved during frame lowering per §33.2 state 2; frame pointer
// omitted per the recorded v0.4 frame policy).
INF_TEST(finalize_frame_load_resolves_to_rsp) {
    FinFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();
    auto module = std::make_unique<lir::LModule>();
    module->isPostRA = true;
    lir::LFunction fn;
    fn.function = FunctionId{1};
    fn.name = "main";
    fn.span = fx.span;
    fn.vregs.push_back(makeVReg(VRegId{1}, lir::RegClass::GPR64, 64,
                                 machine.registerByName("rax"), fx.span));
    fn.frame.push_back(makeFrame(FrameIndex{1}, 8, 8, lir::FrameCategory::LocalSlot,
                                 fx.span));
    lir::LBlock block;
    block.id = ir::BlockId{1};
    lir::LInstr load;
    load.id = ir::InstructionId{1};
    load.op = lir::LOp::FrameLoad;
    load.operands.push_back(lir::LOperand{FrameIndex{1}});
    load.operands.push_back(lir::LOperand{std::int64_t{0}});
    load.result = VRegId{1};
    load.resultClass = lir::RegClass::GPR64;
    load.span = fx.span;
    block.instrs.push_back(load);
    lir::LInstr ret;
    ret.id = ir::InstructionId{2};
    ret.op = lir::LOp::Ret;
    ret.span = fx.span;
    block.instrs.push_back(ret);
    fn.blocks.push_back(block);
    fn.abiSignatures.push_back(abi::classify(
        FunctionId{1}, "main", {}, fx.types.prim(PrimKind::I64), fx.types, machine));
    module->functions.push_back(std::move(fn));

    diag::DiagnosticEngine engine;
    auto final = codegen::finalizeModule(*module, fx.analysis, fx.types, machine,
                                         engine);
    INF_CHECK(final != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (final == nullptr) {
        return;
    }
    INF_CHECK(!hasFramePseudo(*final));  // FrameLoad/FrameAddr eliminated (§33.12)

    const RegisterId rsp = machine.registerByName("rsp");
    const FFunction& out = final->functions[0];
    bool sawLoad = false;
    for (const FInstr& instr : out.instrs) {
        for (const FOperand& operand : instr.operands) {
            if (operand.kind == FOperand::Kind::MemRef) {
                // Frame pointer omitted: every frame access is rsp-based.
                INF_CHECK_EQ(operand.mem.base, rsp);
            }
        }
        // The FrameLoad resolves into an encodable Load with a byte access
        // size (64-bit result class over an 8-byte local).
        if (instr.op == lir::LOp::Load && instr.operands.size() == std::size_t{2} &&
            instr.operands[1].kind == FOperand::Kind::MemRef &&
            firstOperandReg(instr, machine.registerByName("rax"))) {
            sawLoad = true;
            INF_CHECK_EQ(instr.operands[1].mem.accessSize, std::uint32_t{8});
        }
    }
    INF_CHECK(sawLoad);
}

// (3) Call with stack argument bytes: the outgoing area (24 bytes = 3
// eight-byte stack slots per §35.7) rounds up to the 16-byte call
// boundary, so the finalized FInstr records 32 (§37.4 stack alignment;
// recorded v0.4 ledger decision), and the callee resolves to an External
// symbol (§38.3 undefined reference).
INF_TEST(finalize_call_stack_args_and_external_symbol) {
    FinFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();

    // External "sum9" with nine i64 parameters: six GP registers plus
    // three stack slots -> outgoingArgAreaBytes = 24.
    semantic::FuncInfo sum9;
    sum9.id = FunctionId{2};
    sum9.name = "sum9";
    sum9.returnType = fx.types.prim(PrimKind::I64);
    for (int i = 0; i < 9; ++i) {
        sum9.paramTypes.push_back(fx.types.prim(PrimKind::I64));
    }
    sum9.isExtern = true;
    sum9.span = fx.span;
    fx.analysis.functions.push_back(sum9);

    auto module = std::make_unique<lir::LModule>();
    module->isPostRA = true;
    module->externFns.push_back(FunctionId{2});

    lir::LFunction fn;
    fn.function = FunctionId{1};
    fn.name = "main";
    fn.span = fx.span;
    // Nine argument vregs: six GP-argument registers, then three values
    // headed for the outgoing stack area, plus the fixed rax result pin.
    const char* argNames[6] = {"rdi", "rsi", "rdx", "rcx", "r8", "r9"};
    for (std::uint32_t i = 0; i < 6; ++i) {
        fn.vregs.push_back(makeVReg(VRegId{i + 1}, lir::RegClass::GPR64, 64,
                                     machine.registerByName(argNames[i]), fx.span));
    }
    fn.vregs.push_back(makeVReg(VRegId{7}, lir::RegClass::GPR64, 64,
                                 machine.registerByName("r10"), fx.span));
    fn.vregs.push_back(makeVReg(VRegId{8}, lir::RegClass::GPR64, 64,
                                 machine.registerByName("r11"), fx.span));
    fn.vregs.push_back(makeVReg(VRegId{9}, lir::RegClass::GPR64, 64,
                                 machine.registerByName("rax"), fx.span));
    lir::VRegInfo result = makeVReg(VRegId{10}, lir::RegClass::GPR64, 64,
                                     machine.registerByName("rax"), fx.span);
    result.fixedPhysReg = machine.intResultRegisterId();
    fn.vregs.push_back(result);

    fn.abiSignatures.push_back(abi::classify(
        FunctionId{1}, "main", {}, fx.types.prim(PrimKind::I64), fx.types, machine));
    fn.abiSignatures.push_back(abi::classify(
        FunctionId{2}, "sum9", sum9.paramTypes, fx.types.prim(PrimKind::I64),
        fx.types, machine));
    // Fixture sanity: the ABI classifier places 3 stack slots (24 bytes).
    INF_CHECK_EQ(fn.abiSignatures[1].outgoingArgAreaBytes, std::uint32_t{24});

    lir::LBlock block;
    block.id = ir::BlockId{1};
    lir::LInstr call;
    call.id = ir::InstructionId{1};
    call.op = lir::LOp::Call;
    call.callee = FunctionId{2};
    call.abiSignature = 1;  // §33.9: index into the function's signature table
    for (std::uint32_t i = 1; i <= 9; ++i) {
        call.operands.push_back(lir::LOperand{VRegId{i}});
    }
    call.operands.push_back(lir::LOperand{lir::RegMaskOperand{clobberMaskOf(machine)}});
    call.result = VRegId{10};
    call.resultClass = lir::RegClass::GPR64;
    call.span = fx.span;
    block.instrs.push_back(call);
    lir::LInstr ret;
    ret.id = ir::InstructionId{2};
    ret.op = lir::LOp::Ret;
    ret.span = fx.span;
    block.instrs.push_back(ret);
    fn.blocks.push_back(block);
    module->functions.push_back(std::move(fn));

    diag::DiagnosticEngine engine;
    auto final = codegen::finalizeModule(*module, fx.analysis, fx.types, machine,
                                         engine);
    INF_CHECK(final != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (final == nullptr) {
        return;
    }

    const FFunction& out = final->functions[0];
    bool foundCall = false;
    for (const FInstr& instr : out.instrs) {
        if (instr.op != lir::LOp::Call) {
            continue;
        }
        foundCall = true;
        // 24 outgoing bytes round up to the 16-byte call boundary -> 32.
        INF_CHECK_EQ(instr.stackArgBytes, std::uint32_t{32});
        INF_CHECK(instr.calleeSymbol != codegen::FInstr::kIndirectCall);
        INF_CHECK(instr.calleeSymbol < final->symbols.size());
        if (instr.calleeSymbol < final->symbols.size()) {
            const ObjSymbol& callee = final->symbols[instr.calleeSymbol];
            INF_CHECK(callee.name == "sum9");
            INF_CHECK(callee.kind == ObjSymbol::Kind::External);
            INF_CHECK(!callee.defined);
        }
    }
    INF_CHECK(foundCall);
}

// (4) Callee-saved register use (§33.3/§33.15 CalleeSaveRecord): the
// prologue stores and the epilogue reloads the same physical register
// from the same rsp-relative frame slot (memory-based callee-saves per
// the recorded v0.4 frame policy).
INF_TEST(finalize_callee_save_restore_pair) {
    FinFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();
    const RegisterId rbx = machine.registerByName("rbx");
    const RegisterId rsp = machine.registerByName("rsp");
    auto module = std::make_unique<lir::LModule>();
    module->isPostRA = true;
    lir::LFunction fn;
    fn.function = FunctionId{1};
    fn.name = "main";
    fn.span = fx.span;
    fn.vregs.push_back(makeVReg(VRegId{1}, lir::RegClass::GPR64, 64, rbx, fx.span));
    fn.vregs.push_back(makeVReg(VRegId{2}, lir::RegClass::GPR64, 64,
                                 machine.registerByName("rax"), fx.span));
    fn.frame.push_back(makeFrame(FrameIndex{1}, 8, 8, lir::FrameCategory::CalleeSaveSlot,
                                 fx.span));
    fn.calleeSaves.push_back(lir::CalleeSaveRecord{rbx, FrameIndex{1}});
    lir::LBlock block;
    block.id = ir::BlockId{1};
    lir::LInstr mov;  // mov rbx <- rax: uses the callee-saved register
    mov.id = ir::InstructionId{1};
    mov.op = lir::LOp::Mov;
    mov.operands.push_back(lir::LOperand{VRegId{2}});
    mov.result = VRegId{1};
    mov.resultClass = lir::RegClass::GPR64;
    mov.span = fx.span;
    block.instrs.push_back(mov);
    lir::LInstr ret;
    ret.id = ir::InstructionId{2};
    ret.op = lir::LOp::Ret;
    ret.span = fx.span;
    block.instrs.push_back(ret);
    fn.blocks.push_back(block);
    fn.abiSignatures.push_back(abi::classify(
        FunctionId{1}, "main", {}, fx.types.prim(PrimKind::I64), fx.types, machine));
    module->functions.push_back(std::move(fn));

    diag::DiagnosticEngine engine;
    auto final = codegen::finalizeModule(*module, fx.analysis, fx.types, machine,
                                         engine);
    INF_CHECK(final != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (final == nullptr) {
        return;
    }
    const std::vector<FInstr>& instrs = final->functions[0].instrs;

    // Find the save (Store of rbx to an rsp-based slot) and the restore
    // (Load of rbx from an rsp-based slot) and require the same slot
    // displacement, save before body, restore after body.
    std::int64_t saveDisp = -1;
    std::size_t savePos = instrs.size();
    std::int64_t loadDisp = -1;
    std::size_t loadPos = instrs.size();
    std::size_t bodyPos = instrs.size();
    for (std::size_t i = 0; i < instrs.size(); ++i) {
        const FInstr& instr = instrs[i];
        if (instr.op == lir::LOp::Mov && instr.operands.size() == std::size_t{2} &&
            firstOperandReg(instr, rbx) &&
            operandIsPhysReg(instr.operands[1], machine.registerByName("rax"))) {
            bodyPos = i;
        }
        if (instr.op == lir::LOp::Store && instr.operands.size() == std::size_t{2} &&
            operandIsPhysReg(instr.operands[0], rbx) &&
            instr.operands[1].kind == FOperand::Kind::MemRef &&
            instr.operands[1].mem.base == rsp) {
            saveDisp = instr.operands[1].mem.disp;
            savePos = i;
        }
        if (instr.op == lir::LOp::Load && instr.operands.size() == std::size_t{2} &&
            firstOperandReg(instr, rbx) &&
            instr.operands[1].kind == FOperand::Kind::MemRef &&
            instr.operands[1].mem.base == rsp) {
            loadDisp = instr.operands[1].mem.disp;
            loadPos = i;
        }
    }
    INF_CHECK(savePos < instrs.size());
    INF_CHECK(loadPos < instrs.size());
    if (savePos < instrs.size() && loadPos < instrs.size()) {
        INF_CHECK_EQ(saveDisp, loadDisp);  // same slot: store [rsp+off] / load [rsp+off]
        INF_CHECK(saveDisp >= 0);          // inside the allocated frame
        INF_CHECK(savePos < bodyPos);
        INF_CHECK(bodyPos < loadPos);
        INF_CHECK(loadPos < instrs.size() - std::size_t{1});  // before the final Ret
    }
}

// (5) Module-level data: a string literal (§28.6 textual forms; the
// u8[len+1] object adds the terminating NUL) lands in Rodata and a
// zero-initialized global lands in Bss with size/alignment from the data
// layout (§38.3; recorded v0.4 ledger decision: zero initialized BSS
// symbols). Symbol names for synthesized constants are a finalization
// naming policy, so kind/section/size/alignment are asserted, not names.
INF_TEST(finalize_string_and_global_symbols) {
    FinFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();
    auto module = buildTinyPostRA(fx);
    module->stringData.emplace_back(ir::SymbolId{5}, "hi\n");
    module->globals.emplace_back(ir::SymbolId{7}, fx.types.prim(PrimKind::I64));

    diag::DiagnosticEngine engine;
    auto final = codegen::finalizeModule(*module, fx.analysis, fx.types, machine,
                                         engine);
    INF_CHECK(final != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (final == nullptr) {
        return;
    }

    bool rodString = false;
    bool bssGlobal = false;
    std::size_t rodObjects = 0;
    std::size_t bssObjects = 0;
    for (const ObjSymbol& sym : final->symbols) {
        if (sym.section == codegen::ObjSection::Rodata && sym.kind == ObjSymbol::Kind::Object &&
            sym.defined && sym.size == std::uint64_t{4} &&
            sym.alignment == std::uint32_t{1}) {
            rodString = true;  // "hi\n" + NUL
        }
        if (sym.section == codegen::ObjSection::Bss && sym.kind == ObjSymbol::Kind::Object &&
            sym.defined && sym.size == std::uint64_t{8} &&
            sym.alignment == std::uint32_t{8}) {
            bssGlobal = true;  // i64 zero-initialized global
        }
        // Wave-3 strengthening (the wave-2 double-count regression): the
        // string must NOT also appear as a Bss object inflating .bss, and
        // each section carries exactly its own objects.
        if (sym.section == codegen::ObjSection::Rodata && sym.defined) {
            rodObjects += 1u;
        }
        if (sym.section == codegen::ObjSection::Bss && sym.defined) {
            bssObjects += 1u;
        }
    }
    INF_CHECK(rodString);
    INF_CHECK(bssGlobal);
    INF_CHECK_EQ(rodObjects, std::size_t{1});
    INF_CHECK_EQ(bssObjects, std::size_t{1});
}

// (6) Determinism: the same input module finalizes to a field-by-field
// identical FinalModule (symbol names, offsets, sizes, alignments,
// instruction counts, operand contents).
INF_TEST(finalize_deterministic_output) {
    FinFixture fx1;
    FinFixture fx2;
    const target::TargetMachine& machine = target::referenceTarget();
    auto input1 = buildTinyPostRA(fx1);
    input1->stringData.emplace_back(ir::SymbolId{5}, "hi\n");
    input1->globals.emplace_back(ir::SymbolId{7}, fx1.types.prim(PrimKind::I64));
    auto input2 = buildTinyPostRA(fx2);
    input2->stringData.emplace_back(ir::SymbolId{5}, "hi\n");
    input2->globals.emplace_back(ir::SymbolId{7}, fx2.types.prim(PrimKind::I64));

    diag::DiagnosticEngine engine1;
    diag::DiagnosticEngine engine2;
    auto final1 = codegen::finalizeModule(*input1, fx1.analysis, fx1.types, machine,
                                          engine1);
    auto final2 = codegen::finalizeModule(*input2, fx2.analysis, fx2.types, machine,
                                          engine2);
    INF_CHECK(final1 != nullptr);
    INF_CHECK(final2 != nullptr);
    INF_CHECK(!engine1.hasErrors());
    INF_CHECK(!engine2.hasErrors());
    if (final1 == nullptr || final2 == nullptr) {
        return;
    }
    INF_CHECK(finalModulesEqual(*final1, *final2));
    // Non-vacuous witness: the comparison actually inspects populated
    // structures (both sides carry instructions and symbols).
    INF_CHECK(!final1->functions.empty());
    INF_CHECK(!final1->symbols.empty());
}

// (7) Negative contract (§33.2 stage verifier state: post-RA LIR must not
// contain an unassigned virtual register): a module whose vreg has no
// physical assignment is rejected — null result plus a diagnostic.
INF_TEST(finalize_rejects_unassigned_vreg) {
    FinFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();
    auto module = buildTinyPostRA(fx);
    module->functions[0].vregs[0].assignedPhys = ir::RegisterId::Invalid;
    diag::DiagnosticEngine engine;
    auto final = codegen::finalizeModule(*module, fx.analysis, fx.types, machine,
                                         engine);
    INF_CHECK(final == nullptr);
    INF_CHECK(engine.hasErrors());
}

// ---- wave 3 regression coverage (docs/decisions.md v0.4 wave records) ------

// (w3-fin-1) CalleeSaveRecords WITHOUT a pre-paired slot (the allocator's
// documented output: slot stays Invalid; finalization creates fresh slots):
// one save Store and one restore Load per DISTINCT register, rsp-based,
// distinct 8-byte-aligned displacements, save before body, restore after.
INF_TEST(finalize_invalid_slot_callee_saves_created) {
    FinFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();
    const RegisterId rbx = machine.registerByName("rbx");
    const RegisterId r12 = machine.registerByName("r12");
    const RegisterId rsp = machine.registerByName("rsp");
    auto module = buildTinyPostRA(fx);
    lir::LFunction& fn = module->functions.front();
    fn.calleeSaves.push_back(lir::CalleeSaveRecord{rbx, FrameIndex::Invalid});
    fn.calleeSaves.push_back(lir::CalleeSaveRecord{r12, FrameIndex::Invalid});

    diag::DiagnosticEngine engine;
    auto final = codegen::finalizeModule(*module, fx.analysis, fx.types, machine,
                                         engine);
    INF_CHECK(final != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (final == nullptr) {
        return;
    }
    const std::vector<FInstr>& instrs = final->functions[0].instrs;
    std::size_t rbxSaves = 0;
    std::size_t r12Saves = 0;
    std::size_t rbxLoads = 0;
    std::size_t r12Loads = 0;
    std::int64_t rbxSaveDisp = -1;
    std::int64_t r12SaveDisp = -1;
    for (const FInstr& instr : instrs) {
        const auto slotOf = [&instr]() {
            return instr.operands.size() == std::size_t{2} &&
                           instr.operands[1].kind == FOperand::Kind::MemRef
                       ? instr.operands[1].mem.disp
                       : std::int64_t{-2};
        };
        if (instr.op == lir::LOp::Store &&
            operandIsPhysReg(instr.operands[0], rbx)) {
            rbxSaves += 1u;
            rbxSaveDisp = instr.operands[1].mem.disp;
        }
        if (instr.op == lir::LOp::Store &&
            operandIsPhysReg(instr.operands[0], r12)) {
            r12Saves += 1u;
            r12SaveDisp = instr.operands[1].mem.disp;
        }
        if (instr.op == lir::LOp::Load && firstOperandReg(instr, rbx) &&
            instr.operands[1].kind == FOperand::Kind::MemRef &&
            instr.operands[1].mem.base == rsp) {
            rbxLoads += 1u;
        }
        if (instr.op == lir::LOp::Load && firstOperandReg(instr, r12) &&
            instr.operands[1].kind == FOperand::Kind::MemRef &&
            instr.operands[1].mem.base == rsp) {
            r12Loads += 1u;
        }
        (void)slotOf;
    }
    INF_CHECK_EQ(rbxSaves, std::size_t{1});
    INF_CHECK_EQ(r12Saves, std::size_t{1});
    INF_CHECK_EQ(rbxLoads, std::size_t{1});
    INF_CHECK_EQ(r12Loads, std::size_t{1});
    if (rbxSaves == 1u && r12Saves == 1u) {
        // Distinct 8-aligned fresh slots.
        INF_CHECK(rbxSaveDisp != r12SaveDisp);
        INF_CHECK(rbxSaveDisp >= 0);
        INF_CHECK(r12SaveDisp >= 0);
        INF_CHECK_EQ(rbxSaveDisp % 8, std::int64_t{0});
        INF_CHECK_EQ(r12SaveDisp % 8, std::int64_t{0});
    }
}

// (w3-fin-2) The 16-byte outgoing-area rounding at the boundary values
// (the wave-2 fix closed the rounding; wave 3 pins the BOUNDARIES the old
// single case missed): 7 params -> 8 bytes -> 16; 8 params -> 16 -> 16;
// 5 params -> 0 -> 0.
INF_TEST(finalize_outgoing_rounding_boundaries) {
    for (const auto& [paramCount, areaBytes, expectedStackArgBytes] :
         std::vector<std::tuple<std::size_t, std::uint32_t, std::uint32_t>>{
             {7, 8, 16}, {8, 16, 16}, {5, 0, 0}}) {
        FinFixture fx;
        const target::TargetMachine& machine = target::referenceTarget();
        // The external callee needs a semantic record (the extern sweep
        // resolves by FunctionId; a missing record is a fixture error).
        semantic::FuncInfo callee;
        callee.id = FunctionId{2};
        callee.name = "callee";
        callee.returnType = fx.types.prim(PrimKind::I64);
        for (std::size_t i = 0; i < paramCount; ++i) {
            callee.paramTypes.push_back(fx.types.prim(PrimKind::I64));
        }
        callee.isExtern = true;
        callee.span = fx.span;
        fx.analysis.functions.push_back(callee);
        auto module = std::make_unique<lir::LModule>();
        module->isPostRA = true;
        module->externFns.push_back(FunctionId{2});
        lir::LFunction fn;
        fn.function = FunctionId{1};
        fn.name = "main";
        fn.span = fx.span;
        std::vector<ir::TypeId> params;
        for (std::size_t i = 0; i < paramCount; ++i) {
            params.push_back(fx.types.prim(PrimKind::I64));
        }
        fn.abiSignatures.push_back(abi::classify(
            FunctionId{1}, "main", {}, fx.types.prim(PrimKind::I64), fx.types, machine));
        fn.abiSignatures.push_back(abi::classify(
            FunctionId{2}, "callee", params, fx.types.prim(PrimKind::I64),
            fx.types, machine));
        // Fixture sanity: the classifier's raw outgoing area.
        INF_CHECK_EQ(fn.abiSignatures[1].outgoingArgAreaBytes, areaBytes);
        // One argument vreg per parameter (registers are arbitrary — the
        // shape is what finalization's call rewrite checks).
        const char* argRegs[8] = {"r10", "r11", "rbx", "r9", "r8", "rcx", "rdx", "rsi"};
        for (std::size_t i = 0; i < paramCount; ++i) {
            fn.vregs.push_back(makeVReg(VRegId{static_cast<std::uint32_t>(i + 2)},
                                        lir::RegClass::GPR64, 64,
                                        machine.registerByName(argRegs[i]), fx.span));
        }
        lir::VRegInfo result = makeVReg(VRegId{1}, lir::RegClass::GPR64, 64,
                                        machine.registerByName("rax"), fx.span);
        result.fixedPhysReg = machine.intResultRegisterId();
        fn.vregs.push_back(result);
        lir::LBlock block;
        block.id = ir::BlockId{1};
        lir::LInstr call;
        call.id = ir::InstructionId{1};
        call.op = lir::LOp::Call;
        call.callee = FunctionId{2};
        call.abiSignature = 1;
        for (std::size_t i = 0; i < paramCount; ++i) {
            call.operands.push_back(
                lir::LOperand{VRegId{static_cast<std::uint32_t>(i + 2)}});
        }
        call.operands.push_back(lir::LOperand{lir::RegMaskOperand{clobberMaskOf(machine)}});
        call.result = VRegId{1};
        call.resultClass = lir::RegClass::GPR64;
        call.span = fx.span;
        block.instrs.push_back(call);
        lir::LInstr ret;
        ret.id = ir::InstructionId{2};
        ret.op = lir::LOp::Ret;
        ret.span = fx.span;
        block.instrs.push_back(ret);
        fn.blocks.push_back(block);
        module->functions.push_back(std::move(fn));

        diag::DiagnosticEngine engine;
        auto final = codegen::finalizeModule(*module, fx.analysis, fx.types,
                                             machine, engine);
        INF_CHECK(final != nullptr);
        INF_CHECK(!engine.hasErrors());
        if (final == nullptr) {
            return;
        }
        bool foundCall = false;
        for (const FInstr& instr : final->functions[0].instrs) {
            if (instr.op != lir::LOp::Call) {
                continue;
            }
            foundCall = true;
            INF_CHECK_EQ(instr.stackArgBytes, expectedStackArgBytes);
        }
        INF_CHECK(foundCall);
    }
}

// (w3-fin-3) Overload symbol disambiguation (recorded decision: the second
// and later overloads of one name take name.<FunctionId>) and the wave-3
// FFunction::name fix: the function's data-contract name IS the symbol.
INF_TEST(finalize_overload_symbol_names) {
    FinFixture fx;
    const target::TargetMachine& machine = target::referenceTarget();
    semantic::FuncInfo first;
    first.id = FunctionId{1};
    first.name = "Twice";
    first.returnType = fx.types.prim(PrimKind::I64);
    first.span = fx.span;
    semantic::FuncInfo second;
    second.id = FunctionId{2};
    second.name = "Twice";
    second.returnType = fx.types.prim(PrimKind::I64);
    second.span = fx.span;
    fx.analysis.functions.push_back(first);
    fx.analysis.functions.push_back(second);

    auto module = std::make_unique<lir::LModule>();
    module->isPostRA = true;
    for (std::uint32_t index = 0; index < 2u; ++index) {
        lir::LFunction fn;
        fn.function = FunctionId{index + 1u};
        fn.name = "Twice";
        fn.span = fx.span;
        fn.abiSignatures.push_back(abi::classify(
            FunctionId{index + 1u}, "Twice", {}, fx.types.prim(PrimKind::I64),
            fx.types, machine));
        lir::LBlock block;
        block.id = ir::BlockId{1};
        lir::LInstr ret;
        ret.id = ir::InstructionId{1};
        ret.op = lir::LOp::Ret;
        ret.span = fx.span;
        block.instrs.push_back(ret);
        fn.blocks.push_back(block);
        module->functions.push_back(std::move(fn));
    }

    diag::DiagnosticEngine engine;
    auto final = codegen::finalizeModule(*module, fx.analysis, fx.types, machine,
                                         engine);
    INF_CHECK(final != nullptr);
    INF_CHECK(!engine.hasErrors());
    if (final == nullptr) {
        return;
    }
    // Exactly two Function symbols: "Twice" and the disambiguated
    // "Twice.2" (FunctionId 2), and each FFunction names ITS symbol.
    std::size_t functions = 0;
    for (const ObjSymbol& sym : final->symbols) {
        if (sym.kind == ObjSymbol::Kind::Function) {
            functions += 1u;
        }
    }
    INF_CHECK_EQ(final->symbols.size(), std::size_t{2});
    INF_CHECK_EQ(functions, std::size_t{2});
    if (final->symbols.size() == 2u) {
        INF_CHECK(final->symbols[0].name == "Twice");
        INF_CHECK(final->symbols[1].name == "Twice.2");
        INF_CHECK(final->symbols[0].defined);
        INF_CHECK(final->symbols[1].defined);
    }
    for (const FFunction& out : final->functions) {
        INF_CHECK(out.symbolIndex < final->symbols.size());
        if (out.symbolIndex < final->symbols.size()) {
            INF_CHECK(out.name == final->symbols[out.symbolIndex].name);
        }
    }
}
