// 추상 구문 트리. 파서가 만들고 sema가 "sema가 채움" 필드를 채운다 (docs/internals/pipeline.md#의미-분석).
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
    Eprint,
    Exit,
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
    StrIterChars,  // s.iter_chars(): lower가 prelude의 CharIter { s, pos: 0 } 값으로 바꾼다
    StrTrim,
    StrContains,
    StrStartsWith,
    StrToInt,       // Option<정수나 실수>를 돌려준다. lowering이 아래 둘로 풀어서 만든다
    StrParseOk,     // 그 타입으로 읽을 수 있는가
    StrParseValue,  // 읽은 값
    StrJoin,        // [str].join(sep). 문자열 보간도 sep ""로 쓴다
    // 변환
    IntConv,   // 숫자 타입끼리: x.to_u8(), n.to_f64(). 정수끼리는 감싸고, 실수→정수는 끝값으로 고정한다
    WrapAdd,   // a.wrapping_add(b): -g에서도 늘 감싼다. lowering이 Binary로 바꾼다
    WrapSub,
    WrapMul,
    IntToStr,
    U64ToStr,
    FloatToStr,
    BoolToStr,
    // Hash 트레잇
    HashInt,
    HashStr,
    HashBool,
};

// 타입 표기. int, Point, point.Point, Pair<int, str>, [int], (), fn(int, mut [str]) => bool
struct TypeExpr {
    std::string qual;                // 모듈 이름 (point.Point의 point). 없으면 비어 있다
    std::string name;                // 배열, (), 함수 타입이면 비어 있다
    Span span;
    std::shared_ptr<TypeExpr> elem;  // 배열이면 원소 타입. 함수 타입이면 반환 타입 (없으면 null)
    std::vector<TypeExpr> args;      // 타입 인자. 함수 타입이면 매개변수 타입
    std::vector<bool> muts;          // 함수 타입의 매개변수마다 mut인가
    bool is_unit = false;            // ()
    bool is_never = false;           // ! (반환 타입에만 쓸 수 있다. 의미 분석이 검사한다)
    bool is_fn = false;              // 함수 타입
    std::vector<TypeExpr> bounds;    // 트레잇 구현의 대상 타입에서 이름 뒤에 쓴 제약: Box<T: Display>의 Display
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
    uint64_t value;         // 적은 수 그대로. 타입 범위 검사는 sema가 한다
    bool negated = false;   // sema가 채움. 바로 앞에 단항 -가 붙었는가 (-128은 i8 범위 안이다)
};

struct FloatLit {
    std::string text;  // 적은 그대로 ("1.5"). 타입(f32, f64)이 정해진 뒤 값으로 읽는다
};

struct BoolLit {
    bool value;
};

struct StrLit {
    std::string value;  // 이스케이프를 푼 바이트열
};

// 보간이 있는 문자열 "a{x}b". parts는 식 사이의 문자열이라 식보다 하나 많다(빈 문자열일 수 있다).
// exprs[i]는 파서가 x를 x.to_str() 호출로 감싼 CallExpr다
struct InterpExpr {
    std::vector<std::string> parts;
    std::vector<ExprPtr> exprs;
    Type parts_type = Type::Error;  // sema가 채움. 조각을 모아 둘 배열 [str]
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

// 함수·메서드·정적 메서드·모듈 함수 호출. 메서드 호출이면 callee가 FieldExpr이고 그 base가 받는 값이다.
// 열거형 변형 생성(Shape.Circle(1), Some(x))은 sema가 EnumLit로 바꾼다.
struct CallExpr {
    ExprPtr callee;
    std::vector<ExprPtr> args;
    std::vector<bool> mut_args;  // args[i] 앞에 mut을 썼는가: f(mut a)
    Span lparen;

    // sema가 채움. fn, builtin, trait 중 하나만 정해진다.
    FnId fn = kNoFn;
    Builtin builtin = Builtin::None;
    std::vector<Type> type_args;  // fn의 타입 매개변수에 들어갈 타입 (제네릭이 아니면 비어 있다)
    int trait = -1;               // 타입 매개변수 값의 트레잇 메서드 호출 (T: Show일 때 x.show())
    std::string trait_method;
    bool has_receiver = false;  // callee FieldExpr의 base를 첫 인자(self)로 넘긴다
    bool mut_receiver = false;  // 받는 값을 바꾸는 메서드 (mut self, push, pop)
    bool indirect = false;      // callee 식의 값(함수 값)을 부른다: f(1), b.on_click(1), fs[0](1)
};

// 함수 이름을 값으로 쓴 것. sema가 NameExpr, FieldExpr(io.print)를 이것으로 바꾼다
struct FnRef {
    FnId fn;
    std::vector<Type> type_args;  // 제네릭 함수의 타입 인자. 들어갈 자리의 타입으로 정한다
};

// 익명 함수 fn(x) { x + k }. 매개변수와 본문은 prog.fns[fn]에 있다 (OwnerKind::Lambda)
struct LambdaExpr {
    FnId fn;
    std::vector<LocalId> captured;  // sema가 채움. 잡은 바깥 변수 (바로 바깥 함수의 변수 번호. prog.fns[fn].captures의 outer)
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
    std::variant<int64_t, bool, std::string> value;  // 정수는 2의 보수 비트 (u64의 큰 값은 음수로 보인다)
    bool negative = false;                            // 정수 패턴 앞에 -를 썼는가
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
    std::variant<IntLit, FloatLit, BoolLit, StrLit, InterpExpr, UnitLit, NameExpr, UnaryExpr, BinaryExpr, CallExpr, FieldExpr, IndexExpr,
                 StructLit, EnumLit, ArrayLit, ArrayFill, IfExpr, BlockExpr, MatchExpr, TryExpr, FnRef, LambdaExpr>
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

// for x in arr: first=x / for i, x in arr: first=i, second=x / for i in a..b: first=i, iter=a, range_end=b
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
    LocalId elem_local = kNoLocal;   // 배열 원소 x, 또는 반복자가 준 값 x
    bool over_iterator = false;      // 배열이 아니라 Iterator를 구현한 값을 돈다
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
    bool is_mut = false;  // mut 매개변수: 부른 쪽의 변수를 직접 바꾼다 (mut self는 FnDecl::self_kind)
    bool typed = true;    // 타입을 적었는가. 익명 함수는 넘기는 자리에서 정할 수 있으면 생략한다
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
    bool is_capture = false;   // 익명 함수가 바깥에서 잡은 변수인가 (읽기만 한다)
};

// 익명 함수가 잡은 바깥 변수. outer는 바로 바깥 함수의 변수, inner는 익명 함수 안에서 그 값을 담는 변수다
struct Capture {
    LocalId outer;
    LocalId inner;
};

enum class SelfKind { None, Value, Mut };

// 속성의 인자 하나: 이름(T) 또는 문자열 리터럴("설명")
struct AttributeArg {
    bool is_string = false;
    std::string text;  // 이름, 또는 문자열의 값
    Span span;
};

// 선언 앞의 @이름(인자, ...) (docs/spec/syntax.md#속성)
struct Attribute {
    std::string name;
    Span span;  // @부터 닫는 괄호까지
    std::vector<AttributeArg> args;
};

// 메서드가 어디에 붙어 있는가
enum class OwnerKind { None, Struct, Enum, Trait, TraitImpl, Lambda };

struct FnDecl {
    std::string name;
    Span name_span;
    int module = 0;
    bool exported = false;
    std::optional<Span> export_span;     // 메서드 앞의 export 위치. 트레잇 메서드에 붙였을 때 에러를 낸다
    std::vector<GenericParam> generics;  // 함수 자신의 타입 매개변수
    std::vector<Param> params;           // 메서드면 params[0]이 self
    std::optional<TypeExpr> ret;
    Block body;
    bool has_body = true;  // 트레잇 선언 안의 메서드는 본문이 없다
    std::vector<Attribute> attributes;
    bool allow_unused = false;  // @allow(unused): 쓰지 않는 변수·매개변수 경고를 내지 않는다

    OwnerKind owner_kind = OwnerKind::None;
    std::string owner;    // 메서드면 타입(또는 트레잇) 이름. 에러 메시지용
    int owner_decl = -1;  // 구조체·열거형·트레잇 선언 번호, 트레잇 구현이면 impl 번호

    SelfKind self_kind = SelfKind::None;

    // sema가 채움. 타입 매개변수 전체(붙은 타입의 것 먼저, 자신의 것 뒤). Param(i)는 i번째다.
    std::vector<TypeParamInfo> type_params;
    std::vector<Type> param_types;
    Type ret_type = Type::Unit;
    bool infer_ret = false;  // 반환 타입을 적지 않아 본문에서 추론한다 (공개하지 않은 함수)
    Type self_type = Type::Error;   // 메서드면 붙은 타입
    std::vector<LocalInfo> locals;  // 앞쪽 params.size()개가 매개변수
    std::vector<Capture> captures;  // 익명 함수가 잡은 바깥 변수. 만들 때 값을 복사해 환경에 담는다

    bool is_method() const { return owner_kind != OwnerKind::None && owner_kind != OwnerKind::Lambda; }
    bool is_lambda() const { return owner_kind == OwnerKind::Lambda; }
    // 에러 메시지에 쓸 이름. 예: Point.dist2
    std::string display_name() const { return owner.empty() ? name : owner + "." + name; }
};

struct FieldDecl {
    std::string name;
    Span name_span;
    TypeExpr type;
    bool exported = false;  // export x: int. 없으면 구조체를 선언한 모듈 안에서만 쓴다
    std::vector<Attribute> attributes;
};

struct StructDecl {
    std::string name;
    Span name_span;
    int module = 0;
    bool exported = false;
    std::vector<GenericParam> generics;
    std::vector<FieldDecl> fields;
    std::vector<Attribute> attributes;
};

struct VariantDecl {
    std::string name;
    Span name_span;
    std::vector<TypeExpr> payload;
    std::vector<Attribute> attributes;
};

struct EnumDecl {
    std::string name;
    Span name_span;
    int module = 0;
    bool exported = false;
    std::vector<GenericParam> generics;
    std::vector<VariantDecl> variants;
    std::vector<Attribute> attributes;
};

struct TraitDecl {
    std::string name;
    Span name_span;
    int module = 0;
    bool exported = false;
    std::vector<GenericParam> generics;  // trait Source<T>의 T
    std::vector<FnId> methods;  // 본문 없는 메서드 선언
    std::vector<Attribute> attributes;
};

// for Point impl Show { ... }
struct ImplDecl {
    TypeExpr trait;
    TypeExpr target;
    Span span;
    int module = 0;
    std::vector<FnId> methods;
    std::vector<Attribute> attributes;
};

struct ImportedName {
    std::string name;
    Span span;
};

struct ImportDecl {
    std::vector<std::string> path;  // import geometry.point → {"geometry", "point"}
    Span span;
    bool has_names = false;           // import geometry.point.{origin, Point}: 모듈 이름 대신 이 이름들을 가져온다
    std::vector<ImportedName> names;
    int module = -1;  // 드라이버가 채움. 가져온 모듈 번호
};

struct Module {
    std::string path;  // "main", "geometry.point", "std.map"
    std::string name;  // 다른 모듈에서 부르는 이름: 경로의 마지막 부분
    bool is_std = false;
    bool is_prelude = false;
    std::vector<ImportDecl> imports;
    uint32_t source_base = 0;  // 드라이버가 채움. 이 모듈 파일의 첫 바이트의 전체 오프셋 (SourceFile::base)
};

// 자동 완성: 에디터가 커서 위치의 낱말을 이 이름으로 바꿔 검사를 부탁하면, 의미 분석은 이 이름을 만난
// 자리에서 쓸 수 있는 이름을 Program::completions에 모은다 (docs/internals/lsp.md).
inline constexpr const char* kCompletionName = "__qy_complete";

struct Completion {
    enum class Kind { Variable, Function, Method, Field, Struct, Enum, Trait, Variant, Module, TypeParam, Type, Keyword };
    std::string label;
    Kind kind;
    std::string detail;  // 타입이나 시그니처
};

// 이름을 쓴 곳과 그 이름이 가리키는 선언의 이름 위치. 에디터의 정의로 이동에 쓴다 (docs/internals/lsp.md).
// 모듈 이름이면 def는 모듈 파일의 처음(길이 0)이다.
struct NameRef {
    Span use;
    Span def;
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
    int iterator_trait = -1;    // prelude의 Iterator 트레잇 번호 (TypeTable::traits의 번호)
    int char_iter_struct = -1;  // prelude의 CharIter 구조체 번호
    FnId str_find_fn = kNoFn;   // prelude의 __qy_str_find. s.find(f)가 부른다
    FnId main_fn = kNoFn;
    std::vector<NameRef> name_refs;
    bool completion_found = false;  // 의미 분석이 kCompletionName을 만났는가
    std::vector<Completion> completions;
};

}  // namespace qy
