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

// 호출 대상. 0 이상이면 Program::fns의 인덱스다.
using FnId = int;
constexpr FnId kNoFn = -1;
constexpr FnId kPrintFn = -2;  // 내장 함수 print
constexpr FnId kPanicFn = -3;  // 내장 함수 panic

struct TypeExpr {
    std::string name;
    Span span;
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

struct CallExpr {
    ExprPtr callee;
    std::vector<ExprPtr> args;
    FnId fn = kNoFn;  // sema가 채움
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
    std::variant<IntLit, BoolLit, StrLit, NameExpr, UnaryExpr, BinaryExpr, CallExpr, IfExpr, BlockExpr> kind;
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

// x = e, x += e 등
struct AssignStmt {
    ExprPtr target;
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

struct Stmt {
    Span span;
    std::variant<ExprStmt, LetStmt, AssignStmt, ReturnStmt, BreakStmt, ContinueStmt, WhileStmt> kind;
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
    bool assigned = false;  // 선언 뒤에 대입한 적이 있는가 (불필요한 mut 경고용)
};

struct FnDecl {
    std::string name;
    Span name_span;
    std::vector<Param> params;
    std::optional<TypeExpr> ret;
    Block body;

    // sema가 채움
    std::vector<Type> param_types;
    Type ret_type = Type::Unit;
    std::vector<LocalInfo> locals;  // 앞쪽 params.size()개가 매개변수
};

struct Program {
    std::vector<FnDecl> fns;
};

}  // namespace qy
