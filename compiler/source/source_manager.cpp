#include "compiler/source/source_manager.hpp"

#include <algorithm>

namespace infinity::source {

FileId SourceManager::addFile(std::string name, std::string contents) {
    FileRecord record;
    record.name = std::move(name);
    record.contents = std::move(contents);
    // Byte offset of every line start; line 1 always starts at 0.
    record.lineStarts.push_back(0);
    for (std::size_t i = 0; i < record.contents.size(); ++i) {
        if (record.contents[i] == '\n') {
            record.lineStarts.push_back(static_cast<std::uint32_t>(i + 1));
        }
    }
    const auto id = static_cast<FileId>(files_.size() + 1);
    files_.push_back(std::move(record));
    return id;
}

std::uint32_t SourceManager::fileCount() const noexcept {
    return static_cast<std::uint32_t>(files_.size());
}

std::string_view SourceManager::fileName(FileId id) const noexcept {
    const std::size_t index = static_cast<std::size_t>(id);
    if (index == 0 || index > files_.size()) {
        return {};
    }
    return files_[index - 1].name;
}

std::string_view SourceManager::fileContents(FileId id) const noexcept {
    const std::size_t index = static_cast<std::size_t>(id);
    if (index == 0 || index > files_.size()) {
        return {};
    }
    return files_[index - 1].contents;
}

SourceLocation SourceManager::locate(FileId id, std::uint32_t offset) const noexcept {
    const std::size_t index = static_cast<std::size_t>(id);
    if (index == 0 || index > files_.size()) {
        return {};
    }
    const FileRecord& file = files_[index - 1];
    std::uint32_t bounded = offset;
    if (bounded > file.contents.size()) {
        bounded = static_cast<std::uint32_t>(file.contents.size());
    }
    // First line start strictly greater than `bounded`, minus one.
    const auto it = std::upper_bound(file.lineStarts.begin(), file.lineStarts.end(), bounded);
    const std::size_t lineIndex = static_cast<std::size_t>(it - file.lineStarts.begin()) - 1;
    SourceLocation location;
    location.line = static_cast<std::uint32_t>(lineIndex + 1);
    location.column = bounded - file.lineStarts[lineIndex] + 1;
    return location;
}

std::string_view SourceManager::lineText(FileId id, std::uint32_t offset) const noexcept {
    const std::size_t index = static_cast<std::size_t>(id);
    if (index == 0 || index > files_.size()) {
        return {};
    }
    const FileRecord& file = files_[index - 1];
    std::uint32_t bounded = offset;
    if (bounded > file.contents.size()) {
        bounded = static_cast<std::uint32_t>(file.contents.size());
    }
    const auto startIt = std::upper_bound(file.lineStarts.begin(), file.lineStarts.end(), bounded);
    const std::size_t lineIndex = static_cast<std::size_t>(startIt - file.lineStarts.begin()) - 1;
    const std::size_t begin = file.lineStarts[lineIndex];
    const std::string& text = file.contents;
    std::size_t end = text.find('\n', begin);
    if (end == std::string::npos) {
        end = text.size();
    }
    return std::string_view(text).substr(begin, end - begin);
}

std::string formatSpan(const SourceManager& manager, const SourceSpan& span) {
    if (!span.valid()) {
        return "<unknown>";
    }
    const SourceLocation location = manager.locate(span.file, span.offset);
    return std::string(manager.fileName(span.file)) + ":" +
           std::to_string(location.line) + ":" + std::to_string(location.column);
}

}  // namespace infinity::source
