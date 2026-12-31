// MIR: SSA CFG Medium IR with block-parameter SSA.
// Contract basis: INFINITY Design Document v0.4 §8.1/§32 (stage 4). MIR uses
// block-parameter SSA, NOT separate phi instructions: each basic block has an
// ordered list of block parameters and each predecessor edge supplies one
// argument per parameter (§32.2). A printer may use phi-like notation but the
// canonical data model is block arguments. Terminators per §32.5 (v0.1 uses
// br, condbr, return, unreachable). Arithmetic opcodes carry explicit
// overflow semantics (§32.7): integral arithmetic uses wrapping
// operations, spelled `add.wrap` in dumps (§32.15 style); float
// arithmetic has no wraparound precondition and uses the plain forms
// (`add`; §32.7). Invariants: §32.14.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "compiler/diagnostics/diagnostics.hpp"
#include "compiler/ir/common/ids.hpp"
#include "compiler/ir/common/type_table.hpp"
#include "compiler/ir/son/son.hpp"
#include "compiler/source/source_manager.hpp"

namespace infinity::ir::mir {

enum class MOpcode : std::uint16_t {
    Const,
    Param,          // entry block parameter origin marker (§32.3)
    GlobalRef,
    // Scalar float arithmetic, non-wrapping (§32.7: opcodes must state
    // exact semantics; float arithmetic has no wraparound precondition,
    // so the wrap vocabulary never applies): dump names are add, sub,
    // mul, neg. Integral arithmetic keeps the wrapping forms below, as
    // pinned by the goldens. Additive contract change (Design §28.5
    // precedent).
    Add, Sub, Mul, Neg,
    // Scalar arithmetic, wrapping (§32.7): names render as add.wrap, etc.
    AddWrap, SubWrap, MulWrap,
    Div, Rem,       // trapping semantics recorded; golden pin
                    // 110_div_by_zero_trap + interpreter trap taxonomy
                    // (E6001 InterpRuntimeTrap)
    BitAnd, BitOr, BitXor, ShlWrap, ShrWrap,
    NegWrap, Not, BitNot,
    Cmp,
    Cast,
    PtrAddByte,     // §32.9: byte-offset pointer arithmetic (element scaling
                    // was resolved before MIR)
    PtrDiff,
    PtrToInt, IntToPtr,  // §32.9 pointer/integer conversion
    FnAddr,         // v0.3: address of a named function as a value (§16.10).
                    // callee is set; the result type is the function-pointer
                    // type. Constant-like pure value (code identity).
    // Memory (§32.8: access type, size, alignment recorded)
    Alloca,
    Load, Store,
    // Calls (§32.10: ABI-neutral, source-level callee + semantic args). A
    // direct call sets callee; an indirect call through a function-pointer
    // value (v0.3, §16.10) leaves callee Invalid and passes the target
    // value as operands[0].
    Call,
};

enum class CmpKind : std::uint8_t { Eq, Ne, Lt, Le, Gt, Ge };

struct MInstr {
    MOpcode opcode{MOpcode::Const};
    ir::ValueId result{ir::ValueId::Invalid};  // single result per §32.6
    std::vector<ir::ValueId> operands;
    ir::TypeId type{ir::TypeId::Invalid};      // operand/result semantic type
    std::int64_t intImm{0};
    double floatImm{0.0};
    CmpKind cmpKind{CmpKind::Eq};
    std::uint8_t castConvKind{0};   // semantic::ConvKind carried over (§29.7)
    ir::FunctionId callee{ir::FunctionId::Invalid};
    ir::SymbolId symbol{ir::SymbolId::Invalid};
    std::uint32_t accessSize{0};    // memory op byte size (§32.8)
    std::uint32_t accessAlign{0};    // memory op alignment (§32.8)
    source::SourceSpan span{};
};

enum class TermKind : std::uint8_t { Br, CondBr, Return, Unreachable };

// Terminator with block arguments (§32.4): every successor edge supplies
// exactly the destination block's parameter count.
struct MTerm {
    TermKind kind{TermKind::Return};
    ir::ValueId cond{ir::ValueId::Invalid};   // CondBr condition
    std::vector<std::pair<ir::BlockId, std::vector<ir::ValueId>>> targets;
    std::vector<ir::ValueId> returnValues;
    source::SourceSpan span{};
};

struct MBlock {
    ir::BlockId id{ir::BlockId::Invalid};
    std::vector<std::pair<ir::ValueId, ir::TypeId>> params;  // block params
    std::vector<MInstr> instrs;                              // pre-terminator
    MTerm term;
};

struct MFunction {
    ir::FunctionId function{ir::FunctionId::Invalid};
    std::string name;
    std::vector<ir::TypeId> paramTypes;
    ir::TypeId returnType{ir::TypeId::Invalid};
    std::vector<MBlock> blocks;  // block 0 is the entry (§32.3)
    source::SourceSpan span{};
};

struct MModule {
    std::vector<MFunction> functions;
    std::vector<std::pair<ir::SymbolId, ir::TypeId>> globals;
    // v0.2 string-literal data backing the synthesized const-global
    // symbols; same content and order as the SoN module's stringData.
    std::vector<std::pair<ir::SymbolId, std::string>> stringData;
};

// SoN -> MIR lowering (§27.6: materialize the explicit CFG and schedule
// graph operations into legal basic blocks, respecting all data, control,
// and effect dependencies). No scheduling-algorithm prescription applies;
// any legal schedule satisfying the dependencies is conformant.
[[nodiscard]] std::unique_ptr<MModule> lowerToMIR(const son::SoNModule&,
                                                 const semantic::AnalysisResult&,
                                                 ir::TypeTable&,
                                                 diag::DiagnosticEngine&);

// Deterministic textual dump (§28.6) exactly in the §32.15 style:
//   func @name(i32 %value, bool %flag) -> i32 {
//   entry:
//       condbr %flag, then, else
//   then:
//       %twice = i32.mul.wrap %value, 2
//       br merge(%twice)
//   merge(%selected: i32):
//       return %selected
//   }
[[nodiscard]] std::string dump(const MModule&, const ir::TypeTable&);

// Verifier (§28.5, §32.14): single SSA definition per value; every use is
// dominated by its definition (block params count as definitions at their
// block entry; edge arguments are dominated by the source block's defs);
// every block terminates exactly once; branch targets exist and supply the
// required block-argument count and compatible types; CFG pred/succ relation
// is consistent; every memory instruction records size/alignment; calls have
// valid signatures; no physical registers or machine opcodes present.
[[nodiscard]] logical::VerificationResult verify(const MModule&,
                                                 const ir::TypeTable&,
                                                 const semantic::AnalysisResult&);

[[nodiscard]] logical::VerificationResult verifyPassTransition(const son::SoNModule& input,
                                                               const MModule& output);

}  // namespace infinity::ir::mir
