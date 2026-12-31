// Backend algorithm interfaces.
// OWNER-RESERVED (INFINITY Design Document v0.4 §1.2, §27.2, §33.15, §33.16,
// and §46 items 1-5): the project owner selects the instruction-selection and
// register-allocation algorithms. This file defines ONLY the interfaces and
// their correctness contracts, exactly as the design document prescribes
// ("This document defines their interfaces and correctness contracts, not
// their internal algorithms"). The AI contribution implements neither
// algorithm and never marks these interfaces implemented.
#pragma once

#include <memory>

#include "compiler/abi/abi.hpp"
#include "compiler/diagnostics/diagnostics.hpp"
#include "compiler/ir/common/type_table.hpp"
#include "compiler/ir/lir/lir.hpp"
#include "compiler/ir/mir/mir.hpp"

namespace infinity::codegen {

// §33.16 Instruction-selection interface (algorithm deliberately open).
//
// Input contract:
//  - `input` is a VERIFIED target-independent MIR function after
//    target/ABI lowering for the selected target.
//  - `signature` is the ABISignature shared by caller and callee.
//  - `machine` is the selected target description; host features are not
//    implied.
//
// Output contract:
//  - Every MIR operation is implemented by selected machine instructions,
//    documented pseudos with a later expansion stage, or a diagnosed
//    unsupported-target diagnostic.
//  - All selected operands satisfy target constraints.
//  - Control flow and memory width/alignment/volatility/atomicity match MIR.
//  - Source/debug provenance is retained.
//  - No register-allocation assumptions beyond explicit machine constraints.
//  - The pre-RA LIR verifier passes on the result.
class InstructionSelector {
public:
    virtual ~InstructionSelector() = default;
    virtual std::unique_ptr<ir::lir::LModule> select(
                                                const ir::mir::MModule& input,
                                                const semantic::AnalysisResult&,
                                                ir::TypeTable&,
                                                const target::TargetMachine&,
                                                diag::DiagnosticEngine&) = 0;
};

// §33.15 Register-allocation interface (algorithm deliberately open).
//
// Input contract: a verified pre-RA machine function and target register
// model.
//
// Output contract:
//  - Every virtual register receives a legal physical register or a legal
//    spill/reload rewrite.
//  - Fixed-register, tied-operand, and early-clobber constraints are
//    satisfied.
//  - No value survives a call in a caller-clobbered register unspilled.
//  - Callee-saved modifications are recorded.
//  - Spill slots have valid size/alignment.
//  - The post-RA LIR verifier passes on the result.
class RegisterAllocator {
public:
    virtual ~RegisterAllocator() = default;
    virtual std::unique_ptr<ir::lir::LModule> allocate(
                                                const ir::lir::LModule& preRA,
                                                   const target::TargetMachine&,
                                                   diag::DiagnosticEngine&) = 0;
};

}  // namespace infinity::codegen
