// ABI architecture: profile identity and ABI signature records.
// Contract basis: INFINITY Design Document v0.4 §35. The three layers are
// the source function type, the selected call convention, and the platform
// ABI; ABI lowering connects them (§35.1). The v0.1 subset uses the
// `infinity` convention on the x86_64-sysv-elf reference profile; all
// arguments are scalars, so classification per §35.5 is DirectScalar with
// the SysV argument-register sequence of §35.14. ABISignature is the single
// source of truth for caller and callee lowering (§35.6).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "compiler/ir/common/ids.hpp"
#include "compiler/ir/common/type_table.hpp"

namespace infinity::abi {

enum class PieceLocationKind : std::uint8_t {
    GPReg,   // index into the profile's GP argument-register sequence
    FPReg,   // index into the profile's FP argument-register sequence
    Stack,   // byte offset in the outgoing argument area
    RetReg,  // designated result register
};

struct ABIPiece {
    PieceLocationKind kind{PieceLocationKind::GPReg};
    std::uint32_t index{0};        // register index or stack byte offset
    ir::TypeId sourceType{ir::TypeId::Invalid};
};

struct ABISignature {
    ir::FunctionId function{ir::FunctionId::Invalid};
    std::string convention{"infinity"};
    std::string profile{"x86_64-sysv-elf"};
    std::vector<ABIPiece> params;
    ABIPiece result;                 // RetReg for scalar results
    bool hasResult{false};
    std::uint32_t outgoingArgAreaBytes{0};  // §35.7 stack area
};

// Classifies one source-level function signature against the reference
// profile (§35.5): DirectScalar placement using the GP sequence, FP sequence
// for f32/f64, stack fallback with 8-byte alignment after register
// exhaustion (§35.7 internal rule), scalar result in the result register.
[[nodiscard]] ABISignature classify(ir::FunctionId, const std::string& name,
                                    const std::vector<ir::TypeId>& params,
                                    ir::TypeId result, ir::TypeTable&,
                                    const struct target::TargetMachine&);

}  // namespace infinity::abi
