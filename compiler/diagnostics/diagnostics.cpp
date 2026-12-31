#include "compiler/diagnostics/diagnostics.hpp"

#include <string>
#include <string_view>

namespace infinity::diag {

namespace {

std::string_view severityName(Severity severity) noexcept {
    switch (severity) {
        case Severity::Note: return "note";
        case Severity::Warning: return "warning";
        case Severity::Error: return "error";
        case Severity::Ice: return "internal-error";
    }
    return "error";
}

std::string jsonEscape(std::string_view text) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: {
                const auto byte = static_cast<unsigned char>(c);
                if (byte < 0x20 || byte >= 0x80) {
                    // Control bytes and every non-ASCII byte (the input may
                    // be non-UTF-8) escape as \u00XX so machine output is
                    // always valid JSON (a raw >=0x80 byte is not a JSON
                    // text character even when it is not valid UTF-8).
                    out += "\\u00";
                    out += kHex[(byte >> 4) & 0xF];
                    out += kHex[byte & 0xF];
                } else {
                    out += c;
                }
            }
        }
    }
    return out;
}

}  // namespace

void DiagnosticEngine::report(Diagnostic diagnostic) {
    if (budgetExhausted_) {
        return;
    }
    // Consecutive identical diagnostics are suppressed (header contract);
    // identity includes the notes, so otherwise-identical diagnostics with
    // different notes are both kept (DiagnosticNote has no operator==, so
    // the comparison is field-wise below).
    if (!entries_.empty()) {
        const Diagnostic& last = entries_.back();
        if (last.severity == diagnostic.severity && last.code == diagnostic.code &&
            last.span == diagnostic.span && last.message == diagnostic.message) {
            const auto notesEqual = [](const std::vector<DiagnosticNote>& a,
                                        const std::vector<DiagnosticNote>& b) {
                if (a.size() != b.size()) {
                    return false;
                }
                for (std::size_t i = 0; i < a.size(); ++i) {
                    if (!(a[i].span == b[i].span) || a[i].message != b[i].message) {
                        return false;
                    }
                }
                return true;
            };
            if (notesEqual(last.notes, diagnostic.notes)) {
                suppressedDuplicate_ = true;
                return;
            }
        }
    }
    if (diagnostic.severity == Severity::Error || diagnostic.severity == Severity::Ice) {
        ++errors_;
    }
    entries_.push_back(std::move(diagnostic));
    if (errors_ >= kMaxErrors) {
        budgetExhausted_ = true;
    }
}

void DiagnosticEngine::report(Severity severity, DiagCode code, source::SourceSpan span,
                             std::string message, std::vector<DiagnosticNote> notes) {
    Diagnostic diagnostic;
    diagnostic.severity = severity;
    diagnostic.code = code;
    diagnostic.span = span;
    diagnostic.message = std::move(message);
    diagnostic.notes = std::move(notes);
    report(std::move(diagnostic));
}

bool DiagnosticEngine::hasErrors() const noexcept { return errors_ > 0; }
std::size_t DiagnosticEngine::errorCount() const noexcept { return errors_; }
const std::vector<Diagnostic>& DiagnosticEngine::all() const noexcept { return entries_; }
bool DiagnosticEngine::budgetExhausted() const noexcept { return budgetExhausted_; }

std::string DiagnosticEngine::formatHuman(const source::SourceManager& manager) const {
    std::string out;
    for (const Diagnostic& entry : entries_) {
        out += source::formatSpan(manager, entry.span);
        out += ": ";
        out += severityName(entry.severity);
        out += "[E" + std::to_string(static_cast<std::uint32_t>(entry.code)) + "]: ";
        out += entry.message;
        out += '\n';
        for (const DiagnosticNote& note : entry.notes) {
            out += "    note: ";
            out += source::formatSpan(manager, note.span);
            out += ": ";
            out += note.message;
            out += '\n';
        }
    }
    if (suppressedDuplicate_) {
        out += "    note: consecutive duplicate diagnostics suppressed\n";
    }
    if (budgetExhausted_) {
        out += "    note: error budget exhausted; further diagnostics suppressed\n";
    }
    return out;
}

std::string DiagnosticEngine::formatMachine(const source::SourceManager& manager) const {
    std::string out;
    for (const Diagnostic& entry : entries_) {
        source::SourceLocation location{};
        std::string file;
        if (entry.span.valid()) {
            location = manager.locate(entry.span.file, entry.span.offset);
            file = std::string(manager.fileName(entry.span.file));
        }
        out += "{\"severity\":\"" + std::string(severityName(entry.severity)) + "\"";
        out += ",\"code\":\"E" + std::to_string(static_cast<std::uint32_t>(entry.code)) + "\"";
        out += ",\"file\":\"" + jsonEscape(file) + "\"";
        out += ",\"line\":" + std::to_string(location.line);
        out += ",\"column\":" + std::to_string(location.column);
        out += ",\"length\":" + std::to_string(entry.span.length);
        out += ",\"message\":\"" + jsonEscape(entry.message) + "\"";
        out += ",\"notes\":[";
        for (std::size_t i = 0; i < entry.notes.size(); ++i) {
            const DiagnosticNote& note = entry.notes[i];
            source::SourceLocation noteLocation{};
            std::string noteFile;
            if (note.span.valid()) {
                noteLocation = manager.locate(note.span.file, note.span.offset);
                noteFile = std::string(manager.fileName(note.span.file));
            }
            if (i != 0) {
                out += ',';
            }
            out += "{\"file\":\"" + jsonEscape(noteFile) + "\"";
            out += ",\"line\":" + std::to_string(noteLocation.line);
            out += ",\"column\":" + std::to_string(noteLocation.column);
            out += ",\"message\":\"" + jsonEscape(note.message) + "\"}";
        }
        out += "]}\n";
    }
    return out;
}

}  // namespace infinity::diag
