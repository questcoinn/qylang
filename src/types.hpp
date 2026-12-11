// qylang 타입.
//
// 2단계에는 기본 타입만 있어서 열거형으로 충분하다. 구조체·배열이 생기는 4단계에서
// 타입을 표현하는 구조체로 바꾼다.
#pragma once

#include <string>

namespace qy {

enum class Type {
    Int,    // 64비트 부호 있는 정수
    Bool,
    Str,    // 불변 UTF-8 문자열 (2단계에서는 리터럴과 출력만)
    Unit,   // 값 없음. 반환 타입이 없는 함수, else 없는 if, while 등
    Never,  // 값을 만들지 않고 빠져나가는 식 (모든 경로가 return/break/continue)
    Error,  // 이미 에러를 보고한 식. 같은 원인으로 에러가 연쇄로 나지 않게 한다
};

inline std::string type_name(Type t) {
    switch (t) {
        case Type::Int: return "int";
        case Type::Bool: return "bool";
        case Type::Str: return "str";
        case Type::Unit: return "()";
        case Type::Never: return "!";
        case Type::Error: return "<에러>";
    }
    return "?";
}

// 값으로 쓸 수 있는 타입인가 (변수에 담고, 인자로 넘기고, 출력할 수 있다)
inline bool is_value_type(Type t) { return t == Type::Int || t == Type::Bool || t == Type::Str; }

}  // namespace qy
