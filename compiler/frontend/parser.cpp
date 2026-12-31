// Recursive-descent parser for the v0.1 INFINITY subset.
// Contract basis: INFINITY Design Document v0.4 §3 (type-first declarations,
// LOCKED; postfix `*` pointer types, LOCKED; return-type-first functions and
// C-family control flow, PROPOSED — implemented as proposals per §0.1),
// §10.3, §24.1. Subset and grammar decisions: docs/decisions.md (binding).
// Operator precedence follows the C-family foundation (§3.1: "operator
// precedence are familiar"), standard levels for the subset's operators
// (the level constants below); `expr as type` binds between prefix unary and
// multiplicative operators. Grammar decisions are recorded in
// docs/decisions.md.
//
// Recovery: statement errors synchronize to the next `;`/`}`; declaration
// errors synchronize to the next declaration start. All failures are reported
// through the diagnostic engine (parser codes E2001-E2006); no exceptions.
//
// v0.3 additions (Design §16.8-§16.10 proposals, all recorded): `type N = T;`
// and `distinct type N = T;` declarations, bare NAMED type references
// (aliases, distinct types, generic instances) with `<...>` type arguments,
// function-pointer types `ret(*)(params)`, generic function/struct
// declarations `Name<T,...>`, and call-site explicit instantiation
// `Name<T,...>(args)`. A `>>` token closes two nested angle levels (split).
// `Name<...>` in expression position is resolved by token-index save/restore
// speculation with diagnostics suppressed for the whole speculative subtree
// (the engine exposes no state-restore API); a failed speculation restores
// the index exactly and the `<` parses as a comparison operator.
#include "compiler/frontend/parser.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace infinity::frontend {
namespace {

bool isPrimKeyword(TokenKind kind) noexcept {
    switch (kind) {
        case TokenKind::KwVoid:
        case TokenKind::KwBool:
        case TokenKind::KwI8:
        case TokenKind::KwI16:
        case TokenKind::KwI32:
        case TokenKind::KwI64:
        case TokenKind::KwU8:
        case TokenKind::KwU16:
        case TokenKind::KwU32:
        case TokenKind::KwU64:
        case TokenKind::KwF32:
        case TokenKind::KwF64:
        case TokenKind::KwSize:
        case TokenKind::KwUintptr:
            return true;
        default:
            return false;
    }
}

// Starts a declaration's type spec: `const T`, `auto`, a primitive, an
// elaborated composite reference (`struct N`, `union N`, `enum N`; v0.2),
// or — v0.3 — a bare Identifier naming an alias, distinct type, or generic
// instance (Design §16.8/§16.9; bare composite tags remain rejected).
// Statement position is the one ambiguous consumer (`UserID id;` vs
// `x = 1;`); parseStatement resolves it with lookahead, not this predicate.
bool isTypeStart(TokenKind kind) noexcept {
    return isPrimKeyword(kind) || kind == TokenKind::KwConst ||
           kind == TokenKind::KwAuto || kind == TokenKind::KwStruct ||
           kind == TokenKind::KwUnion || kind == TokenKind::KwEnum ||
           kind == TokenKind::Identifier;
}

bool isCompositeKeyword(TokenKind kind) noexcept {
    return kind == TokenKind::KwStruct || kind == TokenKind::KwUnion ||
           kind == TokenKind::KwEnum;
}

// Starts an expression in the v0.2 grammar.
bool isExprStart(TokenKind kind) noexcept {
    switch (kind) {
        case TokenKind::IntLit:
        case TokenKind::FloatLit:
        case TokenKind::True:
        case TokenKind::False:
        case TokenKind::Null:
        case TokenKind::StrLit:
        case TokenKind::CharLit:
        case TokenKind::Identifier:
        case TokenKind::LParen:
        case TokenKind::Minus:
        case TokenKind::Not:
        case TokenKind::Tilde:
        case TokenKind::Star:
        case TokenKind::Amp:
            return true;
        default:
            return false;
    }
}

ir::PrimKind primFromKeyword(TokenKind kind) noexcept {
    switch (kind) {
        case TokenKind::KwVoid: return ir::PrimKind::Void;
        case TokenKind::KwBool: return ir::PrimKind::Bool;
        case TokenKind::KwI8: return ir::PrimKind::I8;
        case TokenKind::KwI16: return ir::PrimKind::I16;
        case TokenKind::KwI32: return ir::PrimKind::I32;
        case TokenKind::KwI64: return ir::PrimKind::I64;
        case TokenKind::KwU8: return ir::PrimKind::U8;
        case TokenKind::KwU16: return ir::PrimKind::U16;
        case TokenKind::KwU32: return ir::PrimKind::U32;
        case TokenKind::KwU64: return ir::PrimKind::U64;
        case TokenKind::KwF32: return ir::PrimKind::F32;
        case TokenKind::KwF64: return ir::PrimKind::F64;
        case TokenKind::KwSize: return ir::PrimKind::Size;
        case TokenKind::KwUintptr: return ir::PrimKind::Uintptr;
        default: return ir::PrimKind::Void;
    }
}

// Deterministic token description for diagnostics. Uses the token's source
// text when available, otherwise a kind-based spelling.
std::string describeToken(const Token& token) {
    if (token.kind == TokenKind::Eof) {
        return "end of file";
    }
    if (token.kind == TokenKind::Unknown) {
        return "unknown token";
    }
    if (!token.text.empty()) {
        return "'" + std::string(token.text) + "'";
    }
    switch (token.kind) {
        case TokenKind::Identifier: return "identifier";
        case TokenKind::IntLit: return "integer literal";
        case TokenKind::FloatLit: return "float literal";
        case TokenKind::StrLit: return "string literal";
        case TokenKind::CharLit: return "char literal";
        case TokenKind::Dot: return "'.'";
        case TokenKind::True: return "'true'";
        case TokenKind::False: return "'false'";
        case TokenKind::Null: return "'null'";
        case TokenKind::LParen: return "'('";
        case TokenKind::RParen: return "')'";
        case TokenKind::LBrace: return "'{'";
        case TokenKind::RBrace: return "'}'";
        case TokenKind::LBracket: return "'['";
        case TokenKind::RBracket: return "']'";
        case TokenKind::Semicolon: return "';";
        case TokenKind::Comma: return "','";
        case TokenKind::Plus: return "'+'";
        case TokenKind::Minus: return "'-'";
        case TokenKind::Star: return "'*'";
        case TokenKind::Slash: return "'/'";
        case TokenKind::Percent: return "'%'";
        case TokenKind::Amp: return "'&'";
        case TokenKind::Pipe: return "'|'";
        case TokenKind::Caret: return "'^'";
        case TokenKind::Tilde: return "'~'";
        case TokenKind::Less: return "'<'";
        case TokenKind::Greater: return "'>'";
        case TokenKind::LessEq: return "'<='";
        case TokenKind::GreaterEq: return "'>='";
        case TokenKind::EqEq: return "'=='";
        case TokenKind::NotEq: return "'!='";
        case TokenKind::Assign: return "'='";
        case TokenKind::Not: return "'!'";
        case TokenKind::PlusAssign: return "'+='";
        case TokenKind::MinusAssign: return "'-='";
        case TokenKind::StarAssign: return "'*='";
        case TokenKind::SlashAssign: return "'/='";
        case TokenKind::PercentAssign: return "'%='";
        case TokenKind::AmpAssign: return "'&='";
        case TokenKind::PipeAssign: return "'|='";
        case TokenKind::CaretAssign: return "'^='";
        case TokenKind::ShlAssign: return "'<<='";
        case TokenKind::ShrAssign: return "'>>='";
        case TokenKind::Shl: return "'<<'";
        case TokenKind::Shr: return "'>>'";
        case TokenKind::AndAnd: return "'&&'";
        case TokenKind::OrOr: return "'||'";
        default: return "token";
    }
}

// Binary precedence levels (higher binds tighter), C-family order.
constexpr int kLevelMul = 10;   // * / %
constexpr int kLevelAdd = 9;    // + -
constexpr int kLevelShift = 8;  // << >>
constexpr int kLevelRel = 7;    // < <= > >=
constexpr int kLevelEq = 6;     // == !=
constexpr int kLevelBitAnd = 5; // &
constexpr int kLevelBitXor = 4; // ^
constexpr int kLevelBitOr = 3;  // |
constexpr int kLevelAnd = 2;    // &&
constexpr int kLevelOr = 1;     // ||

struct BinaryInfo {
    BinaryOp op;
    int level;
};

std::optional<BinaryInfo> binaryInfo(TokenKind kind) noexcept {
    switch (kind) {
        case TokenKind::Star: return BinaryInfo{BinaryOp::Mul, kLevelMul};
        case TokenKind::Slash: return BinaryInfo{BinaryOp::Div, kLevelMul};
        case TokenKind::Percent: return BinaryInfo{BinaryOp::Rem, kLevelMul};
        case TokenKind::Plus: return BinaryInfo{BinaryOp::Add, kLevelAdd};
        case TokenKind::Minus: return BinaryInfo{BinaryOp::Sub, kLevelAdd};
        case TokenKind::Shl: return BinaryInfo{BinaryOp::Shl, kLevelShift};
        case TokenKind::Shr: return BinaryInfo{BinaryOp::Shr, kLevelShift};
        case TokenKind::Less: return BinaryInfo{BinaryOp::Lt, kLevelRel};
        case TokenKind::LessEq: return BinaryInfo{BinaryOp::Le, kLevelRel};
        case TokenKind::Greater: return BinaryInfo{BinaryOp::Gt, kLevelRel};
        case TokenKind::GreaterEq: return BinaryInfo{BinaryOp::Ge, kLevelRel};
        case TokenKind::EqEq: return BinaryInfo{BinaryOp::Eq, kLevelEq};
        case TokenKind::NotEq: return BinaryInfo{BinaryOp::Ne, kLevelEq};
        case TokenKind::Amp: return BinaryInfo{BinaryOp::BitAnd, kLevelBitAnd};
        case TokenKind::Caret: return BinaryInfo{BinaryOp::BitXor, kLevelBitXor};
        case TokenKind::Pipe: return BinaryInfo{BinaryOp::BitOr, kLevelBitOr};
        case TokenKind::AndAnd: return BinaryInfo{BinaryOp::And, kLevelAnd};
        case TokenKind::OrOr: return BinaryInfo{BinaryOp::Or, kLevelOr};
        default: return std::nullopt;
    }
}

std::optional<UnaryOp> unaryInfo(TokenKind kind) noexcept {
    switch (kind) {
        case TokenKind::Minus: return UnaryOp::Neg;
        case TokenKind::Not: return UnaryOp::Not;
        case TokenKind::Tilde: return UnaryOp::BitNot;
        case TokenKind::Star: return UnaryOp::Deref;
        case TokenKind::Amp: return UnaryOp::AddrOf;
        default: return std::nullopt;
    }
}

std::optional<AssignOp> assignInfo(TokenKind kind) noexcept {
    switch (kind) {
        case TokenKind::Assign: return AssignOp::Plain;
        case TokenKind::PlusAssign: return AssignOp::Add;
        case TokenKind::MinusAssign: return AssignOp::Sub;
        case TokenKind::StarAssign: return AssignOp::Mul;
        case TokenKind::SlashAssign: return AssignOp::Div;
        case TokenKind::PercentAssign: return AssignOp::Rem;
        case TokenKind::AmpAssign: return AssignOp::BitAnd;
        case TokenKind::PipeAssign: return AssignOp::BitOr;
        case TokenKind::CaretAssign: return AssignOp::BitXor;
        case TokenKind::ShlAssign: return AssignOp::Shl;
        case TokenKind::ShrAssign: return AssignOp::Shr;
        default: return std::nullopt;
    }
}

source::SourceSpan joinSpans(const source::SourceSpan& a, const source::SourceSpan& b) noexcept {
    if (!a.valid()) {
        return b;
    }
    if (!b.valid()) {
        return a;
    }
    const std::uint32_t begin = a.offset < b.offset ? a.offset : b.offset;
    const std::uint32_t endA = a.offset + a.length;
    const std::uint32_t endB = b.offset + b.length;
    const std::uint32_t end = endA > endB ? endA : endB;
    return source::SourceSpan{a.file, begin, end - begin};
}

class Parser {
public:
    Parser(const std::vector<Token>& tokens, diag::DiagnosticEngine& diagnostics)
        : tokens_(tokens), diagnostics_(diagnostics) {
        // Spans are built against the file the tokens were produced from;
        // without this every constructed span carries an invalid file and the
        // IR verifiers correctly reject the missing provenance (§27.3.6).
        if (!tokens_.empty()) {
            file_ = tokens_.front().span.file;
        }
    }

    std::unique_ptr<TranslationUnit> parseTranslationUnit() {
        auto unit = std::make_unique<TranslationUnit>();
        if (tokens_.empty()) {
            return unit;
        }
        while (!peek().is(TokenKind::Eof)) {
            const std::size_t before = position_;
            // v0.2 top-level declarations: extern function declarations
            // and composite type declarations. A composite keyword is a
            // declaration only in `struct N {` form; otherwise it is the
            // elaborated type reference of an ordinary declaration.
            if (peek().is(TokenKind::KwExtern)) {
                std::unique_ptr<AstNode> externDecl = parseExternFnDecl();
                if (externDecl) {
                    unit->decls.push_back(std::move(externDecl));
                } else {
                    skipToDeclarationStart();
                }
                if (position_ == before && !peek().is(TokenKind::Eof)) {
                    advance();  // progress guarantee
                }
                continue;
            }
            // v0.3 (Design §16.8): `type N = T;` and `distinct type N = T;`
            // are top-level declarations only; `distinct` must be followed
            // by `type` (everything else is E2001).
            if (peek().is(TokenKind::KwType) || peek().is(TokenKind::KwDistinct)) {
                const bool isDistinct = peek().is(TokenKind::KwDistinct);
                const std::uint32_t declStart = peek().span.offset;
                if (isDistinct) {
                    advance();  // 'distinct'
                    if (!peek().is(TokenKind::KwType)) {
                        reportError(diag::DiagCode::ParserUnexpectedToken,
                                    "expected 'type' after 'distinct', found " +
                                        describeToken(peek()));
                        skipToDeclarationStart();
                        if (position_ == before && !peek().is(TokenKind::Eof)) {
                            advance();  // progress guarantee
                        }
                        continue;
                    }
                }
                std::unique_ptr<AstNode> namedTypeDecl =
                    parseNamedTypeDecl(isDistinct, declStart);
                if (namedTypeDecl) {
                    unit->decls.push_back(std::move(namedTypeDecl));
                } else {
                    skipToDeclarationStart();
                }
                if (position_ == before && !peek().is(TokenKind::Eof)) {
                    advance();  // progress guarantee
                }
                continue;
            }
            if (isCompositeKeyword(peek().kind) && recordDeclFollows()) {
                std::unique_ptr<AstNode> recordDecl =
                    peek().is(TokenKind::KwEnum) ? parseEnumDecl()
                                                 : parseRecordDecl();
                if (recordDecl) {
                    unit->decls.push_back(std::move(recordDecl));
                } else {
                    skipToDeclarationStart();
                }
                if (position_ == before && !peek().is(TokenKind::Eof)) {
                    advance();  // progress guarantee
                }
                continue;
            }
            if (!isTypeStart(peek().kind)) {
                reportError(diag::DiagCode::ParserExpectedDeclaration,
                            "expected a declaration, found " + describeToken(peek()));
                skipToDeclarationStart();
                if (position_ == before) {
                    advance();
                }
                continue;
            }
            const std::uint32_t startOffset = peek().span.offset;
            std::optional<AstTypeRef> type = parseTypeSpec(TypeMode::declaration());
            if (!type) {
                skipToDeclarationStart();
                continue;
            }
            if (!peek().is(TokenKind::Identifier)) {
                reportError(diag::DiagCode::ParserUnexpectedToken,
                            "expected an identifier after the type, found " +
                                describeToken(peek()));
                skipToDeclarationStart();
                continue;
            }
            const Token nameToken = peek();
            advance();
            // v0.3 (Design §16.9): generic parameters sit between a function
            // name and its parameter list; a global variable never has any.
            std::vector<std::string> genericParams;
            bool genericParamsBad = false;
            bool genericSplitClose = false;
            if (peek().is(TokenKind::Less)) {
                std::optional<std::vector<std::string>> params =
                    parseGenericParams(genericSplitClose);
                if (params) {
                    genericParams = std::move(*params);
                } else {
                    genericParamsBad = true;  // reported; caller synchronizes
                }
            }
            std::unique_ptr<AstNode> decl;
            if (genericSplitClose) {
                // `>>` closed the parameter list and one more level that does
                // not exist at declaration position: unbalanced source.
                reportError(diag::DiagCode::ParserUnexpectedToken,
                            "unbalanced '>>' closing the generic parameter list");
            } else if (genericParamsBad) {
                // already reported inside parseGenericParams
            } else if (peek().is(TokenKind::LParen)) {
                const source::SourceSpan parenOpen = peek().span;
                decl = parseFunction(std::move(*type), nameToken, startOffset,
                                      parenOpen, std::move(genericParams));
            } else if (genericParams.empty()) {
                decl = parseGlobalVar(std::move(*type), nameToken, startOffset);
            } else {
                reportError(diag::DiagCode::ParserUnexpectedToken,
                            "expected '(' after the generic parameter list, found " +
                                describeToken(peek()));
            }
            if (decl) {
                unit->decls.push_back(std::move(decl));
            } else {
                skipToDeclarationStart();
            }
            if (position_ == before && !peek().is(TokenKind::Eof)) {
                advance();  // progress guarantee
            }
        }
        unit->kind = AstKind::TranslationUnit;
        unit->span = spanFrom(tokens_.front().span.offset);
        return unit;
    }

private:
    // Where a type is being parsed governs which specifiers are legal.
    // Decisions: `auto` only appears on variable declarations (ledger:
    // inferred from initializer); `const` is a declaration-position
    // specifier, never a cast-target one; cast targets are plain
    // primitive-plus-pointers. v0.3: cast targets additionally admit bare
    // named references (`as AccountID`, Design §16.8 explicit conversions).
    struct TypeMode {
        bool allowAuto = true;
        bool allowConst = true;

        static TypeMode declaration() noexcept { return TypeMode{true, true}; }
        static TypeMode concrete() noexcept { return TypeMode{false, true}; }  // params, returns
        static TypeMode castTarget() noexcept { return TypeMode{false, false}; }
    };

    const Token& peek() const noexcept {
        if (position_ >= tokens_.size()) {
            return tokens_.back();
        }
        return tokens_[position_];
    }

    void advance() noexcept {
        if (position_ < tokens_.size()) {
            const Token& current = tokens_[position_];
            prevEnd_ = current.span.offset + current.span.length;
            if (position_ + 1 < tokens_.size()) {
                ++position_;
            } else {
                position_ = tokens_.size();  // stay on final Eof via peek()
            }
        }
    }

    bool accept(TokenKind kind) noexcept {
        if (peek().is(kind)) {
            advance();
            return true;
        }
        return false;
    }

    // Bounds-checked lookahead; the final Eof token saturates.
    const Token& peekAhead(std::size_t k) const noexcept {
        if (position_ + k < tokens_.size()) {
            return tokens_[position_ + k];
        }
        return tokens_.back();
    }

    // A composite keyword is a type DECLARATION when spelled
    // `struct|union|enum Name {`, or — v0.3, structs carry the generic
    // parameters — `struct Name<...> {` (two-token lookahead). Union and
    // enum have no generic form in the frozen v0.3 contract, so their `<`
    // reaches the '{' expectation and is diagnosed there.
    bool recordDeclFollows() const noexcept {
        return peekAhead(1).is(TokenKind::Identifier) &&
               (peekAhead(2).is(TokenKind::LBrace) ||
                peekAhead(2).is(TokenKind::Less));
    }

    source::SourceSpan spanFrom(std::uint32_t startOffset) const noexcept {
        const std::uint32_t end = prevEnd_ > startOffset ? prevEnd_ : startOffset;
        return source::SourceSpan{file_, startOffset, end - startOffset};
    }

    // All parser-side diagnostics funnel through these two functions, so a
    // speculative (backtracking) parse can silence every report below it by
    // raising suppressDiagnostics_ (the diagnostic engine has no
    // state-restore API; a failed speculative path must emit nothing).
    void reportError(diag::DiagCode code, const std::string& message) {
        if (suppressDiagnostics_) {
            return;
        }
        diagnostics_.report(diag::Severity::Error, code, peek().span, message);
    }

    // Reports at a specific span (for unclosed delimiters pointing at EOF).
    void reportAt(diag::DiagCode code, const source::SourceSpan& span,
                  const std::string& message, std::vector<diag::DiagnosticNote> notes = {}) {
        if (suppressDiagnostics_) {
            return;
        }
        diagnostics_.report(diag::Severity::Error, code, span, message, std::move(notes));
    }

    // `expected 'X', found 'Y'` — the generic syntax error (E2001).
    bool expect(TokenKind kind, const char* what) {
        if (accept(kind)) {
            return true;
        }
        reportError(diag::DiagCode::ParserUnexpectedToken,
                    std::string("expected ") + what + ", found " + describeToken(peek()));
        return false;
    }

    // Consumes a closing delimiter. At end of input this is an unclosed
    // delimiter (E2006) with a note at the opening token; a present but wrong
    // token stays E2001.
    bool expectClose(TokenKind close, char openSpelling, char closeSpelling,
                     const source::SourceSpan& openSpan) {
        if (accept(close)) {
            return true;
        }
        if (peek().is(TokenKind::Eof)) {
            std::string message = "unclosed '";
            message += openSpelling;
            message += "' (expected '";
            message += closeSpelling;
            message += "')";
            reportAt(diag::DiagCode::ParserUnclosedDelimiter, peek().span, message,
                     {{openSpan, "opened here"}});
            return false;
        }
        std::string message = "expected '";
        message += closeSpelling;
        message += "', found " + describeToken(peek());
        reportError(diag::DiagCode::ParserUnexpectedToken, message);
        return false;
    }

    // --- Synchronization -------------------------------------------------

    void skipToStatementBoundary() {
        while (!peek().is(TokenKind::Eof) && !peek().is(TokenKind::RBrace) &&
               !peek().is(TokenKind::Semicolon)) {
            advance();
        }
        if (peek().is(TokenKind::Semicolon)) {
            advance();
        }
    }

    void skipBalancedBraces() {
        unsigned depth = 0;
        while (!peek().is(TokenKind::Eof)) {
            if (peek().is(TokenKind::LBrace)) {
                ++depth;
            } else if (peek().is(TokenKind::RBrace)) {
                if (depth == 0) {
                    return;
                }
                --depth;
                if (depth == 0) {
                    advance();
                    return;
                }
            }
            advance();
        }
    }

    void skipToDeclarationStart() {
        while (!peek().is(TokenKind::Eof)) {
            if (peek().is(TokenKind::LBrace)) {
                skipBalancedBraces();
                continue;
            }
            // v0.3: `type`/`distinct type` declarations are declaration
            // starts — stopping at their keyword (not their Identifier name)
            // keeps a following alias declaration intact after an error.
            if (peek().is(TokenKind::KwType) || peek().is(TokenKind::KwDistinct)) {
                return;
            }
            if (isTypeStart(peek().kind)) {
                return;
            }
            advance();
        }
    }

    // --- Declarations -----------------------------------------------------

    // Parses one type reference. v0.3 additions (Design §16.8-§16.10,
    // proposals): a bare Identifier is a NAMED reference (alias, distinct
    // type, or generic instance name) optionally carrying `<...>` type
    // arguments; after the base and its postfix stars, `(*)` marks a
    // function-pointer type `ret(*)(params)`. `splitCloses` (nullable) is
    // used only by callers that are themselves inside a type-argument list:
    // it receives the count of ENCLOSING angle levels additionally closed by
    // a `>>` split inside this reference, which the enclosing list consumes
    // when it regains control. A leftover split at the outermost level is
    // unbalanced source and reported here.
    std::optional<AstTypeRef> parseTypeSpec(TypeMode mode, int* splitCloses = nullptr) {
        const std::uint32_t startOffset = peek().span.offset;
        bool leadingConst = false;
        if (peek().is(TokenKind::KwConst)) {
            if (!mode.allowConst) {
                reportError(diag::DiagCode::ParserExpectedType,
                            "expected a type, found 'const'");
                return std::nullopt;
            }
            leadingConst = true;
            advance();
        }
        AstTypeRef type;
        if (isPrimKeyword(peek().kind)) {
            type.prim = primFromKeyword(peek().kind);
            advance();
        } else if (isCompositeKeyword(peek().kind)) {
            // Elaborated composite reference (v0.2): `struct N` / `union N`
            // / `enum N`. Bare-name references are deferred with `type`
            // aliases (recorded decision).
            const char* keyword = peek().is(TokenKind::KwStruct) ? "struct"
                                : peek().is(TokenKind::KwUnion) ? "union"
                                                                : "enum";
            switch (peek().kind) {
                case TokenKind::KwStruct: type.compositeKind = CompositeRef::Struct; break;
                case TokenKind::KwUnion: type.compositeKind = CompositeRef::Union; break;
                default: type.compositeKind = CompositeRef::Enum; break;
            }
            advance();
            if (!peek().is(TokenKind::Identifier)) {
                reportError(diag::DiagCode::ParserExpectedType,
                            std::string("expected a type name after '") + keyword +
                                "', found " + describeToken(peek()));
                return std::nullopt;
            }
            type.isCompositeRef = true;
            type.compositeName = std::string(peek().text);
            advance();
            // v0.3: type arguments belong to NAMED references; on an
            // elaborated `struct N<...>` they are a diagnostic — generic
            // instances are spelled by name (`Box<i32>`), never through the
            // elaborated composite form.
            if (peek().is(TokenKind::Less)) {
                reportError(diag::DiagCode::ParserUnexpectedToken,
                            std::string("type arguments after '") + keyword +
                                " N' are not accepted; spell the generic instance by name");
                return std::nullopt;
            }
        } else if (peek().is(TokenKind::KwAuto) && mode.allowAuto) {
            type.isAuto = true;
            advance();
        } else if (peek().is(TokenKind::Identifier)) {
            // v0.3 bare NAMED reference (Design §16.8/§16.9): an alias, a
            // distinct type, or a generic instance name. Whether the name
            // resolves is semantic analysis' decision (E3001), not the
            // parser's; bare struct/union/enum tags still need the elaborated
            // form (recorded).
            type.isNamed = true;
            type.namedName = std::string(peek().text);
            advance();
            if (peek().is(TokenKind::Less)) {
                int pendingSplits = 0;
                std::optional<std::vector<AstTypeRef>> args =
                    parseTypeArgList(pendingSplits);
                if (!args) {
                    return std::nullopt;
                }
                type.typeArgs = std::move(*args);
                if (pendingSplits > 0) {
                    if (splitCloses != nullptr) {
                        // The split's second '>' closes the level enclosing
                        // this reference; hand the credit to the caller.
                        *splitCloses += pendingSplits;
                    } else {
                        reportError(diag::DiagCode::ParserUnexpectedToken,
                                    "unbalanced '>>' closing more type-argument "
                                    "levels than are open");
                        return std::nullopt;
                    }
                }
            }
        } else {
            reportError(diag::DiagCode::ParserExpectedType,
                        "expected a type, found " + describeToken(peek()));
            return std::nullopt;
        }
        while (peek().is(TokenKind::Star)) {
            advance();
            ++type.pointerDepth;
        }
        if (type.isAuto && type.pointerDepth > 0) {
            reportError(diag::DiagCode::ParserUnexpectedToken,
                        "unexpected '*' after 'auto'");
            return std::nullopt;
        }
        // v0.3 function-pointer type (Design §16.10): `ret stars (*) (params)`.
        // The base and the stars collected above stay on this reference as the
        // RETURN type carrier (pointerDepth counts the return's pointers; the
        // `(*)` itself adds none — the fn-ptr's own pointee-ness is isFnPtr,
        // so the outer depth stays as the return's depth). Leading `const`, a
        // further postfix `*` (pointer-to-fn-ptr), and a trailing `const` on
        // the fn-ptr form are all deferred v0.3 diagnostics.
        if (peek().is(TokenKind::LParen) && peekAhead(1).is(TokenKind::Star) &&
            peekAhead(2).is(TokenKind::RParen)) {
            if (leadingConst) {
                reportError(diag::DiagCode::ParserUnexpectedToken,
                            "const on a function-pointer type is not in v0.3 (deferred)");
                return std::nullopt;
            }
            advance();  // '('
            advance();  // '*'
            advance();  // ')'
            if (!peek().is(TokenKind::LParen)) {
                reportError(diag::DiagCode::ParserUnexpectedToken,
                            "expected '(' for the function-pointer parameters, found " +
                                describeToken(peek()));
                return std::nullopt;
            }
            const Token openParen = peek();
            advance();
            std::vector<AstTypeRef> params;
            if (!peek().is(TokenKind::RParen)) {
                while (true) {
                    std::optional<AstTypeRef> param = parseTypeSpec(TypeMode::concrete());
                    if (!param) {
                        return std::nullopt;
                    }
                    params.push_back(std::move(*param));
                    if (accept(TokenKind::Comma)) {
                        continue;
                    }
                    break;
                }
            }
            if (!expectClose(TokenKind::RParen, '(', ')', openParen.span)) {
                return std::nullopt;
            }
            type.isFnPtr = true;
            type.fnParamTypes = std::move(params);
            if (peek().is(TokenKind::Star)) {
                reportError(diag::DiagCode::ParserUnexpectedToken,
                            "a pointer to a function-pointer type is not in v0.3 (deferred)");
                return std::nullopt;
            }
            if (peek().is(TokenKind::KwConst)) {
                reportError(diag::DiagCode::ParserUnexpectedToken,
                            "const on a function-pointer type is not in v0.3 (deferred)");
                return std::nullopt;
            }
            // No trailing-const machinery below: const was rejected above, so
            // isConstPointer/isConst never apply to a fn-ptr form.
            type.span = spanFrom(startOffset);
            return type;
        }
        // Trailing `const` after the pointer stars marks a const binding
        // (`u8* const`, Design §3.2). Only spelled after at least one '*'.
        bool trailingConst = false;
        if (type.pointerDepth > 0 && peek().is(TokenKind::KwConst)) {
            trailingConst = true;
            advance();
        }
        // A leading `const` qualifies the pointee on pointer types
        // (`const u8*`, §3.2) and the binding on scalar types.
        type.isConstPointer = leadingConst && type.pointerDepth > 0;
        type.isConst = (leadingConst && type.pointerDepth == 0) || trailingConst;
        type.span = spanFrom(startOffset);
        return type;
    }

    // v0.3 type-argument list `<T1, ..., Tn>` after a named reference — or,
    // speculatively, after an identifier in call position. A `>>` closer
    // closes TWO nested levels (split): `splitCloses` reports how many
    // ENCLOSING levels the split additionally closed (0 or 1); the caller
    // chain consumes the credit when it regains control. Returns nullopt
    // only on a syntax error (reported unless diagnostics are suppressed
    // for speculation). Current token is '<'.
    std::optional<std::vector<AstTypeRef>> parseTypeArgList(int& splitCloses) {
        advance();  // '<'
        std::vector<AstTypeRef> args;
        while (true) {
            int nestedSplits = 0;
            std::optional<AstTypeRef> arg =
                parseTypeSpec(TypeMode::concrete(), &nestedSplits);
            if (!arg) {
                return std::nullopt;
            }
            args.push_back(std::move(*arg));
            if (nestedSplits > 0) {
                // The nested list's `>>` closed its own level and this one,
                // consuming one credit. Each level returns immediately after
                // its split, so nestedSplits is exactly 1 here; the
                // subtraction stays correct should deeper splits ever occur.
                splitCloses += nestedSplits - 1;
                return args;
            }
            if (accept(TokenKind::Comma)) {
                continue;
            }
            break;
        }
        if (accept(TokenKind::Greater)) {
            return args;
        }
        if (peek().is(TokenKind::Shr)) {
            advance();
            ++splitCloses;  // the split's second '>' closes the level above
            return args;
        }
        reportError(diag::DiagCode::ParserUnexpectedToken,
                    "expected ',' or '>' to close the type arguments, found " +
                        describeToken(peek()));
        return std::nullopt;
    }

    // v0.3 generic parameter list `<T, U, ...>` after a declaration name
    // (Design §16.9; identifier-only — `where` constraints are deferred).
    // Closes at '>'; a `>>` closer splits and additionally closes one
    // enclosing angle level. No valid v0.3 declaration nests a second angle
    // level around this list, so `splitClose` set on return is unbalanced
    // source and the caller reports it. Current token is '<'.
    std::optional<std::vector<std::string>> parseGenericParams(bool& splitClose) {
        advance();  // '<'
        std::vector<std::string> names;
        while (true) {
            if (!peek().is(TokenKind::Identifier)) {
                reportError(diag::DiagCode::ParserUnexpectedToken,
                            "expected a generic parameter name, found " +
                                describeToken(peek()));
                return std::nullopt;
            }
            names.push_back(std::string(peek().text));
            advance();
            if (accept(TokenKind::Comma)) {
                continue;
            }
            break;
        }
        if (accept(TokenKind::Greater)) {
            splitClose = false;
            return names;
        }
        if (peek().is(TokenKind::Shr)) {
            advance();
            splitClose = true;
            return names;
        }
        reportError(diag::DiagCode::ParserUnexpectedToken,
                    "expected ',' or '>' to close the generic parameter list, found " +
                        describeToken(peek()));
        return std::nullopt;
    }

    // v0.3 `type N = T;` / `distinct type N = T;` (Design §16.8 proposals):
    // transparent alias and nominal distinct declarations. Top-level only;
    // the trailing ';' is required. `distinct` was consumed by the caller,
    // which passed the declaration start offset; current token is 'type'.
    // The target may be any type reference including named/generic-instance
    // and function-pointer forms; `auto` is not a valid target.
    std::unique_ptr<AstNode> parseNamedTypeDecl(bool isDistinct, std::uint32_t startOffset) {
        advance();  // 'type'
        if (!peek().is(TokenKind::Identifier)) {
            reportError(diag::DiagCode::ParserExpectedType,
                        "expected a name after 'type', found " + describeToken(peek()));
            return nullptr;
        }
        const Token nameToken = peek();
        advance();
        if (!expect(TokenKind::Assign, "'=' in the type declaration")) {
            return nullptr;
        }
        std::optional<AstTypeRef> target = parseTypeSpec(TypeMode::concrete());
        if (!target) {
            return nullptr;
        }
        if (!expect(TokenKind::Semicolon, "';' after the type declaration")) {
            return nullptr;
        }
        if (isDistinct) {
            auto decl = std::make_unique<DistinctTypeDecl>();
            decl->kind = AstKind::DistinctTypeDecl;
            decl->name = std::string(nameToken.text);
            decl->nameSpan = nameToken.span;
            decl->target = std::move(*target);
            decl->span = spanFrom(startOffset);
            return decl;
        }
        auto decl = std::make_unique<TypeAliasDecl>();
        decl->kind = AstKind::TypeAliasDecl;
        decl->name = std::string(nameToken.text);
        decl->nameSpan = nameToken.span;
        decl->target = std::move(*target);
        decl->span = spanFrom(startOffset);
        return decl;
    }

    // Postfix array declarator suffixes: `[N][M]...`. v0.2: the extent must
    // be an integer literal (constants/expressions are not in the subset).
    std::optional<std::vector<std::uint64_t>> parseArrayDims() {
        std::vector<std::uint64_t> dims;
        while (peek().is(TokenKind::LBracket)) {
            const Token openBracket = peek();
            advance();
            if (!peek().is(TokenKind::IntLit)) {
                reportError(diag::DiagCode::ParserUnexpectedToken,
                            "expected an integer constant for the array size, found " +
                                describeToken(peek()));
                return std::nullopt;
            }
            dims.push_back(peek().intValue);
            advance();
            if (!expectClose(TokenKind::RBracket, '[', ']', openBracket.span)) {
                return std::nullopt;
            }
        }
        return dims;
    }

    // Parameter list through the closing ')'. Shared by function and extern
    // declarations. Array declarators on parameters are parsed and recorded;
    // the semantic layer rejects them (recorded v0.2 restriction).
    std::optional<std::vector<ParamDecl>> parseParamList(
        const source::SourceSpan& openParen) {
        std::vector<ParamDecl> params;
        if (!peek().is(TokenKind::RParen)) {
            while (true) {
                if (!isTypeStart(peek().kind)) {
                    reportError(diag::DiagCode::ParserExpectedType,
                                "expected a parameter type, found " + describeToken(peek()));
                    return std::nullopt;
                }
                const std::uint32_t paramStart = peek().span.offset;
                std::optional<AstTypeRef> paramType = parseTypeSpec(TypeMode::concrete());
                if (!paramType) {
                    return std::nullopt;
                }
                if (!peek().is(TokenKind::Identifier)) {
                    reportError(diag::DiagCode::ParserUnexpectedToken,
                                "expected a parameter name, found " + describeToken(peek()));
                    return std::nullopt;
                }
                const Token paramName = peek();
                advance();
                std::optional<std::vector<std::uint64_t>> dims = parseArrayDims();
                if (!dims) {
                    return std::nullopt;
                }
                ParamDecl param;
                param.kind = AstKind::ParamDecl;
                param.type = std::move(*paramType);
                param.name = std::string(paramName.text);
                param.nameSpan = paramName.span;
                param.arrayDims = std::move(*dims);
                param.span = spanFrom(paramStart);
                params.push_back(std::move(param));
                if (accept(TokenKind::Comma)) {
                    continue;
                }
                break;
            }
        }
        if (!peek().is(TokenKind::RParen)) {
            reportAt(diag::DiagCode::ParserUnexpectedToken, peek().span,
                     "expected ',' or ')', found " + describeToken(peek()),
                     {diag::DiagnosticNote{openParen, "matching '(' opened here"}});
            return std::nullopt;
        }
        advance();  // ')'
        return params;
    }

    // `extern "C" ret name(params);` — v0.2 supports the "C" convention
    // only (Design §21.1; recorded decision).
    std::unique_ptr<ExternFnDecl> parseExternFnDecl() {
        const std::uint32_t startOffset = peek().span.offset;
        advance();  // 'extern'
        if (!peek().is(TokenKind::StrLit) || peek().strValue != "C") {
            reportError(diag::DiagCode::ParserUnexpectedToken,
                        "expected \"C\" after 'extern', found " + describeToken(peek()));
            return nullptr;
        }
        advance();  // "C"
        if (!isTypeStart(peek().kind)) {
            reportError(diag::DiagCode::ParserExpectedType,
                        "expected a return type in the extern declaration, found " +
                            describeToken(peek()));
            return nullptr;
        }
        std::optional<AstTypeRef> returnType = parseTypeSpec(TypeMode::concrete());
        if (!returnType) {
            return nullptr;
        }
        if (!peek().is(TokenKind::Identifier)) {
            reportError(diag::DiagCode::ParserUnexpectedToken,
                        "expected a function name in the extern declaration, found " +
                            describeToken(peek()));
            return nullptr;
        }
        const Token nameToken = peek();
        advance();
        if (!peek().is(TokenKind::LParen)) {
            reportError(diag::DiagCode::ParserUnexpectedToken,
                        "expected '(' after the extern function name, found " +
                            describeToken(peek()));
            return nullptr;
        }
        const source::SourceSpan openParen = peek().span;
        advance();
        std::optional<std::vector<ParamDecl>> params = parseParamList(openParen);
        if (!params) {
            return nullptr;
        }
        if (!expect(TokenKind::Semicolon, "';' after the extern declaration")) {
            return nullptr;
        }
        auto decl = std::make_unique<ExternFnDecl>();
        decl->kind = AstKind::ExternFnDecl;
        decl->convention = "C";
        decl->returnType = std::move(*returnType);
        decl->name = std::string(nameToken.text);
        decl->nameSpan = nameToken.span;
        decl->params = std::move(*params);
        decl->span = spanFrom(startOffset);
        return decl;
    }

    // One struct/union field: `type name dims ;` (auto is not a field
    // type; `const` fields are parsed and rejected by the semantic layer).
    std::optional<FieldDecl> parseFieldDecl() {
        const std::uint32_t startOffset = peek().span.offset;
        if (!isTypeStart(peek().kind)) {
            reportError(diag::DiagCode::ParserExpectedType,
                        "expected a field type, found " + describeToken(peek()));
            return std::nullopt;
        }
        std::optional<AstTypeRef> type = parseTypeSpec(TypeMode::concrete());
        if (!type) {
            return std::nullopt;
        }
        if (!peek().is(TokenKind::Identifier)) {
            reportError(diag::DiagCode::ParserUnexpectedToken,
                        "expected a field name, found " + describeToken(peek()));
            return std::nullopt;
        }
        const Token nameToken = peek();
        advance();
        std::optional<std::vector<std::uint64_t>> dims = parseArrayDims();
        if (!dims) {
            return std::nullopt;
        }
        if (!expect(TokenKind::Semicolon, "';' after the field")) {
            return std::nullopt;
        }
        FieldDecl field;
        field.type = std::move(*type);
        field.name = std::string(nameToken.text);
        field.nameSpan = nameToken.span;
        field.arrayDims = std::move(*dims);
        field.span = spanFrom(startOffset);
        return field;
    }

    // `struct|union Name { fields };` — current token is the keyword.
    // Composite declarations are top-level only in v0.2 (recorded
    // decision; the statement grammar has no declaration form). v0.3:
    // `struct Name<T, ...> { fields };` — generic type parameters (frozen
    // contract gives genericParams to structs only; a union/enum `<` fails
    // at the '{' expectation below).
    std::unique_ptr<AstNode> parseRecordDecl() {
        const std::uint32_t startOffset = peek().span.offset;
        const bool isUnion = peek().is(TokenKind::KwUnion);
        const char* keyword = isUnion ? "union" : "struct";
        advance();
        if (!peek().is(TokenKind::Identifier)) {
            reportError(diag::DiagCode::ParserExpectedType,
                        std::string("expected a name after '") + keyword + "', found " +
                            describeToken(peek()));
            return nullptr;
        }
        const Token nameToken = peek();
        advance();
        std::vector<std::string> genericParams;
        if (!isUnion && peek().is(TokenKind::Less)) {
            bool splitClose = false;
            std::optional<std::vector<std::string>> params =
                parseGenericParams(splitClose);
            if (!params) {
                return nullptr;  // reported; caller synchronizes
            }
            if (splitClose) {
                reportError(diag::DiagCode::ParserUnexpectedToken,
                            "unbalanced '>>' closing the generic parameter list");
                return nullptr;
            }
            genericParams = std::move(*params);
        }
        if (!peek().is(TokenKind::LBrace)) {
            reportError(diag::DiagCode::ParserUnexpectedToken,
                        std::string("expected '{' to open the ") + keyword + " body, found " +
                            describeToken(peek()));
            return nullptr;
        }
        const Token openBrace = peek();
        advance();
        std::vector<FieldDecl> fields;
        while (true) {
            if (peek().is(TokenKind::RBrace)) {
                advance();
                break;
            }
            if (peek().is(TokenKind::Eof)) {
                reportAt(diag::DiagCode::ParserUnclosedDelimiter, peek().span,
                         "unclosed '{'", {{openBrace.span, "opened here"}});
                return nullptr;
            }
            const std::size_t before = position_;
            std::optional<FieldDecl> field = parseFieldDecl();
            if (field) {
                fields.push_back(std::move(*field));
            } else {
                skipToStatementBoundary();
            }
            if (position_ == before && !peek().is(TokenKind::RBrace) &&
                !peek().is(TokenKind::Eof)) {
                advance();  // progress guarantee
            }
        }
        if (!expect(TokenKind::Semicolon, "';' after the declaration")) {
            return nullptr;
        }
        if (isUnion) {
            auto decl = std::make_unique<UnionDecl>();
            decl->kind = AstKind::UnionDecl;
            decl->name = std::string(nameToken.text);
            decl->nameSpan = nameToken.span;
            decl->fields = std::move(fields);
            decl->span = spanFrom(startOffset);
            return decl;
        }
        auto decl = std::make_unique<StructDecl>();
        decl->kind = AstKind::StructDecl;
        decl->name = std::string(nameToken.text);
        decl->nameSpan = nameToken.span;
        decl->fields = std::move(fields);
        decl->genericParams = std::move(genericParams);
        decl->span = spanFrom(startOffset);
        return decl;
    }

    // `enum Name { A, B = 3, C };` — enumerators are bare names with an
    // optional explicit integer value; auto-numbering and duplicate
    // renumbering rules are semantic-layer decisions.
    std::unique_ptr<AstNode> parseEnumDecl() {
        const std::uint32_t startOffset = peek().span.offset;
        advance();  // 'enum'
        if (!peek().is(TokenKind::Identifier)) {
            reportError(diag::DiagCode::ParserExpectedType,
                        "expected a name after 'enum', found " + describeToken(peek()));
            return nullptr;
        }
        const Token nameToken = peek();
        advance();
        if (!peek().is(TokenKind::LBrace)) {
            reportError(diag::DiagCode::ParserUnexpectedToken,
                        "expected '{' to open the enum body, found " + describeToken(peek()));
            return nullptr;
        }
        const Token openBrace = peek();
        advance();
        std::vector<EnumeratorDecl> enumerators;
        while (true) {
            if (peek().is(TokenKind::RBrace)) {
                advance();
                break;
            }
            if (peek().is(TokenKind::Eof)) {
                reportAt(diag::DiagCode::ParserUnclosedDelimiter, peek().span,
                         "unclosed '{'", {{openBrace.span, "opened here"}});
                return nullptr;
            }
            if (!peek().is(TokenKind::Identifier)) {
                reportError(diag::DiagCode::ParserUnexpectedToken,
                            "expected an enumerator name, found " + describeToken(peek()));
                return nullptr;
            }
            EnumeratorDecl enumerator;
            enumerator.name = std::string(peek().text);
            enumerator.span = peek().span;
            advance();
            if (accept(TokenKind::Assign)) {
                if (!peek().is(TokenKind::IntLit)) {
                    reportError(diag::DiagCode::ParserUnexpectedToken,
                                "expected an integer literal after '=', found " +
                                    describeToken(peek()));
                    return nullptr;
                }
                enumerator.explicitValue = peek().intValue;
                advance();
            }
            enumerators.push_back(std::move(enumerator));
            if (accept(TokenKind::Comma)) {
                continue;
            }
            if (peek().is(TokenKind::RBrace)) {
                advance();
                break;
            }
            reportError(diag::DiagCode::ParserUnexpectedToken,
                        "expected ',' or '}' in the enum body, found " +
                            describeToken(peek()));
            return nullptr;
        }
        if (enumerators.empty()) {
            reportError(diag::DiagCode::ParserUnexpectedToken,
                        "an enum requires at least one enumerator");
            return nullptr;
        }
        if (!expect(TokenKind::Semicolon, "';' after the declaration")) {
            return nullptr;
        }
        auto decl = std::make_unique<EnumDecl>();
        decl->kind = AstKind::EnumDecl;
        decl->name = std::string(nameToken.text);
        decl->nameSpan = nameToken.span;
        decl->enumerators = std::move(enumerators);
        decl->span = spanFrom(startOffset);
        return decl;
    }

    // `ret name(params) { body }`; v0.3: `ret Name<T,...>(params) { body }`
    // (genericParams parsed by the caller, between the name and '(').
    std::unique_ptr<FunctionDecl> parseFunction(AstTypeRef returnType, const Token& nameToken,
                                                std::uint32_t startOffset,
                                                const source::SourceSpan& openParen,
                                                std::vector<std::string> genericParams) {
        auto function = std::make_unique<FunctionDecl>();
        function->returnType = std::move(returnType);
        function->name = std::string(nameToken.text);
        function->nameSpan = nameToken.span;
        function->genericParams = std::move(genericParams);
        advance();  // '(' — caller verified
        std::optional<std::vector<ParamDecl>> params = parseParamList(openParen);
        if (!params) {
            return nullptr;
        }
        function->params = std::move(*params);
        if (!peek().is(TokenKind::LBrace)) {
            reportError(diag::DiagCode::ParserUnexpectedToken,
                        "expected '{' to open the function body, found " +
                            describeToken(peek()));
            skipBalancedBraces();
            return nullptr;
        }
        std::unique_ptr<Block> body = parseBlock();
        function->kind = AstKind::FunctionDecl;
        function->body = std::move(body);
        function->span = spanFrom(startOffset);
        return function;
    }

    void skipToParenClose() {
        while (!peek().is(TokenKind::Eof) && !peek().is(TokenKind::RParen) &&
               !peek().is(TokenKind::LBrace)) {
            advance();
        }
        accept(TokenKind::RParen);
    }

    std::unique_ptr<GlobalVarDecl> parseGlobalVar(AstTypeRef type, const Token& nameToken,
                                                  std::uint32_t startOffset) {
        auto global = std::make_unique<GlobalVarDecl>();
        global->type = std::move(type);
        global->name = std::string(nameToken.text);
        global->nameSpan = nameToken.span;
        std::optional<std::vector<std::uint64_t>> dims = parseArrayDims();
        if (!dims) {
            skipToDeclarationStart();
            return nullptr;
        }
        global->arrayDims = std::move(*dims);
        if (accept(TokenKind::Assign)) {
            std::unique_ptr<AstNode> init = parseExpression();
            if (!init) {
                skipToStatementBoundary();
                return nullptr;
            }
            global->init = std::move(init);
        }
        if (!expect(TokenKind::Semicolon, "';'")) {
            skipToDeclarationStart();
            return nullptr;
        }
        global->kind = AstKind::GlobalVarDecl;
        global->span = spanFrom(startOffset);
        return global;
    }

    // --- Statements -------------------------------------------------------

    // Current token is '{'. Always returns a non-null Block: an unclosed '{'
    // at end of input reports E2006 (note at the opening brace) and keeps
    // the statements parsed so far.
    std::unique_ptr<Block> parseBlock() {
        const Token openBrace = peek();
        advance();
        auto block = std::make_unique<Block>();
        while (true) {
            if (peek().is(TokenKind::RBrace)) {
                advance();
                break;
            }
            if (peek().is(TokenKind::Eof)) {
                reportAt(diag::DiagCode::ParserUnclosedDelimiter, peek().span,
                         "unclosed '{'", {{openBrace.span, "opened here"}});
                break;
            }
            const std::size_t before = position_;
            std::unique_ptr<AstNode> statement = parseStatement();
            if (statement) {
                block->statements.push_back(std::move(statement));
            } else {
                skipToStatementBoundary();
            }
            if (position_ == before && !peek().is(TokenKind::Eof) &&
                !peek().is(TokenKind::RBrace)) {
                advance();  // progress guarantee
            }
        }
        block->kind = AstKind::Block;
        block->span = spanFrom(openBrace.span.offset);
        return block;
    }

    std::unique_ptr<AstNode> parseStatement() {
        const TokenKind kind = peek().kind;
        switch (kind) {
            case TokenKind::LBrace: {
                return parseBlock();
            }
            case TokenKind::KwIf:
                return parseIfStatement();
            case TokenKind::KwWhile:
                return parseWhileStatement();
            case TokenKind::KwFor:
                return parseForStatement();
            case TokenKind::KwReturn: {
                const std::uint32_t startOffset = peek().span.offset;
                advance();
                auto statement = std::make_unique<Return>();
                if (!peek().is(TokenKind::Semicolon)) {
                    std::unique_ptr<AstNode> value = parseExpression();
                    if (!value) {
                        return nullptr;  // reported; caller synchronizes
                    }
                    statement->value = std::move(value);
                }
                if (!expect(TokenKind::Semicolon, "';' after 'return'")) {
                    return nullptr;
                }
                statement->kind = AstKind::Return;
                statement->span = spanFrom(startOffset);
                return statement;
            }
            case TokenKind::KwBreak:
            case TokenKind::KwContinue: {
                const bool isBreak = kind == TokenKind::KwBreak;
                const std::uint32_t startOffset = peek().span.offset;
                advance();
                if (!expect(TokenKind::Semicolon, isBreak ? "';' after 'break'"
                                                          : "';' after 'continue'")) {
                    return nullptr;
                }
                // Break/Continue carry no payload; the ternary needs one
                // common type, so both arms upcast to AstNode*.
                std::unique_ptr<AstNode> statement{
                    isBreak ? static_cast<AstNode*>(new Break())
                            : static_cast<AstNode*>(new Continue())};
                statement->kind = isBreak ? AstKind::Break : AstKind::Continue;
                statement->span = spanFrom(startOffset);
                return statement;
            }
            default:
                break;
        }
        // v0.3: an Identifier statement start is ambiguous between a
        // declaration whose type is a bare named reference (`UserID id;`,
        // `Box<i32> b;`) and an expression statement (`x = 1;`, `f();`,
        // `a < b;`). `KwType`/`KwDistinct`/composite declarations inside a
        // body still fall through to the statement diagnostic (top-level
        // only, recorded). Two-token lookahead settles the unambiguous
        // cases; `Ident <` needs a silent speculative type parse that must
        // end at the declared name (C++-style ambiguity, resolved toward the
        // declaration when both parses exist).
        const bool namedDecl = kind == TokenKind::Identifier && namedVarDeclFollows();
        if ((isTypeStart(kind) && kind != TokenKind::Identifier) || namedDecl) {
            std::unique_ptr<VarDecl> var = parseVarDecl();
            if (!var) {
                return nullptr;
            }
            if (!expect(TokenKind::Semicolon, "';'")) {
                return var;  // error reported; declaration recovered
            }
            var->span = spanFrom(var->span.offset);
            return var;
        }
        if (isExprStart(kind)) {
            const std::uint32_t startOffset = peek().span.offset;
            std::unique_ptr<AstNode> expr = parseExpression();
            if (!expr) {
                return nullptr;
            }
            if (!expect(TokenKind::Semicolon, "';'")) {
                return nullptr;
            }
            auto statement = std::make_unique<ExprStmt>();
            statement->kind = AstKind::ExprStmt;
            statement->expr = std::move(expr);
            statement->span = spanFrom(startOffset);
            return statement;
        }
        reportError(diag::DiagCode::ParserExpectedStatement,
                    "expected a statement, found " + describeToken(peek()));
        return nullptr;
    }

    // Whether the statement's leading Identifier opens a declaration whose
    // type is a bare named reference. `Ident Ident` is one unambiguously;
    // `Ident <` is speculative (`Box<i32> b;` vs `a < b;` / `a<b>(c);`): a
    // silent type parse must succeed AND leave the declared name as the
    // next token. The speculation restores the token index exactly in both
    // outcomes — parseVarDecl re-parses with live diagnostics — and reports
    // nothing (suppressed subtree; failed path emits zero diagnostics).
    bool namedVarDeclFollows() {
        if (peekAhead(1).is(TokenKind::Identifier)) {
            return true;
        }
        if (!peekAhead(1).is(TokenKind::Less)) {
            return false;  // `x = ...`, `f(...)`, `p.x`, `a[i]` — expression
        }
        const std::size_t savedPosition = position_;
        const std::uint32_t savedPrevEnd = prevEnd_;
        const bool savedSuppress = suppressDiagnostics_;
        suppressDiagnostics_ = true;
        const std::optional<AstTypeRef> type = parseTypeSpec(TypeMode::declaration());
        const bool isDeclaration =
            type.has_value() && peek().is(TokenKind::Identifier);
        suppressDiagnostics_ = savedSuppress;
        position_ = savedPosition;
        prevEnd_ = savedPrevEnd;
        return isDeclaration;
    }

    // Type spec through optional initializer; no trailing ';' (callers own it).
    std::unique_ptr<VarDecl> parseVarDecl() {
        const std::uint32_t startOffset = peek().span.offset;
        std::optional<AstTypeRef> type = parseTypeSpec(TypeMode::declaration());
        if (!type) {
            return nullptr;
        }
        if (!peek().is(TokenKind::Identifier)) {
            reportError(diag::DiagCode::ParserUnexpectedToken,
                        "expected an identifier after the type, found " +
                            describeToken(peek()));
            return nullptr;
        }
        const Token nameToken = peek();
        advance();
        auto var = std::make_unique<VarDecl>();
        var->type = std::move(*type);
        var->name = std::string(nameToken.text);
        var->nameSpan = nameToken.span;
        std::optional<std::vector<std::uint64_t>> dims = parseArrayDims();
        if (!dims) {
            return nullptr;  // reported; caller synchronizes
        }
        var->arrayDims = std::move(*dims);
        if (accept(TokenKind::Assign)) {
            std::unique_ptr<AstNode> init = parseExpression();
            if (!init) {
                return nullptr;  // reported; caller synchronizes
            }
            var->init = std::move(init);
        }
        var->kind = AstKind::VarDecl;
        var->span = spanFrom(startOffset);
        return var;
    }

    std::unique_ptr<AstNode> parseIfStatement() {
        const std::uint32_t startOffset = peek().span.offset;
        const Token ifToken = peek();
        advance();  // 'if'
        if (!accept(TokenKind::LParen)) {
            reportError(diag::DiagCode::ParserUnexpectedToken,
                        "expected '(' after 'if', found " + describeToken(peek()));
            if (!isExprStart(peek().kind)) {
                return nullptr;
            }
        }
        const source::SourceSpan openSpan = ifToken.span;
        std::unique_ptr<AstNode> condition = parseExpression();
        if (!condition) {
            return nullptr;
        }
        if (!expectClose(TokenKind::RParen, '(', ')', openSpan)) {
            return nullptr;
        }
        if (!peek().is(TokenKind::LBrace)) {
            reportError(diag::DiagCode::ParserUnexpectedToken,
                        "expected '{' for the 'if' body, found " + describeToken(peek()));
            return nullptr;
        }
        std::unique_ptr<Block> thenBranch = parseBlock();
        auto statement = std::make_unique<If>();
        statement->condition = std::move(condition);
        statement->thenBranch = std::move(thenBranch);
        if (accept(TokenKind::KwElse)) {
            if (peek().is(TokenKind::KwIf)) {
                // `else if` chains attach the nested If directly (a
                // synthetic Block wrapper would have no source span).
                statement->elseBranch = parseIfStatement();
            } else if (peek().is(TokenKind::LBrace)) {
                statement->elseBranch = parseBlock();
            } else {
                reportError(diag::DiagCode::ParserUnexpectedToken,
                            "expected '{' or 'if' after 'else', found " +
                                describeToken(peek()));
                skipToStatementBoundary();
            }
        }
        statement->kind = AstKind::If;
        statement->span = spanFrom(startOffset);
        return statement;
    }

    std::unique_ptr<AstNode> parseWhileStatement() {
        const std::uint32_t startOffset = peek().span.offset;
        const Token whileToken = peek();
        advance();  // 'while'
        if (!accept(TokenKind::LParen)) {
            reportError(diag::DiagCode::ParserUnexpectedToken,
                        "expected '(' after 'while', found " + describeToken(peek()));
            if (!isExprStart(peek().kind)) {
                return nullptr;
            }
        }
        std::unique_ptr<AstNode> condition = parseExpression();
        if (!condition) {
            return nullptr;
        }
        if (!expectClose(TokenKind::RParen, '(', ')', whileToken.span)) {
            return nullptr;
        }
        if (!peek().is(TokenKind::LBrace)) {
            reportError(diag::DiagCode::ParserUnexpectedToken,
                        "expected '{' for the 'while' body, found " + describeToken(peek()));
            return nullptr;
        }
        std::unique_ptr<Block> body = parseBlock();
        auto statement = std::make_unique<While>();
        statement->condition = std::move(condition);
        statement->body = std::move(body);
        statement->kind = AstKind::While;
        statement->span = spanFrom(startOffset);
        return statement;
    }

    std::unique_ptr<AstNode> parseForStatement() {
        const std::uint32_t startOffset = peek().span.offset;
        const Token forToken = peek();
        advance();  // 'for'
        if (!accept(TokenKind::LParen)) {
            reportError(diag::DiagCode::ParserUnexpectedToken,
                        "expected '(' after 'for', found " + describeToken(peek()));
            if (!isTypeStart(peek().kind)) {
                return nullptr;
            }
        }
        auto statement = std::make_unique<For>();
        if (!peek().is(TokenKind::Semicolon)) {
            if (!isTypeStart(peek().kind)) {
                // The for initializer is an ordinary declaration (§3.4) or
                // empty; expression initializers are not in the v0.1 grammar.
                reportError(diag::DiagCode::ParserExpectedStatement,
                            "expected a declaration or ';' in 'for' initializer, found " +
                                describeToken(peek()));
                return nullptr;
            }
            std::unique_ptr<VarDecl> init = parseVarDecl();
            if (!init) {
                return nullptr;
            }
            statement->init = std::move(init);
        }
        if (!expect(TokenKind::Semicolon, "';' after 'for' initializer")) {
            return nullptr;
        }
        if (!peek().is(TokenKind::Semicolon)) {
            std::unique_ptr<AstNode> condition = parseExpression();
            if (!condition) {
                return nullptr;
            }
            statement->condition = std::move(condition);
        }
        if (!expect(TokenKind::Semicolon, "';' after 'for' condition")) {
            return nullptr;
        }
        if (!peek().is(TokenKind::RParen)) {
            std::unique_ptr<AstNode> step = parseExpression();
            if (!step) {
                return nullptr;
            }
            statement->step = std::move(step);
        }
        if (!expectClose(TokenKind::RParen, '(', ')', forToken.span)) {
            return nullptr;
        }
        if (!peek().is(TokenKind::LBrace)) {
            reportError(diag::DiagCode::ParserUnexpectedToken,
                        "expected '{' for the 'for' body, found " + describeToken(peek()));
            return nullptr;
        }
        std::unique_ptr<Block> body = parseBlock();
        statement->body = std::move(body);
        statement->kind = AstKind::For;
        statement->span = spanFrom(startOffset);
        return statement;
    }

    // --- Expressions ------------------------------------------------------

    // assignment := binary (('=' | compoundAssign) assignment)?  (right-assoc)
    std::unique_ptr<AstNode> parseExpression() { return parseAssignmentExpression(); }

    std::unique_ptr<AstNode> parseAssignmentExpression() {
        std::unique_ptr<AstNode> target = parseBinaryExpression(kLevelOr);
        if (!target) {
            return nullptr;
        }
        const std::optional<AssignOp> op = assignInfo(peek().kind);
        if (!op) {
            return target;
        }
        advance();
        std::unique_ptr<AstNode> value = parseAssignmentExpression();
        if (!value) {
            return nullptr;
        }
        if (*op == AssignOp::Plain) {
            auto assign = std::make_unique<Assign>();
            assign->kind = AstKind::Assign;
            assign->span = joinSpans(target->span, value->span);
            assign->target = std::move(target);
            assign->value = std::move(value);
            return assign;
        }
        auto assign = std::make_unique<CompoundAssign>();
        assign->kind = AstKind::CompoundAssign;
        assign->op = *op;
        assign->span = joinSpans(target->span, value->span);
        assign->target = std::move(target);
        assign->value = std::move(value);
        return assign;
    }

    std::unique_ptr<AstNode> parseBinaryExpression(int minLevel) {
        std::unique_ptr<AstNode> lhs = parseUnaryExpression();
        if (!lhs) {
            return nullptr;
        }
        while (true) {
            const std::optional<BinaryInfo> info = binaryInfo(peek().kind);
            if (!info || info->level < minLevel) {
                return lhs;
            }
            advance();
            std::unique_ptr<AstNode> rhs = parseBinaryExpression(info->level + 1);
            if (!rhs) {
                return nullptr;
            }
            auto binary = std::make_unique<Binary>();
            binary->kind = AstKind::Binary;
            binary->op = info->op;
            binary->span = joinSpans(lhs->span, rhs->span);
            binary->lhs = std::move(lhs);
            binary->rhs = std::move(rhs);
            lhs = std::move(binary);
        }
    }

    std::unique_ptr<AstNode> parseUnaryExpression() {
        const std::optional<UnaryOp> op = unaryInfo(peek().kind);
        if (!op) {
            return parseCastExpression();
        }
        const std::uint32_t startOffset = peek().span.offset;
        advance();
        std::unique_ptr<AstNode> operand = parseUnaryExpression();
        if (!operand) {
            return nullptr;
        }
        auto unary = std::make_unique<Unary>();
        unary->kind = AstKind::Unary;
        unary->op = *op;
        unary->span = spanFrom(startOffset);
        unary->operand = std::move(operand);
        return unary;
    }

    // `expr as type`; binds tighter than every binary operator, looser than
    // prefix unary (`-x as i32` is `(-x) as i32`). Left-associative chain.
    std::unique_ptr<AstNode> parseCastExpression() {
        std::unique_ptr<AstNode> operand = parsePostfixExpression();
        if (!operand) {
            return nullptr;
        }
        while (peek().is(TokenKind::KwAs)) {
            advance();
            // A cast target is a primitive, an enum reference, or — v0.3 —
            // a bare named reference (Design §16.8: explicit `as`
            // conversions between a distinct type and its representation;
            // struct/union targets stay rejected here).
            if (!isPrimKeyword(peek().kind) && !peek().is(TokenKind::KwEnum) &&
                !peek().is(TokenKind::Identifier)) {
                reportError(diag::DiagCode::ParserExpectedType,
                            "expected a type after 'as', found " + describeToken(peek()));
                return nullptr;
            }
            const std::uint32_t startOffset = operand->span.offset;
            std::optional<AstTypeRef> targetType = parseTypeSpec(TypeMode::castTarget());
            if (!targetType) {
                return nullptr;
            }
            auto cast = std::make_unique<CastAs>();
            cast->kind = AstKind::CastAs;
            cast->span = spanFrom(startOffset);
            cast->operand = std::move(operand);
            cast->targetType = std::move(*targetType);
            operand = std::move(cast);
        }
        return operand;
    }

    // Postfix `(` args `)` / `[index]` / `.field` over ANY primary (the
    // callee is a general expression: an Ident for direct calls, any
    // fn-ptr-typed expression — `p`, `(*p)`, `(fp)` — for indirect calls;
    // Design §16.10). v0.3: after a primary Identifier, `<...>` may be a
    // type-argument list of an explicit instantiation `Name<T,...>(args)`
    // — or an ordinary less-than chain; resolved by speculation below.
    std::unique_ptr<AstNode> parsePostfixExpression() {
        std::unique_ptr<AstNode> expr = parsePrimaryExpression();
        if (!expr) {
            return nullptr;
        }
        while (true) {
            // v0.3 explicit instantiation: `Name<T, ...>(args)`. Save the
            // token index and all parser state held in locals (position_,
            // prevEnd_, the diagnostics-suppression flag), speculatively
            // parse a type-argument list with reporting suppressed (the
            // engine has no state-restore API, so the failed path must emit
            // nothing), and accept it only when the closing token leaves a
            // '(' — the call's argument list. A leftover `>>` split credit
            // means the source is unbalanced and the speculation fails too.
            // Otherwise restore the index exactly and let the '<' parse as a
            // comparison operator.
            std::optional<std::vector<AstTypeRef>> callTypeArgs;
            if (peek().is(TokenKind::Less) && expr->kind == AstKind::Ident) {
                const std::size_t savedPosition = position_;
                const std::uint32_t savedPrevEnd = prevEnd_;
                const bool savedSuppress = suppressDiagnostics_;
                suppressDiagnostics_ = true;
                int splitCloses = 0;
                std::optional<std::vector<AstTypeRef>> args =
                    parseTypeArgList(splitCloses);
                suppressDiagnostics_ = savedSuppress;
                if (args && splitCloses == 0 && peek().is(TokenKind::LParen)) {
                    callTypeArgs = std::move(args);
                } else {
                    position_ = savedPosition;  // exact restore
                    prevEnd_ = savedPrevEnd;
                }
            }
            if (peek().is(TokenKind::LParen)) {
                const std::uint32_t startOffset = expr->span.offset;
                const Token openParen = peek();
                advance();
                auto call = std::make_unique<Call>();
                call->kind = AstKind::Call;
                if (callTypeArgs) {
                    // Explicit type arguments of a generic instantiation;
                    // empty for ordinary and deduction-resolved calls.
                    call->explicitTypeArgs = std::move(*callTypeArgs);
                }
                if (!peek().is(TokenKind::RParen)) {
                    while (true) {
                        std::unique_ptr<AstNode> arg = parseAssignmentExpression();
                        if (!arg) {
                            skipToParenClose();
                            return nullptr;
                        }
                        call->args.push_back(std::move(arg));
                        if (accept(TokenKind::Comma)) {
                            continue;
                        }
                        break;
                    }
                }
                if (!expectClose(TokenKind::RParen, '(', ')', openParen.span)) {
                    return nullptr;
                }
                call->span = spanFrom(startOffset);
                call->callee = std::move(expr);
                expr = std::move(call);
                continue;
            }
            if (peek().is(TokenKind::LBracket)) {
                const Token openBracket = peek();
                advance();
                std::unique_ptr<AstNode> index = parseExpression();
                if (!index) {
                    return nullptr;
                }
                if (!expectClose(TokenKind::RBracket, '[', ']', openBracket.span)) {
                    return nullptr;
                }
                auto indexNode = std::make_unique<Index>();
                indexNode->kind = AstKind::Index;
                indexNode->span = joinSpans(expr->span, index->span);
                indexNode->base = std::move(expr);
                indexNode->index = std::move(index);
                expr = std::move(indexNode);
                continue;
            }
            if (peek().is(TokenKind::Dot)) {
                // v0.2 member access `base.name`. On pointers the spelled
                // form is `(*p).x`; `->` is deferred (recorded decision).
                const Token dot = peek();
                advance();
                if (!peek().is(TokenKind::Identifier)) {
                    reportError(diag::DiagCode::ParserExpectedExpression,
                                "expected a field name after '.', found " +
                                    describeToken(peek()));
                    return nullptr;
                }
                const Token field = peek();
                advance();
                auto member = std::make_unique<Member>();
                member->kind = AstKind::Member;
                member->span = joinSpans(expr->span, field.span);
                member->base = std::move(expr);
                member->member = std::string(field.text);
                member->memberSpan = field.span;
                expr = std::move(member);
                continue;
            }
            return expr;
        }
    }

    std::unique_ptr<AstNode> parsePrimaryExpression() {
        const Token token = peek();
        switch (token.kind) {
            case TokenKind::IntLit: {
                auto literal = std::make_unique<IntLit>();
                literal->kind = AstKind::IntLit;
                literal->span = token.span;
                literal->value = token.intValue;
                literal->radix = token.radix;
                advance();
                return literal;
            }
            case TokenKind::FloatLit: {
                auto literal = std::make_unique<FloatLit>();
                literal->kind = AstKind::FloatLit;
                literal->span = token.span;
                literal->value = token.floatValue;
                advance();
                return literal;
            }
            case TokenKind::True:
            case TokenKind::False: {
                auto literal = std::make_unique<BoolLit>();
                literal->kind = AstKind::BoolLit;
                literal->span = token.span;
                literal->value = token.kind == TokenKind::True;
                advance();
                return literal;
            }
            case TokenKind::Null: {
                auto literal = std::make_unique<NullLit>();
                literal->kind = AstKind::NullLit;
                literal->span = token.span;
                advance();
                return literal;
            }
            case TokenKind::StrLit: {
                auto literal = std::make_unique<StrLit>();
                literal->kind = AstKind::StrLit;
                literal->span = token.span;
                literal->value = token.strValue;
                advance();
                return literal;
            }
            case TokenKind::CharLit: {
                auto literal = std::make_unique<CharLit>();
                literal->kind = AstKind::CharLit;
                literal->span = token.span;
                literal->value = token.intValue;
                advance();
                return literal;
            }
            case TokenKind::Identifier: {
                auto ident = std::make_unique<Ident>();
                ident->kind = AstKind::Ident;
                ident->span = token.span;
                ident->name = std::string(token.text);
                advance();
                return ident;
            }
            case TokenKind::LParen: {
                const Token openParen = peek();
                advance();
                std::unique_ptr<AstNode> inner = parseExpression();
                if (!inner) {
                    return nullptr;
                }
                if (!expectClose(TokenKind::RParen, '(', ')', openParen.span)) {
                    return nullptr;
                }
                auto paren = std::make_unique<Paren>();
                paren->kind = AstKind::Paren;
                paren->span = spanFrom(openParen.span.offset);
                paren->inner = std::move(inner);
                return paren;
            }
            default:
                reportError(diag::DiagCode::ParserExpectedExpression,
                            "expected an expression, found " + describeToken(peek()));
                return nullptr;
        }
    }

    const std::vector<Token>& tokens_;
    diag::DiagnosticEngine& diagnostics_;
    std::size_t position_{0};
    std::uint32_t prevEnd_{0};
    source::FileId file_{source::FileId::Invalid};
    // v0.3: while true, reportError/reportAt emit nothing (expect/expectClose
    // stay silent too — every parser diagnostic funnels through those two
    // functions). Raised only around speculative parses that backtrack; the
    // speculative path restores position_/prevEnd_ and must leave zero
    // diagnostics behind (the engine has no un-report API).
    bool suppressDiagnostics_{false};
};

}  // namespace

ParseResult parse(const std::vector<Token>& tokens, diag::DiagnosticEngine& diagnostics) {
    ParseResult result;
    Parser parser(tokens, diagnostics);
    result.unit = parser.parseTranslationUnit();
    result.hasErrors = diagnostics.hasErrors();
    return result;
}

}  // namespace infinity::frontend
