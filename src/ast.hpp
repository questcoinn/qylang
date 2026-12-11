// 추상 구문 트리.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <variant>
#include <vector>

#include "source.hpp"

namespace qy {

struct Expr;
using ExprPtr = std::unique_ptr<Expr>;

enum class BinaryOp { Add, Sub, Mul, Div, Mod };
enum class UnaryOp { Neg };

struct IntLit {
    int64_t value;
};

struct NameExpr {
    std::string name;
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
};

struct Expr {
    Span span;
    std::variant<IntLit, NameExpr, UnaryExpr, BinaryExpr, CallExpr> kind;
};

struct ExprStmt {
    ExprPtr expr;
};

struct Stmt {
    Span span;
    std::variant<ExprStmt> kind;
};

struct FnDecl {
    std::string name;
    Span name_span;
    std::vector<Stmt> body;
};

struct Program {
    std::vector<FnDecl> fns;
};

}  // namespace qy
