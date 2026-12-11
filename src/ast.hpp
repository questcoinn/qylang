// 추상 구문 트리.
//
// 파서가 만들고, 의미 분석(sema)이 "sema가 채움" 표시가 있는 필드를 채운다.
// lowering은 sema가 채운 정보를 믿고 IR을 만든다.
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
using ExprPtr = std::unique_ptr<Expr>;

// 함수 안의 지역 변수(매개변수 포함) 번호. FnDecl::locals의 인덱스다.
using LocalId = int;
constexpr LocalId kNoLocal = -1;

// 사용자가 선언한 함수 번호. Program::fns의 인덱스다. 메서드도 여기에 들어 있다.
using FnId = int;
constexpr FnId kNoFn = -1;

// 내장 함수와 내장 타입의 메서드
enum class Builtin {
    None,
    // 함수
    Print,
    Panic,
    Args,
    ReadFile,
    WriteFile,
    ReadStdin,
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
    // 변환
    IntToStr,
    BoolToStr,
};

// 타입 표기. 이름(int, Point) 또는 배열 [원소]
struct TypeExpr {
    std::string name;                // 배열이면 비어 있다
    Span span;
    std::shared_ptr<TypeExpr> elem;  // 배열이면 원소 타입
};

// { 문장... [마지막 식] }
// 마지막 문장이 식이면 그 식이 tail이 되어 블록의 값이 된다.
struct Block {
    std::vector<Stmt> stmts;
    ExprPtr tail;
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

// 함수 호출 f(x), 메서드 호출 p.dist2(q), 정적 메서드 호출 Point.new(1, 2).
// 메서드 호출이면 callee가 FieldExpr이고, 그 base가 받는 값(receiver)이다.
struct CallExpr {
    ExprPtr callee;
    std::vector<ExprPtr> args;
    Span lparen;  // 패닉 위치 등에 쓴다

    // sema가 채움. fn과 builtin 중 하나만 정해진다.
    FnId fn = kNoFn;
    Builtin builtin = Builtin::None;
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

// Point { x: 1, y: 2 }
struct StructLit {
    std::string name;
    Span name_span;
    std::vector<StructLitField> fields;
    std::vector<int> field_index;  // sema가 채움. fields[i]가 구조체의 몇 번째 필드인가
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

struct Expr {
    Span span;
    std::variant<IntLit, BoolLit, StrLit, NameExpr, UnaryExpr, BinaryExpr, CallExpr, FieldExpr, IndexExpr,
                 StructLit, ArrayLit, ArrayFill, IfExpr, BlockExpr>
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

struct FnDecl {
    std::string name;
    Span name_span;
    std::vector<Param> params;  // 메서드면 params[0]이 self
    std::optional<TypeExpr> ret;
    Block body;
    std::string owner;  // 메서드면 구조체 이름, 아니면 비어 있다
    SelfKind self_kind = SelfKind::None;

    // sema가 채움
    int owner_id = -1;
    std::vector<Type> param_types;
    Type ret_type = Type::Unit;
    std::vector<LocalInfo> locals;  // 앞쪽 params.size()개가 매개변수

    bool is_method() const { return !owner.empty(); }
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
    std::vector<FieldDecl> fields;
};

struct Program {
    std::vector<StructDecl> structs;
    std::vector<FnDecl> fns;  // 함수와 메서드
};

}  // namespace qy
