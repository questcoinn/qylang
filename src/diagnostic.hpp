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
    // 보고된 메시지 하나. 위치가 없는 에러는 has_loc이 false다.
    struct Message {
        bool is_warning;
        bool has_loc;
        Span span;
        std::string message;
        std::string help;
    };

    explicit Diagnostics(const SourceMap& sources) : sources_(sources) {}
    ~Diagnostics() { flush(); }

    Diagnostics(const Diagnostics&) = delete;
    Diagnostics& operator=(const Diagnostics&) = delete;

    // 위치가 있는 에러. 해당 줄, 밑줄(^), 도움말 줄을 함께 출력한다 (docs/spec/diagnostics.md).
    void error(Span span, std::string_view message, std::string_view help = {});

    // 특정 위치가 없는 에러 (예: main 함수가 없음). 위치가 있는 에러 뒤에 출력한다.
    void error(std::string_view message);

    // 경고. 컴파일은 계속한다. 에러가 하나라도 있으면 flush()에서 경고는 출력하지 않는다.
    void warning(Span span, std::string_view message, std::string_view help = {});

    // 모아 둔 메시지를 표준 에러에 출력하고 비운다. 개수는 유지한다.
    void flush();

    // 모아 둔 메시지를 출력하지 않고 소스 위치 순으로 돌려준 뒤 비운다. 에러가 있어도 경고를 빼지 않는다.
    // 에디터(LSP)가 메시지를 직접 보여 줄 때 쓴다.
    std::vector<Message> take();

    size_t error_count() const { return errors_; }
    size_t warning_count() const { return warnings_; }
    bool has_errors() const { return errors_ > 0; }

private:
    void sort_pending();
    std::string render(const Message& m) const;

    const SourceMap& sources_;
    std::vector<Message> pending_;
    size_t errors_ = 0;
    size_t warnings_ = 0;
};

}  // namespace qy
