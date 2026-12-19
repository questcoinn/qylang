// 의미 분석 내부 헤더. src/sema/ 안의 파일만 include 한다. 밖에서는 src/sema.hpp의 analyze()만 쓴다.
// 파일마다 Sema의 한 구역을 정의한다 (docs/internals/pipeline.md#의미-분석).
#pragma once

#include <functional>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "ast.hpp"
#include "diagnostic.hpp"
#include "types.hpp"

namespace qy::sema {

bool skip(Type t);

std::string need(Type expected, Type actual);

std::string count_text(size_t n, const std::string& word);

size_t edit_distance(const std::string& a, const std::string& b);

std::string closest_name(const std::string& name, const std::vector<std::string>& candidates);

std::string suggestion(const std::string& name, const std::vector<std::string>& candidates);
bool has_attribute(const std::vector<Attribute>& attrs, const std::string& name);

template <typename Map>
std::vector<std::string> keys_of(const Map& m) {
    std::vector<std::string> names;
    for (const auto& [name, v] : m) names.push_back(name);
    return names;
}

// ---- 내장 함수와 내장 메서드 ----

inline const std::vector<std::string> kBuiltinFns = {"panic"};

struct BuiltinSig {
    Builtin builtin;
    std::vector<Type> params;  // self 제외
    Type ret;
    bool mut_self = false;
};

std::optional<Type> int_type_named(const std::string& name);

std::optional<BuiltinSig> internal_fn(const std::string& name);

LocalId place_root(const Expr& e);

// 모듈의 최상위 이름
struct Item {
    enum class Kind { Struct, Enum, Trait, Fn } kind;
    int id;  // 구조체·열거형 선언 번호, 트레잇 번호(TypeTable), 함수 번호
};

// 이름 경로(a.b.c)를 해석한 결과
struct PathRes {
    enum class Kind { Error, Module, Struct, Enum, Trait, Fn, Variant } kind;
    int id = -1;       // 모듈 번호, 선언 번호, 트레잇 번호, 함수 번호, 변형이면 열거형 선언 번호
    int variant = -1;
    std::string name;  // 보여 줄 이름
};

// ---- match 빠짐 검사용 생성자 ----

struct Ctor {
    enum class Kind { Variant, Bool, Int, Str } kind;
    int64_t i = 0;
    std::string s;
    bool operator==(const Ctor& o) const { return kind == o.kind && i == o.i && s == o.s; }
};

class Sema {
public:
    Sema(Program& program, Diagnostics& diag, bool require_main)
        : prog_(program), diag_(diag), tt_(type_table()), require_main_(require_main) {}

    void run();

private:
    // ================= 선언 모으기 =================  (sema/decls.cpp)

    void declare_items();
    void build_import_tables();
    void resolve_type_decls();
    std::vector<TypeParamInfo> resolve_generics(const std::vector<GenericParam>& gs, int module, std::vector<TypeParamInfo> prefix);
    void check_recursive_structs();
    void resolve_impl_targets();
    void collect_signatures();
    void check_attributes();
    void check_allow(const Attribute& attr, FnDecl& fn);
    void check_generic(const Attribute& attr);
    bool collect_target_bounds(const TypeExpr& t, std::vector<TypeParamInfo>& generics);
    void check_deprecated(const Attribute& attr, Span def, const std::string& what);
    void check_field_method_names();
    void check_impls();
    std::string signature_text(const FnDecl& fn, const std::vector<Type>& trait_args = {});
    static std::vector<Type> param_args(size_t n);
    void check_main();

    // ================= 자동 완성 =================  (sema/completion.cpp)

    // 사는 동안 타입 매개변수를 T0 대신 선언한 이름(T, K)으로 출력한다
    struct ParamNames {
        ParamNames(TypeTable& tt, const std::vector<TypeParamInfo>* names) : tt_(tt), saved_(tt.param_names) {
            tt.param_names = names;
        }
        ~ParamNames() { tt_.param_names = saved_; }
        TypeTable& tt_;
        const std::vector<TypeParamInfo>* saved_;
    };
    // 에디터가 커서 위치의 낱말을 kCompletionName으로 바꿔 보낸다. 그 이름을 만난 자리에서 쓸 수 있는
    // 이름을 모은다 (docs/internals/lsp.md#자동-완성)

    void add_completion(const std::string& label, Completion::Kind kind, std::string detail = {});
    std::string fn_detail(const FnDecl& fn) const;
    std::string variant_detail(int enum_decl, int variant) const;
    void add_item(const std::string& name, const Item& item);
    void complete_names();
    void complete_types(const std::string& qual);
    void complete_traits(const std::string& qual);
    void complete_after_dot(FieldExpr& f);
    void complete_path(const PathRes& base);
    void complete_members(Type t);

    // ================= 이름 해석 =================  (sema/names.cpp)

    void note_ref(Span use, std::optional<Span> def);
    std::optional<Span> path_def(const PathRes& p) const;
    std::optional<Span> item_def(const Item& item);
    const Item* find_item(const std::string& name) const;
    bool item_exported(const Item& item) const;
    bool member_visible(int decl_module, bool exported) const;
    std::string private_help(int decl_module) const;
    std::vector<std::string> visible_method_names(const std::unordered_map<std::string, int>& methods) const;
    std::optional<Item> module_item(int module, const std::string& name, Span span);
    std::optional<int> find_module(const std::string& alias) const;
    std::optional<TraitRef> resolve_trait(const TypeExpr& t);
    std::optional<int> resolve_trait_name(const TypeExpr& t);
    Type resolve_type(const TypeExpr& t);
    Type resolve_ret_type(const TypeExpr& t);
    std::optional<PathRes> resolve_path(const Expr& e);
    PathRes item_path(const Item& item, const std::string& name);
    std::string variant_display(int enum_decl, int variant) const;

    // ================= 타입 추론 =================  (sema/infer.cpp)

    Type fresh(Span span, const std::string& what);
    std::vector<Type> fresh_args(const std::vector<TypeParamInfo>& params, Span span, const std::string& owner);
    Type shallow(Type t) const;
    Type fresh_int(Span span);
    Type fresh_float(Span span);
    bool is_int_var(Type t) const;
    bool is_float_var(Type t) const;
    bool int_like(Type t) const;
    bool float_like(Type t) const;
    bool num_like(Type t) const;
    Type default_int(Type t);
    bool unify(Type a, Type b);
    bool unify_inner(Type a, Type b, std::vector<Type>& trail);
    bool fits(Type actual, Type expected);
    bool satisfies(Type t, const TraitRef& ref);
    bool satisfies(Type t, int trait) { return satisfies(t, TraitRef{trait, {}}); }
    bool is_eq_type(Type t, std::set<std::pair<int, int>>& visiting);
    std::optional<std::vector<Type>> implemented_args(Type t, int trait);
    // 트레잇 구현 impl이 타입 t에 맞으면 구현의 타입 매개변수(@generic)에 넣을 타입. loose면 t의 추론 변수는
    // 무엇과도 맞는다고 본다 (그때 정해지지 않은 자리는 Error)
    std::optional<std::vector<Type>> impl_args(const ImplDef& impl, Type t, bool loose = false);
    std::optional<ImplMatch> select_impl(Type t, const std::function<bool(const ImplDef&)>& want);
    std::string trait_ref_name(const TraitRef& ref);
    std::string bound_help(Type t, const TraitRef& ref);
    void require_bounds(const std::vector<TypeParamInfo>& params, const std::vector<Type>& args, Span span, const std::string& owner);
    void solve_obligations();

    // ================= 함수 검사 =================  (sema/fns.cpp)

    void check_fn(FnDecl& fn);
    std::string no_return_type_help(const FnDecl& fn, Type body) const;
    void need_ret_type(FnId f);
    void report_recursive(FnId f);
    void finish_inference(FnDecl& fn);
    void check_int_ranges();
    void bind_leftover(Type t);

    // ---- AST의 타입을 모두 zonk ----

    void zonk_block(Block& b);
    void zonk_stmt(Stmt& stmt);
    void zonk_pattern(Pattern& p);
    void zonk_expr(Expr& e);
    void warn_unused_locals(const FnDecl& fn);

    // ---- 범위와 변수 ----

    LocalId declare(const std::string& name, Span span, Type type, bool is_mut, bool is_param);
    // 이름이 가리키는 지역 변수. 익명 함수 안에서 바깥 변수를 찾으면 잡아서(capture) 익명 함수의 변수를 돌려준다.
    // use는 그 이름을 쓴 자리로, 잡을 수 없는 변수(바꿀 수 있는 변수)일 때 에러 위치다
    LocalId lookup(const std::string& name, Span use);
    // 지역 변수(바깥 함수의 것 포함)인가. 잡지 않고 보기만 한다
    bool is_local(const std::string& name) const;
    LocalId capture(const std::string& name, size_t level, Span use);
    void check_body(FnDecl& fn);
    std::vector<std::string> visible_locals() const;
    std::vector<std::string> callable_names() const;
    void expect_type(const Expr& e, Type expected, const std::string& context);
    void require_mutable(const Expr& target, const std::string& method, bool as_arg = false);

    // ================= 블록과 문장 =================  (sema/stmts.cpp)

    Type check_block(Block& block, bool new_scope = true, Type hint = Type::Error);
    void check_stmt(Stmt& stmt);
    void check(Stmt& stmt, ExprStmt& s);
    void check(Stmt& stmt, LetStmt& s);
    Type check_target(Expr& e);
    void check(Stmt& stmt, AssignStmt& s);
    void check(Stmt& stmt, ReturnStmt& s);
    void check(Stmt& stmt, BreakStmt&);
    void check(Stmt& stmt, ContinueStmt&);
    void check(Stmt& stmt, WhileStmt& s);
    void check(Stmt& stmt, ForStmt& s);

    // ================= 식 =================  (sema/exprs.cpp)

    Type check_expr(Expr& e, Type hint = Type::Error);
    Type check(Expr& e, IntLit&);
    Type check(Expr& e, FloatLit&);
    Type check(Expr&, BoolLit&);
    Type check(Expr&, StrLit&);
    Type check(Expr&, InterpExpr& interp);
    bool may_satisfy(Type t, int trait);
    int display_trait() const;
    Type check(Expr&, UnitLit&);
    Type check(Expr& e, NameExpr& name);
    Type path_value(Expr& e, const PathRes& path);
    Type fn_value(Expr& e, FnId id);
    Type check(Expr& e, FnRef&);
    Type check(Expr& e, LambdaExpr& l);
    Type make_enum(Expr& e, int enum_decl, int variant, std::vector<ExprPtr> args);
    Type check(Expr& e, UnaryExpr& u);
    Type check(Expr&, BinaryExpr& b);
    void float_mod_error(Span span, const std::string& op, Type t);
    Type check_int_operands(const Expr& lhs, const Expr& rhs, Span op_span, const std::string& op, const std::string& lhs_what = "", const std::string& rhs_what = "");
    std::string type_name_for_conv(Type t) const;
    void check_equality(const BinaryExpr& b, Type lt, Type rt, const std::string& op);

    // ---- 호출 ----  (sema/calls.cpp)

    Type check(Expr& e, CallExpr& call);
    Type check_callee_value(Expr& e, CallExpr& call, Type callee_type, const std::string& what);
    Type check_name_call(Expr& e, CallExpr& call, NameExpr& callee);
    Type check_path_call(Expr& e, CallExpr& call, const PathRes& path);
    Type finish_call(Expr& e, CallExpr& call, const std::vector<Type>& targs, bool receiver, const std::string& what);
    Type check_static_call(Expr& e, CallExpr& call, FieldExpr& field, const PathRes& owner);
    Type check_method_call(Expr& e, CallExpr& call, FieldExpr& field, bool base_checked = false);
    std::optional<BuiltinSig> builtin_method(Type recv, const std::string& name);
    std::vector<std::string> builtin_method_names(Type recv) const;
    bool check_args(const Expr& e, CallExpr& call, const std::vector<Type>& params, const std::string& what, const std::vector<bool>& muts = {});
    void check_mut_args(CallExpr& call, const std::string& what, const std::vector<bool>& muts);
    void reject_mut_args(const CallExpr& call, const std::string& what);
    static std::vector<bool> param_muts(const FnDecl& fn, bool receiver);
    bool check_args_loose(CallExpr& call);

    // ---- 필드, 인덱스, 리터럴 ----  (sema/exprs.cpp)

    Type check(Expr& e, FieldExpr& f);
    Type field_type(FieldExpr& f, Type base);
    Type check(Expr&, IndexExpr& ix);
    Type index_type(IndexExpr& ix, Type base);
    Type check(Expr& e, StructLit& lit);
    Type check(Expr&, EnumLit&);
    Type check(Expr& e, ArrayLit& lit);
    Type check(Expr&, ArrayFill& fill);

    // ---- if, 블록 ----

    Type check(Expr&, IfExpr& ife);
    Type join_branches(const IfExpr& ife, Type then_type, Type else_type);
    Type check(Expr&, BlockExpr& b);

    // ---- ? ----

    Type check(Expr& e, TryExpr& t);

    // ================= match =================  (sema/patterns.cpp)

    Type check(Expr& e, MatchExpr& m);
    enum class BindMode { Declare, Rebind };
    void check_pattern(Pattern& p, Type expected);
    void bind_name(Pattern& p, IdentPat& k, Type type);
    void check_or_pattern(OrPat& o, Type expected);
    bool match_enum_type(const Pattern& p, Type t, int enum_decl);
    void check_variant_pattern(Pattern& p, VariantPat& vp, Type t);

    // ---- 빠짐 검사 (Maranget, "Warnings for pattern matching") ----  (sema/exhaustive.cpp)

    using Row = std::vector<const Pattern*>;  // nullptr는 와일드카드

    static bool is_wild(const Pattern* p);
    static std::optional<Ctor> head_ctor(const Pattern* p);
    static std::vector<Row> specialize(const std::vector<Row>& rows, const Ctor& c, size_t arity);
    static std::vector<Row> expand_or(const std::vector<Row>& rows);
    std::string ctor_text(Type t, const Ctor& c, const std::vector<std::string>& subs);
    std::vector<Type> ctor_types(Type t, const Ctor& c);
    std::optional<std::vector<std::string>> useful(std::vector<Row> rows, const std::vector<Type>& types, Row q);
    void check_exhaustive(Expr& e, MatchExpr& m, Type scrut);

    // ================= 상태 =================  (sema/fns.cpp)

    struct VarOrigin {
        Type var;
        Span span;
        std::string what;
    };

    struct Obligation {
        Type type;
        int trait;
        std::vector<Type> args;  // 트레잇의 타입 인자 (추론 변수가 들어 있을 수 있다)
        Span span;
        std::string what;
        bool reported = false;
    };
    Program& prog_;
    Diagnostics& diag_;
    TypeTable& tt_;
    bool require_main_;

    std::vector<std::unordered_map<std::string, Item>> items_;  // 모듈별 최상위 이름
    std::unordered_map<std::string, Item> prelude_;             // prelude에서 export한 이름
    std::vector<std::unordered_map<std::string, int>> imports_;  // 모듈별: 가져온 모듈 이름 → 모듈 번호
    std::vector<std::unordered_map<std::string, Item>> imported_;  // 모듈별: import a.b.{x}로 가져온 이름
    std::unordered_map<std::string, std::pair<int, int>> bare_variants_;  // Some, None, Ok, Err
    std::vector<int> trait_ids_;  // TraitDecl 번호 → TypeTable 트레잇 번호
    std::vector<int> impl_ids_;   // ImplDecl 번호 → TypeTable impl 번호 (에러면 -1)

    int module_ = 0;                                  // 지금 보고 있는 모듈
    const std::vector<TypeParamInfo>* ctx_ = nullptr;  // 지금 보이는 타입 매개변수

    // 함수 검사 상태 (반환 타입 추론용)
    enum class FnCheck : uint8_t { NotYet, InProgress, Done };
    std::vector<FnCheck> fn_check_;
    std::vector<FnId> checking_;           // 검사 중인 함수들. 바깥 것이 앞이다
    std::unordered_set<FnId> recursive_;   // 반환 타입을 추론하다 순환을 만나 에러를 낸 함수

    // @deprecated (docs/spec/diagnostics.md#경고). 선언의 이름 위치(Span::start) → 경고 문구와 설명
    struct Deprecation {
        std::string what;     // "function 'sum'"
        std::string message;  // @deprecated("...")의 설명. 없으면 빈 문자열
    };
    std::unordered_map<uint32_t, Deprecation> deprecated_;
    std::unordered_set<uint32_t> deprecated_warned_;  // 경고한 사용 위치. 같은 이름을 두 번 해석해도 한 번만 낸다
    bool impl_head_ = false;  // 트레잇 구현의 머리(for 타입 impl 트레잇)를 해석하는 중
    bool deprecated_scope_ = false;  // @deprecated가 붙은 선언의 머리(필드 타입, 시그니처)를 해석하는 중
    bool in_deprecated_fn(const FnDecl& fn) const;
    void warn_deprecated(Span use, Span def);
    int var_base_ = 0;                     // 지금 함수에서 처음 만든 추론 변수 번호

    // 지금 검사 중인 함수
    FnDecl* fn_ = nullptr;
    std::vector<std::unordered_map<std::string, LocalId>> scopes_;
    int loop_depth_ = 0;
    Type hint_ = Type::Error;
    std::vector<VarOrigin> origins_;
    std::vector<Obligation> obligations_;
    std::unordered_set<int> never_vars_;
    std::vector<int> flag_trail_;       // unify가 정수 변수로 표시한 것. 실패하면 되돌린다
    std::vector<Expr*> int_lits_;       // 범위를 검사할 정수 리터럴
    std::vector<Pattern*> int_pats_;    // 범위를 검사할 정수 패턴
    std::vector<Expr*> float_lits_;     // 범위를 검사할 실수 리터럴
    std::vector<Expr*> negs_;           // 정수에 쓴 단항 - (부호 없는 정수면 에러)  // Never와 맞춰 본 추론 변수
    std::unordered_set<LocalId> pattern_locals_;

    // 패턴 검사 상태
    BindMode bind_mode_ = BindMode::Declare;
    std::unordered_map<std::string, LocalId>* pat_bindings_ = nullptr;
    std::unordered_set<std::string> rebound_;

    // 검사 중인 함수의 상태. 다른 함수를 먼저 검사할 때 저장했다가 되돌린다
    // 검사 중인 익명 함수 하나. outer는 바로 바깥 함수, scopes는 익명 함수를 만난 자리에서 보이던 바깥 변수들이다
    struct LambdaFrame {
        FnDecl* outer;
        std::vector<std::unordered_map<std::string, LocalId>> scopes;
        FnDecl* lam;
    };
    std::vector<LambdaFrame> lambda_frames_;  // 바깥 것부터

    struct SavedFnState {
        FnDecl* fn;
        int module;
        const std::vector<TypeParamInfo>* ctx;
        const std::vector<TypeParamInfo>* param_names;
        std::vector<std::unordered_map<std::string, LocalId>> scopes;
        int loop_depth;
        Type hint;
        std::vector<VarOrigin> origins;
        std::vector<Obligation> obligations;
        std::unordered_set<int> never_vars;
        std::vector<Expr*> int_lits;
        std::vector<Pattern*> int_pats;
        std::vector<Expr*> float_lits;
        std::vector<Expr*> negs;
        std::unordered_set<LocalId> pattern_locals;
        BindMode bind_mode;
        std::unordered_map<std::string, LocalId>* pat_bindings;
        std::unordered_set<std::string> rebound;
        int var_base;
        std::vector<LambdaFrame> lambda_frames;
    };
    SavedFnState save_fn_state();
    void restore_fn_state(SavedFnState&& s);
};

}  // namespace qy::sema
