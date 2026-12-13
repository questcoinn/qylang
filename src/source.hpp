// 소스 파일과 위치 정보.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace qy {

// 소스 안의 바이트 범위 [start, end).
// 여러 파일을 한 번에 컴파일하므로 위치는 SourceMap 전체에서의 오프셋이다. 파일마다 겹치지 않는
// 구간을 주므로 위치만으로 어느 파일인지 알 수 있다.
struct Span {
    uint32_t start = 0;
    uint32_t end = 0;
};

class SourceFile {
public:
    // 줄과 열은 1부터 센다. 열은 바이트가 아니라 유니코드 코드 포인트 단위다.
    struct LineCol {
        uint32_t line;
        uint32_t col;
    };

    // base: 이 파일의 첫 바이트가 갖는 전체 오프셋
    SourceFile(std::string path, std::string text, uint32_t base = 0);

    const std::string& path() const { return path_; }
    std::string_view text() const { return text_; }  // 인덱스는 파일 안 오프셋 (전체 오프셋 - base())
    uint32_t base() const { return base_; }
    bool contains(uint32_t offset) const { return offset >= base_ && offset <= base_ + text_.size(); }

    // 아래 함수의 오프셋은 모두 전체 오프셋이다
    LineCol line_col(uint32_t offset) const;
    uint32_t line_start(uint32_t line) const { return base_ + line_starts_[line - 1]; }
    uint32_t line_count() const { return static_cast<uint32_t>(line_starts_.size()); }
    // 줄 끝의 '\n', '\r\n'은 빼고 돌려준다
    std::string_view line_text(uint32_t line) const;

private:
    uint32_t line_of(uint32_t offset) const;

    std::string path_;
    std::string text_;
    uint32_t base_;
    std::vector<uint32_t> line_starts_;  // 파일 안 오프셋
};

// 컴파일하는 모든 소스 파일. 먼저 넣은 파일이 앞쪽 오프셋을 차지한다.
class SourceMap {
public:
    const SourceFile& add(std::string path, std::string text);
    // offset이 속한 파일. 파일이 없으면 첫 파일
    const SourceFile& find(uint32_t offset) const;
    int index_of(uint32_t offset) const;
    const SourceFile& at(size_t i) const { return *files_[i]; }
    size_t size() const { return files_.size(); }

private:
    std::vector<std::unique_ptr<SourceFile>> files_;
    uint32_t next_base_ = 0;
};

// UTF-8 첫 바이트로 이 문자가 몇 바이트인지 계산한다. 잘못된 바이트는 1로 본다.
inline size_t utf8_char_len(unsigned char lead) {
    if (lead >= 0xF0) return 4;
    if (lead >= 0xE0) return 3;
    if (lead >= 0xC0) return 2;
    return 1;
}

}  // namespace qy
