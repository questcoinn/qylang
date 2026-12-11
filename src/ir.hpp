// 고수준 IR (DECISIONS.md D8).
//
// AST와 다른 점:
//   - 모든 값에 타입이 정해져 있고, 이름은 지역 변수 번호로 해석되어 있다.
//   - 식이 없다. 연산의 피연산자는 항상 상수나 지역 변수이고, 중간 결과는 임시 변수에 담는다.
//     그래서 계산 순서가 문장 순서로 고정된다 (왼쪽에서 오른쪽).
//   - if 식, 블록 식, &&, ||는 임시 변수와 If 문으로 풀려 있다.
//   - while, for는 무한 반복(Loop)과 조건 검사 + Break로 풀려 있다.
//   - 값 타입 의미론(D16, D17)에 필요한 배열 복사가 Copy로 드러나 있다.
//
// 저장 위치(Place)는 지역 변수에서 시작해 필드·원소를 따라간 곳이다. 예: a[i].x
//
// C 백엔드(codegen_c)와 나중의 LLVM 백엔드가 이 IR을 입력으로 받는다.
// 구조체와 배열 타입 정보는 type_table()에 있다.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "ast.hpp"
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

// 패닉 메시지에 쓸 qylang 소스 위치
struct SrcLoc {
    uint32_t file = 0;  // Program::files의 인덱스
    uint32_t line = 0;
    uint32_t col = 0;
};

// ---- 저장 위치 ----

struct ProjField {
    int index;
};
struct ProjIndex {
    Value index;  // int
    SrcLoc loc;   // 범위를 벗어났을 때 패닉 위치
};
// 열거형 값이 variant 변형일 때 그 index번째 값. 변형이 맞는지는 먼저 Tag로 확인한다
struct ProjVariant {
    int variant;
    int index;
};
using Proj = std::variant<ProjField, ProjIndex, ProjVariant>;

struct Place {
    LocalId base;
    std::vector<Proj> projs;
};

// ---- 계산 (대입문의 오른쪽) ----

enum class BinOp { Add, Sub, Mul, Div, Mod, Lt, Le, Gt, Ge, Eq, Ne };
enum class UnOp { Neg, Not };

struct Use {
    Value value;
};
// 저장 위치의 값을 읽는다
struct Read {
    Place place;
};
// 배열이 든 값을 깊은 복사한다 (값 타입 의미론)
struct Copy {
    Value value;
    Type type;
};
struct Unary {
    UnOp op;
    Value operand;
};
struct Binary {
    BinOp op;
    Value lhs;
    Value rhs;
    Type operand_type;  // int, str(Add는 연결, 비교는 바이트 사전순), ==와 !=는 모든 값 타입 (구조 비교)
    SrcLoc loc;         // Div, Mod에서 0으로 나누기 패닉 위치
};
// 사용자 함수·메서드 호출. fn은 IR 함수 번호다 (제네릭 함수는 타입 인자마다 따로 만든다).
// self_ref가 있으면 mut self 메서드라 그 위치의 주소를 첫 인자로 넘긴다.
struct Call {
    FnId fn;
    std::vector<Value> args;
    std::optional<Place> self_ref;
};
// 내장 함수와 내장 메서드. 받는 값을 바꾸는 것(push, pop)은 target 위치를 바꾼다.
struct Intrinsic {
    Builtin op;
    std::vector<Value> args;  // 받는 값(receiver)이 있으면 args[0]
    std::optional<Place> target;
    Type elem;  // 배열 메서드의 원소 타입
    SrcLoc loc;
};
struct StructLit {
    Type type;
    std::vector<Value> fields;  // 필드 선언 순서
};
struct ArrayLit {
    Type type;
    std::vector<Value> elems;
};
struct ArrayFill {
    Type type;
    Value elem;
    Value count;
    SrcLoc loc;  // 개수가 음수일 때 패닉 위치
};
// 열거형 값 만들기. 값은 GC 힙에 두고 바꾸지 않으므로 여러 곳에서 공유해도 된다
struct EnumLit {
    Type type;
    int variant;
    std::vector<Value> args;
};
// 열거형 값이 어느 변형인가 (int)
struct Tag {
    Place place;
};

using Rvalue =
    std::variant<Use, Read, Copy, Unary, Binary, Call, Intrinsic, StructLit, ArrayLit, ArrayFill, EnumLit, Tag>;

// ---- 문장 ----

struct Stmt;
using Block = std::vector<Stmt>;

struct Assign {
    Place dst;
    Rvalue rvalue;
};
// 결과를 쓰지 않는 계산 (반환값 없는 함수 호출, push 등)
struct Eval {
    Rvalue rvalue;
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
    bool at_caller = false;  // prelude 안의 panic: 위치 대신 prelude 함수를 부른 위치(qy_caller)를 보여 준다
};
// prelude 함수를 부르기 직전에 부른 위치를 기록한다
struct SetCaller {
    SrcLoc loc;
};

struct Stmt {
    std::variant<Assign, Eval, Print, If, Loop, Break, Continue, Return, Unreachable, Panic, SetCaller> kind;
};

// ---- 함수와 프로그램 ----

struct LocalInfo {
    std::string name;  // 비어 있으면 임시 변수
    Type type;
    bool is_param;
    bool is_ref = false;  // mut self: 호출한 쪽 값의 주소로 받는다
};

struct Function {
    std::string name;  // 메서드면 "Point.dist2", 제네릭이면 "max<int>"
    std::vector<LocalInfo> locals;  // 앞쪽 num_params개가 매개변수
    int num_params = 0;
    Type ret = Type::Unit;
    Block body;
};

struct Program {
    std::vector<std::string> files;  // 소스 파일 경로 (SrcLoc::file)
    std::vector<Function> fns;
    int main_fn = 0;
};

inline Place place_of(LocalId id) { return Place{id, {}}; }

// 사람이 읽을 수 있는 형태로 출력한다 (qylang build --emit-ir)
std::string to_string(const Program& program);

}  // namespace qy::ir
