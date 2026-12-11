#include "source.hpp"

#include <algorithm>

namespace qy {

SourceFile::SourceFile(std::string path, std::string text)
    : path_(std::move(path)), text_(std::move(text)) {
    line_starts_.push_back(0);
    for (uint32_t i = 0; i < text_.size(); ++i) {
        if (text_[i] == '\n') line_starts_.push_back(i + 1);
    }
}

uint32_t SourceFile::line_of(uint32_t offset) const {
    auto it = std::upper_bound(line_starts_.begin(), line_starts_.end(), offset);
    return static_cast<uint32_t>(it - line_starts_.begin());
}

SourceFile::LineCol SourceFile::line_col(uint32_t offset) const {
    uint32_t line = line_of(offset);
    uint32_t col = 1;
    for (uint32_t i = line_start(line); i < offset && i < text_.size(); ++i) {
        // UTF-8 이어지는 바이트(10xxxxxx)는 세지 않는다
        if ((static_cast<unsigned char>(text_[i]) & 0xC0) != 0x80) ++col;
    }
    return {line, col};
}

std::string_view SourceFile::line_text(uint32_t line) const {
    uint32_t start = line_start(line);
    uint32_t end = line < line_starts_.size() ? line_starts_[line] - 1
                                              : static_cast<uint32_t>(text_.size());
    if (end > start && text_[end - 1] == '\r') --end;
    return std::string_view(text_).substr(start, end - start);
}

}  // namespace qy
