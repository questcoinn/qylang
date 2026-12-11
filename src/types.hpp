// qylang 타입.
//
// Type은 종류(kind)와 번호(id)로 이루어진 작은 값이다. 기본 타입은 번호가 없고,
// 구조체는 구조체 번호, 배열은 배열 타입 번호를 가진다. 번호가 가리키는 정보(구조체 이름과
// 필드, 배열의 원소 타입)는 TypeTable에 있다. 같은 원소 타입의 배열은 같은 번호를 쓰므로
// 두 타입이 같은지는 kind와 id만 비교하면 된다.
//
// 컴파일러는 프로그램 하나를 컴파일하고 끝나므로 TypeTable은 전역 하나(type_table())를 쓴다.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "source.hpp"

namespace qy {

struct Type {
    enum class Kind : uint8_t {
        Int,     // 64비트 부호 있는 정수
        Bool,
        Str,     // 불변 UTF-8 문자열
        Unit,    // 값 없음. 반환 타입이 없는 함수, else 없는 if, while 등
        Never,   // 값을 만들지 않고 빠져나가는 식 (return/break/continue/panic)
        Error,   // 이미 에러를 보고한 식. 같은 원인으로 에러가 연쇄로 나지 않게 한다
        Struct,  // id: TypeTable::structs의 인덱스
        Array,   // id: TypeTable::array_elems의 인덱스
    };

    Kind kind = Kind::Error;
    int32_t id = -1;

    constexpr Type() = default;
    constexpr Type(Kind k, int32_t i = -1) : kind(k), id(i) {}

    static const Type Int, Bool, Str, Unit, Never, Error;

    static constexpr Type struct_type(int32_t id) { return Type(Kind::Struct, id); }
    bool is_struct() const { return kind == Kind::Struct; }
    bool is_array() const { return kind == Kind::Array; }

    friend constexpr bool operator==(Type a, Type b) { return a.kind == b.kind && a.id == b.id; }
};

inline constexpr Type Type::Int{Type::Kind::Int};
inline constexpr Type Type::Bool{Type::Kind::Bool};
inline constexpr Type Type::Str{Type::Kind::Str};
inline constexpr Type Type::Unit{Type::Kind::Unit};
inline constexpr Type Type::Never{Type::Kind::Never};
inline constexpr Type Type::Error{Type::Kind::Error};

struct FieldDef {
    std::string name;
    Span span;
    Type type;
};

struct StructDef {
    std::string name;
    Span name_span;
    std::vector<FieldDef> fields;
    std::unordered_map<std::string, int> field_index;
    std::unordered_map<std::string, int> methods;  // 메서드 이름 → 함수 번호(FnId)
};

class TypeTable {
public:
    std::vector<StructDef> structs;

    // 원소 타입이 elem인 배열 타입. 처음 보면 새 번호를 붙인다.
    Type array_of(Type elem);
    Type elem(Type array) const { return array_elems_[array.id]; }
    size_t array_count() const { return array_elems_.size(); }
    Type array_at(size_t i) const { return Type(Type::Kind::Array, static_cast<int32_t>(i)); }

    const StructDef& def(Type s) const { return structs[s.id]; }

    // 값 안에 배열이 들어 있는가. 값 타입 의미론을 지키려면 이런 값은 복사할 때 배열 내용도
    // 새로 복사해야 한다 (깊은 복사).
    bool contains_array(Type t) const;

    void clear() {
        structs.clear();
        array_elems_.clear();
    }

private:
    std::vector<Type> array_elems_;
};

TypeTable& type_table();

// 사용자에게 보여 줄 타입 이름. 예: int, [str], Point, ()
std::string type_name(Type t);

// 값으로 쓸 수 있는 타입인가 (변수에 담고, 인자로 넘길 수 있다). (), !, 에러 타입이 아니면 된다.
inline bool is_value_type(Type t) {
    return t.kind != Type::Kind::Unit && t.kind != Type::Kind::Never && t.kind != Type::Kind::Error;
}

// print할 수 있는 타입인가
inline bool is_printable(Type t) { return t == Type::Int || t == Type::Bool || t == Type::Str; }

}  // namespace qy
