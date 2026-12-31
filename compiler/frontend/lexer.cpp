// INFINITY compiler lexer implementation (wave 1).
// Contract basis: compiler/frontend/token.hpp is the authority for this
// file's public surface; INFINITY Design Document v0.4 §3 (token surface),
// §11 and §24.1 (diagnostics), §12.1 (lexer tests including malformed and
// Unicode input). v0.1 subset decisions are recorded in docs/decisions.md.
//
// Include order: token.hpp declares tokenize() with a diag::DiagnosticEngine
// parameter but does not include the diagnostics header; diagnostics.hpp is
// included first because this implementation calls DiagnosticEngine members;
// the forward declaration in token.hpp suffices for declarations.
//
// v0.1 implementation choices not fixed by the contract (pinned by the unit
// tests in tests/unit/lexer_test.cpp; to be recorded in the decision ledger
// by this wave, never silent):
//  - `//` line comments and non-nested `/* */` block comments are skipped
//    and produce no tokens.
//  - A backslash outside a string or char literal is LexerInvalidEscape.
//  - Float literal grammar: digits ('.' digits*)? exponent? or '.' digits
//    exponent?, where exponent = ('e'|'E') ('+'|'-')? digits. No hex
//    floats, no digit separators, no octal (leading zeros are decimal).
//  - An integer literal above uint64_t range reports
//    LexerMalformedNumber and still emits an IntLit saturated to
//    UINT64_MAX so parsing continues.
//  - A number followed directly by any identifier-ish byte (letter,
//    digit, underscore, dot, or non-ASCII) is one malformed-number
//    diagnostic covering the whole word; no token is emitted for it.
//  - UTF-8 validation follows the documented continuation-byte rule plus
//    rejection of bytes that cannot begin a sequence (stray 0x80..0xBF,
//    0xC0, 0xC1, 0xF5..0xFF). Overlong encodings with 0xC2.. lead bytes
//    and surrogate sequences are accepted per the literal documented
//    rule (OPEN item, see the report).
//
// v0.2 text literals (docs/decisions.md v0.2 section):
//  - String literal: "..." with escapes \n \t \r \0 \\ \" \' \xNN
//    (exactly one or two hex digits). A raw newline or end of input
//    before the closing quote reports LexerUnterminatedString; the token
//    is still emitted with the bytes scanned so far so parsing continues.
//    Bytes >= 0x80 pass through unvalidated: strings are byte sequences.
//  - Char literal: 'x' or an escape, exactly one byte (v0.2 typing
//    decision: char literals are u8 byte values). Empty or multi-byte
//    content reports LexerMalformedCharLiteral and yields value 0.
//  - An invalid escape inside either literal reports LexerInvalidEscape
//    and the escaped character is taken literally (recovery), except \x
//    with no hex digit, which is consumed and dropped.
#include "compiler/diagnostics/diagnostics.hpp"

#include "compiler/frontend/token.hpp"

#include <charconv>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>

namespace infinity::frontend {
namespace {

constexpr std::uint64_t kUInt64Max = std::numeric_limits<std::uint64_t>::max();

constexpr bool isAsciiDigit(char c) noexcept { return c >= '0' && c <= '9'; }

constexpr bool isAsciiLetter(char c) noexcept {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

constexpr bool isIdentStartAscii(char c) noexcept {
    return isAsciiLetter(c) || c == '_';
}

constexpr bool isIdentContinueAscii(char c) noexcept {
    return isIdentStartAscii(c) || isAsciiDigit(c);
}

// Bytes that make a following number malformed when directly adjacent, and
// the skip extent of a malformed number word.
constexpr bool isNumberWordByte(char c) noexcept {
    return isIdentContinueAscii(c) || c == '.' ||
           static_cast<unsigned char>(c) >= 0x80;
}

constexpr bool isHexDigit(char c) noexcept {
    return isAsciiDigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

constexpr unsigned hexDigitValue(char c) noexcept {
    if (c <= '9') {
        return static_cast<unsigned>(c - '0');
    }
    if (c >= 'a') {
        return static_cast<unsigned>(c - 'a') + 10u;
    }
    return static_cast<unsigned>(c - 'A') + 10u;
}

struct KeywordEntry {
    std::string_view spelling;
    TokenKind kind;
};

constexpr KeywordEntry kKeywords[] = {
    {"true", TokenKind::True},       {"false", TokenKind::False},
    {"null", TokenKind::Null},       {"void", TokenKind::KwVoid},
    {"bool", TokenKind::KwBool},     {"i8", TokenKind::KwI8},
    {"i16", TokenKind::KwI16},       {"i32", TokenKind::KwI32},
    {"i64", TokenKind::KwI64},      {"u8", TokenKind::KwU8},
    {"u16", TokenKind::KwU16},       {"u32", TokenKind::KwU32},
    {"u64", TokenKind::KwU64},       {"f32", TokenKind::KwF32},
    {"f64", TokenKind::KwF64},       {"size", TokenKind::KwSize},
    {"uintptr", TokenKind::KwUintptr},
    {"if", TokenKind::KwIf},         {"else", TokenKind::KwElse},
    {"while", TokenKind::KwWhile},   {"for", TokenKind::KwFor},
    {"return", TokenKind::KwReturn}, {"break", TokenKind::KwBreak},
    {"continue", TokenKind::KwContinue},
    {"const", TokenKind::KwConst},   {"auto", TokenKind::KwAuto},
    {"as", TokenKind::KwAs},
    {"struct", TokenKind::KwStruct}, {"union", TokenKind::KwUnion},
    {"enum", TokenKind::KwEnum},     {"extern", TokenKind::KwExtern},
    {"type", TokenKind::KwType},     {"distinct", TokenKind::KwDistinct},
};

// Required UTF-8 continuation count for a lead byte; 0 means the byte
// cannot begin a sequence (stray continuation, overlong 0xC0/0xC1 leads,
// 0xF5..0xFF).
constexpr std::size_t utf8ContinuationCount(unsigned char lead) noexcept {
    if (lead >= 0xC2 && lead <= 0xDF) {
        return 1;
    }
    if (lead >= 0xE0 && lead <= 0xEF) {
        return 2;
    }
    if (lead >= 0xF0 && lead <= 0xF4) {
        return 3;
    }
    return 0;
}

// Accumulates one digit in the given base; sets overflow instead of
// wrapping (IC23-PX §12.1 bans unchecked overflow).
void accumulateDigit(std::uint64_t& value, unsigned digit, unsigned base,
                     bool& overflow) noexcept {
    if (value > (kUInt64Max - digit) / base) {
        overflow = true;
        return;
    }
    value = value * base + digit;
}

class Lexer {
  public:
    Lexer(const source::SourceManager& manager, source::FileId file,
          diag::DiagnosticEngine& engine)
        : text_(manager.fileContents(file)), file_(file), engine_(engine) {}

    LexerOutput run() {
        const std::size_t errorsBefore = engine_.errorCount();
        while (cursor_ < text_.size()) {
            scanToken();
        }
        // The stream always terminates with Eof (contract).
        Token end;
        end.kind = TokenKind::Eof;
        end.span =
            source::SourceSpan{file_, static_cast<std::uint32_t>(text_.size()), 0};
        tokens_.push_back(end);

        LexerOutput output;
        output.tokens = std::move(tokens_);
        output.hasErrors = engine_.errorCount() > errorsBefore;
        return output;
    }

  private:
    std::string_view text_;
    source::FileId file_;
    diag::DiagnosticEngine& engine_;
    std::vector<Token> tokens_;  // populated via emit()
    std::size_t cursor_{0};

    bool has(std::size_t k) const noexcept { return cursor_ + k < text_.size(); }
    char peek(std::size_t k) const noexcept { return text_[cursor_ + k]; }

    void emit(TokenKind kind, std::size_t start, std::size_t end) {
        Token token;
        token.kind = kind;
        token.span = source::SourceSpan{
            file_, static_cast<std::uint32_t>(start),
            static_cast<std::uint32_t>(end - start)};
        token.text = text_.substr(start, end - start);
        tokens_.push_back(token);
    }

    void reportError(diag::DiagCode code, std::size_t start, std::size_t end,
                     const char* message) {
        engine_.report(diag::Severity::Error, code,
                       source::SourceSpan{
                           file_, static_cast<std::uint32_t>(start),
                           static_cast<std::uint32_t>(end - start)},
                       message);
    }

    // Length in bytes of the valid UTF-8 sequence at pos; 0 when invalid
    // (bad lead byte, truncated sequence, or bad continuation byte).
    std::size_t utf8SequenceLength(std::size_t pos) const noexcept {
        if (pos >= text_.size()) {
            return 0;
        }
        const std::size_t count =
            utf8ContinuationCount(static_cast<unsigned char>(text_[pos]));
        if (count == 0 || pos + count >= text_.size()) {
            return 0;
        }
        for (std::size_t i = 1; i <= count; ++i) {
            const auto byte = static_cast<unsigned char>(text_[pos + i]);
            if ((byte & 0xC0) != 0x80) {
                return 0;
            }
        }
        return count + 1;
    }

    void scanToken() {
        const char c = text_[cursor_];
        switch (c) {
            case ' ':
            case '\t':
            case '\n':
            case '\r':
            case '\v':
            case '\f':
                ++cursor_;
                return;
            default:
                break;
        }

        if (c == '/') {
            if (has(1) && peek(1) == '/') {
                skipLineComment();
                return;
            }
            if (has(1) && peek(1) == '*') {
                skipBlockComment();
                return;
            }
            if (has(1) && peek(1) == '=') {
                emit(TokenKind::SlashAssign, cursor_, cursor_ + 2);
                cursor_ += 2;
                return;
            }
            emit(TokenKind::Slash, cursor_, cursor_ + 1);
            ++cursor_;
            return;
        }

        if (c == '"') {
            scanStringLiteral();
            return;
        }
        if (c == '\'') {
            scanCharLiteral();
            return;
        }

        if (isAsciiDigit(c) || (c == '.' && has(1) && isAsciiDigit(peek(1)))) {
            scanNumber();
            return;
        }

        if (isIdentStartAscii(c) ||
            (static_cast<unsigned char>(c) >= 0x80 &&
             utf8SequenceLength(cursor_) != 0)) {
            scanIdentifier();
            return;
        }

        switch (c) {
            case '(': emit(TokenKind::LParen, cursor_, cursor_ + 1); ++cursor_; return;
            case ')': emit(TokenKind::RParen, cursor_, cursor_ + 1); ++cursor_; return;
            case '{': emit(TokenKind::LBrace, cursor_, cursor_ + 1); ++cursor_; return;
            case '}': emit(TokenKind::RBrace, cursor_, cursor_ + 1); ++cursor_; return;
            case '[': emit(TokenKind::LBracket, cursor_, cursor_ + 1); ++cursor_; return;
            case ']': emit(TokenKind::RBracket, cursor_, cursor_ + 1); ++cursor_; return;
            case ';': emit(TokenKind::Semicolon, cursor_, cursor_ + 1); ++cursor_; return;
            case ',': emit(TokenKind::Comma, cursor_, cursor_ + 1); ++cursor_; return;
            case '.':
                // A '.' that begins a number was routed to scanNumber above;
                // here it is the member-access dot (v0.2).
                emit(TokenKind::Dot, cursor_, cursor_ + 1);
                ++cursor_;
                return;
            case '~': emit(TokenKind::Tilde, cursor_, cursor_ + 1); ++cursor_; return;
            case '+': scanAssignOrPlain(TokenKind::Plus, TokenKind::PlusAssign); return;
            case '-': scanAssignOrPlain(TokenKind::Minus, TokenKind::MinusAssign); return;
            case '*': scanAssignOrPlain(TokenKind::Star, TokenKind::StarAssign); return;
            case '%': scanAssignOrPlain(TokenKind::Percent, TokenKind::PercentAssign); return;
            case '^': scanAssignOrPlain(TokenKind::Caret, TokenKind::CaretAssign); return;
            case '&': {
                if (has(1) && peek(1) == '&') {
                    emit(TokenKind::AndAnd, cursor_, cursor_ + 2);
                    cursor_ += 2;
                } else if (has(1) && peek(1) == '=') {
                    emit(TokenKind::AmpAssign, cursor_, cursor_ + 2);
                    cursor_ += 2;
                } else {
                    emit(TokenKind::Amp, cursor_, cursor_ + 1);
                    ++cursor_;
                }
                return;
            }
            case '|': {
                if (has(1) && peek(1) == '|') {
                    emit(TokenKind::OrOr, cursor_, cursor_ + 2);
                    cursor_ += 2;
                } else if (has(1) && peek(1) == '=') {
                    emit(TokenKind::PipeAssign, cursor_, cursor_ + 2);
                    cursor_ += 2;
                } else {
                    emit(TokenKind::Pipe, cursor_, cursor_ + 1);
                    ++cursor_;
                }
                return;
            }
            case '<': {
                if (has(1) && peek(1) == '<') {
                    if (has(2) && peek(2) == '=') {
                        emit(TokenKind::ShlAssign, cursor_, cursor_ + 3);
                        cursor_ += 3;
                    } else {
                        emit(TokenKind::Shl, cursor_, cursor_ + 2);
                        cursor_ += 2;
                    }
                } else if (has(1) && peek(1) == '=') {
                    emit(TokenKind::LessEq, cursor_, cursor_ + 2);
                    cursor_ += 2;
                } else {
                    emit(TokenKind::Less, cursor_, cursor_ + 1);
                    ++cursor_;
                }
                return;
            }
            case '>': {
                if (has(1) && peek(1) == '>') {
                    if (has(2) && peek(2) == '=') {
                        emit(TokenKind::ShrAssign, cursor_, cursor_ + 3);
                        cursor_ += 3;
                    } else {
                        emit(TokenKind::Shr, cursor_, cursor_ + 2);
                        cursor_ += 2;
                    }
                } else if (has(1) && peek(1) == '=') {
                    emit(TokenKind::GreaterEq, cursor_, cursor_ + 2);
                    cursor_ += 2;
                } else {
                    emit(TokenKind::Greater, cursor_, cursor_ + 1);
                    ++cursor_;
                }
                return;
            }
            case '=': {
                if (has(1) && peek(1) == '=') {
                    emit(TokenKind::EqEq, cursor_, cursor_ + 2);
                    cursor_ += 2;
                } else {
                    emit(TokenKind::Assign, cursor_, cursor_ + 1);
                    ++cursor_;
                }
                return;
            }
            case '!': {
                if (has(1) && peek(1) == '=') {
                    emit(TokenKind::NotEq, cursor_, cursor_ + 2);
                    cursor_ += 2;
                } else {
                    emit(TokenKind::Not, cursor_, cursor_ + 1);
                    ++cursor_;
                }
                return;
            }
            case '\\':
                // Escapes are reserved for the deferred string/char
                // literals; any other backslash use is invalid.
                reportError(diag::DiagCode::LexerInvalidEscape, cursor_, cursor_ + 1,
                            "invalid escape sequence");
                ++cursor_;
                return;
            default:
                break;
        }

        // Non-ASCII bytes that do not begin a valid sequence are invalid
        // UTF-8; report and skip forward one byte (contract).
        if (static_cast<unsigned char>(c) >= 0x80) {
            reportError(diag::DiagCode::LexerInvalidUtf8, cursor_, cursor_ + 1,
                        "invalid UTF-8 sequence");
            ++cursor_;
            return;
        }
        reportError(diag::DiagCode::LexerInvalidCharacter, cursor_, cursor_ + 1,
                    "invalid character");
        ++cursor_;
    }

    void scanAssignOrPlain(TokenKind plain, TokenKind withAssign) {
        if (has(1) && peek(1) == '=') {
            emit(withAssign, cursor_, cursor_ + 2);
            cursor_ += 2;
        } else {
            emit(plain, cursor_, cursor_ + 1);
            ++cursor_;
        }
    }

    // Decodes one escape sequence at the cursor (positioned at the char
    // after the backslash). Appends the decoded byte(s) to `out` and
    // advances past the sequence. An unknown escape reports
    // LexerInvalidEscape and the character is taken literally (recovery).
    // Returns false when the input ended inside the sequence.
    bool decodeEscape(std::string& out) {
        if (cursor_ >= text_.size()) {
            return false;
        }
        const char c = text_[cursor_];
        const std::size_t escapeStart = cursor_ - 1;
        switch (c) {
            case 'n': out.push_back('\n'); ++cursor_; return true;
            case 't': out.push_back('\t'); ++cursor_; return true;
            case 'r': out.push_back('\r'); ++cursor_; return true;
            case '0': out.push_back('\0'); ++cursor_; return true;
            case '\\': out.push_back('\\'); ++cursor_; return true;
            case '"': out.push_back('"'); ++cursor_; return true;
            case '\'': out.push_back('\''); ++cursor_; return true;
            case 'x': {
                ++cursor_;
                const std::size_t digitsStart = cursor_;
                unsigned value = 0;
                while (cursor_ < text_.size() && isHexDigit(text_[cursor_]) &&
                       cursor_ - digitsStart < 2) {
                    value = value * 16u + hexDigitValue(text_[cursor_]);
                    ++cursor_;
                }
                if (cursor_ == digitsStart) {
                    reportError(diag::DiagCode::LexerInvalidEscape, escapeStart,
                                cursor_, "\\x escape requires a hex digit");
                    return true;  // no byte appended; parse continues
                }
                out.push_back(static_cast<char>(value));
                return true;
            }
            default: {
                reportError(diag::DiagCode::LexerInvalidEscape, escapeStart,
                            cursor_ + 1, "invalid escape sequence");
                out.push_back(c);  // taken literally (recovery)
                ++cursor_;
                return true;
            }
        }
    }

    void scanStringLiteral() {
        const std::size_t start = cursor_;
        ++cursor_;  // opening quote
        std::string value;
        bool terminated = false;
        while (cursor_ < text_.size()) {
            const char c = text_[cursor_];
            if (c == '"') {
                ++cursor_;
                terminated = true;
                break;
            }
            if (c == '\n') {
                break;  // unterminated: report at the newline
            }
            if (c == '\\') {
                ++cursor_;
                if (!decodeEscape(value)) {
                    break;
                }
                continue;
            }
            value.push_back(c);
            ++cursor_;
        }
        if (!terminated) {
            reportError(diag::DiagCode::LexerUnterminatedString, start, cursor_,
                        "unterminated string literal");
        }
        Token token;
        token.kind = TokenKind::StrLit;
        token.span = source::SourceSpan{
            file_, static_cast<std::uint32_t>(start),
            static_cast<std::uint32_t>(cursor_ - start)};
        token.text = text_.substr(start, cursor_ - start);
        token.strValue = std::move(value);
        tokens_.push_back(std::move(token));
    }

    void scanCharLiteral() {
        const std::size_t start = cursor_;
        ++cursor_;  // opening quote
        std::string content;
        bool terminated = false;
        while (cursor_ < text_.size()) {
            const char c = text_[cursor_];
            if (c == '\'') {
                ++cursor_;
                terminated = true;
                break;
            }
            if (c == '\n') {
                break;
            }
            if (c == '\\') {
                ++cursor_;
                if (!decodeEscape(content)) {
                    break;
                }
                continue;
            }
            content.push_back(c);
            ++cursor_;
        }
        std::uint64_t value = 0;
        if (!terminated) {
            reportError(diag::DiagCode::LexerMalformedCharLiteral, start, cursor_,
                        "unterminated char literal");
        } else if (content.size() != 1) {
            reportError(diag::DiagCode::LexerMalformedCharLiteral, start, cursor_,
                        "char literal must contain exactly one byte");
        } else {
            value = static_cast<unsigned char>(content[0]);
        }
        Token token;
        token.kind = TokenKind::CharLit;
        token.span = source::SourceSpan{
            file_, static_cast<std::uint32_t>(start),
            static_cast<std::uint32_t>(cursor_ - start)};
        token.text = text_.substr(start, cursor_ - start);
        token.intValue = value;
        tokens_.push_back(std::move(token));
    }

    void skipLineComment() {
        cursor_ += 2;
        while (cursor_ < text_.size() && text_[cursor_] != '\n') {
            ++cursor_;
        }
    }

    void skipBlockComment() {
        const std::size_t start = cursor_;
        cursor_ += 2;
        while (cursor_ + 1 < text_.size() &&
               !(text_[cursor_] == '*' && text_[cursor_ + 1] == '/')) {
            ++cursor_;
        }
        if (cursor_ + 1 < text_.size()) {
            cursor_ += 2;  // consumed "*/"
            return;
        }
        // No closing "*/" in the remainder: report and skip to end of file.
        reportError(diag::DiagCode::LexerUnterminatedComment, start, text_.size(),
                    "unterminated block comment");
        cursor_ = text_.size();
    }

    void scanIdentifier() {
        const std::size_t start = cursor_;
        while (cursor_ < text_.size()) {
            const char c = text_[cursor_];
            if (isIdentContinueAscii(c)) {
                ++cursor_;
                continue;
            }
            if (static_cast<unsigned char>(c) < 0x80) {
                break;  // ASCII byte that cannot continue the identifier
            }
            const std::size_t length = utf8SequenceLength(cursor_);
            if (length == 0) {
                break;  // invalid UTF-8 ends the token; the main loop reports
            }
            cursor_ += length;
        }
        const std::string_view word = text_.substr(start, cursor_ - start);
        for (const KeywordEntry& entry : kKeywords) {
            if (word == entry.spelling) {
                emit(entry.kind, start, cursor_);
                return;
            }
        }
        emit(TokenKind::Identifier, start, cursor_);
    }

    // True when the byte at the cursor invalidates a directly preceding
    // number (e.g. `123abc`, `0x1.5`, `1_0`).
    bool numberSuffixFollows() const noexcept {
        return cursor_ < text_.size() && isNumberWordByte(text_[cursor_]);
    }

    // Consumes the rest of a malformed number word and reports it; no
    // token is emitted (contract: skip forward to the end of the literal).
    void malformedNumber(std::size_t start) {
        while (numberSuffixFollows()) {
            const std::size_t length = utf8SequenceLength(cursor_);
            cursor_ += (length != 0) ? length : 1;
        }
        reportError(diag::DiagCode::LexerMalformedNumber, start, cursor_,
                    "malformed number literal");
    }

    void emitInt(std::size_t start, std::uint64_t value, Radix radix) {
        Token token;
        token.kind = TokenKind::IntLit;
        token.span = source::SourceSpan{
            file_, static_cast<std::uint32_t>(start),
            static_cast<std::uint32_t>(cursor_ - start)};
        token.text = text_.substr(start, cursor_ - start);
        token.intValue = value;
        token.radix = radix;
        tokens_.push_back(token);
    }

    // Classifies a from_chars result_out_of_range as overflow to infinity
    // or underflow to zero, via the decimal decade K of the value
    // (value = 0.D[j]D[j+1]... x 10^K). K >= 309 overflows double; smaller
    // out-of-range values underflow to zero.
    bool floatOverflowsToInfinity(std::size_t start, std::size_t end) const noexcept {
        long long exp10 = 0;
        std::size_t integerDigits = 0;
        std::size_t digitIndex = 0;
        std::size_t significantIndex = 0;
        bool haveSignificant = false;
        std::size_t i = start;
        for (; i < end; ++i) {
            const char c = text_[i];
            if (c == 'e' || c == 'E') {
                break;
            }
            if (c == '.') {
                continue;
            }
            if (!isAsciiDigit(c)) {
                return false;  // unreachable for scanned extents
            }
            if (!haveSignificant && c != '0') {
                haveSignificant = true;
                significantIndex = digitIndex;
            }
            ++digitIndex;
        }
        // Count integer-part digits (before the dot).
        for (std::size_t k = start; k < end; ++k) {
            const char c = text_[k];
            if (c == '.') {
                break;
            }
            if (c == 'e' || c == 'E') {
                break;
            }
            ++integerDigits;
        }
        if (i < end && (text_[i] == 'e' || text_[i] == 'E')) {
            ++i;
            bool negative = false;
            if (i < end && (text_[i] == '+' || text_[i] == '-')) {
                negative = text_[i] == '-';
                ++i;
            }
            for (; i < end; ++i) {
                if (!isAsciiDigit(text_[i])) {
                    break;
                }
                // Symmetric clamp: a 19+ digit negative exponent must not
                // overflow the signed accumulator; past the cap the decade
                // is far from the 309 boundary either way.
                if (exp10 > -1000000 && exp10 < 1000000) {
                    exp10 = exp10 * 10 + (negative ? -1 : 1) *
                                             (text_[i] - '0');
                }
            }
        }
        if (!haveSignificant) {
            return false;  // zero value never overflows
        }
        const long long decade =
            exp10 + static_cast<long long>(integerDigits) -
            static_cast<long long>(significantIndex);
        return decade >= 309;
    }

    void emitFloat(std::size_t start) {
        double value = 0.0;
        const char* first = text_.data() + start;
        const char* last = text_.data() + cursor_;
        const std::from_chars_result result =
            std::from_chars(first, last, value);
        if (result.ec == std::errc::result_out_of_range) {
            value = floatOverflowsToInfinity(start, cursor_)
                        ? std::numeric_limits<double>::infinity()
                        : 0.0;
        }
        Token token;
        token.kind = TokenKind::FloatLit;
        token.span = source::SourceSpan{
            file_, static_cast<std::uint32_t>(start),
            static_cast<std::uint32_t>(cursor_ - start)};
        token.text = text_.substr(start, cursor_ - start);
        token.floatValue = value;
        tokens_.push_back(token);
    }

    void scanNumber() {
        const std::size_t start = cursor_;

        // Hex integer: 0x/0X prefix, at least one hex digit.
        if (text_[cursor_] == '0' && has(1) &&
            (peek(1) == 'x' || peek(1) == 'X')) {
            cursor_ += 2;
            const std::size_t digitsStart = cursor_;
            std::uint64_t value = 0;
            bool overflow = false;
            while (cursor_ < text_.size() && isHexDigit(text_[cursor_])) {
                accumulateDigit(value, hexDigitValue(text_[cursor_]), 16u,
                                overflow);
                ++cursor_;
            }
            if (cursor_ == digitsStart || numberSuffixFollows()) {
                malformedNumber(start);
                return;
            }
            if (overflow) {
                reportError(diag::DiagCode::LexerMalformedNumber, start, cursor_,
                            "integer literal out of range");
                value = kUInt64Max;  // saturated; token still emitted
            }
            emitInt(start, value, Radix::Hex);
            return;
        }

        // Binary integer: 0b/0B prefix, at least one binary digit.
        if (text_[cursor_] == '0' && has(1) &&
            (peek(1) == 'b' || peek(1) == 'B')) {
            cursor_ += 2;
            const std::size_t digitsStart = cursor_;
            std::uint64_t value = 0;
            bool overflow = false;
            while (cursor_ < text_.size() &&
                   (text_[cursor_] == '0' || text_[cursor_] == '1')) {
                accumulateDigit(value,
                                static_cast<unsigned>(text_[cursor_] - '0'),
                                2u, overflow);
                ++cursor_;
            }
            if (cursor_ == digitsStart || numberSuffixFollows()) {
                malformedNumber(start);
                return;
            }
            if (overflow) {
                reportError(diag::DiagCode::LexerMalformedNumber, start, cursor_,
                            "integer literal out of range");
                value = kUInt64Max;  // saturated; token still emitted
            }
            emitInt(start, value, Radix::Binary);
            return;
        }

        bool isFloat = false;
        if (text_[cursor_] == '.') {
            // Leading-dot float: '.' followed by a digit (scanToken guard).
            isFloat = true;
            ++cursor_;
            while (cursor_ < text_.size() && isAsciiDigit(text_[cursor_])) {
                ++cursor_;
            }
        } else {
            while (cursor_ < text_.size() && isAsciiDigit(text_[cursor_])) {
                ++cursor_;
            }
            if (cursor_ < text_.size() && text_[cursor_] == '.') {
                isFloat = true;  // trailing dot allowed: `1.` is 1.0
                ++cursor_;
                while (cursor_ < text_.size() &&
                       isAsciiDigit(text_[cursor_])) {
                    ++cursor_;
                }
            }
        }
        if (cursor_ < text_.size() &&
            (text_[cursor_] == 'e' || text_[cursor_] == 'E')) {
            const std::size_t save = cursor_;
            ++cursor_;
            bool signConsumed = false;
            if (cursor_ < text_.size() &&
                (text_[cursor_] == '+' || text_[cursor_] == '-')) {
                ++cursor_;
                signConsumed = true;
            }
            if (cursor_ < text_.size() && isAsciiDigit(text_[cursor_])) {
                isFloat = true;
                while (cursor_ < text_.size() &&
                       isAsciiDigit(text_[cursor_])) {
                    ++cursor_;
                }
            } else if (signConsumed) {
                // Signed exponent with no digits: the maximal number word is
                // malformed through the sign; consume and report the whole
                // word ("1e+" is one malformed literal, not "1e" + "+").
                malformedNumber(start);
                return;
            } else {
                cursor_ = save;  // 'e' begins something else (suffix check)
            }
        }
        if (numberSuffixFollows()) {
            malformedNumber(start);
            return;
        }
        if (isFloat) {
            emitFloat(start);
            return;
        }

        std::uint64_t value = 0;
        bool overflow = false;
        for (std::size_t i = start; i < cursor_; ++i) {
            accumulateDigit(value, static_cast<unsigned>(text_[i] - '0'),
                            10u, overflow);
        }
        if (overflow) {
            reportError(diag::DiagCode::LexerMalformedNumber, start, cursor_,
                        "integer literal out of range");
            value = kUInt64Max;  // saturated; token still emitted
        }
        emitInt(start, value, Radix::Decimal);
    }
};

constexpr std::string_view kindName(TokenKind kind) noexcept {
    switch (kind) {
        case TokenKind::IntLit: return "IntLit";
        case TokenKind::FloatLit: return "FloatLit";
        case TokenKind::True: return "True";
        case TokenKind::False: return "False";
        case TokenKind::Null: return "Null";
        case TokenKind::StrLit: return "StrLit";
        case TokenKind::CharLit: return "CharLit";
        case TokenKind::Identifier: return "Identifier";
        case TokenKind::KwVoid: return "KwVoid";
        case TokenKind::KwBool: return "KwBool";
        case TokenKind::KwI8: return "KwI8";
        case TokenKind::KwI16: return "KwI16";
        case TokenKind::KwI32: return "KwI32";
        case TokenKind::KwI64: return "KwI64";
        case TokenKind::KwU8: return "KwU8";
        case TokenKind::KwU16: return "KwU16";
        case TokenKind::KwU32: return "KwU32";
        case TokenKind::KwU64: return "KwU64";
        case TokenKind::KwF32: return "KwF32";
        case TokenKind::KwF64: return "KwF64";
        case TokenKind::KwSize: return "KwSize";
        case TokenKind::KwUintptr: return "KwUintptr";
        case TokenKind::KwStruct: return "KwStruct";
        case TokenKind::KwUnion: return "KwUnion";
        case TokenKind::KwEnum: return "KwEnum";
        case TokenKind::KwType: return "KwType";
        case TokenKind::KwDistinct: return "KwDistinct";
        case TokenKind::KwIf: return "KwIf";
        case TokenKind::KwElse: return "KwElse";
        case TokenKind::KwWhile: return "KwWhile";
        case TokenKind::KwFor: return "KwFor";
        case TokenKind::KwReturn: return "KwReturn";
        case TokenKind::KwBreak: return "KwBreak";
        case TokenKind::KwContinue: return "KwContinue";
        case TokenKind::KwConst: return "KwConst";
        case TokenKind::KwAuto: return "KwAuto";
        case TokenKind::KwAs: return "KwAs";
        case TokenKind::KwExtern: return "KwExtern";
        case TokenKind::LParen: return "LParen";
        case TokenKind::RParen: return "RParen";
        case TokenKind::LBrace: return "LBrace";
        case TokenKind::RBrace: return "RBrace";
        case TokenKind::LBracket: return "LBracket";
        case TokenKind::RBracket: return "RBracket";
        case TokenKind::Semicolon: return "Semicolon";
        case TokenKind::Comma: return "Comma";
        case TokenKind::Dot: return "Dot";
        case TokenKind::Plus: return "Plus";
        case TokenKind::Minus: return "Minus";
        case TokenKind::Star: return "Star";
        case TokenKind::Slash: return "Slash";
        case TokenKind::Percent: return "Percent";
        case TokenKind::Amp: return "Amp";
        case TokenKind::Pipe: return "Pipe";
        case TokenKind::Caret: return "Caret";
        case TokenKind::Tilde: return "Tilde";
        case TokenKind::Less: return "Less";
        case TokenKind::Greater: return "Greater";
        case TokenKind::LessEq: return "LessEq";
        case TokenKind::GreaterEq: return "GreaterEq";
        case TokenKind::EqEq: return "EqEq";
        case TokenKind::NotEq: return "NotEq";
        case TokenKind::Assign: return "Assign";
        case TokenKind::Not: return "Not";
        case TokenKind::PlusAssign: return "PlusAssign";
        case TokenKind::MinusAssign: return "MinusAssign";
        case TokenKind::StarAssign: return "StarAssign";
        case TokenKind::SlashAssign: return "SlashAssign";
        case TokenKind::PercentAssign: return "PercentAssign";
        case TokenKind::AmpAssign: return "AmpAssign";
        case TokenKind::PipeAssign: return "PipeAssign";
        case TokenKind::CaretAssign: return "CaretAssign";
        case TokenKind::ShlAssign: return "ShlAssign";
        case TokenKind::ShrAssign: return "ShrAssign";
        case TokenKind::Shl: return "Shl";
        case TokenKind::Shr: return "Shr";
        case TokenKind::AndAnd: return "AndAnd";
        case TokenKind::OrOr: return "OrOr";
        case TokenKind::Unknown: return "Unknown";
        case TokenKind::Eof: return "Eof";
    }
    return "Unknown";
}

constexpr std::string_view radixName(Radix radix) noexcept {
    switch (radix) {
        case Radix::Decimal: return "decimal";
        case Radix::Hex: return "hex";
        case Radix::Binary: return "binary";
    }
    return "decimal";
}

// Shortest round-trip rendering (std::to_chars), deterministic under the
// pinned toolchain (g++ 14.2, docs/decisions.md build facts).
std::string formatDouble(double value) {
    char buffer[48];
    const std::to_chars_result result =
        std::to_chars(buffer, buffer + sizeof(buffer), value);
    if (result.ec != std::errc{}) {
        return "0";  // unreachable for finite/inf doubles in [0, inf)
    }
    return std::string(buffer, result.ptr);
}

// Deterministic rendering of string-literal bytes for dumps and golden
// tests: printable ASCII as-is, the documented escapes reversed, every
// other byte as \xNN. Exported through token.hpp as debugEscapeBytes for
// the AST and IR dump surfaces (one shared format, not per-stage copies).
std::string escapeBytes(std::string_view bytes) {
    std::string out;
    out.push_back('"');
    for (const char c : bytes) {
        switch (c) {
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            case '\r': out += "\\r"; break;
            case '\0': out += "\\0"; break;
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            default: {
                const auto byte = static_cast<unsigned char>(c);
                if (byte >= 0x20 && byte < 0x7F) {
                    out.push_back(c);
                } else {
                    constexpr char kHex[] = "0123456789ABCDEF";
                    out += "\\x";
                    out.push_back(kHex[byte >> 4]);
                    out.push_back(kHex[byte & 0xF]);
                }
                break;
            }
        }
    }
    out.push_back('"');
    return out;
}

}  // namespace

LexerOutput tokenize(const source::SourceManager& manager, source::FileId file,
                     diag::DiagnosticEngine& engine) {
    Lexer lexer(manager, file, engine);
    return lexer.run();
}

// Deterministic token rendering used by golden tests and dumps:
//   Identifier 'name'   IntLit 42 decimal|hex|binary   FloatLit 1.5
//   <KindName> for every other kind (e.g. KwI32, ShlAssign, Eof).
std::string tokenDebugText(const Token& token) {
    switch (token.kind) {
        case TokenKind::Identifier:
            return "Identifier '" + std::string(token.text) + "'";
        case TokenKind::IntLit:
            return "IntLit " + std::to_string(token.intValue) + " " +
                   std::string(radixName(token.radix));
        case TokenKind::FloatLit:
            return "FloatLit " + formatDouble(token.floatValue);
        case TokenKind::CharLit:
            return "CharLit " + std::to_string(token.intValue);
        case TokenKind::StrLit:
            return "StrLit " + escapeBytes(token.strValue);
        default:
            return std::string(kindName(token.kind));
    }
}

std::string debugEscapeBytes(std::string_view bytes) {
    return escapeBytes(bytes);
}

}  // namespace infinity::frontend
