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

// Forward declaration: ABI classification takes the target machine by
// reference only; the full target description lives in target_model.hpp.
namespace infinity::target {
struct TargetMachine;
}  // namespace infinity::target

namespace infinity::abi {

// §35.5 abstract argument/result classes (exact design names).
enum class ArgClass : std::uint8_t {
    DirectScalar,              // one scalar ABI piece
    DirectPieces,              // multiple register-sized pieces
    HomogeneousFloatAggregate, // homogeneous floating-point aggregate
    IndirectByReference,       // pointer to caller-provided storage
    StackValue,                // copied to the stack per the profile
    Coerced,                   // repacked into ABI scalar pieces
    SRet,                      // hidden return storage pointer
};

// ABI-side compound descriptor. The v0.1 semantic type table has no
// composite types (docs/decisions.md), so aggregate classification (§35.5)
// receives the target-computed member layout (§34.3 field offsets) as an
// explicit descriptor; sourceType of compound pieces refers to member types.
struct AggregateMember {
    ir::TypeId type{ir::TypeId::Invalid};
    std::uint32_t offset{0};
    std::uint32_t size{0};
};
struct AggregateDesc {
    std::uint32_t sizeBytes{0};
    std::uint32_t alignBytes{0};
    std::vector<AggregateMember> members;
};
// One source-level argument/result for the full classifier: a scalar
// semantic type or a compound descriptor.
struct ABIDesc {
    ir::TypeId scalar{ir::TypeId::Invalid};
    AggregateDesc compound;
    bool isCompound{false};
};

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

// §35.6 per-parameter coercion/expansion/indirection record with the
// lowered ABI pieces of that parameter.
struct ABIParamRecord {
    ArgClass argClass{ArgClass::DirectScalar};
    ir::TypeId sourceType{ir::TypeId::Invalid};  // Invalid for compounds
    std::vector<ABIPiece> pieces;  // register or stack assignment per piece
    bool hidden{false};           // sret / closure-context hidden parameter
};

// §35.6 full ABI-lowered signature: single source of truth for caller and
// callee lowering, including hidden parameters and sret results.
struct ABILoweredSignature {
    ir::FunctionId function{ir::FunctionId::Invalid};
    std::string convention{"infinity"};
    std::string profile{"x86_64-sysv-elf"};
    std::vector<ABIParamRecord> params;
    ABIParamRecord result;
    bool hasResult{false};
    ArgClass resultClass{ArgClass::DirectScalar};
    bool hasSret{false};  // hidden sret pointer is params[0] when true
    std::uint32_t outgoingArgAreaBytes{0};
};

// Verification result of the ABI-lowering checks (§35.15 step 10).
struct ABICompat {
    bool ok{false};
    std::string reason;
};

// Full classifier (§35.5): scalars per bank, compounds per the profile's
// eight-byte class system (§35.14), register exhaustion reverting one whole
// aggregate to the stack (§35.4 rule 5 default: no partial assignment),
// indirect-by-reference for >16-byte compounds, and sret insertion for
// non-directly-returnable results (§35.4 rule 8).
[[nodiscard]] ABILoweredSignature classifyLowered(ir::FunctionId,
                                                  const std::string& name,
                                                  const std::vector<ABIDesc>& params,
                                                  const ABIDesc& result,
                                                  ir::TypeTable&,
                                                  const struct target::TargetMachine&);

// §35.15 ABI-lowering verifier, signature side: hidden parameters in the
// correct position, stack offsets aligned and non-overlapping, every
// argument piece assigned exactly once, result pieces well-formed.
[[nodiscard]] ABICompat verifyLoweredSignature(const ABILoweredSignature&,
                                               const struct target::TargetMachine&);

// §35.15 step 10: caller and callee agree on the same lowered signature.
[[nodiscard]] ABICompat verifyAgreement(const ABILoweredSignature& caller,
                                        const ABILoweredSignature& callee);

// Classifies one source-level function signature against the reference
// profile (§35.5): DirectScalar placement using the GP sequence, FP sequence
// for f32/f64, stack fallback with 8-byte alignment after register
// exhaustion (§35.7 internal rule), scalar result in the result register.
[[nodiscard]] ABISignature classify(ir::FunctionId, const std::string& name,
                                    const std::vector<ir::TypeId>& params,
                                    ir::TypeId result, ir::TypeTable&,
                                    const struct target::TargetMachine&);

}  // namespace infinity::abi
