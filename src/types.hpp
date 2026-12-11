// qylang 타입.
//
// Type은 종류(kind)와 번호(id)로 이루어진 작은 값이다. 기본 타입은 번호가 없다.
// 나머지 번호가 가리키는 정보는 TypeTable에 있다.
//   Struct, Enum: 인스턴스 번호. 선언 번호와 타입 인자의 조합이다 (Pair<int, str>).
//   Array: 원소 타입 번호
//   Param: 지금 검사하는 제네릭 선언의 타입 매개변수 번호 (FnDecl::type_params의 인덱스)
//   Var: 타입 추론 변수 번호. 의미 분석 중에만 쓰고, 함수 검사가 끝나면 실제 타입으로 바꾼다.
// 같은 조합은 같은 번호를 쓰므로 두 타입이 같은지는 kind와 id만 비교하면 된다.
//
// 컴파일러는 프로그램 하나를 컴파일하고 끝나므로 TypeTable은 전역 하나(type_table())를 쓴다.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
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
        Struct,
        Enum,
        Array,
        Param,
        Var,
    };

    Kind kind = Kind::Error;
    int32_t id = -1;

    constexpr Type() = default;
    constexpr Type(Kind k, int32_t i = -1) : kind(k), id(i) {}

    static const Type Int, Bool, Str, Unit, Never, Error;

    bool is_struct() const { return kind == Kind::Struct; }
    bool is_enum() const { return kind == Kind::Enum; }
    bool is_adt() const { return kind == Kind::Struct || kind == Kind::Enum; }
    bool is_array() const { return kind == Kind::Array; }
    bool is_param() const { return kind == Kind::Param; }
    bool is_var() const { return kind == Kind::Var; }

    friend constexpr bool operator==(Type a, Type b) { return a.kind == b.kind && a.id == b.id; }
    friend constexpr bool operator<(Type a, Type b) { return a.kind != b.kind ? a.kind < b.kind : a.id < b.id; }
};

inline constexpr Type Type::Int{Type::Kind::Int};
inline constexpr Type Type::Bool{Type::Kind::Bool};
inline constexpr Type Type::Str{Type::Kind::Str};
inline constexpr Type Type::Unit{Type::Kind::Unit};
inline constexpr Type Type::Never{Type::Kind::Never};
inline constexpr Type Type::Error{Type::Kind::Error};

// 기본 제공 트레잇 번호. TypeTable::traits의 앞쪽에 둔다
constexpr int kEqTrait = 0;
constexpr int kHashTrait = 1;

// 타입 매개변수. <T: Show + Eq>
struct TypeParamInfo {
    std::string name;
    Span span;
    std::vector<int> bounds;  // 트레잇 번호
};

struct FieldDef {
    std::string name;
    Span span;
    Type type;  // 구조체의 타입 매개변수는 Param으로 들어 있다
};

struct StructDef {
    std::string name;
    Span name_span;
    int module = 0;
    bool exported = false;
    std::vector<TypeParamInfo> generics;
    std::vector<FieldDef> fields;
    std::unordered_map<std::string, int> field_index;
    std::unordered_map<std::string, int> methods;  // 메서드 이름 → 함수 번호(FnId)
};

struct VariantDef {
    std::string name;
    Span span;
    std::vector<Type> payload;
};

struct EnumDef {
    std::string name;
    Span name_span;
    int module = 0;
    bool exported = false;
    std::vector<TypeParamInfo> generics;
    std::vector<VariantDef> variants;
    std::unordered_map<std::string, int> variant_index;
    std::unordered_map<std::string, int> methods;
};

struct TraitDef {
    std::string name;
    Span name_span;
    int module = -1;  // 기본 제공 트레잇은 -1
    bool exported = true;
    std::unordered_map<std::string, int> methods;  // 메서드 이름 → 선언(본문 없는 FnDecl) 번호
};

// impl 트레잇 for 타입
struct ImplDef {
    int trait;
    Type target;
    int module;
    std::unordered_map<std::string, int> methods;  // 메서드 이름 → FnId
};

// 구조체·열거형 인스턴스: 선언과 타입 인자
struct AdtInst {
    bool is_enum;
    int decl;
    std::vector<Type> args;
};

class TypeTable {
public:
    std::vector<StructDef> structs;
    std::vector<EnumDef> enums;
    std::vector<TraitDef> traits;
    std::vector<ImplDef> impls;

    // 원소 타입이 elem인 배열 타입
    Type array_of(Type elem);
    Type elem(Type array) const { return array_elems_[array.id]; }

    // 구조체·열거형 인스턴스 타입
    Type adt(bool is_enum, int decl, std::vector<Type> args);
    Type struct_of(int decl, std::vector<Type> args = {}) { return adt(false, decl, std::move(args)); }
    Type enum_of(int decl, std::vector<Type> args = {}) { return adt(true, decl, std::move(args)); }
    const AdtInst& inst(Type t) const { return adts_[t.id]; }
    const StructDef& sdef(Type t) const { return structs[adts_[t.id].decl]; }
    const EnumDef& edef(Type t) const { return enums[adts_[t.id].decl]; }

    // 인스턴스의 필드·변형 값 타입 (타입 인자를 넣은 결과)
    Type field_type(Type s, int field);
    std::vector<Type> payload_types(Type e, int variant);

    // Param(i)를 args[i]로 바꾼다
    Type subst(Type t, const std::vector<Type>& args);

    // ---- 타입 추론 변수 ----
    Type new_var();
    // 변수를 따라가 바깥쪽 타입을 얻는다 (안쪽은 그대로)
    Type resolve(Type t) const;
    // 안쪽까지 모두 따라간 타입. 아직 정해지지 않은 변수는 그대로 남는다
    Type zonk(Type t);
    void bind(Type var, Type t) { vars_[var.id] = t; }
    void unbind(Type var) { vars_[var.id].reset(); }
    bool has_var(Type t);                 // 아직 정해지지 않은 변수가 들어 있는가 (zonk 뒤에 쓴다)
    bool occurs(Type var, Type t);        // t 안에 var가 들어 있는가

    bool has_param(Type t) const;

    // 값 안에 배열이 들어 있는가. 값 타입 의미론을 지키려면 이런 값은 복사할 때 배열 내용도
    // 새로 복사해야 한다 (깊은 복사). 열거형은 안의 값을 바꿀 수 없으므로 내용을 공유해도 된다.
    bool contains_array(Type t);

    // trait을 target 타입에 구현한 impl 번호. 없으면 -1
    int find_impl(int trait, Type target) const;

    // 타입 이름을 보여 줄 때 Param 이름을 찾을 곳 (지금 검사 중인 선언)
    const std::vector<TypeParamInfo>* param_names = nullptr;

    void clear();

private:
    std::vector<Type> array_elems_;
    std::vector<AdtInst> adts_;
    std::map<std::string, int> adt_ids_;
    std::vector<std::optional<Type>> vars_;
};

TypeTable& type_table();

// 사용자에게 보여 줄 타입 이름. 예: int, [str], Point, Pair<int, str>, ()
std::string type_name(Type t);

// 값으로 쓸 수 있는 타입인가 (변수에 담고, 인자로 넘길 수 있다). (), !, 에러 타입이 아니면 된다.
inline bool is_value_type(Type t) {
    return t.kind != Type::Kind::Unit && t.kind != Type::Kind::Never && t.kind != Type::Kind::Error;
}


}  // namespace qy
