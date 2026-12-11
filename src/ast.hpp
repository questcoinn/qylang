// 추상 구문 트리.
//
// 파서가 만들고, 의미 분석(sema)이 "sema가 채움" 표시가 있는 필드를 채운다.
// lowering은 sema가 채운 정보를 믿고 IR을 만든다.
//
// 여러 모듈(파일)의 선언이 Program 하나에 모두 들어간다. 선언마다 어느 모듈에 속하는지 적어 둔다.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "source.hpp"
#include "types.hpp"

namespace qy {

struct Expr;
struct Stmt;
struct Pattern;
using ExprPtr = std::unique_ptr<Expr>;

// 함수 안의 지역 변수(매개변수 포함) 번호. FnDecl::locals의 인덱스다.
using LocalId = int;
constexpr LocalId kNoLocal = -1;

// 함수 번호. Program::fns의 인덱스다. 메서드, 트레잇 메서드 선언, 트레잇 구현 메서드도 들어 있다.
using FnId = int;
constexpr FnId kNoFn = -1;

// 내장 함수와 내장 타입의 메서드
enum class Builtin {
    None,
    // 함수
    Print,
    Panic,
    // 표준 라이브러리 안에서만 쓰는 내부 함수 (이름이 __qy_로 시작)
    Args,
    ReadFile,
    WriteFile,
    ReadStdin,
    ReadLine,
    StdinEof,
    IoError,
    // 배열 메서드
    ArrLen,
    ArrPush,
    ArrPop,
    // 문자열 메서드
    StrLen,
    StrByteAt,
    StrSlice,
    StrSplit,
    StrSplitWs,
    StrLines,
    StrTrim,
    StrContains,
    StrStartsWith,
    StrToInt,       // Option<int>을 돌려준다. lowering이 아래 둘로 풀어서 만든다
    StrParseOk,     // 정수로 읽을 수 있는가
    StrParseValue,  // 읽은 정수
    // 변환
    IntToStr,
    BoolToStr,
    // Hash 트레잇
    HashInt,
    HashStr,
    HashBool,
};

// 타입 표기. int, Point, point.Point, Pair<int, str>, [int], ()
struct TypeExpr {
    std::string qual;                // 모듈 이름 (point.Point의 point). 없으면 비어 있다
    std::string name;                // 배열이나 ()이면 비어 있다
    Span span;
    std::shared_ptr<TypeExpr> elem;  // 배열이면 원소 타입
    std::vector<TypeExpr> args;      // 타입 인자
    bool is_unit = false;            // ()
};

// 제네릭 매개변수. <T: Show + Eq>
struct GenericParam {
    std::string name;
    Span span;
    std::vector<TypeExpr> bounds;  // 트레잇 이름들
};

// { 문장... [마지막 식] }
// 마지막 문장이 식이면 그 식이 tail이 되어 블록의 값이 된다.
struct Block {
    std::vector<Stmt> stmts;
    std::unique_ptr<Expr> tail;
    Span span;
    Span rbrace;
    Type type = Type::Error;  // sema가 채움
};

// ---- 식 ----

enum class BinaryOp { Add, Sub, Mul, Div, Mod, Lt, Le, Gt, Ge, Eq, Ne, And, Or };
enum class UnaryOp { Neg, Not };

const char* binary_op_text(BinaryOp op);
bool is_arithmetic(BinaryOp op);
bool is_comparison(BinaryOp op);  // == != < <= > >=

struct IntLit {
    int64_t value;
};

struct BoolLit {
    bool value;
};

struct StrLit {
    std::string value;  // 이스케이프를 푼 바이트열
};

// () 값. Ok(())처럼 타입 인자가 ()인 자리에 쓴다
struct UnitLit {};

// 이름. self도 이름으로 다룬다
struct NameExpr {
    std::string name;
    LocalId local = kNoLocal;  // sema가 채움
};

struct UnaryExpr {
    UnaryOp op;
    ExprPtr operand;
};

struct BinaryExpr {
    BinaryOp op;
    ExprPtr lhs;
    ExprPtr rhs;
    Span op_span;  // 연산자 위치. 0으로 나누기 패닉 위치로 쓴다
};

// 함수 호출 f(x), 메서드 호출 p.dist2(q), 정적 메서드 호출 Point.new(1, 2), 모듈 함수 point.origin().
// 메서드 호출이면 callee가 FieldExpr이고, 그 base가 받는 값(receiver)이다.
// 열거형 변형 생성(Shape.Circle(1), Some(x))은 sema가 EnumLit로 바꾼다.
struct CallExpr {
    ExprPtr callee;
    std::vector<ExprPtr> args;
    Span lparen;

    // sema가 채움. fn, builtin, trait 중 하나만 정해진다.
    FnId fn = kNoFn;
    Builtin builtin = Builtin::None;
    std::vector<Type> type_args;  // fn의 타입 매개변수에 들어갈 타입 (제네릭이 아니면 비어 있다)
    int trait = -1;               // 타입 매개변수 값의 트레잇 메서드 호출 (T: Show일 때 x.show())
    std::string trait_method;
    bool has_receiver = false;  // callee FieldExpr의 base를 첫 인자(self)로 넘긴다
    bool mut_receiver = false;  // 받는 값을 바꾸는 메서드 (mut self, push, pop)
};

// base.name (필드 접근)
struct FieldExpr {
    ExprPtr base;
    std::string name;
    Span name_span;
    int field = -1;  // sema가 채움. 구조체 필드 번호
};

// base[index]
struct IndexExpr {
    ExprPtr base;
    ExprPtr index;
};

struct StructLitField {
    std::string name;
    Span name_span;
    ExprPtr value;  // 단축 표기 Point { x }면 파서가 이름 x를 값으로 넣는다
};

// Point { x: 1, y: 2 }, point.Point { ... }
struct StructLit {
    std::string qual;  // 모듈 이름
    std::string name;
    Span name_span;
    std::vector<StructLitField> fields;
    std::vector<int> field_index;  // sema가 채움. fields[i]가 구조체의 몇 번째 필드인가
};

// 열거형 값. sema가 Shape.Circle(1), Shape.Empty, Some(x), None을 이것으로 바꾼다
struct EnumLit {
    int variant;
    std::vector<ExprPtr> args;
};

// [1, 2, 3]
struct ArrayLit {
    std::vector<ExprPtr> elems;
};

// [값; 개수]
struct ArrayFill {
    ExprPtr elem;
    ExprPtr count;
};

struct IfExpr {
    ExprPtr cond;
    Block then_block;
    ExprPtr else_expr;  // 없거나, BlockExpr 또는 IfExpr (else if)
};

struct BlockExpr {
    Block block;
};

// ---- 패턴 ----

struct WildPat {};  // _
struct UnitPat {};  // ()

// 이름 하나. 변수를 바인딩하거나, None처럼 값이 없는 변형을 가리킨다 (sema가 정한다)
struct IdentPat {
    std::string name;
    LocalId local = kNoLocal;  // sema가 채움. 바인딩이면 변수 번호
    int variant = -1;          // sema가 채움. 변형이면 변형 번호
};

struct LitPat {
    std::variant<int64_t, bool, std::string> value;
};

// Shape.Circle(r), Some(x), shapes.Shape.Empty
struct VariantPat {
    std::vector<std::string> path;  // 점으로 나눈 이름들. 마지막이 변형 이름
    Span path_span;
    std::vector<Pattern> args;
    bool has_parens = false;
    int variant = -1;  // sema가 채움
};

struct OrPat {
    std::vector<Pattern> alts;
};

struct Pattern {
    Span span;
    std::variant<WildPat, UnitPat, IdentPat, LitPat, VariantPat, OrPat> kind;
    Type type = Type::Error;  // sema가 채움. 이 패턴에 맞춰 보는 값의 타입
};

struct MatchArm {
    Pattern pattern;
    ExprPtr guard;  // if 가드. 없을 수 있다
    ExprPtr body;
    Span span;
};

struct MatchExpr {
    ExprPtr scrutinee;
    std::vector<MatchArm> arms;
};

// 식? : Result나 Option에서 값을 꺼내거나 함수를 빠져나간다
struct TryExpr {
    ExprPtr inner;
};

struct Expr {
    Span span;
    std::variant<IntLit, BoolLit, StrLit, UnitLit, NameExpr, UnaryExpr, BinaryExpr, CallExpr, FieldExpr, IndexExpr,
                 StructLit, EnumLit, ArrayLit, ArrayFill, IfExpr, BlockExpr, MatchExpr, TryExpr>
        kind;
    Type type = Type::Error;  // sema가 채움
};

// ---- 문장 ----

struct ExprStmt {
    ExprPtr expr;
};

struct LetStmt {
    std::string name;
    Span name_span;
    bool is_mut;
    std::optional<TypeExpr> type;
    ExprPtr init;
    LocalId local = kNoLocal;  // sema가 채움
};

// x = e, p.x += e, a[i] = e 등
struct AssignStmt {
    ExprPtr target;  // NameExpr, FieldExpr, IndexExpr
    std::optional<BinaryOp> op;  // 복합 대입이면 연산자 (+= 이면 Add)
    ExprPtr value;
    Span op_span;
};

struct ReturnStmt {
    ExprPtr value;  // 없을 수 있다
};

struct BreakStmt {};
struct ContinueStmt {};

struct WhileStmt {
    ExprPtr cond;
    Block body;
};

// for x in arr { }        first = x
// for i, x in arr { }     first = i, second = x
// for i in a..b { }       first = i, iter = a, range_end = b
struct ForStmt {
    std::string first;
    Span first_span;
    std::optional<std::string> second;
    Span second_span;
    ExprPtr iter;
    ExprPtr range_end;  // 범위 반복이면 끝 (포함하지 않음)
    Block body;

    // sema가 채움
    LocalId index_local = kNoLocal;  // 범위 반복의 i, 또는 for i, x의 i
    LocalId elem_local = kNoLocal;   // 배열 원소 x
};

struct Stmt {
    Span span;
    std::variant<ExprStmt, LetStmt, AssignStmt, ReturnStmt, BreakStmt, ContinueStmt, WhileStmt, ForStmt> kind;
    bool diverges = false;  // sema가 채움. 이 문장 뒤로는 실행이 이어지지 않는다
};

// ---- 선언 ----

struct Param {
    std::string name;
    Span name_span;
    TypeExpr type;
};

struct LocalInfo {
    std::string name;
    Type type;
    bool is_mut;
    bool is_param;
    Span span;
    bool used = false;      // 값을 한 번이라도 읽었는가 (경고용)
    bool assigned = false;  // 선언 뒤에 값을 바꾼 적이 있는가 (불필요한 mut 경고용)
    bool is_loop_var = false;  // for 문의 반복 변수인가 (에러 메시지용)
};

enum class SelfKind { None, Value, Mut };

// 메서드가 어디에 붙어 있는가
enum class OwnerKind { None, Struct, Enum, Trait, TraitImpl };

struct FnDecl {
    std::string name;
    Span name_span;
    int module = 0;
    bool exported = false;
    std::vector<GenericParam> generics;  // 함수 자신의 타입 매개변수
    std::vector<Param> params;           // 메서드면 params[0]이 self
    std::optional<TypeExpr> ret;
    Block body;
    bool has_body = true;  // 트레잇 선언 안의 메서드는 본문이 없다

    OwnerKind owner_kind = OwnerKind::None;
    std::string owner;    // 메서드면 타입(또는 트레잇) 이름. 에러 메시지용
    int owner_decl = -1;  // 구조체·열거형·트레잇 선언 번호, 트레잇 구현이면 impl 번호

    SelfKind self_kind = SelfKind::None;

    // sema가 채움
    // 타입 매개변수 전체. 메서드는 붙은 타입의 매개변수를 앞에 두고, 그 뒤에 자신의 것을 둔다.
    // Param(i) 타입은 이 목록의 i번째를 가리킨다.
    std::vector<TypeParamInfo> type_params;
    std::vector<Type> param_types;
    Type ret_type = Type::Unit;
    Type self_type = Type::Error;   // 메서드면 붙은 타입
    std::vector<LocalInfo> locals;  // 앞쪽 params.size()개가 매개변수

    bool is_method() const { return owner_kind != OwnerKind::None; }
    // 에러 메시지에 쓸 이름. 예: Point.dist2
    std::string display_name() const { return owner.empty() ? name : owner + "." + name; }
};

struct FieldDecl {
    std::string name;
    Span name_span;
    TypeExpr type;
};

struct StructDecl {
    std::string name;
    Span name_span;
    int module = 0;
    bool exported = false;
    std::vector<GenericParam> generics;
    std::vector<FieldDecl> fields;
};

struct VariantDecl {
    std::string name;
    Span name_span;
    std::vector<TypeExpr> payload;
};

struct EnumDecl {
    std::string name;
    Span name_span;
    int module = 0;
    bool exported = false;
    std::vector<GenericParam> generics;
    std::vector<VariantDecl> variants;
};

struct TraitDecl {
    std::string name;
    Span name_span;
    int module = 0;
    bool exported = false;
    std::vector<FnId> methods;  // 본문 없는 메서드 선언
};

// impl Show for Point { ... }
struct ImplDecl {
    TypeExpr trait;
    TypeExpr target;
    Span span;
    int module = 0;
    std::vector<FnId> methods;
};

struct ImportDecl {
    std::vector<std::string> path;  // import geometry.point → {"geometry", "point"}
    Span span;
    int module = -1;  // 드라이버가 채움. 가져온 모듈 번호
};

struct Module {
    std::string path;  // "main", "geometry.point", "std.map"
    std::string name;  // 다른 모듈에서 부르는 이름: 경로의 마지막 부분
    bool is_std = false;
    bool is_prelude = false;
    std::vector<ImportDecl> imports;
};

struct Program {
    std::vector<Module> modules;  // 0번은 처음 컴파일한 파일
    std::vector<StructDecl> structs;
    std::vector<EnumDecl> enums;
    std::vector<TraitDecl> traits;
    std::vector<ImplDecl> impls;
    std::vector<FnDecl> fns;  // 함수와 모든 메서드

    // sema가 채움
    int option_enum = -1;  // prelude의 Option, Result 열거형 번호
    int result_enum = -1;
    FnId main_fn = kNoFn;
};

}  // namespace qy
