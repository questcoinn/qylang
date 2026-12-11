// 컴파일 에러 출력.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "source.hpp"

namespace qy {

// 에러를 모아 두었다가 flush()에서 소스 위치 순으로 출력한다.
// lexer 에러와 파서 에러가 섞여도 파일 위에서 아래 순서로 보이게 하기 위해서다.
class Diagnostics {
public:
    explicit Diagnostics(const SourceFile& src) : src_(src) {}
    ~Diagnostics() { flush(); }

    Diagnostics(const Diagnostics&) = delete;
    Diagnostics& operator=(const Diagnostics&) = delete;

    // 위치가 있는 에러. 출력할 때 해당 줄과 밑줄(^)을 같이 보여 준다.
    //
    //   foo.qy:2:16: 에러: ')' 필요 (현재: '}')
    //    2 |     print(1 + 2
    //      |                ^
    void error(Span span, std::string_view message);

    // 특정 위치가 없는 에러 (예: main 함수가 없음). 위치가 있는 에러 뒤에 출력한다.
    void error(std::string_view message);

    // 모아 둔 에러를 표준 에러에 출력하고 비운다. 에러 개수는 유지한다.
    void flush();

    size_t error_count() const { return errors_; }
    bool has_errors() const { return errors_ > 0; }

private:
    struct Entry {
        bool has_loc;
        uint32_t offset;
        std::string text;
    };

    std::string render(Span span, std::string_view message) const;

    const SourceFile& src_;
    std::vector<Entry> pending_;
    size_t errors_ = 0;
};

}  // namespace qy
