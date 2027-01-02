// Semantic analysis: name resolution, type checking, inference, conversions.
// Contract basis: compiler/semantic/semantic.hpp (primary contract); INFINITY
// Design Document v0.4 §3.2/§16.3 (type-first declarations, auto), §3.2/§16.4
// (const), §4.4/§16.5 (postfix pointers, void*, pointer arithmetic), §6.2
// (Malloc/Realloc/Free), §16.2 (literal typing/inference), §27.4 (front-end
// duties before LogicalIR), §29.4-29.7 (value categories, place/value
// distinction, explicit conversion records), §38.8 (entry point). v0.3
// additions (§25 Phase 3, advanced type system): §16.3 (auto infers the
// selected overload's return type), §16.8 (type aliases and distinct types),
// §16.10 (function-pointer types, function values, indirect calls), §4.5
// (function values), §16.9 (generic instances reach this pass as concrete
// declarations carrying rendered instance names such as "Maximum<i32>").
// Implementation choices for OPEN items are recorded in the docs/decisions.md
// ledgers (v0.1: integer literal i32/u64 defaults, float f64 default with
// f32 adaptation, lossless literal adaptation, pointer subtraction i64,
// void* assignment, definite-assignment warning; v0.3: the advanced type
// system rows).
// IC23-PX: no exceptions, RAII, strict diagnostics.
#include "compiler/semantic/semantic.hpp"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace infinity::semantic {
namespace {

using frontend::Assign;
using frontend::AssignOp;
using frontend::AstKind;
using frontend::AstNode;
using frontend::AstTypeRef;
using frontend::Binary;
using frontend::BinaryOp;
using frontend::Block;
using frontend::BoolLit;
using frontend::Break;
using frontend::Call;
using frontend::CastAs;
using frontend::CharLit;
using frontend::CompoundAssign;
using frontend::Continue;
using frontend::DistinctTypeDecl;
using frontend::EnumDecl;
using frontend::EnumeratorDecl;
using frontend::ExprStmt;
using frontend::ExternFnDecl;
using frontend::FieldDecl;
using frontend::FloatLit;
using frontend::For;
using frontend::FunctionDecl;
using frontend::GlobalVarDecl;
using frontend::Ident;
using frontend::If;
using frontend::Index;
using frontend::IntLit;
using frontend::Member;
using frontend::NullLit;
using frontend::ParamDecl;
using frontend::Paren;
using frontend::Return;
using frontend::StrLit;
using frontend::StructDecl;
using frontend::TranslationUnit;
using frontend::TypeAliasDecl;
using frontend::Unary;
using frontend::UnaryOp;
using frontend::UnionDecl;
using frontend::VarDecl;
using frontend::While;

constexpr std::uint64_t kI32Max = 0x7FFFFFFFULL;               // 2^31 - 1
constexpr std::uint64_t kI64NegBound = 1ULL << 63;             // 2^63
constexpr std::uint64_t kF64ExactMax = 1ULL << 53;             // 2^53
constexpr std::uint64_t kF32ExactMax = 1ULL << 24;             // 2^24

// An integer literal possibly under a unary minus, used for literal typing
// and lossless adaptation (docs/decisions.md literal rows).
struct LiteralValue {
    std::uint64_t value{0};
    bool negated{false};
};

class Analyzer {
public:
    Analyzer(const TranslationUnit& unit, ir::TypeTable& types,
             const source::SourceManager& sources, diag::DiagnosticEngine& engine)
        : unit_(unit), types_(types), sources_(sources), engine_(engine),
          result_(std::make_unique<AnalysisResult>()) {}

    std::unique_ptr<AnalysisResult> run();

private:
    // ---- diagnostics ------------------------------------------------------
    void errorAt(diag::DiagCode code, source::SourceSpan span, std::string message,
                 std::vector<diag::DiagnosticNote> notes = {}) {
        engine_.report(diag::Severity::Error, code, span, std::move(message),
                        std::move(notes));
    }

    void warnAt(diag::DiagCode code, source::SourceSpan span, std::string message,
                std::vector<diag::DiagnosticNote> notes = {}) {
        engine_.report(diag::Severity::Warning, code, span, std::move(message),
                        std::move(notes));
    }

    // ---- symbols and scopes -------------------------------------------------
    ir::SymbolId addSymbol(const std::string& name, ir::TypeId type, SymbolKind kind,
                            bool isConst, source::SourceSpan span) {
        VarInfo info;
        info.id = ir::SymbolId(static_cast<std::uint32_t>(symbols_.size() + 1));
        info.name = name;
        info.type = type;
        info.kind = kind;
        info.isConst = isConst;
        info.span = span;
        symbols_.push_back(info);
        // Globals are zero-initialized (docs/decisions.md) and parameters are
        // always assigned; only locals start unassigned.
        assigned_.push_back(kind == SymbolKind::Local ? 0 : 1);
        return info.id;
    }

    const VarInfo& symbol(ir::SymbolId id) const {
        return symbols_[static_cast<std::size_t>(id) - 1];
    }
    VarInfo& symbolMut(ir::SymbolId id) {
        return symbols_[static_cast<std::size_t>(id) - 1];
    }

    struct Found {
        bool found{false};
        bool isVar{false};
        ir::SymbolId symbol{ir::SymbolId::Invalid};
        ir::FunctionId function{ir::FunctionId::Invalid};
        const EnumConstInfo* enumConst{nullptr};  // v0.2 enumerator
        // v0.3: the name's overload set in declaration order when the name
        // resolved into the function namespace. The set is stable (the map
        // is node-based and never erased), so the pointer stays valid.
        const std::vector<ir::FunctionId>* overloads{nullptr};
    };

    // Lexical lookup: innermost variable scope outward, then enumerator
    // constants, then the function namespace (user functions, externs, and
    // builtins). Locals may shadow enumerators and functions.
    Found lookup(const std::string& name) const {
        Found out;
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
            const auto hit = it->vars.find(name);
            if (hit != it->vars.end()) {
                out.found = true;
                out.isVar = true;
                out.symbol = hit->second;
                return out;
            }
        }
        const auto en = result_->enumConstants.find(name);
        if (en != result_->enumConstants.end()) {
            out.found = true;
            out.isVar = false;
            out.enumConst = &en->second;
            return out;
        }
        const auto fn = functionNames_.find(name);
        if (fn != functionNames_.end()) {
            out.found = true;
            out.isVar = false;
            out.function = fn->second;
            const auto set = overloadSets_.find(name);
            if (set != overloadSets_.end()) {
                out.overloads = &set->second;
            }
        }
        return out;
    }

    // ---- types ---------------------------------------------------------------
    // Resolves a source type reference to a TypeId. Composite references
    // resolve through the declared-type registry; unknown names are
    // diagnosed. v0.2: `span` locates the diagnostic.
    // v0.3: a bare NAMED reference resolves through the alias/distinct
    // registry (Design §16.8; alias first, then distinct; bare composite
    // tags are still not accepted — the elaborated form is required,
    // recorded in docs/decisions.md), and a function-pointer reference
    // `ret(*)(params)` builds the structural Function record plus the one
    // pointer level over it (Design §16.10).
    ir::TypeId resolveTypeRef(const AstTypeRef& ref, source::SourceSpan span) {
        if (ref.isFnPtr) {
            return resolveFnPtrRef(ref, span);
        }
        return resolveBaseRef(ref, span);
    }

    // The non-function-pointer part of a type reference: primitive, named,
    // or elaborated composite base plus postfix pointer depth.
    ir::TypeId resolveBaseRef(const AstTypeRef& ref, source::SourceSpan span) {
        ir::TypeId base = ir::TypeId::Invalid;
        if (ref.isNamed) {
            // v0.3 named reference (§16.8). Type arguments reaching semantic
            // analysis mean the generics pass did not rewrite the
            // instantiation: real generic references carry explicit type
            // arguments and are expanded into concrete declarations before
            // this pass (§16.9, compiler/semantic/generics.hpp), so this is
            // an unknown name.
            if (!ref.typeArgs.empty()) {
                errorAt(diag::DiagCode::SemanticUnknownName, span,
                        "generic instantiation '" + ref.namedName +
                            "<...>' must name a generic; real instantiations "
                            "are rewritten by the generics pass");
                return ir::TypeId::Invalid;
            }
            const auto alias = typeAliases_.find(ref.namedName);
            if (alias != typeAliases_.end()) {
                base = alias->second;  // transparent: no new identity
            } else {
                const auto distinct = distinctTypes_.find(ref.namedName);
                if (distinct == distinctTypes_.end()) {
                    errorAt(diag::DiagCode::SemanticUnknownName, span,
                            "unknown type '" + ref.namedName + "'");
                    return ir::TypeId::Invalid;
                }
                base = distinct->second;
            }
        } else if (ref.isCompositeRef) {
            const auto it = compositeTypes_.find(ref.compositeName);
            if (it == compositeTypes_.end()) {
                errorAt(diag::DiagCode::SemanticUnknownName, span,
                        "unknown type '" + ref.compositeName + "'");
                return ir::TypeId::Invalid;
            }
            base = it->second;
        } else {
            base = types_.prim(ref.prim);
        }
        for (std::uint8_t i = 0; i < ref.pointerDepth; ++i) {
            // `const T*` qualifies the base pointee (Design §3.2); repeated
            // asterisks are plain indirection levels (§4.4).
            base = types_.pointerTo(base, i == 0 && ref.isConstPointer);
        }
        return base;
    }

    // v0.3 function-pointer type `ret(*)(params)` (Design §16.10, recorded):
    // the reference carries the return type in its own prim/named/composite
    // parts and pointerDepth (the `(*)` itself contributes the one pointer
    // level added here); fnParamTypes resolve recursively — parameters may
    // themselves be named or function-pointer references.
    ir::TypeId resolveFnPtrRef(const AstTypeRef& ref, source::SourceSpan span) {
        // `auto` as the fn-ptr return carrier (E3011 family, the same rule
        // as a function's return type): the parser accepts the spelling
        // `auto(*)(params)`, and without this check the ref's default prim
        // (void) would silently build a void fn-ptr.
        if (ref.isAuto) {
            errorAt(diag::DiagCode::SemanticAutoNeedsInit, span,
                    "'auto' is not a valid function-pointer return type: a "
                    "return type has no initializer to infer from");
            return ir::TypeId::Invalid;
        }
        // `const` on a function-pointer type is a recorded v0.3 diagnostic
        // (the ast.hpp contract; the parser also rejects it — belt and
        // braces).
        if (ref.isConst || ref.isConstPointer) {
            errorAt(diag::DiagCode::SemanticTypeMismatch, span,
                    "'const' cannot qualify a function-pointer type");
            return ir::TypeId::Invalid;
        }
        const ir::TypeId ret = resolveBaseRef(ref, span);
        if (ret == ir::TypeId::Invalid) {
            return ir::TypeId::Invalid;
        }
        // The v0.2 by-value aggregate restriction covers fn-ptr signatures
        // exactly as function declarations (recorded).
        rejectAggregateByValue(ret, span, "function-pointer return type");
        std::vector<ir::TypeId> params;
        params.reserve(ref.fnParamTypes.size());
        for (const AstTypeRef& param : ref.fnParamTypes) {
            const ir::TypeId pt = resolveTypeRef(param, param.span);
            if (pt == ir::TypeId::Invalid) {
                return ir::TypeId::Invalid;
            }
            rejectAggregateByValue(pt, param.span,
                                   "function-pointer parameter type");
            params.push_back(pt);
        }
        const ir::TypeId fn = types_.functionType(ret, params);
        // The fn-ptr VALUE type: one (never const-pointee) pointer over the
        // structurally interned Function record; identical `ret(*)(params)`
        // spellings and identical function signatures intern to one TypeId.
        return types_.pointerTo(fn, false);
    }

    // Applies postfix array declarator dims (Design §4.4:
    // `i32 m[4][5]` is array 4 of array 5 of i32). Counts must be in
    // [1, 2^32-1]; the aggregate total (element count product, and the
    // byte size of the base) must stay inside the u32 span model — rejected
    // here at the type boundary (wave 3: the layout service SATURATES to
    // 0xFFFFFFFF rather than detecting, so a global array with a saturated
    // size was silently under-allocated). Wave 4 closes the recorded
    // residual gap: aggregate (struct/union) bases now use a CONSERVATIVE
    // byte-size upper bound computed from the type table alone (the exact
    // layout is the target layout service's, which the semantic layer does
    // not own — no reconciliation is invented); the bound sums the member
    // bounds plus one alignment-slack unit (8) per member, so bound >=
    // exact for every DEFINED composite under the reference natural-
    // alignment layout (alignment never exceeds 8 there). The check
    // therefore rejects every saturating aggregate and may, fail-closed,
    // also reject an exact-fit boundary case with heavy padding near 2^32 —
    // recorded as the conservative rule (docs/decisions.md "Wave 4").
    ir::TypeId applyDims(ir::TypeId base, const std::vector<std::uint64_t>& dims,
                         source::SourceSpan span) {
        if (dims.empty()) {
            return base;
        }
        // Conservative byte-size upper bound of the base type, from the
        // type table alone: prim/enum/pointer are exact (prim rounds UP to
        // whole bytes — bool is 1 bit / 1 byte); arrays multiply; structs
        // add each member's bound plus one alignment-slack unit per member;
        // unions take the max member bound plus one slack unit. kHuge caps
        // the arithmetic (saturated results stay >= kHuge); termination is
        // the composite completeness invariant (no by-value cycles).
        constexpr std::uint64_t kHuge = 0x1000000000000000ULL;
        const auto boundBytes = [this](ir::TypeId t) {
            const auto walk = [this](ir::TypeId ty, auto&& self) -> std::uint64_t {
                if (types_.isDistinct(ty)) {
                    ty = types_.unwrapDistinct(ty);
                }
                const ir::TypeRecord& rec = types_.info(ty);
                switch (rec.kind) {
                    case ir::TypeKind::Prim: {
                        // Review-wave fix: ceil division — bool is 1 BIT but
                        // occupies 1 BYTE of storage (the layout service's
                        // sizeOfScalar(Bool) = 1); bits/8 truncated to 0 and
                        // falsely rejected legal bool arrays.
                        const std::uint32_t bits = types_.scalarBits(ty);
                        return (bits + 7u) / 8u;
                    }
                    case ir::TypeKind::Pointer:
                    case ir::TypeKind::Function:
                        return 8u;
                    case ir::TypeKind::Enum:
                        return 4u;
                    case ir::TypeKind::Distinct:
                        return kHuge;  // unwrapped above; unreachable
                    case ir::TypeKind::Array: {
                        if (!ir::valid(rec.elem) || rec.count == 0u) {
                            return kHuge;
                        }
                        const std::uint64_t elem = self(rec.elem, self);
                        if (elem == 0u || elem >= kHuge ||
                            rec.count > kHuge / elem) {
                            return kHuge;
                        }
                        return elem * rec.count;
                    }
                    case ir::TypeKind::Struct: {
                        std::uint64_t total = 0u;
                        for (const ir::TypeId member : rec.members) {
                            const std::uint64_t m = self(member, self);
                            if (m >= kHuge || total > kHuge - m - 8u) {
                                return kHuge;
                            }
                            total += m + 8u;  // member bound + alignment slack
                        }
                        return total;
                    }
                    case ir::TypeKind::Union: {
                        std::uint64_t max = 0u;
                        for (const ir::TypeId member : rec.members) {
                            max = std::max(max, self(member, self));
                        }
                        return max >= kHuge ? kHuge : max + 8u;
                    }
                }
                return kHuge;
            };
            return walk(t, walk);
        };
        const std::uint64_t elemBytes = boundBytes(base);
        // A composite base whose walk yields zero is an INCOMPLETE type
        // (empty composites are rejected at definition; defined composites
        // always yield >= 1) — the array-over-incomplete shape reports the
        // completeness diagnostic (E3013, the same class the non-array
        // spelling of the program reports) instead of a spurious span-model
        // overflow (review-wave fix: diagnostic class only; both close).
        {
            ir::TypeId walkBase = base;
            if (types_.isDistinct(walkBase)) {
                walkBase = types_.unwrapDistinct(walkBase);
            }
            const ir::TypeRecord& baseRec = types_.info(walkBase);
            if (elemBytes == 0u &&
                (baseRec.kind == ir::TypeKind::Struct ||
                 baseRec.kind == ir::TypeKind::Union)) {
                errorAt(diag::DiagCode::SemanticIncompleteType, span,
                        "array element type is not complete");
                return ir::TypeId::Invalid;
            }
        }
        std::uint64_t elements = 1u;
        bool productOverflow = false;
        for (const std::uint64_t dim : dims) {
            if (productOverflow || dim == 0u || dim > 0xFFFFFFFFULL) {
                break;  // malformed dims are reported by the build loop below
            }
            if (elements > 0xFFFFFFFFULL / dim) {
                productOverflow = true;
                break;
            }
            elements *= dim;
        }
        const bool bytesOverflow =
            !productOverflow &&
            (elemBytes == 0u || elements > 0xFFFFFFFFULL / elemBytes);
        if (productOverflow || bytesOverflow) {
            errorAt(diag::DiagCode::SemanticBadArraySize, span,
                    "aggregate size overflows the u32 span model");
            return ir::TypeId::Invalid;
        }
        ir::TypeId type = base;
        for (std::size_t i = dims.size(); i-- > 0;) {
            if (dims[i] == 0 || dims[i] > 0xFFFFFFFFULL) {
                errorAt(diag::DiagCode::SemanticBadArraySize, span,
                        "array size must be a positive constant that fits the u32 "
                        "model");
                return ir::TypeId::Invalid;
            }
            type = types_.array(type, dims[i]);
        }
        return type;
    }

    // v0.2 restriction (recorded): aggregates are passed, returned, and
    // assigned by pointer only; by-value aggregate ABI classification is
    // deferred with the owner's backend work (§35).
    bool isAggregate(ir::TypeId t) const {
        return types_.isStruct(t) || types_.isUnion(t) || types_.isArray(t);
    }

    // v0.3 (recorded): a distinct type whose representation is an aggregate
    // falls under the same by-value restriction — the wrapper layout unwraps
    // and gains no by-value ABI right.
    bool isAggregateRepr(ir::TypeId t) const {
        return isAggregate(types_.isDistinct(t) ? types_.unwrapDistinct(t) : t);
    }

    void rejectAggregateByValue(ir::TypeId t, source::SourceSpan span,
                                const std::string& context) {
        if (isAggregateRepr(t)) {
            errorAt(diag::DiagCode::SemanticAggregateByValue, span,
                    context + ": aggregate type '" + typeName(t) +
                        "' is not passed by value in the v0.2 subset; use a "
                        "pointer");
        }
    }

    bool isScalar(ir::TypeId t) const {
        return types_.isIntegral(t) || types_.isFloat(t);
    }

    std::string typeName(ir::TypeId t) const { return types_.toString(t); }

    // Lossless integer-literal fit against a target type (docs/decisions.md).
    bool intFits(std::uint64_t value, bool negated, ir::TypeId target) const {
        if (!types_.isIntegral(target)) {
            return false;
        }
        const std::uint32_t bits = types_.scalarBits(target);
        if (types_.isSigned(target)) {
            const std::uint64_t bound = 1ULL << (bits - 1);
            return negated ? value <= bound : value <= bound - 1;
        }
        if (negated) {
            return false;
        }
        if (bits >= 64) {
            return true;
        }
        return value <= (1ULL << bits) - 1;
    }

    // Integer literal -> float target is allowed only when exactly
    // representable ("lossless adaptation", docs/decisions.md).
    bool intExactInFloat(std::uint64_t value, ir::TypeId target) const {
        const ir::TypeRecord& rec = types_.info(target);
        if (rec.kind != ir::TypeKind::Prim) {
            return false;
        }
        if (rec.prim == ir::PrimKind::F64) {
            return value <= kF64ExactMax;
        }
        if (rec.prim == ir::PrimKind::F32) {
            return value <= kF32ExactMax;
        }
        return false;
    }

    // Literal-like source form: IntLit, CharLit, or Neg applied directly to
    // an IntLit (`-128` must adapt to i8 even though 128 alone does not).
    std::optional<LiteralValue> literalOf(const AstNode* node) const {
        if (node == nullptr) {
            return std::nullopt;
        }
        if (node->kind == AstKind::IntLit) {
            return LiteralValue{static_cast<const IntLit*>(node)->value, false};
        }
        if (node->kind == AstKind::CharLit) {
            // v0.2: char literals are u8 byte values that adapt like
            // integer literals (recorded decision).
            return LiteralValue{static_cast<const CharLit*>(node)->value, false};
        }
        if (node->kind == AstKind::Unary) {
            const auto* u = static_cast<const Unary*>(node);
            if (u->op == UnaryOp::Neg && u->operand &&
                u->operand->kind == AstKind::IntLit) {
                return LiteralValue{static_cast<const IntLit*>(u->operand.get())->value,
                                    true};
            }
        }
        return std::nullopt;
    }

    // Records the conversion of `node`'s value to `target` (LiteralAdapt).
    void recordLiteralAdapt(const AstNode* node, ir::TypeId from, ir::TypeId target) {
        result_->conversions[node] = ConvRecord{from, target, ConvKind::LiteralAdapt};
    }

    // Tries to adapt a literal-like operand to the other operand's type in a
    // binary/compound operation. Returns true when the literal was adapted.
    bool adaptLiteralTo(const AstNode* node, ir::TypeId from, ir::TypeId target) {
        if (types_.isIntegral(target)) {
            if (const auto lit = literalOf(node)) {
                if (intFits(lit->value, lit->negated, target)) {
                    recordLiteralAdapt(node, from, target);
                    return true;
                }
            }
            return false;
        }
        const ir::TypeRecord& rec = types_.info(target);
        if (rec.kind == ir::TypeKind::Prim && rec.prim == ir::PrimKind::F64) {
            if (const auto lit = literalOf(node)) {
                if (!lit->negated && lit->value <= kF64ExactMax) {
                    recordLiteralAdapt(node, from, target);
                    return true;
                }
            }
            return false;
        }
        if (rec.kind == ir::TypeKind::Prim && rec.prim == ir::PrimKind::F32) {
            if (node->kind == AstKind::FloatLit) {
                // f64 literal adapts to an f32 target (docs/decisions.md).
                recordLiteralAdapt(node, from, target);
                return true;
            }
            if (const auto lit = literalOf(node)) {
                if (!lit->negated && lit->value <= kF32ExactMax) {
                    recordLiteralAdapt(node, from, target);
                    return true;
                }
            }
        }
        return false;
    }

    // Assignment-context conversion check (initialization, assignment,
    // argument passing, return). Records the conversion per §29.7. `failCode`
    // distinguishes return-type agreement from ordinary type mismatches.
    bool checkConversion(const AstNode* node, ir::TypeId from, ir::TypeId to,
                         const std::string& context, diag::DiagCode failCode) {
        if (from == ir::TypeId::Invalid || to == ir::TypeId::Invalid) {
            return true;  // already diagnosed; avoid cascades
        }
        if (from == to) {
            return true;  // identity: no conversion node needed
        }
        // v0.3 §16.10 (recorded): a function-pointer value converts
        // implicitly only to the identical signature; the void*/qualification
        // rules below are object-pointer rules and do not apply to it. The
        // null literal is the one adaptation (it types as void* but is a
        // valid empty fn-ptr value).
        if (types_.isFnPtr(from) || types_.isFnPtr(to)) {
            if (node->kind == AstKind::NullLit && types_.isFnPtr(to) &&
                types_.isPointerToVoid(from)) {
                result_->conversions[node] =
                    ConvRecord{from, to, ConvKind::VoidPtrToObjPtr};
                return true;
            }
            errorAt(failCode, node->span,
                    context + ": cannot convert from '" + typeName(from) +
                        "' to '" + typeName(to) + "'");
            return false;
        }
        // Literal adaptation (docs/decisions.md literal rows).
        // v0.3 §16.8 (recorded): none of these paths reach a distinct type —
        // intFits/intExactInFloat answer only primitive targets — so distinct
        // values mix with NOTHING implicitly, not even literals.
        if (node->kind == AstKind::FloatLit) {
            const ir::TypeRecord& rec = types_.info(to);
            if (rec.kind == ir::TypeKind::Prim && rec.prim == ir::PrimKind::F32) {
                recordLiteralAdapt(node, from, to);
                return true;
            }
        }
        if (const auto lit = literalOf(node)) {
            if (types_.isIntegral(to) && intFits(lit->value, lit->negated, to)) {
                recordLiteralAdapt(node, from, to);
                return true;
            }
            if (intExactInFloat(lit->value, to)) {
                recordLiteralAdapt(node, from, to);
                return true;
            }
        }
        if (types_.isPointer(from) && types_.isPointer(to)) {
            // void* (Malloc/Realloc result, null) -> T* without a cast
            // (Design §4.4, §6.2; docs/decisions.md).
            if (types_.isPointerToVoid(from)) {
                result_->conversions[node] =
                    ConvRecord{from, to, ConvKind::VoidPtrToObjPtr};
                return true;
            }
            // T* -> void*: representation-preserving; recorded as identity
            // (no ObjPtrToVoidPtr kind exists in the v0.1 contract).
            if (types_.isPointerToVoid(to)) {
                result_->conversions[node] = ConvRecord{from, to, ConvKind::Identity};
                return true;
            }
            // T* -> const T* qualification at the first level (§16.4).
            const ir::TypeRecord& fr = types_.info(from);
            const ir::TypeRecord& tr = types_.info(to);
            if (!fr.pointeeConst && tr.pointeeConst && fr.pointee == tr.pointee) {
                result_->conversions[node] =
                    ConvRecord{from, to, ConvKind::Qualification};
                return true;
            }
        }
        errorAt(failCode, node->span,
                context + ": cannot convert from '" + typeName(from) + "' to '" +
                    typeName(to) + "'");
        return false;
    }

    // Explicit `as` cast validation (§16.5; docs/decisions.md: numeric and
    // pointer conversions including integer-pointer via uintptr). v0.2:
    // enum <-> integer conversions are explicit (nominal types never
    // implicitly mix with integers, recorded decision).
    // v0.3 §16.8 (recorded): a distinct type crosses only to/from its own
    // representation; another distinct or any unrelated type is a bad
    // cast. v0.3 §16.10 (recorded): an `as` on a function-pointer type is
    // legal only between identical signatures (same TypeId) — fn-ptrs take
    // neither the object-pointer nor the uintptr casts.
    bool validAsCast(ir::TypeId from, ir::TypeId to) const {
        if (from == to) {
            return true;
        }
        if (types_.isDistinct(from)) {
            return to == types_.unwrapDistinct(from);
        }
        if (types_.isDistinct(to)) {
            return from == types_.unwrapDistinct(to);
        }
        if (types_.isFnPtr(from) || types_.isFnPtr(to)) {
            return false;  // not the identical TypeId (excluded above)
        }
        const bool fromNum = types_.isIntegral(from) || types_.isFloat(from) ||
                             types_.isEnum(from);
        const bool toNum = types_.isIntegral(to) || types_.isFloat(to) ||
                           types_.isEnum(to);
        if (fromNum && toNum) {
            // enum<->enum of different nominal types is not a numeric cast.
            const bool bothEnums = types_.isEnum(from) && types_.isEnum(to);
            if (!bothEnums) {
                return true;
            }
        }
        if (types_.isPointer(from) && types_.isPointer(to)) {
            return true;  // any pointer <-> pointer (incl. void*)
        }
        const ir::TypeRecord& fr = types_.info(from);
        const ir::TypeRecord& tr = types_.info(to);
        const bool fromUintptr = fr.kind == ir::TypeKind::Prim &&
                                 fr.prim == ir::PrimKind::Uintptr;
        const bool toUintptr = tr.kind == ir::TypeKind::Prim &&
                               tr.prim == ir::PrimKind::Uintptr;
        if (types_.isPointer(from) && toUintptr) {
            return true;
        }
        if (fromUintptr && types_.isPointer(to)) {
            return true;
        }
        return false;
    }

    // ---- result bookkeeping ---------------------------------------------------
    void setNode(const AstNode* node, ir::TypeId type, ValueCategory cat) {
        result_->nodeTypes[node] = type;
        result_->nodeCategories[node] = cat;
    }

    const FuncInfo& functionById(ir::FunctionId id) const {
        return result_->functions[static_cast<std::size_t>(id) - 1];
    }

    // ---- pass A: registration ---------------------------------------------
    void registerBuiltins();
    void registerCompositeNames();
    void defineComposites();
    void registerEnums();
    void registerExterns();
    void registerFunction(const FunctionDecl& fn);
    void registerGlobal(const GlobalVarDecl& g);
    bool declareGlobalName(const std::string& name, source::SourceSpan span);
    bool declareTypeName(const std::string& name, source::SourceSpan span);

    // ---- v0.3 registration ------------------------------------------------
    // `type N = T;` and `distinct type N = T;` declarations (Design §16.8)
    // plus the overload-set registration shared by functions and externs
    // (Design §25 Phase 3).
    void registerTypeNames();
    bool declareNamedType(const std::string& name, source::SourceSpan span);
    bool declareFunctionName(const std::string& name,
                            const std::vector<ir::TypeId>& paramTypes,
                            source::SourceSpan span, ir::FunctionId id);

    // ---- pass B/C: checking ----------------------------------------------
    void checkGlobalInit(const GlobalVarDecl& g);
    void analyzeBody(const FunctionDecl& fn);
    void analyzeBlock(const Block& block);
    void analyzeStatement(const AstNode& stmt);
    void declareLocal(const VarDecl& decl);
    void analyzeIf(const If& node);
    void analyzeWhile(const While& node);
    void analyzeFor(const For& node);
    // Restores the pre-branch definite-assignment bits WITHOUT shrinking
    // the slot vector parallel to symbols_: symbols declared inside the
    // branch are dead (their scope is popped) but their slots must stay
    // tracked so a later addSymbol write stays in bounds (an out-of-bounds
    // write is a hard defect, IC23-PX §12.1). Fixes the v0.1 latent heap
    // overflow found by the sanitizer validation build (IC23-PX §12.3).
    void restoreAssigned(const std::vector<char>& before);
    void checkReturn(const Return& node);

    ir::TypeId analyzeExpr(const AstNode* node, bool suppressUninitRead = false,
                           bool asPlace = false);
    ir::TypeId analyzeExprInner(const AstNode* node, bool suppressUninitRead);
    ir::TypeId analyzeIdent(const Ident& node, bool suppressUninitRead);
    ir::TypeId analyzeUnary(const Unary& node);
    ir::TypeId analyzeBinary(const Binary& node);
    ir::TypeId analyzeAssign(const Assign& node);
    ir::TypeId analyzeCompoundAssign(const CompoundAssign& node);
    ir::TypeId analyzeCall(const Call& node);
    ir::TypeId analyzeIndex(const Index& node);
    ir::TypeId analyzeMember(const Member& node);
    ir::TypeId analyzeCast(const CastAs& node);
    ir::TypeId analyzeCondition(const AstNode* cond);

    // ---- v0.3 checking helpers ---------------------------------------------
    // The function-pointer value type of a signature (pointer over the
    // structurally interned Function record); Invalid when the signature
    // is incomplete (already diagnosed).
    ir::TypeId fnPtrTypeFor(const FuncInfo& fn) const;
    // Pure (non-emitting) twin of checkConversion's accept set, used for
    // overload viability and ranking; must agree with it exactly.
    std::optional<ConvKind> implicitConvKind(const AstNode* node, ir::TypeId from,
                                            ir::TypeId to) const;
    // An indirect call whose callee expression already checked to the
    // fn-ptr type `fnPtr` (Design §16.10). Does NOT enter resolvedCalls —
    // the LogicalIR builder and interpreter distinguish an indirect call
    // exactly by that absence.
    ir::TypeId checkIndirectCall(const Call& node, ir::TypeId fnPtr);
    // Overload resolution for a multi-candidate name (Design §25 Phase 3;
    // docs/decisions.md v0.3 ledger).
    ir::TypeId resolveOverload(const Call& node, const Ident& callee,
                               const std::vector<ir::FunctionId>& candidates);

    // v0.2: array-to-pointer decay (Design §4.4) applied where an
    // expression's value is consumed. Assignment targets pass asPlace and
    // are checked for aggregate assignment instead.
    ir::TypeId decayIfNeeded(const AstNode* node, ir::TypeId t);

    // v0.2: synthesizes the const-global backing of a string literal
    // (recorded decision: literals are u8* to immutable NUL-terminated
    // static data).
    void internString(const StrLit& node);

    // Definite-assignment helpers (docs/decisions.md: warning, not error).
    void markAssigned(const AstNode* placeChain);
    void checkUninitializedRead(const Ident& node, const VarInfo& var);

    // ---- state -----------------------------------------------------------
    const TranslationUnit& unit_;
    ir::TypeTable& types_;
    const source::SourceManager& sources_;
    diag::DiagnosticEngine& engine_;
    std::unique_ptr<AnalysisResult> result_;

    struct Scope {
        std::unordered_map<std::string, ir::SymbolId> vars;
    };
    std::vector<Scope> scopes_;                 // scopes_[0] is the global scope
    std::unordered_map<std::string, ir::FunctionId> functionNames_;
    std::vector<VarInfo> symbols_;              // SymbolId N -> symbols_[N-1]
    std::vector<char> assigned_;                // parallel to symbols_
    std::vector<std::pair<const FunctionDecl*, ir::FunctionId>> userFunctions_;
    // v0.2 composite/enum/string state (mirrors into result_).
    std::unordered_map<std::string, ir::TypeId> compositeTypes_;
    std::unordered_set<std::string> definedComposites_;
    std::unordered_map<std::string, ir::SymbolId> stringDedup_;  // bytes -> symbol
    std::uint32_t stringCount_{0};

    // v0.3 advanced type system state (mirrors into result_):
    // transparent aliases, nominal distinct types, overload sets in
    // declaration order (functionNames_ keeps the FIRST candidate of each
    // name for the v0.2 lookup contract), and the alias/distinct name
    // spans for duplicate notes.
    std::unordered_map<std::string, ir::TypeId> typeAliases_;
    std::unordered_map<std::string, ir::TypeId> distinctTypes_;
    std::unordered_map<std::string, std::vector<ir::FunctionId>> overloadSets_;
    std::unordered_map<std::string, source::SourceSpan> namedTypeSpans_;

    ir::TypeId currentReturn_{ir::TypeId::Invalid};
    int loopDepth_{0};
    // v0.2: set while analyzing a plain-assignment target. The base place
    // of a member/index store is an address computation, not a value read
    // (docs/decisions.md definite-assignment row); dereference operands
    // still read the pointer value and keep the warning.
    bool inAssignTarget_{false};
};

// ---- pass A ------------------------------------------------------------------

void Analyzer::registerBuiltins() {
    // Design §6.2 LOCKED names and signatures.
    const ir::TypeId voidStar = types_.pointerTo(types_.prim(ir::PrimKind::Void), false);
    const ir::TypeId sizeT = types_.prim(ir::PrimKind::Size);
    const ir::TypeId voidT = types_.prim(ir::PrimKind::Void);

    auto add = [this](const char* name, ir::TypeId ret,
                      std::vector<ir::TypeId> params) {
        FuncInfo info;
        info.id = ir::FunctionId(
            static_cast<std::uint32_t>(result_->functions.size() + 1));
        info.name = name;
        info.returnType = ret;
        info.paramTypes = std::move(params);
        info.isBuiltin = true;
        const ir::FunctionId id = info.id;
        result_->functions.push_back(std::move(info));
        functionNames_.emplace(name, id);
        overloadSets_[name].push_back(id);
    };
    add("Malloc", voidStar, {sizeT});
    add("Realloc", voidStar, {voidStar, sizeT});
    add("Free", voidT, {voidStar});
}

bool Analyzer::declareGlobalName(const std::string& name, source::SourceSpan span) {
    const auto fn = functionNames_.find(name);
    if (fn != functionNames_.end()) {
        std::vector<diag::DiagnosticNote> notes;
        notes.push_back({functionById(fn->second).span, "previous definition here"});
        errorAt(diag::DiagCode::SemanticDuplicateDefinition, span,
                "redefinition of '" + name + "'", std::move(notes));
        return false;
    }
    const auto var = scopes_[0].vars.find(name);
    if (var != scopes_[0].vars.end()) {
        std::vector<diag::DiagnosticNote> notes;
        notes.push_back({symbol(var->second).span, "previous definition here"});
        errorAt(diag::DiagCode::SemanticDuplicateDefinition, span,
                "redefinition of '" + name + "'", std::move(notes));
        return false;
    }
    // v0.2: enumerators are ordinary identifiers (recorded decision).
    const auto en = result_->enumConstants.find(name);
    if (en != result_->enumConstants.end()) {
        errorAt(diag::DiagCode::SemanticDuplicateDefinition, span,
                "redefinition of enumerator '" + name + "'");
        return false;
    }
    return true;
}

// Composite type names occupy their own tag namespace (recorded v0.2
// decision, C-family tag rule): a struct name never collides with a
// function or variable name.
bool Analyzer::declareTypeName(const std::string& name, source::SourceSpan span) {
    const auto prev = compositeTypes_.find(name);
    if (prev != compositeTypes_.end()) {
        std::vector<diag::DiagnosticNote> notes;
        notes.push_back({span, "previous declaration here"});
        errorAt(diag::DiagCode::SemanticDuplicateDefinition, span,
                "redefinition of composite type '" + name + "'", std::move(notes));
        return false;
    }
    return true;
}

// v0.3 (Design §16.8, recorded): type aliases and distinct types share one
// ordinary type-name namespace — the namespace a bare named reference looks
// up — which is separate from the composite tag namespace (C-family rule,
// same as v0.2 tags). A duplicate name in this namespace is a redefinition.
bool Analyzer::declareNamedType(const std::string& name, source::SourceSpan span) {
    const auto prev = namedTypeSpans_.find(name);
    if (prev != namedTypeSpans_.end()) {
        std::vector<diag::DiagnosticNote> notes;
        notes.push_back({prev->second, "previous type declaration here"});
        errorAt(diag::DiagCode::SemanticDuplicateDefinition, span,
                "redefinition of type '" + name + "'", std::move(notes));
        return false;
    }
    namedTypeSpans_.emplace(name, span);
    return true;
}

// v0.3 overload registration (Design §25 Phase 3; docs/decisions.md v0.3
// ledger): same-name functions/externs with distinct parameter lists are
// legal overloads. An identical parameter list is a duplicate declaration.
// Ordinary identifiers (global variables, enumerators) still collide with
// function names, and §6.2 builtin names stay reserved exactly as in v0.2
// (a user function or extern may not take a builtin name).
bool Analyzer::declareFunctionName(const std::string& name,
                                   const std::vector<ir::TypeId>& paramTypes,
                                   source::SourceSpan span, ir::FunctionId id) {
    const auto var = scopes_[0].vars.find(name);
    if (var != scopes_[0].vars.end()) {
        std::vector<diag::DiagnosticNote> notes;
        notes.push_back({symbol(var->second).span, "previous definition here"});
        errorAt(diag::DiagCode::SemanticDuplicateDefinition, span,
                "redefinition of '" + name + "'", std::move(notes));
        return false;
    }
    // v0.2: enumerators are ordinary identifiers (recorded decision).
    const auto en = result_->enumConstants.find(name);
    if (en != result_->enumConstants.end()) {
        errorAt(diag::DiagCode::SemanticDuplicateDefinition, span,
                "redefinition of enumerator '" + name + "'");
        return false;
    }
    std::vector<ir::FunctionId>& set = overloadSets_[name];
    if (!set.empty()) {
        if (functionById(set.front()).isBuiltin) {
            // §6.2 LOCKED names are reserved (v0.2 rule preserved).
            std::vector<diag::DiagnosticNote> notes;
            notes.push_back(
                {functionById(set.front()).span, "previous definition here"});
            errorAt(diag::DiagCode::SemanticDuplicateDefinition, span,
                    "redefinition of '" + name + "'", std::move(notes));
            return false;
        }
        for (const ir::FunctionId existing : set) {
            if (functionById(existing).paramTypes == paramTypes) {
                std::vector<diag::DiagnosticNote> notes;
                notes.push_back(
                    {functionById(existing).span, "previous declaration here"});
                errorAt(diag::DiagCode::SemanticDuplicateDefinition, span,
                        "redefinition of '" + name +
                            "': identical parameter list already declared",
                        std::move(notes));
                return false;
            }
        }
    }
    set.push_back(id);
    return true;
}

// v0.3 (Design §16.8): top-level `type N = T;` and `distinct type N = T;`
// declarations, in source order. Both resolve their target EAGERLY at its
// declaration — a forward target (an alias or distinct type declared later)
// is an unknown name (recorded); composite tags are already registered by
// registerCompositeNames, so `type P = struct Point;` works wherever Point
// is declared. An alias adds no TypeId (transparent); a distinct type
// declares one nominal Distinct record over its representation (unwrapped
// once per the type-table contract) and is node-keyed into declaredTypeIds
// for the LogicalIR DistinctDecl builder.
void Analyzer::registerTypeNames() {
    for (const auto& decl : unit_.decls) {
        if (decl == nullptr) {
            continue;
        }
        if (decl->kind == AstKind::TypeAliasDecl) {
            const auto& alias = static_cast<const TypeAliasDecl&>(*decl);
            if (!declareNamedType(alias.name, alias.nameSpan)) {
                continue;  // duplicate name; already diagnosed
            }
            const ir::TypeId target = resolveTypeRef(alias.target, alias.nameSpan);
            if (target == ir::TypeId::Invalid) {
                continue;  // unknown/invalid target; already diagnosed
            }
            typeAliases_.emplace(alias.name, target);
            result_->typeAliases.emplace(alias.name, target);
        } else if (decl->kind == AstKind::DistinctTypeDecl) {
            const auto& distinct = static_cast<const DistinctTypeDecl&>(*decl);
            if (!declareNamedType(distinct.name, distinct.nameSpan)) {
                continue;  // duplicate name; already diagnosed
            }
            ir::TypeId repr = resolveTypeRef(distinct.target, distinct.nameSpan);
            if (repr == ir::TypeId::Invalid) {
                continue;  // unknown/invalid representation; already diagnosed
            }
            // Distinct-over-distinct is not constructed in v0.3: the
            // representation is unwrapped once (type-table contract).
            repr = types_.unwrapDistinct(repr);
            const ir::TypeId id = types_.declareDistinct(distinct.name, repr);
            distinctTypes_.emplace(distinct.name, id);
            result_->distinctTypes.emplace(distinct.name, id);
            result_->declaredTypeIds.emplace(decl.get(), id);
        }
    }
}

void Analyzer::registerCompositeNames() {
    for (const auto& decl : unit_.decls) {
        if (decl == nullptr) {
            continue;
        }
        const AstKind kind = decl->kind;
        if (kind != AstKind::StructDecl && kind != AstKind::UnionDecl &&
            kind != AstKind::EnumDecl) {
            continue;
        }
        std::string name;
        source::SourceSpan span{};
        if (kind == AstKind::StructDecl) {
            const auto& s = static_cast<const StructDecl&>(*decl);
            name = s.name;
            span = s.nameSpan;
        } else if (kind == AstKind::UnionDecl) {
            const auto& u = static_cast<const UnionDecl&>(*decl);
            name = u.name;
            span = u.nameSpan;
        } else {
            const auto& e = static_cast<const EnumDecl&>(*decl);
            name = e.name;
            span = e.nameSpan;
        }
        if (declareTypeName(name, span)) {
            const ir::TypeKind kind2 =
                kind == AstKind::StructDecl
                    ? ir::TypeKind::Struct
                    : (kind == AstKind::UnionDecl ? ir::TypeKind::Union
                                                  : ir::TypeKind::Enum);
            const ir::TypeId id = types_.declareComposite(kind2, name);
            compositeTypes_.emplace(name, id);
            result_->declaredTypes.emplace(name, id);
            result_->declaredTypeIds.emplace(decl.get(), id);
        }
    }
}

void Analyzer::defineComposites() {
    for (const auto& decl : unit_.decls) {
        if (decl == nullptr) {
            continue;
        }
        if (decl->kind != AstKind::StructDecl && decl->kind != AstKind::UnionDecl) {
            continue;
        }
        const bool isUnion = decl->kind == AstKind::UnionDecl;
        const std::string& recordName =
            isUnion ? static_cast<const UnionDecl&>(*decl).name
                    : static_cast<const StructDecl&>(*decl).name;
        const std::vector<FieldDecl>& recordFields =
            isUnion ? static_cast<const UnionDecl&>(*decl).fields
                    : static_cast<const StructDecl&>(*decl).fields;
        const auto idIt = result_->declaredTypeIds.find(decl.get());
        if (idIt == result_->declaredTypeIds.end()) {
            continue;  // duplicate name; already diagnosed
        }
        const ir::TypeId id = idIt->second;
        if (recordFields.empty()) {
            // Recorded v0.2 decision: empty composites are rejected (the
            // size of an empty struct is an OPEN design point, §14.3; a
            // zero-size aggregate would break the frame-object model).
            errorAt(diag::DiagCode::SemanticTypeMismatch, decl->span,
                    "composite '" + recordName + "' must have at least one field");
            continue;
        }
        std::vector<ir::TypeId> memberTypes;
        std::vector<std::string> memberNames;
        memberTypes.reserve(recordFields.size());
        memberNames.reserve(recordFields.size());
        for (const FieldDecl& field : recordFields) {
            if (field.type.isAuto) {
                errorAt(diag::DiagCode::SemanticAutoNeedsInit, field.nameSpan,
                        "'auto' is not a valid field type");
                continue;
            }
            if (field.type.isConst) {
                // Recorded v0.2 restriction: const fields are deferred with
                // the object model (§14.3); they would need per-field
                // mutability rules.
                errorAt(diag::DiagCode::SemanticTypeMismatch, field.nameSpan,
                        "const fields are not in the v0.2 subset");
            }
            ir::TypeId ft = resolveTypeRef(field.type, field.nameSpan);
            ft = applyDims(ft, field.arrayDims, field.nameSpan);
            if (ft == ir::TypeId::Invalid) {
                continue;
            }
            // By-value members must be complete: a composite member type
            // must already be fully defined here (no recursion by value).
            // v0.3 §16.8: a Distinct wrapping a composite unwraps to it for
            // the membership test — the target layout unwraps the wrapper
            // too, so a distinct-over-composite member undergoes the same
            // completeness check instead of smuggling a recursive field
            // past it (a zero layout would otherwise follow).
            if (field.type.pointerDepth == 0) {
                const ir::TypeId ftBase = types_.unwrapDistinct(ft);
                const ir::TypeRecord& fr = types_.info(ftBase);
                const bool memberComposite =
                    fr.kind == ir::TypeKind::Struct || fr.kind == ir::TypeKind::Union;
                if (memberComposite && !definedComposites_.count(fr.name)) {
                    errorAt(diag::DiagCode::SemanticIncompleteType, field.nameSpan,
                            "field '" + field.name + "' has incomplete type '" +
                                typeName(ft) + "'");
                    continue;
                }
            }
            const auto dup = std::find(memberNames.begin(), memberNames.end(),
                                       field.name);
            if (dup != memberNames.end()) {
                errorAt(diag::DiagCode::SemanticDuplicateDefinition, field.nameSpan,
                        "duplicate field '" + field.name + "' in '" + recordName +
                            "'");
                continue;
            }
            memberTypes.push_back(ft);
            memberNames.push_back(field.name);
        }
        types_.defineComposite(id, std::move(memberTypes), std::move(memberNames));
        definedComposites_.insert(recordName);
    }
}

void Analyzer::registerEnums() {
    for (const auto& decl : unit_.decls) {
        if (decl == nullptr || decl->kind != AstKind::EnumDecl) {
            continue;
        }
        const auto& e = static_cast<const EnumDecl&>(*decl);
        const auto idIt = result_->declaredTypeIds.find(decl.get());
        if (idIt == result_->declaredTypeIds.end()) {
            continue;  // duplicate name; already diagnosed
        }
        // Recorded decisions: enumerators are ordinary identifiers; values
        // auto-increment from the previous enumerator; explicit values must
        // fit the i32 representation; duplicate values are permitted.
        std::int64_t next = 0;
        for (const EnumeratorDecl& enumerator : e.enumerators) {
            if (enumerator.explicitValue.has_value()) {
                if (*enumerator.explicitValue > 0x7FFFFFFFULL) {
                    errorAt(diag::DiagCode::SemanticTypeMismatch, enumerator.span,
                            "enumerator '" + enumerator.name +
                                "' is out of the i32 enum range");
                } else {
                    next = static_cast<std::int64_t>(*enumerator.explicitValue);
                }
            } else if (next > 0x7FFFFFFFLL) {
                errorAt(diag::DiagCode::SemanticTypeMismatch, enumerator.span,
                        "enumerator '" + enumerator.name +
                            "' is out of the i32 enum range");
            }
            if (result_->enumConstants.count(enumerator.name) != 0 ||
                scopes_[0].vars.count(enumerator.name) != 0 ||
                functionNames_.count(enumerator.name) != 0) {
                errorAt(diag::DiagCode::SemanticDuplicateDefinition, enumerator.span,
                        "redefinition of '" + enumerator.name + "'");
            } else {
                result_->enumConstants.emplace(
                    enumerator.name, EnumConstInfo{idIt->second, next});
            }
            ++next;
        }
    }
}

void Analyzer::registerExterns() {
    for (const auto& decl : unit_.decls) {
        if (decl == nullptr || decl->kind != AstKind::ExternFnDecl) {
            continue;
        }
        const auto& e = static_cast<const ExternFnDecl&>(*decl);
        ir::TypeId ret = resolveTypeRef(e.returnType, e.nameSpan);
        if (ret != ir::TypeId::Invalid) {
            rejectAggregateByValue(ret, e.nameSpan,
                                   "extern function '" + e.name + "' return type");
        }
        std::vector<ir::TypeId> paramTypes;
        std::vector<std::string> paramNames;
        for (const ParamDecl& p : e.params) {
            ir::TypeId pt = resolveTypeRef(p.type, p.nameSpan);
            if (!p.arrayDims.empty()) {
                errorAt(diag::DiagCode::SemanticBadArraySize, p.nameSpan,
                        "array parameters are not in the v0.2 subset; declare a "
                        "pointer parameter");
                pt = applyDims(pt, p.arrayDims, p.nameSpan);
            }
            if (pt != ir::TypeId::Invalid) {
                rejectAggregateByValue(pt, p.nameSpan,
                                       "parameter '" + p.name + "' of '" + e.name + "'");
            }
            paramTypes.push_back(pt);
            paramNames.push_back(p.name);
        }
        FuncInfo info;
        info.id =
            ir::FunctionId(static_cast<std::uint32_t>(result_->functions.size() + 1));
        info.name = e.name;
        info.returnType = ret;
        info.paramTypes = paramTypes;  // copy: overload checks need it after
        info.paramNames = std::move(paramNames);
        info.decl = nullptr;
        info.span = e.nameSpan;
        info.isExtern = true;
        const ir::FunctionId id = info.id;
        result_->functions.push_back(std::move(info));
        if (declareFunctionName(e.name, paramTypes, e.nameSpan, id)) {
            functionNames_.emplace(e.name, id);
        }
    }
}

void Analyzer::registerFunction(const FunctionDecl& fn) {
    ir::TypeId ret = resolveTypeRef(fn.returnType, fn.nameSpan);
    if (fn.returnType.isAuto) {
        // No initializer exists to infer from (Design §16.3).
        errorAt(diag::DiagCode::SemanticAutoNeedsInit, fn.nameSpan,
                "'auto' is not a valid return type: a return type has no "
                "initializer to infer from");
        ret = ir::TypeId::Invalid;
    }
    if (ret != ir::TypeId::Invalid) {
        rejectAggregateByValue(ret, fn.nameSpan,
                               "function '" + fn.name + "' return type");
    }

    std::vector<ir::TypeId> paramTypes;
    std::vector<std::string> paramNames;
    paramTypes.reserve(fn.params.size());
    paramNames.reserve(fn.params.size());
    std::unordered_map<std::string, source::SourceSpan> paramSpans;
    for (const ParamDecl& p : fn.params) {
        ir::TypeId pt = resolveTypeRef(p.type, p.nameSpan);
        if (!p.arrayDims.empty()) {
            // Recorded v0.2 restriction: array parameters decay explicitly
            // through a pointer type instead.
            errorAt(diag::DiagCode::SemanticBadArraySize, p.nameSpan,
                    "array parameters are not in the v0.2 subset; declare a "
                    "pointer parameter");
            pt = applyDims(pt, p.arrayDims, p.nameSpan);
        }
        if (p.type.isAuto) {
            errorAt(diag::DiagCode::SemanticAutoNeedsInit, p.nameSpan,
                    "'auto' parameter '" + p.name +
                        "' has no initializer to infer from");
            pt = ir::TypeId::Invalid;
        }
        if (pt != ir::TypeId::Invalid) {
            rejectAggregateByValue(pt, p.nameSpan,
                                   "parameter '" + p.name + "' of '" + fn.name + "'");
        }
        const ir::SymbolId sym =
            addSymbol(p.name, pt, SymbolKind::Param, p.type.isConst, p.nameSpan);
        result_->declaredVars[&p] = symbol(sym);
        const auto prev = paramSpans.find(p.name);
        if (prev != paramSpans.end()) {
            std::vector<diag::DiagnosticNote> notes;
            notes.push_back({prev->second, "previous parameter here"});
            errorAt(diag::DiagCode::SemanticDuplicateDefinition, p.nameSpan,
                    "duplicate parameter '" + p.name + "'", std::move(notes));
        } else {
            paramSpans.emplace(p.name, p.nameSpan);
        }
        paramTypes.push_back(pt);
        paramNames.push_back(p.name);
    }

    FuncInfo info;
    info.id =
        ir::FunctionId(static_cast<std::uint32_t>(result_->functions.size() + 1));
    info.name = fn.name;
    info.returnType = ret;
    info.paramTypes = paramTypes;  // copy: overload checks need it after
    info.paramNames = std::move(paramNames);
    info.decl = &fn;
    info.span = fn.nameSpan;
    // v0.3 §16.9 (recorded): a monomorphized generic instance carries the
    // rendered instance name ("Maximum<i32>"); a plain identifier never
    // contains '<'. Instances have unique names and never overload.
    info.isInstantiation = fn.name.find('<') != std::string::npos;
    const ir::FunctionId id = info.id;
    result_->functions.push_back(std::move(info));
    userFunctions_.emplace_back(&fn, id);
    if (declareFunctionName(fn.name, paramTypes, fn.nameSpan, id)) {
        functionNames_.emplace(fn.name, id);
    }
}

void Analyzer::registerGlobal(const GlobalVarDecl& g) {
    ir::TypeId type = ir::TypeId::Invalid;
    if (g.type.isAuto) {
        if (g.type.isFnPtr) {
            // `auto` as the fn-ptr return carrier (E3011 family, the same
            // rejection as resolveFnPtrRef): the global's auto branch would
            // otherwise ignore the spelling and infer from the initializer.
            errorAt(diag::DiagCode::SemanticAutoNeedsInit, g.nameSpan,
                    "'auto' is not a valid function-pointer return type: a "
                    "return type has no initializer to infer from");
        }
        if (!g.arrayDims.empty()) {
            // Array declarators belong to the explicit-typed form (§4.4);
            // dimensions on an inferred global have no element type to size
            // and would otherwise be silently dropped.
            errorAt(diag::DiagCode::SemanticBadArraySize, g.nameSpan,
                    "'auto' global '" + g.name +
                        "' cannot take array dimensions; declare an explicit "
                        "array type");
        }
        if (g.init == nullptr) {
            errorAt(diag::DiagCode::SemanticAutoNeedsInit, g.nameSpan,
                    "'auto' global '" + g.name + "' requires an initializer");
        }
        // Inferred in pass B (declaration order).
    } else {
        type = resolveTypeRef(g.type, g.nameSpan);
        type = applyDims(type, g.arrayDims, g.nameSpan);
        if (type != ir::TypeId::Invalid && isAggregateRepr(type) && g.init != nullptr) {
            // Recorded v0.2 restriction: aggregate initializers are not in
            // the subset; aggregate globals are zero-initialized. v0.3: a
            // distinct over an aggregate is the same restriction (recorded).
            errorAt(diag::DiagCode::SemanticTypeMismatch, g.nameSpan,
                    "aggregate global '" + g.name +
                        "' cannot have an initializer in the v0.2 subset");
        }
    }
    const ir::SymbolId sym =
        addSymbol(g.name, type, SymbolKind::Global, g.type.isConst, g.nameSpan);
    result_->declaredVars[&g] = symbol(sym);
    if (declareGlobalName(g.name, g.nameSpan)) {
        scopes_[0].vars.emplace(g.name, sym);
    }
}

// ---- pass B ------------------------------------------------------------------

void Analyzer::checkGlobalInit(const GlobalVarDecl& g) {
    if (g.init == nullptr) {
        return;  // zero-initialized (docs/decisions.md)
    }
    const ir::TypeId vt = analyzeExpr(g.init.get());
    if (vt == ir::TypeId::Invalid) {
        return;
    }
    const auto declIt = result_->declaredVars.find(&g);
    if (declIt == result_->declaredVars.end()) {
        return;  // duplicate name; already diagnosed at registration
    }
    const ir::TypeId declared = declIt->second.type;
    if (g.type.isAuto) {
        if (types_.isVoid(vt)) {
            errorAt(diag::DiagCode::SemanticTypeMismatch, g.nameSpan,
                    "'auto' global '" + g.name + "' cannot infer a type from 'void'");
            return;
        }
        if (isAggregateRepr(vt)) {
            // Same recorded v0.2 restriction as the explicit-typed
            // registration path: an inferred aggregate is still an aggregate
            // global with an initializer, which the subset does not have.
            errorAt(diag::DiagCode::SemanticTypeMismatch, g.nameSpan,
                    "aggregate global '" + g.name +
                        "' cannot have an initializer in the v0.2 subset");
        }
        symbolMut(declIt->second.id).type = vt;
        declIt->second.type = vt;
        return;
    }
    if (declared == ir::TypeId::Invalid) {
        return;
    }
    checkConversion(g.init.get(), vt, declared,
                    "initializing global '" + g.name + "'",
                    diag::DiagCode::SemanticTypeMismatch);
}

// ---- pass C ------------------------------------------------------------------

void Analyzer::analyzeBody(const FunctionDecl& fn) {
    // Locate this function's FuncInfo (registered even after a duplicate-name
    // error so the body still checks against its own signature).
    const FuncInfo* info = nullptr;
    for (const auto& [decl, id] : userFunctions_) {
        if (decl == &fn) {
            info = &result_->functions[static_cast<std::size_t>(id) - 1];
            break;
        }
    }
    if (info == nullptr) {
        return;
    }
    currentReturn_ = info->returnType;
    loopDepth_ = 0;
    scopes_.emplace_back();  // parameter scope
    for (const ParamDecl& p : fn.params) {
        const auto it = result_->declaredVars.find(&p);
        if (it == result_->declaredVars.end()) {
            continue;
        }
        const ir::SymbolId sym = it->second.id;
        assigned_[static_cast<std::size_t>(sym) - 1] = 1;  // params are assigned
        scopes_.back().vars.emplace(p.name, sym);
    }
    if (fn.body != nullptr) {
        analyzeBlock(*static_cast<const Block*>(fn.body.get()));
    }
    scopes_.pop_back();
    currentReturn_ = ir::TypeId::Invalid;
}

void Analyzer::analyzeBlock(const Block& block) {
    scopes_.emplace_back();
    for (const auto& stmt : block.statements) {
        if (engine_.budgetExhausted()) {
            break;
        }
        analyzeStatement(*stmt);
    }
    scopes_.pop_back();
}

void Analyzer::declareLocal(const VarDecl& decl) {
    ir::TypeId type = ir::TypeId::Invalid;
    const bool hasInit = decl.init != nullptr;
    if (decl.type.isAuto) {
        if (decl.type.isFnPtr) {
            // `auto` as the fn-ptr return carrier (E3011 family, the same
            // rejection as resolveFnPtrRef): the auto branch otherwise never
            // resolves the declared ref and silently infers from the
            // initializer instead, accepting `auto(*)(params) p = ...`.
            errorAt(diag::DiagCode::SemanticAutoNeedsInit, decl.nameSpan,
                    "'auto' is not a valid function-pointer return type: a "
                    "return type has no initializer to infer from");
        }
        if (!decl.arrayDims.empty()) {
            // Array declarators belong to the explicit-typed form (§4.4);
            // dimensions on an inferred declaration have no element type to
            // size and would otherwise be silently dropped.
            errorAt(diag::DiagCode::SemanticBadArraySize, decl.nameSpan,
                    "'auto' declaration of '" + decl.name +
                        "' cannot take array dimensions; declare an explicit "
                        "array type");
        }
        if (!hasInit) {
            errorAt(diag::DiagCode::SemanticAutoNeedsInit, decl.nameSpan,
                    "'auto' declaration of '" + decl.name +
                        "' requires an initializer");
        } else {
            const ir::TypeId vt = analyzeExpr(decl.init.get());
            if (vt != ir::TypeId::Invalid && types_.isVoid(vt)) {
                errorAt(diag::DiagCode::SemanticTypeMismatch, decl.nameSpan,
                        "'auto' declaration of '" + decl.name +
                            "' cannot infer a type from 'void'");
            } else if (vt != ir::TypeId::Invalid) {
                type = vt;  // one concrete static type (Design §16.3)
                if (isAggregateRepr(vt)) {
                    // Same recorded v0.2 restriction as the explicit-typed
                    // branch below: an inferred aggregate is still an
                    // aggregate with an initializer, which the subset
                    // does not have.
                    errorAt(diag::DiagCode::SemanticTypeMismatch, decl.nameSpan,
                            "aggregate '" + decl.name +
                                "' cannot have an initializer in the v0.2 subset");
                }
            }
        }
    } else {
        type = resolveTypeRef(decl.type, decl.nameSpan);
        type = applyDims(type, decl.arrayDims, decl.nameSpan);
        if (hasInit) {
            if (type != ir::TypeId::Invalid && isAggregateRepr(type)) {
                // Recorded v0.2 restriction: aggregate initializers are not
                // in the subset; assign members/elements individually. v0.3:
                // a distinct over an aggregate is the same restriction.
                errorAt(diag::DiagCode::SemanticTypeMismatch, decl.nameSpan,
                        "aggregate '" + decl.name +
                            "' cannot have an initializer in the v0.2 subset");
            } else {
                const ir::TypeId vt = analyzeExpr(decl.init.get());
                checkConversion(decl.init.get(), vt, type,
                                "initializing '" + decl.name + "'",
                                diag::DiagCode::SemanticTypeMismatch);
            }
        }
    }

    const auto dup = scopes_.back().vars.find(decl.name);
    if (dup != scopes_.back().vars.end()) {
        std::vector<diag::DiagnosticNote> notes;
        notes.push_back({symbol(dup->second).span, "previous definition here"});
        errorAt(diag::DiagCode::SemanticDuplicateDefinition, decl.nameSpan,
                "redefinition of '" + decl.name + "'", std::move(notes));
        return;
    }
    // Locals may shadow outer declarations (design leaves this OPEN; the
    // C-family lexical rule is used and recorded in the report).
    const ir::SymbolId sym =
        addSymbol(decl.name, type, SymbolKind::Local, decl.type.isConst,
                  decl.nameSpan);
    scopes_.back().vars.emplace(decl.name, sym);
    assigned_[static_cast<std::size_t>(sym) - 1] = hasInit ? 1 : 0;
    result_->declaredVars[&decl] = symbol(sym);
}

void Analyzer::restoreAssigned(const std::vector<char>& before) {
    const std::size_t n =
        before.size() < assigned_.size() ? before.size() : assigned_.size();
    for (std::size_t i = 0; i < n; ++i) {
        assigned_[i] = before[i];
    }
    // Slots for symbols declared inside the branch: their scope is popped
    // and the values are dead; keep them zero-filled and sized to stay
    // parallel to symbols_.
    assigned_.resize(symbols_.size(), 0);
}

void Analyzer::analyzeIf(const If& node) {
    analyzeCondition(node.condition.get());
    const std::vector<char> before = assigned_;
    if (node.thenBranch != nullptr) {
        analyzeStatement(*node.thenBranch);
    }
    const std::vector<char> afterThen = assigned_;
    restoreAssigned(before);
    if (node.elseBranch != nullptr) {
        analyzeStatement(*node.elseBranch);
    }
    // Assigned after the if only when assigned on both paths. Symbols
    // declared inside a branch are out of scope afterwards, so only the
    // slots that existed before the if participate in the merge.
    const std::size_t common =
        before.size() < assigned_.size() ? before.size() : assigned_.size();
    for (std::size_t i = 0; i < common; ++i) {
        assigned_[i] = static_cast<char>(
            assigned_[i] != 0 && afterThen[i] != 0 ? 1 : 0);
    }
    assigned_.resize(symbols_.size(), 0);
}

void Analyzer::analyzeWhile(const While& node) {
    analyzeCondition(node.condition.get());
    const std::vector<char> before = assigned_;
    ++loopDepth_;
    if (node.body != nullptr) {
        analyzeStatement(*node.body);
    }
    --loopDepth_;
    // Conservative: the body may execute zero times.
    restoreAssigned(before);
}

void Analyzer::analyzeFor(const For& node) {
    scopes_.emplace_back();  // for-scope: init declaration
    if (node.init != nullptr) {
        analyzeStatement(*node.init);
    }
    if (node.condition != nullptr) {
        analyzeCondition(node.condition.get());
    }
    const std::vector<char> before = assigned_;
    ++loopDepth_;
    if (node.body != nullptr) {
        analyzeStatement(*node.body);
    }
    --loopDepth_;
    restoreAssigned(before);
    if (node.step != nullptr) {
        analyzeExpr(node.step.get());
    }
    scopes_.pop_back();
}

void Analyzer::checkReturn(const Return& node) {
    if (currentReturn_ == ir::TypeId::Invalid) {
        // Signature already diagnosed; still check the expression for errors.
        if (node.value != nullptr) {
            analyzeExpr(node.value.get());
        }
        return;
    }
    if (node.value != nullptr) {
        const ir::TypeId vt = analyzeExpr(node.value.get());
        if (vt == ir::TypeId::Invalid) {
            return;
        }
        // v0.3: a distinct over a struct/union is returned like its
        // representation (the by-value aggregate restriction unwraps).
        const ir::TypeId vtRepr =
            types_.isDistinct(vt) ? types_.unwrapDistinct(vt) : vt;
        if (types_.isStruct(vtRepr) || types_.isUnion(vtRepr)) {
            // Arrays decayed to pointers by the rvalue rule; aggregates
            // by value are outside the v0.2 subset (recorded restriction).
            errorAt(diag::DiagCode::SemanticAggregateByValue, node.span,
                    "cannot return '" + typeName(vt) +
                        "' by value in the v0.2 subset");
            return;
        }
        if (types_.isVoid(currentReturn_)) {
            errorAt(diag::DiagCode::SemanticReturnType, node.span,
                    "void function cannot return a value");
            return;
        }
        checkConversion(node.value.get(), vt, currentReturn_, "returning",
                        diag::DiagCode::SemanticReturnType);
    } else if (!types_.isVoid(currentReturn_)) {
        errorAt(diag::DiagCode::SemanticReturnType, node.span,
                "non-void function must return a value");
    }
}

void Analyzer::analyzeStatement(const AstNode& stmt) {
    switch (stmt.kind) {
        case AstKind::Block:
            analyzeBlock(static_cast<const Block&>(stmt));
            break;
        case AstKind::VarDecl:
            declareLocal(static_cast<const VarDecl&>(stmt));
            break;
        case AstKind::If:
            analyzeIf(static_cast<const If&>(stmt));
            break;
        case AstKind::While:
            analyzeWhile(static_cast<const While&>(stmt));
            break;
        case AstKind::For:
            analyzeFor(static_cast<const For&>(stmt));
            break;
        case AstKind::Return:
            checkReturn(static_cast<const Return&>(stmt));
            break;
        case AstKind::Break:
            if (loopDepth_ == 0) {
                // No dedicated DiagCode exists for misplaced control
                // transfers in the diagnostics contract; E3007 carries the
                // message (v0.1 contract gap).
                errorAt(diag::DiagCode::SemanticBadOperandType, stmt.span,
                        "'break' outside of a loop");
            }
            break;
        case AstKind::Continue:
            if (loopDepth_ == 0) {
                errorAt(diag::DiagCode::SemanticBadOperandType, stmt.span,
                        "'continue' outside of a loop");
            }
            break;
        case AstKind::ExprStmt:
            analyzeExpr(static_cast<const ExprStmt&>(stmt).expr.get());
            break;
        default:
            // Expressions used directly as statements.
            analyzeExpr(&stmt);
            break;
    }
}

// ---- expressions ---------------------------------------------------------------

void Analyzer::checkUninitializedRead(const Ident& node, const VarInfo& var) {
    if (var.kind != SymbolKind::Local) {
        return;  // globals are zero-initialized; params always assigned
    }
    if (assigned_[static_cast<std::size_t>(var.id) - 1] != 0) {
        return;
    }
    // Warning, not error (docs/decisions.md definite-assignment row). No
    // dedicated DiagCode exists in the v0.1 contract; documented gap.
    std::vector<diag::DiagnosticNote> notes;
    notes.push_back({var.span, "'" + var.name + "' declared without an initializer here"});
    warnAt(diag::DiagCode::SemanticBadOperandType, node.span,
           "variable '" + var.name + "' may be read before it is assigned",
           std::move(notes));
}

void Analyzer::markAssigned(const AstNode* placeChain) {
    const AstNode* n = placeChain;
    while (n != nullptr && n->kind == AstKind::Paren) {
        n = static_cast<const Paren*>(n)->inner.get();
    }
    if (n == nullptr || n->kind != AstKind::Ident) {
        return;
    }
    const auto it = result_->resolvedSymbols.find(n);
    if (it == result_->resolvedSymbols.end()) {
        return;
    }
    const VarInfo& var = symbol(it->second);
    if (var.kind == SymbolKind::Local) {
        assigned_[static_cast<std::size_t>(var.id) - 1] = 1;
    }
}

ir::TypeId Analyzer::analyzeIdent(const Ident& node, bool suppressUninitRead) {
    const Found found = lookup(node.name);
    if (!found.found) {
        errorAt(diag::DiagCode::SemanticUnknownName, node.span,
                "'" + node.name + "' is not declared");
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    if (found.isVar) {
        const VarInfo& var = symbol(found.symbol);
        result_->resolvedSymbols[&node] = found.symbol;
        if (var.kind == SymbolKind::Global && var.type == ir::TypeId::Invalid) {
            // An 'auto' global declared later: its type is not inferred yet.
            errorAt(diag::DiagCode::SemanticTypeMismatch, node.span,
                    "global '" + node.name +
                        "' is used before its 'auto' type is inferred");
            setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
            return ir::TypeId::Invalid;
        }
        if (!suppressUninitRead) {
            checkUninitializedRead(node, var);
        }
        setNode(&node, var.type,
                var.isConst ? ValueCategory::ReadOnlyPlace
                            : ValueCategory::WritablePlace);
        return var.type;
    }
    if (found.enumConst != nullptr) {
        // v0.2: enumerator constant. A compile-time constant of the enum's
        // nominal type (recorded decision); the IR builder folds it to a
        // literal.
        setNode(&node, found.enumConst->enumType, ValueCategory::Value);
        return found.enumConst->enumType;
    }
    // v0.3 function values (Design §4.5/§16.10, recorded in
    // docs/decisions.md): a bare function name in value position is that
    // function's address when the name is unambiguous. Builtins keep the
    // v0.1 restriction — §6.2 LOCKED names have no declaration whose address
    // could be taken.
    if (found.overloads != nullptr &&
        !functionById(found.overloads->front()).isBuiltin) {
        if (found.overloads->size() > 1) {
            std::vector<diag::DiagnosticNote> notes;
            for (const ir::FunctionId cand : *found.overloads) {
                notes.push_back({functionById(cand).span, "candidate declared here"});
            }
            errorAt(diag::DiagCode::SemanticAmbiguousOverload, node.span,
                    "'" + node.name +
                        "' is overloaded; a function value requires a unique "
                        "candidate",
                    std::move(notes));
            setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
            return ir::TypeId::Invalid;
        }
        const ir::TypeId fnPtr = fnPtrTypeFor(functionById(found.overloads->front()));
        if (fnPtr == ir::TypeId::Invalid) {
            // Incomplete signature; already diagnosed.
            setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
            return ir::TypeId::Invalid;
        }
        // Keyed by the Ident itself: the IR builder and interpreter look a
        // function value up by exactly this node.
        result_->functionValues[&node] = found.overloads->front();
        setNode(&node, fnPtr, ValueCategory::Value);
        return fnPtr;
    }
    // Function name in value position: the v0.3 function-value rule covers
    // user functions and externs; builtins keep the v0.1 restriction (§6.2
    // LOCKED names have no declaration to address).
    errorAt(diag::DiagCode::SemanticTypeMismatch, node.span,
            "'" + node.name + "' is a function and cannot be used as a value");
    setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
    return ir::TypeId::Invalid;
}

ir::TypeId Analyzer::analyzeCondition(const AstNode* cond) {
    if (cond == nullptr) {
        return ir::TypeId::Invalid;
    }
    const ir::TypeId t = analyzeExpr(cond);
    if (t == ir::TypeId::Invalid) {
        return t;
    }
    if (!types_.isBool(t)) {
        errorAt(diag::DiagCode::SemanticBadOperandType, cond->span,
                "condition must be 'bool', got '" + typeName(t) + "'");
    }
    return t;
}

ir::TypeId Analyzer::analyzeUnary(const Unary& node) {
    const AstNode* operand = node.operand.get();
    if (node.op == UnaryOp::Neg) {
        // Literal-aware default typing so `-128` types as i32 and adapts to i8.
        if (operand != nullptr && operand->kind == AstKind::IntLit) {
            const std::uint64_t v = static_cast<const IntLit*>(operand)->value;
            ir::TypeId t = ir::TypeId::Invalid;
            if (v <= kI32Max) {
                t = types_.prim(ir::PrimKind::I32);
            } else if (v <= kI64NegBound) {
                t = types_.prim(ir::PrimKind::I64);
            } else {
                errorAt(diag::DiagCode::SemanticBadOperandType, node.span,
                        "integer literal out of range");
            }
            // The operand literal must also carry a checked type: the
            // LogicalIR builder lowers the operand as its own node (§29.10
            // every typed expression has a valid type), and without this
            // entry every negative literal failed lowering with "expression
            // has no checked semantic type" (found by the wave-3 golden
            // 399/402 regressions; no earlier golden used a negative literal).
            setNode(operand, t, ValueCategory::Value);
            setNode(&node, t, ValueCategory::Value);
            return t;
        }
        const ir::TypeId t = analyzeExpr(operand);
        if (t == ir::TypeId::Invalid) {
            setNode(&node, t, ValueCategory::Value);
            return t;
        }
        const bool ok = (types_.isSigned(t) && types_.isIntegral(t)) || types_.isFloat(t);
        if (!ok) {
            errorAt(diag::DiagCode::SemanticBadOperandType, node.span,
                    "unary '-' requires a signed or floating operand, got '" +
                        typeName(t) + "'");
            setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
            return ir::TypeId::Invalid;
        }
        setNode(&node, t, ValueCategory::Value);
        return t;
    }
    const ir::TypeId t = node.op == UnaryOp::AddrOf
                             ? analyzeExpr(operand, false, /*asPlace=*/true)
                             : analyzeExpr(operand);
    if (t == ir::TypeId::Invalid) {
        setNode(&node, t, ValueCategory::Value);
        return t;
    }
    switch (node.op) {
        case UnaryOp::Not:
            if (!types_.isBool(t)) {
                errorAt(diag::DiagCode::SemanticBadOperandType, node.span,
                        "'!' requires a bool operand, got '" + typeName(t) + "'");
                setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
                return ir::TypeId::Invalid;
            }
            setNode(&node, t, ValueCategory::Value);
            return t;
        case UnaryOp::BitNot:
            if (!types_.isIntegral(t)) {
                errorAt(diag::DiagCode::SemanticBadOperandType, node.span,
                        "'~' requires an integral operand, got '" + typeName(t) + "'");
                setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
                return ir::TypeId::Invalid;
            }
            setNode(&node, t, ValueCategory::Value);
            return t;
        case UnaryOp::Deref: {
            // v0.3 §16.10 (the C rule, recorded): dereferencing a function
            // pointer yields the function pointer itself, so `(*p)(args)`
            // types the callee as p's own fn-ptr type — an indirect call.
            if (types_.isFnPtr(t)) {
                setNode(&node, t, ValueCategory::Value);
                return t;
            }
            if (!types_.isPointer(t)) {
                errorAt(diag::DiagCode::SemanticBadOperandType, node.span,
                        "cannot dereference non-pointer type '" + typeName(t) + "'");
                setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
                return ir::TypeId::Invalid;
            }
            const ir::TypeRecord& rec = types_.info(t);
            if (types_.isVoid(rec.pointee)) {
                errorAt(diag::DiagCode::SemanticBadOperandType, node.span,
                        "cannot dereference 'void*'");
                setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
                return ir::TypeId::Invalid;
            }
            setNode(&node, rec.pointee,
                    rec.pointeeConst ? ValueCategory::ReadOnlyPlace
                                     : ValueCategory::WritablePlace);
            return rec.pointee;
        }
        case UnaryOp::AddrOf: {
            // v0.3 §4.5/§16.10 (recorded): `&f` where f names a function or
            // extern declaration is the function-pointer VALUE of f's
            // signature. Builtins are excluded (§6.2 LOCKED names have no
            // declaration to address; the v0.1 behavior is kept for them).
            // The IR builder and interpreter unwrap parentheses identically,
            // so the functionValues entry is keyed by the unwrapped Ident
            // (the same node analyzeIdent typed as the fn-ptr value while
            // analyzing the operand); consumers read the Unary node's type.
            // An overloaded name cannot reach this branch: analyzeIdent
            // returns Invalid for it and the Invalid-operand check above
            // exits first, so the single-candidate path below is the only
            // live one.
            const AstNode* valueOperand = node.operand.get();
            while (valueOperand != nullptr && valueOperand->kind == AstKind::Paren) {
                valueOperand =
                    static_cast<const Paren*>(valueOperand)->inner.get();
            }
            if (valueOperand != nullptr && valueOperand->kind == AstKind::Ident) {
                const auto* valueIdent = static_cast<const Ident*>(valueOperand);
                const Found found = lookup(valueIdent->name);
                if (found.found && !found.isVar && found.enumConst == nullptr &&
                    found.overloads != nullptr &&
                    !functionById(found.overloads->front()).isBuiltin) {
                    const ir::TypeId fnPtr =
                        fnPtrTypeFor(functionById(found.overloads->front()));
                    if (fnPtr == ir::TypeId::Invalid) {
                        // Incomplete signature; already diagnosed.
                        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
                        return ir::TypeId::Invalid;
                    }
                    result_->functionValues[valueIdent] = found.overloads->front();
                    setNode(&node, fnPtr, ValueCategory::Value);
                    return fnPtr;
                }
            }
            const auto catIt = result_->nodeCategories.find(operand);
            const bool isPlace =
                catIt != result_->nodeCategories.end() &&
                catIt->second != ValueCategory::Value;
            if (!isPlace) {
                errorAt(diag::DiagCode::SemanticBadOperandType, node.span,
                        "cannot take the address of a value expression");
                setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
                return ir::TypeId::Invalid;
            }
            const ir::TypeId ptr =
                types_.pointerTo(t, catIt->second == ValueCategory::ReadOnlyPlace);
            setNode(&node, ptr, ValueCategory::Value);
            return ptr;
        }
        default:
            break;
    }
    setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
    return ir::TypeId::Invalid;
}

ir::TypeId Analyzer::analyzeBinary(const Binary& node) {
    const AstNode* lhsNode = node.lhs.get();
    const AstNode* rhsNode = node.rhs.get();
    ir::TypeId lt = analyzeExpr(lhsNode);
    ir::TypeId rt = analyzeExpr(rhsNode);
    if (lt == ir::TypeId::Invalid || rt == ir::TypeId::Invalid) {
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    const char* opName = "operator";
    switch (node.op) {
        case BinaryOp::Add: opName = "+"; break;
        case BinaryOp::Sub: opName = "-"; break;
        case BinaryOp::Mul: opName = "*"; break;
        case BinaryOp::Div: opName = "/"; break;
        case BinaryOp::Rem: opName = "%"; break;
        case BinaryOp::BitAnd: opName = "&"; break;
        case BinaryOp::BitOr: opName = "|"; break;
        case BinaryOp::BitXor: opName = "^"; break;
        case BinaryOp::Shl: opName = "<<"; break;
        case BinaryOp::Shr: opName = ">>"; break;
        case BinaryOp::Eq: opName = "=="; break;
        case BinaryOp::Ne: opName = "!="; break;
        case BinaryOp::Lt: opName = "<"; break;
        case BinaryOp::Le: opName = "<="; break;
        case BinaryOp::Gt: opName = ">"; break;
        case BinaryOp::Ge: opName = ">="; break;
        case BinaryOp::And: opName = "&&"; break;
        case BinaryOp::Or: opName = "||"; break;
    }
    const auto bad = [this, &node, opName](const std::string& why) -> ir::TypeId {
        errorAt(diag::DiagCode::SemanticBadOperandType, node.span,
                "invalid operands to '" + std::string(opName) + "': " + why);
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    };

    const bool isAdd = node.op == BinaryOp::Add;
    const bool isSub = node.op == BinaryOp::Sub;
    const bool cmpEq = node.op == BinaryOp::Eq || node.op == BinaryOp::Ne;
    const bool cmpRel =
        node.op == BinaryOp::Lt || node.op == BinaryOp::Le ||
        node.op == BinaryOp::Gt || node.op == BinaryOp::Ge;
    const bool logic = node.op == BinaryOp::And || node.op == BinaryOp::Or;

    // Pointer arithmetic (Design §4.4: element-scaled; any integral index).
    if (isAdd || isSub) {
        // v0.3 §16.5/§16.10: element scaling requires an object pointee; a
        // function pointer's pointee record has no size and cannot be
        // dereferenced as an object (type-table contract), so fn-ptr
        // operands are rejected here. Letting them through surfaces later
        // as defect-class E4001/E4002 lowering failures instead of a
        // semantic diagnostic.
        if (types_.isFnPtr(lt) || types_.isFnPtr(rt)) {
            return bad("pointer arithmetic requires an object pointer, got '" +
                       typeName(types_.isFnPtr(lt) ? lt : rt) + "'");
        }
        if (types_.isPointer(lt) && types_.isPointer(rt)) {
            if (isSub && lt == rt) {
                // Pointer subtraction result type (docs/decisions.md: i64).
                const ir::TypeId i64 = types_.prim(ir::PrimKind::I64);
                setNode(&node, i64, ValueCategory::Value);
                return i64;
            }
            return bad("pointer and pointer operands; pointer subtraction "
                       "requires identical pointer types");
        }
        if (types_.isPointer(lt) && types_.isIntegral(rt)) {
            setNode(&node, lt, ValueCategory::Value);
            return lt;
        }
        if (types_.isPointer(rt) && types_.isIntegral(lt) && isAdd) {
            setNode(&node, rt, ValueCategory::Value);
            return rt;
        }
        if (types_.isPointer(lt) || types_.isPointer(rt)) {
            return bad("pointer requires an integral operand, got '" +
                        typeName(types_.isPointer(lt) ? rt : lt) + "'");
        }
    }
    // Pointer comparisons: identical pointer types, or one side void* (null).
    if ((cmpEq || cmpRel) && (types_.isPointer(lt) || types_.isPointer(rt))) {
        // v0.3 §16.10 (recorded): fn-pointer comparisons accept ==/!= within
        // one fn-ptr type or against null ONLY; relational ordering is the
        // same rejection class as fn-ptr pointer arithmetic above (an
        // object address the rule never grants).
        if (cmpRel && (types_.isFnPtr(lt) || types_.isFnPtr(rt))) {
            return bad("pointer ordering requires an object pointer, got '" +
                       typeName(types_.isFnPtr(lt) ? lt : rt) + "'");
        }
        const bool bothPtr = types_.isPointer(lt) && types_.isPointer(rt);
        if (bothPtr && lt == rt) {
            const ir::TypeId b = types_.prim(ir::PrimKind::Bool);
            setNode(&node, b, ValueCategory::Value);
            return b;
        }
        if (bothPtr && cmpEq) {
            // v0.3 §16.10: the null literal is the one void* -> fn-ptr
            // adaptation (the same rule as checkConversion); any other
            // void* expression compares only against object pointers.
            if (types_.isPointerToVoid(lt) &&
                (lhsNode->kind == AstKind::NullLit || !types_.isFnPtr(rt))) {
                result_->conversions[lhsNode] =
                    ConvRecord{lt, rt, ConvKind::VoidPtrToObjPtr};
                const ir::TypeId b = types_.prim(ir::PrimKind::Bool);
                setNode(&node, b, ValueCategory::Value);
                return b;
            }
            if (types_.isPointerToVoid(rt) &&
                (rhsNode->kind == AstKind::NullLit || !types_.isFnPtr(lt))) {
                result_->conversions[rhsNode] =
                    ConvRecord{rt, lt, ConvKind::VoidPtrToObjPtr};
                const ir::TypeId b = types_.prim(ir::PrimKind::Bool);
                setNode(&node, b, ValueCategory::Value);
                return b;
            }
        }
        return bad("pointer comparison requires identical pointer types");
    }
    // Shifts: any integral shift count; result is the left type. A literal
    // count adapts to the left type (the recorded literal-adaptation rule
    // the other arithmetic operators use) so `v << 3` checks with both
    // operands at the left type instead of lowering a mismatched binary no
    // conversion record explains (defect-class E4001).
    if (node.op == BinaryOp::Shl || node.op == BinaryOp::Shr) {
        if (!types_.isIntegral(lt) || !types_.isIntegral(rt)) {
            return bad("shift requires integral operands, got '" + typeName(lt) +
                       "' and '" + typeName(rt) + "'");
        }
        if (rt != lt && literalOf(rhsNode) != std::nullopt &&
            adaptLiteralTo(rhsNode, rt, lt)) {
            rt = lt;
        }
        if (rt != lt) {
            return bad("operands have different types '" + typeName(lt) + "' and '" +
                       typeName(rt) + "'; use an explicit 'as' cast");
        }
        setNode(&node, lt, ValueCategory::Value);
        return lt;
    }
    // Short-circuit logical operators.
    if (logic) {
        if (!types_.isBool(lt) || !types_.isBool(rt)) {
            return bad("requires bool operands, got '" + typeName(lt) + "' and '" +
                       typeName(rt) + "'");
        }
        setNode(&node, lt, ValueCategory::Value);
        return lt;
    }
    // v0.2: enumerator comparison is legal between values of the SAME
    // nominal enum type (recorded decision); mixed enums or enum/int
    // comparisons take an explicit `as` cast first.
    if (cmpEq && types_.isEnum(lt) && lt == rt) {
        const ir::TypeId b = types_.prim(ir::PrimKind::Bool);
        setNode(&node, b, ValueCategory::Value);
        return b;
    }
    // v0.3 §16.8 (recorded): the same nominal rule for distinct types —
    // equality between values of one distinct identity; anything else takes
    // an explicit `as` to/from the representation first. Arithmetic on
    // distinct values is rejected by the numeric checks below (exact
    // TypeId equality or an explicit cast, never adaptation).
    if (cmpEq && types_.isDistinct(lt) && lt == rt) {
        const ir::TypeId b = types_.prim(ir::PrimKind::Bool);
        setNode(&node, b, ValueCategory::Value);
        return b;
    }
    // Remaining operators: scalar operands. Literal-like operands adapt to
    // the other side's scalar type when lossless (the recorded literal
    // rows' initialization/assignment rule, extended to operator context).
    if (cmpEq && types_.isBool(lt) && types_.isBool(rt)) {
        setNode(&node, lt, ValueCategory::Value);  // bool == bool
        return lt;
    }
    if (!isScalar(lt) || !isScalar(rt) || types_.isBool(lt) || types_.isBool(rt)) {
        return bad("operands must be numeric, got '" + typeName(lt) + "' and '" +
                   typeName(rt) + "'");
    }
    if (lt != rt) {
        if (literalOf(lhsNode) != std::nullopt && adaptLiteralTo(lhsNode, lt, rt)) {
            lt = rt;
        } else if (literalOf(rhsNode) != std::nullopt && adaptLiteralTo(rhsNode, rt, lt)) {
            rt = lt;
        }
    }
    if (lt != rt) {
        return bad("operands have different types '" + typeName(lt) + "' and '" +
                   typeName(rt) + "'; use an explicit 'as' cast");
    }
    const bool integralOp = types_.isIntegral(lt);
    const bool bitwise = node.op == BinaryOp::BitAnd || node.op == BinaryOp::BitOr ||
                         node.op == BinaryOp::BitXor;
    const bool rem = node.op == BinaryOp::Rem;
    if ((bitwise || rem) && !integralOp) {
        return bad(std::string(opName) + " requires integral operands, got '" +
                   typeName(lt) + "'");
    }
    if (cmpEq || cmpRel) {
        const ir::TypeId b = types_.prim(ir::PrimKind::Bool);
        setNode(&node, b, ValueCategory::Value);
        return b;
    }
    setNode(&node, lt, ValueCategory::Value);
    return lt;
}

ir::TypeId Analyzer::analyzeAssign(const Assign& node) {
    // The destination place's subexpressions are evaluated before the stored
    // value (Design §29.5).
    const AstNode* target = node.target.get();
    bool directIdent = true;
    for (const AstNode* n = target; n != nullptr;) {
        if (n->kind == AstKind::Paren) {
            n = static_cast<const Paren*>(n)->inner.get();
        } else if (n->kind == AstKind::Ident) {
            break;
        } else {
            directIdent = false;
            break;
        }
    }
    const bool savedAssignTarget = inAssignTarget_;
    inAssignTarget_ = true;
    const ir::TypeId targetType = analyzeExpr(target, directIdent, /*asPlace=*/true);
    inAssignTarget_ = savedAssignTarget;
    const ir::TypeId valueType = analyzeExpr(node.value.get());
    if (targetType == ir::TypeId::Invalid || valueType == ir::TypeId::Invalid) {
        setNode(&node, targetType, ValueCategory::Value);
        if (targetType != ir::TypeId::Invalid) {
            markAssigned(target);
        }
        return targetType;
    }
    if (isAggregateRepr(targetType)) {
        // Recorded v0.2 restriction: aggregate assignment (including array
        // assignment) is not in the subset; element/member stores only. v0.3:
        // a distinct over an aggregate is the same restriction (recorded) —
        // the wrapper must not smuggle whole-aggregate copies past it.
        errorAt(diag::DiagCode::SemanticAggregateByValue, target->span,
                "cannot assign to an aggregate of type '" + typeName(targetType) +
                    "' in the v0.2 subset");
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    const auto catIt = result_->nodeCategories.find(target);
    const ValueCategory cat =
        catIt != result_->nodeCategories.end() ? catIt->second : ValueCategory::Value;
    if (cat == ValueCategory::ReadOnlyPlace) {
        std::vector<diag::DiagnosticNote> notes;
        const auto symIt = result_->resolvedSymbols.find(target);
        if (symIt != result_->resolvedSymbols.end()) {
            notes.push_back({symbol(symIt->second).span,
                             "declared const here"});
        }
        errorAt(diag::DiagCode::SemanticConstAssignment, target->span,
                "cannot assign to a const target", std::move(notes));
    } else if (cat == ValueCategory::Value) {
        errorAt(diag::DiagCode::SemanticBadOperandType, target->span,
                "assignment target is not a writable place");
    } else {
        checkConversion(node.value.get(), valueType, targetType,
                        "assigning to a place of type '" + typeName(targetType) + "'",
                        diag::DiagCode::SemanticTypeMismatch);
    }
    markAssigned(target);
    setNode(&node, targetType, ValueCategory::Value);
    return targetType;
}

ir::TypeId Analyzer::analyzeCompoundAssign(const CompoundAssign& node) {
    const AstNode* target = node.target.get();
    // Place form: an array/struct target must stay an aggregate so the
    // scalar checks below reject it (a decayed pointer target would
    // silently rebind local pointers instead of failing).
    const ir::TypeId targetType = analyzeExpr(target, false, /*asPlace=*/true);
    const ir::TypeId valueType = analyzeExpr(node.value.get());
    if (targetType == ir::TypeId::Invalid) {
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    const auto catIt = result_->nodeCategories.find(target);
    const ValueCategory cat =
        catIt != result_->nodeCategories.end() ? catIt->second : ValueCategory::Value;
    const auto opError = [this, &node, target](const std::string& why) {
        errorAt(diag::DiagCode::SemanticBadOperandType, target->span,
                "invalid compound assignment operand: " + why);
    };
    if (cat == ValueCategory::ReadOnlyPlace) {
        std::vector<diag::DiagnosticNote> notes;
        const auto symIt = result_->resolvedSymbols.find(target);
        if (symIt != result_->resolvedSymbols.end()) {
            notes.push_back({symbol(symIt->second).span, "declared const here"});
        }
        errorAt(diag::DiagCode::SemanticConstAssignment, target->span,
                "cannot assign to a const target", std::move(notes));
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    if (cat == ValueCategory::Value) {
        errorAt(diag::DiagCode::SemanticBadOperandType, target->span,
                "assignment target is not a writable place");
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    if (valueType == ir::TypeId::Invalid) {
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    const bool addSub = node.op == AssignOp::Add || node.op == AssignOp::Sub;
    const bool shift = node.op == AssignOp::Shl || node.op == AssignOp::Shr;
    const bool bitwise = node.op == AssignOp::BitAnd || node.op == AssignOp::BitOr ||
                         node.op == AssignOp::BitXor;
    const bool rem = node.op == AssignOp::Rem;
    if (addSub && types_.isPointer(targetType)) {
        // Same object-pointee rule as binary pointer arithmetic (v0.3
        // §16.5/§16.10): a fn-ptr target would otherwise lower as a
        // defect-class binary (E4001), not a semantic rejection.
        if (types_.isFnPtr(targetType)) {
            opError("pointer arithmetic requires an object pointer, got '" +
                    typeName(targetType) + "'");
            setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
            return ir::TypeId::Invalid;
        }
        if (!types_.isIntegral(valueType)) {
            opError("pointer arithmetic requires an integral operand, got '" +
                    typeName(valueType) + "'");
        }
        markAssigned(target);
        setNode(&node, targetType, ValueCategory::Value);
        return targetType;
    }
    if (!isScalar(targetType) || types_.isBool(targetType)) {
        opError("target must be numeric, got '" + typeName(targetType) + "'");
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    if ((bitwise || rem || shift) && !types_.isIntegral(targetType)) {
        opError(std::string("target must be integral, got '") + typeName(targetType) +
                "'");
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    ir::TypeId valueTy = valueType;
    if (valueTy != targetType) {
        if (literalOf(node.value.get()) != std::nullopt &&
            adaptLiteralTo(node.value.get(), valueTy, targetType)) {
            valueTy = targetType;
        }
    }
    if (shift) {
        if (!types_.isIntegral(valueTy)) {
            opError("shift count must be integral, got '" + typeName(valueTy) + "'");
        }
    } else if (bitwise || rem) {
        if (valueTy != targetType || !types_.isIntegral(valueTy)) {
            opError("operand must be '" + typeName(targetType) + "', got '" +
                    typeName(valueTy) + "'");
        }
    } else if (valueTy != targetType) {  // arithmetic value use
        // v0.3 recorded rule: no non-literal f64 <-> f32 conversion exists
        // (checkConversion's set), so a mixed-width float compound assign
        // must reject here instead of lowering a silently converted binary
        // that no conversion record explains (defect-class E4001).
        opError("operand must be '" + typeName(targetType) + "', got '" +
                typeName(valueTy) + "'");
    }
    markAssigned(target);
    setNode(&node, targetType, ValueCategory::Value);
    return targetType;
}

ir::TypeId Analyzer::fnPtrTypeFor(const FuncInfo& fn) const {
    // v0.3 (Design §16.10): the function-pointer value type of a signature —
    // one pointer over the structurally interned Function record — so `&f`
    // and a matching `ret(*)(params)` declaration share one TypeId.
    if (fn.returnType == ir::TypeId::Invalid) {
        return ir::TypeId::Invalid;
    }
    for (const ir::TypeId param : fn.paramTypes) {
        if (param == ir::TypeId::Invalid) {
            return ir::TypeId::Invalid;
        }
    }
    return types_.pointerTo(types_.functionType(fn.returnType, fn.paramTypes), false);
}

std::optional<ConvKind> Analyzer::implicitConvKind(const AstNode* node, ir::TypeId from,
                                                 ir::TypeId to) const {
    // Pure (non-emitting) twin of checkConversion's accept set for overload
    // viability and ranking; it must agree with checkConversion exactly —
    // a viable candidate never fails the recorded check at selection time.
    if (from == ir::TypeId::Invalid || to == ir::TypeId::Invalid) {
        return ConvKind::Identity;  // already diagnosed; avoid cascades
    }
    if (from == to) {
        return ConvKind::Identity;
    }
    if (types_.isFnPtr(from) || types_.isFnPtr(to)) {
        // Same guard as checkConversion: only the null literal adapts.
        if (node->kind == AstKind::NullLit && types_.isFnPtr(to) &&
            types_.isPointerToVoid(from)) {
            return ConvKind::VoidPtrToObjPtr;
        }
        return std::nullopt;
    }
    if (node->kind == AstKind::FloatLit) {
        const ir::TypeRecord& rec = types_.info(to);
        if (rec.kind == ir::TypeKind::Prim && rec.prim == ir::PrimKind::F32) {
            return ConvKind::LiteralAdapt;
        }
    }
    if (const auto lit = literalOf(node)) {
        if (types_.isIntegral(to) && intFits(lit->value, lit->negated, to)) {
            return ConvKind::LiteralAdapt;
        }
        if (intExactInFloat(lit->value, to)) {
            return ConvKind::LiteralAdapt;
        }
    }
    if (types_.isPointer(from) && types_.isPointer(to)) {
        if (types_.isPointerToVoid(from)) {
            return ConvKind::VoidPtrToObjPtr;
        }
        if (types_.isPointerToVoid(to)) {
            return ConvKind::Identity;
        }
        const ir::TypeRecord& fr = types_.info(from);
        const ir::TypeRecord& tr = types_.info(to);
        if (!fr.pointeeConst && tr.pointeeConst && fr.pointee == tr.pointee) {
            return ConvKind::Qualification;
        }
    }
    return std::nullopt;
}

ir::TypeId Analyzer::checkIndirectCall(const Call& node, ir::TypeId fnPtr) {
    // v0.3 §16.10 (recorded): an indirect call through a callee expression
    // that already checked to the fn-ptr type `fnPtr` (a `p(args)` variable,
    // a `(*p)(args)` deref, or a bare function value). Verifies the arity
    // and each argument's implicit conversion (existing rules), records the
    // per-argument conversions (§29.7), types the Call node with the
    // signature's return (void included), and does NOT enter resolvedCalls —
    // the LogicalIR builder and the interpreter distinguish an indirect
    // call exactly by that absence.
    const ir::TypeId ret = types_.fnPtrReturn(fnPtr);
    const std::vector<ir::TypeId> params = types_.fnPtrParams(fnPtr);
    if (node.args.size() != params.size()) {
        errorAt(diag::DiagCode::SemanticArgCount, node.span,
                "indirect call through '" + typeName(fnPtr) + "' expects " +
                    std::to_string(params.size()) + " argument(s), got " +
                    std::to_string(node.args.size()));
    }
    // Arguments evaluate left to right (§29.6).
    const std::size_t count =
        node.args.size() < params.size() ? node.args.size() : params.size();
    for (std::size_t i = 0; i < node.args.size(); ++i) {
        const ir::TypeId at = analyzeExpr(node.args[i].get());
        if (at != ir::TypeId::Invalid &&
            (types_.isStruct(at) || types_.isUnion(at))) {
            // Arrays decayed to pointers above; structs/unions by value are
            // outside the v0.2 subset (recorded restriction).
            errorAt(diag::DiagCode::SemanticAggregateByValue, node.args[i]->span,
                    "cannot pass '" + typeName(at) + "' by value in the v0.2 "
                    "subset; pass a pointer");
        }
        if (i < count) {
            checkConversion(node.args[i].get(), at, params[i],
                            "passing argument " + std::to_string(i + 1) +
                                " through '" + typeName(fnPtr) + "'",
                            diag::DiagCode::SemanticTypeMismatch);
        }
    }
    setNode(&node, ret, ValueCategory::Value);
    return ret;
}

ir::TypeId Analyzer::resolveOverload(const Call& node, const Ident& callee,
                                    const std::vector<ir::FunctionId>& candidates) {
    // v0.3 overload resolution (Design §25 Phase 3; docs/decisions.md v0.3
    // ledger, recorded): arity first; viability = an implicit conversion
    // exists for every argument; ranking = the exact-match preference first
    // (fewest conversions of ANY kind, literal adaptation included), then the
    // fewest non-literal conversions (VoidPtrToObjPtr, Qualification, and
    // ArrayToPointer each count one; Identity and LiteralAdapt are free).
    // A unique best is selected and its per-argument conversions recorded;
    // a tie is ambiguity, never a guess.
    struct Scored {
        ir::FunctionId id;
        std::size_t conversions;  // any non-Identity conversion
        std::size_t nonLiteral;    // non-Identity, non-LiteralAdapt
    };
    // Arguments evaluate left to right (§29.6) BEFORE selection: viability
    // and ranking need their checked types.
    std::vector<ir::TypeId> argTypes(node.args.size(), ir::TypeId::Invalid);
    bool anyInvalid = false;
    for (std::size_t i = 0; i < node.args.size(); ++i) {
        argTypes[i] = analyzeExpr(node.args[i].get());
        if (argTypes[i] == ir::TypeId::Invalid) {
            anyInvalid = true;
        } else if (types_.isStruct(argTypes[i]) || types_.isUnion(argTypes[i])) {
            // Arrays decayed to pointers above; structs/unions by value are
            // outside the v0.2 subset (recorded restriction).
            errorAt(diag::DiagCode::SemanticAggregateByValue, node.args[i]->span,
                    "cannot pass '" + typeName(argTypes[i]) + "' by value in the "
                    "v0.2 subset; pass a pointer");
        }
    }
    std::vector<ir::FunctionId> arityMatched;
    for (const ir::FunctionId cand : candidates) {
        if (functionById(cand).paramTypes.size() == node.args.size()) {
            arityMatched.push_back(cand);
        }
    }
    if (arityMatched.empty()) {
        std::vector<diag::DiagnosticNote> notes;
        for (const ir::FunctionId cand : candidates) {
            notes.push_back({functionById(cand).span, "candidate declared here"});
        }
        errorAt(diag::DiagCode::SemanticArgCount, node.span,
                "no overload of '" + callee.name + "' takes " +
                    std::to_string(node.args.size()) + " argument(s)",
                std::move(notes));
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    if (anyInvalid) {
        // An argument expression is already diagnosed; mirror the v0.2
        // single-candidate behavior (resolve against the first arity-matched
        // candidate so the body checks continue, conversions skip Invalid).
        const ir::FunctionId selected = arityMatched.front();
        const FuncInfo& fn = functionById(selected);
        result_->resolvedCalls[&node] = fn.id;
        for (std::size_t i = 0; i < node.args.size(); ++i) {
            checkConversion(node.args[i].get(), argTypes[i], fn.paramTypes[i],
                            "passing argument " + std::to_string(i + 1) + " to '" +
                                fn.name + "'",
                            diag::DiagCode::SemanticTypeMismatch);
        }
        setNode(&node, fn.returnType, ValueCategory::Value);
        return fn.returnType;
    }
    std::vector<Scored> viable;
    for (const ir::FunctionId cand : arityMatched) {
        const std::vector<ir::TypeId>& params = functionById(cand).paramTypes;
        std::size_t conversions = 0;
        std::size_t nonLiteral = 0;
        bool ok = true;
        for (std::size_t i = 0; i < node.args.size(); ++i) {
            const std::optional<ConvKind> kind =
                implicitConvKind(node.args[i].get(), argTypes[i], params[i]);
            if (!kind.has_value()) {
                ok = false;
                break;
            }
            if (*kind != ConvKind::Identity) {
                ++conversions;
                if (*kind != ConvKind::LiteralAdapt) {
                    ++nonLiteral;
                }
            }
        }
        if (ok) {
            viable.push_back(Scored{cand, conversions, nonLiteral});
        }
    }
    if (viable.empty()) {
        std::vector<diag::DiagnosticNote> notes;
        for (const ir::FunctionId cand : arityMatched) {
            notes.push_back({functionById(cand).span, "candidate declared here"});
        }
        errorAt(diag::DiagCode::SemanticNotCallable, node.span,
                "no overload of '" + callee.name +
                    "' is viable for the argument types",
                std::move(notes));
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    // Lexicographic minimum of (conversions, nonLiteral) — the exact-match
    // preference first, then the fewest non-literal conversions.
    std::size_t bestConversions = viable.front().conversions;
    std::size_t bestNonLiteral = viable.front().nonLiteral;
    for (const Scored& s : viable) {
        if (std::make_pair(s.conversions, s.nonLiteral) <
            std::make_pair(bestConversions, bestNonLiteral)) {
            bestConversions = s.conversions;
            bestNonLiteral = s.nonLiteral;
        }
    }
    std::vector<ir::FunctionId> best;
    for (const Scored& s : viable) {
        if (s.conversions == bestConversions && s.nonLiteral == bestNonLiteral) {
            best.push_back(s.id);
        }
    }
    if (best.size() > 1) {
        std::vector<diag::DiagnosticNote> notes;
        for (const ir::FunctionId cand : best) {
            notes.push_back({functionById(cand).span, "candidate declared here"});
        }
        errorAt(diag::DiagCode::SemanticAmbiguousOverload, node.span,
                "call to '" + callee.name + "' is ambiguous", std::move(notes));
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    const FuncInfo& fn = functionById(best.front());
    result_->resolvedCalls[&node] = fn.id;
    // Record the selected candidate's per-argument conversions (§29.7:
    // explicit in LogicalIR even where the source omits a cast).
    for (std::size_t i = 0; i < node.args.size(); ++i) {
        checkConversion(node.args[i].get(), argTypes[i], fn.paramTypes[i],
                        "passing argument " + std::to_string(i + 1) + " to '" +
                            fn.name + "'",
                        diag::DiagCode::SemanticTypeMismatch);
    }
    setNode(&node, fn.returnType, ValueCategory::Value);
    return fn.returnType;
}

ir::TypeId Analyzer::analyzeCall(const Call& node) {
    const AstNode* callee = node.callee.get();
    if (callee == nullptr) {
        errorAt(diag::DiagCode::SemanticNotCallable, node.span,
                "callee is not a name");
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    // v0.3 §16.10 (recorded): a callee expression that is not a plain name
    // is legal when it checks to a function-pointer type — the indirect
    // call `(*p)(args)` (and any other expression of fn-ptr type).
    if (callee->kind != AstKind::Ident) {
        const ir::TypeId calleeType = analyzeExpr(callee);
        if (calleeType != ir::TypeId::Invalid && types_.isFnPtr(calleeType)) {
            return checkIndirectCall(node, calleeType);
        }
        errorAt(diag::DiagCode::SemanticNotCallable, node.span,
                "callee is not a name");
        // Still check arguments for further diagnostics.
        for (const auto& arg : node.args) {
            analyzeExpr(arg.get());
        }
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    const auto* calleeIdent = static_cast<const Ident*>(callee);
    const Found found = lookup(calleeIdent->name);
    if (!found.found) {
        // A generic call the generics pass could not expand keeps its name
        // unregistered here; a call carrying explicit type arguments that
        // still reached this pass was likewise never rewritten (§16.9).
        errorAt(diag::DiagCode::SemanticUnknownName, callee->span,
                "'" + calleeIdent->name + "' is not declared" +
                    (node.explicitTypeArgs.empty()
                         ? std::string()
                         : " (a generic call is expanded by the generics pass "
                           "before semantic analysis)"));
        // Still check arguments for further diagnostics.
        for (const auto& arg : node.args) {
            analyzeExpr(arg.get());
        }
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    if (found.isVar) {
        // v0.3 §16.10: a variable of function-pointer type in callee
        // position is an indirect call `p(args)`.
        const VarInfo& var = symbol(found.symbol);
        if (var.type != ir::TypeId::Invalid && types_.isFnPtr(var.type)) {
            if (!node.explicitTypeArgs.empty()) {
                // v0.3 §16.9 (recorded misuse): explicit type arguments on a
                // non-generic callee never reached a generics rewrite — a
                // fn-ptr variable is a legal callee, so without this check
                // the argument list would be silently dropped (E3001).
                errorAt(diag::DiagCode::SemanticUnknownName, callee->span,
                        "'" + calleeIdent->name + "' is not a generic function; "
                        "real instantiations are rewritten by the generics pass");
                for (const auto& arg : node.args) {
                    analyzeExpr(arg.get());
                }
                setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
                return ir::TypeId::Invalid;
            }
            // Analyzing the callee records its symbol, type, and value
            // category (a read of the fn-ptr cell, §29.5).
            const ir::TypeId calleeType = analyzeExpr(callee);
            if (calleeType != ir::TypeId::Invalid && types_.isFnPtr(calleeType)) {
                return checkIndirectCall(node, calleeType);
            }
            setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
            return ir::TypeId::Invalid;
        }
        result_->resolvedSymbols[callee] = found.symbol;
        errorAt(diag::DiagCode::SemanticNotCallable, callee->span,
                "'" + calleeIdent->name + "' is not a function");
        for (const auto& arg : node.args) {
            analyzeExpr(arg.get());
        }
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    if (found.enumConst != nullptr) {
        // v0.2 latent defect (fixed with v0.3): an enumerator name in callee
        // position previously fell through to an invalid function index.
        errorAt(diag::DiagCode::SemanticNotCallable, callee->span,
                "'" + calleeIdent->name + "' is not a function");
        for (const auto& arg : node.args) {
            analyzeExpr(arg.get());
        }
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    // Direct call. A single candidate keeps the v0.2 checking path
    // byte-for-byte; an overload set resolves per the v0.3 rules.
    // v0.3 §16.9 (recorded misuse): explicit type arguments reaching this
    // point name a non-generic callee — the generics pass rewrites real
    // instantiations and clears their argument lists, so anything left
    // here was never rewritten and must not be silently dropped (E3001).
    if (!node.explicitTypeArgs.empty()) {
        errorAt(diag::DiagCode::SemanticUnknownName, callee->span,
                "'" + calleeIdent->name + "' is not a generic function; real "
                "instantiations are rewritten by the generics pass");
        // Still check arguments for further diagnostics.
        for (const auto& arg : node.args) {
            analyzeExpr(arg.get());
        }
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    const std::vector<ir::FunctionId>& candidates = *found.overloads;
    if (candidates.size() == 1) {
        const FuncInfo& fn = functionById(found.function);
        result_->resolvedCalls[&node] = fn.id;
        if (node.args.size() != fn.paramTypes.size()) {
            std::vector<diag::DiagnosticNote> notes;
            notes.push_back({fn.span, "'" + fn.name + "' declared here"});
            errorAt(diag::DiagCode::SemanticArgCount, node.span,
                    "call to '" + fn.name + "' expects " +
                        std::to_string(fn.paramTypes.size()) + " argument(s), got " +
                        std::to_string(node.args.size()),
                    std::move(notes));
        }
        // Arguments evaluate left to right (§29.6; recorded in the report).
        const std::size_t count =
            node.args.size() < fn.paramTypes.size() ? node.args.size()
                                                    : fn.paramTypes.size();
        for (std::size_t i = 0; i < node.args.size(); ++i) {
            const ir::TypeId at = analyzeExpr(node.args[i].get());
            if (at != ir::TypeId::Invalid &&
                (types_.isStruct(at) || types_.isUnion(at))) {
                // Arrays decayed to pointers above; structs/unions by value are
                // outside the v0.2 subset (recorded restriction).
                errorAt(diag::DiagCode::SemanticAggregateByValue, node.args[i]->span,
                        "cannot pass '" + typeName(at) + "' by value in the v0.2 "
                        "subset; pass a pointer");
            }
            if (i < count) {
                checkConversion(node.args[i].get(), at, fn.paramTypes[i],
                                "passing argument " + std::to_string(i + 1) + " to '" +
                                    fn.name + "'",
                                diag::DiagCode::SemanticTypeMismatch);
            }
        }
        setNode(&node, fn.returnType, ValueCategory::Value);
        return fn.returnType;
    }
    return resolveOverload(node, *calleeIdent, candidates);
}

ir::TypeId Analyzer::analyzeIndex(const Index& node) {
    const ir::TypeId base = analyzeExpr(node.base.get(), inAssignTarget_);
    const ir::TypeId index = analyzeExpr(node.index.get());
    if (base == ir::TypeId::Invalid || index == ir::TypeId::Invalid) {
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    if (!types_.isPointer(base)) {
        errorAt(diag::DiagCode::SemanticBadOperandType, node.base->span,
                "indexing requires a pointer base, got '" + typeName(base) + "'");
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    // v0.3 §16.10: indexing is element-scaled dereference of an OBJECT
    // pointee (§4.4); a fn-ptr's pointee record is not an object (and not a
    // value type), so `op[0]` must be rejected here instead of surfacing a
    // defect-class E4002 lowering failure.
    if (types_.isFnPtr(base)) {
        errorAt(diag::DiagCode::SemanticBadOperandType, node.base->span,
                "cannot index '" + typeName(base) +
                    "': a function pointer has no object pointee");
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    const ir::TypeRecord& rec = types_.info(base);
    if (types_.isVoid(rec.pointee)) {
        errorAt(diag::DiagCode::SemanticBadOperandType, node.base->span,
                "cannot index 'void*'");
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    if (!types_.isIntegral(index)) {
        errorAt(diag::DiagCode::SemanticBadOperandType, node.index->span,
                "index must be integral, got '" + typeName(index) + "'");
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    // p[i] is pointer-plus-index dereference (Design §4.4; no bounds checks).
    setNode(&node, rec.pointee,
            rec.pointeeConst ? ValueCategory::ReadOnlyPlace
                             : ValueCategory::WritablePlace);
    return rec.pointee;
}

ir::TypeId Analyzer::analyzeCast(const CastAs& node) {
    const ir::TypeId from = analyzeExpr(node.operand.get());
    if (node.targetType.isAuto) {
        errorAt(diag::DiagCode::SemanticBadCast, node.span,
                "'auto' is not a valid cast target");
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    const ir::TypeId to = resolveTypeRef(node.targetType, node.span);
    if (from == ir::TypeId::Invalid || to == ir::TypeId::Invalid) {
        setNode(&node, to == ir::TypeId::Invalid ? ir::TypeId::Invalid : to,
                ValueCategory::Value);
        return to;
    }
    if (!validAsCast(from, to)) {
        errorAt(diag::DiagCode::SemanticBadCast, node.span,
                "cannot cast from '" + typeName(from) + "' to '" + typeName(to) +
                    "'");
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    // The operand's value is converted (§29.7: explicit even when source
    // writes the cast).
    result_->conversions[node.operand.get()] =
        ConvRecord{from, to, ConvKind::ExplicitAs};
    setNode(&node, to, ValueCategory::Value);
    return to;
}

ir::TypeId Analyzer::decayIfNeeded(const AstNode* node, ir::TypeId t) {
    if (t == ir::TypeId::Invalid || !types_.isArray(t)) {
        return t;
    }
    // Design §4.4: an array place used as a value decays to a pointer to
    // its first element (pointerTo(element)). Recorded as an explicit
    // conversion per §29.7.
    const ir::TypeId ptr = types_.pointerTo(types_.info(t).elem, false);
    result_->conversions[node] = ConvRecord{t, ptr, ConvKind::ArrayToPointer};
    result_->nodeTypes[node] = ptr;
    result_->nodeCategories[node] = ValueCategory::Value;
    return ptr;
}

void Analyzer::internString(const StrLit& node) {
    const ir::TypeId u8 = types_.prim(ir::PrimKind::U8);
    // Synthesized const global `__str.N` of type u8[len+1]; its bytes are
    // the decoded literal content plus the terminating NUL, which the array
    // type accounts for (recorded decision). Identical literals share one
    // global; EVERY literal node still records its own symbol reference,
    // decay conversion, and type (§29.7).
    const ir::TypeId arr = types_.array(u8, node.value.size() + 1);
    const ir::TypeId ptr = types_.pointerTo(u8, false);
    ir::SymbolId sym = ir::SymbolId::Invalid;
    const auto existing = stringDedup_.find(node.value);
    if (existing != stringDedup_.end()) {
        sym = existing->second;
    } else {
        sym = addSymbol("__str." + std::to_string(stringCount_++), arr,
                        SymbolKind::Global, true, node.span);
        result_->stringData.emplace_back(sym, node.value);
        // The synthesized global is a declared variable for the IR
        // builders (keyed by the literal node, which owns stable storage
        // in the AST).
        result_->declaredVars[&node] = symbol(sym);
        stringDedup_.emplace(node.value, sym);
    }
    result_->stringSymbols[&node] = sym;
    result_->resolvedSymbols[&node] = sym;
    // The literal expression is the decay of that global.
    result_->conversions[&node] = ConvRecord{arr, ptr, ConvKind::ArrayToPointer};
    setNode(&node, ptr, ValueCategory::Value);
}

ir::TypeId Analyzer::analyzeMember(const Member& node) {
    // `base.name` (v0.2). The base is a struct/union place; `(*p).x` is the
    // pointer form (`->` deferred, recorded decision).
    const ir::TypeId base =
        analyzeExpr(node.base.get(), inAssignTarget_, true);
    if (base == ir::TypeId::Invalid) {
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    if (!types_.isStruct(base) && !types_.isUnion(base)) {
        errorAt(diag::DiagCode::SemanticBadOperandType, node.span,
                "member access requires a struct or union base, got '" +
                    typeName(base) + "'");
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    const std::int64_t index = types_.memberIndex(base, node.member);
    if (index < 0) {
        std::vector<diag::DiagnosticNote> notes;
        notes.push_back({node.base->span, "base has type '" + typeName(base) + "'"});
        errorAt(diag::DiagCode::SemanticUnknownMember, node.memberSpan,
                "'" + node.member + "' is not a member of '" + typeName(base) + "'",
                std::move(notes));
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    const ir::TypeRecord& rec = types_.info(base);
    const ir::TypeId memberType = rec.members[static_cast<std::size_t>(index)];
    // Place-ness propagates from the base (a read-only base gives a
    // read-only member).
    const auto catIt = result_->nodeCategories.find(node.base.get());
    const ValueCategory baseCat = catIt != result_->nodeCategories.end()
                                      ? catIt->second
                                      : ValueCategory::Value;
    const ValueCategory cat = baseCat == ValueCategory::ReadOnlyPlace
                                  ? ValueCategory::ReadOnlyPlace
                                  : baseCat;
    // Record the member index for the IR builder (LNode::intImm).
    setNode(&node, memberType, cat);
    return memberType;
}

ir::TypeId Analyzer::analyzeExpr(const AstNode* node, bool suppressUninitRead,
                                 bool asPlace) {
    const ir::TypeId t = analyzeExprInner(node, suppressUninitRead);
    // v0.2 decay (§4.4): array-typed values decay to element pointers at
    // every rvalue consumption. Place-form queries (assignment targets,
    // &-operands, member bases) opt out and are checked for aggregate
    // semantics by their callers.
    if (!asPlace && t != ir::TypeId::Invalid && types_.isArray(t)) {
        return decayIfNeeded(node, t);
    }
    return t;
}

ir::TypeId Analyzer::analyzeExprInner(const AstNode* node, bool suppressUninitRead) {
    if (node == nullptr) {
        return ir::TypeId::Invalid;
    }
    switch (node->kind) {
        case AstKind::IntLit: {
            // Default i32; u64 when the value does not fit i32
            // (docs/decisions.md integer-literal row).
            const auto* lit = static_cast<const IntLit*>(node);
            const ir::TypeId t = lit->value <= kI32Max
                                     ? types_.prim(ir::PrimKind::I32)
                                     : types_.prim(ir::PrimKind::U64);
            setNode(node, t, ValueCategory::Value);
            return t;
        }
        case AstKind::FloatLit: {
            // Default f64 (docs/decisions.md float-literal row).
            setNode(node, types_.prim(ir::PrimKind::F64), ValueCategory::Value);
            return types_.prim(ir::PrimKind::F64);
        }
        case AstKind::BoolLit:
            setNode(node, types_.prim(ir::PrimKind::Bool), ValueCategory::Value);
            return types_.prim(ir::PrimKind::Bool);
        case AstKind::NullLit: {
            // `null` types as void* (docs/decisions.md null row).
            const ir::TypeId t =
                types_.pointerTo(types_.prim(ir::PrimKind::Void), false);
            setNode(node, t, ValueCategory::Value);
            return t;
        }
        case AstKind::StrLit: {
            // v0.2: u8* to immutable NUL-terminated static bytes
            // (recorded typing decision; §14.1 representation is OPEN).
            internString(*static_cast<const StrLit*>(node));
            return result_->nodeTypes[node];
        }
        case AstKind::CharLit: {
            // v0.2: u8 byte value (recorded typing decision).
            setNode(node, types_.prim(ir::PrimKind::U8), ValueCategory::Value);
            return types_.prim(ir::PrimKind::U8);
        }
        case AstKind::Member:
            return analyzeMember(*static_cast<const Member*>(node));
        case AstKind::Ident:
            return analyzeIdent(*static_cast<const Ident*>(node), suppressUninitRead);
        case AstKind::Paren: {
            const auto* p = static_cast<const Paren*>(node);
            const ir::TypeId t = analyzeExpr(p->inner.get(), suppressUninitRead);
            setNode(node, t, ValueCategory::Value);
            if (p->inner != nullptr) {
                // Parentheses are transparent for place/value categories.
                const auto catIt = result_->nodeCategories.find(p->inner.get());
                if (catIt != result_->nodeCategories.end()) {
                    result_->nodeCategories[node] = catIt->second;
                }
            }
            return t;
        }
        case AstKind::Unary:
            return analyzeUnary(*static_cast<const Unary*>(node));
        case AstKind::Binary:
            return analyzeBinary(*static_cast<const Binary*>(node));
        case AstKind::Assign:
            return analyzeAssign(*static_cast<const Assign*>(node));
        case AstKind::CompoundAssign:
            return analyzeCompoundAssign(*static_cast<const CompoundAssign*>(node));
        case AstKind::Call:
            return analyzeCall(*static_cast<const Call*>(node));
        case AstKind::Index:
            return analyzeIndex(*static_cast<const Index*>(node));
        case AstKind::CastAs:
            return analyzeCast(*static_cast<const CastAs*>(node));
        default:
            setNode(node, ir::TypeId::Invalid, ValueCategory::Value);
            return ir::TypeId::Invalid;
    }
}

// ---- driver ----------------------------------------------------------------

std::unique_ptr<AnalysisResult> Analyzer::run() {
    registerBuiltins();
    scopes_.emplace_back();  // global scope

    // Pass A (v0.2 order): composite names first (mutual pointer references
    // resolve), then composite definitions (by-value completeness enforced
    // in declaration order), then enum constants, then extern signatures,
    // then function signatures and global symbols — so that every name is
    // visible throughout the translation unit (recorded in the report;
    // global initializers still follow declaration order). v0.3: aliases and
    // distinct types register right after the composite tags — their targets
    // may reference any tag, and composite definitions do not depend on them.
    registerCompositeNames();
    registerTypeNames();  // v0.3 `type`/`distinct type` (§16.8)
    defineComposites();
    registerEnums();
    registerExterns();
    for (const auto& decl : unit_.decls) {
        if (decl == nullptr) {
            continue;
        }
        if (decl->kind == AstKind::FunctionDecl) {
            registerFunction(*static_cast<const FunctionDecl*>(decl.get()));
        } else if (decl->kind == AstKind::GlobalVarDecl) {
            registerGlobal(*static_cast<const GlobalVarDecl*>(decl.get()));
        }
    }
    // Pass B: global initializers, in declaration order.
    for (const auto& decl : unit_.decls) {
        if (engine_.budgetExhausted()) {
            break;
        }
        if (decl != nullptr && decl->kind == AstKind::GlobalVarDecl) {
            checkGlobalInit(*static_cast<const GlobalVarDecl*>(decl.get()));
        }
    }
    // Pass C: function bodies.
    for (const auto& entry : userFunctions_) {
        if (engine_.budgetExhausted()) {
            break;
        }
        analyzeBody(*entry.first);
    }
    // Entry point (docs/decisions.md: i32 main() with no parameters). v0.3:
    // `main` must resolve uniquely — a generic `main` is impossible because
    // instance names carry '<' and never equal "main", and overloads of
    // `main` make the entry point ambiguous.
    const auto mainIt = functionNames_.find("main");
    const auto mainSet = overloadSets_.find("main");
    if (mainIt == functionNames_.end() || mainSet == overloadSets_.end()) {
        errorAt(diag::DiagCode::SemanticMissingMain, unit_.span,
                "no 'main' function");
    } else if (mainSet->second.size() > 1) {
        std::vector<diag::DiagnosticNote> notes;
        for (const ir::FunctionId cand : mainSet->second) {
            notes.push_back({functionById(cand).span, "candidate declared here"});
        }
        errorAt(diag::DiagCode::SemanticAmbiguousOverload,
                functionById(mainSet->second.front()).span,
                "'main' is overloaded; the entry point must resolve uniquely",
                std::move(notes));
    } else {
        const FuncInfo& m = functionById(mainIt->second);
        result_->mainId = m.id;
        if (m.returnType != types_.prim(ir::PrimKind::I32) || !m.paramTypes.empty()) {
            errorAt(diag::DiagCode::SemanticReturnType, m.span,
                    "entry point 'main' must be declared 'i32 main()' without "
                    "parameters");
        }
    }
    if (engine_.hasErrors()) {
        // The program is not usable for lowering; diagnostics remain in the
        // engine for the driver to report.
        return nullptr;
    }
    return std::move(result_);
}

}  // namespace

// ---- AnalysisResult lookups ---------------------------------------------------

const FuncInfo* AnalysisResult::findFunction(ir::FunctionId id) const {
    if (!ir::valid(id)) {
        return nullptr;
    }
    for (const FuncInfo& f : functions) {
        if (f.id == id) {
            return &f;
        }
    }
    return nullptr;
}

const FuncInfo* AnalysisResult::findBuiltin(const std::string& name) const {
    for (const FuncInfo& f : functions) {
        if (f.isBuiltin && f.name == name) {
            return &f;
        }
    }
    return nullptr;
}

std::unique_ptr<AnalysisResult> analyze(const frontend::TranslationUnit& unit,
                                        ir::TypeTable& types,
                                        const source::SourceManager& sources,
                                        diag::DiagnosticEngine& engine) {
    Analyzer analyzer(unit, types, sources, engine);
    return analyzer.run();
}

}  // namespace infinity::semantic
