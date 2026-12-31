// Wave 1 lexer unit tests (Design §12.1: lexer tests including malformed
// and Unicode input; §11/§24.1 diagnostics). Uses the tracked harness
// tests/unit/test_framework.hpp. Include order note: token.hpp declares
// tokenize() with a diag::DiagnosticEngine parameter but does not include
// the diagnostics header, so diagnostics.hpp is included first.
#include "compiler/diagnostics/diagnostics.hpp"

#include "compiler/frontend/token.hpp"
#include "test_framework.hpp"

#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace infinity;
using frontend::Radix;
using frontend::Token;
using frontend::TokenKind;

namespace {

struct Case {
    source::SourceManager manager;
    diag::DiagnosticEngine engine;
    frontend::LexerOutput out;
    source::FileId file{source::FileId::Invalid};

    void lex(std::string_view source) {
        file = manager.addFile("t.inf", std::string(source));
        out = frontend::tokenize(manager, file, engine);
    }

    const Token& t(std::size_t i) const { return out.tokens[i]; }
    std::size_t count() const { return out.tokens.size(); }
    const diag::Diagnostic& d(std::size_t i) const { return engine.all()[i]; }
    std::size_t errors() const { return engine.errorCount(); }
};

bool isKind(const Case& c, std::size_t i, TokenKind kind) {
    return c.out.tokens[i].kind == kind;
}

// Kind sequence equality helper (Eof is appended automatically).
bool kindsAre(const Case& c, std::vector<TokenKind> expected) {
    expected.push_back(TokenKind::Eof);
    if (c.count() != expected.size()) {
        return false;
    }
    for (std::size_t i = 0; i < expected.size(); ++i) {
        if (c.out.tokens[i].kind != expected[i]) {
            return false;
        }
    }
    return true;
}

}  // namespace

INF_TEST(lexer_all_token_kinds_and_spans) {
    // One spelling per TokenKind, space separated.
    const std::vector<std::pair<TokenKind, std::string_view>> table = {
        {TokenKind::IntLit, "42"},
        {TokenKind::FloatLit, "1.5"},
        {TokenKind::True, "true"},
        {TokenKind::False, "false"},
        {TokenKind::Null, "null"},
        {TokenKind::Identifier, "x"},
        {TokenKind::KwVoid, "void"}, {TokenKind::KwBool, "bool"},
        {TokenKind::KwI8, "i8"}, {TokenKind::KwI16, "i16"},
        {TokenKind::KwI32, "i32"}, {TokenKind::KwI64, "i64"},
        {TokenKind::KwU8, "u8"}, {TokenKind::KwU16, "u16"},
        {TokenKind::KwU32, "u32"}, {TokenKind::KwU64, "u64"},
        {TokenKind::KwF32, "f32"}, {TokenKind::KwF64, "f64"},
        {TokenKind::KwSize, "size"}, {TokenKind::KwUintptr, "uintptr"},
        {TokenKind::KwIf, "if"}, {TokenKind::KwElse, "else"},
        {TokenKind::KwWhile, "while"}, {TokenKind::KwFor, "for"},
        {TokenKind::KwReturn, "return"}, {TokenKind::KwBreak, "break"},
        {TokenKind::KwContinue, "continue"}, {TokenKind::KwConst, "const"},
        {TokenKind::KwAuto, "auto"}, {TokenKind::KwAs, "as"},
        {TokenKind::LParen, "("}, {TokenKind::RParen, ")"},
        {TokenKind::LBrace, "{"}, {TokenKind::RBrace, "}"},
        {TokenKind::LBracket, "["}, {TokenKind::RBracket, "]"},
        {TokenKind::Semicolon, ";"}, {TokenKind::Comma, ","},
        {TokenKind::Plus, "+"}, {TokenKind::Minus, "-"},
        {TokenKind::Star, "*"}, {TokenKind::Slash, "/"},
        {TokenKind::Percent, "%"}, {TokenKind::Amp, "&"},
        {TokenKind::Pipe, "|"}, {TokenKind::Caret, "^"},
        {TokenKind::Tilde, "~"}, {TokenKind::Less, "<"},
        {TokenKind::Greater, ">"}, {TokenKind::LessEq, "<="},
        {TokenKind::GreaterEq, ">="}, {TokenKind::EqEq, "=="},
        {TokenKind::NotEq, "!="}, {TokenKind::Assign, "="},
        {TokenKind::Not, "!"}, {TokenKind::PlusAssign, "+="},
        {TokenKind::MinusAssign, "-="}, {TokenKind::StarAssign, "*="},
        {TokenKind::SlashAssign, "/="}, {TokenKind::PercentAssign, "%="},
        {TokenKind::AmpAssign, "&="}, {TokenKind::PipeAssign, "|="},
        {TokenKind::CaretAssign, "^="}, {TokenKind::ShlAssign, "<<="},
        {TokenKind::ShrAssign, ">>="}, {TokenKind::Shl, "<<"},
        {TokenKind::Shr, ">>"}, {TokenKind::AndAnd, "&&"},
        {TokenKind::OrOr, "||"},
    };

    std::string source;
    for (const auto& entry : table) {
        source += std::string(entry.second);
        source += ' ';
    }
    source += "\n";

    Case c;
    c.lex(source);
    INF_CHECK(!c.out.hasErrors);
    INF_CHECK_EQ(c.count(), table.size() + 1);  // + Eof
    INF_CHECK_EQ(c.errors(), 0u);

    std::size_t offset = 0;
    for (std::size_t i = 0; i < table.size(); ++i) {
        const Token& token = c.t(i);
        INF_CHECK_MSG(token.kind == table[i].first, "token kind mismatch");
        INF_CHECK(token.text == table[i].second);
        INF_CHECK_EQ(token.span.offset, offset);
        INF_CHECK_EQ(token.span.length, table[i].second.size());
        INF_CHECK_EQ(token.span.file, c.file);
        INF_CHECK(token.span.valid());
        offset += table[i].second.size() + 1;  // + separator space
    }
    const Token& end = c.t(table.size());
    INF_CHECK(end.kind == TokenKind::Eof);
    INF_CHECK_EQ(end.span.offset, source.size());
    INF_CHECK_EQ(end.span.length, 0u);
    INF_CHECK(end.text.empty());
}

INF_TEST(lexer_maximal_munch_operators) {
    struct Row { std::string_view source; std::vector<TokenKind> kinds; };
    const std::vector<Row> rows = {
        {"a<<=b", {TokenKind::Identifier, TokenKind::ShlAssign, TokenKind::Identifier}},
        {"a<<b", {TokenKind::Identifier, TokenKind::Shl, TokenKind::Identifier}},
        {"a>>=b", {TokenKind::Identifier, TokenKind::ShrAssign, TokenKind::Identifier}},
        {"a>>b", {TokenKind::Identifier, TokenKind::Shr, TokenKind::Identifier}},
        {"a<b", {TokenKind::Identifier, TokenKind::Less, TokenKind::Identifier}},
        {"a<=b", {TokenKind::Identifier, TokenKind::LessEq, TokenKind::Identifier}},
        {"a>b", {TokenKind::Identifier, TokenKind::Greater, TokenKind::Identifier}},
        {"a>=b", {TokenKind::Identifier, TokenKind::GreaterEq, TokenKind::Identifier}},
        {"a==b", {TokenKind::Identifier, TokenKind::EqEq, TokenKind::Identifier}},
        {"a=b", {TokenKind::Identifier, TokenKind::Assign, TokenKind::Identifier}},
        {"a!=b", {TokenKind::Identifier, TokenKind::NotEq, TokenKind::Identifier}},
        {"!a", {TokenKind::Not, TokenKind::Identifier}},
        {"a&&b", {TokenKind::Identifier, TokenKind::AndAnd, TokenKind::Identifier}},
        {"a&b", {TokenKind::Identifier, TokenKind::Amp, TokenKind::Identifier}},
        {"a&=b", {TokenKind::Identifier, TokenKind::AmpAssign, TokenKind::Identifier}},
        {"a||b", {TokenKind::Identifier, TokenKind::OrOr, TokenKind::Identifier}},
        {"a|b", {TokenKind::Identifier, TokenKind::Pipe, TokenKind::Identifier}},
        {"a|=b", {TokenKind::Identifier, TokenKind::PipeAssign, TokenKind::Identifier}},
        {"a^b", {TokenKind::Identifier, TokenKind::Caret, TokenKind::Identifier}},
        {"a^=b", {TokenKind::Identifier, TokenKind::CaretAssign, TokenKind::Identifier}},
        {"a+=b", {TokenKind::Identifier, TokenKind::PlusAssign, TokenKind::Identifier}},
        {"a-=b", {TokenKind::Identifier, TokenKind::MinusAssign, TokenKind::Identifier}},
        {"a*=b", {TokenKind::Identifier, TokenKind::StarAssign, TokenKind::Identifier}},
        {"a/=b", {TokenKind::Identifier, TokenKind::SlashAssign, TokenKind::Identifier}},
        {"a%=b", {TokenKind::Identifier, TokenKind::PercentAssign, TokenKind::Identifier}},
        {"a-=-b", {TokenKind::Identifier, TokenKind::MinusAssign, TokenKind::Minus, TokenKind::Identifier}},
        {"1<<2", {TokenKind::IntLit, TokenKind::Shl, TokenKind::IntLit}},
        {"1<2", {TokenKind::IntLit, TokenKind::Less, TokenKind::IntLit}},
        {"1/2", {TokenKind::IntLit, TokenKind::Slash, TokenKind::IntLit}},
        {"-=-", {TokenKind::MinusAssign, TokenKind::Minus}},
        {"<= < = << <<=", {TokenKind::LessEq, TokenKind::Less, TokenKind::Assign, TokenKind::Shl, TokenKind::ShlAssign}},
    };
    for (const Row& row : rows) {
        Case c;
        c.lex(row.source);
        INF_CHECK_MSG(!c.out.hasErrors, "unexpected lexer error");
        INF_CHECK_MSG(kindsAre(c, row.kinds), "kind sequence mismatch");
    }
}

INF_TEST(lexer_comments) {
    Case c;
    c.lex("i32 x = 1; // trailing comment\nx = 2;\n/* block */ x = 3;\n");
    INF_CHECK(!c.out.hasErrors);
    INF_CHECK(kindsAre(c, {TokenKind::KwI32, TokenKind::Identifier, TokenKind::Assign,
                           TokenKind::IntLit, TokenKind::Semicolon, TokenKind::Identifier,
                           TokenKind::Assign, TokenKind::IntLit, TokenKind::Semicolon,
                           TokenKind::Identifier, TokenKind::Assign, TokenKind::IntLit,
                           TokenKind::Semicolon}));

    // Line comment to end of file.
    Case c2;
    c2.lex("5 // rest ignored to eof");
    INF_CHECK(!c2.out.hasErrors);
    INF_CHECK(kindsAre(c2, {TokenKind::IntLit}));

    // Block comment absorbs what looks like a nested opener (non-nested).
    Case c3;
    c3.lex("/* /* still one comment */ 7");
    INF_CHECK(!c3.out.hasErrors);
    INF_CHECK(kindsAre(c3, {TokenKind::IntLit}));

    // Comment markers beat operators: '//=' starts a line comment.
    Case c4;
    c4.lex("//=\n6");
    INF_CHECK(!c4.out.hasErrors);
    INF_CHECK(kindsAre(c4, {TokenKind::IntLit}));

    // Empty block comment.
    Case c5;
    c5.lex("/**/8");
    INF_CHECK(!c5.out.hasErrors);
    INF_CHECK(kindsAre(c5, {TokenKind::IntLit}));
}

INF_TEST(lexer_unterminated_comment) {
    Case c;
    c.lex("x /* never closed");
    INF_CHECK(c.out.hasErrors);
    INF_CHECK_EQ(c.errors(), 1u);
    INF_CHECK_EQ(c.d(0).code, diag::DiagCode::LexerUnterminatedComment);
    INF_CHECK_EQ(c.d(0).severity, diag::Severity::Error);
    INF_CHECK_EQ(c.d(0).span.offset, 2u);
    INF_CHECK_EQ(c.d(0).span.length, 15u);  // from '/*' to end of file
    INF_CHECK(kindsAre(c, {TokenKind::Identifier}));

    // Unterminated comment mid-file: tokenization still ends with Eof.
    Case c2;
    c2.lex("1 + 2 /* open");
    INF_CHECK(c2.out.hasErrors);
    INF_CHECK_EQ(c2.errors(), 1u);
    INF_CHECK_EQ(c2.d(0).code, diag::DiagCode::LexerUnterminatedComment);
    INF_CHECK_EQ(c2.d(0).span.offset, 6u);
    INF_CHECK(kindsAre(c2, {TokenKind::IntLit, TokenKind::Plus, TokenKind::IntLit}));
}

INF_TEST(lexer_integer_literals) {
    Case c;
    c.lex("0 42 007 0x0 0x1F 0X2a 0b0 0b101 0B11");
    INF_CHECK(!c.out.hasErrors);
    const std::uint64_t expected[] = {0, 42, 7, 0, 31, 42, 0, 5, 3};
    const Radix radix[] = {Radix::Decimal, Radix::Decimal, Radix::Decimal,
                           Radix::Hex, Radix::Hex, Radix::Hex,
                           Radix::Binary, Radix::Binary, Radix::Binary};
    INF_CHECK_EQ(c.count(), 10u);
    for (std::size_t i = 0; i < 9; ++i) {
        INF_CHECK(isKind(c, i, TokenKind::IntLit));
        INF_CHECK_EQ(c.t(i).intValue, expected[i]);
        INF_CHECK(c.t(i).radix == radix[i]);
    }

    // Largest u64 in every radix.
    Case c2;
    c2.lex("18446744073709551615 0xFFFFFFFFFFFFFFFF 0b"
           "1111111111111111111111111111111111111111111111111111111111111111");
    INF_CHECK(!c2.out.hasErrors);
    const std::uint64_t max = std::numeric_limits<std::uint64_t>::max();
    for (std::size_t i = 0; i < 3; ++i) {
        INF_CHECK(isKind(c2, i, TokenKind::IntLit));
        INF_CHECK_EQ(c2.t(i).intValue, max);
    }
    INF_CHECK(c2.t(0).radix == Radix::Decimal);
    INF_CHECK(c2.t(1).radix == Radix::Hex);
    INF_CHECK(c2.t(2).radix == Radix::Binary);
    INF_CHECK(isKind(c2, 3, TokenKind::Eof));

    // Text slices and spans are byte-exact.
    Case c3;
    c3.lex("0x1F + 0b101");
    INF_CHECK(c3.t(0).text == "0x1F");
    INF_CHECK_EQ(c3.t(0).span.offset, 0u);
    INF_CHECK_EQ(c3.t(0).span.length, 4u);
    INF_CHECK(c3.t(2).text == "0b101");
    INF_CHECK_EQ(c3.t(2).span.offset, 7u);
    INF_CHECK_EQ(c3.t(2).span.length, 5u);
}

INF_TEST(lexer_integer_overflow_reports_and_saturates) {
    Case c;
    c.lex("18446744073709551616 9");
    INF_CHECK(c.out.hasErrors);
    INF_CHECK_EQ(c.errors(), 1u);
    INF_CHECK_EQ(c.d(0).code, diag::DiagCode::LexerMalformedNumber);
    INF_CHECK_EQ(c.d(0).span.offset, 0u);
    INF_CHECK_EQ(c.d(0).span.length, 20u);
    // Saturated token is still emitted; tokenization continues.
    INF_CHECK(isKind(c, 0, TokenKind::IntLit));
    INF_CHECK_EQ(c.t(0).intValue, std::numeric_limits<std::uint64_t>::max());
    INF_CHECK(isKind(c, 1, TokenKind::IntLit));
    INF_CHECK_EQ(c.t(1).intValue, 9u);
    INF_CHECK(isKind(c, 2, TokenKind::Eof));

    Case c2;
    c2.lex("0x10000000000000000");
    INF_CHECK(c2.out.hasErrors);
    INF_CHECK_EQ(c2.errors(), 1u);
    INF_CHECK_EQ(c2.d(0).code, diag::DiagCode::LexerMalformedNumber);
    INF_CHECK(isKind(c2, 0, TokenKind::IntLit));
    INF_CHECK_EQ(c2.t(0).intValue, std::numeric_limits<std::uint64_t>::max());
}

INF_TEST(lexer_malformed_numbers) {
    const std::vector<std::string_view> bad = {
        "0x", "0b", "0b2", "123abc", "1.2.3", "1e", "1e+", "1_000", "0x1g",
        "1else", "1.5.2", "075x",
    };
    for (const std::string_view source : bad) {
        Case c;
        c.lex(source);
        INF_CHECK_MSG(c.out.hasErrors, "expected a malformed-number error");
        INF_CHECK_MSG(c.errors() == 1, "expected exactly one error");
        INF_CHECK_MSG(c.d(0).code == diag::DiagCode::LexerMalformedNumber,
                      "expected LexerMalformedNumber");
        // No token except Eof: the malformed word is skipped whole.
        INF_CHECK_MSG(c.count() == 1, "expected no tokens besides Eof");
        INF_CHECK_MSG(isKind(c, 0, TokenKind::Eof), "expected Eof only");
    }

    // Tokenization continues after the malformed word.
    Case c;
    c.lex("0x + 5");
    INF_CHECK(c.out.hasErrors);
    INF_CHECK(kindsAre(c, {TokenKind::Plus, TokenKind::IntLit}));
    INF_CHECK_EQ(c.d(0).span.offset, 0u);
    INF_CHECK_EQ(c.d(0).span.length, 2u);
}

INF_TEST(lexer_float_literals) {
    struct Row { std::string_view source; double value; };
    const std::vector<Row> rows = {
        {"1.5", 1.5}, {".5", 0.5}, {"1.", 1.0}, {"1e10", 1e10},
        {".5e3", 500.0}, {"1E-4", 1e-4}, {"1.5e+3", 1500.0},
        {"2.5e-3", 0.0025}, {"1.e5", 100000.0}, {"0.25", 0.25},
        {"1e308", 1e308}, {"1e-19", 1e-19},
    };
    for (const Row& row : rows) {
        Case c;
        c.lex(row.source);
        INF_CHECK_MSG(!c.out.hasErrors, "unexpected error on valid float");
        INF_CHECK(isKind(c, 0, TokenKind::FloatLit));
        INF_CHECK(isKind(c, 1, TokenKind::Eof));
        INF_CHECK_MSG(c.t(0).floatValue == row.value, "float value mismatch");
    }

    // Smallest subnormal survives (rounds to 4.9406564584124654e-324).
    Case c2;
    c2.lex("5e-324");
    INF_CHECK(!c2.out.hasErrors);
    INF_CHECK(isKind(c2, 0, TokenKind::FloatLit));
    INF_CHECK(c2.t(0).floatValue > 0.0);

    // Out-of-range floats are deterministic: overflow to infinity,
    // underflow to zero (v0.1 choice, see docs/reports/wave1-lexer.md).
    Case c3;
    c3.lex("1e999");
    INF_CHECK(!c3.out.hasErrors);
    INF_CHECK(isKind(c3, 0, TokenKind::FloatLit));
    INF_CHECK(std::isinf(c3.t(0).floatValue));

    Case c4;
    c4.lex("1e-999");
    INF_CHECK(!c4.out.hasErrors);
    INF_CHECK(isKind(c4, 0, TokenKind::FloatLit));
    INF_CHECK(c4.t(0).floatValue == 0.0);

    // IntLit vs FloatLit distinction: exponent makes a float.
    Case c5;
    c5.lex("1.5 2 1e3");
    INF_CHECK(isKind(c5, 0, TokenKind::FloatLit));
    INF_CHECK(isKind(c5, 1, TokenKind::IntLit));
    INF_CHECK(isKind(c5, 2, TokenKind::FloatLit));
    INF_CHECK_EQ(c5.t(1).intValue, 2u);
}

// Regression: the decimal exponent accumulator in the out-of-range
// classification clamps symmetrically, so a 19-digit negative exponent
// overflows nothing and still classifies as underflow to zero.
INF_TEST(lexer_huge_negative_exponent_underflows_to_zero) {
    // Without the symmetric clamp this literal overflowed the signed
    // exponent accumulator (UB); the pinned behavior is the documented
    // "decade <= 0 => underflow => 0.0" classification.
    Case c;
    c.lex("1e-9999999999999999999");
    INF_CHECK(!c.out.hasErrors);
    INF_CHECK(isKind(c, 0, TokenKind::FloatLit));
    INF_CHECK(isKind(c, 1, TokenKind::Eof));
    INF_CHECK(c.t(0).floatValue == 0.0);

    // Ordinary negative exponents stay normal float literals.
    Case c2;
    c2.lex("1e-19");
    INF_CHECK(!c2.out.hasErrors);
    INF_CHECK(isKind(c2, 0, TokenKind::FloatLit));
    INF_CHECK(isKind(c2, 1, TokenKind::Eof));
    INF_CHECK(c2.t(0).floatValue == 1e-19);
}

INF_TEST(lexer_identifiers_and_keywords) {
    Case c;
    c.lex("x _x x1 _1 a_b XyZ _ true false null iff i32x constx auto1 as asx");
    INF_CHECK(!c.out.hasErrors);
    INF_CHECK(kindsAre(c, {TokenKind::Identifier, TokenKind::Identifier,
                           TokenKind::Identifier, TokenKind::Identifier,
                           TokenKind::Identifier, TokenKind::Identifier,
                           TokenKind::Identifier, TokenKind::True,
                           TokenKind::False, TokenKind::Null,
                           TokenKind::Identifier, TokenKind::Identifier,
                           TokenKind::Identifier, TokenKind::Identifier,
                           TokenKind::KwAs, TokenKind::Identifier}));
    INF_CHECK(c.t(0).text == "x");
    INF_CHECK(c.t(3).text == "_1");

    // Keywords must not split: adjacent keyword and identifier.
    Case c2;
    c2.lex("i32 x = constx;");
    INF_CHECK(kindsAre(c2, {TokenKind::KwI32, TokenKind::Identifier,
                           TokenKind::Assign, TokenKind::Identifier,
                           TokenKind::Semicolon}));
}

INF_TEST(lexer_unicode_identifiers) {
    // Identifier starts and continuations per the documented v0.1 rule:
    // any non-ASCII code point is a valid start/continuation byte.
    Case c;
    // "h\xc3\xa9llo" (e-acute is 2 bytes), CJK (3 bytes per char).
    c.lex("h\xc3\xa9llo \xe6\x97\xa5\xe6\x9c\xac\xe8\xaa\x9e \xc3\xa9" "1 _\xf0\x9f\x98\x80");
    INF_CHECK(!c.out.hasErrors);
    INF_CHECK_EQ(c.count(), 5u);
    INF_CHECK(isKind(c, 0, TokenKind::Identifier));
    INF_CHECK(c.t(0).text == "h\xc3\xa9llo");
    INF_CHECK_EQ(c.t(0).span.offset, 0u);
    INF_CHECK_EQ(c.t(0).span.length, 6u);  // h + 2-byte e-acute + llo
    INF_CHECK(isKind(c, 1, TokenKind::Identifier));
    INF_CHECK_EQ(c.t(1).span.offset, 7u);
    INF_CHECK_EQ(c.t(1).span.length, 9u);  // three 3-byte CJK chars
    INF_CHECK(isKind(c, 2, TokenKind::Identifier));
    INF_CHECK(c.t(2).text == "\xc3\xa9" "1");  // digits continue identifiers
    INF_CHECK(isKind(c, 3, TokenKind::Identifier));
    INF_CHECK(c.t(3).text == "_\xf0\x9f\x98\x80");  // 4-byte UTF-8 continues
    INF_CHECK(isKind(c, 4, TokenKind::Eof));

    // Non-ASCII identifier containing an ASCII digit run.
    Case c2;
    c2.lex("\xc3\xa9x9y");
    INF_CHECK(!c2.out.hasErrors);
    INF_CHECK(kindsAre(c2, {TokenKind::Identifier}));

    // A non-ASCII byte directly after a number is part of one malformed
    // number word (v0.1 choice recorded in the wave 1 report).
    Case c3;
    c3.lex("1\xc3\xa9");
    INF_CHECK(c3.out.hasErrors);
    INF_CHECK_EQ(c3.errors(), 1u);
    INF_CHECK_EQ(c3.d(0).code, diag::DiagCode::LexerMalformedNumber);
    INF_CHECK(kindsAre(c3, {}));
}

INF_TEST(lexer_malformed_utf8) {
    // Stray continuation byte.
    Case c;
    c.lex("\x80");
    INF_CHECK(c.out.hasErrors);
    INF_CHECK_EQ(c.errors(), 1u);
    INF_CHECK_EQ(c.d(0).code, diag::DiagCode::LexerInvalidUtf8);
    INF_CHECK_EQ(c.d(0).span.offset, 0u);
    INF_CHECK_EQ(c.d(0).span.length, 1u);
    INF_CHECK(kindsAre(c, {}));

    // Truncated sequence at end of file.
    Case c2;
    c2.lex("a\xC3");
    INF_CHECK(c2.out.hasErrors);
    INF_CHECK_EQ(c2.errors(), 1u);
    INF_CHECK_EQ(c2.d(0).code, diag::DiagCode::LexerInvalidUtf8);
    INF_CHECK_EQ(c2.d(0).span.offset, 1u);
    INF_CHECK(kindsAre(c2, {TokenKind::Identifier}));

    // Bad continuation: '(', '(' re-lexes as LParen (skip one byte).
    Case c3;
    c3.lex("\xE0\x28");
    INF_CHECK(c3.out.hasErrors);
    INF_CHECK_EQ(c3.errors(), 1u);
    INF_CHECK_EQ(c3.d(0).code, diag::DiagCode::LexerInvalidUtf8);
    INF_CHECK(kindsAre(c3, {TokenKind::LParen}));

    // Invalid lead bytes 0xFF and overlong lead 0xC0 are rejected.
    Case c4;
    c4.lex("\xFF\xC0\x80");
    INF_CHECK(c4.out.hasErrors);
    INF_CHECK_EQ(c4.errors(), 3u);
    for (std::size_t i = 0; i < 3; ++i) {
        INF_CHECK_EQ(c4.d(i).code, diag::DiagCode::LexerInvalidUtf8);
    }
    INF_CHECK(kindsAre(c4, {}));

    // Invalid sequence inside an identifier ends the token; the bad byte
    // is reported and scanning continues with the next identifier.
    Case c5;
    c5.lex("ab\x80" "cd");  // split: hex escapes consume trailing hex digits
    INF_CHECK(c5.out.hasErrors);
    INF_CHECK_EQ(c5.errors(), 1u);
    INF_CHECK_EQ(c5.d(0).code, diag::DiagCode::LexerInvalidUtf8);
    INF_CHECK_EQ(c5.d(0).span.offset, 2u);
    INF_CHECK(kindsAre(c5, {TokenKind::Identifier, TokenKind::Identifier}));
    INF_CHECK(c5.t(0).text == "ab");
    INF_CHECK(c5.t(1).text == "cd");
}

INF_TEST(lexer_invalid_escape_and_character) {
    // Backslash outside any literal is an invalid escape.
    Case c;
    c.lex("\\");
    INF_CHECK(c.out.hasErrors);
    INF_CHECK_EQ(c.errors(), 1u);
    INF_CHECK_EQ(c.d(0).code, diag::DiagCode::LexerInvalidEscape);
    INF_CHECK_EQ(c.d(0).span.offset, 0u);
    INF_CHECK_EQ(c.d(0).span.length, 1u);
    INF_CHECK(kindsAre(c, {}));

    // Backslash then identifier: one-byte skip, identifier continues.
    Case c2;
    c2.lex("\\n");
    INF_CHECK(c2.out.hasErrors);
    INF_CHECK_EQ(c2.errors(), 1u);
    INF_CHECK_EQ(c2.d(0).code, diag::DiagCode::LexerInvalidEscape);
    INF_CHECK(kindsAre(c2, {TokenKind::Identifier}));

    // Invalid ASCII characters. v0.2: '.' is the member-access token, so
    // it is no longer in the invalid set (docs/decisions.md v0.2).
    Case c3;
    c3.lex("a @ # $ ? ` .");
    INF_CHECK(c3.out.hasErrors);
    INF_CHECK_EQ(c3.errors(), 5u);
    for (std::size_t i = 0; i < 5; ++i) {
        INF_CHECK_EQ(c3.d(i).code, diag::DiagCode::LexerInvalidCharacter);
    }
    INF_CHECK(kindsAre(c3, {TokenKind::Identifier, TokenKind::Dot}));

    // A dot that begins no float is the member-access dot (v0.2 surface).
    Case c4;
    c4.lex("..x");
    INF_CHECK(!c4.out.hasErrors);
    INF_CHECK(kindsAre(c4, {TokenKind::Dot, TokenKind::Dot,
                          TokenKind::Identifier}));
}

INF_TEST(lexer_span_lines_and_columns) {
    Case c;
    c.lex("i32 x = 0;\n  x += 1.5;\n");
    INF_CHECK(!c.out.hasErrors);
    // Line 1: i32 x = 0 ;
    const source::SourceLocation l1 = c.manager.locate(c.file, c.t(0).span.offset);
    INF_CHECK_EQ(l1.line, 1u);
    INF_CHECK_EQ(l1.column, 1u);
    // 'x' on line 1, column 5.
    const source::SourceLocation lx = c.manager.locate(c.file, c.t(1).span.offset);
    INF_CHECK_EQ(lx.line, 1u);
    INF_CHECK_EQ(lx.column, 5u);
    // Line 2 starts at byte 11: 'x' at column 3.
    const source::SourceLocation lx2 = c.manager.locate(c.file, c.t(5).span.offset);
    INF_CHECK_EQ(lx2.line, 2u);
    INF_CHECK_EQ(lx2.column, 3u);
    // '+=' at line 2 column 5.
    const source::SourceLocation plusAssign =
        c.manager.locate(c.file, c.t(6).span.offset);
    INF_CHECK_EQ(plusAssign.line, 2u);
    INF_CHECK_EQ(plusAssign.column, 5u);
    INF_CHECK_EQ(c.t(6).span.length, 2u);
    // '1.5' at line 2 column 8.
    const source::SourceLocation flt = c.manager.locate(c.file, c.t(7).span.offset);
    INF_CHECK_EQ(flt.line, 2u);
    INF_CHECK_EQ(flt.column, 8u);
    INF_CHECK_EQ(c.t(7).span.length, 3u);

    // Diagnostic locations resolve through the same manager.
    Case c2;
    c2.lex("ok\n@@");
    INF_CHECK(c2.out.hasErrors);
    const source::SourceLocation bad = c2.manager.locate(c2.file, c2.d(0).span.offset);
    INF_CHECK_EQ(bad.line, 2u);
    INF_CHECK_EQ(bad.column, 1u);
    INF_CHECK(c2.manager.lineText(c2.file, c2.d(0).span.offset) == "@@");
}

INF_TEST(lexer_eof_termination_and_edges) {
    // Empty file: exactly one Eof token.
    Case c;
    c.lex("");
    INF_CHECK_EQ(c.count(), 1u);
    INF_CHECK(isKind(c, 0, TokenKind::Eof));
    INF_CHECK_EQ(c.t(0).span.offset, 0u);
    INF_CHECK_EQ(c.t(0).span.length, 0u);
    INF_CHECK(!c.out.hasErrors);

    // Whitespace and comment only file: still only Eof.
    Case c2;
    c2.lex(" \t\r\n// comment\n/**/");
    INF_CHECK_EQ(c2.count(), 1u);
    INF_CHECK(isKind(c2, 0, TokenKind::Eof));

    // Invalid FileId: no crash, single Eof, no diagnostics.
    source::SourceManager manager;
    diag::DiagnosticEngine engine;
    const frontend::LexerOutput out =
        frontend::tokenize(manager, source::FileId::Invalid, engine);
    INF_CHECK_EQ(out.tokens.size(), 1u);
    INF_CHECK(out.tokens[0].kind == TokenKind::Eof);
    INF_CHECK(!out.tokens[0].span.valid());
    INF_CHECK(!out.hasErrors);

    // Error-free input sets hasErrors false.
    Case c3;
    c3.lex("i32 main() { return 0; }");
    INF_CHECK(!c3.out.hasErrors);
    INF_CHECK_EQ(c3.errors(), 0u);
}

INF_TEST(lexer_error_budget_on_pathological_input) {
    // 300 invalid characters: budget stops collection at 50 errors, but
    // tokenization runs to completion and still ends with Eof.
    Case c;
    c.lex(std::string(300, '@'));
    INF_CHECK(c.out.hasErrors);
    INF_CHECK_EQ(c.errors(), 50u);
    INF_CHECK(c.engine.budgetExhausted());
    INF_CHECK_EQ(c.count(), 1u);
    INF_CHECK(isKind(c, 0, TokenKind::Eof));

    // 200 malformed numbers: same budget behavior.
    Case c2;
    std::string numbers;
    for (int i = 0; i < 200; ++i) {
        numbers += "0x ";
    }
    c2.lex(numbers);
    INF_CHECK(c2.out.hasErrors);
    INF_CHECK_EQ(c2.errors(), 50u);
    INF_CHECK(c2.engine.budgetExhausted());
    INF_CHECK(isKind(c2, c2.count() - 1, TokenKind::Eof));

    // Long single tokens terminate in bounded time.
    Case c3;
    c3.lex(std::string(10000, 'a') + " 0b" + std::string(5000, '1'));
    // 5000 binary digits overflow u64: the documented saturation behavior
    // reports one overflow error and still emits the saturated IntLit.
    INF_CHECK(c3.out.hasErrors);
    INF_CHECK_EQ(c3.errors(), 1u);
    INF_CHECK_EQ(c3.d(0).code, diag::DiagCode::LexerMalformedNumber);
    INF_CHECK(isKind(c3, 0, TokenKind::Identifier));
    INF_CHECK_EQ(c3.t(0).span.length, 10000u);
    INF_CHECK(isKind(c3, 1, TokenKind::IntLit));
    INF_CHECK_EQ(c3.t(1).span.length, 5002u);
    INF_CHECK_EQ(c3.t(1).intValue, 18446744073709551615u);
    INF_CHECK(isKind(c3, 2, TokenKind::Eof));
}

INF_TEST(lexer_token_debug_text) {
    Case c;
    c.lex("foo 42 0x1F 0b101 1.5");
    INF_CHECK(frontend::tokenDebugText(c.t(0)) == "Identifier 'foo'");
    INF_CHECK(frontend::tokenDebugText(c.t(1)) == "IntLit 42 decimal");
    INF_CHECK(frontend::tokenDebugText(c.t(2)) == "IntLit 31 hex");
    INF_CHECK(frontend::tokenDebugText(c.t(3)) == "IntLit 5 binary");
    INF_CHECK(frontend::tokenDebugText(c.t(4)) == "FloatLit 1.5");

    // Keyword and operator names.
    Token token;
    token.kind = TokenKind::KwI32;
    INF_CHECK(frontend::tokenDebugText(token) == "KwI32");
    token.kind = TokenKind::ShlAssign;
    INF_CHECK(frontend::tokenDebugText(token) == "ShlAssign");
    token.kind = TokenKind::LParen;
    INF_CHECK(frontend::tokenDebugText(token) == "LParen");
    token.kind = TokenKind::Eof;
    INF_CHECK(frontend::tokenDebugText(token) == "Eof");
    token.kind = TokenKind::Unknown;
    INF_CHECK(frontend::tokenDebugText(token) == "Unknown");

    // Deterministic shortest round-trip rendering.
    Case c2;
    c2.lex("0.25 0.1");
    INF_CHECK(frontend::tokenDebugText(c2.t(0)) == "FloatLit 0.25");
    INF_CHECK(frontend::tokenDebugText(c2.t(1)) == "FloatLit 0.1");
}

INF_TEST(lexer_program_golden_kinds) {
    // Design document §3.2/§3.3 example forms. Source and expected kinds
    // are built from the same table so the sequence is self-verifying.
    const std::vector<std::pair<std::string_view, std::vector<TokenKind>>> chunks = {
        {"i32 Add(i32 a, i32 b) {\n",
         {TokenKind::KwI32, TokenKind::Identifier, TokenKind::LParen,
          TokenKind::KwI32, TokenKind::Identifier, TokenKind::Comma,
          TokenKind::KwI32, TokenKind::Identifier, TokenKind::RParen,
          TokenKind::LBrace}},
        {"    return a + b;\n",
         {TokenKind::KwReturn, TokenKind::Identifier, TokenKind::Plus,
          TokenKind::Identifier, TokenKind::Semicolon}},
        {"}\n", {TokenKind::RBrace}},
        {"void Reset(u8* data, size length) {\n",
         {TokenKind::KwVoid, TokenKind::Identifier, TokenKind::LParen,
          TokenKind::KwU8, TokenKind::Star, TokenKind::Identifier,
          TokenKind::Comma, TokenKind::KwSize, TokenKind::Identifier,
          TokenKind::RParen, TokenKind::LBrace}},
        {"    for (size i = 0; i < length; i += 1) {\n",
         {TokenKind::KwFor, TokenKind::LParen, TokenKind::KwSize,
          TokenKind::Identifier, TokenKind::Assign, TokenKind::IntLit,
          TokenKind::Semicolon, TokenKind::Identifier, TokenKind::Less,
          TokenKind::Identifier, TokenKind::Semicolon, TokenKind::Identifier,
          TokenKind::PlusAssign, TokenKind::IntLit, TokenKind::RParen,
          TokenKind::LBrace}},
        {"        data[i] = 0;\n",
         {TokenKind::Identifier, TokenKind::LBracket,
          TokenKind::Identifier, TokenKind::RBracket, TokenKind::Assign,
          TokenKind::IntLit, TokenKind::Semicolon}},
        {"    }\n", {TokenKind::RBrace}},
        {"}\n", {TokenKind::RBrace}},
        {"const i32 MAXIMUM = 1000;\n",
         {TokenKind::KwConst, TokenKind::KwI32, TokenKind::Identifier,
          TokenKind::Assign, TokenKind::IntLit, TokenKind::Semicolon}},
        {"auto result = Add(20, 30);\n",
         {TokenKind::KwAuto, TokenKind::Identifier, TokenKind::Assign,
          TokenKind::Identifier, TokenKind::LParen, TokenKind::IntLit,
          TokenKind::Comma, TokenKind::IntLit, TokenKind::RParen,
          TokenKind::Semicolon}},
        {"bool flag = true;\n",
         {TokenKind::KwBool, TokenKind::Identifier, TokenKind::Assign,
          TokenKind::True, TokenKind::Semicolon}},
        {"u8* p = null as u8*;\n",
         {TokenKind::KwU8, TokenKind::Star, TokenKind::Identifier,
          TokenKind::Assign, TokenKind::Null, TokenKind::KwAs,
          TokenKind::KwU8, TokenKind::Star, TokenKind::Semicolon}},
    };

    std::string source;
    std::vector<TokenKind> expected;
    for (const auto& chunk : chunks) {
        source += std::string(chunk.first);
        expected.insert(expected.end(), chunk.second.begin(), chunk.second.end());
    }

    Case c;
    c.lex(source);
    INF_CHECK(!c.out.hasErrors);
    INF_CHECK_EQ(c.errors(), 0u);
    INF_CHECK_MSG(kindsAre(c, expected), "golden kind sequence mismatch");
    INF_CHECK(isKind(c, expected.size(), TokenKind::Eof));
}

// v0.2 text literals (Design §14.1 deferred set; docs/decisions.md v0.2).
INF_TEST(lexer_string_and_char_literals) {
    Case c1;
    c1.lex("\"hi\\n\\t\\x41\" 'a' '\\n' '\\0'");
    INF_CHECK(!c1.out.hasErrors);
    INF_CHECK(c1.t(0).is(TokenKind::StrLit));
    INF_CHECK(c1.t(0).strValue == std::string("hi\n\t\x41"));
    INF_CHECK(c1.t(1).is(TokenKind::CharLit));
    INF_CHECK_EQ(c1.t(1).intValue, 97u);   // 'a'
    INF_CHECK(c1.t(2).is(TokenKind::CharLit));
    INF_CHECK_EQ(c1.t(2).intValue, 10u);   // '\n'
    INF_CHECK(c1.t(3).is(TokenKind::CharLit));
    INF_CHECK_EQ(c1.t(3).intValue, 0u);    // '\0'
    INF_CHECK(kindsAre(c1, {TokenKind::StrLit, TokenKind::CharLit,
                           TokenKind::CharLit, TokenKind::CharLit}));

    // Deterministic debug rendering round-trips the documented escapes.
    Case c2;
    c2.lex("\"a\\\"b\\\\c\"");
    INF_CHECK(frontend::tokenDebugText(c2.t(0)) == "StrLit \"a\\\"b\\\\c\"");

    // Unterminated string: one diagnostic, token still emitted.
    Case c3;
    c3.lex("\"oops");
    INF_CHECK(c3.out.hasErrors);
    INF_CHECK_EQ(c3.errors(), 1u);
    INF_CHECK_EQ(c3.d(0).code, diag::DiagCode::LexerUnterminatedString);
    INF_CHECK(c3.t(0).is(TokenKind::StrLit));

    // \x requires at least one hex digit; unknown escapes are reported and
    // taken literally (recovery).
    Case c4;
    c4.lex("\"\\xzz\"");
    INF_CHECK(c4.out.hasErrors);
    INF_CHECK_EQ(c4.d(0).code, diag::DiagCode::LexerInvalidEscape);
    INF_CHECK(c4.t(0).strValue == std::string("zz"));

    // Multi-byte and empty char literals are rejected.
    Case c5;
    c5.lex("'ab' ''");
    INF_CHECK_EQ(c5.errors(), 2u);
    INF_CHECK_EQ(c5.d(0).code, diag::DiagCode::LexerMalformedCharLiteral);
    INF_CHECK_EQ(c5.d(1).code, diag::DiagCode::LexerMalformedCharLiteral);

    // v0.2 keywords are distinct tokens.
    Case c6;
    c6.lex("struct union enum extern");
    INF_CHECK(!c6.out.hasErrors);
    INF_CHECK(kindsAre(c6, {TokenKind::KwStruct, TokenKind::KwUnion,
                           TokenKind::KwEnum, TokenKind::KwExtern}));
}

// v0.3 advanced type system keywords (Design §16.8: `type N = T;` alias and
// `distinct type N = T;` distinct-type proposals; token.hpp KwType/KwDistinct).
INF_TEST(lexer_v03_type_and_distinct_keywords) {
    // Both keywords tokenize as their own kinds.
    Case c1;
    c1.lex("type distinct");
    INF_CHECK(!c1.out.hasErrors);
    INF_CHECK(kindsAre(c1, {TokenKind::KwType, TokenKind::KwDistinct}));
    INF_CHECK(c1.t(0).text == "type");
    INF_CHECK(c1.t(1).text == "distinct");

    // §16.8 declaration forms: transparent alias; `distinct type` is two
    // separate keyword tokens.
    Case c2;
    c2.lex("type UserID = u64;");
    INF_CHECK(!c2.out.hasErrors);
    INF_CHECK(kindsAre(c2, {TokenKind::KwType, TokenKind::Identifier,
                           TokenKind::Assign, TokenKind::KwU64,
                           TokenKind::Semicolon}));

    Case c3;
    c3.lex("distinct type AccountID = u64;");
    INF_CHECK(!c3.out.hasErrors);
    INF_CHECK(kindsAre(c3, {TokenKind::KwDistinct, TokenKind::KwType,
                           TokenKind::Identifier, TokenKind::Assign,
                           TokenKind::KwU64, TokenKind::Semicolon}));

    // Keyword matching is whole-word and case-sensitive: longer,
    // concatenated, and differently-cased spellings stay identifiers.
    Case c4;
    c4.lex("types distincts Type Distinct distincttype");
    INF_CHECK(!c4.out.hasErrors);
    INF_CHECK(kindsAre(c4, {TokenKind::Identifier, TokenKind::Identifier,
                           TokenKind::Identifier, TokenKind::Identifier,
                           TokenKind::Identifier}));
    INF_CHECK(c4.t(0).text == "types");
    INF_CHECK(c4.t(1).text == "distincts");
    INF_CHECK(c4.t(4).text == "distincttype");

    // Keyword text inside literals is content, never a keyword token.
    Case c5;
    c5.lex("\"type distinct\" 't' 'd'");
    INF_CHECK(!c5.out.hasErrors);
    INF_CHECK(c5.t(0).is(TokenKind::StrLit));
    INF_CHECK(c5.t(0).strValue == std::string("type distinct"));
    INF_CHECK(c5.t(1).is(TokenKind::CharLit));
    INF_CHECK_EQ(c5.t(1).intValue, 116u);   // 't'
    INF_CHECK(c5.t(2).is(TokenKind::CharLit));
    INF_CHECK_EQ(c5.t(2).intValue, 100u);   // 'd'
    INF_CHECK(kindsAre(c5, {TokenKind::StrLit, TokenKind::CharLit,
                           TokenKind::CharLit}));

    // `type` as the final word of the file: the identifier scan ends at
    // end of input and the whole word still keyword-matches.
    Case c6;
    c6.lex("type");
    INF_CHECK(!c6.out.hasErrors);
    INF_CHECK(kindsAre(c6, {TokenKind::KwType}));
    INF_CHECK(c6.t(0).text == "type");

    // Deterministic debug rendering for golden dumps.
    Token token;
    token.kind = TokenKind::KwType;
    INF_CHECK(frontend::tokenDebugText(token) == "KwType");
    token.kind = TokenKind::KwDistinct;
    INF_CHECK(frontend::tokenDebugText(token) == "KwDistinct");
}
