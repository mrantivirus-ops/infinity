// Semantic analysis: name resolution, type checking, inference, conversions.
// Contract basis: compiler/semantic/semantic.hpp (primary contract); INFINITY
// Design Document v0.4 §3.2/§16.3 (type-first declarations, auto), §3.2/§16.4
// (const), §4.4/§16.5 (postfix pointers, void*, pointer arithmetic), §6.2
// (Malloc/Realloc/Free), §16.2 (literal typing/inference), §27.4 (front-end
// duties before LogicalIR), §29.4-29.7 (value categories, place/value
// distinction, explicit conversion records), §38.8 (entry point).
// Implementation choices for OPEN items are recorded in docs/decisions.md and
// docs/reports/wave1-semantic.md (integer literal i32/u64 defaults, float
// f64 default with f32 adaptation, lossless literal adaptation, pointer
// subtraction i64, void* assignment, definite-assignment warning).
// IC23-PX: no exceptions, RAII, strict diagnostics.
#include "compiler/semantic/semantic.hpp"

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
using frontend::CompoundAssign;
using frontend::Continue;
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
using frontend::ParamDecl;
using frontend::Paren;
using frontend::Return;
using frontend::TranslationUnit;
using frontend::Unary;
using frontend::UnaryOp;
using frontend::VarDecl;
using frontend::While;

constexpr std::uint64_t kI32Max = 0x7FFFFFFFULL;               // 2^31 - 1
constexpr std::uint64_t kI32NegBound = 1ULL << 31;             // 2^31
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
    };

    // Lexical lookup: innermost variable scope outward, then the function
    // namespace (user functions and builtins). Locals may shadow functions.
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
        const auto fn = functionNames_.find(name);
        if (fn != functionNames_.end()) {
            out.found = true;
            out.isVar = false;
            out.function = fn->second;
        }
        return out;
    }

    // ---- types ---------------------------------------------------------------
    ir::TypeId resolveTypeRef(const AstTypeRef& ref) const {
        ir::TypeId t = types_.prim(ref.prim);
        for (std::uint8_t i = 0; i < ref.pointerDepth; ++i) {
            // `const T*` qualifies the base pointee (Design §3.2); repeated
            // asterisks are plain indirection levels (§4.4).
            t = types_.pointerTo(t, i == 0 && ref.isConstPointer);
        }
        return t;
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

    // Literal-like source form: IntLit, or Neg applied directly to an IntLit
    // (`-128` must adapt to i8 even though 128 alone does not).
    std::optional<LiteralValue> literalOf(const AstNode* node) const {
        if (node == nullptr) {
            return std::nullopt;
        }
        if (node->kind == AstKind::IntLit) {
            return LiteralValue{static_cast<const IntLit*>(node)->value, false};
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
        // Literal adaptation (docs/decisions.md literal rows).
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
    // pointer conversions including integer-pointer via uintptr).
    bool validAsCast(ir::TypeId from, ir::TypeId to) const {
        if (from == to) {
            return true;
        }
        const bool fromNum = types_.isIntegral(from) || types_.isFloat(from);
        const bool toNum = types_.isIntegral(to) || types_.isFloat(to);
        if (fromNum && toNum) {
            return true;  // numeric <-> numeric (incl. narrowing, by request)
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
    void registerFunction(const FunctionDecl& fn);
    void registerGlobal(const GlobalVarDecl& g);
    bool declareGlobalName(const std::string& name, source::SourceSpan span);

    // ---- pass B/C: checking ----------------------------------------------
    void checkGlobalInit(const GlobalVarDecl& g);
    void analyzeBody(const FunctionDecl& fn);
    void analyzeBlock(const Block& block);
    void analyzeStatement(const AstNode& stmt);
    void declareLocal(const VarDecl& decl);
    void analyzeIf(const If& node);
    void analyzeWhile(const While& node);
    void analyzeFor(const For& node);
    void checkReturn(const Return& node);

    ir::TypeId analyzeExpr(const AstNode* node, bool suppressUninitRead = false);
    ir::TypeId analyzeIdent(const Ident& node, bool suppressUninitRead);
    ir::TypeId analyzeUnary(const Unary& node);
    ir::TypeId analyzeBinary(const Binary& node);
    ir::TypeId analyzeAssign(const Assign& node);
    ir::TypeId analyzeCompoundAssign(const CompoundAssign& node);
    ir::TypeId analyzeCall(const Call& node);
    ir::TypeId analyzeIndex(const Index& node);
    ir::TypeId analyzeCast(const CastAs& node);
    ir::TypeId analyzeCondition(const AstNode* cond);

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

    ir::TypeId currentReturn_{ir::TypeId::Invalid};
    int loopDepth_{0};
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
    return true;
}

void Analyzer::registerFunction(const FunctionDecl& fn) {
    ir::TypeId ret = resolveTypeRef(fn.returnType);
    if (fn.returnType.isAuto) {
        // No initializer exists to infer from (Design §16.3).
        errorAt(diag::DiagCode::SemanticAutoNeedsInit, fn.nameSpan,
                "'auto' is not a valid return type: a return type has no "
                "initializer to infer from");
        ret = ir::TypeId::Invalid;
    }

    std::vector<ir::TypeId> paramTypes;
    std::vector<std::string> paramNames;
    paramTypes.reserve(fn.params.size());
    paramNames.reserve(fn.params.size());
    std::unordered_map<std::string, source::SourceSpan> paramSpans;
    for (const ParamDecl& p : fn.params) {
        ir::TypeId pt = resolveTypeRef(p.type);
        if (p.type.isAuto) {
            errorAt(diag::DiagCode::SemanticAutoNeedsInit, p.nameSpan,
                    "'auto' parameter '" + p.name +
                        "' has no initializer to infer from");
            pt = ir::TypeId::Invalid;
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
    info.paramTypes = std::move(paramTypes);
    info.paramNames = std::move(paramNames);
    info.decl = &fn;
    info.span = fn.nameSpan;
    const ir::FunctionId id = info.id;
    result_->functions.push_back(std::move(info));
    userFunctions_.emplace_back(&fn, id);
    if (declareGlobalName(fn.name, fn.nameSpan)) {
        functionNames_.emplace(fn.name, id);
    }
}

void Analyzer::registerGlobal(const GlobalVarDecl& g) {
    ir::TypeId type = ir::TypeId::Invalid;
    if (g.type.isAuto) {
        if (g.init == nullptr) {
            errorAt(diag::DiagCode::SemanticAutoNeedsInit, g.nameSpan,
                    "'auto' global '" + g.name + "' requires an initializer");
        }
        // Inferred in pass B (declaration order).
    } else {
        type = resolveTypeRef(g.type);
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
            }
        }
    } else {
        type = resolveTypeRef(decl.type);
        if (hasInit) {
            const ir::TypeId vt = analyzeExpr(decl.init.get());
            checkConversion(decl.init.get(), vt, type,
                            "initializing '" + decl.name + "'",
                            diag::DiagCode::SemanticTypeMismatch);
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

void Analyzer::analyzeIf(const If& node) {
    analyzeCondition(node.condition.get());
    const std::vector<char> before = assigned_;
    if (node.thenBranch != nullptr) {
        analyzeStatement(*node.thenBranch);
    }
    const std::vector<char> afterThen = assigned_;
    assigned_ = before;
    if (node.elseBranch != nullptr) {
        analyzeStatement(*node.elseBranch);
    }
    // Assigned after the if only when assigned on both paths. Variables
    // declared inside a branch are out of scope afterwards, so only the
    // common prefix of the two states participates in the merge.
    const std::size_t common =
        assigned_.size() < afterThen.size() ? assigned_.size() : afterThen.size();
    for (std::size_t i = 0; i < common; ++i) {
        assigned_[i] =
            static_cast<char>(assigned_[i] != 0 && afterThen[i] != 0 ? 1 : 0);
    }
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
    assigned_ = before;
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
    assigned_ = before;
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
                // No v0.1 DiagCode exists for misplaced control transfers;
                // documented contract gap (see docs/reports/wave1-semantic.md).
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
    // Function name in value position: function values are outside the v0.1
    // subset (documented in docs/reports/wave1-semantic.md).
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
    const ir::TypeId t = analyzeExpr(operand);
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
        const bool bothPtr = types_.isPointer(lt) && types_.isPointer(rt);
        if (bothPtr && lt == rt) {
            const ir::TypeId b = types_.prim(ir::PrimKind::Bool);
            setNode(&node, b, ValueCategory::Value);
            return b;
        }
        if (bothPtr && cmpEq) {
            if (types_.isPointerToVoid(lt)) {
                result_->conversions[lhsNode] =
                    ConvRecord{lt, rt, ConvKind::VoidPtrToObjPtr};
                const ir::TypeId b = types_.prim(ir::PrimKind::Bool);
                setNode(&node, b, ValueCategory::Value);
                return b;
            }
            if (types_.isPointerToVoid(rt)) {
                result_->conversions[rhsNode] =
                    ConvRecord{rt, lt, ConvKind::VoidPtrToObjPtr};
                const ir::TypeId b = types_.prim(ir::PrimKind::Bool);
                setNode(&node, b, ValueCategory::Value);
                return b;
            }
        }
        return bad("pointer comparison requires identical pointer types");
    }
    // Shifts: any integral shift count; result is the left type.
    if (node.op == BinaryOp::Shl || node.op == BinaryOp::Shr) {
        if (!types_.isIntegral(lt) || !types_.isIntegral(rt)) {
            return bad("shift requires integral operands, got '" + typeName(lt) +
                       "' and '" + typeName(rt) + "'");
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
    // Remaining operators: scalar operands. Literal-like operands adapt to
    // the other side's scalar type when lossless (docs/decisions.md rule
    // extended to operator context; recorded in the report).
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
    const bool floatOp = types_.isFloat(lt);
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
    (void)floatOp;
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
    const ir::TypeId targetType = analyzeExpr(target, directIdent);
    const ir::TypeId valueType = analyzeExpr(node.value.get());
    if (targetType == ir::TypeId::Invalid || valueType == ir::TypeId::Invalid) {
        setNode(&node, targetType == ir::TypeId::Invalid ? ir::TypeId::Invalid
                                                         : targetType,
                ValueCategory::Value);
        if (targetType != ir::TypeId::Invalid) {
            markAssigned(target);
        }
        return targetType;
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
    const ir::TypeId targetType = analyzeExpr(target);  // reads the target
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
    const bool mulDiv = node.op == AssignOp::Mul || node.op == AssignOp::Div;
    if (addSub && types_.isPointer(targetType)) {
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
    } else if (valueTy != targetType) {  // arithmetic and Eq-style value use
        const bool targetFloat = types_.isFloat(targetType);
        const bool valueFloat = types_.isFloat(valueTy);
        if (!(targetFloat && valueFloat)) {
            opError("operand must be '" + typeName(targetType) + "', got '" +
                    typeName(valueTy) + "'");
        }
    }
    (void)mulDiv;
    markAssigned(target);
    setNode(&node, targetType, ValueCategory::Value);
    return targetType;
}

ir::TypeId Analyzer::analyzeCall(const Call& node) {
    const AstNode* callee = node.callee.get();
    if (callee == nullptr || callee->kind != AstKind::Ident) {
        errorAt(diag::DiagCode::SemanticNotCallable, node.span,
                "callee is not a name");
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    const auto* calleeIdent = static_cast<const Ident*>(callee);
    const Found found = lookup(calleeIdent->name);
    if (!found.found) {
        errorAt(diag::DiagCode::SemanticUnknownName, callee->span,
                "'" + calleeIdent->name + "' is not declared");
        // Still check arguments for further diagnostics.
        for (const auto& arg : node.args) {
            analyzeExpr(arg.get());
        }
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
    if (found.isVar) {
        result_->resolvedSymbols[callee] = found.symbol;
        errorAt(diag::DiagCode::SemanticNotCallable, callee->span,
                "'" + calleeIdent->name + "' is not a function");
        for (const auto& arg : node.args) {
            analyzeExpr(arg.get());
        }
        setNode(&node, ir::TypeId::Invalid, ValueCategory::Value);
        return ir::TypeId::Invalid;
    }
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
        node.args.size() < fn.paramTypes.size() ? node.args.size() : fn.paramTypes.size();
    for (std::size_t i = 0; i < node.args.size(); ++i) {
        const ir::TypeId at = analyzeExpr(node.args[i].get());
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

ir::TypeId Analyzer::analyzeIndex(const Index& node) {
    const ir::TypeId base = analyzeExpr(node.base.get());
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
    const ir::TypeId to = resolveTypeRef(node.targetType);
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

ir::TypeId Analyzer::analyzeExpr(const AstNode* node, bool suppressUninitRead) {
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

    // Pass A: register all function signatures and global symbols so that
    // every name is visible throughout the translation unit (recorded in the
    // report; global initializers still follow declaration order).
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
    // Entry point (docs/decisions.md: i32 main() with no parameters).
    const auto mainIt = functionNames_.find("main");
    if (mainIt == functionNames_.end()) {
        errorAt(diag::DiagCode::SemanticMissingMain, unit_.span,
                "no 'main' function");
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
