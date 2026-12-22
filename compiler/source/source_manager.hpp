// INFINITY compiler source manager.
// Contract basis: INFINITY Design Document v0.4 §10.3 (source manager subsystem)
// and §40.1 (source identity: every declaration and expression has source-file
// identity and source-range provenance).
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace infinity::source {

enum class FileId : std::uint32_t { Invalid = 0 };

// A half-open byte span [offset, offset + length) in one source file.
struct SourceSpan {
    FileId file{FileId::Invalid};
    std::uint32_t offset{0};
    std::uint32_t length{0};

    [[nodiscard]] bool valid() const noexcept { return file != FileId::Invalid; }
    bool operator==(const SourceSpan&) const noexcept = default;
};

struct SourceLocation {
    std::uint32_t line{1};    // 1-based
    std::uint32_t column{1};  // 1-based
};

// Owns source buffers and resolves spans to line/column positions.
// RAII owner of all file text; FileId values index the owned records and
// stay valid for the lifetime of the manager.
class SourceManager {
public:
    // Registers a file and returns its identity. Contents are copied.
    FileId addFile(std::string name, std::string contents);

    [[nodiscard]] std::uint32_t fileCount() const noexcept;

    // Both accessors return empty views for an invalid FileId.
    [[nodiscard]] std::string_view fileName(FileId) const noexcept;
    [[nodiscard]] std::string_view fileContents(FileId) const noexcept;

    // Line/column of a byte offset (1-based). offset must be within the file.
    [[nodiscard]] SourceLocation locate(FileId, std::uint32_t offset) const noexcept;

    // Text of the line containing offset, without the trailing newline.
    // Returns an empty view for an invalid file.
    [[nodiscard]] std::string_view lineText(FileId, std::uint32_t offset) const noexcept;

private:
    struct FileRecord {
        std::string name;
        std::string contents;
        std::vector<std::uint32_t> lineStarts;  // byte offset of each line start
    };
    std::vector<FileRecord> files_;  // FileId N indexes files_[N-1]
};

// Deterministic one-line span rendering: "name.inf:3:14".
[[nodiscard]] std::string formatSpan(const SourceManager&, const SourceSpan&);

}  // namespace infinity::source
