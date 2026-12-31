// AST-level conformance-test interpreter (`--interpret` vehicle).
// Contract basis: compiler/driver/driver.hpp (runInterpreter: validation
// vehicle only, not a production execution path and not an INFINITY
// execution-model decision); docs/decisions.md rows "Interpreter" (AST-level
// tree-walker behind --interpret, test vehicle only; the AOT/JIT choices are
// LOCKED and untouched; IC23-PX §1.1 bans bytecode interpretation only for
// production application logic) and "Memory in interpreter" (bump arena;
// Malloc may return null at exhaustion; Free is accepted as a no-op beyond
// double-free detection); INFINITY Design Document v0.4 §6.2 (Malloc /
// Realloc / Free contracts), §4.4 (pointer arithmetic, null pointers, void*
// assignment), §29.5 (place/value evaluation order), §29.6 (argument order),
// §29.7 (conversion records are explicit), §32.7 (wrapping integer
// arithmetic), §38.8 (entry point and exit status); v0.3 adds §16.8
// (distinct types: the vehicle sizes, classifies, and converts by the
// underlying representation while values carry the declared distinct
// TypeId) and §16.10 (function types: fn-ptr values and indirect calls),
// plus the v0.3 interpreter rows of docs/decisions.md.
//
// Outcome conventions (driver.cpp depends on these exactly; communicated
// STRUCTURALLY through InterpreterResult, never as a magic status value):
//   Trapped     runtime trap of the interpreted program, reported as
//               Severity::Error with DiagCode::InterpRuntimeTrap (E6001; the
//               v0.3 function-pointer trap InterpBadFunctionValue is E6002)
//               including step-budget exhaustion; the driver maps this to
//               its exit code 4.
//   Defect      interpreter-internal defect (a guarded impossible state),
//               reported as Severity::Ice (same E6001 code — the machine
//               distinction is the severity; no defect-class DiagCode exists
//               for interpreter internals, and none is invented here); the
//               driver maps this to exit code 3.
//   Completed   the program ran to completion; main's i32 return value is
//               carried in the result's status field (negative values
//               included: a legal `return -1;` is a Completed run, not a
//               trap; main falling off the end (or a void main) yields 0).
//               The sentinel collision this replaces — raw i32 -1/-2
//               statuses indistinguishable from a program's own -1/-2
//               return — is why the outcome travels out-of-band.
//
// Deterministic evaluation order implemented (documented; left-to-right):
//   binary operands      lhs, then rhs; `&&` / `||` short-circuit (§3.4):
//                        the lhs decides first, the rhs is evaluated only
//                        when it cannot decide the result
//   assignment (§29.5)   target place subexpressions, then the stored value
//   compound assignment  target place, load of the old value, then the
//                        operand, then the store
//   call arguments §29.6 left to right
//   indirect calls     callee value first (§16.10), then the arguments
//                     left to right (documented vehicle order)
//   index / deref        base, then index
//   declarations         cell allocation, then the initializer, then binding
//                        (matching the semantic layer, which checks the
//                        initializer before the name enters scope)
//   globals              cells bound first, initializers in declaration
//                        order; a global referenced before its initializer
//                        runs reads its zero cell
//
// Simulated machine: one little-endian byte-addressed arena.
//   [0, 8)          reserved; address 0 is the null pointer value, 1..7 are
//                   never handed out and accessing them is a trap
//   [8, G)          global cells, one 8-byte cell per GlobalVarDecl
//   [G, G + 8 MiB)  frame stack; one frame per active call, one 8-byte cell
//                   per local/parameter; a block's cells are recycled when
//                   the block exits (cell contents are zeroed at declaration)
//   [+8 MiB, +16MiB) bump heap for Malloc/Realloc; never reused, so a freed
//                   block can never be reallocated
//
// Function values (§16.10) are NOT arena addresses: a fn-ptr cell holds the
// raw function index (the ir::FunctionId value) as its 64-bit pattern; see
// fnPtrValue below for the full statement of that convention.
//
// Implementation choices for OPEN design points (recorded here honestly,
// not silently): pointer arithmetic is element-scaled (§4.4) and computed in
// the 64-bit unsigned address domain (wrapping; every load/store is
// bounds-checked before it is performed); pointer difference follows the
// C-family element-count rule with the recorded i64 result type
// (docs/decisions.md), byte difference for void* (element size 0); shift
// counts are masked to the operand width (x86_64 reference-profile
// behavior); float-to-integer conversion clamps into the 64-bit range and
// truncates per width, and NaN converts to 0; float division follows IEEE
// (inf/NaN, no trap); f32 arithmetic is computed in double and rounded once
// (no double-rounding for the basic ops on binary32); falling off the end of
// a non-void function returns a deterministic zero (no missing-return
// diagnostic exists in the v0.1 semantic layer); Malloc(0) returns a distinct
// non-null pointer (one byte of arena slop keeps zero-size blocks distinct).
// v0.3: distinct-typed values (§16.8) behave exactly like their
// representation — sizes, value kinds, signedness, and conversions below
// unwrap Distinct through TypeTable::unwrapDistinct (identity for
// non-distinct types) while every Value keeps its DECLARED TypeId; an
// explicit `as` between a distinct type and its representation reinterprets
// the representation bits, and no implicit distinct mixing is emulated
// (semantic analysis already rejected it). The interpreter never mutates
// the type table: every type it touches was interned by the semantic layer.
#include "compiler/driver/driver.hpp"

#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "compiler/frontend/ast.hpp"
#include "compiler/semantic/semantic.hpp"

#include "compiler/target/target_model.hpp"

namespace infinity::driver {
namespace {

using frontend::Assign;
using frontend::CharLit;
using frontend::Member;
using frontend::StrLit;
using frontend::AssignOp;
using frontend::AstKind;
using frontend::AstNode;
using frontend::Binary;
using frontend::BinaryOp;
using frontend::Block;
using frontend::BoolLit;
using frontend::Call;
using frontend::CastAs;
using frontend::CompoundAssign;
using frontend::ExprStmt;
using frontend::FloatLit;
using frontend::For;
using frontend::FunctionDecl;
using frontend::GlobalVarDecl;
using frontend::Ident;
using frontend::If;
using frontend::Index;
using frontend::IntLit;
using frontend::NullLit;
using frontend::Paren;
using frontend::Return;
using frontend::Unary;
using frontend::UnaryOp;
using frontend::VarDecl;
using frontend::While;

// Simulated machine constants (choices of the test vehicle; docs/decisions.md
// "Memory in interpreter" row).
constexpr std::uint64_t kNullZone = 8;           // [0,8): 0 is null, 1..7 reserved
constexpr std::uint64_t kCellSize = 8;           // one 8-byte cell per scalar
constexpr std::uint64_t kFrameAlign = 16;
constexpr std::uint64_t kStackSize = 8ULL << 20;     // 8 MiB of frames
constexpr std::uint64_t kHeapSize = 16ULL << 20;      // 16 MiB bump arena
constexpr std::uint64_t kMallocAlign = 16;
constexpr std::size_t kMaxCallDepth = 4096;
constexpr std::uint64_t kMaxSteps = 100000000ULL;     // step budget -> trap
constexpr std::uint64_t kI32LiteralMax = 0x7FFFFFFFULL;  // semantic default rule

// Runtime value: an integral bit pattern (already truncated to the operand
// width, so arithmetic wraps per §32.7), a float payload, or a pointer
// address (0 = null).
enum class VKind : std::uint8_t { Void, Int, Float, Ptr };

struct Value {
    VKind kind{VKind::Void};
    ir::TypeId type{ir::TypeId::Invalid};
    std::uint64_t bits{0};
    double dbl{0.0};
};

struct Cell {
    std::uint64_t address{0};
    ir::TypeId type{ir::TypeId::Invalid};
};

struct FoundCell {
    bool found{false};
    std::uint64_t address{0};
    ir::TypeId type{ir::TypeId::Invalid};
};

struct Scope {
    std::unordered_map<std::string, Cell> vars;
};

struct Frame {
    std::uint64_t base{0};  // absolute address of this frame's cell area
    std::uint64_t bump{0};  // next free byte inside the frame
    std::vector<Scope> scopes;
};

enum class Flow : std::uint8_t { Normal, Break, Continue, Return };

class TreeInterpreter {
public:
    TreeInterpreter(const frontend::TranslationUnit& unit,
                    const semantic::AnalysisResult& analysis, ir::TypeTable& types,
                    diag::DiagnosticEngine& engine)
        : unit_(unit), analysis_(analysis), types_(types), engine_(engine),
          machine_(target::referenceTarget()) {}

    [[nodiscard]] InterpreterResult run();

private:
    // RAII: a block scope. Pushes a name scope and recycles the frame's
    // cells (bump restore) when the block exits, in every exit path.
    struct ScopeGuard {
        TreeInterpreter& self_;
        std::uint64_t savedBump_;
        explicit ScopeGuard(TreeInterpreter& self)
            : self_(self), savedBump_(self.frames_.back().bump) {
            self.frames_.back().scopes.emplace_back();
        }
        ~ScopeGuard() {
            self_.frames_.back().bump = savedBump_;
            self_.frames_.back().scopes.pop_back();
        }
        ScopeGuard(const ScopeGuard&) = delete;
        ScopeGuard& operator=(const ScopeGuard&) = delete;
    };

    // RAII: pops the frame at every exit path. The stack extent is always
    // derived from the live frames (deepest frame's base + bump), so no
    // saved-top bookkeeping is needed.
    struct FrameGuard {
        TreeInterpreter& self_;
        explicit FrameGuard(TreeInterpreter& self) : self_(self) {}
        ~FrameGuard() { self_.frames_.pop_back(); }
        FrameGuard(const FrameGuard&) = delete;
        FrameGuard& operator=(const FrameGuard&) = delete;
    };

    // ---- diagnostics and budget -----------------------------------------
    void trapWithCode(source::SourceSpan span, diag::DiagCode code,
                      const std::string& message);
    void trap(source::SourceSpan span, const std::string& message);
    void defect(source::SourceSpan span, const std::string& message);
    [[nodiscard]] bool spendStep(source::SourceSpan span);

    // ---- layout and globals ----------------------------------------------
    void setupGlobals();

    // ---- types and value helpers ------------------------------------------
    [[nodiscard]] ir::TypeId typeOf(const AstNode& node);
    [[nodiscard]] VKind kindOf(ir::TypeId t) const;
    [[nodiscard]] std::uint64_t widthBytes(ir::TypeId t) const;
    [[nodiscard]] std::uint64_t elemSizeOf(ir::TypeId pointerType) const;
    [[nodiscard]] ir::TypeId pointeeOf(ir::TypeId pointerType) const;
    [[nodiscard]] std::uint64_t sizeOfType(ir::TypeId type) const;
    [[nodiscard]] std::uint64_t memberOffsetOf(ir::TypeId composite,
                                               std::int64_t index) const;
    [[nodiscard]] static std::uint64_t truncateBits(std::uint64_t bits, std::uint64_t width);
    [[nodiscard]] static std::uint64_t signExtendBits(std::uint64_t bits, std::uint64_t width);
    [[nodiscard]] static std::uint64_t floatToBits(double d);
    [[nodiscard]] std::uint64_t intAsU64(const Value& v) const;
    [[nodiscard]] Value zeroValue(ir::TypeId t) const;
    [[nodiscard]] Value boolValue(bool b) const;
    [[nodiscard]] Value fnPtrValue(ir::FunctionId id, ir::TypeId t) const;

    // ---- simulated memory --------------------------------------------------
    [[nodiscard]] bool checkAccess(std::uint64_t address, std::uint64_t length,
                                   source::SourceSpan span);
    [[nodiscard]] std::uint64_t readLE(std::uint64_t address, std::uint64_t width) const;
    void writeLE(std::uint64_t address, std::uint64_t width, std::uint64_t bits);
    [[nodiscard]] Value loadScalar(std::uint64_t address, ir::TypeId t,
                                   source::SourceSpan span);
    void storeScalar(std::uint64_t address, ir::TypeId t, const Value& v,
                     source::SourceSpan span);
    void copyBytes(std::uint64_t destination, std::uint64_t source,
                   std::uint64_t count, source::SourceSpan span);

    // ---- names and frames --------------------------------------------------
    [[nodiscard]] FoundCell findCell(const std::string& name) const;
    [[nodiscard]] std::uint64_t allocCell(
        source::SourceSpan span, ir::TypeId type = ir::TypeId::Invalid);

    // ---- expressions ---------------------------------------------------------
    [[nodiscard]] Value evalExpr(const AstNode& node);
    [[nodiscard]] Value evalRaw(const AstNode& node);
    [[nodiscard]] Value evalUnary(const Unary& node);
    [[nodiscard]] Value evalBinary(const Binary& node);
    [[nodiscard]] Value evalIntBinary(BinaryOp op, ir::TypeId t, std::uint64_t a,
                                      std::uint64_t b, source::SourceSpan span);
    [[nodiscard]] Value evalFloatBinary(BinaryOp op, ir::TypeId t, double a, double b,
                                       source::SourceSpan span);
    [[nodiscard]] Value evalAssign(const Assign& node);
    [[nodiscard]] Value evalCompoundAssign(const CompoundAssign& node);
    [[nodiscard]] Value evalIndex(const Index& node);
    [[nodiscard]] Value evalCall(const Call& node);
    [[nodiscard]] const semantic::FuncInfo* functionForIndirectTarget(
        const Value& callee, source::SourceSpan span);
    [[nodiscard]] Value applyConversion(const Value& v, ir::TypeId from, ir::TypeId to,
                                       source::SourceSpan span);
    [[nodiscard]] Value pointerDifference(const Value& lhs, const Value& rhs,
                                          ir::TypeId resultType);
    [[nodiscard]] std::uint64_t placeAddress(const AstNode& node);

    // ---- statements ------------------------------------------------------------
    [[nodiscard]] Flow execStmt(const AstNode& stmt);
    [[nodiscard]] Flow execVarDecl(const VarDecl& decl);

    // ---- calls -----------------------------------------------------------------
    [[nodiscard]] Value callUser(const semantic::FuncInfo& fn,
                                const std::vector<Value>& args, source::SourceSpan span);
    [[nodiscard]] Value callBuiltin(const semantic::FuncInfo& fn,
                                   const std::vector<Value>& args, source::SourceSpan span);
    [[nodiscard]] Value builtinMalloc(const semantic::FuncInfo& fn, std::uint64_t requested);
    [[nodiscard]] Value builtinRealloc(const semantic::FuncInfo& fn,
                                      std::uint64_t oldPointer, std::uint64_t requested,
                                      source::SourceSpan span);
    void builtinFree(std::uint64_t pointer, source::SourceSpan span);
    // v0.2: emulated extern "C" functions (documented interpreter subset;
    // anything else is a reported vehicle limitation, docs/decisions.md).
    [[nodiscard]] Value callExtern(const semantic::FuncInfo& fn,
                                   const std::vector<Value>& args,
                                   source::SourceSpan span);
    [[nodiscard]] std::string readCString(std::uint64_t address,
                                          source::SourceSpan span);

    // ---- state -------------------------------------------------------------------
    const frontend::TranslationUnit& unit_;
    const semantic::AnalysisResult& analysis_;
    ir::TypeTable& types_;
    diag::DiagnosticEngine& engine_;

    std::vector<std::uint8_t> mem_;                 // the whole simulated arena
    std::unordered_map<std::string, Cell> globals_;
    // v0.2: string-literal cells keyed by raw SymbolId (synthesized
    // const globals have no source name).
    std::unordered_map<std::uint32_t, Cell> stringCells_;
    // v0.2: the reference target profile supplies the layout service
    // (§34.3/§36) for aggregate sizes, alignments, and member offsets.
    const target::TargetMachine& machine_;
    std::map<std::uint64_t, std::uint64_t> liveBlocks_;   // Malloc address -> requested size
    std::unordered_set<std::uint64_t> freedBlocks_;      // double-free detection
    std::vector<Frame> frames_;
    std::uint64_t stackBase_{0};
    std::uint64_t stackEnd_{0};
    std::uint64_t heapBump_{0};
    std::uint64_t heapEnd_{0};

    bool halted_{false};
    InterpOutcome halt_{InterpOutcome::Completed};  // outcome that halted the run
    std::uint64_t stepsLeft_{kMaxSteps};
    Value pendingReturn_{};
};

// ---- diagnostics and budget -----------------------------------------------------

void TreeInterpreter::trapWithCode(source::SourceSpan span, diag::DiagCode code,
                                   const std::string& message) {
    if (halted_) {
        return;
    }
    engine_.report(diag::Severity::Error, code, span, "runtime trap: " + message);
    halted_ = true;
    halt_ = InterpOutcome::Trapped;
}

void TreeInterpreter::trap(source::SourceSpan span, const std::string& message) {
    trapWithCode(span, diag::DiagCode::InterpRuntimeTrap, message);
}

void TreeInterpreter::defect(source::SourceSpan span, const std::string& message) {
    if (halted_) {
        return;
    }
    // Traps (Error, E6001/E6002) and defects (Ice, E6001) are distinguishable
    // by severity — diagnostics.hpp has no defect-class code for interpreter
    // internals (the 4xxx family is IR lowering/verification only) and none is
    // invented; the structural InterpOutcome above is the distinction the
    // driver consumes.
    engine_.report(diag::Severity::Ice, diag::DiagCode::InterpRuntimeTrap, span,
                   "interpreter-internal defect: " + message);
    halted_ = true;
    halt_ = InterpOutcome::Defect;
}

bool TreeInterpreter::spendStep(source::SourceSpan span) {
    if (stepsLeft_ == 0) {
        // A non-terminating program is a program property, not a compiler
        // defect: exhaustion of the budget is a TRAP-class outcome (the same
        // channel as E6001/E6002; driver exit-code 4 family), reported at
        // Severity::Error.
        trap(span, "execution budget of 100000000 evaluation steps exhausted "
                   "(the program did not terminate within the vehicle's budget)");
        return false;
    }
    --stepsLeft_;
    return true;
}

// ---- types and value helpers ------------------------------------------------------

ir::TypeId TreeInterpreter::typeOf(const AstNode& node) {
    const auto it = analysis_.nodeTypes.find(&node);
    if (it != analysis_.nodeTypes.end() && ir::valid(it->second)) {
        return it->second;
    }
    // `-literal` operands are typed on the Unary node only (the semantic
    // literal-typing fast path never records a type for the inner literal);
    // derive the default literal type with the recorded rule (docs/decisions.md
    // integer-literal row: i32 default, u64 when the value does not fit i32).
    if (node.kind == AstKind::IntLit) {
        const auto& lit = static_cast<const IntLit&>(node);
        return lit.value <= kI32LiteralMax ? types_.prim(ir::PrimKind::I32)
                                           : types_.prim(ir::PrimKind::U64);
    }
    defect(node.span, "expression node has no recorded type");
    return ir::TypeId::Invalid;
}

VKind TreeInterpreter::kindOf(ir::TypeId t) const {
    // v0.3 §16.8: a distinct type is classified by its representation.
    const ir::TypeId repr = types_.unwrapDistinct(t);
    if (types_.isPointer(repr)) {
        return VKind::Ptr;
    }
    if (types_.isFloat(repr)) {
        return VKind::Float;
    }
    if (types_.isVoid(repr)) {
        return VKind::Void;
    }
    return VKind::Int;  // bool and the integral families (enums included)
}

std::uint64_t TreeInterpreter::widthBytes(ir::TypeId t) const {
    // v0.3 §16.8: a distinct type's width is its representation's width.
    const ir::TypeId repr = types_.unwrapDistinct(t);
    if (types_.isPointer(repr)) {
        return 8;  // 64-bit logical address model (TypeTable::scalarBits)
    }
    return (static_cast<std::uint64_t>(types_.scalarBits(repr)) + 7ULL) / 8ULL;
}

std::uint64_t TreeInterpreter::elemSizeOf(ir::TypeId pointerType) const {
    const ir::TypeRecord& record = types_.info(types_.unwrapDistinct(pointerType));
    if (record.kind != ir::TypeKind::Pointer) {
        return 0;
    }
    // void* has element size 0: pointer arithmetic on it is accepted by the
    // semantic layer but scales by nothing (documented contract gap, noted
    // in the milestone report).
    return sizeOfType(record.pointee);
}

ir::TypeId TreeInterpreter::pointeeOf(ir::TypeId pointerType) const {
    // Pointee of the pointer REPRESENTATION (v0.3 §16.8: a distinct over T*
    // dereferences as T*; §16.10: a fn-ptr's pointee is the Function record).
    return types_.info(types_.unwrapDistinct(pointerType)).pointee;
}

// v0.2: aggregate layout through the reference profile's layout service
// (§34.3/§36.3-36.5); enums report their recorded i32 representation.
std::uint64_t TreeInterpreter::sizeOfType(ir::TypeId type) const {
    // v0.3 §16.8: a distinct type's storage size is its representation's
    // (layout unwraps; the declared TypeId only rides along on values).
    return machine_.layoutOfType(types_.unwrapDistinct(type), types_).sizeBytes;
}

std::uint64_t TreeInterpreter::memberOffsetOf(ir::TypeId composite,
                                              std::int64_t index) const {
    // v0.3 §16.8: field offsets come from the representation's layout.
    const target::TypeLayout layout =
        machine_.layoutOfType(types_.unwrapDistinct(composite), types_);
    if (index < 0 || index >= static_cast<std::int64_t>(layout.fields.size())) {
        return 0;
    }
    return layout.fields[static_cast<std::size_t>(index)].offset;
}

std::uint64_t TreeInterpreter::truncateBits(std::uint64_t bits, std::uint64_t width) {
    if (width >= 8 || width == 0) {
        return bits;  // 64-bit width or a void-width value: nothing to truncate
    }
    const std::uint64_t mask = (1ULL << (width * 8)) - 1ULL;
    return bits & mask;
}

std::uint64_t TreeInterpreter::signExtendBits(std::uint64_t bits, std::uint64_t width) {
    if (width >= 8 || width == 0) {
        return bits;
    }
    const std::uint64_t signBit = 1ULL << (width * 8 - 1ULL);
    if ((bits & signBit) == 0) {
        return bits;
    }
    return bits | ~((signBit << 1) - 1ULL);
}

std::uint64_t TreeInterpreter::floatToBits(double d) {
    // Documented float->integral rule: NaN converts to 0; otherwise clamp into
    // the signed 64-bit range, truncate toward zero, then per-width truncate.
    if (std::isnan(d)) {
        return 0;
    }
    constexpr double kTwoPow63 = 9223372036854775808.0;  // exactly 2^63
    if (d >= kTwoPow63) {
        return 0x7FFFFFFFFFFFFFFFULL;
    }
    if (d <= -kTwoPow63) {
        return 0x8000000000000000ULL;
    }
    return static_cast<std::uint64_t>(static_cast<std::int64_t>(d));
}

std::uint64_t TreeInterpreter::intAsU64(const Value& v) const {
    // Index/offset operand widened to the full 64-bit pattern: sign-extend
    // for signed operand types (a negative index becomes the two's-complement
    // 64-bit pattern the unsigned address arithmetic below consumes).
    // v0.3 §16.8: a distinct type's signedness is its representation's.
    return types_.isSigned(types_.unwrapDistinct(v.type))
               ? signExtendBits(v.bits, widthBytes(v.type))
               : v.bits;
}

Value TreeInterpreter::zeroValue(ir::TypeId t) const {
    switch (kindOf(t)) {
        case VKind::Int:
            return Value{VKind::Int, t, 0, 0.0};
        case VKind::Float:
            return Value{VKind::Float, t, 0, 0.0};
        case VKind::Ptr:
            return Value{VKind::Ptr, t, 0, 0.0};
        case VKind::Void:
            break;
    }
    return Value{};
}

Value TreeInterpreter::boolValue(bool b) const {
    return Value{VKind::Int, types_.prim(ir::PrimKind::Bool), b ? 1ULL : 0ULL, 0.0};
}

Value TreeInterpreter::fnPtrValue(ir::FunctionId id, ir::TypeId t) const {
    // v0.3 §16.10 CONVENTION — the only function-identity representation in
    // this vehicle: a function-pointer value carries the raw FUNCTION INDEX
    // (the ir::FunctionId value widened to the 64-bit cell pattern) with no
    // +1 bias and no arena address (the vehicle materializes no code). This
    // is where such values are born (`&f`, a bare function-value Ident);
    // loads/stores/argument passing are plain 8-byte cell copies of the same
    // bits, and the indirect-call resolver below consumes them.
    return Value{VKind::Ptr, t, static_cast<std::uint64_t>(id), 0.0};
}

// ---- simulated memory --------------------------------------------------------------

bool TreeInterpreter::checkAccess(std::uint64_t address, std::uint64_t length,
                                   source::SourceSpan span) {
    if (address < kNullZone) {
        if (address == 0) {
            trap(span, "dereference of a null pointer");
        } else {
            trap(span, "access to reserved address " + std::to_string(address) +
                           " below the arena base");
        }
        return false;
    }
    const std::uint64_t size = static_cast<std::uint64_t>(mem_.size());
    if (address > size || length > size - address) {
        trap(span, "out-of-arena access: address " + std::to_string(address) + ", width " +
                       std::to_string(length) + " byte(s), arena size " +
                       std::to_string(size));
        return false;
    }
    return true;
}

std::uint64_t TreeInterpreter::readLE(std::uint64_t address, std::uint64_t width) const {
    std::uint64_t value = 0;
    for (std::uint64_t i = 0; i < width; ++i) {
        value |= static_cast<std::uint64_t>(
                     mem_[static_cast<std::size_t>(address + i)])
                 << (8ULL * i);
    }
    return value;
}

void TreeInterpreter::writeLE(std::uint64_t address, std::uint64_t width, std::uint64_t bits) {
    for (std::uint64_t i = 0; i < width; ++i) {
        mem_[static_cast<std::size_t>(address + i)] =
            static_cast<std::uint8_t>((bits >> (8ULL * i)) & 0xFFULL);
    }
}

Value TreeInterpreter::loadScalar(std::uint64_t address, ir::TypeId t,
                                  source::SourceSpan span) {
    const std::uint64_t width = widthBytes(t);
    if (!checkAccess(address, width, span)) {
        return {};
    }
    const std::uint64_t bits = readLE(address, width);
    // v0.3 §16.8: a distinct type loads as its representation; the value
    // keeps the declared TypeId.
    const ir::TypeId repr = types_.unwrapDistinct(t);
    if (types_.isPointer(repr)) {
        return Value{VKind::Ptr, t, bits, 0.0};
    }
    if (types_.isFloat(repr)) {
        if (types_.info(repr).prim == ir::PrimKind::F32) {
            const float f = std::bit_cast<float>(static_cast<std::uint32_t>(bits));
            return Value{VKind::Float, t, 0, static_cast<double>(f)};
        }
        return Value{VKind::Float, t, 0, std::bit_cast<double>(bits)};
    }
    if (types_.isVoid(repr)) {
        return Value{};
    }
    return Value{VKind::Int, t, bits, 0.0};
}

void TreeInterpreter::storeScalar(std::uint64_t address, ir::TypeId t, const Value& v,
                                  source::SourceSpan span) {
    const VKind expected = kindOf(t);
    if (v.kind != expected) {
        defect(span, "stored value kind does not match the place type");
        return;
    }
    const std::uint64_t width = widthBytes(t);
    if (!checkAccess(address, width, span)) {
        return;
    }
    std::uint64_t bits = 0;
    if (expected == VKind::Float) {
        // v0.3 §16.8: the float shape and width come from the representation.
        if (types_.info(types_.unwrapDistinct(t)).prim == ir::PrimKind::F32) {
            bits = std::bit_cast<std::uint32_t>(static_cast<float>(v.dbl));
        } else {
            bits = std::bit_cast<std::uint64_t>(v.dbl);
        }
    } else if (expected == VKind::Ptr) {
        bits = v.bits;
    } else {
        bits = truncateBits(v.bits, width);
    }
    writeLE(address, width, bits);
}

void TreeInterpreter::copyBytes(std::uint64_t destination, std::uint64_t source,
                                std::uint64_t count, source::SourceSpan span) {
    if (count == 0) {
        return;
    }
    if (!checkAccess(destination, count, span) || !checkAccess(source, count, span)) {
        return;
    }
    for (std::uint64_t i = 0; i < count; ++i) {
        mem_[static_cast<std::size_t>(destination + i)] =
            mem_[static_cast<std::size_t>(source + i)];
    }
}

// ---- names and frames ----------------------------------------------------------------

FoundCell TreeInterpreter::findCell(const std::string& name) const {
    if (!frames_.empty()) {
        const Frame& frame = frames_.back();
        for (auto it = frame.scopes.rbegin(); it != frame.scopes.rend(); ++it) {
            const auto hit = it->vars.find(name);
            if (hit != it->vars.end()) {
                return FoundCell{true, hit->second.address, hit->second.type};
            }
        }
    }
    const auto hit = globals_.find(name);
    if (hit != globals_.end()) {
        return FoundCell{true, hit->second.address, hit->second.type};
    }
    return FoundCell{};
}

std::uint64_t TreeInterpreter::allocCell(source::SourceSpan span,
                                         ir::TypeId type) {
    if (frames_.empty()) {
        defect(span, "cell allocation outside of an active frame");
        return 0;
    }
    Frame& frame = frames_.back();
    // v0.2: locals are sized by their declared type (aggregates occupy
    // their full layout size, rounded up to the cell granularity).
    const std::uint64_t requested =
        type == ir::TypeId::Invalid ? kCellSize
                                    : (sizeOfType(type) + kCellSize - 1) & ~(kCellSize - 1);
    const std::uint64_t size = requested < kCellSize ? kCellSize : requested;
    const std::uint64_t address = frame.base + frame.bump;
    if (address + size > stackEnd_) {
        trap(span, "simulated stack exhausted");
        return 0;
    }
    frame.bump += size;
    // Cells are zeroed at declaration: an accepted-but-unassigned read is
    // deterministic (the design leaves the value OPEN; the vehicle reads 0).
    for (std::uint64_t i = 0; i < size; i += kCellSize) {
        writeLE(address + i, kCellSize, 0);
    }
    return address;
}

// ---- expressions ------------------------------------------------------------------------

Value TreeInterpreter::evalExpr(const AstNode& node) {
    if (halted_) {
        return {};
    }
    if (!spendStep(node.span)) {
        return {};
    }
    Value v = evalRaw(node);
    if (halted_) {
        return {};
    }
    // §29.7: the semantic layer records every conversion applied to a value;
    // materialize it here. The ConvKind distinguishes intent (literal
    // adaptation, qualification, void* escape hatch, explicit `as`); the
    // runtime effect is a pure function of (from, to).
    const auto conv = analysis_.conversions.find(&node);
    if (conv != analysis_.conversions.end()) {
        v = applyConversion(v, conv->second.from, conv->second.to, node.span);
    }
    return v;
}

Value TreeInterpreter::evalRaw(const AstNode& node) {
    switch (node.kind) {
        case AstKind::IntLit: {
            const auto& lit = static_cast<const IntLit&>(node);
            const ir::TypeId t = typeOf(node);
            return Value{VKind::Int, t, truncateBits(lit.value, widthBytes(t)), 0.0};
        }
        case AstKind::FloatLit: {
            const auto& lit = static_cast<const FloatLit&>(node);
            return Value{VKind::Float, typeOf(node), 0, lit.value};
        }
        case AstKind::BoolLit: {
            const auto& lit = static_cast<const BoolLit&>(node);
            return Value{VKind::Int, typeOf(node), lit.value ? 1ULL : 0ULL, 0.0};
        }
        case AstKind::NullLit:
            // `null` types as void* (docs/decisions.md null row).
            return Value{VKind::Ptr, typeOf(node), 0, 0.0};
        case AstKind::CharLit: {
            // v0.2: char literals are u8 byte values (recorded typing
            // decision).
            const auto& lit = static_cast<const CharLit&>(node);
            return Value{VKind::Int, types_.prim(ir::PrimKind::U8),
                         truncateBits(lit.value, 1), 0.0};
        }
        case AstKind::StrLit: {
            // v0.2: the literal is the decay of a synthesized const global
            // (recorded decision); the value is that cell's address with the
            // array type, and the evalExpr wrapper applies the decay.
            const auto& lit = static_cast<const StrLit&>(node);
            const auto symbol = analysis_.stringSymbols.find(&lit);
            if (symbol == analysis_.stringSymbols.end()) {
                defect(node.span, "string literal has no synthesized symbol");
                return {};
            }
            const auto cell = stringCells_.find(
                static_cast<std::uint32_t>(symbol->second));
            if (cell == stringCells_.end()) {
                defect(node.span, "string literal has no allocated storage");
                return {};
            }
            return Value{VKind::Ptr, cell->second.type, cell->second.address, 0.0};
        }
        case AstKind::Member: {
            // v0.2 `base.field`: the field is loaded through the base
            // place's address; an array-typed member's value is its address
            // (the §4.4 decay shapes it at the wrapper).
            const auto& member = static_cast<const Member&>(node);
            if (member.base == nullptr) {
                defect(node.span, "malformed member expression");
                return {};
            }
            // v0.3 §16.8: member lookup runs on the representation (a
            // distinct over a struct/union reads fields like its repr).
            const ir::TypeId baseType = types_.unwrapDistinct(typeOf(*member.base));
            const std::int64_t index = types_.memberIndex(baseType, member.member);
            if (index < 0) {
                defect(node.span, "member '" + member.member +
                                      "' was not resolved at runtime");
                return {};
            }
            const ir::TypeId memberType =
                types_.info(baseType).members[static_cast<std::size_t>(index)];
            const std::uint64_t address = placeAddress(node);
            if (halted_) {
                return {};
            }
            if (types_.isArray(types_.unwrapDistinct(memberType))) {
                // v0.3: a distinct over an array member decays the same way.
                return Value{VKind::Ptr, memberType, address, 0.0};
            }
            return loadScalar(address, memberType, node.span);
        }
        case AstKind::Ident: {
            const auto& ident = static_cast<const Ident&>(node);
            // v0.2: enumerator constants are compile-time values (recorded
            // decision); they have no cell and fold to typed integers.
            if (analysis_.resolvedSymbols.find(&node) == analysis_.resolvedSymbols.end()) {
                const auto enumConst = analysis_.enumConstants.find(ident.name);
                if (enumConst != analysis_.enumConstants.end()) {
                    return Value{VKind::Int, enumConst->second.enumType,
                                 static_cast<std::uint64_t>(enumConst->second.value), 0.0};
                }
            }
            const FoundCell cell = findCell(ident.name);
            if (cell.found) {
                if (types_.isArray(types_.unwrapDistinct(cell.type))) {
                    // An array place read as a value is its address; the §4.4
                    // ArrayToPointer conversion shapes it at the evalExpr
                    // wrapper. (Enums are composite KINDS but scalar VALUES:
                    // they load normally. Struct rvalues are rejected by the
                    // semantic layer.) v0.3: a distinct over an array decays
                    // the same way (representation semantics).
                    return Value{VKind::Ptr, cell.type, cell.address, 0.0};
                }
                return loadScalar(cell.address, cell.type, node.span);
            }
            // v0.3 §16.10: a function-name Ident with no cell is a FUNCTION
            // VALUE (AnalysisResult.functionValues: the `&f` operand, an
            // overload-set reference, or a call target); the value follows
            // the one fn-ptr convention stated at fnPtrValue.
            const auto fnValue = analysis_.functionValues.find(&node);
            if (fnValue != analysis_.functionValues.end()) {
                return fnPtrValue(fnValue->second, typeOf(node));
            }
            defect(node.span, "name '" + ident.name + "' was not resolved at runtime");
            return {};
        }
        case AstKind::Paren: {
            const auto& paren = static_cast<const Paren&>(node);
            if (paren.inner == nullptr) {
                defect(node.span, "malformed parenthesized expression");
                return {};
            }
            return evalExpr(*paren.inner);
        }
        case AstKind::Unary:
            return evalUnary(static_cast<const Unary&>(node));
        case AstKind::Binary:
            return evalBinary(static_cast<const Binary&>(node));
        case AstKind::Assign:
            return evalAssign(static_cast<const Assign&>(node));
        case AstKind::CompoundAssign:
            return evalCompoundAssign(static_cast<const CompoundAssign&>(node));
        case AstKind::Call:
            return evalCall(static_cast<const Call&>(node));
        case AstKind::Index:
            return evalIndex(static_cast<const Index&>(node));
        case AstKind::CastAs: {
            // The operand's recorded ExplicitAs conversion (§29.7) performs
            // the value change; the cast node itself just re-types it.
            const auto& cast = static_cast<const CastAs&>(node);
            if (cast.operand == nullptr) {
                defect(node.span, "malformed cast expression");
                return {};
            }
            return evalExpr(*cast.operand);
        }
        default:
            defect(node.span, "unexpected expression node kind");
            return {};
    }
}

Value TreeInterpreter::evalUnary(const Unary& node) {
    if (node.operand == nullptr) {
        defect(node.span, "malformed unary expression");
        return {};
    }
    const ir::TypeId t = typeOf(node);
    switch (node.op) {
        case UnaryOp::Neg: {
            const Value v = evalExpr(*node.operand);
            if (halted_) {
                return {};
            }
            if (v.kind == VKind::Int) {
                if (!types_.isSigned(types_.unwrapDistinct(t))) {
                    defect(node.span, "negation of an unsigned operand");
                    return {};
                }
                // Wrapping negation in the operand width (§32.7).
                return Value{VKind::Int, t, truncateBits(0ULL - v.bits, widthBytes(t)), 0.0};
            }
            if (v.kind == VKind::Float) {
                double d = -v.dbl;
                if (types_.info(types_.unwrapDistinct(t)).prim == ir::PrimKind::F32) {
                    d = static_cast<double>(static_cast<float>(d));
                }
                return Value{VKind::Float, t, 0, d};
            }
            defect(node.span, "negation of a non-numeric operand");
            return {};
        }
        case UnaryOp::Not: {
            const Value v = evalExpr(*node.operand);
            if (halted_) {
                return {};
            }
            if (v.kind != VKind::Int) {
                defect(node.span, "'!' applied to a non-bool operand");
                return {};
            }
            return boolValue(v.bits == 0);
        }
        case UnaryOp::BitNot: {
            const Value v = evalExpr(*node.operand);
            if (halted_) {
                return {};
            }
            if (v.kind != VKind::Int) {
                defect(node.span, "'~' applied to a non-integral operand");
                return {};
            }
            return Value{VKind::Int, t, truncateBits(~v.bits, widthBytes(t)), 0.0};
        }
        case UnaryOp::Deref: {
            const Value v = evalExpr(*node.operand);
            if (halted_) {
                return {};
            }
            if (v.kind != VKind::Ptr) {
                defect(node.span, "dereference of a non-pointer operand");
                return {};
            }
            const ir::TypeId pointee = pointeeOf(v.type);
            if (types_.isFunctionType(pointee)) {
                // v0.3 §16.10: `*p` on a function pointer is the function
                // pointer itself (the C rule), so `(*p)(args)` calls
                // through p's own value; the bits pass through unchanged.
                return Value{VKind::Ptr, t, v.bits, 0.0};
            }
            if (types_.isArray(types_.unwrapDistinct(pointee))) {
                // *p where p points to an array (a row): the value is the
                // row's address (the §4.4 decay shapes it at the wrapper).
                // v0.3: a distinct over an array row decays the same way.
                return Value{VKind::Ptr, pointee, v.bits, 0.0};
            }
            return loadScalar(v.bits, pointee, node.span);
        }
        case UnaryOp::AddrOf: {
            // v0.3 §16.10: `&f` on a function name is a function-pointer
            // VALUE, not a place address — semantic analysis records the
            // referenced function in AnalysisResult.functionValues (a plain
            // Ident, parentheses transparent like placeAddress below), and
            // the value follows the one fn-ptr convention stated at
            // fnPtrValue (functions have no cells in the vehicle).
            const AstNode* operand = node.operand.get();
            while (operand != nullptr && operand->kind == AstKind::Paren) {
                operand = static_cast<const Paren*>(operand)->inner.get();
            }
            if (operand != nullptr && operand->kind == AstKind::Ident) {
                const auto fnValue = analysis_.functionValues.find(operand);
                if (fnValue != analysis_.functionValues.end()) {
                    return fnPtrValue(fnValue->second, t);
                }
            }
            // The operand is a place (§29.5); its address is the value.
            const std::uint64_t address = placeAddress(*node.operand);
            if (halted_) {
                return {};
            }
            return Value{VKind::Ptr, t, address, 0.0};
        }
    }
    defect(node.span, "unknown unary operator");
    return {};
}

Value TreeInterpreter::evalBinary(const Binary& node) {
    if (node.lhs == nullptr || node.rhs == nullptr) {
        defect(node.span, "malformed binary expression");
        return {};
    }
    const ir::TypeId t = typeOf(node);
    const BinaryOp op = node.op;
    if (op == BinaryOp::And || op == BinaryOp::Or) {
        // §3.4 short-circuit: the lhs decides first.
        const Value lhs = evalExpr(*node.lhs);
        if (halted_) {
            return {};
        }
        if (lhs.kind != VKind::Int) {
            defect(node.span, "logical operator applied to a non-bool operand");
            return {};
        }
        if (op == BinaryOp::And && lhs.bits == 0) {
            return boolValue(false);
        }
        if (op == BinaryOp::Or && lhs.bits != 0) {
            return boolValue(true);
        }
        const Value rhs = evalExpr(*node.rhs);
        if (halted_) {
            return {};
        }
        if (rhs.kind != VKind::Int) {
            defect(node.span, "logical operator applied to a non-bool operand");
            return {};
        }
        return boolValue(rhs.bits != 0);
    }
    const Value lhs = evalExpr(*node.lhs);
    if (halted_) {
        return {};
    }
    const Value rhs = evalExpr(*node.rhs);
    if (halted_) {
        return {};
    }

    // Pointer operands (§4.4).
    const bool ptrL = lhs.kind == VKind::Ptr;
    const bool ptrR = rhs.kind == VKind::Ptr;
    if (ptrL || ptrR) {
        if (ptrL && ptrR) {
            switch (op) {
                case BinaryOp::Sub:
                    return pointerDifference(lhs, rhs, t);
                case BinaryOp::Eq:
                    return boolValue(lhs.bits == rhs.bits);
                case BinaryOp::Ne:
                    return boolValue(lhs.bits != rhs.bits);
                case BinaryOp::Lt:
                    return boolValue(lhs.bits < rhs.bits);
                case BinaryOp::Le:
                    return boolValue(lhs.bits <= rhs.bits);
                case BinaryOp::Gt:
                    return boolValue(lhs.bits > rhs.bits);
                case BinaryOp::Ge:
                    return boolValue(lhs.bits >= rhs.bits);
                default:
                    defect(node.span, "invalid operation on two pointer operands");
                    return {};
            }
        }
        // pointer ± integral, element-scaled; int + ptr only for addition.
        if (op != BinaryOp::Add && !(op == BinaryOp::Sub && ptrL)) {
            defect(node.span, "invalid pointer operand combination");
            return {};
        }
        const Value& pointer = ptrL ? lhs : rhs;
        const Value& index = ptrL ? rhs : lhs;
        if (index.kind != VKind::Int) {
            defect(node.span, "pointer arithmetic requires an integral operand");
            return {};
        }
        const std::uint64_t scaled = intAsU64(index) * elemSizeOf(pointer.type);
        const std::uint64_t address =
            op == BinaryOp::Add ? pointer.bits + scaled : pointer.bits - scaled;
        return Value{VKind::Ptr, t, address, 0.0};
    }

    if (lhs.kind == VKind::Int && rhs.kind == VKind::Int) {
        // COMPARISONS CLASSIFY BY THE OPERAND TYPE, not the Binary node's
        // type: semantic analysis records bool for every comparison
        // (semantic.cpp records `bool` for cmpEq/cmpRel), and bool is
        // unsigned — evaluating `i32 a = -5; a < 3` through the node type
        // would compare unsigned and yield false. The operand (lhs) type
        // carries the real signedness (the semantic layer adapted both
        // operands to one common type), so signed operands compare signed
        // and unsigned operands stay unsigned. Eq/Ne are bit patterns and
        // arithmetic keeps the node (= operand) result type, so those stay
        // on the node type; only Lt/Le/Gt/Ge reroute. Comparisons return
        // boolValue below, so the operand type supplies only width and
        // signedness on this path.
        if (op == BinaryOp::Lt || op == BinaryOp::Le || op == BinaryOp::Gt ||
            op == BinaryOp::Ge) {
            return evalIntBinary(op, lhs.type, lhs.bits, rhs.bits, node.span);
        }
        return evalIntBinary(op, t, lhs.bits, rhs.bits, node.span);
    }
    if (lhs.kind == VKind::Float && rhs.kind == VKind::Float) {
        return evalFloatBinary(op, t, lhs.dbl, rhs.dbl, node.span);
    }
    defect(node.span, "operand kinds do not agree");
    return {};
}

Value TreeInterpreter::evalIntBinary(BinaryOp op, ir::TypeId t, std::uint64_t a,
                                      std::uint64_t b, source::SourceSpan span) {
    const std::uint64_t width = widthBytes(t);
    // v0.3 §16.8: a distinct type's signedness is its representation's.
    const bool signedType = types_.isSigned(types_.unwrapDistinct(t));
    const auto intResult = [&](std::uint64_t bits) {
        return Value{VKind::Int, t, truncateBits(bits, width), 0.0};
    };
    switch (op) {
        case BinaryOp::Add:
            return intResult(a + b);
        case BinaryOp::Sub:
            return intResult(a - b);
        case BinaryOp::Mul:
            return intResult(a * b);
        case BinaryOp::Div: {
            if (b == 0) {
                trap(span, "division by zero");
                return {};
            }
            if (!signedType) {
                return intResult(a / b);
            }
            const std::int64_t ia = static_cast<std::int64_t>(signExtendBits(a, width));
            const std::int64_t ib = static_cast<std::int64_t>(signExtendBits(b, width));
            std::int64_t quotient = 0;
            if (ia == std::numeric_limits<std::int64_t>::min() && ib == -1) {
                quotient = ia;  // 2^63 wraps at the operand width (§32.7)
            } else {
                quotient = ia / ib;
            }
            return intResult(static_cast<std::uint64_t>(quotient));
        }
        case BinaryOp::Rem: {
            if (b == 0) {
                trap(span, "remainder by zero");
                return {};
            }
            if (!signedType) {
                return intResult(a % b);
            }
            const std::int64_t ia = static_cast<std::int64_t>(signExtendBits(a, width));
            const std::int64_t ib = static_cast<std::int64_t>(signExtendBits(b, width));
            std::int64_t remainder = 0;
            if (ia == std::numeric_limits<std::int64_t>::min() && ib == -1) {
                remainder = 0;  // the exact quotient wraps; the remainder is 0
            } else {
                remainder = ia % ib;
            }
            return intResult(static_cast<std::uint64_t>(remainder));
        }
        case BinaryOp::BitAnd:
            return intResult(a & b);
        case BinaryOp::BitOr:
            return intResult(a | b);
        case BinaryOp::BitXor:
            return intResult(a ^ b);
        case BinaryOp::Shl: {
            // Shift counts are masked to the operand width (x86_64 reference
            // profile behavior; a documented vehicle choice). A zero width
            // would underflow the mask (0*8 - 1 wraps), so it is routed to
            // the defect path instead (unreachable for a well-typed operand).
            if (width == 0) {
                defect(span, "shift on a zero-width operand type");
                return {};
            }
            const std::uint64_t count = b & (width * 8 - 1ULL);
            return intResult(a << count);
        }
        case BinaryOp::Shr: {
            if (width == 0) {
                defect(span, "shift on a zero-width operand type");
                return {};
            }
            const std::uint64_t count = b & (width * 8 - 1ULL);
            if (signedType) {
                return intResult(signExtendBits(a, width) >> count);  // arithmetic
            }
            return intResult(a >> count);  // logical
        }
        case BinaryOp::Eq:
            return boolValue(a == b);
        case BinaryOp::Ne:
            return boolValue(a != b);
        case BinaryOp::Lt:
        case BinaryOp::Le:
        case BinaryOp::Gt:
        case BinaryOp::Ge: {
            bool result = false;
            if (signedType) {
                const std::int64_t ia = static_cast<std::int64_t>(signExtendBits(a, width));
                const std::int64_t ib = static_cast<std::int64_t>(signExtendBits(b, width));
                if (op == BinaryOp::Lt) {
                    result = ia < ib;
                } else if (op == BinaryOp::Le) {
                    result = ia <= ib;
                } else if (op == BinaryOp::Gt) {
                    result = ia > ib;
                } else {
                    result = ia >= ib;
                }
            } else {
                if (op == BinaryOp::Lt) {
                    result = a < b;
                } else if (op == BinaryOp::Le) {
                    result = a <= b;
                } else if (op == BinaryOp::Gt) {
                    result = a > b;
                } else {
                    result = a >= b;
                }
            }
            return boolValue(result);
        }
        case BinaryOp::And:
        case BinaryOp::Or:
            break;  // short-circuited in evalBinary; unreachable here
    }
    defect(span, "logical operator reached integer evaluation");
    return {};
}

Value TreeInterpreter::evalFloatBinary(BinaryOp op, ir::TypeId t, double a, double b,
                                       source::SourceSpan span) {
    // v0.3 §16.8: the float shape comes from the representation.
    const bool isF32 =
        types_.info(types_.unwrapDistinct(t)).prim == ir::PrimKind::F32;
    const auto floatResult = [&](double d) {
        if (isF32) {
            d = static_cast<double>(static_cast<float>(d));  // single rounding
        }
        return Value{VKind::Float, t, 0, d};
    };
    switch (op) {
        case BinaryOp::Add:
            return floatResult(a + b);
        case BinaryOp::Sub:
            return floatResult(a - b);
        case BinaryOp::Mul:
            return floatResult(a * b);
        case BinaryOp::Div:
            // IEEE division: zero divisors produce inf/NaN, not a trap.
            return floatResult(a / b);
        case BinaryOp::Eq:
            return boolValue(a == b);
        case BinaryOp::Ne:
            return boolValue(a != b);
        case BinaryOp::Lt:
            return boolValue(a < b);
        case BinaryOp::Le:
            return boolValue(a <= b);
        case BinaryOp::Gt:
            return boolValue(a > b);
        case BinaryOp::Ge:
            return boolValue(a >= b);
        default:
            break;  // rem/bitwise/shift/logical are integral-only; unreachable
    }
    defect(span, "operator is not defined for floating operands");
    return {};
}

Value TreeInterpreter::evalAssign(const Assign& node) {
    if (node.target == nullptr || node.value == nullptr) {
        defect(node.span, "malformed assignment");
        return {};
    }
    const ir::TypeId t = typeOf(node);
    // §29.5: the target place's subexpressions are evaluated before the
    // stored value.
    const std::uint64_t address = placeAddress(*node.target);
    if (halted_) {
        return {};
    }
    const Value v = evalExpr(*node.value);
    if (halted_) {
        return {};
    }
    storeScalar(address, t, v, node.span);
    return v;  // the assignment expression yields the stored value
}

Value TreeInterpreter::evalCompoundAssign(const CompoundAssign& node) {
    if (node.target == nullptr || node.value == nullptr) {
        defect(node.span, "malformed compound assignment");
        return {};
    }
    if (node.op == AssignOp::Plain) {
        defect(node.span, "plain compound assignment operator");
        return {};
    }
    const ir::TypeId t = typeOf(node);
    const std::uint64_t address = placeAddress(*node.target);
    if (halted_) {
        return {};
    }
    const Value old = loadScalar(address, t, node.span);
    if (halted_) {
        return {};
    }
    const Value rhs = evalExpr(*node.value);
    if (halted_) {
        return {};
    }
    BinaryOp binOp = BinaryOp::Add;
    switch (node.op) {
        case AssignOp::Add: binOp = BinaryOp::Add; break;
        case AssignOp::Sub: binOp = BinaryOp::Sub; break;
        case AssignOp::Mul: binOp = BinaryOp::Mul; break;
        case AssignOp::Div: binOp = BinaryOp::Div; break;
        case AssignOp::Rem: binOp = BinaryOp::Rem; break;
        case AssignOp::BitAnd: binOp = BinaryOp::BitAnd; break;
        case AssignOp::BitOr: binOp = BinaryOp::BitOr; break;
        case AssignOp::BitXor: binOp = BinaryOp::BitXor; break;
        case AssignOp::Shl: binOp = BinaryOp::Shl; break;
        case AssignOp::Shr: binOp = BinaryOp::Shr; break;
        case AssignOp::Plain: break;  // guarded above
    }
    const VKind targetKind = kindOf(t);
    if (targetKind == VKind::Ptr) {
        if (binOp != BinaryOp::Add && binOp != BinaryOp::Sub) {
            defect(node.span, "compound pointer arithmetic operator");
            return {};
        }
        if (rhs.kind != VKind::Int) {
            defect(node.span, "compound pointer arithmetic requires an integral operand");
            return {};
        }
        const std::uint64_t scaled = intAsU64(rhs) * elemSizeOf(t);
        const std::uint64_t updated =
            binOp == BinaryOp::Add ? old.bits + scaled : old.bits - scaled;
        const Value result{VKind::Ptr, t, updated, 0.0};
        storeScalar(address, t, result, node.span);
        return result;
    }
    if (targetKind == VKind::Int && old.kind == VKind::Int && rhs.kind == VKind::Int) {
        const Value result = evalIntBinary(binOp, t, old.bits, rhs.bits, node.span);
        if (halted_) {
            return {};
        }
        storeScalar(address, t, result, node.span);
        return result;
    }
    if (targetKind == VKind::Float && old.kind == VKind::Float && rhs.kind == VKind::Float) {
        const Value result = evalFloatBinary(binOp, t, old.dbl, rhs.dbl, node.span);
        if (halted_) {
            return {};
        }
        storeScalar(address, t, result, node.span);
        return result;
    }
    defect(node.span, "compound assignment operand kinds do not agree");
    return {};
}

Value TreeInterpreter::evalIndex(const Index& node) {
    if (node.base == nullptr || node.index == nullptr) {
        defect(node.span, "malformed index expression");
        return {};
    }
    const Value base = evalExpr(*node.base);
    if (halted_) {
        return {};
    }
    const Value index = evalExpr(*node.index);
    if (halted_) {
        return {};
    }
    if (base.kind != VKind::Ptr || index.kind != VKind::Int) {
        defect(node.span, "indexing requires a pointer base and an integral index");
        return {};
    }
    const ir::TypeId pointee = pointeeOf(base.type);
    // p[i] is pointer-plus-index dereference, element-scaled by the
    // pointee's full layout size (§4.4; composites scale by their size).
    const std::uint64_t address = base.bits + intAsU64(index) * sizeOfType(pointee);
    if (types_.isArray(types_.unwrapDistinct(pointee))) {
        // A row of a multi-dimensional array: the value is the row's
        // address (the §4.4 decay shapes it at the wrapper). v0.3: a
        // distinct over an array row decays the same way.
        return Value{VKind::Ptr, pointee, address, 0.0};
    }
    return loadScalar(address, pointee, node.span);
}

Value TreeInterpreter::evalCall(const Call& node) {
    // v0.3 §16.10: a Call semantic analysis did NOT record in
    // resolvedCalls is an INDIRECT call — the callee expression evaluates
    // to a function-pointer value (`p(args)`, `(*p)(args)`, or a bare
    // function-name target) and is invoked through the same call machinery
    // (frames, the 4096-depth limit, extern emulation, traps). Every direct
    // call — overloads, generic instances, builtins — was resolved by
    // semantic analysis before the vehicle runs.
    const auto resolved = analysis_.resolvedCalls.find(&node);
    const semantic::FuncInfo* fn = nullptr;
    if (resolved != analysis_.resolvedCalls.end()) {
        fn = analysis_.findFunction(resolved->second);
        if (fn == nullptr) {
            defect(node.span, "resolved function is missing from the function table");
            return {};
        }
    } else {
        if (node.callee == nullptr) {
            defect(node.span, "malformed indirect call");
            return {};
        }
        // Deterministic order (documented in the file header): the callee
        // value first, then the target resolution, then the arguments.
        const Value callee = evalExpr(*node.callee);
        if (halted_) {
            return {};
        }
        if (callee.kind != VKind::Ptr ||
            !types_.isFnPtr(types_.unwrapDistinct(callee.type))) {
            defect(node.span, "indirect call target is not a function-pointer value");
            return {};
        }
        fn = functionForIndirectTarget(callee, node.span);
        if (halted_) {
            return {};
        }
    }
    // Arguments evaluate left to right (§29.6).
    std::vector<Value> args;
    args.reserve(node.args.size());
    for (const auto& arg : node.args) {
        if (arg == nullptr) {
            defect(node.span, "malformed argument");
            return {};
        }
        args.push_back(evalExpr(*arg));
        if (halted_) {
            return {};
        }
    }
    if (fn->isBuiltin || fn->decl == nullptr) {
        return callBuiltin(*fn, args, node.span);
    }
    return callUser(*fn, args, node.span);
}

const semantic::FuncInfo* TreeInterpreter::functionForIndirectTarget(
    const Value& callee, source::SourceSpan span) {
    // v0.3 §16.10: resolve the function index a fn-ptr value carries (the
    // convention stated at fnPtrValue — the raw ir::FunctionId, no arena
    // address). An uninitialized fn-ptr cell reads the deterministic zero
    // (FunctionId 0 is Invalid), and a garbage value can name no function:
    // both are the E6002 InterpBadFunctionValue trap — the only new trap
    // code; every other runtime failure keeps E6001.
    const semantic::FuncInfo* fn = nullptr;
    if (callee.bits <= std::numeric_limits<std::uint32_t>::max()) {
        fn = analysis_.findFunction(
            ir::FunctionId(static_cast<std::uint32_t>(callee.bits)));
    }
    if (fn == nullptr) {
        trapWithCode(span, diag::DiagCode::InterpBadFunctionValue,
                     "indirect call through function-pointer value " +
                         std::to_string(callee.bits) +
                         " which does not name a declared function");
    }
    return fn;
}

Value TreeInterpreter::applyConversion(const Value& v, ir::TypeId from, ir::TypeId to,
                                       source::SourceSpan span) {
    if (v.type != from) {
        defect(span, "conversion record does not match the evaluated value type");
        return v;
    }
    if (from == to) {
        return v;
    }
    // v0.3 §16.8: a distinct type and its representation convert by
    // reinterpreting the representation bits (the integer value or float
    // passes through); no implicit distinct<->repr mixing is emulated —
    // semantic analysis already rejected it. Classification below works on
    // the unwrapped representations while values keep their DECLARED
    // (possibly distinct) types.
    const ir::TypeId fromRepr = types_.unwrapDistinct(from);
    const ir::TypeId toRepr = types_.unwrapDistinct(to);
    // v0.2 §4.4: array place -> element pointer (the address is the value).
    if (types_.isArray(fromRepr) && types_.isPointer(toRepr)) {
        return Value{VKind::Ptr, to, v.bits, 0.0};
    }
    const bool fromPtr = types_.isPointer(fromRepr);
    const bool toPtr = types_.isPointer(toRepr);
    if (fromPtr && toPtr) {
        // Representation-preserving pointer move (VoidPtrToObjPtr,
        // Qualification, Identity per §29.7 and §4.4; v0.3 also the fn-ptr
        // move, which re-types the signature identity while carrying the
        // same function index).
        return Value{VKind::Ptr, to, v.bits, 0.0};
    }
    const ir::TypeRecord& fromRecord = types_.info(fromRepr);
    const ir::TypeRecord& toRecord = types_.info(toRepr);
    const bool fromUintptr =
        fromRecord.kind == ir::TypeKind::Prim && fromRecord.prim == ir::PrimKind::Uintptr;
    const bool toUintptr =
        toRecord.kind == ir::TypeKind::Prim && toRecord.prim == ir::PrimKind::Uintptr;
    if (fromPtr && toUintptr) {
        return Value{VKind::Int, to, v.bits, 0.0};  // pointer -> uintptr: the address
    }
    if (fromUintptr && toPtr) {
        return Value{VKind::Ptr, to, v.bits, 0.0};
    }
    if (fromPtr || toPtr) {
        defect(span, "unsupported pointer conversion pair");
        return v;
    }
    const bool fromFloat = types_.isFloat(fromRepr);
    const bool toFloat = types_.isFloat(toRepr);
    const bool toF32 = toRecord.kind == ir::TypeKind::Prim &&
                       toRecord.prim == ir::PrimKind::F32;
    if (!fromFloat && !toFloat) {
        // integral <-> integral: sign- or zero-extend from the source width,
        // then truncate to the target width (wrapping, §32.7).
        const std::uint64_t raw =
            types_.isSigned(fromRepr) ? signExtendBits(v.bits, widthBytes(from)) : v.bits;
        return Value{VKind::Int, to, truncateBits(raw, widthBytes(to)), 0.0};
    }
    if (!fromFloat && toFloat) {
        if (toF32) {
            // int -> f32 converts DIRECTLY (one rounding). Routing i64/u64
            // through double first can round twice for values outside
            // double's exact-integer range; the f64 target below keeps the
            // double conversion (exact widening for the stored payload).
            if (types_.isSigned(fromRepr)) {
                return Value{
                    VKind::Float, to, 0,
                    static_cast<double>(static_cast<float>(static_cast<std::int64_t>(
                        signExtendBits(v.bits, widthBytes(from)))))};
            }
            return Value{VKind::Float, to, 0,
                         static_cast<double>(static_cast<float>(v.bits))};
        }
        double d = 0.0;
        if (types_.isSigned(fromRepr)) {
            d = static_cast<double>(
                static_cast<std::int64_t>(signExtendBits(v.bits, widthBytes(from))));
        } else {
            d = static_cast<double>(v.bits);
        }
        return Value{VKind::Float, to, 0, d};
    }
    if (fromFloat && !toFloat) {
        // Documented saturating float->integral rule.
        return Value{VKind::Int, to, truncateBits(floatToBits(v.dbl), widthBytes(to)), 0.0};
    }
    double d = v.dbl;
    if (toF32) {
        d = static_cast<double>(static_cast<float>(d));
    }
    return Value{VKind::Float, to, 0, d};
}

Value TreeInterpreter::pointerDifference(const Value& lhs, const Value& rhs,
                                         ir::TypeId resultType) {
    // Result type i64 is recorded (docs/decisions.md pointer-subtraction row);
    // the scaling rule is an OPEN design point (§4.4): this vehicle implements
    // the C-family element count, byte difference for void* (element size 0).
    const std::uint64_t elem = elemSizeOf(lhs.type);
    const std::uint64_t wrapped = lhs.bits - rhs.bits;  // unsigned wrap = 2's complement delta
    std::int64_t delta = std::bit_cast<std::int64_t>(wrapped);
    if (elem != 0) {
        delta /= static_cast<std::int64_t>(elem);  // truncating toward zero
    }
    return Value{VKind::Int, resultType, static_cast<std::uint64_t>(delta), 0.0};
}

std::uint64_t TreeInterpreter::placeAddress(const AstNode& node) {
    if (halted_) {
        return 0;
    }
    const AstNode* place = &node;
    while (place->kind == AstKind::Paren) {
        const auto* paren = static_cast<const Paren*>(place);
        if (paren->inner == nullptr) {
            defect(place->span, "malformed parenthesized place");
            return 0;
        }
        place = paren->inner.get();
    }
    switch (place->kind) {
        case AstKind::Ident: {
            const auto& ident = static_cast<const Ident&>(*place);
            const FoundCell cell = findCell(ident.name);
            if (!cell.found) {
                defect(place->span, "name '" + ident.name + "' was not resolved at runtime");
                return 0;
            }
            return cell.address;
        }
        case AstKind::Unary: {
            const auto& unary = static_cast<const Unary&>(*place);
            if (unary.op != UnaryOp::Deref) {
                break;  // &x = ... is rejected by the semantic layer
            }
            if (unary.operand == nullptr) {
                defect(place->span, "malformed dereference place");
                return 0;
            }
            const Value pointer = evalExpr(*unary.operand);
            if (halted_) {
                return 0;
            }
            if (pointer.kind != VKind::Ptr) {
                defect(place->span, "dereference of a non-pointer place");
                return 0;
            }
            return pointer.bits;  // the place of *p is the address p holds
        }
        case AstKind::Index: {
            const auto& index = static_cast<const Index&>(*place);
            if (index.base == nullptr || index.index == nullptr) {
                defect(place->span, "malformed indexed place");
                return 0;
            }
            const Value base = evalExpr(*index.base);
            if (halted_) {
                return 0;
            }
            const Value idx = evalExpr(*index.index);
            if (halted_) {
                return 0;
            }
            if (base.kind != VKind::Ptr || idx.kind != VKind::Int) {
                defect(place->span, "indexed place requires a pointer base and an integral index");
                return 0;
            }
            const std::uint64_t address =
                base.bits + intAsU64(idx) * elemSizeOf(base.type);
            return address;  // wild results are caught by the access checks
        }
        case AstKind::Member: {
            // v0.2 `base.field` place: the base place's address plus the
            // member's layout offset (§36.3-36.5 via the reference profile).
            const auto& member = static_cast<const Member&>(*place);
            if (member.base == nullptr) {
                defect(place->span, "malformed member place");
                return 0;
            }
            // v0.3 §16.8: field lookup and offsets run on the representation.
            const ir::TypeId baseType = types_.unwrapDistinct(typeOf(*member.base));
            if (!types_.isStruct(baseType) && !types_.isUnion(baseType)) {
                defect(place->span, "member place base is not a struct or union");
                return 0;
            }
            const std::int64_t index = types_.memberIndex(baseType, member.member);
            if (index < 0) {
                defect(place->span,
                       "member '" + member.member + "' was not resolved at runtime");
                return 0;
            }
            const std::uint64_t base = placeAddress(*member.base);
            if (halted_) {
                return 0;
            }
            return base + memberOffsetOf(baseType, index);
        }
        default:
            break;
    }
    defect(node.span, "assignment target is not a place");
    return 0;
}

// ---- statements --------------------------------------------------------------------------

Flow TreeInterpreter::execStmt(const AstNode& stmt) {
    if (halted_) {
        return Flow::Normal;
    }
    if (frames_.empty()) {
        defect(stmt.span, "statement executed outside of an active frame");
        return Flow::Normal;
    }
    if (!spendStep(stmt.span)) {
        return Flow::Normal;
    }
    switch (stmt.kind) {
        case AstKind::Block: {
            const auto& block = static_cast<const Block&>(stmt);
            ScopeGuard scope(*this);
            for (const auto& inner : block.statements) {
                if (inner == nullptr) {
                    defect(stmt.span, "malformed block statement");
                    return Flow::Normal;
                }
                const Flow flow = execStmt(*inner);
                if (flow != Flow::Normal) {
                    return flow;
                }
                if (halted_) {
                    return Flow::Normal;
                }
            }
            return Flow::Normal;
        }
        case AstKind::VarDecl:
            return execVarDecl(static_cast<const VarDecl&>(stmt));
        case AstKind::If: {
            const auto& node = static_cast<const If&>(stmt);
            if (node.condition == nullptr) {
                defect(stmt.span, "malformed if statement");
                return Flow::Normal;
            }
            const Value condition = evalExpr(*node.condition);
            if (halted_) {
                return Flow::Normal;
            }
            if (condition.kind != VKind::Int) {
                defect(stmt.span, "condition is not bool-valued");
                return Flow::Normal;
            }
            if (condition.bits != 0) {
                return node.thenBranch != nullptr ? execStmt(*node.thenBranch)
                                                  : Flow::Normal;
            }
            return node.elseBranch != nullptr ? execStmt(*node.elseBranch) : Flow::Normal;
        }
        case AstKind::While: {
            const auto& node = static_cast<const While&>(stmt);
            if (node.condition == nullptr || node.body == nullptr) {
                defect(stmt.span, "malformed while statement");
                return Flow::Normal;
            }
            while (!halted_) {
                const Value condition = evalExpr(*node.condition);
                if (halted_) {
                    break;
                }
                if (condition.kind != VKind::Int) {
                    defect(stmt.span, "condition is not bool-valued");
                    return Flow::Normal;
                }
                if (condition.bits == 0) {
                    break;
                }
                const Flow flow = execStmt(*node.body);
                if (halted_) {
                    break;
                }
                if (flow == Flow::Break) {
                    break;
                }
                if (flow == Flow::Return) {
                    return Flow::Return;
                }
                // Continue / Normal: next iteration
            }
            return Flow::Normal;
        }
        case AstKind::For: {
            const auto& node = static_cast<const For&>(stmt);
            if (node.body == nullptr) {
                defect(stmt.span, "malformed for statement");
                return Flow::Normal;
            }
            ScopeGuard forScope(*this);  // the init declaration's scope
            if (node.init != nullptr) {
                const Flow init = execStmt(*node.init);
                if (init != Flow::Normal) {
                    return init;
                }
                if (halted_) {
                    return Flow::Normal;
                }
            }
            while (!halted_) {
                if (node.condition != nullptr) {
                    const Value condition = evalExpr(*node.condition);
                    if (halted_) {
                        break;
                    }
                    if (condition.kind != VKind::Int) {
                        defect(stmt.span, "condition is not bool-valued");
                        return Flow::Normal;
                    }
                    if (condition.bits == 0) {
                        break;
                    }
                }
                const Flow flow = execStmt(*node.body);
                if (halted_) {
                    break;
                }
                if (flow == Flow::Break) {
                    break;  // the step is not executed after a break
                }
                if (flow == Flow::Return) {
                    return Flow::Return;
                }
                // Continue / Normal: the step runs, then the next iteration.
                if (node.step != nullptr) {
                    (void)evalExpr(*node.step);  // value deliberately discarded
                }
            }
            return Flow::Normal;
        }
        case AstKind::Return: {
            const auto& node = static_cast<const Return&>(stmt);
            if (node.value != nullptr) {
                pendingReturn_ = evalExpr(*node.value);
            } else {
                pendingReturn_ = Value{};
            }
            return halted_ ? Flow::Normal : Flow::Return;
        }
        case AstKind::Break:
            return Flow::Break;
        case AstKind::Continue:
            return Flow::Continue;
        case AstKind::ExprStmt: {
            const auto& node = static_cast<const ExprStmt&>(stmt);
            if (node.expr == nullptr) {
                defect(stmt.span, "malformed expression statement");
                return Flow::Normal;
            }
            (void)evalExpr(*node.expr);  // value deliberately discarded
            return Flow::Normal;
        }
        default:
            defect(stmt.span, "unexpected statement node kind");
            return Flow::Normal;
    }
}

Flow TreeInterpreter::execVarDecl(const VarDecl& decl) {
    const auto info = analysis_.declaredVars.find(&decl);
    if (info == analysis_.declaredVars.end() || !ir::valid(info->second.type)) {
        defect(decl.span, "local declaration has no recorded type");
        return Flow::Normal;
    }
    const ir::TypeId t = info->second.type;
    const std::uint64_t cell = allocCell(decl.span, t);
    if (halted_) {
        return Flow::Normal;
    }
    // The initializer is evaluated before the name is bound, matching the
    // semantic layer (a shadowing initializer refers to the outer binding).
    Value initial;
    bool hasInitial = false;
    if (decl.init != nullptr) {
        initial = evalExpr(*decl.init);
        if (halted_) {
            return Flow::Normal;
        }
        hasInitial = true;
    }
    frames_.back().scopes.back().vars[decl.name] = Cell{cell, t};
    if (hasInitial) {
        storeScalar(cell, t, initial, decl.span);
    }
    return Flow::Normal;
}

// ---- calls ---------------------------------------------------------------------------------

Value TreeInterpreter::callUser(const semantic::FuncInfo& fn,
                                const std::vector<Value>& args, source::SourceSpan span) {
    if (fn.decl == nullptr) {
        defect(span, "builtin reached the user-call path");
        return {};
    }
    const FunctionDecl& decl = *fn.decl;
    if (decl.body == nullptr) {
        // The semantic layer registers bodyless declarations without a
        // diagnostic (documented contract gap); the vehicle reports the call.
        trap(span, "call to '" + fn.name + "' which has no body");
        return {};
    }
    if (frames_.size() >= kMaxCallDepth) {
        trap(span, "call depth limit of 4096 frames exceeded");
        return {};
    }
    // A frame's cells grow lazily (locals are declared as the body runs), so
    // the child frame starts above the parent's *current* extent: base + bump
    // of the deepest live frame (the stack start for the outermost call).
    const std::uint64_t parentExtent =
        frames_.empty() ? stackBase_ : frames_.back().base + frames_.back().bump;
    const std::uint64_t base = (parentExtent + kFrameAlign - 1) & ~(kFrameAlign - 1);
    if (base + kCellSize > stackEnd_) {
        trap(span, "simulated stack exhausted");
        return {};
    }
    frames_.emplace_back();
    Frame& frame = frames_.back();
    frame.base = base;
    frame.bump = 0;
    frame.scopes.emplace_back();  // parameter scope
    FrameGuard frameGuard(*this);

    // Parameters: one cell each; the caller-side conversion records already
    // shaped the argument values to the parameter types (§29.7).
    for (std::size_t i = 0; i < fn.paramTypes.size(); ++i) {
        const ir::TypeId paramType = fn.paramTypes[i];
        const std::uint64_t cell = allocCell(span, paramType);
        if (halted_) {
            return {};
        }
        Value value = i < args.size() ? args[i] : zeroValue(paramType);
        storeScalar(cell, paramType, value, span);
        if (halted_) {
            return {};
        }
        if (i < fn.paramNames.size() && !fn.paramNames[i].empty()) {
            frame.scopes.back().vars[fn.paramNames[i]] = Cell{cell, paramType};
        }
    }

    const Flow flow = execStmt(*decl.body);
    if (halted_) {
        return {};
    }
    Value result = zeroValue(fn.returnType);
    if (flow == Flow::Return) {
        result = pendingReturn_;
        pendingReturn_ = Value{};
    } else if (flow != Flow::Normal) {
        // break/continue outside a loop is rejected by the semantic layer.
        defect(span, "control transfer escaped its loop");
        return {};
    } else {
        // Falling off the end of a non-void function: no missing-return
        // diagnostic exists in v0.1; the vehicle returns a deterministic zero.
    }
    return result;
}

Value TreeInterpreter::callBuiltin(const semantic::FuncInfo& fn,
                                    const std::vector<Value>& args,
                                    source::SourceSpan span) {
    if (fn.isExtern) {
        return callExtern(fn, args, span);
    }
    if (fn.name == "Malloc") {
        if (args.size() != 1 || args[0].kind != VKind::Int) {
            defect(span, "Malloc requires one size argument");
            return {};
        }
        return builtinMalloc(fn, args[0].bits);
    }
    if (fn.name == "Realloc") {
        if (args.size() != 2 || args[0].kind != VKind::Ptr || args[1].kind != VKind::Int) {
            defect(span, "Realloc requires a pointer and a size argument");
            return {};
        }
        return builtinRealloc(fn, args[0].bits, args[1].bits, span);
    }
    if (fn.name == "Free") {
        if (args.size() != 1 || args[0].kind != VKind::Ptr) {
            defect(span, "Free requires one pointer argument");
            return {};
        }
        builtinFree(args[0].bits, span);
        return zeroValue(fn.returnType);  // void
    }
    defect(span, "unknown builtin '" + fn.name + "'");
    return {};
}

Value TreeInterpreter::builtinMalloc(const semantic::FuncInfo& fn, std::uint64_t requested) {
    // docs/decisions.md "Memory in interpreter": bump arena; null at
    // exhaustion. Malloc(0): §6.2 leaves it to the runtime contract; this
    // vehicle returns a distinct non-null pointer and reserves one byte of
    // slop so distinct zero-size blocks do not alias. Blocks read as zero:
    // the arena is never reused, so no stale byte can leak into a block.
    const std::uint64_t bytes = requested == 0 ? 1 : requested;
    const std::uint64_t address = (heapBump_ + kMallocAlign - 1) & ~(kMallocAlign - 1);
    if (address > heapEnd_ || bytes > heapEnd_ - address) {
        return Value{VKind::Ptr, fn.returnType, 0, 0.0};  // null at exhaustion (§6.2)
    }
    heapBump_ = address + bytes;
    liveBlocks_.emplace(address, requested);
    return Value{VKind::Ptr, fn.returnType, address, 0.0};
}

Value TreeInterpreter::builtinRealloc(const semantic::FuncInfo& fn,
                                      std::uint64_t oldPointer, std::uint64_t requested,
                                      source::SourceSpan span) {
    if (oldPointer == 0) {
        return builtinMalloc(fn, requested);  // C-family: realloc(null, n) == malloc(n)
    }
    if (freedBlocks_.find(oldPointer) != freedBlocks_.end()) {
        trap(span, "realloc of address " + std::to_string(oldPointer) +
                       " that was already freed");
        return {};
    }
    const auto live = liveBlocks_.find(oldPointer);
    if (live == liveBlocks_.end()) {
        trap(span, "realloc of address " + std::to_string(oldPointer) +
                       " that Malloc did not return");
        return {};
    }
    const std::uint64_t oldSize = live->second;
    const Value fresh = builtinMalloc(fn, requested);
    if (fresh.bits == 0) {
        return fresh;  // exhaustion: the original stays valid (§6.2)
    }
    copyBytes(fresh.bits, oldPointer, oldSize < requested ? oldSize : requested, span);
    if (halted_) {
        return {};
    }
    liveBlocks_.erase(oldPointer);
    freedBlocks_.insert(oldPointer);  // the old block is conceptually freed
    return fresh;
}

void TreeInterpreter::builtinFree(std::uint64_t pointer, source::SourceSpan span) {
    if (pointer == 0) {
        return;  // Free(null) is a no-op (§6.2)
    }
    if (freedBlocks_.find(pointer) != freedBlocks_.end()) {
        trap(span, "double free of address " + std::to_string(pointer));
        return;
    }
    freedBlocks_.insert(pointer);
    liveBlocks_.erase(pointer);
    // Any other free is accepted as a no-op (docs/decisions.md "Memory in
    // interpreter" row); the bump arena never reuses addresses, so a freed
    // block can never be reallocated.
}

// v0.2: emulated extern "C" surface (docs/decisions.md interpreter row):
// puts, putchar, and strlen run against the simulated arena; every other
// extern symbol is a reported vehicle limitation (native compilation is
// the owner-reserved backend, so the vehicle cannot resolve real symbols).
Value TreeInterpreter::callExtern(const semantic::FuncInfo& fn,
                                  const std::vector<Value>& args,
                                  source::SourceSpan span) {
    if (fn.name == "puts") {
        if (args.size() != 1 || args[0].kind != VKind::Ptr) {
            defect(span, "puts requires one pointer argument");
            return {};
        }
        const std::string text = readCString(args[0].bits, span);
        if (halted_) {
            return {};
        }
        std::fputs(text.c_str(), stdout);
        std::fputc('\n', stdout);
        return Value{VKind::Int, fn.returnType, 0, 0.0};
    }
    if (fn.name == "putchar") {
        if (args.size() != 1 || args[0].kind != VKind::Int) {
            defect(span, "putchar requires one integer argument");
            return {};
        }
        const int ch = static_cast<int>(args[0].bits & 0xFFu);
        // C putchar contract: the written byte, or EOF (-1) on failure — the
        // actual fputc return value propagates as the returned i32 instead of
        // always reporting the byte.
        const int written = std::fputc(ch, stdout);
        return Value{VKind::Int, fn.returnType,
                     truncateBits(static_cast<std::uint64_t>(
                                      static_cast<std::int64_t>(written)),
                                  widthBytes(fn.returnType)),
                     0.0};
    }
    if (fn.name == "strlen") {
        if (args.size() != 1 || args[0].kind != VKind::Ptr) {
            defect(span, "strlen requires one pointer argument");
            return {};
        }
        const std::string text = readCString(args[0].bits, span);
        if (halted_) {
            return {};
        }
        return Value{VKind::Int, fn.returnType, text.size(), 0.0};
    }
    trap(span, "extern function '" + fn.name +
                   "' is not emulated by the interpreter test vehicle " +
                   "(documented limitation: puts, putchar, strlen only)");
    return {};
}

std::string TreeInterpreter::readCString(std::uint64_t address,
                                          source::SourceSpan span) {
    // Reads until the terminating NUL; the arena is a fixed vector, so the
    // scan is bounds-checked against its size (never reads past the end).
    // The first byte goes through the same E6001 trap taxonomy as every
    // other memory read (null / reserved / out-of-arena); the callers
    // observe the trap through the halted flag.
    std::string out;
    const std::uint64_t size = static_cast<std::uint64_t>(mem_.size());
    if (!checkAccess(address, 1, span)) {
        return out;  // trapped (null, reserved, or out-of-arena address)
    }
    std::uint64_t cursor = address;
    while (cursor < size && mem_[static_cast<std::size_t>(cursor)] != 0) {
        out.push_back(static_cast<char>(mem_[static_cast<std::size_t>(cursor)]));
        ++cursor;
    }
    return out;
}

// ---- program setup and entry ---------------------------------------------------------------

void TreeInterpreter::setupGlobals() {
    // v0.2: every global (and every synthesized string-literal global) is
    // sized by its declared type through the reference layout service
    // (§34.3/§36); cells keep the 8-byte allocation granularity.
    const auto cellBytes = [this](ir::TypeId type) {
        const std::uint64_t size = sizeOfType(type);
        const std::uint64_t rounded =
            (size + kCellSize - 1) & ~(kCellSize - 1);
        return rounded < kCellSize ? kCellSize : rounded;
    };
    std::uint64_t globalBytes = 0;
    for (const auto& decl : unit_.decls) {
        if (decl == nullptr || decl->kind != AstKind::GlobalVarDecl) {
            continue;
        }
        const auto* global = static_cast<const GlobalVarDecl*>(decl.get());
        const auto info = analysis_.declaredVars.find(global);
        if (info != analysis_.declaredVars.end() && ir::valid(info->second.type)) {
            globalBytes += cellBytes(info->second.type);
        }
    }
    // String-literal globals: u8[len+1] each.
    for (const auto& [symbol, bytes] : analysis_.stringData) {
        (void)symbol;
        globalBytes += cellBytes(types_.array(types_.prim(ir::PrimKind::U8),
                                               bytes.size() + 1));
    }
    stackBase_ = (kNullZone + globalBytes + kFrameAlign - 1) & ~(kFrameAlign - 1);
    stackEnd_ = stackBase_ + kStackSize;
    heapBump_ = stackEnd_;
    heapEnd_ = stackEnd_ + kHeapSize;
    mem_.assign(static_cast<std::size_t>(heapEnd_), 0);

    // Bind every global cell first (the semantic layer pre-registers all
    // names in pass A), then run initializers in declaration order: a global
    // referenced before its initializer has run reads its zero cell.
    std::uint64_t next = kNullZone;
    std::vector<const GlobalVarDecl*> ordered;
    for (const auto& decl : unit_.decls) {
        if (decl == nullptr || decl->kind != AstKind::GlobalVarDecl) {
            continue;
        }
        const auto* global = static_cast<const GlobalVarDecl*>(decl.get());
        const auto info = analysis_.declaredVars.find(global);
        if (info == analysis_.declaredVars.end() || !ir::valid(info->second.type)) {
            defect(global->span, "global declaration has no recorded type");
            return;
        }
        globals_[global->name] = Cell{next, info->second.type};
        next += cellBytes(info->second.type);
        ordered.push_back(global);
    }
    // String-literal data cells: bytes plus the terminating NUL, in the
    // deterministic first-use order of the analysis record.
    for (const auto& [symbol, bytes] : analysis_.stringData) {
        const ir::TypeId type =
            types_.array(types_.prim(ir::PrimKind::U8), bytes.size() + 1);
        if (!checkAccess(next, bytes.size() + 1, unit_.span)) {
            return;
        }
        for (std::size_t i = 0; i < bytes.size(); ++i) {
            mem_[static_cast<std::size_t>(next + i)] =
                static_cast<std::uint8_t>(bytes[i]);
        }
        mem_[static_cast<std::size_t>(next + bytes.size())] = 0;  // NUL
        stringCells_.emplace(static_cast<std::uint32_t>(symbol),
                             Cell{next, type});
        next += cellBytes(type);
    }
    for (const GlobalVarDecl* global : ordered) {
        if (global->init == nullptr) {
            continue;  // zero-initialized (docs/decisions.md globals row)
        }
        const Value value = evalExpr(*global->init);
        if (halted_) {
            return;
        }
        const auto cell = globals_.find(global->name);
        if (cell == globals_.end()) {
            defect(global->span, "global binding disappeared");
            return;
        }
        storeScalar(cell->second.address, cell->second.type, value, global->span);
        if (halted_) {
            return;
        }
    }
}

InterpreterResult TreeInterpreter::run() {
    setupGlobals();
    if (halted_) {
        return {halt_, 0};
    }
    const semantic::FuncInfo* mainFn = analysis_.findFunction(analysis_.mainId);
    if (mainFn == nullptr || mainFn->decl == nullptr) {
        defect(unit_.span, "'main' was not resolved to a user function");
        return {halt_, 0};
    }
    // main takes no parameters in v0.1; any declared parameters would receive
    // zero-initialized cells (defensive, matches the driver contract).
    const Value status = callUser(*mainFn, {}, mainFn->span);
    if (halted_) {
        return {halt_, 0};
    }
    if (types_.isVoid(mainFn->returnType)) {
        return {InterpOutcome::Completed, 0};
    }
    // i32 entry point (docs/decisions.md): the program's own status — a
    // negative value is a Completed outcome carried structurally, never a
    // sentinel; the OS process status applies (POSIX & 0xFF: -1 -> 255).
    return {InterpOutcome::Completed,
            static_cast<int>(static_cast<std::int32_t>(
                static_cast<std::uint32_t>(status.bits)))};
}

}  // namespace

InterpreterResult runInterpreter(const frontend::TranslationUnit& unit,
                                 const semantic::AnalysisResult& analysis,
                                 ir::TypeTable& types,
                                 diag::DiagnosticEngine& diags) {
    TreeInterpreter interpreter(unit, analysis, types, diags);
    return interpreter.run();
}

}  // namespace infinity::driver
