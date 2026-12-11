#include "source.hpp"

#include <algorithm>

namespace qy {

SourceFile::SourceFile(std::string path, std::string text, uint32_t base)
    : path_(std::move(path)), text_(std::move(text)), base_(base) {
    line_starts_.push_back(0);
    for (uint32_t i = 0; i < text_.size(); ++i) {
        if (text_[i] == '\n') line_starts_.push_back(i + 1);
    }
}

uint32_t SourceFile::line_of(uint32_t offset) const {
    auto it = std::upper_bound(line_starts_.begin(), line_starts_.end(), offset);
    return static_cast<uint32_t>(it - line_starts_.begin());
}

SourceFile::LineCol SourceFile::line_col(uint32_t global) const {
    uint32_t offset = global - base_;
    uint32_t line = line_of(offset);
    uint32_t col = 1;
    for (uint32_t i = line_starts_[line - 1]; i < offset && i < text_.size(); ++i) {
        // UTF-8 이어지는 바이트(10xxxxxx)는 세지 않는다
        if ((static_cast<unsigned char>(text_[i]) & 0xC0) != 0x80) ++col;
    }
    return {line, col};
}

std::string_view SourceFile::line_text(uint32_t line) const {
    uint32_t start = line_starts_[line - 1];
    uint32_t end = line < line_starts_.size() ? line_starts_[line] - 1
                                              : static_cast<uint32_t>(text_.size());
    if (end > start && text_[end - 1] == '\r') --end;
    return std::string_view(text_).substr(start, end - start);
}

const SourceFile& SourceMap::add(std::string path, std::string text) {
    uint32_t size = static_cast<uint32_t>(text.size());
    files_.push_back(std::make_unique<SourceFile>(std::move(path), std::move(text), next_base_));
    next_base_ += size + 1;  // 파일 끝 위치(EOF)도 그 파일에 속하도록 한 칸 띄운다
    return *files_.back();
}

int SourceMap::index_of(uint32_t offset) const {
    for (size_t i = 0; i < files_.size(); ++i) {
        if (files_[i]->contains(offset)) return static_cast<int>(i);
    }
    return 0;
}

const SourceFile& SourceMap::find(uint32_t offset) const { return *files_[index_of(offset)]; }

}  // namespace qy
