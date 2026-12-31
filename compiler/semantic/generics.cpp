// v0.3 generic expansion: AST-level monomorphization.
// Contract basis: INFINITY Design Document v0.4 §16.9 (generics and
// constraints, PROPOSED; monomorphization is the documented recommended
// default for statically known generic arguments), §27.4 (front end ->
// LogicalIR must resolve names, types, overloads, and conversions), §14.2
// (generic specialization rules are a recorded OPEN decision; every choice
// here is recorded in docs/decisions.md "v0.3 decision ledger").
// Implemented scope (all recorded): generic functions `R Name<T>(...)`,
// generic structs `struct Box<T> {...}`, instantiation from EXPLICIT type
// arguments at call sites (`Name<i32>(args)`) and type references
// (`Box<i32>`). Deferred with recorded reasons: deduction from argument
// expression types (requires resolved types before expansion), `where`
// constraint clauses, value parameters, variadic type parameters, partial
// specialization, associated types, runtime dictionaries.
#include "compiler/semantic/generics.hpp"

#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace infinity::semantic {

namespace {

// Instantiation depth limit: nested instance cloning chain budget. Guards
// pathological self-expanding instantiations (e.g. a body that instantiates
// itself at a deeper pointer type). Documented §16.9 compile-time resource
// limit; recorded in docs/decisions.md.
constexpr int kMaxInstantiationDepth = 64;

// Cumulative cloned-AstNode budget for one expansion run: bounds the TOTAL
// work, not just the round count. A self-nesting generic whose instances
// (and names) double every round grows exponentially and would exhaust
// memory long before round 64 of the depth budget; exceeding this budget
// stops the fixpoint and reports the §16.9 compile-time resource limit
// (the E3013 non-convergence path in Expander::run).
constexpr std::size_t kMaxClonedNodes = 1000000;

// Primitive spelling table for the purely syntactic instance-name renderer.
// Must stay consistent with TypeTable::toString's primitive rendering.
[[nodiscard]] std::string_view primName(ir::PrimKind kind) {
    switch (kind) {
    case ir::PrimKind::Void: return "void";
    case ir::PrimKind::Bool: return "bool";
    case ir::PrimKind::I8: return "i8";
    case ir::PrimKind::I16: return "i16";
    case ir::PrimKind::I32: return "i32";
    case ir::PrimKind::I64: return "i64";
    case ir::PrimKind::U8: return "u8";
    case ir::PrimKind::U16: return "u16";
    case ir::PrimKind::U32: return "u32";
    case ir::PrimKind::U64: return "u64";
    case ir::PrimKind::F32: return "f32";
    case ir::PrimKind::F64: return "f64";
    case ir::PrimKind::Size: return "size";
    case ir::PrimKind::Uintptr: return "uintptr";
    }
    return "?";
}

// Renders one spelled type reference for an instance name. Deterministic and
// purely syntactic: no type table, no semantic resolution. The rendered form
// is the instance's identity (dedup key) across the whole unit.
[[nodiscard]] std::string renderTypeRef(const frontend::AstTypeRef& ref) {
    std::string out;
    // Base part: primitive, elaborated composite, or named reference
    // (with nested type arguments for generic instances).
    if (ref.isNamed) {
        out = ref.namedName;
        if (!ref.typeArgs.empty()) {
            out += '<';
            for (std::size_t i = 0; i < ref.typeArgs.size(); ++i) {
                if (i != 0) out += ',';
                out += renderTypeRef(ref.typeArgs[i]);
            }
            out += '>';
        }
    } else if (ref.isCompositeRef) {
        switch (ref.compositeKind) {
        case frontend::CompositeRef::Struct: out = "struct "; break;
        case frontend::CompositeRef::Union: out = "union "; break;
        case frontend::CompositeRef::Enum: out = "enum "; break;
        }
        out += ref.compositeName;
    } else {
        out = std::string(primName(ref.prim));
    }
    // Const qualifiers participate in the instance identity, rendered
    // exactly as TypeTable::toString renders them (Design §3.2 spellings):
    // a const pointee leads ("const u8*", toString's `const` + pointee +
    // `*` form) and a const binding leads on pointer-free bases
    // ("const i32") while trailing the stars otherwise ("u8* const").
    // Without this, `Box<const i32*>` and `Box<i32*>` would render the
    // same instance name and dedup to one instance. Const never decorates
    // a fn-ptr form (the parser rejects it; recorded), so the decorations
    // apply only to the plain pointer forms.
    if (ref.isConstPointer && !ref.isFnPtr) {
        out = "const " + out;
    }
    for (std::uint8_t d = 0; d < ref.pointerDepth; ++d) out += '*';
    if (ref.isFnPtr) {
        // Function-pointer form: the base+stars above are the return type.
        out += "(*)(";
        for (std::size_t i = 0; i < ref.fnParamTypes.size(); ++i) {
            if (i != 0) out += ',';
            out += renderTypeRef(ref.fnParamTypes[i]);
        }
        out += ')';
        return out;  // const never applies to fn-ptr forms (rejected)
    }
    if (ref.isConst && ref.pointerDepth > 0) {
        out += " const";  // trailing binding const: "u8* const"
    } else if (ref.isConst) {
        out = "const " + out;  // scalar binding const: "const i32"
    }
    return out;
}

// Parameter-name -> argument type-reference substitution. Arguments point
// into the source AST and are never substituted themselves (they are
// concrete at instantiation sites by construction).
using Substitution =
    std::unordered_map<std::string, const frontend::AstTypeRef*>;

// Clone-time context threaded through the deep cloner: the diagnostics
// sink for malformed substitution results (pointer-depth overflow) and
// the count of AstNodes cloned under the current instantiation. The
// Expander accumulates the counts into the expansion's cumulative
// resource budget (kMaxClonedNodes).
struct CloneContext {
    diag::DiagnosticEngine& diags;
    std::size_t nodes = 0;
};

// Clones one type reference, substituting bare parameter references.
// `T`, `T*`, `T**`... become the argument (plus the spelled depth);
// substitution also descends into type arguments and fn-ptr parameter
// lists so `Other<T>` inside a generic body becomes `Other<i32>` for the
// next expansion round to instantiate. Spans are preserved from the
// ORIGINAL reference (provenance: the declaration the user wrote).
[[nodiscard]] frontend::AstTypeRef cloneTypeRef(const frontend::AstTypeRef& ref,
                                                const Substitution& subst,
                                                CloneContext& ctx) {
    frontend::AstTypeRef out = ref;
    if (ref.isNamed && ref.typeArgs.empty()) {
        if (auto it = subst.find(ref.namedName); it != subst.end()) {
            out = *it->second;  // concrete argument, copied verbatim
            const int depthSum = static_cast<int>(ref.pointerDepth) +
                                 static_cast<int>(it->second->pointerDepth);
            const int maxDepth =
                static_cast<int>(std::numeric_limits<std::uint8_t>::max());
            if (depthSum > maxDepth) {
                // The summed depth no longer fits the pointerDepth field:
                // diagnose the overflow at the substitution site (the
                // module's type-reference error path) and clamp, so the
                // clone stays a valid AST while the error fails the run.
                ctx.diags.report(diag::Severity::Error,
                                 diag::DiagCode::SemanticTypeMismatch, ref.span,
                                 "substituted pointer depth " +
                                     std::to_string(depthSum) +
                                     " exceeds the representable maximum of 255");
                out.pointerDepth = static_cast<std::uint8_t>(maxDepth);
            } else {
                out.pointerDepth = static_cast<std::uint8_t>(depthSum);
            }
            // A substituted site that is the RETURN CARRIER of an fn-ptr
            // type (`T(*)(u32)` as a Wrapper<T> field) keeps its shape:
            // the argument replaces only the return part; the fn-ptr flag
            // is re-attached and the parameter refs are substituted
            // through the same map (a verbatim argument copy drops both).
            if (ref.isFnPtr) {
                out.isFnPtr = true;
                out.fnParamTypes.clear();
                for (const frontend::AstTypeRef& param : ref.fnParamTypes) {
                    out.fnParamTypes.push_back(
                        cloneTypeRef(param, subst, ctx));
                }
            }
            out.span = ref.span;  // substitution-site provenance
            return out;
        }
        return out;  // an alias or distinct name: left for semantic analysis
    }
    for (frontend::AstTypeRef& arg : out.typeArgs) {
        arg = cloneTypeRef(arg, subst, ctx);
    }
    for (frontend::AstTypeRef& param : out.fnParamTypes) {
        param = cloneTypeRef(param, subst, ctx);
    }
    return out;
}

// Deep AST cloner. Exhaustive over every AstKind: a missing case would
// break instantiation at runtime, so new node kinds must extend both this
// cloner and the walker below in the same change (recorded invariant).
[[nodiscard]] std::unique_ptr<frontend::AstNode> cloneNode(const frontend::AstNode& node,
                                                           const Substitution& subst,
                                                           CloneContext& ctx) {
    namespace fe = infinity::frontend;
    using namespace infinity::frontend;
    std::unique_ptr<frontend::AstNode> out;
    ++ctx.nodes;  // counts toward the expansion resource budget
    switch (node.kind) {
    case AstKind::TranslationUnit: {
        auto n = std::make_unique<TranslationUnit>();
        for (const auto& decl : static_cast<const TranslationUnit&>(node).decls) {
            n->decls.push_back(cloneNode(*decl, subst, ctx));
        }
        out = std::move(n);
        break;
    }
    case AstKind::FunctionDecl: {
        const auto& src = static_cast<const FunctionDecl&>(node);
        auto n = std::make_unique<FunctionDecl>();
        n->returnType = cloneTypeRef(src.returnType, subst, ctx);
        n->name = src.name;
        n->nameSpan = src.nameSpan;
        for (const ParamDecl& p : src.params) {
            ParamDecl cp;
            cp.kind = p.kind; cp.span = p.span;
            cp.type = cloneTypeRef(p.type, subst, ctx);
            cp.name = p.name; cp.nameSpan = p.nameSpan;
            cp.arrayDims = p.arrayDims;
            n->params.push_back(std::move(cp));
        }
        n->body = src.body ? cloneNode(*src.body, subst, ctx) : nullptr;
        n->genericParams = src.genericParams;
        out = std::move(n);
        break;
    }
    case AstKind::GlobalVarDecl: {
        const auto& src = static_cast<const GlobalVarDecl&>(node);
        auto n = std::make_unique<GlobalVarDecl>();
        n->type = cloneTypeRef(src.type, subst, ctx);
        n->name = src.name; n->nameSpan = src.nameSpan;
        n->arrayDims = src.arrayDims;
        n->init = src.init ? cloneNode(*src.init, subst, ctx) : nullptr;
        out = std::move(n);
        break;
    }
    case AstKind::ParamDecl: {
        // Standalone ParamDecl nodes are not produced by the parser (params
        // live by value inside FunctionDecl/ExternFnDecl, handled inline
        // above); the full clone exists for cloner completeness.
        const auto& src = static_cast<const ParamDecl&>(node);
        auto n = std::make_unique<ParamDecl>();
        n->type = cloneTypeRef(src.type, subst, ctx);
        n->name = src.name; n->nameSpan = src.nameSpan;
        n->arrayDims = src.arrayDims;
        out = std::move(n);
        break;
    }
    case AstKind::Block: {
        auto n = std::make_unique<Block>();
        for (const auto& stmt : static_cast<const Block&>(node).statements) {
            n->statements.push_back(cloneNode(*stmt, subst, ctx));
        }
        out = std::move(n);
        break;
    }
    case AstKind::VarDecl: {
        const auto& src = static_cast<const VarDecl&>(node);
        auto n = std::make_unique<VarDecl>();
        n->type = cloneTypeRef(src.type, subst, ctx);
        n->name = src.name; n->nameSpan = src.nameSpan;
        n->arrayDims = src.arrayDims;
        n->init = src.init ? cloneNode(*src.init, subst, ctx) : nullptr;
        out = std::move(n);
        break;
    }
    case AstKind::If: {
        const auto& src = static_cast<const If&>(node);
        auto n = std::make_unique<If>();
        n->condition = cloneNode(*src.condition, subst, ctx);
        n->thenBranch = cloneNode(*src.thenBranch, subst, ctx);
        n->elseBranch = src.elseBranch ? cloneNode(*src.elseBranch, subst, ctx) : nullptr;
        out = std::move(n);
        break;
    }
    case AstKind::While: {
        const auto& src = static_cast<const While&>(node);
        auto n = std::make_unique<While>();
        n->condition = cloneNode(*src.condition, subst, ctx);
        n->body = cloneNode(*src.body, subst, ctx);
        out = std::move(n);
        break;
    }
    case AstKind::For: {
        const auto& src = static_cast<const For&>(node);
        auto n = std::make_unique<For>();
        n->init = src.init ? cloneNode(*src.init, subst, ctx) : nullptr;
        n->condition = src.condition ? cloneNode(*src.condition, subst, ctx) : nullptr;
        n->step = src.step ? cloneNode(*src.step, subst, ctx) : nullptr;
        n->body = cloneNode(*src.body, subst, ctx);
        out = std::move(n);
        break;
    }
    case AstKind::Return: {
        const auto& src = static_cast<const Return&>(node);
        auto n = std::make_unique<Return>();
        n->value = src.value ? cloneNode(*src.value, subst, ctx) : nullptr;
        out = std::move(n);
        break;
    }
    case AstKind::Break: out = std::make_unique<Break>(); break;
    case AstKind::Continue: out = std::make_unique<Continue>(); break;
    case AstKind::ExprStmt: {
        const auto& src = static_cast<const ExprStmt&>(node);
        auto n = std::make_unique<ExprStmt>();
        n->expr = cloneNode(*src.expr, subst, ctx);
        out = std::move(n);
        break;
    }
    case AstKind::IntLit: {
        const auto& src = static_cast<const IntLit&>(node);
        auto n = std::make_unique<IntLit>();
        n->value = src.value; n->radix = src.radix;
        out = std::move(n);
        break;
    }
    case AstKind::FloatLit: {
        const auto& src = static_cast<const FloatLit&>(node);
        auto n = std::make_unique<FloatLit>();
        n->value = src.value;
        out = std::move(n);
        break;
    }
    case AstKind::BoolLit: {
        auto n = std::make_unique<BoolLit>();
        n->value = static_cast<const BoolLit&>(node).value;
        out = std::move(n);
        break;
    }
    case AstKind::NullLit: out = std::make_unique<NullLit>(); break;
    case AstKind::Ident: {
        const auto& src = static_cast<const Ident&>(node);
        auto n = std::make_unique<Ident>();
        n->name = src.name;
        out = std::move(n);
        break;
    }
    case AstKind::Unary: {
        const auto& src = static_cast<const Unary&>(node);
        auto n = std::make_unique<Unary>();
        n->op = src.op;
        n->operand = cloneNode(*src.operand, subst, ctx);
        out = std::move(n);
        break;
    }
    case AstKind::Binary: {
        const auto& src = static_cast<const Binary&>(node);
        auto n = std::make_unique<Binary>();
        n->op = src.op;
        n->lhs = cloneNode(*src.lhs, subst, ctx);
        n->rhs = cloneNode(*src.rhs, subst, ctx);
        out = std::move(n);
        break;
    }
    case AstKind::Assign: {
        const auto& src = static_cast<const Assign&>(node);
        auto n = std::make_unique<Assign>();
        n->target = cloneNode(*src.target, subst, ctx);
        n->value = cloneNode(*src.value, subst, ctx);
        out = std::move(n);
        break;
    }
    case AstKind::CompoundAssign: {
        const auto& src = static_cast<const CompoundAssign&>(node);
        auto n = std::make_unique<CompoundAssign>();
        n->op = src.op;
        n->target = cloneNode(*src.target, subst, ctx);
        n->value = cloneNode(*src.value, subst, ctx);
        out = std::move(n);
        break;
    }
    case AstKind::Call: {
        const auto& src = static_cast<const Call&>(node);
        auto n = std::make_unique<Call>();
        n->callee = cloneNode(*src.callee, subst, ctx);
        for (const auto& arg : src.args) {
            n->args.push_back(cloneNode(*arg, subst, ctx));
        }
        for (const auto& ta : src.explicitTypeArgs) {
            n->explicitTypeArgs.push_back(cloneTypeRef(ta, subst, ctx));
        }
        out = std::move(n);
        break;
    }
    case AstKind::Index: {
        const auto& src = static_cast<const Index&>(node);
        auto n = std::make_unique<Index>();
        n->base = cloneNode(*src.base, subst, ctx);
        n->index = cloneNode(*src.index, subst, ctx);
        out = std::move(n);
        break;
    }
    case AstKind::CastAs: {
        const auto& src = static_cast<const CastAs&>(node);
        auto n = std::make_unique<CastAs>();
        n->operand = cloneNode(*src.operand, subst, ctx);
        n->targetType = cloneTypeRef(src.targetType, subst, ctx);
        out = std::move(n);
        break;
    }
    case AstKind::Paren: {
        const auto& src = static_cast<const Paren&>(node);
        auto n = std::make_unique<Paren>();
        n->inner = cloneNode(*src.inner, subst, ctx);
        out = std::move(n);
        break;
    }
    case AstKind::StructDecl: {
        const auto& src = static_cast<const StructDecl&>(node);
        auto n = std::make_unique<StructDecl>();
        n->name = src.name; n->nameSpan = src.nameSpan;
        for (const frontend::FieldDecl& f : src.fields) {
            frontend::FieldDecl cf;
            cf.type = cloneTypeRef(f.type, subst, ctx);
            cf.name = f.name; cf.nameSpan = f.nameSpan;
            cf.arrayDims = f.arrayDims; cf.span = f.span;
            n->fields.push_back(std::move(cf));
        }
        n->genericParams = src.genericParams;
        out = std::move(n);
        break;
    }
    case AstKind::UnionDecl: {
        const auto& src = static_cast<const UnionDecl&>(node);
        auto n = std::make_unique<UnionDecl>();
        n->name = src.name; n->nameSpan = src.nameSpan;
        for (const frontend::FieldDecl& f : src.fields) {
            frontend::FieldDecl cf;
            cf.type = cloneTypeRef(f.type, subst, ctx);
            cf.name = f.name; cf.nameSpan = f.nameSpan;
            cf.arrayDims = f.arrayDims; cf.span = f.span;
            n->fields.push_back(std::move(cf));
        }
        out = std::move(n);
        break;
    }
    case AstKind::EnumDecl: {
        const auto& src = static_cast<const EnumDecl&>(node);
        auto n = std::make_unique<EnumDecl>();
        n->name = src.name; n->nameSpan = src.nameSpan;
        n->enumerators = src.enumerators;
        out = std::move(n);
        break;
    }
    case AstKind::ExternFnDecl: {
        const auto& src = static_cast<const ExternFnDecl&>(node);
        auto n = std::make_unique<ExternFnDecl>();
        n->convention = src.convention;
        n->returnType = cloneTypeRef(src.returnType, subst, ctx);
        n->name = src.name; n->nameSpan = src.nameSpan;
        for (const ParamDecl& p : src.params) {
            ParamDecl cp;
            cp.kind = p.kind; cp.span = p.span;
            cp.type = cloneTypeRef(p.type, subst, ctx);
            cp.name = p.name; cp.nameSpan = p.nameSpan;
            cp.arrayDims = p.arrayDims;
            n->params.push_back(std::move(cp));
        }
        out = std::move(n);
        break;
    }
    case AstKind::Member: {
        const auto& src = static_cast<const Member&>(node);
        auto n = std::make_unique<Member>();
        n->base = cloneNode(*src.base, subst, ctx);
        n->member = src.member; n->memberSpan = src.memberSpan;
        out = std::move(n);
        break;
    }
    case AstKind::StrLit: {
        const auto& src = static_cast<const StrLit&>(node);
        auto n = std::make_unique<StrLit>();
        n->value = src.value;
        out = std::move(n);
        break;
    }
    case AstKind::CharLit: {
        const auto& src = static_cast<const CharLit&>(node);
        auto n = std::make_unique<CharLit>();
        n->value = src.value;
        out = std::move(n);
        break;
    }
    case AstKind::TypeAliasDecl: {
        const auto& src = static_cast<const TypeAliasDecl&>(node);
        auto n = std::make_unique<TypeAliasDecl>();
        n->name = src.name; n->nameSpan = src.nameSpan;
        n->target = cloneTypeRef(src.target, subst, ctx);
        out = std::move(n);
        break;
    }
    case AstKind::DistinctTypeDecl: {
        const auto& src = static_cast<const DistinctTypeDecl&>(node);
        auto n = std::make_unique<DistinctTypeDecl>();
        n->name = src.name; n->nameSpan = src.nameSpan;
        n->target = cloneTypeRef(src.target, subst, ctx);
        out = std::move(n);
        break;
    }
    }
    out->kind = node.kind;
    out->span = node.span;
    return out;
}

// One expansion run. Holds the dedup tables across fixpoint iterations so
// every distinct instantiation is created exactly once, and the pending
// declaration list spliced into the unit between rounds.
class Expander {
public:
    explicit Expander(diag::DiagnosticEngine& diags) : diags_(diags) {}

    bool run(frontend::TranslationUnit& unit);

private:
    // Instantiated declaration storage. Instances live as plain clones
    // until spliced into the unit as owned nodes at round end.
    struct Instances {
        std::unordered_map<std::string, frontend::FunctionDecl*> functions;
        std::unordered_map<std::string, frontend::StructDecl*> structs;
        std::vector<std::unique_ptr<frontend::AstNode>> storage;
    };

    [[nodiscard]] frontend::FunctionDecl* instantiateFunction(
        const frontend::FunctionDecl& generic,
        const std::vector<frontend::AstTypeRef>& args,
        source::SourceSpan requestSpan);
    [[nodiscard]] frontend::StructDecl* instantiateStruct(
        const frontend::StructDecl& generic,
        const std::vector<frontend::AstTypeRef>& args,
        source::SourceSpan requestSpan);

    void walkDecl(frontend::AstNode* decl);
    void walkStmt(frontend::AstNode* stmt);
    void walkExpr(frontend::AstNode* expr);
    void walkTypeRef(frontend::AstTypeRef* ref);

    void errorAt(source::SourceSpan span, diag::DiagCode code,
                 const std::string& message) {
        diags_.report(diag::Severity::Error, code, span, message);
    }

    diag::DiagnosticEngine& diags_;
    std::unordered_map<std::string, frontend::FunctionDecl*> generics_;
    std::unordered_map<std::string, frontend::StructDecl*> genericStructs_;
    std::unordered_map<std::string, bool> instantiatedAny_;  // usage tracking
    Instances instances_;
    // Newest-created instantiation: the reference that requested it and the
    // generic that produced it. Read only when the round or resource budget
    // is exhausted without reaching the fixpoint, which implies a creation
    // happened in the final round (otherwise the loop breaks earlier with
    // the flag set).
    source::SourceSpan growthSpan_{};
    std::string growthName_;
    // Cumulative count of cloned AstNodes across the whole fixpoint: the
    // expansion resource budget's counter (kMaxClonedNodes). The depth
    // budget bounds rounds; this bounds total work.
    std::size_t clonedNodes_{0};
};

frontend::FunctionDecl* Expander::instantiateFunction(
        const frontend::FunctionDecl& generic,
        const std::vector<frontend::AstTypeRef>& args,
        source::SourceSpan requestSpan) {
    if (args.size() != generic.genericParams.size()) {
        // Internal arity guard: the walker validates arity at every use
        // site before calling; reaching this point means a caller bypassed
        // that check, and the substitution loop below would index args[i]
        // out of bounds. Reported the way the module reports internal
        // problems (E3006 class) at the requesting reference.
        errorAt(requestSpan, diag::DiagCode::SemanticArgCount,
                "internal: generic '" + generic.name + "' expects " +
                    std::to_string(generic.genericParams.size()) +
                    " type argument(s), got " + std::to_string(args.size()));
        return nullptr;
    }
    std::string rendered = generic.name + '<';
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i != 0) rendered += ',';
        rendered += renderTypeRef(args[i]);
    }
    rendered += '>';
    if (auto it = instances_.functions.find(rendered);
        it != instances_.functions.end()) {
        return it->second;  // dedup by rendered instance name
    }
    Substitution subst;
    for (std::size_t i = 0; i < generic.genericParams.size(); ++i) {
        subst[generic.genericParams[i]] = &args[i];
    }
    CloneContext ctx{diags_};
    auto clone = cloneNode(generic, subst, ctx);
    clonedNodes_ += ctx.nodes;  // cumulative expansion resource budget
    auto* fn = static_cast<frontend::FunctionDecl*>(clone.get());
    fn->name = rendered;
    fn->genericParams.clear();
    growthSpan_ = requestSpan;
    growthName_ = generic.name;
    instances_.functions.emplace(rendered, fn);
    instances_.storage.push_back(std::move(clone));
    return fn;
}

frontend::StructDecl* Expander::instantiateStruct(
        const frontend::StructDecl& generic,
        const std::vector<frontend::AstTypeRef>& args,
        source::SourceSpan requestSpan) {
    if (args.size() != generic.genericParams.size()) {
        // Internal arity guard: same contract as instantiateFunction's —
        // the substitution loop below indexes args[i] against the
        // parameters, so a mismatched call must never reach it.
        errorAt(requestSpan, diag::DiagCode::SemanticArgCount,
                "internal: generic '" + generic.name + "' expects " +
                    std::to_string(generic.genericParams.size()) +
                    " type argument(s), got " + std::to_string(args.size()));
        return nullptr;
    }
    std::string rendered = generic.name + '<';
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (i != 0) rendered += ',';
        rendered += renderTypeRef(args[i]);
    }
    rendered += '>';
    if (auto it = instances_.structs.find(rendered);
        it != instances_.structs.end()) {
        return it->second;
    }
    Substitution subst;
    for (std::size_t i = 0; i < generic.genericParams.size(); ++i) {
        subst[generic.genericParams[i]] = &args[i];
    }
    CloneContext ctx{diags_};
    auto clone = cloneNode(generic, subst, ctx);
    clonedNodes_ += ctx.nodes;  // cumulative expansion resource budget
    auto* st = static_cast<frontend::StructDecl*>(clone.get());
    st->name = rendered;
    st->genericParams.clear();
    growthSpan_ = requestSpan;
    growthName_ = generic.name;
    instances_.structs.emplace(rendered, st);
    instances_.storage.push_back(std::move(clone));
    return st;
}

// Rewrites one spelled type reference in place: instantiates generic-struct
// references (with type arguments) and reports malformed generic uses.
// Parameter names inside generic bodies never reach this walker in
// substituted form; bare aliases and distinct names are left to semantic
// analysis (transparent resolution).
void Expander::walkTypeRef(frontend::AstTypeRef* ref) {
    if (ref->isNamed && !ref->typeArgs.empty()) {
        if (auto g = genericStructs_.find(ref->namedName);
            g != genericStructs_.end()) {
            if (ref->typeArgs.size() != g->second->genericParams.size()) {
                errorAt(ref->span, diag::DiagCode::SemanticArgCount,
                        "generic struct '" + ref->namedName +
                        "' expects " +
                        std::to_string(g->second->genericParams.size()) +
                        " type argument(s), got " +
                        std::to_string(ref->typeArgs.size()));
                return;
            }
            // Instantiate the arguments' own nested generics first so the
            // rendered outer name references existing instance names. The
            // parameter list of an fn-ptr whose return carrier is this
            // generic instance (`Box<i32>(*)(u32) fn;`) is walked too, so
            // nested generic uses inside it instantiate as well.
            for (auto& arg : ref->typeArgs) walkTypeRef(&arg);
            for (auto& param : ref->fnParamTypes) walkTypeRef(&param);
            frontend::StructDecl* inst =
                instantiateStruct(*g->second, ref->typeArgs, ref->span);
            if (inst == nullptr) return;  // arity guard already reported
            instantiatedAny_[g->second->name] = true;
            // Rewrite into an elaborated composite reference of the rendered
            // instance name: semantic analysis sees an ordinary struct. The
            // reference may itself be the RETURN CARRIER of an fn-ptr type:
            // its fn-ptr flag and (walked) parameter list are preserved,
            // because resetting the whole ref would flatten the fn-ptr
            // shape into a plain struct reference.
            const std::string rendered = inst->name;
            const std::uint8_t depth = ref->pointerDepth;
            const bool isConst = ref->isConst;
            const bool isConstPointer = ref->isConstPointer;
            const bool isFnPtr = ref->isFnPtr;
            std::vector<frontend::AstTypeRef> fnParamTypes;
            if (isFnPtr) {
                fnParamTypes = std::move(ref->fnParamTypes);
            }
            const source::SourceSpan span = ref->span;
            *ref = frontend::AstTypeRef{};
            ref->span = span;
            ref->isCompositeRef = true;
            ref->compositeKind = frontend::CompositeRef::Struct;
            ref->compositeName = rendered;
            ref->pointerDepth = depth;
            ref->isConst = isConst;
            ref->isConstPointer = isConstPointer;
            ref->isFnPtr = isFnPtr;
            ref->fnParamTypes = std::move(fnParamTypes);
            return;
        }
        errorAt(ref->span, diag::DiagCode::SemanticUnknownName,
                "'" + ref->namedName + "' is not a generic type");
        return;
    }
    if (ref->isNamed && ref->typeArgs.empty() &&
        genericStructs_.count(ref->namedName) != 0) {
        errorAt(ref->span, diag::DiagCode::SemanticUnknownName,
                "generic struct '" + ref->namedName +
                "' requires explicit type arguments");
        return;
    }
    for (auto& arg : ref->typeArgs) walkTypeRef(&arg);
    for (auto& param : ref->fnParamTypes) walkTypeRef(&param);
}

void Expander::walkExpr(frontend::AstNode* expr) {
    if (expr == nullptr) return;
    switch (expr->kind) {
    case frontend::AstKind::Call: {
        auto* call = static_cast<frontend::Call*>(expr);
        if (auto* ident =
                dynamic_cast<frontend::Ident*>(call->callee.get())) {
            if (auto g = generics_.find(ident->name); g != generics_.end()) {
                if (call->explicitTypeArgs.empty()) {
                    errorAt(ident->span,
                            diag::DiagCode::SemanticUnknownName,
                            "generic function '" + ident->name +
                            "' requires explicit type arguments");
                    return;
                }
                if (call->explicitTypeArgs.size() !=
                    g->second->genericParams.size()) {
                    errorAt(ident->span,
                            diag::DiagCode::SemanticArgCount,
                            "generic function '" + ident->name +
                            "' expects " +
                            std::to_string(g->second->genericParams.size()) +
                            " type argument(s), got " +
                            std::to_string(call->explicitTypeArgs.size()));
                    return;
                }
                for (auto& ta : call->explicitTypeArgs) {
                    walkTypeRef(&ta);
                }
                frontend::FunctionDecl* inst = instantiateFunction(
                    *g->second, call->explicitTypeArgs, ident->span);
                if (inst == nullptr) return;  // arity guard already reported
                instantiatedAny_[g->second->name] = true;
                ident->name = inst->name;  // ordinary call from here on
                call->explicitTypeArgs.clear();
            }
        }
        walkExpr(call->callee.get());
        for (auto& arg : call->args) walkExpr(arg.get());
        return;
    }
    case frontend::AstKind::Unary: walkExpr(static_cast<frontend::Unary*>(expr)->operand.get()); return;
    case frontend::AstKind::Binary: {
        auto* b = static_cast<frontend::Binary*>(expr);
        walkExpr(b->lhs.get()); walkExpr(b->rhs.get()); return;
    }
    case frontend::AstKind::Assign: {
        auto* a = static_cast<frontend::Assign*>(expr);
        walkExpr(a->target.get()); walkExpr(a->value.get()); return;
    }
    case frontend::AstKind::CompoundAssign: {
        auto* a = static_cast<frontend::CompoundAssign*>(expr);
        walkExpr(a->target.get()); walkExpr(a->value.get()); return;
    }
    case frontend::AstKind::Index: {
        auto* ix = static_cast<frontend::Index*>(expr);
        walkExpr(ix->base.get()); walkExpr(ix->index.get()); return;
    }
    case frontend::AstKind::CastAs: {
        auto* c = static_cast<frontend::CastAs*>(expr);
        walkExpr(c->operand.get());
        walkTypeRef(&c->targetType);
        return;
    }
    case frontend::AstKind::Paren:
        walkExpr(static_cast<frontend::Paren*>(expr)->inner.get());
        return;
    case frontend::AstKind::Member:
        walkExpr(static_cast<frontend::Member*>(expr)->base.get());
        return;
    default: return;  // literals and identifiers carry no generic uses
    }
}

void Expander::walkStmt(frontend::AstNode* stmt) {
    if (stmt == nullptr) return;
    switch (stmt->kind) {
    case frontend::AstKind::Block:
        for (auto& s : static_cast<frontend::Block*>(stmt)->statements) {
            walkStmt(s.get());
        }
        return;
    case frontend::AstKind::VarDecl: {
        auto* v = static_cast<frontend::VarDecl*>(stmt);
        walkTypeRef(&v->type);
        walkExpr(v->init.get());
        return;
    }
    case frontend::AstKind::If: {
        auto* n = static_cast<frontend::If*>(stmt);
        walkExpr(n->condition.get());
        walkStmt(n->thenBranch.get());
        walkStmt(n->elseBranch.get());
        return;
    }
    case frontend::AstKind::While: {
        auto* n = static_cast<frontend::While*>(stmt);
        walkExpr(n->condition.get()); walkStmt(n->body.get());
        return;
    }
    case frontend::AstKind::For: {
        auto* n = static_cast<frontend::For*>(stmt);
        walkStmt(n->init.get()); walkExpr(n->condition.get());
        walkExpr(n->step.get()); walkStmt(n->body.get());
        return;
    }
    case frontend::AstKind::Return:
        walkExpr(static_cast<frontend::Return*>(stmt)->value.get());
        return;
    case frontend::AstKind::ExprStmt:
        walkExpr(static_cast<frontend::ExprStmt*>(stmt)->expr.get());
        return;
    default: return;
    }
}

void Expander::walkDecl(frontend::AstNode* decl) {
    if (decl == nullptr) return;
    switch (decl->kind) {
    case frontend::AstKind::FunctionDecl: {
        auto* fn = static_cast<frontend::FunctionDecl*>(decl);
        if (fn->genericParams.empty()) {
            walkTypeRef(&fn->returnType);
            for (auto& p : fn->params) walkTypeRef(&p.type);
            if (fn->body) walkStmt(fn->body.get());
        }
        // A generic declaration's own body is never walked: concrete
        // generic uses inside it are found by walking each instantiated
        // clone (fixpoint rounds). Its parameter references stay
        // unsubstituted until clone time.
        return;
    }
    case frontend::AstKind::GlobalVarDecl: {
        auto* g = static_cast<frontend::GlobalVarDecl*>(decl);
        walkTypeRef(&g->type);
        walkExpr(g->init.get());
        return;
    }
    case frontend::AstKind::StructDecl: {
        auto* s = static_cast<frontend::StructDecl*>(decl);
        if (s->genericParams.empty()) {
            for (auto& f : s->fields) walkTypeRef(&f.type);
        }  // generic struct fields keep parameter names until instantiation
        return;
    }
    case frontend::AstKind::UnionDecl: {
        auto* u = static_cast<frontend::UnionDecl*>(decl);
        for (auto& f : u->fields) walkTypeRef(&f.type);
        return;
    }
    case frontend::AstKind::ExternFnDecl: {
        auto* e = static_cast<frontend::ExternFnDecl*>(decl);
        walkTypeRef(&e->returnType);
        for (auto& p : e->params) walkTypeRef(&p.type);
        return;
    }
    case frontend::AstKind::TypeAliasDecl: {
        auto* a = static_cast<frontend::TypeAliasDecl*>(decl);
        walkTypeRef(&a->target);
        return;
    }
    case frontend::AstKind::DistinctTypeDecl: {
        auto* d = static_cast<frontend::DistinctTypeDecl*>(decl);
        walkTypeRef(&d->target);
        return;
    }
    default: return;  // EnumDecl carries no type references
    }
}

bool Expander::run(frontend::TranslationUnit& unit) {
    // Pass 1: collect generic declarations and check duplicate parameters.
    for (const auto& decl : unit.decls) {
        if (decl->kind == frontend::AstKind::FunctionDecl) {
            auto* fn = static_cast<frontend::FunctionDecl*>(decl.get());
            if (!fn->genericParams.empty()) {
                for (std::size_t i = 0; i < fn->genericParams.size(); ++i) {
                    for (std::size_t j = i + 1;
                         j < fn->genericParams.size(); ++j) {
                        if (fn->genericParams[i] == fn->genericParams[j]) {
                            errorAt(fn->nameSpan,
                                    diag::DiagCode::SemanticDuplicateDefinition,
                                    "duplicate type parameter '" +
                                        fn->genericParams[i] + "'");
                        }
                    }
                }
                if (!generics_.emplace(fn->name, fn).second) {
                    errorAt(fn->nameSpan,
                            diag::DiagCode::SemanticDuplicateDefinition,
                            "generic function name '" + fn->name +
                                "' is declared more than once");
                }
            }
        } else if (decl->kind == frontend::AstKind::StructDecl) {
            auto* st = static_cast<frontend::StructDecl*>(decl.get());
            if (!st->genericParams.empty()) {
                for (std::size_t i = 0; i < st->genericParams.size(); ++i) {
                    for (std::size_t j = i + 1;
                         j < st->genericParams.size(); ++j) {
                        if (st->genericParams[i] == st->genericParams[j]) {
                            errorAt(st->nameSpan,
                                    diag::DiagCode::SemanticDuplicateDefinition,
                                    "duplicate type parameter '" +
                                        st->genericParams[i] + "'");
                        }
                    }
                }
                if (!genericStructs_.emplace(st->name, st).second) {
                    errorAt(st->nameSpan,
                            diag::DiagCode::SemanticDuplicateDefinition,
                            "generic struct name '" + st->name +
                                "' is declared more than once");
                }
            }
        }
    }

    // Fixpoint: instantiate until no new declarations appear, bounded by
    // the documented depth budget AND the cumulative cloned-node budget
    // (kMaxClonedNodes). Instances created during a round live in
    // instances_.storage and are spliced into the unit only after that
    // round's walk has finished, so no push_back runs under the active
    // `unit.decls` range loop (an append there could reallocate the vector
    // and invalidate the iterators). One round therefore advances the
    // instantiation nesting by one level; that nesting is what the depth
    // budget caps, while the node budget caps the total work (a
    // self-nesting generic grows exponentially per round and would
    // otherwise exhaust memory before round 64).
    bool fixpointReached = false;
    bool resourceExhausted = false;
    for (int round = 0; round < kMaxInstantiationDepth; ++round) {
        if (clonedNodes_ > kMaxClonedNodes) {
            // Cumulative resource budget exceeded between rounds: stop
            // instead of walking another round (the walk would only clone
            // more). The error below reports the non-convergence.
            resourceExhausted = true;
            break;
        }
        for (const auto& decl : unit.decls) {
            walkDecl(decl.get());
        }
        if (instances_.storage.empty()) {
            // No instantiation this round: every generic use site has been
            // rewritten, and rewrites happen only in instantiation paths, so
            // no later round can produce new work.
            fixpointReached = true;
            break;
        }
        for (auto& instance : instances_.storage) {
            unit.decls.push_back(std::move(instance));
        }
        instances_.storage.clear();
        // The dedup maps are cleared and rebuilt so their entries point at
        // declarations the unit now owns: an identical instantiation
        // requested in a later round resolves to the same declaration
        // (no duplicate clones across rounds).
        instances_.functions.clear();
        instances_.structs.clear();
        for (const auto& decl : unit.decls) {
            if (decl->kind == frontend::AstKind::FunctionDecl) {
                auto* fn = static_cast<frontend::FunctionDecl*>(decl.get());
                if (fn->name.find('<') != std::string::npos &&
                    fn->genericParams.empty()) {
                    instances_.functions.emplace(fn->name, fn);
                }
            } else if (decl->kind == frontend::AstKind::StructDecl) {
                auto* st = static_cast<frontend::StructDecl*>(decl.get());
                if (st->name.find('<') != std::string::npos &&
                    st->genericParams.empty()) {
                    instances_.structs.emplace(st->name, st);
                }
            }
        }
    }
    if (!fixpointReached) {
        // The round or resource budget ran out while instantiations were
        // still appearing: the newest instance's body was never walked and
        // the chain would keep growing (e.g. a body that instantiates
        // itself at an ever-deeper type, or a self-nesting generic whose
        // instances and names double every round). Report the §16.9
        // compile-time resource limit instead of silently handing semantic
        // analysis an unexpanded body. E3013 is the nearest existing code
        // (no dedicated resource-limit code exists): the instantiation
        // never completed. The span is the deepest requesting reference,
        // whose clone keeps the original body's provenance (§27.3.6).
        const std::string limit =
            resourceExhausted
                ? "expansion resource budget of " +
                      std::to_string(kMaxClonedNodes) + " cloned nodes"
                : "instantiation depth limit of " +
                      std::to_string(kMaxInstantiationDepth);
        errorAt(growthSpan_, diag::DiagCode::SemanticIncompleteType,
                "generic " + limit + " exceeded while expanding '" +
                    growthName_ + "'; the expansion does not converge");
    }

    // Remove the generic declarations; note the uninstantiated ones.
    std::vector<std::unique_ptr<frontend::AstNode>> kept;
    kept.reserve(unit.decls.size());
    for (auto& decl : unit.decls) {
        const frontend::AstNode* removedGeneric = nullptr;
        if (decl->kind == frontend::AstKind::FunctionDecl) {
            if (!static_cast<frontend::FunctionDecl*>(decl.get())
                     ->genericParams.empty()) {
                removedGeneric = decl.get();
            }
        } else if (decl->kind == frontend::AstKind::StructDecl) {
            if (!static_cast<frontend::StructDecl*>(decl.get())
                     ->genericParams.empty()) {
                removedGeneric = decl.get();
            }
        }
        if (removedGeneric == nullptr) {
            kept.push_back(std::move(decl));
            continue;
        }
        const std::string name =
            decl->kind == frontend::AstKind::FunctionDecl
                ? static_cast<frontend::FunctionDecl*>(decl.get())->name
                : static_cast<frontend::StructDecl*>(decl.get())->name;
        if (instantiatedAny_.count(name) == 0) {
            diags_.report(diag::Severity::Note,
                          diag::DiagCode::SemanticUnknownName, decl->span,
                          "generic '" + name +
                              "' is never instantiated and contributes "
                              "no code");
        }
    }
    unit.decls = std::move(kept);

    return !diags_.hasErrors();
}

}  // namespace

bool expandGenerics(frontend::TranslationUnit& unit,
                    diag::DiagnosticEngine& diags) {
    Expander expander(diags);
    return expander.run(unit);
}

}  // namespace infinity::semantic
