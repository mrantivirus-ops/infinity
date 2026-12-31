// LogicalIR implementation: builder, deterministic dump, and verifier.
// Contract basis: INFINITY Design Document v0.4 §27.3 (every stage is
// verifiable; provenance survives lowering), §27.5 (namespace ir::logical),
// §28.5 (verification model; a failure is a compiler defect), §28.6
// (deterministic textual dump), §29 (LogicalIR: module/declaration graph,
// typed expression model, places vs value loads, assignment as an operation
// on a place, explicit conversion records, resolved calls, provenance on
// every node), §29.10 (invariants). IC23-PX §12 (no UB; explicit ownership),
// §15.2 (naming).
//
// Place/value model (§29.4/§29.5) within the fixed LOp set of logical_ir.hpp:
//   - SymRead/Deref/Index nodes with category Value are VALUE LOADS (the
//     current value read out of a symbol, through a pointer, or of an
//     indexed element).
//   - The same three ops with category WritablePlace/ReadOnlyPlace are the
//     PLACE forms (the storage itself). They are legal only where a place is
//     required: the target operand of Assign and the operand of AddrOf.
//   - Assign is an explicit operation on a place; it is never an arithmetic
//     expression. Its operands are [target place, stored value] in source
//     evaluation order (§29.6: left-to-right where specified).
//   - Compound assignment lowers to Assign(place, Binary(load(place), value)).
//     For symbol places this repeats no address computation. For pointer/
//     index places the v0.1 node set has no temporary-binding node, so the
//     address expression appears twice in the graph; §29.5 single-evaluation
//     materialization for those targets is deferred (a known v0.1
//     limitation, not recorded as a decision row in docs/decisions.md).
//
// v0.3 additions (Design §16.8/§16.10, PROPOSED; recorded decisions):
//   - DistinctTypeDecl lowers to one LOp::DistinctDecl node carrying the
//     nominal Distinct TypeId; TypeAliasDecl lowers to NOTHING (transparent:
//     semantic analysis resolves alias names to the aliased TypeId, so no
//     information exists that LogicalIR must preserve; see logical_ir.hpp).
//   - `&f` on a function name (operand Ident recorded in
//     AnalysisResult::functionValues) lowers to LOp::FnAddr; a bare
//     function-name Ident used as a value does too (it is the callee path
//     of an indirect call through a function value).
//   - Indirect calls (callee expression typed fn-ptr, call absent from
//     resolvedCalls) keep the LOp::Call shape with function == Invalid and
//     operands[0] = callee value, arguments after it in source evaluation
//     order (§29.6).
//   - Distinct TypeIds flow through SymRead/Assign/params/returns/Conv
//     unchanged: identity is the TypeId itself, and CastAs distinct <->
//     representation is an ordinary CastAs carrying the semantic
//     ExplicitAs ConvRecord (§29.7). Layout unwrapping is downstream.
#include "compiler/ir/logical/logical_ir.hpp"

#include <charconv>
#include <cstddef>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace infinity::ir::logical {
namespace {

using frontend::AstKind;
using frontend::AstNode;
using ir::FunctionId;
using ir::NodeId;
using ir::SymbolId;
using ir::TypeId;

constexpr std::uint32_t raw(NodeId id) noexcept {
    return static_cast<std::uint32_t>(id);
}

constexpr std::uint32_t raw(SymbolId id) noexcept {
    return static_cast<std::uint32_t>(id);
}

constexpr std::uint32_t raw(FunctionId id) noexcept {
    return static_cast<std::uint32_t>(id);
}

// NodeId N (1-based) indexes module.nodes[N-1] (header contract).
const LNode& at(const LogicalModule& module, NodeId id) noexcept {
    return module.nodes[static_cast<std::size_t>(raw(id)) - 1];
}

// A TypeId is interned iff the table has a record for it. The table exposes
// no size; info() answers the shared void record for every non-interned id.
// TypeId 1 is the genuine `void`, pointer records have kind Pointer, and
// v0.2 composite records (struct/union/enum/array) are interned by
// construction; no primitive record other than TypeId 1 has prim Void.
bool interned(const ir::TypeTable& types, TypeId id) {
    const std::uint32_t value = static_cast<std::uint32_t>(id);
    if (value == 0) {
        return false;
    }
    if (value == 1) {
        return true;
    }
    const ir::TypeRecord& record = types.info(id);
    if (record.kind != ir::TypeKind::Prim) {
        return true;  // Pointer, Struct, Union, Enum, Array
    }
    return record.prim != ir::PrimKind::Void;
}

bool knownOp(LOp op) noexcept {
    switch (op) {
        case LOp::Module: case LOp::Function: case LOp::Param:
        case LOp::StructDecl: case LOp::UnionDecl: case LOp::EnumDecl:
        case LOp::ExternFn: case LOp::DistinctDecl:
        case LOp::VarDecl: case LOp::GlobalDecl: case LOp::Assign:
        case LOp::ExprStmt: case LOp::If: case LOp::While: case LOp::For:
        case LOp::Block: case LOp::Return: case LOp::Break: case LOp::Continue:
        case LOp::LitInt: case LOp::LitFloat: case LOp::LitBool: case LOp::LitNull:
        case LOp::SymRead: case LOp::AddrOf: case LOp::Deref:
        case LOp::PtrOffset: case LOp::PtrDiff: case LOp::Conv: case LOp::Unary:
        case LOp::Binary: case LOp::LogicalAnd: case LOp::LogicalOr:
        case LOp::Call: case LOp::CastAs: case LOp::Index: case LOp::Member:
        case LOp::FnAddr:
            return true;
    }
    return false;
}

// §29.10: "every value expression has a valid semantic type". Declaration
// nodes carry their declared type; Function/ExternFn carry their return type.
bool typedOp(LOp op) noexcept {
    switch (op) {
        case LOp::Function: case LOp::Param: case LOp::VarDecl: case LOp::GlobalDecl:
        case LOp::StructDecl: case LOp::UnionDecl: case LOp::EnumDecl:
        case LOp::ExternFn: case LOp::DistinctDecl:
        case LOp::LitInt: case LOp::LitFloat: case LOp::LitBool: case LOp::LitNull:
        case LOp::SymRead: case LOp::AddrOf: case LOp::Deref: case LOp::PtrOffset:
        case LOp::PtrDiff: case LOp::Conv: case LOp::Unary: case LOp::Binary:
        case LOp::LogicalAnd: case LOp::LogicalOr: case LOp::Call: case LOp::CastAs:
        case LOp::Index: case LOp::Member: case LOp::FnAddr:
            return true;
        case LOp::Module: case LOp::Assign: case LOp::ExprStmt: case LOp::If:
        case LOp::While: case LOp::For: case LOp::Block: case LOp::Return:
        case LOp::Break: case LOp::Continue:
            return false;
    }
    return false;
}

// Statement ops legal as a Block operand or for-loop init (position checks).
bool statementOp(LOp op) noexcept {
    switch (op) {
        case LOp::VarDecl: case LOp::Assign: case LOp::ExprStmt: case LOp::If:
        case LOp::While: case LOp::For: case LOp::Block: case LOp::Return:
        case LOp::Break: case LOp::Continue:
            return true;
        default:
            return false;
    }
}

// The ops that have place forms (§29.5).
bool placeCapableOp(LOp op) noexcept {
    return op == LOp::SymRead || op == LOp::Deref || op == LOp::Index ||
           op == LOp::Member;
}

bool knownConvKind(semantic::ConvKind kind) noexcept {
    switch (kind) {
        case semantic::ConvKind::Identity:
        case semantic::ConvKind::LiteralAdapt:
        case semantic::ConvKind::VoidPtrToObjPtr:
        case semantic::ConvKind::Qualification:
        case semantic::ConvKind::ExplicitAs:
        case semantic::ConvKind::ArrayToPointer:
            return true;
    }
    return false;
}

std::string_view opName(LOp op) noexcept {
    switch (op) {
        case LOp::Module: return "Module";
        case LOp::Function: return "Function";
        case LOp::Param: return "Param";
        case LOp::StructDecl: return "StructDecl";
        case LOp::UnionDecl: return "UnionDecl";
        case LOp::EnumDecl: return "EnumDecl";
        case LOp::ExternFn: return "ExternFn";
        case LOp::DistinctDecl: return "DistinctDecl";
        case LOp::VarDecl: return "VarDecl";
        case LOp::GlobalDecl: return "GlobalDecl";
        case LOp::Assign: return "Assign";
        case LOp::ExprStmt: return "ExprStmt";
        case LOp::If: return "If";
        case LOp::While: return "While";
        case LOp::For: return "For";
        case LOp::Block: return "Block";
        case LOp::Return: return "Return";
        case LOp::Break: return "Break";
        case LOp::Continue: return "Continue";
        case LOp::LitInt: return "LitInt";
        case LOp::LitFloat: return "LitFloat";
        case LOp::LitBool: return "LitBool";
        case LOp::LitNull: return "LitNull";
        case LOp::SymRead: return "SymRead";
        case LOp::AddrOf: return "AddrOf";
        case LOp::Deref: return "Deref";
        case LOp::PtrOffset: return "PtrOffset";
        case LOp::PtrDiff: return "PtrDiff";
        case LOp::Conv: return "Conv";
        case LOp::Unary: return "Unary";
        case LOp::Binary: return "Binary";
        case LOp::LogicalAnd: return "LogicalAnd";
        case LOp::LogicalOr: return "LogicalOr";
        case LOp::Call: return "Call";
        case LOp::CastAs: return "CastAs";
        case LOp::Index: return "Index";
        case LOp::Member: return "Member";
        case LOp::FnAddr: return "FnAddr";
    }
    return "Unknown";
}

std::string_view convKindName(semantic::ConvKind kind) noexcept {
    switch (kind) {
        case semantic::ConvKind::Identity: return "identity";
        case semantic::ConvKind::LiteralAdapt: return "litadapt";
        case semantic::ConvKind::VoidPtrToObjPtr: return "voidptr_to_obj";
        case semantic::ConvKind::Qualification: return "qualify";
        case semantic::ConvKind::ExplicitAs: return "explicit_as";
        case semantic::ConvKind::ArrayToPointer: return "array_to_ptr";
    }
    return "unknown";
}

std::string_view unaryOpName(std::int64_t code) noexcept {
    switch (static_cast<frontend::UnaryOp>(code)) {
        case frontend::UnaryOp::Neg: return "neg";
        case frontend::UnaryOp::Not: return "not";
        case frontend::UnaryOp::BitNot: return "bitnot";
        case frontend::UnaryOp::Deref: return "deref";
        case frontend::UnaryOp::AddrOf: return "addrof";
    }
    return "unknown";
}

std::string_view binaryOpName(std::int64_t code) noexcept {
    switch (static_cast<frontend::BinaryOp>(code)) {
        case frontend::BinaryOp::Add: return "add";
        case frontend::BinaryOp::Sub: return "sub";
        case frontend::BinaryOp::Mul: return "mul";
        case frontend::BinaryOp::Div: return "div";
        case frontend::BinaryOp::Rem: return "rem";
        case frontend::BinaryOp::BitAnd: return "bitand";
        case frontend::BinaryOp::BitOr: return "bitor";
        case frontend::BinaryOp::BitXor: return "bitxor";
        case frontend::BinaryOp::Shl: return "shl";
        case frontend::BinaryOp::Shr: return "shr";
        case frontend::BinaryOp::Eq: return "eq";
        case frontend::BinaryOp::Ne: return "ne";
        case frontend::BinaryOp::Lt: return "lt";
        case frontend::BinaryOp::Le: return "le";
        case frontend::BinaryOp::Gt: return "gt";
        case frontend::BinaryOp::Ge: return "ge";
        case frontend::BinaryOp::And: return "and";
        case frontend::BinaryOp::Or: return "or";
    }
    return "unknown";
}

// Shortest round-trip rendering of a double (deterministic; <charconv>).
std::string formatFloat(double value) {
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
    return std::string(buffer, result.ptr);
}

// ---------------------------------------------------------------------------
// Builder: TranslationUnit + AnalysisResult -> LogicalModule (§27.6 front-end
// -> LogicalIR transition). Unresolvable input (an expression without a
// checked type, an unresolved identifier or call, a missing declaration
// record, an inconsistent conversion record) is an IrLoweringError and yields
// nullptr; it is never silently skipped (§29.10 "no source-level construct
// is discarded").
// ---------------------------------------------------------------------------
class Builder {
public:
    Builder(const frontend::TranslationUnit& tu,
            const semantic::AnalysisResult& analysis, ir::TypeTable& types,
            const source::SourceManager& sources, diag::DiagnosticEngine& diagnostics)
        : tu_(tu), analysis_(analysis), types_(types), sources_(sources),
          diagnostics_(diagnostics) {
        buildSymbolIndex();
    }

    std::unique_ptr<LogicalModule> build();

private:
    void fail(source::SourceSpan span, std::string_view message) {
        failed_ = true;
        diagnostics_.report(diag::Severity::Ice, diag::DiagCode::IrLoweringError, span,
                            "LogicalIR lowering: " + std::string(message));
    }

    void buildSymbolIndex() {
        for (const auto& [ast, var] : analysis_.declaredVars) {
            if (!ir::valid(var.id)) {
                continue;
            }
            // First entry wins. Duplicate SymbolIds inside one analysis are a
            // front-end defect; the module verifier flags the duplicates.
            symbols_.emplace(raw(var.id), &var);
            (void)ast;
        }
        for (const semantic::FuncInfo& info : analysis_.functions) {
            if (!ir::valid(info.id)) {
                continue;
            }
            functionsById_.emplace(raw(info.id), &info);
            if (info.decl != nullptr) {
                functionsByDecl_.emplace(info.decl, &info);
            }
        }
    }

    [[nodiscard]] const semantic::VarInfo* symbolInfo(SymbolId id) const {
        const auto it = symbols_.find(raw(id));
        return it == symbols_.end() ? nullptr : it->second;
    }

    [[nodiscard]] const semantic::FuncInfo* functionInfo(FunctionId id) const {
        const auto it = functionsById_.find(raw(id));
        return it == functionsById_.end() ? nullptr : it->second;
    }

    NodeId emit(LNode node) {
        nodes_.push_back(std::move(node));
        return NodeId(static_cast<std::uint32_t>(nodes_.size()));
    }

    // Every typed expression must have a checked type (§29.10).
    bool typeOf(const AstNode* ast, TypeId& out) {
        const auto it = analysis_.nodeTypes.find(ast);
        if (it == analysis_.nodeTypes.end() || !ir::valid(it->second)) {
            fail(ast->span, "expression has no checked semantic type");
            return false;
        }
        out = it->second;
        return true;
    }

    // v0.2: the pre-decay type of an expression (§4.4). When semantic
    // analysis recorded an array-to-pointer decay at this node, the IR node
    // keeps the array type and the decay becomes the explicit Conv wrapper
    // (§29.7); every other node uses its checked type unchanged.
    bool preDecayType(const AstNode* ast, TypeId& out) {
        const auto it = analysis_.conversions.find(ast);
        if (it != analysis_.conversions.end() &&
            it->second.kind == semantic::ConvKind::ArrayToPointer) {
            if (!ir::valid(it->second.from)) {
                fail(ast->span, "decay record has an invalid source type");
                return false;
            }
            out = it->second.from;
            return true;
        }
        return typeOf(ast, out);
    }

    // §29.7: every conversion chosen by semantic analysis becomes an explicit
    // Conv node, even when the source syntax omits a cast. Identity records
    // state "no conversion" and produce no node.
    NodeId wrapConversion(NodeId valueId, const AstNode* ast) {
        const auto it = analysis_.conversions.find(ast);
        if (it == analysis_.conversions.end()) {
            return valueId;
        }
        const semantic::ConvRecord& record = it->second;
        if (record.kind == semantic::ConvKind::Identity) {
            return valueId;
        }
        if (!ir::valid(record.to) || !ir::valid(record.from)) {
            fail(ast->span, "conversion record has invalid source or destination type");
            return valueId;
        }
        if (at(nodes_, valueId).type != record.from) {
            fail(ast->span, "conversion record source type does not match the operand type");
            return valueId;
        }
        LNode conv;
        conv.op = LOp::Conv;
        conv.type = record.to;
        conv.category = LValueCategory::Value;
        conv.convKind = record.kind;
        conv.operands = {valueId};
        conv.span = ast->span;
        return emit(std::move(conv));
    }

    static const LNode& at(const std::vector<LNode>& nodes, NodeId id) noexcept {
        return nodes[static_cast<std::size_t>(raw(id)) - 1];
    }

    // --- statements ---------------------------------------------------------

    NodeId buildFunction(const frontend::FunctionDecl& decl);
    NodeId buildGlobal(const frontend::GlobalVarDecl& decl);
    NodeId buildTypeDecl(const AstNode& decl);
    NodeId buildExternFn(const AstNode& decl);
    NodeId buildDistinctDecl(const frontend::DistinctTypeDecl& decl);
    NodeId buildVarDecl(const AstNode& decl, LOp op);
    NodeId buildStmt(const AstNode* stmt);
    NodeId buildBlock(const frontend::Block& block);

    // --- expressions --------------------------------------------------------

    NodeId buildExpr(const AstNode* expr);
    NodeId buildPlace(const AstNode* expr);
    NodeId buildAssign(const frontend::Assign& assign);
    NodeId buildCompoundAssign(const frontend::CompoundAssign& assign);
    NodeId buildCall(const frontend::Call& call);
    NodeId buildIndirectCall(const frontend::Call& call);
    NodeId buildIndex(const frontend::Index& index);
    NodeId buildMember(const frontend::Member& member,
                       bool placeContext = false);
    NodeId buildUnary(const frontend::Unary& unary);
    NodeId buildBinary(const frontend::Binary& binary);

    source::SourceSpan moduleSpan() const;

    const frontend::TranslationUnit& tu_;
    const semantic::AnalysisResult& analysis_;
    ir::TypeTable& types_;
    const source::SourceManager& sources_;
    diag::DiagnosticEngine& diagnostics_;
    std::unordered_map<std::uint32_t, const semantic::VarInfo*> symbols_;
    std::unordered_map<std::uint32_t, const semantic::FuncInfo*> functionsById_;
    std::unordered_map<const frontend::FunctionDecl*, const semantic::FuncInfo*> functionsByDecl_;
    std::vector<LNode> nodes_;
    bool failed_{false};
};

std::unique_ptr<LogicalModule> Builder::build() {
    std::vector<NodeId> topLevel;
    // v0.2: string-literal globals are emitted before every source
    // declaration so their SymRead references are always defined before
    // use in construction order (§29.10), regardless of where the literal
    // first appeared. Order follows analysis_.stringData (first use),
    // which is deterministic.
    for (const auto& [symbol, bytes] : analysis_.stringData) {
        const semantic::VarInfo* var = symbolInfo(symbol);
        if (var == nullptr || !ir::valid(var->type)) {
            fail(tu_.span, "string-literal symbol has no declaration record");
            return nullptr;
        }
        LNode node;
        node.op = LOp::GlobalDecl;
        node.type = var->type;  // u8[len+1]; the data lives in stringData
        node.symbol = symbol;
        node.category = LValueCategory::ReadOnlyPlace;  // const global
        node.span = var->span;
        topLevel.push_back(emit(std::move(node)));
    }
    for (const std::unique_ptr<AstNode>& decl : tu_.decls) {
        switch (decl->kind) {
            case AstKind::FunctionDecl:
                topLevel.push_back(
                    buildFunction(static_cast<const frontend::FunctionDecl&>(*decl)));
                break;
            case AstKind::GlobalVarDecl:
                topLevel.push_back(
                    buildGlobal(static_cast<const frontend::GlobalVarDecl&>(*decl)));
                break;
            case AstKind::StructDecl:
            case AstKind::UnionDecl:
            case AstKind::EnumDecl:
                topLevel.push_back(buildTypeDecl(*decl));
                break;
            case AstKind::ExternFnDecl:
                topLevel.push_back(buildExternFn(*decl));
                break;
            case AstKind::TypeAliasDecl:
                // v0.3 transparent alias (§16.8): the alias resolves to the
                // aliased TypeId with no new identity, so nothing remains
                // that LogicalIR must preserve (logical_ir.hpp recorded
                // decision). The name is gone from every later use.
                break;
            case AstKind::DistinctTypeDecl:
                topLevel.push_back(
                    buildDistinctDecl(
                        static_cast<const frontend::DistinctTypeDecl&>(*decl)));
                break;
            default:
                fail(decl->span,
                     "top-level declaration kind is not representable in LogicalIR");
                return nullptr;
        }
        if (failed_) {
            return nullptr;
        }
    }

    LNode root;
    root.op = LOp::Module;
    root.span = moduleSpan();
    root.operands = std::move(topLevel);
    const NodeId rootId = emit(std::move(root));

    auto module = std::make_unique<LogicalModule>();
    module->nodes = std::move(nodes_);
    module->root = rootId;
    module->stringData = analysis_.stringData;
    return module;
}

NodeId Builder::buildTypeDecl(const AstNode& decl) {
    // v0.2 composite declaration node (§4.3): carries the type identity
    // and provenance; member names/types live in the TypeTable.
    const auto it = analysis_.declaredTypeIds.find(&decl);
    if (it == analysis_.declaredTypeIds.end() || !ir::valid(it->second)) {
        fail(decl.span, "composite declaration has no resolved type identity");
        return NodeId::Invalid;
    }
    LNode node;
    switch (decl.kind) {
        case AstKind::StructDecl: node.op = LOp::StructDecl; break;
        case AstKind::UnionDecl: node.op = LOp::UnionDecl; break;
        case AstKind::EnumDecl: node.op = LOp::EnumDecl; break;
        default:
            fail(decl.span, "declaration kind is not a composite declaration");
            return NodeId::Invalid;
    }
    node.type = it->second;
    node.category = LValueCategory::Value;
    node.span = decl.span;
    return emit(std::move(node));
}

NodeId Builder::buildExternFn(const AstNode& decl) {
    // v0.2 extern declaration (§21.1): the signature lives in FuncInfo
    // (resolved FunctionId); the node carries provenance and return type.
    // No parameters are lowered: extern parameters bind no storage.
    const auto& externDecl = static_cast<const frontend::ExternFnDecl&>(decl);
    const semantic::FuncInfo* info = nullptr;
    for (const semantic::FuncInfo& candidate : analysis_.functions) {
        if (candidate.isExtern && candidate.name == externDecl.name &&
            candidate.span == externDecl.nameSpan) {
            info = &candidate;
            break;
        }
    }
    if (info == nullptr || !ir::valid(info->id)) {
        fail(decl.span, "extern declaration has no resolved function record");
        return NodeId::Invalid;
    }
    LNode node;
    node.op = LOp::ExternFn;
    node.type = info->returnType;
    node.function = info->id;
    node.category = LValueCategory::Value;
    node.span = decl.span;
    return emit(std::move(node));
}

NodeId Builder::buildDistinctDecl(const frontend::DistinctTypeDecl& decl) {
    // v0.3 distinct type declaration (§16.8): the node carries the nominal
    // Distinct TypeId over its representation type; member identity is
    // irrelevant (the TypeTable holds the repr link). Resolution goes
    // through the AnalysisResult contract only: the declaration node's
    // entry in declaredTypeIds when semantic analysis records it there,
    // otherwise distinctTypes keyed by the declared name.
    TypeId type{TypeId::Invalid};
    const auto byNode = analysis_.declaredTypeIds.find(&decl);
    if (byNode != analysis_.declaredTypeIds.end()) {
        type = byNode->second;
    } else {
        const auto byName = analysis_.distinctTypes.find(decl.name);
        if (byName != analysis_.distinctTypes.end()) {
            type = byName->second;
        }
    }
    if (!ir::valid(type)) {
        fail(decl.span, "distinct type declaration has no resolved type identity");
        return NodeId::Invalid;
    }
    LNode node;
    node.op = LOp::DistinctDecl;
    node.type = type;
    node.category = LValueCategory::Value;
    node.span = decl.span;
    return emit(std::move(node));
}

source::SourceSpan Builder::moduleSpan() const {
    if (tu_.span.valid()) {
        return tu_.span;
    }
    for (const std::unique_ptr<AstNode>& decl : tu_.decls) {
        if (decl->span.valid()) {
            return decl->span;
        }
    }
    // No provenance exists anywhere in the unit; keep the span invalid and
    // let the verifier report the missing provenance (§27.3.6). Provenance
    // is never fabricated.
    return source::SourceSpan{};
}

NodeId Builder::buildFunction(const frontend::FunctionDecl& decl) {
    const auto it = functionsByDecl_.find(&decl);
    if (it == functionsByDecl_.end() || !ir::valid(it->second->id)) {
        fail(decl.span, "function declaration has no resolved function record");
        return NodeId::Invalid;
    }
    const semantic::FuncInfo& info = *it->second;

    std::vector<NodeId> operands;
    for (const frontend::ParamDecl& param : decl.params) {
        const auto pit = analysis_.declaredVars.find(&param);
        if (pit == analysis_.declaredVars.end() || !ir::valid(pit->second.id) ||
            !ir::valid(pit->second.type)) {
            fail(param.span, "parameter declaration has no variable record");
            return NodeId::Invalid;
        }
        const semantic::VarInfo& var = pit->second;
        LNode node;
        node.op = LOp::Param;
        node.type = var.type;
        node.symbol = var.id;
        // A parameter names storage: a place, read-only only if const.
        node.category = var.isConst ? LValueCategory::ReadOnlyPlace
                                    : LValueCategory::WritablePlace;
        node.span = param.span;
        operands.push_back(emit(std::move(node)));
    }
    if (decl.body != nullptr) {
        operands.push_back(buildStmt(decl.body.get()));
        if (failed_) {
            return NodeId::Invalid;
        }
    }

    LNode node;
    node.op = LOp::Function;
    node.type = info.returnType;  // Function carries the source return type.
    node.function = info.id;
    node.operands = std::move(operands);
    node.span = decl.span;
    return emit(std::move(node));
}

NodeId Builder::buildGlobal(const frontend::GlobalVarDecl& decl) {
    const auto it = analysis_.declaredVars.find(&decl);
    if (it == analysis_.declaredVars.end() || !ir::valid(it->second.id) ||
        !ir::valid(it->second.type)) {
        fail(decl.span, "global declaration has no variable record");
        return NodeId::Invalid;
    }
    const semantic::VarInfo& var = it->second;

    std::vector<NodeId> operands;
    if (decl.init != nullptr) {
        operands.push_back(buildExpr(decl.init.get()));
        if (failed_) {
            return NodeId::Invalid;
        }
    }
    // No init operand: zero-initialized global (docs/decisions.md).

    LNode node;
    node.op = LOp::GlobalDecl;
    node.type = var.type;
    node.symbol = var.id;
    node.category = var.isConst ? LValueCategory::ReadOnlyPlace
                                : LValueCategory::WritablePlace;
    node.operands = std::move(operands);
    node.span = decl.span;
    return emit(std::move(node));
}

NodeId Builder::buildVarDecl(const AstNode& ast, LOp op) {
    const auto it = analysis_.declaredVars.find(&ast);
    if (it == analysis_.declaredVars.end() || !ir::valid(it->second.id) ||
        !ir::valid(it->second.type)) {
        fail(ast.span, "variable declaration has no variable record");
        return NodeId::Invalid;
    }
    const semantic::VarInfo& var = it->second;

    std::vector<NodeId> operands;
    if (op == LOp::VarDecl) {
        const auto& decl = static_cast<const frontend::VarDecl&>(ast);
        if (decl.init != nullptr) {
            operands.push_back(buildExpr(decl.init.get()));
            if (failed_) {
                return NodeId::Invalid;
            }
        }
    }

    LNode node;
    node.op = op;
    node.type = var.type;
    node.symbol = var.id;
    node.category = var.isConst ? LValueCategory::ReadOnlyPlace
                                : LValueCategory::WritablePlace;
    node.operands = std::move(operands);
    node.span = ast.span;
    return emit(std::move(node));
}

NodeId Builder::buildBlock(const frontend::Block& block) {
    std::vector<NodeId> operands;
    for (const std::unique_ptr<AstNode>& stmt : block.statements) {
        operands.push_back(buildStmt(stmt.get()));
        if (failed_) {
            return NodeId::Invalid;
        }
    }
    LNode node;
    node.op = LOp::Block;
    node.operands = std::move(operands);
    node.span = block.span;
    return emit(std::move(node));
}

NodeId Builder::buildStmt(const AstNode* stmt) {
    switch (stmt->kind) {
        case AstKind::Block:
            return buildBlock(static_cast<const frontend::Block&>(*stmt));
        case AstKind::VarDecl:
            return buildVarDecl(*stmt, LOp::VarDecl);
        case AstKind::If: {
            const auto& node = static_cast<const frontend::If&>(*stmt);
            std::vector<NodeId> operands;
            operands.push_back(buildExpr(node.condition.get()));
            if (failed_) return NodeId::Invalid;
            operands.push_back(buildStmt(node.thenBranch.get()));
            if (failed_) return NodeId::Invalid;
            if (node.elseBranch != nullptr) {
                operands.push_back(buildStmt(node.elseBranch.get()));
                if (failed_) return NodeId::Invalid;
            }
            LNode out;
            out.op = LOp::If;
            out.operands = std::move(operands);
            out.span = stmt->span;
            return emit(std::move(out));
        }
        case AstKind::While: {
            const auto& node = static_cast<const frontend::While&>(*stmt);
            std::vector<NodeId> operands;
            operands.push_back(buildExpr(node.condition.get()));
            if (failed_) return NodeId::Invalid;
            operands.push_back(buildStmt(node.body.get()));
            if (failed_) return NodeId::Invalid;
            LNode out;
            out.op = LOp::While;
            out.operands = std::move(operands);
            out.span = stmt->span;
            return emit(std::move(out));
        }
        case AstKind::For: {
            // [init?][cond][step?]body, in source order (§29.6). The init is
            // a VarDecl or ExprStmt node so the three positions are
            // recoverable (statement-op = init, the value exprs after it are
            // cond then step, last operand is the body). INVARIANT: the
            // condition slot is always present (an explicit true literal
            // when the source omits the condition), so the encoding is
            // never ambiguous: `for (i = 0; ; i + 1)` cannot decode its step
            // as the condition.
            const auto& node = static_cast<const frontend::For&>(*stmt);
            std::vector<NodeId> operands;
            if (node.init != nullptr) {
                if (node.init->kind == AstKind::VarDecl) {
                    operands.push_back(buildVarDecl(*node.init, LOp::VarDecl));
                } else {
                    const NodeId expr = buildExpr(node.init.get());
                    if (failed_) return NodeId::Invalid;
                    LNode wrap;
                    wrap.op = LOp::ExprStmt;
                    wrap.operands = {expr};
                    wrap.span = node.init->span;
                    operands.push_back(emit(std::move(wrap)));
                }
                if (failed_) return NodeId::Invalid;
            }
            if (node.condition != nullptr) {
                operands.push_back(buildExpr(node.condition.get()));
                if (failed_) return NodeId::Invalid;
            } else {
                // Omitted source condition: the explicit true literal the
                // invariant above requires. Synthesized provenance is the
                // for statement itself (§27.3.6).
                LNode cond;
                cond.op = LOp::LitBool;
                cond.type = types_.prim(ir::PrimKind::Bool);
                cond.intImm = 1;
                cond.span = stmt->span;
                operands.push_back(emit(std::move(cond)));
            }
            if (node.step != nullptr) {
                operands.push_back(buildExpr(node.step.get()));
                if (failed_) return NodeId::Invalid;
            }
            operands.push_back(buildStmt(node.body.get()));
            if (failed_) return NodeId::Invalid;
            LNode out;
            out.op = LOp::For;
            out.operands = std::move(operands);
            out.span = stmt->span;
            return emit(std::move(out));
        }
        case AstKind::Return: {
            const auto& node = static_cast<const frontend::Return&>(*stmt);
            std::vector<NodeId> operands;
            if (node.value != nullptr) {
                operands.push_back(buildExpr(node.value.get()));
                if (failed_) return NodeId::Invalid;
            }
            LNode out;
            out.op = LOp::Return;
            out.operands = std::move(operands);
            out.span = stmt->span;
            return emit(std::move(out));
        }
        case AstKind::Break: {
            LNode out;
            out.op = LOp::Break;
            out.span = stmt->span;
            return emit(std::move(out));
        }
        case AstKind::Continue: {
            LNode out;
            out.op = LOp::Continue;
            out.span = stmt->span;
            return emit(std::move(out));
        }
        case AstKind::ExprStmt: {
            const auto& node = static_cast<const frontend::ExprStmt&>(*stmt);
            const NodeId expr = buildExpr(node.expr.get());
            if (failed_) return NodeId::Invalid;
            LNode out;
            out.op = LOp::ExprStmt;
            out.operands = {expr};
            out.span = stmt->span;
            return emit(std::move(out));
        }
        case AstKind::Assign:
            return buildAssign(static_cast<const frontend::Assign&>(*stmt));
        case AstKind::CompoundAssign:
            return buildCompoundAssign(static_cast<const frontend::CompoundAssign&>(*stmt));
        default:
            fail(stmt->span, "statement kind is not representable in LogicalIR");
            return NodeId::Invalid;
    }
}

NodeId Builder::buildAssign(const frontend::Assign& assign) {
    // §29.5: assignment is an explicit operation on a place. Operands stay in
    // source evaluation order: destination place first, then the value.
    const NodeId target = buildPlace(assign.target.get());
    if (failed_) return NodeId::Invalid;
    const NodeId value = buildExpr(assign.value.get());
    if (failed_) return NodeId::Invalid;
    LNode node;
    node.op = LOp::Assign;
    node.operands = {target, value};
    node.span = assign.span;
    return emit(std::move(node));
}

NodeId Builder::buildCompoundAssign(const frontend::CompoundAssign& assign) {
    if (assign.op == frontend::AssignOp::Plain) {
        // Plain compound assignment is exactly Assign: lower the place and
        // the value directly (the AST contract owns the children).
        const NodeId target = buildPlace(assign.target.get());
        if (failed_) return NodeId::Invalid;
        const NodeId value = buildExpr(assign.value.get());
        if (failed_) return NodeId::Invalid;
        LNode node;
        node.op = LOp::Assign;
        node.operands = {target, value};
        node.span = assign.span;
        return emit(std::move(node));
    }
    // place = place <op> value. The stored value re-reads the target; for
    // symbol places this repeats no address computation (see file comment).
    const NodeId target = buildPlace(assign.target.get());
    if (failed_) return NodeId::Invalid;
    const NodeId load = buildExpr(assign.target.get());
    if (failed_) return NodeId::Invalid;
    const NodeId rhs = buildExpr(assign.value.get());
    if (failed_) return NodeId::Invalid;

    frontend::BinaryOp binOp = frontend::BinaryOp::Add;
    switch (assign.op) {
        case frontend::AssignOp::Add: binOp = frontend::BinaryOp::Add; break;
        case frontend::AssignOp::Sub: binOp = frontend::BinaryOp::Sub; break;
        case frontend::AssignOp::Mul: binOp = frontend::BinaryOp::Mul; break;
        case frontend::AssignOp::Div: binOp = frontend::BinaryOp::Div; break;
        case frontend::AssignOp::Rem: binOp = frontend::BinaryOp::Rem; break;
        case frontend::AssignOp::BitAnd: binOp = frontend::BinaryOp::BitAnd; break;
        case frontend::AssignOp::BitOr: binOp = frontend::BinaryOp::BitOr; break;
        case frontend::AssignOp::BitXor: binOp = frontend::BinaryOp::BitXor; break;
        case frontend::AssignOp::Shl: binOp = frontend::BinaryOp::Shl; break;
        case frontend::AssignOp::Shr: binOp = frontend::BinaryOp::Shr; break;
        case frontend::AssignOp::Plain: break;  // handled above
    }

    TypeId resultType{};
    if (!typeOf(&assign, resultType)) {
        return NodeId::Invalid;
    }
    LNode binary;
    binary.op = LOp::Binary;
    binary.type = resultType;
    binary.intImm = static_cast<std::int64_t>(binOp);
    binary.operands = {load, rhs};
    binary.span = assign.span;
    const NodeId valueId = emit(std::move(binary));

    LNode node;
    node.op = LOp::Assign;
    node.operands = {target, valueId};
    node.span = assign.span;
    return emit(std::move(node));
}

NodeId Builder::buildCall(const frontend::Call& call) {
    const auto it = analysis_.resolvedCalls.find(&call);
    if (it == analysis_.resolvedCalls.end() || !ir::valid(it->second)) {
        // v0.3 (§16.10): an unresolved call whose callee expression is a
        // fn-ptr value is an INDIRECT call; anything else keeps the v0.2
        // unresolvable-call defect (same message, same failure).
        return buildIndirectCall(call);
    }
    const semantic::FuncInfo* info = functionInfo(it->second);
    if (info == nullptr) {
        fail(call.span, "resolved call target has no function record");
        return NodeId::Invalid;
    }
    // Callee identity is the resolved FunctionId (§29.10); the callee name
    // node itself produces no IR node. Arguments lower left-to-right.
    std::vector<NodeId> operands;
    for (const std::unique_ptr<AstNode>& arg : call.args) {
        operands.push_back(buildExpr(arg.get()));
        if (failed_) return NodeId::Invalid;
    }
    TypeId resultType{};
    if (!typeOf(&call, resultType)) {
        return NodeId::Invalid;
    }
    LNode node;
    node.op = LOp::Call;
    node.type = resultType;
    node.function = it->second;
    node.operands = std::move(operands);
    node.span = call.span;
    return wrapConversion(emit(std::move(node)), &call);
}

NodeId Builder::buildIndirectCall(const frontend::Call& call) {
    // v0.3 indirect call (§16.10; logical_ir.hpp Call contract): function
    // stays Invalid and operands are [callee value, arguments...] with the
    // callee value lowered first, preserving source left-to-right
    // evaluation order (§29.6). The discriminator is the callee
    // expression's checked fn-ptr type.
    const auto typeIt = analysis_.nodeTypes.find(call.callee.get());
    if (typeIt == analysis_.nodeTypes.end() || !ir::valid(typeIt->second) ||
        !types_.isFnPtr(typeIt->second)) {
        fail(call.span, "call was not resolved to a function");
        return NodeId::Invalid;
    }
    const NodeId calleeValue = buildExpr(call.callee.get());
    if (failed_) return NodeId::Invalid;
    std::vector<NodeId> operands;
    operands.push_back(calleeValue);
    for (const std::unique_ptr<AstNode>& arg : call.args) {
        operands.push_back(buildExpr(arg.get()));
        if (failed_) return NodeId::Invalid;
    }
    TypeId resultType{};
    if (!typeOf(&call, resultType)) {
        return NodeId::Invalid;
    }
    LNode node;
    node.op = LOp::Call;
    node.type = resultType;
    node.function = ir::FunctionId::Invalid;
    node.category = LValueCategory::Value;
    node.operands = std::move(operands);
    node.span = call.span;
    return wrapConversion(emit(std::move(node)), &call);
}

NodeId Builder::buildIndex(const frontend::Index& index) {
    const NodeId base = buildExpr(index.base.get());
    if (failed_) return NodeId::Invalid;
    const NodeId element = buildExpr(index.index.get());
    if (failed_) return NodeId::Invalid;
    TypeId type{};
    if (!preDecayType(&index, type)) {
        return NodeId::Invalid;
    }
    LNode node;
    node.op = LOp::Index;
    node.type = type;
    node.category = LValueCategory::Value;  // load of the element
    node.operands = {base, element};
    node.span = index.span;
    return wrapConversion(emit(std::move(node)), &index);
}

NodeId Builder::buildMember(const frontend::Member& member, bool placeContext) {
    // v0.2 `base.field` (§4.3). The base lowers in place context (§29.5):
    // the field is addressed through the base place. intImm carries the
    // member index; member identity resolves through the TypeTable.
    const NodeId base = buildPlace(member.base.get());
    if (failed_) return NodeId::Invalid;
    TypeId type{};
    if (!preDecayType(&member, type)) return NodeId::Invalid;
    const std::int64_t index =
        types_.memberIndex(at(nodes_, base).type, member.member);
    if (index < 0) {
        fail(member.memberSpan,
             "member '" + member.member + "' does not resolve on its base type");
        return NodeId::Invalid;
    }
    LNode node;
    node.op = LOp::Member;
    node.type = type;
    node.intImm = index;
    node.category = LValueCategory::Value;  // load of the member
    if (placeContext) {
        // Place-ness propagates from the base place (semantic analysis
        // recorded it on the Member node's category chain).
        const LNode& baseNode = at(nodes_, base);
        if (baseNode.category == LValueCategory::ReadOnlyPlace) {
            node.category = LValueCategory::ReadOnlyPlace;
        } else {
            node.category = LValueCategory::WritablePlace;
        }
    }
    node.operands = {base};
    node.span = member.span;
    return wrapConversion(emit(std::move(node)), &member);
}

NodeId Builder::buildUnary(const frontend::Unary& unary) {
    switch (unary.op) {
        case frontend::UnaryOp::Deref: {
            const NodeId pointer = buildExpr(unary.operand.get());
            if (failed_) return NodeId::Invalid;
            TypeId type{};
            if (!preDecayType(&unary, type)) return NodeId::Invalid;
            // v0.3 deref-of-fnptr is an identity (§16.10, recorded): a
            // function pointer cannot be dereferenced as an object (the
            // Function pointee is not an object type), and C-family `(*p)`
            // on a function pointer denotes the function itself. The
            // discriminator is the OPERAND node's type — the same key the
            // semantic rule uses (semantic.cpp UnaryOp::Deref tests the
            // operand). Testing the checked result type instead would also
            // collapse `*&p` (operand pointer-to-fn-ptr, result a fn-ptr
            // type), which is a real load and must keep its Deref node.
            // The dereference lowers to the operand value node itself,
            // which already carries the fn-ptr type, so an indirect call
            // can consume it as its callee target.
            if (types_.isFnPtr(at(nodes_, pointer).type)) {
                return wrapConversion(pointer, &unary);
            }
            LNode node;
            node.op = LOp::Deref;
            node.type = type;
            node.category = LValueCategory::Value;  // load through the pointer
            node.operands = {pointer};
            node.span = unary.span;
            return wrapConversion(emit(std::move(node)), &unary);
        }
        case frontend::UnaryOp::AddrOf: {
            // v0.3 `&f` on a function name (§16.10): when the operand Ident
            // (looking through parentheses) is recorded in functionValues,
            // the result is the function-pointer value — LOp::FnAddr with
            // function = the referenced FunctionId and type = the node's
            // checked fn-ptr type. An ordinary `&place` keeps the §29.5
            // place path below unchanged.
            const AstNode* valueOperand = unary.operand.get();
            while (valueOperand != nullptr && valueOperand->kind == AstKind::Paren) {
                valueOperand =
                    static_cast<const frontend::Paren*>(valueOperand)->inner.get();
            }
            if (valueOperand != nullptr && valueOperand->kind == AstKind::Ident) {
                const auto fv = analysis_.functionValues.find(valueOperand);
                if (fv != analysis_.functionValues.end() && ir::valid(fv->second)) {
                    TypeId type{};
                    if (!typeOf(&unary, type)) return NodeId::Invalid;
                    LNode node;
                    node.op = LOp::FnAddr;
                    node.function = fv->second;
                    node.type = type;
                    node.category = LValueCategory::Value;
                    node.span = unary.span;
                    return wrapConversion(emit(std::move(node)), &unary);
                }
            }
            // &place: the operand lowers in place context (§29.5).
            const NodeId place = buildPlace(unary.operand.get());
            if (failed_) return NodeId::Invalid;
            TypeId type{};
            if (!typeOf(&unary, type)) return NodeId::Invalid;
            LNode node;
            node.op = LOp::AddrOf;
            node.type = type;
            node.category = LValueCategory::Value;
            node.operands = {place};
            node.span = unary.span;
            return wrapConversion(emit(std::move(node)), &unary);
        }
        case frontend::UnaryOp::Neg:
        case frontend::UnaryOp::Not:
        case frontend::UnaryOp::BitNot: {
            const NodeId operand = buildExpr(unary.operand.get());
            if (failed_) return NodeId::Invalid;
            TypeId type{};
            if (!typeOf(&unary, type)) return NodeId::Invalid;
            LNode node;
            node.op = LOp::Unary;
            node.type = type;
            node.intImm = static_cast<std::int64_t>(unary.op);
            node.operands = {operand};
            node.span = unary.span;
            return wrapConversion(emit(std::move(node)), &unary);
        }
    }
    fail(unary.span, "unknown unary operator");
    return NodeId::Invalid;
}

NodeId Builder::buildBinary(const frontend::Binary& binary) {
    const NodeId lhs = buildExpr(binary.lhs.get());
    if (failed_) return NodeId::Invalid;
    const NodeId rhs = buildExpr(binary.rhs.get());
    if (failed_) return NodeId::Invalid;
    TypeId resultType{};
    if (!typeOf(&binary, resultType)) {
        return NodeId::Invalid;
    }

    LNode node;
    node.type = resultType;
    node.span = binary.span;
    if (binary.op == frontend::BinaryOp::And) {
        // Short-circuit is preserved as its own node (§3.4, §29.4).
        node.op = LOp::LogicalAnd;
    } else if (binary.op == frontend::BinaryOp::Or) {
        node.op = LOp::LogicalOr;
    } else {
        TypeId lhsType{};
        TypeId rhsType{};
        if (!typeOf(binary.lhs.get(), lhsType) || !typeOf(binary.rhs.get(), rhsType)) {
            return NodeId::Invalid;
        }
        const bool lhsPointer = types_.isPointer(lhsType);
        const bool rhsPointer = types_.isPointer(rhsType);
        const bool rhsIntegral = types_.isIntegral(rhsType);
        if ((binary.op == frontend::BinaryOp::Add || binary.op == frontend::BinaryOp::Sub) &&
            lhsPointer && rhsIntegral) {
            // Element-scaled pointer arithmetic (§4.4).
            node.op = LOp::PtrOffset;
        } else if (binary.op == frontend::BinaryOp::Sub && lhsPointer && rhsPointer) {
            // Pointer difference; result type is i64 (docs/decisions.md).
            node.op = LOp::PtrDiff;
        } else {
            node.op = LOp::Binary;
            node.intImm = static_cast<std::int64_t>(binary.op);
        }
    }
    node.operands = {lhs, rhs};
    return wrapConversion(emit(std::move(node)), &binary);
}

NodeId Builder::buildPlace(const AstNode* expr) {
    switch (expr->kind) {
        case AstKind::Paren:
            return buildPlace(static_cast<const frontend::Paren&>(*expr).inner.get());
        case AstKind::Ident: {
            const auto& ident = static_cast<const frontend::Ident&>(*expr);
            const auto it = analysis_.resolvedSymbols.find(&ident);
            if (it == analysis_.resolvedSymbols.end() || !ir::valid(it->second)) {
                fail(ident.span, "identifier reference was not resolved");
                return NodeId::Invalid;
            }
            const semantic::VarInfo* var = symbolInfo(it->second);
            if (var == nullptr) {
                fail(ident.span, "resolved symbol has no declaration record");
                return NodeId::Invalid;
            }
            TypeId type{};
            if (!typeOf(expr, type)) {
                return NodeId::Invalid;
            }
            LNode node;
            node.op = LOp::SymRead;
            node.type = type;
            node.symbol = it->second;
            node.category = var->isConst ? LValueCategory::ReadOnlyPlace
                                         : LValueCategory::WritablePlace;
            node.span = ident.span;
            return emit(std::move(node));
        }
        case AstKind::Unary: {
            const auto& unary = static_cast<const frontend::Unary&>(*expr);
            if (unary.op != frontend::UnaryOp::Deref) {
                fail(unary.span, "assignment target is not a place");
                return NodeId::Invalid;
            }
            const NodeId pointer = buildExpr(unary.operand.get());
            if (failed_) return NodeId::Invalid;
            TypeId type{};
            if (!typeOf(expr, type)) return NodeId::Invalid;
            const ir::TypeRecord& pointerRecord = types_.info(at(nodes_, pointer).type);
            const bool pointeeConst =
                pointerRecord.kind == ir::TypeKind::Pointer && pointerRecord.pointeeConst;
            LNode node;
            node.op = LOp::Deref;
            node.type = type;
            node.category = pointeeConst ? LValueCategory::ReadOnlyPlace
                                         : LValueCategory::WritablePlace;
            node.operands = {pointer};
            node.span = unary.span;
            return emit(std::move(node));
        }
        case AstKind::Index: {
            const auto& index = static_cast<const frontend::Index&>(*expr);
            const NodeId base = buildExpr(index.base.get());
            if (failed_) return NodeId::Invalid;
            const NodeId element = buildExpr(index.index.get());
            if (failed_) return NodeId::Invalid;
            TypeId type{};
            if (!typeOf(expr, type)) return NodeId::Invalid;
            const ir::TypeRecord& baseRecord = types_.info(at(nodes_, base).type);
            const bool pointeeConst =
                baseRecord.kind == ir::TypeKind::Pointer && baseRecord.pointeeConst;
            LNode node;
            node.op = LOp::Index;
            node.type = type;
            node.category = pointeeConst ? LValueCategory::ReadOnlyPlace
                                         : LValueCategory::WritablePlace;
            node.operands = {base, element};
            node.span = index.span;
            return emit(std::move(node));
        }
        case AstKind::Member:
            return buildMember(static_cast<const frontend::Member&>(*expr),
                               /*placeContext=*/true);
        default:
            fail(expr->span, "assignment target is not a place");
            return NodeId::Invalid;
    }
}

NodeId Builder::buildExpr(const AstNode* expr) {
    switch (expr->kind) {
        case AstKind::IntLit: {
            const auto& lit = static_cast<const frontend::IntLit&>(*expr);
            TypeId type{};
            if (!typeOf(expr, type)) return NodeId::Invalid;
            LNode node;
            node.op = LOp::LitInt;
            node.type = type;
            // intImm carries the two's-complement 64-bit pattern (consumers
            // and the dump read it through the node type).
            node.intImm = static_cast<std::int64_t>(lit.value);
            node.span = lit.span;
            return wrapConversion(emit(std::move(node)), expr);
        }
        case AstKind::FloatLit: {
            const auto& lit = static_cast<const frontend::FloatLit&>(*expr);
            TypeId type{};
            if (!typeOf(expr, type)) return NodeId::Invalid;
            LNode node;
            node.op = LOp::LitFloat;
            node.type = type;
            node.floatImm = lit.value;
            node.span = lit.span;
            return wrapConversion(emit(std::move(node)), expr);
        }
        case AstKind::BoolLit: {
            const auto& lit = static_cast<const frontend::BoolLit&>(*expr);
            TypeId type{};
            if (!typeOf(expr, type)) return NodeId::Invalid;
            LNode node;
            node.op = LOp::LitBool;
            node.type = type;
            node.intImm = lit.value ? 1 : 0;
            node.span = lit.span;
            return wrapConversion(emit(std::move(node)), expr);
        }
        case AstKind::NullLit: {
            TypeId type{};
            if (!typeOf(expr, type)) return NodeId::Invalid;
            LNode node;
            node.op = LOp::LitNull;
            node.type = type;
            node.span = expr->span;
            return wrapConversion(emit(std::move(node)), expr);
        }
        case AstKind::CharLit: {
            // v0.2: char literal is a u8 byte value (recorded typing
            // decision); it lowers as an integer literal.
            const auto& lit = static_cast<const frontend::CharLit&>(*expr);
            TypeId type{};
            if (!typeOf(expr, type)) return NodeId::Invalid;
            LNode node;
            node.op = LOp::LitInt;
            node.type = type;
            node.intImm = static_cast<std::int64_t>(lit.value);
            node.span = lit.span;
            return wrapConversion(emit(std::move(node)), expr);
        }
        case AstKind::StrLit: {
            // v0.2: the literal is the decay of a synthesized const global
            // (recorded decision): SymRead of the string global with the
            // array type, then the explicit ArrayToPointer conversion.
            const auto& lit = static_cast<const frontend::StrLit&>(*expr);
            const auto symIt = analysis_.stringSymbols.find(&lit);
            if (symIt == analysis_.stringSymbols.end() ||
                !ir::valid(symIt->second)) {
                fail(lit.span, "string literal has no synthesized symbol");
                return NodeId::Invalid;
            }
            const semantic::VarInfo* var = symbolInfo(symIt->second);
            if (var == nullptr || !ir::valid(var->type)) {
                fail(lit.span, "string-literal symbol has no declaration record");
                return NodeId::Invalid;
            }
            LNode node;
            node.op = LOp::SymRead;
            node.type = var->type;  // u8[len+1]; decay wraps as a Conv
            node.symbol = symIt->second;
            node.category = LValueCategory::Value;
            node.span = lit.span;
            return wrapConversion(emit(std::move(node)), expr);
        }
        case AstKind::Member:
            return buildMember(static_cast<const frontend::Member&>(*expr));
        case AstKind::Ident: {
            // Value use: the read of the symbol's current value (§29.5).
            const auto& ident = static_cast<const frontend::Ident&>(*expr);
            // v0.2: enumerator constants fold to typed literals (recorded
            // decision; §27.4 compile-time values are resolved by the
            // front end).
            if (analysis_.resolvedSymbols.find(expr) == analysis_.resolvedSymbols.end()) {
                // v0.3: a function-name Ident used as a value (recorded in
                // functionValues, §16.10) lowers to the function address
                // (LOp::FnAddr); this is the callee-value path of an
                // indirect call through a function value and the bare form
                // of `&f`.
                const auto fv = analysis_.functionValues.find(expr);
                if (fv != analysis_.functionValues.end() && ir::valid(fv->second)) {
                    TypeId type{};
                    if (!typeOf(expr, type)) return NodeId::Invalid;
                    LNode node;
                    node.op = LOp::FnAddr;
                    node.function = fv->second;
                    node.type = type;
                    node.category = LValueCategory::Value;
                    node.span = ident.span;
                    return wrapConversion(emit(std::move(node)), expr);
                }
                const auto enumIt = analysis_.enumConstants.find(ident.name);
                if (enumIt != analysis_.enumConstants.end()) {
                    LNode node;
                    node.op = LOp::LitInt;
                    node.type = enumIt->second.enumType;
                    node.intImm = enumIt->second.value;
                    node.category = LValueCategory::Value;
                    node.span = ident.span;
                    return wrapConversion(emit(std::move(node)), expr);
                }
            }
            const auto it = analysis_.resolvedSymbols.find(&ident);
            if (it == analysis_.resolvedSymbols.end() || !ir::valid(it->second)) {
                fail(ident.span, "identifier reference was not resolved");
                return NodeId::Invalid;
            }
            if (symbolInfo(it->second) == nullptr) {
                fail(ident.span, "resolved symbol has no declaration record");
                return NodeId::Invalid;
            }
            TypeId type{};
            if (!preDecayType(expr, type)) return NodeId::Invalid;
            LNode node;
            node.op = LOp::SymRead;
            node.type = type;
            node.symbol = it->second;
            node.category = LValueCategory::Value;
            node.span = ident.span;
            return wrapConversion(emit(std::move(node)), expr);
        }
        case AstKind::Paren: {
            const auto& paren = static_cast<const frontend::Paren&>(*expr);
            const NodeId inner = buildExpr(paren.inner.get());
            if (failed_) return NodeId::Invalid;
            return wrapConversion(inner, expr);
        }
        case AstKind::Unary:
            return buildUnary(static_cast<const frontend::Unary&>(*expr));
        case AstKind::Binary:
            return buildBinary(static_cast<const frontend::Binary&>(*expr));
        case AstKind::Call:
            return buildCall(static_cast<const frontend::Call&>(*expr));
        case AstKind::Index:
            return buildIndex(static_cast<const frontend::Index&>(*expr));
        case AstKind::CastAs: {
            const auto& cast = static_cast<const frontend::CastAs&>(*expr);
            const NodeId operand = buildExpr(cast.operand.get());
            if (failed_) return NodeId::Invalid;
            TypeId type{};
            if (!typeOf(expr, type)) return NodeId::Invalid;
            // The `as` node is itself the explicit conversion (§29.7); a
            // recorded conversion names its category.
            LNode node;
            node.op = LOp::CastAs;
            node.type = type;
            const auto it = analysis_.conversions.find(expr);
            if (it != analysis_.conversions.end() && knownConvKind(it->second.kind)) {
                node.convKind = it->second.kind;
            }
            node.operands = {operand};
            node.span = cast.span;
            return emit(std::move(node));
        }
        case AstKind::Assign:
            return buildAssign(static_cast<const frontend::Assign&>(*expr));
        case AstKind::CompoundAssign:
            return buildCompoundAssign(static_cast<const frontend::CompoundAssign&>(*expr));
        default:
            fail(expr->span, "expression kind is not representable in LogicalIR");
            return NodeId::Invalid;
    }
}

// ---------------------------------------------------------------------------
// Verifier (§28.5, §29.10, header contract). Collects ALL findings; never
// stops at the first. Findings are context-free data so verify() can return
// them as a reason string and verifyModule/verifyFunction can report each
// one through VerifierContext at severity Ice.
// ---------------------------------------------------------------------------
struct Finding {
    std::string owner;      // "module" or "function #<id>"
    std::string object;     // "#<id> <Op>" or "module"
    std::string invariant;  // failed invariant text
    source::SourceSpan span;
};

class Checker {
public:
    Checker(const LogicalModule& module, const semantic::AnalysisResult& analysis,
            const ir::TypeTable& types)
        : module_(module), analysis_(analysis), types_(types),
          visited_(module.nodes.size(), false) {
        for (const auto& [ast, var] : analysis_.declaredVars) {
            if (ir::valid(var.id)) {
                symbols_.emplace(raw(var.id), &var);
            }
            (void)ast;
        }
        for (const semantic::FuncInfo& info : analysis_.functions) {
            if (ir::valid(info.id)) {
                functions_.emplace(raw(info.id), &info);
            }
        }
    }

    // Module scope: root/structure, then the full walk, then unreachable
    // nodes, then duplicate declaration ids.
    void runModule();
    // Single-function scope (§28.5 verifyFunction semantics): the function
    // node and its reachable subgraph only.
    void runFunction(NodeId functionNode);

    [[nodiscard]] std::vector<Finding> take() { return std::move(findings_); }

private:
    void add(NodeId node, std::string_view invariant);
    void addModule(std::string_view object, std::string_view invariant);
    void checkNode(NodeId id);
    void walk(NodeId id, NodeId currentFunction, int loopDepth);

    [[nodiscard]] const semantic::VarInfo* symbolInfo(SymbolId id) const {
        const auto it = symbols_.find(raw(id));
        return it == symbols_.end() ? nullptr : it->second;
    }
    [[nodiscard]] const semantic::FuncInfo* functionInfo(FunctionId id) const {
        const auto it = functions_.find(raw(id));
        return it == functions_.end() ? nullptr : it->second;
    }
    [[nodiscard]] bool inRange(NodeId id) const {
        const std::uint32_t value = raw(id);
        return value >= 1 && value <= static_cast<std::uint32_t>(module_.nodes.size());
    }
    [[nodiscard]] std::string idText(NodeId id) const {
        return "#" + std::to_string(raw(id)) + " " + std::string(opName(at(module_, id).op));
    }
    [[nodiscard]] std::string ownerOf(NodeId currentFunction) const {
        if (!ir::valid(currentFunction)) {
            return "module";
        }
        return "function #" + std::to_string(raw(at(module_, currentFunction).function));
    }

    // Shared operand helpers used by the per-op checks.
    void checkOperandsExist(NodeId id);
    void checkValueOperand(NodeId id, std::size_t index, const char* what);
    void checkPlaceOperand(NodeId id, std::size_t index, const char* what);

    const LogicalModule& module_;
    const semantic::AnalysisResult& analysis_;
    const ir::TypeTable& types_;
    std::vector<bool> visited_;
    std::unordered_map<std::uint32_t, const semantic::VarInfo*> symbols_;
    std::unordered_map<std::uint32_t, const semantic::FuncInfo*> functions_;
    std::vector<Finding> findings_;
    NodeId currentFunction_{NodeId::Invalid};
};

void Checker::add(NodeId node, std::string_view invariant) {
    Finding finding;
    finding.owner = ownerOf(currentFunction_);
    finding.object = idText(node);
    finding.invariant = std::string(invariant);
    finding.span = at(module_, node).span;
    findings_.push_back(std::move(finding));
}

void Checker::addModule(std::string_view object, std::string_view invariant) {
    Finding finding;
    finding.owner = "module";
    finding.object = std::string(object);
    finding.invariant = std::string(invariant);
    findings_.push_back(std::move(finding));
}

void Checker::checkOperandsExist(NodeId id) {
    const LNode& node = at(module_, id);
    for (std::size_t i = 0; i < node.operands.size(); ++i) {
        const NodeId operand = node.operands[i];
        if (!inRange(operand)) {
            add(id, "operand #" + std::to_string(i + 1) + " is a stale NodeId");
            continue;
        }
        if (raw(operand) >= raw(id)) {
            add(id, "operand #" + std::to_string(i + 1) +
                        " is not defined before use in construction order");
        }
    }
}

void Checker::checkValueOperand(NodeId id, std::size_t index, const char* what) {
    const LNode& node = at(module_, id);
    if (index >= node.operands.size() || !inRange(node.operands[index])) {
        return;  // arity/staleness findings already emitted
    }
    const LNode& operand = at(module_, node.operands[index]);
    if (operand.category == LValueCategory::Value) {
        return;
    }
    add(id, std::string(what) + " must be a value, not a place");
}

void Checker::checkPlaceOperand(NodeId id, std::size_t index, const char* what) {
    const LNode& node = at(module_, id);
    if (index >= node.operands.size() || !inRange(node.operands[index])) {
        return;
    }
    const LNode& operand = at(module_, node.operands[index]);
    if (operand.category == LValueCategory::Value || !placeCapableOp(operand.op)) {
        add(id, std::string(what) + " must be a place");
    }
}

void Checker::checkNode(NodeId id) {
    const LNode& node = at(module_, id);

    if (!knownOp(node.op)) {
        // §29.10: LogicalIR contains no machine-level constructs; a foreign
        // opcode is exactly that.
        add(id, "unknown opcode: the node is not a LogicalIR operation");
        return;  // nothing else about this node is interpretable
    }
    if (!node.span.valid()) {
        add(id, "node has no source provenance (§27.3.6/§29.4)");
    }
    switch (node.category) {
        case LValueCategory::Value:
        case LValueCategory::WritablePlace:
        case LValueCategory::ReadOnlyPlace:
            break;
        default:
            add(id, "invalid value category");
            break;
    }
    if (typedOp(node.op) && !ir::valid(node.type)) {
        add(id, "typed node has no semantic type");
    }
    if (ir::valid(node.type) && !interned(types_, node.type)) {
        add(id, "node carries a stale or non-interned TypeId");
    }
    checkOperandsExist(id);

    const auto operand = [&](std::size_t i) -> const LNode* {
        if (i >= node.operands.size() || !inRange(node.operands[i])) {
            return nullptr;
        }
        return &at(module_, node.operands[i]);
    };

    switch (node.op) {
        case LOp::Module:
            break;  // structure checked at module level and in the walk
        case LOp::Function: {
            if (!ir::valid(node.function)) {
                add(id, "function node has no FunctionId");
                break;
            }
            const semantic::FuncInfo* info = functionInfo(node.function);
            if (info == nullptr) {
                add(id, "function id " + std::to_string(raw(node.function)) +
                            " does not resolve to a function (stale FunctionId)");
                break;
            }
            if (ir::valid(node.type) && node.type != info->returnType) {
                add(id, "function node type does not match the declared return type");
            }
            // Operands: parameters followed by an optional body block.
            bool sawBody = false;
            for (std::size_t i = 0; i < node.operands.size(); ++i) {
                const LNode* child = operand(i);
                if (child == nullptr) continue;
                if (child->op == LOp::Param) {
                    if (sawBody) {
                        add(id, "parameter operand appears after the function body");
                    }
                } else if (child->op == LOp::Block) {
                    sawBody = true;
                } else {
                    add(id, "function operand is neither a parameter nor the body block");
                }
            }
            break;
        }
        case LOp::Param: {
            if (!ir::valid(node.symbol)) {
                add(id, "parameter node has no SymbolId");
                break;
            }
            const semantic::VarInfo* var = symbolInfo(node.symbol);
            if (var == nullptr) {
                add(id, "symbol " + std::to_string(raw(node.symbol)) +
                            " does not resolve to a declaration (stale SymbolId)");
                break;
            }
            if (ir::valid(node.type) && node.type != var->type) {
                add(id, "parameter type does not match its declaration");
            }
            if (node.category == LValueCategory::Value) {
                add(id, "parameter must denote storage (place category)");
            }
            if (!node.operands.empty()) {
                add(id, "parameter must not have operands");
            }
            break;
        }
        case LOp::StructDecl:
        case LOp::UnionDecl:
        case LOp::EnumDecl: {
            // v0.2 composite declaration: type identity and provenance;
            // member identity lives in the TypeTable.
            if (!ir::valid(node.type)) {
                add(id, "composite declaration has no type identity");
                break;
            }
            const ir::TypeRecord& record = types_.info(node.type);
            bool matches = false;
            if (node.op == LOp::StructDecl) {
                matches = record.kind == ir::TypeKind::Struct;
            } else if (node.op == LOp::UnionDecl) {
                matches = record.kind == ir::TypeKind::Union;
            } else {
                matches = record.kind == ir::TypeKind::Enum;
            }
            if (!matches) {
                add(id, "composite declaration type kind does not match the node");
            }
            if (!node.operands.empty()) {
                add(id, "composite declaration must not have operands");
            }
            break;
        }
        case LOp::ExternFn: {
            if (!ir::valid(node.function)) {
                add(id, "extern declaration has no FunctionId");
                break;
            }
            const semantic::FuncInfo* info = functionInfo(node.function);
            if (info == nullptr) {
                add(id, "extern function id " + std::to_string(raw(node.function)) +
                            " does not resolve to a function (stale FunctionId)");
                break;
            }
            if (!info->isExtern) {
                add(id, "extern declaration names a non-extern function");
            }
            if (ir::valid(node.type) && node.type != info->returnType) {
                add(id, "extern declaration type does not match the return type");
            }
            if (!node.operands.empty()) {
                add(id, "extern declaration must not have operands");
            }
            break;
        }
        case LOp::DistinctDecl: {
            // v0.3 distinct declaration (§16.8): a valid distinct-kind
            // TypeId, no operands, module level only (module-level-ness is
            // recoverable from the walk position: currentFunction_ is set
            // only inside a Function subgraph).
            if (!ir::valid(node.type) || !types_.isDistinct(node.type)) {
                add(id, "distinct declaration type is not a distinct-kind TypeId");
                break;
            }
            if (!node.operands.empty()) {
                add(id, "distinct declaration must not have operands");
            }
            if (ir::valid(currentFunction_)) {
                add(id, "distinct declaration appears inside a function (module level only)");
            }
            break;
        }
        case LOp::VarDecl:
        case LOp::GlobalDecl: {
            if (!ir::valid(node.symbol)) {
                add(id, "declaration node has no SymbolId");
                break;
            }
            const semantic::VarInfo* var = symbolInfo(node.symbol);
            if (var == nullptr) {
                add(id, "symbol " + std::to_string(raw(node.symbol)) +
                            " does not resolve to a declaration (stale SymbolId)");
                break;
            }
            if (ir::valid(node.type) && node.type != var->type) {
                add(id, "declared type does not match its declaration record");
            }
            const LValueCategory expected = var->isConst
                                                ? LValueCategory::ReadOnlyPlace
                                                : LValueCategory::WritablePlace;
            if (node.category != expected) {
                add(id, "declaration category does not match binding constness");
            }
            if (node.operands.size() > 1) {
                add(id, "declaration has more than one initializer");
                break;
            }
            if (!node.operands.empty()) {
                checkValueOperand(id, 0, "initializer");
                const LNode* init = operand(0);
                if (init != nullptr && ir::valid(init->type) && ir::valid(node.type) &&
                    init->type != node.type) {
                    add(id, "initializer type does not match the declared type");
                }
            }
            // v0.2: string-literal globals carry their data in
            // module.stringData; the declared type must be u8[len+1].
            for (const auto& [dataSymbol, bytes] : module_.stringData) {
                if (dataSymbol == node.symbol) {
                    const ir::TypeRecord& record = types_.info(node.type);
                    if (record.kind != ir::TypeKind::Array ||
                        record.elem != types_.prim(ir::PrimKind::U8) ||
                        record.count != bytes.size() + 1) {
                        add(id, "string-literal global type does not match its data");
                    }
                    if (node.category != LValueCategory::ReadOnlyPlace) {
                        add(id, "string-literal global must be a read-only place");
                    }
                    break;
                }
            }
            break;
        }
        case LOp::Assign: {
            if (node.operands.size() != 2) {
                add(id, "assignment must have exactly a target place and a value");
                break;
            }
            const LNode* target = operand(0);
            if (target == nullptr) break;
            if (target->category == LValueCategory::Value || !placeCapableOp(target->op)) {
                add(id, "assignment target is not a place");
            } else if (target->category == LValueCategory::ReadOnlyPlace) {
                add(id, "assignment to a read-only place");
            }
            checkValueOperand(id, 1, "assigned value");
            const LNode* value = operand(1);
            if (target != nullptr && value != nullptr && ir::valid(target->type) &&
                ir::valid(value->type) && target->type != value->type) {
                add(id, "assignment value type does not match the place type");
            }
            break;
        }
        case LOp::ExprStmt: {
            if (node.operands.size() != 1) {
                add(id, "expression statement must have exactly one operand");
                break;
            }
            checkValueOperand(id, 0, "expression statement operand");
            break;
        }
        case LOp::If: {
            if (node.operands.size() < 2 || node.operands.size() > 3) {
                add(id, "if must have a condition, a then block, and an optional else block");
                break;
            }
            checkValueOperand(id, 0, "condition");
            const LNode* cond = operand(0);
            if (cond != nullptr && ir::valid(cond->type) && !types_.isBool(cond->type)) {
                add(id, "condition must be of type bool");
            }
            for (std::size_t i = 1; i < node.operands.size(); ++i) {
                const LNode* branch = operand(i);
                if (branch != nullptr && branch->op != LOp::Block) {
                    add(id, "if branch must be a Block");
                }
            }
            break;
        }
        case LOp::While: {
            if (node.operands.size() != 2) {
                add(id, "while must have a condition and a body block");
                break;
            }
            checkValueOperand(id, 0, "loop condition");
            const LNode* cond = operand(0);
            if (cond != nullptr && ir::valid(cond->type) && !types_.isBool(cond->type)) {
                add(id, "loop condition must be of type bool");
            }
            if (operand(1) != nullptr && operand(1)->op != LOp::Block) {
                add(id, "loop body must be a Block");
            }
            break;
        }
        case LOp::For: {
            if (node.operands.empty()) {
                add(id, "for must have a body block");
                break;
            }
            const LNode* body = operand(node.operands.size() - 1);
            if (body != nullptr && body->op != LOp::Block) {
                add(id, "for body must be a Block");
            }
            // Recover [init?][cond][step?] from the operands before the
            // body (builder order, see the builder's For case). Invariant:
            // the condition slot is always present (an explicit true
            // literal when the source omits the condition), so the step can
            // never be consumed as the condition.
            std::size_t i = 0;
            const std::size_t preBody = node.operands.size() - 1;
            if (preBody > 3) {
                add(id, "for has too many operands before the body");
                break;
            }
            if (i < preBody) {
                const LNode* first = operand(i);
                if (first != nullptr &&
                    (first->op == LOp::VarDecl || first->op == LOp::ExprStmt)) {
                    ++i;  // init
                }
            }
            if (i < preBody) {
                checkValueOperand(id, i, "for condition");
                const LNode* cond = operand(i);
                if (cond != nullptr && ir::valid(cond->type) && !types_.isBool(cond->type)) {
                    add(id, "for condition must be of type bool");
                }
                ++i;
            }
            if (i < preBody) {
                checkValueOperand(id, i, "for step");
                ++i;
            }
            if (i != preBody) {
                add(id, "for operand sequence is invalid");
            }
            break;
        }
        case LOp::Block: {
            for (std::size_t i = 0; i < node.operands.size(); ++i) {
                const LNode* child = operand(i);
                if (child != nullptr && !statementOp(child->op)) {
                    add(id, "block operand is not a statement");
                }
            }
            break;
        }
        case LOp::Return: {
            if (node.operands.size() > 1) {
                add(id, "return must have at most one value");
                break;
            }
            if (!node.operands.empty()) {
                checkValueOperand(id, 0, "return value");
            }
            break;  // result-type match needs the enclosing function (walk)
        }
        case LOp::Break:
        case LOp::Continue:
            if (!node.operands.empty()) {
                add(id, "break/continue must not have operands");
            }
            break;  // loop nesting checked in the walk
        case LOp::LitInt:
            // v0.2: enumerator constants fold to LitInt with their
            // nominal enum type (recorded decision).
            if (ir::valid(node.type) && !types_.isIntegral(node.type) &&
                !types_.isEnum(node.type)) {
                add(id, "integer literal must have an integral or enum type");
            }
            break;
        case LOp::LitFloat:
            if (ir::valid(node.type) && !types_.isFloat(node.type)) {
                add(id, "float literal must have a floating type");
            }
            break;
        case LOp::LitBool:
            if (ir::valid(node.type) && !types_.isBool(node.type)) {
                add(id, "bool literal must have type bool");
            }
            break;
        case LOp::LitNull:
            if (ir::valid(node.type) && !types_.isPointer(node.type)) {
                add(id, "null literal must have a pointer type");
            }
            break;
        case LOp::SymRead: {
            if (!ir::valid(node.symbol)) {
                add(id, "symbol reference has no SymbolId");
                break;
            }
            const semantic::VarInfo* var = symbolInfo(node.symbol);
            if (var == nullptr) {
                add(id, "symbol " + std::to_string(raw(node.symbol)) +
                            " does not resolve to a declaration (stale SymbolId)");
                break;
            }
            if (ir::valid(node.type) && node.type != var->type) {
                add(id, "symbol reference type does not match its declaration");
            }
            if (node.category != LValueCategory::Value) {
                const LValueCategory expected = var->isConst
                                                    ? LValueCategory::ReadOnlyPlace
                                                    : LValueCategory::WritablePlace;
                if (node.category != expected) {
                    add(id, "symbol place category does not match declaration constness");
                }
            }
            break;
        }
        case LOp::AddrOf: {
            if (node.operands.size() != 1) {
                add(id, "address-of must have exactly one operand");
                break;
            }
            checkPlaceOperand(id, 0, "address-of operand");
            const LNode* place = operand(0);
            if (place == nullptr) break;
            if (!ir::valid(node.type) || !types_.isPointer(node.type)) {
                add(id, "address-of type must be a pointer type");
                break;
            }
            const ir::TypeRecord& record = types_.info(node.type);
            if (record.pointee != place->type) {
                add(id, "address-of type must point to the operand's type");
            }
            const bool expectConst = place->category == LValueCategory::ReadOnlyPlace;
            if (record.pointeeConst != expectConst) {
                add(id, "address-of pointee constness must match the place category");
            }
            break;
        }
        case LOp::FnAddr: {
            // v0.3 function address (§16.10): the function field is the
            // whole value — no operands; the type is the fn-ptr value type;
            // the category is Value.
            if (!ir::valid(node.function)) {
                add(id, "function-address node has no FunctionId");
                break;
            }
            if (functionInfo(node.function) == nullptr) {
                add(id, "function id " + std::to_string(raw(node.function)) +
                            " does not resolve to a function (stale FunctionId)");
                break;
            }
            if (ir::valid(node.type) && !types_.isFnPtr(node.type)) {
                add(id, "function-address type is not a function-pointer type");
            }
            if (node.category != LValueCategory::Value) {
                add(id, "function-address must be a value");
            }
            if (!node.operands.empty()) {
                add(id, "function-address must not have operands");
            }
            break;
        }
        case LOp::Deref:
        case LOp::Index: {
            if (node.operands.size() != 2 && node.op == LOp::Index) {
                add(id, "index must have a base and an index operand");
                break;
            }
            if (node.operands.size() != 1 && node.op == LOp::Deref) {
                add(id, "dereference must have exactly one operand");
                break;
            }
            checkValueOperand(id, 0,
                              node.op == LOp::Deref ? "dereferenced pointer"
                                                    : "index base");
            const LNode* base = operand(0);
            if (base == nullptr) break;
            if (!ir::valid(base->type) || !types_.isPointer(base->type)) {
                add(id, node.op == LOp::Deref ? "dereference operand must be a pointer value"
                                              : "index base must be a pointer value");
                break;
            }
            const ir::TypeRecord& baseRecord = types_.info(base->type);
            // v0.3 (§16.10 recorded contract; type_table.hpp): a fn-ptr's
            // pointee "cannot be dereferenced as an object", so the base of
            // a Deref/Index must be a pointer to an OBJECT type. A fn-ptr
            // base must never appear (`(*p)` lowers to the identity, so a
            // Deref/Index node with one is invalid pass output or a
            // front-end defect), and a void pointee is `void*` (the front
            // end rejects both its dereference and its indexing).
            if (types_.isFnPtr(base->type)) {
                add(id, node.op == LOp::Deref
                            ? "dereference of a function pointer as an object (§16.10 identity lowering emits no Deref node)"
                            : "index of a function pointer as an object (its pointee is not an object type)");
            } else if (types_.isVoid(baseRecord.pointee)) {
                add(id, node.op == LOp::Deref
                            ? "dereference of 'void*' (its pointee is not an object type)"
                            : "index of 'void*' (its pointee is not an object type)");
            }
            if (ir::valid(node.type) && node.type != baseRecord.pointee) {
                add(id, node.op == LOp::Deref
                            ? "dereference type must be the pointee type"
                            : "index type must be the pointee type");
            }
            if (node.category != LValueCategory::Value) {
                const LValueCategory expected = baseRecord.pointeeConst
                                                    ? LValueCategory::ReadOnlyPlace
                                                    : LValueCategory::WritablePlace;
                if (node.category != expected) {
                    add(id, "place category does not match pointee constness");
                }
            }
            if (node.op == LOp::Index) {
                checkValueOperand(id, 1, "index operand");
                const LNode* index = operand(1);
                if (index != nullptr && ir::valid(index->type) &&
                    !types_.isIntegral(index->type)) {
                    add(id, "index operand must have an integral type");
                }
            }
            break;
        }
        case LOp::PtrOffset: {
            if (node.operands.size() != 2) {
                add(id, "pointer offset must have a base and an offset operand");
                break;
            }
            checkValueOperand(id, 0, "pointer offset base");
            checkValueOperand(id, 1, "pointer offset index");
            const LNode* base = operand(0);
            const LNode* index = operand(1);
            if (base != nullptr && (!ir::valid(base->type) || !types_.isPointer(base->type))) {
                add(id, "pointer offset base must be a pointer value");
            }
            if (index != nullptr && ir::valid(index->type) && !types_.isIntegral(index->type)) {
                add(id, "pointer offset index must be an integral value");
            }
            if (base != nullptr && ir::valid(node.type) && node.type != base->type) {
                add(id, "pointer offset type must equal the base pointer type");
            }
            break;
        }
        case LOp::PtrDiff: {
            if (node.operands.size() != 2) {
                add(id, "pointer difference must have two operands");
                break;
            }
            checkValueOperand(id, 0, "pointer difference base");
            checkValueOperand(id, 1, "pointer difference operand");
            for (std::size_t i = 0; i < 2; ++i) {
                const LNode* side = operand(i);
                if (side != nullptr && (!ir::valid(side->type) || !types_.isPointer(side->type))) {
                    add(id, "pointer difference requires pointer operands");
                }
            }
            if (ir::valid(node.type) &&
                node.type != types_.prim(ir::PrimKind::I64)) {
                add(id, "pointer difference type must be i64 (docs/decisions.md)");
            }
            break;
        }
        case LOp::Member: {
            // v0.2 `base.field`: operand[0] is a struct/union place,
            // intImm is the member index, type is the member type.
            if (node.operands.size() != 1) {
                add(id, "member access must have exactly one base operand");
                break;
            }
            const LNode* base = operand(0);
            if (base == nullptr) break;
            if (!ir::valid(base->type) ||
                (!types_.isStruct(base->type) && !types_.isUnion(base->type))) {
                add(id, "member access base must be a struct or union place");
                break;
            }
            const ir::TypeRecord& record = types_.info(base->type);
            if (node.intImm < 0 ||
                node.intImm >= static_cast<std::int64_t>(record.members.size())) {
                add(id, "member index is out of range for the base type");
                break;
            }
            if (ir::valid(node.type) &&
                node.type != record.members[static_cast<std::size_t>(node.intImm)]) {
                add(id, "member access type does not match the field type");
            }
            // Member is place-capable by construction (placeCapableOp), so
            // only the base place-ness needs checking here.
            if (node.category != LValueCategory::Value &&
                base->category == LValueCategory::Value) {
                add(id, "member place requires a place base");
            }
            break;
        }
        case LOp::Conv: {
            if (node.operands.size() != 1) {
                add(id, "conversion must have exactly one operand");
                break;
            }
            checkValueOperand(id, 0, "conversion operand");
            if (!knownConvKind(node.convKind)) {
                add(id, "conversion kind is not a defined ConvKind");
                break;
            }
            if (node.convKind == semantic::ConvKind::Identity) {
                add(id, "conversion node must not record an identity conversion");
            } else if (node.convKind == semantic::ConvKind::ArrayToPointer) {
                // v0.2 §4.4: array place decays to a pointer to its
                // element type.
                const LNode* array = operand(0);
                if (array != nullptr && ir::valid(array->type) &&
                    ir::valid(node.type)) {
                    const ir::TypeRecord& arrayRecord = types_.info(array->type);
                    const ir::TypeRecord& pointerRecord = types_.info(node.type);
                    if (arrayRecord.kind != ir::TypeKind::Array ||
                        pointerRecord.kind != ir::TypeKind::Pointer ||
                        pointerRecord.pointee != arrayRecord.elem ||
                        pointerRecord.pointeeConst) {
                        add(id, "array decay must produce a pointer to the element type");
                    }
                }
            }
            break;
        }
        case LOp::CastAs: {
            if (node.operands.size() != 1) {
                add(id, "cast must have exactly one operand");
                break;
            }
            checkValueOperand(id, 0, "cast operand");
            if (!knownConvKind(node.convKind)) {
                add(id, "conversion kind is not a defined ConvKind");
            }
            break;
        }
        case LOp::Unary: {
            if (node.operands.size() != 1) {
                add(id, "unary operation must have exactly one operand");
                break;
            }
            checkValueOperand(id, 0, "unary operand");
            if (node.intImm < static_cast<std::int64_t>(frontend::UnaryOp::Neg) ||
                node.intImm > static_cast<std::int64_t>(frontend::UnaryOp::BitNot)) {
                add(id, "unknown unary operator code");
            }
            const LNode* operandNode = operand(0);
            if (operandNode != nullptr && ir::valid(node.type) &&
                ir::valid(operandNode->type) && node.type != operandNode->type) {
                add(id, "unary result type must equal the operand type");
            }
            break;
        }
        case LOp::Binary: {
            if (node.operands.size() != 2) {
                add(id, "binary operation must have two operands");
                break;
            }
            checkValueOperand(id, 0, "binary left operand");
            checkValueOperand(id, 1, "binary right operand");
            if (node.intImm < static_cast<std::int64_t>(frontend::BinaryOp::Add) ||
                node.intImm > static_cast<std::int64_t>(frontend::BinaryOp::Ge)) {
                add(id, "unknown binary operator code");
                break;
            }
            const LNode* lhs = operand(0);
            const LNode* rhs = operand(1);
            if (lhs != nullptr && rhs != nullptr && ir::valid(lhs->type) &&
                ir::valid(rhs->type) && lhs->type != rhs->type) {
                add(id, "binary operands must have the same type");
                break;
            }
            const bool isComparison =
                node.intImm >= static_cast<std::int64_t>(frontend::BinaryOp::Eq);
            if (lhs != nullptr && ir::valid(node.type) && ir::valid(lhs->type)) {
                if (isComparison) {
                    if (!types_.isBool(node.type)) {
                        add(id, "comparison result must be of type bool");
                    }
                } else if (node.type != lhs->type) {
                    add(id, "arithmetic result type must equal the operand type");
                }
            }
            break;
        }
        case LOp::LogicalAnd:
        case LOp::LogicalOr: {
            if (node.operands.size() != 2) {
                add(id, "logical operation must have two operands");
                break;
            }
            checkValueOperand(id, 0, "logical left operand");
            checkValueOperand(id, 1, "logical right operand");
            for (std::size_t i = 0; i < 2; ++i) {
                const LNode* side = operand(i);
                if (side != nullptr && ir::valid(side->type) && !types_.isBool(side->type)) {
                    add(id, "logical operands must be of type bool");
                }
            }
            if (ir::valid(node.type) && !types_.isBool(node.type)) {
                add(id, "logical result must be of type bool");
            }
            break;
        }
        case LOp::Call: {
            if (!ir::valid(node.function)) {
                // v0.3 indirect call (§16.10; logical_ir.hpp Call contract):
                // operands[0] is the callee fn-ptr value and the signature
                // is derived from its type. Direct calls keep the v0.2
                // checks below unchanged.
                if (node.operands.empty()) {
                    add(id, "indirect call must carry its callee value as operand #1");
                    break;
                }
                const LNode* callee = operand(0);
                if (callee == nullptr) {
                    break;  // stale operand already reported
                }
                checkValueOperand(id, 0, "indirect call target");
                if (!ir::valid(callee->type) || !types_.isFnPtr(callee->type)) {
                    add(id, "indirect call target must have a function-pointer type");
                    break;
                }
                const std::vector<ir::TypeId> params =
                    types_.fnPtrParams(callee->type);
                if (node.operands.size() != params.size() + 1) {
                    add(id, "indirect call argument count " +
                                std::to_string(node.operands.size() - 1) +
                                " does not match the function-pointer signature (" +
                                std::to_string(params.size()) + " parameters)");
                    break;
                }
                for (std::size_t i = 1; i < node.operands.size(); ++i) {
                    checkValueOperand(id, i, "indirect call argument");
                    // Same per-argument type check as a direct call: the
                    // semantic layer's conversions are explicit Conv nodes,
                    // so an argument type equal to the fn-ptr parameter type
                    // is an invariant, not a re-derivation.
                    const LNode* arg = operand(i);
                    if (arg != nullptr && ir::valid(arg->type) &&
                        arg->type != params[i - 1]) {
                        add(id, "indirect call argument #" + std::to_string(i) +
                                    " type does not match the function-pointer parameter type");
                    }
                }
                if (ir::valid(node.type) &&
                    node.type != types_.fnPtrReturn(callee->type)) {
                    add(id, "indirect call result type does not match the "
                            "function-pointer return type");
                }
                break;
            }
            const semantic::FuncInfo* info = functionInfo(node.function);
            if (info == nullptr) {
                add(id, "call target " + std::to_string(raw(node.function)) +
                            " does not resolve to a function (stale FunctionId)");
                break;
            }
            if (ir::valid(node.type) && node.type != info->returnType) {
                add(id, "call result type does not match the function return type");
            }
            if (node.operands.size() != info->paramTypes.size()) {
                add(id, "call argument count " + std::to_string(node.operands.size()) +
                            " does not match the resolved function (" +
                            std::to_string(info->paramTypes.size()) + " parameters)");
                break;
            }
            for (std::size_t i = 0; i < node.operands.size(); ++i) {
                checkValueOperand(id, i, "call argument");
                const LNode* arg = operand(i);
                if (arg != nullptr && ir::valid(arg->type) &&
                    arg->type != info->paramTypes[i]) {
                    add(id, "call argument #" + std::to_string(i + 1) +
                                " type does not match the parameter type");
                }
            }
            break;
        }
    }
}

void Checker::walk(NodeId id, NodeId currentFunction, int loopDepth) {
    if (!inRange(id)) {
        return;
    }
    if (visited_[static_cast<std::size_t>(raw(id)) - 1]) {
        return;
    }
    visited_[static_cast<std::size_t>(raw(id)) - 1] = true;

    const NodeId savedFunction = currentFunction_;
    currentFunction_ = currentFunction;
    checkNode(id);
    currentFunction_ = savedFunction;

    const LNode& node = at(module_, id);
    if (node.op == LOp::Function) {
        currentFunction = id;  // operands of a function belong to it
    }
    for (std::size_t i = 0; i < node.operands.size(); ++i) {
        const NodeId child = node.operands[i];
        if (!inRange(child) || raw(child) >= raw(id)) {
            continue;  // already reported as stale / forward reference
        }
        // Loop nesting: only the loop body raises the depth (the condition
        // and step of a loop are not inside it for break/continue legality).
        int childLoopDepth = loopDepth;
        if (node.op == LOp::While || node.op == LOp::For) {
            const bool isBody = (node.op == LOp::While) ? (i == 1)
                                                        : (i + 1 == node.operands.size());
            if (isBody) {
                childLoopDepth = loopDepth + 1;
            }
        }
        walk(child, currentFunction, childLoopDepth);
    }

    // Context checks that need the walk position.
    const LNode& self = at(module_, id);
    if (self.op == LOp::Break && loopDepth == 0) {
        currentFunction_ = currentFunction;
        add(id, "break outside a loop");
        currentFunction_ = savedFunction;
    }
    if (self.op == LOp::Continue && loopDepth == 0) {
        currentFunction_ = currentFunction;
        add(id, "continue outside a loop");
        currentFunction_ = savedFunction;
    }
    if (self.op == LOp::Return) {
        currentFunction_ = currentFunction;
        if (!ir::valid(currentFunction)) {
            add(id, "return outside a function");
        } else {
            const LNode& function = at(module_, currentFunction);
            const semantic::FuncInfo* info = functionInfo(function.function);
            if (info != nullptr && !self.operands.empty() && inRange(self.operands[0])) {
                const LNode& value = at(module_, self.operands[0]);
                if (ir::valid(value.type) && value.type != info->returnType) {
                    add(id, "return value type does not match the function return type");
                }
            }
            if (info != nullptr && self.operands.empty() &&
                !types_.isVoid(info->returnType)) {
                add(id, "non-void function returns no value");
            }
            if (info != nullptr && !self.operands.empty() &&
                types_.isVoid(info->returnType)) {
                add(id, "void function returns a value");
            }
        }
        currentFunction_ = savedFunction;
    }
}

void Checker::runModule() {
    if (module_.nodes.empty()) {
        addModule("module", "module has no nodes");
        return;
    }
    if (!ir::valid(module_.root) || !inRange(module_.root)) {
        addModule("module", "module root NodeId is invalid or out of range");
        return;
    }
    if (at(module_, module_.root).op != LOp::Module) {
        addModule("module", "module root does not name a Module node");
        return;
    }
    for (std::size_t i = 0; i < module_.nodes.size(); ++i) {
        if (module_.nodes[i].op == LOp::Module &&
            static_cast<std::uint32_t>(i + 1) != raw(module_.root)) {
            addModule("module", "node #" + std::to_string(i + 1) +
                                    " is a second Module node");
        }
    }

    walk(module_.root, NodeId::Invalid, 0);

    // Nodes not reachable from the root are orphaned arena entries.
    const NodeId savedFunction = currentFunction_;
    currentFunction_ = NodeId::Invalid;
    for (std::size_t i = 0; i < module_.nodes.size(); ++i) {
        if (!visited_[i]) {
            addModule("module", "node #" + std::to_string(i + 1) +
                                    " is unreachable from the module root");
            checkNode(NodeId(static_cast<std::uint32_t>(i + 1)));
        }
    }
    currentFunction_ = savedFunction;

    // Duplicate declaration ids (std::map: deterministic iteration; the
    // verifier is a cold-path validation activity, so ordered-map cost is
    // acceptable here per IC23-PX §15.4 trade-off discipline).
    std::map<std::uint32_t, std::vector<std::uint32_t>> symbolUsers;
    std::map<std::uint32_t, std::vector<std::uint32_t>> functionUsers;
    for (std::size_t i = 0; i < module_.nodes.size(); ++i) {
        const LNode& node = module_.nodes[i];
        const std::uint32_t id = static_cast<std::uint32_t>(i + 1);
        if ((node.op == LOp::VarDecl || node.op == LOp::GlobalDecl || node.op == LOp::Param) &&
            ir::valid(node.symbol)) {
            symbolUsers[raw(node.symbol)].push_back(id);
        }
        if (node.op == LOp::Function && ir::valid(node.function)) {
            functionUsers[raw(node.function)].push_back(id);
        }
    }
    for (const auto& [symbol, users] : symbolUsers) {
        if (users.size() > 1) {
            std::string nodes;
            for (std::uint32_t user : users) {
                nodes += " #" + std::to_string(user);
            }
            addModule("module", "symbol " + std::to_string(symbol) +
                                    " is declared more than once (nodes" + nodes + ")");
        }
    }
    for (const auto& [function, users] : functionUsers) {
        if (users.size() > 1) {
            std::string nodes;
            for (std::uint32_t user : users) {
                nodes += " #" + std::to_string(user);
            }
            addModule("module", "function id " + std::to_string(function) +
                                    " is declared more than once (nodes" + nodes + ")");
        }
    }
}

void Checker::runFunction(NodeId functionNode) {
    if (!inRange(functionNode) || at(module_, functionNode).op != LOp::Function) {
        addModule("module", "verifyFunction target is not a Function node");
        return;
    }
    walk(functionNode, functionNode, 0);
}

std::string joinFindings(const std::vector<Finding>& findings) {
    std::string reason;
    for (std::size_t i = 0; i < findings.size(); ++i) {
        if (i != 0) {
            reason += '\n';
        }
        reason += findings[i].owner + ": " + findings[i].object + ": " +
                  findings[i].invariant;
    }
    return reason;
}

}  // namespace

std::unique_ptr<LogicalModule> buildLogicalIR(const frontend::TranslationUnit& unit,
                                              const semantic::AnalysisResult& analysis,
                                              ir::TypeTable& types,
                                              const source::SourceManager& sources,
                                              diag::DiagnosticEngine& diagnostics) {
    Builder builder(unit, analysis, types, sources, diagnostics);
    return builder.build();
}

std::string dump(const LogicalModule& module, const ir::TypeTable& types) {
    // Deterministic one-line-per-node form (§28.6). Field order is fixed;
    // fields absent for a node are omitted. The dump takes no SourceManager
    // (header contract), so spans render as raw file:offset:length numbers.
    std::string out;
    out.reserve(module.nodes.size() * 48);
    for (std::size_t i = 0; i < module.nodes.size(); ++i) {
        const LNode& node = module.nodes[i];
        out += '#';
        out += std::to_string(i + 1);
        out += ' ';
        if (node.op == LOp::FnAddr) {
            // v0.3 dump form: "FnAddr @f : fnptr-type". CamelCase matches
            // this stage's dump vocabulary (SymRead, VarDecl, ...).
            // The dump takes no AnalysisResult (header contract), so @f
            // renders the numeric FunctionId; the fn-ptr type renders
            // through TypeTable::toString.
            out += "FnAddr @";
            out += std::to_string(raw(node.function));
            out += " : ";
            out += types.toString(node.type);
            out += " span=";
            out += std::to_string(static_cast<std::uint32_t>(node.span.file));
            out += ':';
            out += std::to_string(node.span.offset);
            out += ':';
            out += std::to_string(node.span.length);
            out += '\n';
            continue;
        }
        if (node.op == LOp::Call && !ir::valid(node.function)) {
            // v0.3 dump form: indirect call marker "Call @<indirect>"
            // (CamelCase, matching the rest of this stage's dump
            // vocabulary; a direct call renders "Call").
            out += "Call @<indirect>";
        } else {
            out += opName(node.op);
        }
        if (ir::valid(node.type)) {
            out += " type=";
            out += types.toString(node.type);
        }
        if (node.category == LValueCategory::WritablePlace) {
            out += " cat=place";
        } else if (node.category == LValueCategory::ReadOnlyPlace) {
            out += " cat=roplace";
        }
        if (ir::valid(node.symbol)) {
            out += " sym=";
            out += std::to_string(raw(node.symbol));
        }
        if (ir::valid(node.function)) {
            out += " fn=";
            out += std::to_string(raw(node.function));
        }
        if (node.op == LOp::LitInt) {
            // intImm stores the two's-complement 64-bit pattern (see the
            // IntLit lowering); an unsigned node renders that pattern back
            // through uint64_t, so a u64 literal above INT64_MAX dumps its
            // true value (18446744073709551615, not -1).
            out += " imm=";
            if (ir::valid(node.type) && types.isIntegral(node.type) &&
                !types.isSigned(node.type)) {
                out += std::to_string(static_cast<std::uint64_t>(node.intImm));
            } else {
                out += std::to_string(node.intImm);
            }
        } else if (node.op == LOp::LitBool) {
            out += " imm=";
            out += std::to_string(node.intImm);
        } else if (node.op == LOp::LitFloat) {
            out += " fimm=";
            out += formatFloat(node.floatImm);
        } else if (node.op == LOp::Unary || node.op == LOp::Binary) {
            out += " imm=";
            out += (node.op == LOp::Unary) ? unaryOpName(node.intImm)
                                           : binaryOpName(node.intImm);
        } else if (node.op == LOp::Member) {
            out += " idx=";
            out += std::to_string(node.intImm);
        }
        if (node.op == LOp::Conv || node.op == LOp::CastAs) {
            out += " conv=";
            out += convKindName(node.convKind);
        }
        if (!node.operands.empty()) {
            out += " ops=";
            for (std::size_t j = 0; j < node.operands.size(); ++j) {
                if (j != 0) {
                    out += ',';
                }
                out += std::to_string(raw(node.operands[j]));
            }
        }
        out += " span=";
        out += std::to_string(static_cast<std::uint32_t>(node.span.file));
        out += ':';
        out += std::to_string(node.span.offset);
        out += ':';
        out += std::to_string(node.span.length);
        out += '\n';
    }
    // v0.2 string-literal data section: one line per synthesized global.
    for (const auto& [symbol, bytes] : module.stringData) {
        out += "str sym=";
        out += std::to_string(raw(symbol));
        out += " data=";
        out += frontend::debugEscapeBytes(bytes);
        out += '\n';
    }
    return out;
}

VerificationResult verify(const LogicalModule& module,
                          const semantic::AnalysisResult& analysis,
                          const ir::TypeTable& types) {
    Checker checker(module, analysis, types);
    checker.runModule();
    std::vector<Finding> findings = checker.take();
    if (findings.empty()) {
        return VerificationResult{true, ""};
    }
    return VerificationResult{false, joinFindings(findings)};
}

VerificationResult verifyPassTransition(const LogicalModule& input,
                                        const LogicalModule& output) {
    // §28.5 pass-transition check: the output is structurally sound (all
    // checks possible without the analysis and type tables) and every
    // function/global of the input survives into the output.
    std::vector<std::string> findings;

    if (output.nodes.empty()) {
        return VerificationResult{false, "module: output module has no nodes"};
    }
    if (!ir::valid(output.root) ||
        raw(output.root) > static_cast<std::uint32_t>(output.nodes.size())) {
        return VerificationResult{false, "module: output root is invalid"};
    }
    if (at(output, output.root).op != LOp::Module) {
        findings.push_back("module: output root does not name a Module node");
    }
    for (std::size_t i = 0; i < output.nodes.size(); ++i) {
        const LNode& node = output.nodes[i];
        const std::string where = "output node #" + std::to_string(i + 1) + " " +
                                  std::string(opName(node.op));
        if (!knownOp(node.op)) {
            findings.push_back(where + ": unknown opcode");
            continue;
        }
        if (!node.span.valid()) {
            findings.push_back(where + ": node has no source provenance");
        }
        for (std::size_t j = 0; j < node.operands.size(); ++j) {
            const NodeId operand = node.operands[j];
            if (raw(operand) < 1 ||
                raw(operand) > static_cast<std::uint32_t>(output.nodes.size())) {
                findings.push_back(where + ": operand #" + std::to_string(j + 1) +
                                   " is a stale NodeId");
            } else if (raw(operand) >= static_cast<std::uint32_t>(i + 1)) {
                findings.push_back(where + ": operand #" + std::to_string(j + 1) +
                                   " is not defined before use");
            }
        }
    }

    std::map<std::uint32_t, bool> outputFunctions;
    std::map<std::uint32_t, bool> outputGlobals;
    std::map<std::uint32_t, bool> outputDistincts;  // v0.3 distinct TypeIds
    for (const LNode& node : output.nodes) {
        if (node.op == LOp::Function && ir::valid(node.function)) {
            outputFunctions[raw(node.function)] = true;
        }
        if (node.op == LOp::GlobalDecl && ir::valid(node.symbol)) {
            outputGlobals[raw(node.symbol)] = true;
        }
        if (node.op == LOp::DistinctDecl && ir::valid(node.type)) {
            outputDistincts[static_cast<std::uint32_t>(node.type)] = true;
        }
    }
    for (const LNode& node : input.nodes) {
        if (node.op == LOp::Function && ir::valid(node.function) &&
            outputFunctions.find(raw(node.function)) == outputFunctions.end()) {
            findings.push_back("module: function " + std::to_string(raw(node.function)) +
                               " of the input has no node in the output");
        }
        if (node.op == LOp::GlobalDecl && ir::valid(node.symbol) &&
            outputGlobals.find(raw(node.symbol)) == outputGlobals.end()) {
            findings.push_back("module: global " + std::to_string(raw(node.symbol)) +
                               " of the input has no node in the output");
        }
        // v0.3: DistinctTypeDecl in the input must keep its DistinctDecl
        // node in the output; the correspondence key is the distinct
        // TypeId (the only identity the node carries).
        if (node.op == LOp::DistinctDecl && ir::valid(node.type) &&
            outputDistincts.find(static_cast<std::uint32_t>(node.type)) ==
                outputDistincts.end()) {
            findings.push_back("module: distinct type " +
                               std::to_string(static_cast<std::uint32_t>(node.type)) +
                               " of the input has no DistinctDecl node in the output");
        }
    }

    if (findings.empty()) {
        return VerificationResult{true, ""};
    }
    std::string reason;
    for (std::size_t i = 0; i < findings.size(); ++i) {
        if (i != 0) {
            reason += '\n';
        }
        reason += findings[i];
    }
    return VerificationResult{false, reason};
}

void verifyModule(const LogicalModule& module, const semantic::AnalysisResult& analysis,
                  const ir::TypeTable& types, const ir::VerifierContext& context) {
    Checker checker(module, analysis, types);
    checker.runModule();
    for (const Finding& finding : checker.take()) {
        context.fail(finding.owner, finding.object, finding.invariant, finding.span);
    }
}

void verifyFunction(const LogicalModule& module, NodeId functionNode,
                    const semantic::AnalysisResult& analysis, const ir::TypeTable& types,
                    const ir::VerifierContext& context) {
    Checker checker(module, analysis, types);
    checker.runFunction(functionNode);
    for (const Finding& finding : checker.take()) {
        context.fail(finding.owner, finding.object, finding.invariant, finding.span);
    }
}

}  // namespace infinity::ir::logical
