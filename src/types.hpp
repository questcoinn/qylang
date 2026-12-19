// qylang 타입. 표현 방식 (docs/internals/pipeline.md#타입-표현)
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "source.hpp"

namespace qy {

struct Type {
    enum class Kind : uint8_t {
        Int,     // 64비트 부호 있는 정수 (i64)
        I8,
        I16,
        I32,
        U8,
        U16,
        U32,
        U64,
        F32,     // 32비트 실수 (IEEE 754)
        F64,     // 64비트 실수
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
        Fn,      // 함수 값. id는 TypeTable의 함수 타입 번호
    };

    Kind kind = Kind::Error;
    int32_t id = -1;

    constexpr Type() = default;
    constexpr Type(Kind k, int32_t i = -1) : kind(k), id(i) {}

    static const Type Int, I8, I16, I32, U8, U16, U32, U64, F32, F64, Bool, Str, Unit, Never, Error;

    // 정수 타입 (int, i8 ~ u64)
    bool is_integer() const { return kind >= Kind::Int && kind <= Kind::U64; }
    bool is_signed() const { return kind >= Kind::Int && kind <= Kind::I32; }
    // 실수 타입 (f32, f64)
    bool is_float() const { return kind == Kind::F32 || kind == Kind::F64; }
    int bits() const {
        switch (kind) {
            case Kind::I8: case Kind::U8: return 8;
            case Kind::I16: case Kind::U16: return 16;
            case Kind::I32: case Kind::U32: case Kind::F32: return 32;
            default: return 64;
        }
    }

    bool is_struct() const { return kind == Kind::Struct; }
    bool is_enum() const { return kind == Kind::Enum; }
    bool is_adt() const { return kind == Kind::Struct || kind == Kind::Enum; }
    bool is_array() const { return kind == Kind::Array; }
    bool is_param() const { return kind == Kind::Param; }
    bool is_var() const { return kind == Kind::Var; }
    bool is_fn() const { return kind == Kind::Fn; }

    friend constexpr bool operator==(Type a, Type b) { return a.kind == b.kind && a.id == b.id; }
    friend constexpr bool operator<(Type a, Type b) { return a.kind != b.kind ? a.kind < b.kind : a.id < b.id; }
};

inline constexpr Type Type::Int{Type::Kind::Int};
inline constexpr Type Type::I8{Type::Kind::I8};
inline constexpr Type Type::I16{Type::Kind::I16};
inline constexpr Type Type::I32{Type::Kind::I32};
inline constexpr Type Type::U8{Type::Kind::U8};
inline constexpr Type Type::U16{Type::Kind::U16};
inline constexpr Type Type::U32{Type::Kind::U32};
inline constexpr Type Type::U64{Type::Kind::U64};
inline constexpr Type Type::F32{Type::Kind::F32};
inline constexpr Type Type::F64{Type::Kind::F64};
inline constexpr Type Type::Bool{Type::Kind::Bool};
inline constexpr Type Type::Str{Type::Kind::Str};
inline constexpr Type Type::Unit{Type::Kind::Unit};
inline constexpr Type Type::Never{Type::Kind::Never};
inline constexpr Type Type::Error{Type::Kind::Error};

// 기본 제공 트레잇 번호. TypeTable::traits의 앞쪽에 둔다
constexpr int kEqTrait = 0;
constexpr int kHashTrait = 1;

// 타입 인자를 준 트레잇. Source<int>, Show (타입 매개변수가 없으면 args가 비어 있다)
struct TraitRef {
    int trait = -1;
    std::vector<Type> args;
};

// 타입 매개변수. <T: Show + Eq>
struct TypeParamInfo {
    std::string name;
    Span span;
    std::vector<TraitRef> bounds;
};

struct FieldDef {
    std::string name;
    Span span;
    Type type;  // 구조체의 타입 매개변수는 Param으로 들어 있다
    bool exported = false;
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
    std::vector<TypeParamInfo> generics;  // 트레잇의 타입 매개변수. 메서드 선언 안에서 Param(i)다
    std::unordered_map<std::string, int> methods;  // 메서드 이름 → 선언(본문 없는 FnDecl) 번호
};

// impl 트레잇 for 타입
struct ImplDef {
    int trait;
    std::vector<Type> trait_args;  // for Count impl Source<int>의 {int}
    Type target;                   // @generic의 i번째 이름은 Param(i)로 들어 있다: Box<Param(0)>
    int module;
    std::unordered_map<std::string, int> methods;  // 메서드 이름 → FnId
    std::vector<TypeParamInfo> generics;           // @generic(T)의 이름과 대상 타입에 쓴 제약
};

// 타입에 맞는 트레잇 구현과, 그 구현의 타입 매개변수에 넣을 타입
struct ImplMatch {
    int impl = -1;
    std::vector<Type> args;
};

// 함수 타입 fn(int, mut [str]) => bool. 반환 값이 없으면 ret이 Unit이다
struct FnSig {
    std::vector<Type> params;
    std::vector<bool> muts;  // 매개변수마다 mut인가 (주소로 넘긴다)
    Type ret = Type::Unit;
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

    // 함수 타입. 같은 시그니처는 같은 번호다
    Type fn_of(FnSig sig);
    const FnSig& fn_sig(Type t) const { return fn_sigs_[t.id]; }

    // 인스턴스의 필드·변형 값 타입 (타입 인자를 넣은 결과)
    Type field_type(Type s, int field);
    std::vector<Type> payload_types(Type e, int variant);

    // Param(i)를 args[i]로 바꾼다
    Type subst(Type t, const std::vector<Type>& args);

    // ---- 타입 추론 변수 ----
    Type new_var();
    int var_count() const { return static_cast<int>(vars_.size()); }
    // 변수를 따라가 바깥쪽 타입을 얻는다 (안쪽은 그대로)
    Type resolve(Type t) const;
    // 안쪽까지 모두 따라간 타입. 아직 정해지지 않은 변수는 그대로 남는다
    Type zonk(Type t);
    void bind(Type var, Type t) { vars_[var.id] = t; }
    // 숫자 리터럴의 타입 변수. 정수여야 하는 변수(int로 보인다)와 실수여야 하는 변수(f64로 보인다)가 있다
    enum class NumVar : uint8_t { None, Int, Float };
    NumVar num_var(Type var) const {
        if (!var.is_var()) return NumVar::None;
        auto it = num_vars_.find(var.id);
        return it == num_vars_.end() ? NumVar::None : it->second;
    }
    bool is_int_var(Type var) const { return num_var(var) == NumVar::Int; }
    bool is_float_var(Type var) const { return num_var(var) == NumVar::Float; }
    // 표시가 새로 붙었으면 true
    bool mark_num(Type var, NumVar k) { return num_vars_.emplace(var.id, k).second; }
    void unmark_num(Type var) { num_vars_.erase(var.id); }
    std::vector<std::pair<Type, NumVar>> num_vars() const {
        std::vector<std::pair<Type, NumVar>> out;
        for (auto [id, k] : num_vars_) out.emplace_back(Type(Type::Kind::Var, id), k);
        return out;
    }
    void unbind(Type var) { vars_[var.id].reset(); }
    bool has_var(Type t);                 // 아직 정해지지 않은 변수가 들어 있는가 (zonk 뒤에 쓴다)
    bool occurs(Type var, Type t);        // t 안에 var가 들어 있는가

    bool has_param(Type t) const;

    // 값 안에 배열이 들어 있는가. 값 타입 의미론을 지키려면 이런 값은 복사할 때 배열 내용도
    // 새로 복사해야 한다 (깊은 복사). 열거형은 안의 값을 바꿀 수 없으므로 내용을 공유해도 된다.
    bool contains_array(Type t);

    // 열거형 e의 변형 값과 그 안의 구조체·열거형을 따라가다 e가 다시 나오는가 (배열 안은 보지 않는다).
    // 이런 열거형은 크기가 정해지지 않아 변형 값을 힙에 둔다 (D6)
    bool enum_boxed(Type e);

    // 구현의 대상 타입 pattern(구현의 타입 매개변수는 Param)이 t와 맞는가. 맞으면 args[i]에 Param(i)의 타입을
    // 채운다. t 안의 Param은 부르는 쪽의 타입 매개변수라 그대로 하나의 타입으로 본다.
    // loose면 t 안의 추론 변수는 맞을 수 있는 무엇과도 맞는다고 본다 (정수 리터럴 변수는 정수 타입과만)
    bool match_target(Type pattern, Type t, std::vector<std::optional<Type>>& args, bool loose = false);
    // trait을 t에 맞게 구현한 것. 구현은 서로 겹치지 않으므로 많아야 하나다. 구현의 제약은 보지 않는다
    std::optional<ImplMatch> match_impl(int trait, Type t);
    // 대상 타입 a(타입 매개변수 na개)와 b(nb개)에 함께 맞는 타입이 있는가
    bool targets_overlap(Type a, size_t na, Type b, size_t nb);

    // 타입 이름을 보여 줄 때 Param 이름을 찾을 곳 (지금 검사 중인 선언)
    const std::vector<TypeParamInfo>* param_names = nullptr;

    void clear();

private:
    std::map<Type, bool> boxed_;
    std::vector<Type> array_elems_;
    std::vector<AdtInst> adts_;
    std::vector<FnSig> fn_sigs_;
    std::map<std::string, int> adt_ids_;
    std::vector<std::optional<Type>> vars_;
    std::map<int, NumVar> num_vars_;
};

TypeTable& type_table();

// 정수 타입 이름과 타입. int는 i64의 다른 이름이다
struct IntTypeName {
    const char* name;
    Type type;
};
inline constexpr IntTypeName kIntTypes[] = {{"i8", Type::I8},   {"i16", Type::I16}, {"i32", Type::I32},
                                            {"i64", Type::Int}, {"u8", Type::U8},   {"u16", Type::U16},
                                            {"u32", Type::U32}, {"u64", Type::U64}};
inline constexpr IntTypeName kFloatTypes[] = {{"f32", Type::F32}, {"f64", Type::F64}};
// 정수 타입 t의 값 범위에 값이 들어가는가. magnitude는 절댓값, negative면 음수
bool int_fits(Type t, uint64_t magnitude, bool negative);

// 사용자에게 보여 줄 타입 이름. 예: int, [str], Point, Pair<int, str>, ()
std::string type_name(Type t);

// 값으로 쓸 수 있는 타입인가 (변수에 담고, 인자로 넘길 수 있다). (), !, 에러 타입이 아니면 된다.
inline bool is_value_type(Type t) {
    return t.kind != Type::Kind::Unit && t.kind != Type::Kind::Never && t.kind != Type::Kind::Error;
}


}  // namespace qy
