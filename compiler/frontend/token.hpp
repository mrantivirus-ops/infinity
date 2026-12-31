// Lexer token model.
// Contract basis: INFINITY Design Document v0.4 §3 (proposed source syntax),
// §12.1 (lexer tests including malformed and Unicode input), §24.1.
// v0.1 subset grammar decisions are recorded in docs/decisions.md.
#pragma once

#include <cstdint>
#include <string_view>

#include "compiler/source/source_manager.hpp"

// Forward declaration (self-sufficiency: this header may be included without
// diagnostics.hpp; tokenize only references the engine by reference).
namespace infinity::diag {
class DiagnosticEngine;
}  // namespace infinity::diag

namespace infinity::frontend {

enum class TokenKind : std::uint8_t {
    // Literals
    IntLit, FloatLit, True, False, Null,
    StrLit, CharLit,  // v0.2 text/byte literals (Design §4.2 candidates;
                      // recorded typing decisions in docs/decisions.md)
    // Names
    Identifier,
    // Primitive type keywords (subset)
    KwVoid, KwBool, KwI8, KwI16, KwI32, KwI64,
    KwU8, KwU16, KwU32, KwU64, KwF32, KwF64, KwSize, KwUintptr,
    // Composite type keywords (v0.2 systems foundation, Design §4.3)
    KwStruct, KwUnion, KwEnum,
    // v0.3 advanced type system keywords (Design §16.8 proposals: type
    // aliases `type N = T;` and distinct types `distinct type N = T;`)
    KwType, KwDistinct,
    // Other keywords
    KwIf, KwElse, KwWhile, KwFor, KwReturn, KwBreak, KwContinue,
    KwConst, KwAuto, KwAs, KwExtern,
    // Punctuation and operators
    LParen, RParen, LBrace, RBrace, LBracket, RBracket,
    Semicolon, Comma, Dot,
    Plus, Minus, Star, Slash, Percent,
    Amp, Pipe, Caret, Tilde,
    Less, Greater, LessEq, GreaterEq, EqEq, NotEq,
    Assign, Not,
    PlusAssign, MinusAssign, StarAssign, SlashAssign, PercentAssign,
    AmpAssign, PipeAssign, CaretAssign, ShlAssign, ShrAssign,
    Shl, Shr, AndAnd, OrOr,
    // Control
    Unknown, Eof,
};

enum class Radix : std::uint8_t { Decimal, Hex, Binary };

struct Token {
    TokenKind kind{TokenKind::Eof};
    source::SourceSpan span{};
    std::string_view text{};     // slice of the file buffer
    std::uint64_t intValue{0};   // valid when kind == IntLit or CharLit
    double floatValue{0.0};      // valid when kind == FloatLit
    Radix radix{Radix::Decimal}; // valid for IntLit
    // Decoded bytes of a StrLit token (escape sequences resolved); empty
    // for every other kind. Owns its storage because decoding escapes
    // produces bytes that differ from the source slice. v0.2 additive.
    std::string strValue{};

    [[nodiscard]] bool is(TokenKind k) const noexcept { return kind == k; }
    [[nodiscard]] bool isOneOf(TokenKind a, TokenKind b) const noexcept {
        return kind == a || kind == b;
    }
};

// Tokenizes one file completely. No exceptions: malformed input is reported
// through the diagnostic engine and skipped forward one byte (or to the end
// of a comment/literal) so tokenization of the remainder continues.
// Unicode identifiers follow the documented v0.1 rule: identifier starts
// are ASCII letters or `_` or any non-ASCII (>= 0x80) code point; identifier
// continuations additionally allow ASCII digits. All input is UTF-8; every
// continuation byte of a multi-byte sequence must be a valid continuation
// (0x80..0xBF), otherwise DiagCode::LexerInvalidUtf8 is reported.
struct LexerOutput {
    std::vector<Token> tokens;
    bool hasErrors{false};
};

LexerOutput tokenize(const source::SourceManager&, source::FileId,
                     diag::DiagnosticEngine&);

// Deterministic token rendering used by golden tests and dumps.
[[nodiscard]] std::string tokenDebugText(const Token&);

// Deterministic rendering of literal byte content, shared by the token,
// AST, and IR dump surfaces: printable ASCII as-is, the documented escape
// set reversed, every other byte as \xNN (v0.2).
[[nodiscard]] std::string debugEscapeBytes(std::string_view bytes);

}  // namespace infinity::frontend
