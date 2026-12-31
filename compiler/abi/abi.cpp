// ABI classification and verification, x86_64-sysv-elf reference profile.
// Contract basis: INFINITY Design Document v0.4 §35 (ABI architecture):
// §35.4 (native `infinity` convention baseline rules), §35.5 (aggregate
// classification classes), §35.6 (the ABI signature record as the single
// source of truth for caller and callee lowering), §35.7 (stack argument
// layout), §35.14 (System V AMD64 profile facts: GP argument sequence
// rdi/rsi/rdx/rcx/r8/r9, FP argument bank xmm0-xmm7, integer result rax,
// SSE result xmm0, eight-byte aggregate classification, 16-byte call
// boundary, 8-byte minimum stack-argument alignment), §35.15 (signature-side
// verifier and the ten-step lowering pass, step 10 = caller/callee
// agreement). IC23-PX §12 (no UB; explicit ownership), §15.2 (naming).
//
// v0.1 subset and the encoding conventions implemented in this file:
//
//   - classify() is the driver path over the all-scalar v0.1 type table
//     (docs/decisions.md): every parameter is DirectScalar — f32/f64 take
//     the FP argument-register sequence, every other scalar the GP sequence
//     (§35.4 rules 1-2) — with an 8-byte-aligned stack fallback after
//     register exhaustion (§35.7 internal rule: minStackArgAlign) and the
//     scalar result in the designated result register (§35.4 rule 6).
//
//   - classifyLowered() is the full §35.5 classifier over scalar-or-compound
//     ABIDesc inputs. Compound layout facts come from the
//     ABIDesc::AggregateDesc member descriptors (the v0.1 semantic type
//     table has no composite types, docs/decisions.md), so the target layout
//     service is not consulted here.
//
//   - Compound classification per the §35.14 eight-byte class system: each
//     eight-byte window of a compound of at most 16 bytes is INTEGER when
//     any integer-class member overlaps it (psABI class merge: INTEGER wins
//     over SSE) and SSE when every overlapping member is a float. INTEGER
//     windows take GP sequence slots; SSE windows take FP sequence slots.
//     Register exhaustion reverts the WHOLE aggregate to the stack (§35.4
//     rule 5 default: no partial assignment) as StackValue; compounds
//     larger than 16 bytes are IndirectByReference (one pointer-class value
//     on the GP sequence, or a stack slot after exhaustion). Compounds whose
//     members are all floats keep the §35.5 HomogeneousFloatAggregate class.
//
//   - Results (§35.4 rules 6-8): a scalar result is DirectScalar in the
//     designated result register — one RetReg piece, index 0; the piece's
//     source type selects rax (integer/bool/pointer) or xmm0 (f32/f64). A
//     compound result of at most 16 bytes returns in the two eight-byte
//     result slots: INTEGER windows as RetReg pieces with index 0/1
//     (rax/rdx) and SSE windows as FPReg pieces with index 0/1 (xmm0/xmm1,
//     the first two registers of the FP sequence, which the profile also
//     uses as its SSE result registers). Every other result returns through
//     a hidden sret pointer (§35.4 rule 8): hasSret = true, the result
//     record is ArgClass::SRet with no pieces, and the hidden pointer is
//     params[0] — a DirectScalar pointer piece on the first GP argument
//     register (rdi), flagged hidden.
//
//   - Stack pieces encode one eight-byte slot each (LP64 stack slots,
//     §35.7): a scalar occupies its size rounded up to one slot, and a
//     reverted aggregate occupies ceil(size/8) consecutive slots starting
//     at an offset aligned to the greater of its ABI alignment and
//     machine.minStackArgAlign(). outgoingArgAreaBytes is the running end
//     of that area (8-byte slots, alignment padding included).
//
//   - verifyLoweredSignature() implements the §35.15 signature-side checks
//     and verifyAgreement() implements §35.15 step 10. Both collect every
//     cheaply checkable reason into one ABICompat::reason (findings joined
//     with "; ") instead of stopping at the first failure; there is no
//     diagnostics-engine dependency in this contract — the results
//     themselves carry the failure reasons (verification-result pattern of
//     the LogicalIR verifier, §28.5).
//
//   - v0.3 (Design §16.8/§16.10, PROPOSED; recorded in docs/decisions.md):
//     distinct inputs classify by their UNWRAPPED representation — the
//     INTEGER/SSE class and the storage size of the repr — while the piece's
//     sourceType keeps the source-level type for provenance. Function-pointer
//     types are Pointer-kind values and classify exactly like any other
//     pointer (§35.9: a plain code address on the GP bank). The §35.5
//     classifier scope is unchanged: no by-value aggregates — a distinct
//     over an aggregate is an aggregate for ABI purposes and is rejected
//     upstream by the same diagnostics its representation would trigger.
//
// Determinism: every loop iterates in index order only and no unordered
// container participates in any output-affecting path (§28.6 determinism).
#include "compiler/abi/abi.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "compiler/target/target_model.hpp"

namespace infinity::abi {
namespace {

using ir::FunctionId;
using ir::TypeId;
using ir::TypeTable;
using target::TargetMachine;

constexpr std::uint32_t raw(FunctionId id) noexcept {
    return static_cast<std::uint32_t>(id);
}

// The eight-byte classification unit of §35.14 — also the LP64 stack slot.
constexpr std::uint32_t kEightBytes = 8;
// Compounds above this size pass IndirectByReference (§35.4 rule 4; §35.14
// two-eight-byte register window). Pinned here as a profile fact: the
// TargetMachine contract exposes no query for it (see also the two result
// slots below); it is data of the x86_64-sysv-elf profile, not host data.
constexpr std::uint32_t kAggregateRegisterBytes = 16;
// Two eight-byte result slots (rax/rdx, xmm0/xmm1) for directly returned
// compounds (§35.4 rule 7, §35.14).
constexpr std::uint32_t kResultRegisterSlots = 2;

// Slot rounding (§35.7 internal rule; alignment 0 would be a target-model
// inconsistency and is treated as "no alignment").
std::uint32_t roundUp(std::uint32_t value, std::uint32_t align) {
    if (align == 0) {
        return value;
    }
    return ((value + align - 1) / align) * align;
}

// Fixed-spelling names for verifier reasons (§35.5/abi.hpp class names).
const char* argClassName(ArgClass klass) noexcept {
    switch (klass) {
        case ArgClass::DirectScalar: return "DirectScalar";
        case ArgClass::DirectPieces: return "DirectPieces";
        case ArgClass::HomogeneousFloatAggregate: return "HomogeneousFloatAggregate";
        case ArgClass::IndirectByReference: return "IndirectByReference";
        case ArgClass::StackValue: return "StackValue";
        case ArgClass::Coerced: return "Coerced";
        case ArgClass::SRet: return "SRet";
    }
    return "unknown";
}

const char* pieceKindName(PieceLocationKind kind) noexcept {
    switch (kind) {
        case PieceLocationKind::GPReg: return "GPReg";
        case PieceLocationKind::FPReg: return "FPReg";
        case PieceLocationKind::Stack: return "Stack";
        case PieceLocationKind::RetReg: return "RetReg";
    }
    return "unknown";
}

// Bank selection (§35.4 rules 1-2): f32/f64 scalars — and only they — take
// the FP argument bank; every other scalar of the subset (integer, bool,
// pointer, size) takes the GP bank. Selection requires the interned record
// (type_table.hpp contract), so the classifiers call types.isFloat rather
// than inspecting the bare TypeId.

// v0.3 §16.8: a distinct input classifies by its unwrapped representation
// (§35.5: classification is a deterministic function of the source type's
// representation). The ABI piece's sourceType keeps the source-level type
// for provenance; only the class/size decisions run on the repr.
TypeId reprOf(const TypeTable& types, TypeId type) {
    return types.isDistinct(type) ? types.unwrapDistinct(type) : type;
}

// Scalar storage size under the profile's LP64 data model (§34.3): pointers
// use pointerSize (function pointers included: a fn-ptr value is a
// Pointer-kind code address, §35.9), distinct scalars size as their repr,
// and primitives sizeOfScalar(prim). Used for stack-slot sizes.
std::uint32_t scalarSizeBytes(const TargetMachine& machine, const TypeTable& types,
                              TypeId type) {
    const ir::TypeRecord& record = types.info(reprOf(types, type));
    if (record.kind == ir::TypeKind::Pointer) {
        return machine.pointerSize;
    }
    return machine.sizeOfScalar(record.prim);
}

// §35.14 class system, reduced to the two classes the v0.1 scalar subset
// can produce in an eight-byte window: INTEGER and SSE.
enum class EightByteClass : std::uint8_t { Integer, SSE };

// Number of eight-byte windows a compound's size covers.
std::uint32_t aggregateWindowCount(const AggregateDesc& agg) {
    return (agg.sizeBytes / kEightBytes) +
           (agg.sizeBytes % kEightBytes == 0 ? 0u : 1u);
}

// Class of one eight-byte window (§35.14): INTEGER if any integer-class
// member overlaps the window (psABI merge rule: INTEGER wins over SSE),
// else SSE if any float member overlaps it, else INTEGER (a padding-only
// window has no SSE content; the v0.1 layout descriptors do not produce
// one, the defensive class is the register-passable one).
EightByteClass windowClass(const AggregateDesc& agg, const TypeTable& types,
                           std::uint32_t window) {
    const std::uint32_t base = window * kEightBytes;
    bool anyFloat = false;
    for (const AggregateMember& member : agg.members) {
        const bool overlaps =
            member.offset < base + kEightBytes && member.offset + member.size > base;
        if (!overlaps) {
            continue;
        }
        // v0.3 §16.8: the eight-byte class of a distinct member is the class
        // of its unwrapped representation.
        if (!types.isFloat(reprOf(types, member.type))) {
            return EightByteClass::Integer;
        }
        anyFloat = true;
    }
    return anyFloat ? EightByteClass::SSE : EightByteClass::Integer;
}

// Homogeneous float aggregate (§35.5): every member is a float scalar —
// distinct members by their unwrapped representation (§16.8).
bool allMembersFloat(const AggregateDesc& agg, const TypeTable& types) {
    if (agg.members.empty()) {
        return false;
    }
    for (const AggregateMember& member : agg.members) {
        if (!types.isFloat(reprOf(types, member.type))) {
            return false;
        }
    }
    return true;
}

// Source type of the piece for one eight-byte window: the first member
// overlapping the window (the ABIDesc contract carries member types; there
// is no compound TypeId). Pure-padding windows carry the Invalid id.
TypeId firstMemberInWindow(const AggregateDesc& agg, std::uint32_t base) {
    for (const AggregateMember& member : agg.members) {
        if (member.offset < base + kEightBytes && member.offset + member.size > base) {
            return member.type;
        }
    }
    return TypeId::Invalid;
}

// Argument-bank allocation state: the next unclaimed register of each
// argument sequence and the next free byte of the outgoing argument area
// (§35.7). Register sequences are consumed independently per bank (§35.14);
// stack-passed values consume no registers.
struct BankState {
    std::uint32_t nextGp{0};
    std::uint32_t nextFp{0};
    std::uint32_t stackOffset{0};
};

// Placement of one argument value in its bank with the §35.7 stack fallback:
// the next unclaimed register of the FP or GP argument sequence, or an
// 8-byte-aligned stack slot whose width is the value's size rounded up to a
// whole slot (LP64 stack slots). `sourceType` is Invalid for synthesized
// pointer values (sret/indirect) that have no source-level type.
ABIPiece placeArgumentValue(const TargetMachine& machine, bool floatBank,
                            std::uint32_t sizeBytes, TypeId sourceType,
                            BankState& state) {
    ABIPiece piece;
    piece.sourceType = sourceType;
    if (floatBank) {
        if (state.nextFp < static_cast<std::uint32_t>(machine.fpArgRegs.size())) {
            piece.kind = PieceLocationKind::FPReg;
            piece.index = state.nextFp;
            ++state.nextFp;
            return piece;
        }
    } else if (state.nextGp < static_cast<std::uint32_t>(machine.gpArgRegs.size())) {
        piece.kind = PieceLocationKind::GPReg;
        piece.index = state.nextGp;
        ++state.nextGp;
        return piece;
    }
    piece.kind = PieceLocationKind::Stack;
    piece.index = roundUp(state.stackOffset, machine.minStackArgAlign());
    state.stackOffset = piece.index +
                        roundUp(sizeBytes, machine.minStackArgAlign());
    return piece;
}

// Whole-aggregate stack fallback (§35.4 rule 5 default: no partial
// assignment): one Stack piece per eight-byte slot — the encoding the §35.15
// verifier checks — starting at an offset aligned to the greater of the
// aggregate's ABI alignment and the minimum stack-argument alignment
// (§35.7 internal rule).
std::vector<ABIPiece> stackPiecesForAggregate(const TargetMachine& machine,
                                               const AggregateDesc& agg,
                                               BankState& state) {
    std::vector<ABIPiece> pieces;
    const std::uint32_t minAlign = machine.minStackArgAlign();
    const std::uint32_t align = agg.alignBytes > minAlign ? agg.alignBytes : minAlign;
    const std::uint32_t base = roundUp(state.stackOffset, align);
    const std::uint32_t slots = agg.sizeBytes / kEightBytes +
                                (agg.sizeBytes % kEightBytes == 0 ? 0u : 1u);
    pieces.reserve(slots);
    for (std::uint32_t slot = 0; slot < slots; ++slot) {
        ABIPiece piece;
        piece.kind = PieceLocationKind::Stack;
        piece.index = base + slot * kEightBytes;
        piece.sourceType = firstMemberInWindow(agg, slot * kEightBytes);
        pieces.push_back(piece);
    }
    state.stackOffset = base + slots * kEightBytes;
    return pieces;
}

// Classification of one source-level parameter (§35.5): a scalar per bank
// with stack fallback; a compound per the eight-byte class system with
// whole-aggregate revert on register exhaustion and indirect passing for
// >16-byte compounds (§35.4 rules 4-5, §35.14).
ABIParamRecord classifyParamRecord(const TargetMachine& machine, const TypeTable& types,
                                   const ABIDesc& param, BankState& state) {
    ABIParamRecord record;
    if (!param.isCompound) {
        // v0.3 §16.8: bank and size decisions run on the unwrapped repr; the
        // record's sourceType keeps the source-level (possibly distinct) type.
        record.argClass = ArgClass::DirectScalar;
        record.sourceType = param.scalar;
        record.pieces.push_back(placeArgumentValue(
            machine, types.isFloat(reprOf(types, param.scalar)),
            scalarSizeBytes(machine, types, param.scalar), param.scalar, state));
        return record;
    }
    const AggregateDesc& agg = param.compound;
    if (agg.sizeBytes > kAggregateRegisterBytes) {
        // §35.4 rule 4: the caller passes a pointer to caller-provided
        // storage; the pointer is itself one integer-class value.
        record.argClass = ArgClass::IndirectByReference;
        record.pieces.push_back(placeArgumentValue(machine, false, machine.pointerSize,
                                                   TypeId::Invalid, state));
        return record;
    }
    // Count the register demand per bank before assigning anything, so that
    // exhaustion reverts the whole aggregate and consumes no registers
    // (§35.4 rule 5 default: no partial assignment).
    const std::uint32_t windows = aggregateWindowCount(agg);
    std::vector<EightByteClass> classes;
    classes.reserve(windows);
    std::uint32_t gpDemand = 0;
    std::uint32_t fpDemand = 0;
    for (std::uint32_t window = 0; window < windows; ++window) {
        const EightByteClass cls = windowClass(agg, types, window);
        classes.push_back(cls);
        if (cls == EightByteClass::Integer) {
            ++gpDemand;
        } else {
            ++fpDemand;
        }
    }
    if (state.nextGp + gpDemand > static_cast<std::uint32_t>(machine.gpArgRegs.size()) ||
        state.nextFp + fpDemand > static_cast<std::uint32_t>(machine.fpArgRegs.size())) {
        record.argClass = ArgClass::StackValue;
        record.pieces = stackPiecesForAggregate(machine, agg, state);
        return record;
    }
    record.argClass =
        allMembersFloat(agg, types) ? ArgClass::HomogeneousFloatAggregate
                                     : ArgClass::DirectPieces;
    const std::uint32_t count = static_cast<std::uint32_t>(classes.size());
    record.pieces.reserve(classes.size());
    for (std::uint32_t window = 0; window < count; ++window) {
        ABIPiece piece;
        piece.sourceType = firstMemberInWindow(agg, window * kEightBytes);
        if (classes[window] == EightByteClass::Integer) {
            piece.kind = PieceLocationKind::GPReg;
            piece.index = state.nextGp;
            ++state.nextGp;
        } else {
            piece.kind = PieceLocationKind::FPReg;
            piece.index = state.nextFp;
            ++state.nextFp;
        }
        record.pieces.push_back(piece);
    }
    return record;
}

// Result classification (§35.4 rules 6-8, §35.5). Result registers are
// separate from the argument sequences, so planning the result first (also
// deciding sret insertion) never disturbs parameter bank state; the hidden
// sret pointer alone consumes a GP argument slot (see classifyLowered).
struct ResultPlan {
    bool hasResult{false};
    bool hasSret{false};
    ABIParamRecord record;
};

ResultPlan planResult(const TypeTable& types, const ABIDesc& result) {
    ResultPlan plan;
    if (!result.isCompound) {
        if (types.isVoid(result.scalar)) {
            return plan;  // void: no result value (hasResult = false)
        }
        plan.hasResult = true;
        plan.record.argClass = ArgClass::DirectScalar;
        plan.record.sourceType = result.scalar;
        ABIPiece piece;
        piece.kind = PieceLocationKind::RetReg;
        piece.index = 0;
        piece.sourceType = result.scalar;
        plan.record.pieces.push_back(piece);
        return plan;
    }
    const AggregateDesc& agg = result.compound;
    if (agg.sizeBytes > kAggregateRegisterBytes ||
        aggregateWindowCount(agg) > kResultRegisterSlots) {
        // §35.4 rule 8: not directly returnable — hidden sret pointer
        // (inserted as params[0] by classifyLowered); the value is written
        // through that pointer, so the result record carries no pieces.
        plan.hasResult = true;
        plan.hasSret = true;
        plan.record.argClass = ArgClass::SRet;
        return plan;
    }
    plan.hasResult = true;
    plan.record.argClass =
        allMembersFloat(agg, types) ? ArgClass::HomogeneousFloatAggregate
                                    : ArgClass::DirectPieces;
    const std::uint32_t windows = aggregateWindowCount(agg);
    plan.record.pieces.reserve(windows);
    // Result slots are assigned per class, in window order (psABI §35.14):
    // INTEGER windows take the integer result registers rax, rdx and SSE
    // windows the SSE result registers xmm0, xmm1 — a {i64, f64} result
    // returns in rax + xmm0, not rax + xmm1.
    std::uint32_t intSlot = 0;
    std::uint32_t fpSlot = 0;
    for (std::uint32_t window = 0; window < windows; ++window) {
        ABIPiece piece;
        piece.sourceType = firstMemberInWindow(agg, window * kEightBytes);
        if (windowClass(agg, types, window) == EightByteClass::Integer) {
            piece.kind = PieceLocationKind::RetReg;
            piece.index = intSlot;
            ++intSlot;
        } else {
            piece.kind = PieceLocationKind::FPReg;
            piece.index = fpSlot;
            ++fpSlot;
        }
        plan.record.pieces.push_back(piece);
    }
    return plan;
}

// One finding per register index used by more than one piece (§35.15
// exactly-once rule). Deterministic first-occurrence order; the sequences
// are short, so a linear scan is fine and stays allocation-light.
void reportDuplicateRegisters(const std::vector<std::uint32_t>& used, const char* bank,
                              std::vector<std::string>& findings) {
    for (std::size_t i = 0; i < used.size(); ++i) {
        bool seenEarlier = false;
        for (std::size_t j = 0; j < i; ++j) {
            if (used[j] == used[i]) {
                seenEarlier = true;
                break;
            }
        }
        if (seenEarlier) {
            continue;  // reported at the index's first occurrence
        }
        std::size_t uses = 0;
        for (const std::uint32_t index : used) {
            if (index == used[i]) {
                ++uses;
            }
        }
        if (uses > 1) {
            findings.push_back(std::string(bank) + " argument register " +
                               std::to_string(used[i]) + " is assigned to " +
                               std::to_string(uses) + " pieces");
        }
    }
}

// Verification-result pattern (§28.5, as in the LogicalIR verifier): all
// findings join into one human-readable reason.
ABICompat joinFindings(const std::vector<std::string>& findings) {
    if (findings.empty()) {
        return ABICompat{true, ""};
    }
    std::string reason;
    for (std::size_t i = 0; i < findings.size(); ++i) {
        if (i != 0) {
            reason += "; ";
        }
        reason += findings[i];
    }
    return ABICompat{false, reason};
}

}  // namespace

ABILoweredSignature classifyLowered(FunctionId function,
                                     [[maybe_unused]] const std::string& name,
                                     const std::vector<ABIDesc>& params,
                                     const ABIDesc& result, TypeTable& types,
                                     const TargetMachine& machine) {
    // Full §35.5 classifier over scalar-or-compound descriptors; see the
    // file header for the exact placement rules. The `name` parameter is
    // diagnostics symmetry with the source-level signature records only:
    // ABILoweredSignature carries no name field (§35.6), so it is
    // intentionally unused here — nothing is invented for it.

    ABILoweredSignature signature;
    signature.function = function;
    signature.convention = "infinity";        // §35.4 native convention
    signature.profile = machine.abiProfile;   // §35.2 profile identity

    BankState state;

    // The result is classified first: it decides sret insertion (§35.4 rule
    // 8), whose hidden pointer is params[0] and consumes the first GP
    // argument register before any source parameter (§35.15 step 4).
    const ResultPlan plan = planResult(types, result);
    signature.hasResult = plan.hasResult;
    signature.hasSret = plan.hasSret;
    signature.resultClass = plan.record.argClass;
    signature.result = plan.record;

    signature.params.reserve(params.size() + (plan.hasSret ? 1u : 0u));
    if (plan.hasSret) {
        ABIParamRecord sret;
        sret.argClass = ArgClass::DirectScalar;
        sret.hidden = true;
        ABIPiece piece;
        piece.kind = PieceLocationKind::GPReg;  // first GP register (rdi)
        piece.index = state.nextGp;
        piece.sourceType = TypeId::Invalid;     // synthesized pointer: no source type
        sret.pieces.push_back(piece);
        ++state.nextGp;  // the sret pointer occupies the first GP slot
        signature.params.push_back(sret);
    }

    for (const ABIDesc& param : params) {
        signature.params.push_back(classifyParamRecord(machine, types, param, state));
    }

    // §35.7 outgoing area: the stack bytes consumed by stack-assigned
    // pieces (8-byte slots; alignment padding included).
    signature.outgoingArgAreaBytes = state.stackOffset;
    return signature;
}

ABICompat verifyLoweredSignature(const ABILoweredSignature& signature,
                                 const TargetMachine& machine) {
    // §35.15 signature-side verifier: (1) hidden parameters sit in position
    // 0 exactly when hasSret is set; (2) stack offsets are aligned and
    // non-overlapping and the outgoing area matches them; (3) every
    // argument piece is assigned exactly once; (4) result pieces are
    // well-formed; (5) register indices stay within the profile's banks.
    // All cheaply checkable reasons are collected, joined with "; ".
    std::vector<std::string> findings;
    const std::uint32_t minAlign = machine.minStackArgAlign();
    const std::uint32_t gpCount = static_cast<std::uint32_t>(machine.gpArgRegs.size());
    const std::uint32_t fpCount = static_cast<std::uint32_t>(machine.fpArgRegs.size());

    // (1) Hidden (sret) parameter position.
    if (signature.hasSret) {
        if (signature.params.empty()) {
            findings.push_back(
                "hasSret is set but the signature has no parameter 0 to "
                "carry the hidden sret pointer");
        } else if (!signature.params[0].hidden) {
            findings.push_back("hasSret is set but parameter 0 is not hidden");
        }
    } else if (!signature.params.empty() && signature.params[0].hidden) {
        findings.push_back("parameter 0 is hidden but hasSret is not set");
    }
    for (std::size_t i = 1; i < signature.params.size(); ++i) {
        if (signature.params[i].hidden) {
            findings.push_back("parameter " + std::to_string(i) +
                               " is hidden; hidden parameters must be in position 0");
        }
    }

    // (2)/(3)/(5) walk the parameters in order: piece locations, register
    // bounds and stack-offset alignment; the usage lists feed the
    // exactly-once register check and the outgoing-area check below. Stack
    // offsets are unsigned, so the non-negative half of the stack rule is
    // structural.
    std::vector<std::uint32_t> gpUsed;
    std::vector<std::uint32_t> fpUsed;
    std::vector<std::uint32_t> stackOffsets;
    for (std::size_t i = 0; i < signature.params.size(); ++i) {
        const ABIParamRecord& param = signature.params[i];
        // Class/piece consistency per the §35.5 class definitions in
        // abi.hpp: DirectScalar and IndirectByReference are exactly one
        // piece; a register-assigned aggregate is wholly in registers and a
        // StackValue wholly on the stack (§35.4 rule 5: no partial
        // assignment).
        switch (param.argClass) {
            case ArgClass::DirectScalar:
                if (param.pieces.size() != 1) {
                    findings.push_back("parameter " + std::to_string(i) +
                                       " is DirectScalar but carries " +
                                       std::to_string(param.pieces.size()) + " pieces");
                }
                break;
            case ArgClass::IndirectByReference:
                if (param.pieces.size() != 1) {
                    findings.push_back(
                        "parameter " + std::to_string(i) +
                        " is IndirectByReference but carries " +
                        std::to_string(param.pieces.size()) + " pieces");
                }
                break;
            case ArgClass::DirectPieces:
            case ArgClass::HomogeneousFloatAggregate:
                for (std::size_t j = 0; j < param.pieces.size(); ++j) {
                    if (param.pieces[j].kind == PieceLocationKind::Stack) {
                        findings.push_back(
                            "parameter " + std::to_string(i) + " is " +
                            argClassName(param.argClass) + " but piece " +
                            std::to_string(j) +
                            " is a stack piece (no partial assignment)");
                    }
                }
                break;
            case ArgClass::StackValue:
                for (std::size_t j = 0; j < param.pieces.size(); ++j) {
                    if (param.pieces[j].kind != PieceLocationKind::Stack) {
                        findings.push_back(
                            "parameter " + std::to_string(i) +
                            " is StackValue but piece " + std::to_string(j) +
                            " is " + pieceKindName(param.pieces[j].kind));
                    }
                }
                break;
            case ArgClass::Coerced:
            case ArgClass::SRet:
                break;  // not produced for parameters by this classifier
        }
        if (param.pieces.empty()) {
            findings.push_back("parameter " + std::to_string(i) + " has no ABI pieces");
        }
        for (std::size_t j = 0; j < param.pieces.size(); ++j) {
            const ABIPiece& piece = param.pieces[j];
            const std::string where = "parameter " + std::to_string(i) + " piece " +
                                      std::to_string(j);
            switch (piece.kind) {
                case PieceLocationKind::GPReg:
                    if (piece.index >= gpCount) {
                        findings.push_back(
                            where + " uses GP register index " +
                            std::to_string(piece.index) + " beyond the " +
                            std::to_string(gpCount) + "-register argument sequence");
                    }
                    gpUsed.push_back(piece.index);
                    break;
                case PieceLocationKind::FPReg:
                    if (piece.index >= fpCount) {
                        findings.push_back(
                            where + " uses FP register index " +
                            std::to_string(piece.index) + " beyond the " +
                            std::to_string(fpCount) + "-register argument sequence");
                    }
                    fpUsed.push_back(piece.index);
                    break;
                case PieceLocationKind::Stack:
                    if (piece.index % minAlign != 0) {
                        findings.push_back(
                            where + " is at stack offset " + std::to_string(piece.index) +
                            ", not aligned to " + std::to_string(minAlign) + " bytes");
                    }
                    stackOffsets.push_back(piece.index);
                    break;
                case PieceLocationKind::RetReg:
                    findings.push_back(
                        where +
                        " uses the result-register location, which is not an "
                        "argument location");
                    break;
            }
        }
    }

    // (3) Every argument register is assigned to exactly one piece.
    reportDuplicateRegisters(gpUsed, "GP", findings);
    reportDuplicateRegisters(fpUsed, "FP", findings);

    // (2) continued: stack pieces occupy one aligned slot each (the
    // encoding this classifier emits), so offsets must increase by whole
    // slots without overlap, and the outgoing area must end exactly at the
    // last piece's slot end.
    for (std::size_t k = 1; k < stackOffsets.size(); ++k) {
        if (stackOffsets[k] < stackOffsets[k - 1] + minAlign) {
            findings.push_back("stack pieces at offsets " +
                               std::to_string(stackOffsets[k - 1]) + " and " +
                               std::to_string(stackOffsets[k]) +
                               " overlap; stack slots are " +
                               std::to_string(minAlign) + " bytes");
        }
    }
    if (stackOffsets.empty()) {
        if (signature.outgoingArgAreaBytes != 0) {
            findings.push_back("outgoing argument area is " +
                               std::to_string(signature.outgoingArgAreaBytes) +
                               " bytes but no argument uses the stack");
        }
    } else {
        std::uint32_t maxOffset = stackOffsets.front();
        for (const std::uint32_t offset : stackOffsets) {
            if (offset > maxOffset) {
                maxOffset = offset;
            }
        }
        const std::uint32_t expected = roundUp(maxOffset + minAlign, minAlign);
        if (signature.outgoingArgAreaBytes != expected) {
            findings.push_back(
                "outgoing argument area is " +
                std::to_string(signature.outgoingArgAreaBytes) +
                " bytes; the stack pieces end at " + std::to_string(expected) +
                " bytes");
        }
    }

    // (4) Result pieces are well-formed: hasResult implies register pieces
    // or an sret hidden pointer; result locations are RetReg (integer
    // result registers, index 0/1 = rax/rdx) or FPReg (the first two
    // FP-sequence registers xmm0/xmm1 as SSE result slots); the redundant
    // resultClass field must agree with the result record's class.
    if (signature.hasSret && !signature.hasResult) {
        findings.push_back("hasSret is set but hasResult is false");
    }
    if (signature.hasResult && !signature.hasSret && signature.result.pieces.empty()) {
        findings.push_back("the result carries no ABI pieces");
    }
    if (!signature.hasResult && !signature.result.pieces.empty()) {
        findings.push_back("a void result carries " +
                           std::to_string(signature.result.pieces.size()) +
                           " result pieces");
    }
    if (signature.hasSret && !signature.result.pieces.empty()) {
        findings.push_back("an sret result must not carry register pieces");
    }
    if (signature.hasSret && signature.result.argClass != ArgClass::SRet) {
        findings.push_back("hasSret is set but the result class is " +
                           std::string(argClassName(signature.result.argClass)) +
                           " instead of SRet");
    }
    if (signature.resultClass != signature.result.argClass) {
        findings.push_back("resultClass is " +
                           std::string(argClassName(signature.resultClass)) +
                           " but the result record's class is " +
                           std::string(argClassName(signature.result.argClass)));
    }
    for (std::size_t j = 0; j < signature.result.pieces.size(); ++j) {
        const ABIPiece& piece = signature.result.pieces[j];
        const std::string where = "result piece " + std::to_string(j);
        if (piece.kind == PieceLocationKind::RetReg) {
            if (piece.index >= kResultRegisterSlots) {
                findings.push_back(
                    where + " uses result register index " +
                    std::to_string(piece.index) + " beyond the " +
                    std::to_string(kResultRegisterSlots) +
                    " integer result registers");
            }
        } else if (piece.kind == PieceLocationKind::FPReg) {
            if (piece.index >= kResultRegisterSlots) {
                findings.push_back(
                    where + " uses FP register index " + std::to_string(piece.index) +
                    " beyond the " + std::to_string(kResultRegisterSlots) +
                    " SSE result registers");
            }
        } else {
            findings.push_back(
                where + " has kind " + std::string(pieceKindName(piece.kind)) +
                "; result pieces must use RetReg or FPReg locations");
        }
    }
    for (std::size_t a = 0; a < signature.result.pieces.size(); ++a) {
        for (std::size_t b = a + 1; b < signature.result.pieces.size(); ++b) {
            if (signature.result.pieces[a].kind == signature.result.pieces[b].kind &&
                signature.result.pieces[a].index == signature.result.pieces[b].index) {
                findings.push_back("result pieces " + std::to_string(a) + " and " +
                                   std::to_string(b) + " share one result register");
            }
        }
    }

    return joinFindings(findings);
}

ABICompat verifyAgreement(const ABILoweredSignature& caller,
                          const ABILoweredSignature& callee) {
    // §35.15 step 10: caller and callee agree on the same lowered signature
    // (the §35.6 single source of truth). Every difference is reported with
    // the field name and the parameter/piece index; invalid function ids
    // are not compared (anonymous signatures may agree).
    std::vector<std::string> findings;

    if (ir::valid(caller.function) && ir::valid(callee.function) &&
        caller.function != callee.function) {
        findings.push_back("function id differs: caller=" +
                           std::to_string(raw(caller.function)) + " callee=" +
                           std::to_string(raw(callee.function)));
    }
    if (caller.convention != callee.convention) {
        findings.push_back("convention differs: caller='" + caller.convention +
                           "' callee='" + callee.convention + "'");
    }
    if (caller.profile != callee.profile) {
        findings.push_back("profile differs: caller='" + caller.profile +
                           "' callee='" + callee.profile + "'");
    }
    if (caller.params.size() != callee.params.size()) {
        findings.push_back("parameter count differs: caller=" +
                           std::to_string(caller.params.size()) + " callee=" +
                           std::to_string(callee.params.size()));
    }
    const std::size_t paramCount = std::min(caller.params.size(), callee.params.size());
    for (std::size_t i = 0; i < paramCount; ++i) {
        const ABIParamRecord& left = caller.params[i];
        const ABIParamRecord& right = callee.params[i];
        if (left.argClass != right.argClass) {
            findings.push_back("parameter " + std::to_string(i) +
                               " class differs: caller=" + argClassName(left.argClass) +
                               " callee=" + argClassName(right.argClass));
        }
        if (left.hidden != right.hidden) {
            findings.push_back(
                "parameter " + std::to_string(i) + " hidden flag differs: caller=" +
                (left.hidden ? "true" : "false") + " callee=" +
                (right.hidden ? "true" : "false"));
        }
        if (left.pieces.size() != right.pieces.size()) {
            findings.push_back("parameter " + std::to_string(i) +
                               " piece count differs: caller=" +
                               std::to_string(left.pieces.size()) + " callee=" +
                               std::to_string(right.pieces.size()));
        }
        const std::size_t pieceCount = std::min(left.pieces.size(), right.pieces.size());
        for (std::size_t j = 0; j < pieceCount; ++j) {
            if (left.pieces[j].kind != right.pieces[j].kind) {
                findings.push_back(
                    "parameter " + std::to_string(i) + " piece " + std::to_string(j) +
                    " kind differs: caller=" + pieceKindName(left.pieces[j].kind) +
                    " callee=" + pieceKindName(right.pieces[j].kind));
            }
            if (left.pieces[j].index != right.pieces[j].index) {
                findings.push_back(
                    "parameter " + std::to_string(i) + " piece " + std::to_string(j) +
                    " index differs: caller=" + std::to_string(left.pieces[j].index) +
                    " callee=" + std::to_string(right.pieces[j].index));
            }
        }
    }
    if (caller.hasSret != callee.hasSret) {
        findings.push_back("hasSret differs: caller=" +
                           std::string(caller.hasSret ? "true" : "false") +
                           " callee=" + std::string(callee.hasSret ? "true" : "false"));
    }
    if (caller.hasResult != callee.hasResult) {
        findings.push_back("hasResult differs: caller=" +
                           std::string(caller.hasResult ? "true" : "false") +
                           " callee=" +
                           std::string(callee.hasResult ? "true" : "false"));
    }
    if (caller.resultClass != callee.resultClass) {
        findings.push_back("result class differs: caller=" +
                           std::string(argClassName(caller.resultClass)) +
                           " callee=" +
                           std::string(argClassName(callee.resultClass)));
    }
    // Result pieces are part of the one lowered signature both sides lower
    // from (§35.15: return values are reconstructed consistently), so their
    // kinds and indices are compared like parameter pieces.
    if (caller.result.pieces.size() != callee.result.pieces.size()) {
        findings.push_back("result piece count differs: caller=" +
                           std::to_string(caller.result.pieces.size()) + " callee=" +
                           std::to_string(callee.result.pieces.size()));
    }
    const std::size_t resultPieces =
        std::min(caller.result.pieces.size(), callee.result.pieces.size());
    for (std::size_t j = 0; j < resultPieces; ++j) {
        if (caller.result.pieces[j].kind != callee.result.pieces[j].kind) {
            findings.push_back("result piece " + std::to_string(j) +
                               " kind differs: caller=" +
                               pieceKindName(caller.result.pieces[j].kind) +
                               " callee=" + pieceKindName(callee.result.pieces[j].kind));
        }
        if (caller.result.pieces[j].index != callee.result.pieces[j].index) {
            findings.push_back(
                "result piece " + std::to_string(j) + " index differs: caller=" +
                std::to_string(caller.result.pieces[j].index) + " callee=" +
                std::to_string(callee.result.pieces[j].index));
        }
    }
    if (caller.outgoingArgAreaBytes != callee.outgoingArgAreaBytes) {
        findings.push_back("outgoing argument area differs: caller=" +
                           std::to_string(caller.outgoingArgAreaBytes) + " callee=" +
                           std::to_string(callee.outgoingArgAreaBytes));
    }

    return joinFindings(findings);
}

ABISignature classify(FunctionId function, [[maybe_unused]] const std::string& name,
                      const std::vector<TypeId>& params, TypeId result, TypeTable& types,
                      const TargetMachine& machine) {
    // v0.1 driver path (header contract): all-scalar classification per
    // §35.5 with the SysV argument-register sequence of §35.14 —
    // DirectScalar pieces on the GP/FP argument sequences with an
    // 8-byte-aligned stack fallback after exhaustion, and the scalar
    // result in the designated result register. The `name` parameter is
    // diagnostics symmetry only; ABISignature has no name field (§35.6), so
    // it is intentionally unused here.

    ABISignature signature;
    signature.function = function;
    signature.convention = "infinity";       // §35.4 native convention
    signature.profile = machine.abiProfile;  // §35.2 profile identity

    BankState state;
    signature.params.reserve(params.size());
    for (const TypeId type : params) {
        // §35.4 rules 1-2 on the representation: a fn-ptr type is a
        // Pointer-kind value and classifies like any other pointer (§35.9);
        // a distinct scalar classifies by its unwrapped repr (§16.8). The
        // piece records the source-level type.
        signature.params.push_back(placeArgumentValue(
            machine, types.isFloat(reprOf(types, type)),
            scalarSizeBytes(machine, types, type), type, state));
    }

    if (!types.isVoid(result)) {
        // §35.4 rule 6 / §35.5: a scalar result is returned in the target's
        // designated result register — the integer result register for
        // integer/bool/pointer results, the FP result register for f32/f64;
        // the piece's source type distinguishes the bank.
        ABIPiece piece;
        piece.kind = PieceLocationKind::RetReg;
        piece.index = 0;
        piece.sourceType = result;
        signature.result = piece;
        signature.hasResult = true;
    }

    // §35.7 outgoing area: 8-byte stack slots per stack-passed scalar.
    signature.outgoingArgAreaBytes = state.stackOffset;
    return signature;
}

}  // namespace infinity::abi
