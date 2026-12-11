// 고수준 IR (DECISIONS.md D8).
//
// AST와 다른 점:
//   - 모든 값에 타입이 정해져 있고, 이름은 지역 변수 번호로 해석되어 있다.
//   - 식이 없다. 연산의 피연산자는 항상 상수나 지역 변수이고, 중간 결과는 임시 변수에 담는다.
//     그래서 계산 순서가 문장 순서로 고정된다 (왼쪽에서 오른쪽).
//   - if 식, 블록 식, &&, ||는 임시 변수와 If 문으로 풀려 있다.
//   - while은 무한 반복(Loop)과 조건 검사 + Break로 풀려 있다.
//
// C 백엔드(codegen_c)와 나중의 LLVM 백엔드가 이 IR을 입력으로 받는다.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "types.hpp"

namespace qy::ir {

using LocalId = int;
using FnId = int;

// ---- 값 (피연산자) ----

struct ConstInt {
    int64_t value;
};
struct ConstBool {
    bool value;
};
struct ConstStr {
    std::string bytes;
};
struct Local {
    LocalId id;
};

using Value = std::variant<ConstInt, ConstBool, ConstStr, Local>;

// ---- 계산 (대입문의 오른쪽) ----

enum class BinOp { Add, Sub, Mul, Div, Mod, Lt, Le, Gt, Ge, Eq, Ne };
enum class UnOp { Neg, Not };

// 패닉 메시지에 쓸 qylang 소스 위치
struct SrcLoc {
    uint32_t line;
    uint32_t col;
};

struct Use {
    Value value;
};
struct Unary {
    UnOp op;
    Value operand;
};
struct Binary {
    BinOp op;
    Value lhs;
    Value rhs;
    SrcLoc loc;  // Div, Mod에서 0으로 나누기 패닉 위치
};
struct Call {
    FnId fn;
    std::vector<Value> args;
};

using Rvalue = std::variant<Use, Unary, Binary, Call>;

// ---- 문장 ----

struct Stmt;
using Block = std::vector<Stmt>;

struct Assign {
    LocalId dst;
    Rvalue rvalue;
};
// 반환값이 없는 함수 호출
struct CallStmt {
    FnId fn;
    std::vector<Value> args;
};
struct Print {
    Value value;
    Type type;
};
struct If {
    Value cond;
    Block then_block;
    Block else_block;
};
// 무한 반복. Break로만 빠져나간다
struct Loop {
    Block body;
};
struct Break {};
struct Continue {};
struct Return {
    std::optional<Value> value;
};
// 여기에 도달하지 않는다 (모든 경로가 return하는 함수의 끝)
struct Unreachable {};
// 메시지와 위치를 출력하고 프로그램을 끝낸다
struct Panic {
    Value message;  // str
    SrcLoc loc;
};

struct Stmt {
    std::variant<Assign, CallStmt, Print, If, Loop, Break, Continue, Return, Unreachable, Panic> kind;
};

// ---- 함수와 프로그램 ----

struct LocalInfo {
    std::string name;  // 비어 있으면 임시 변수
    Type type;
    bool is_param;
};

struct Function {
    std::string name;
    std::vector<LocalInfo> locals;  // 앞쪽 num_params개가 매개변수
    int num_params = 0;
    Type ret = Type::Unit;
    Block body;
};

struct Program {
    std::string source_path;
    std::vector<Function> fns;
};

// 사람이 읽을 수 있는 형태로 출력한다 (qylang build --emit-ir)
std::string to_string(const Program& program);

}  // namespace qy::ir
