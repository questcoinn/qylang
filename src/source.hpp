// 소스 파일과 위치 정보.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace qy {

// 소스 안의 바이트 범위 [start, end)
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

    SourceFile(std::string path, std::string text);

    const std::string& path() const { return path_; }
    std::string_view text() const { return text_; }

    LineCol line_col(uint32_t offset) const;
    uint32_t line_start(uint32_t line) const { return line_starts_[line - 1]; }
    // 줄 끝의 '\n', '\r\n'은 빼고 돌려준다
    std::string_view line_text(uint32_t line) const;

private:
    uint32_t line_of(uint32_t offset) const;

    std::string path_;
    std::string text_;
    std::vector<uint32_t> line_starts_;
};

// UTF-8 첫 바이트로 이 문자가 몇 바이트인지 계산한다. 잘못된 바이트는 1로 본다.
inline size_t utf8_char_len(unsigned char lead) {
    if (lead >= 0xF0) return 4;
    if (lead >= 0xE0) return 3;
    if (lead >= 0xC0) return 2;
    return 1;
}

}  // namespace qy
