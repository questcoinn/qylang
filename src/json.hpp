// LSP 메시지를 위한 작은 JSON 값, 읽기, 쓰기. 외부 라이브러리를 쓰지 않는다 (docs/internals/lsp.md).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace qy::json {

class Value {
public:
    enum class Kind { Null, Bool, Number, String, Array, Object };

    Value() = default;
    Value(std::nullptr_t) {}
    Value(bool b) : kind_(Kind::Bool), bool_(b) {}
    Value(int n) : kind_(Kind::Number), number_(n) {}
    Value(int64_t n) : kind_(Kind::Number), number_(static_cast<double>(n)) {}
    Value(uint32_t n) : kind_(Kind::Number), number_(n) {}
    Value(double n) : kind_(Kind::Number), number_(n) {}
    Value(const char* s) : kind_(Kind::String), string_(s) {}
    Value(std::string s) : kind_(Kind::String), string_(std::move(s)) {}

    static Value array() { Value v; v.kind_ = Kind::Array; return v; }
    static Value object() { Value v; v.kind_ = Kind::Object; return v; }

    Kind kind() const { return kind_; }
    bool is_null() const { return kind_ == Kind::Null; }

    // 종류가 다르면 nullptr
    const std::string* as_string() const { return kind_ == Kind::String ? &string_ : nullptr; }
    std::optional<double> as_number() const { return kind_ == Kind::Number ? std::optional(number_) : std::nullopt; }
    // 객체의 필드. 객체가 아니거나 필드가 없으면 nullptr
    const Value* get(std::string_view key) const;

    // 배열의 마지막 원소. 배열이 아니거나 비었으면 nullptr
    const Value* last() const { return kind_ == Kind::Array && !items_.empty() ? &items_.back() : nullptr; }

    // 배열에 덧붙인다
    Value& push(Value v);
    // 객체에 필드를 넣는다. 같은 이름이 있으면 바꾼다. 넣은 순서대로 출력한다
    Value& set(std::string key, Value v);

    // 공백 없이 한 줄로 쓴다
    std::string dump() const;

private:
    // 객체의 필드: (이름, 값). 클래스 밖에서 정의하는 구조체로 두면 안 된다.
    // 클래스 안의 인라인 생성자가 vector<Member>의 소멸자를 만드는데, 그때 Member가 불완전 타입이라
    // 새 libc++(Apple clang 21)가 컴파일을 거부한다. pair는 클래스 안에서 바로 완전한 타입이다
    using Member = std::pair<std::string, Value>;
    void dump_to(std::string& out) const;

    Kind kind_ = Kind::Null;
    bool bool_ = false;
    double number_ = 0;
    std::string string_;
    std::vector<Value> items_;
    std::vector<Member> members_;
};

// 문법이 틀렸으면 nullopt
std::optional<Value> parse(std::string_view text);

}  // namespace qy::json
