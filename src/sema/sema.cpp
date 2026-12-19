// 의미 분석: 시작(run), analyze, 도우미 함수. Sema 클래스 선언은 sema_impl.hpp에 있다.
#include <algorithm>

#include "sema_impl.hpp"
#include "sema.hpp"

namespace qy::sema {

bool skip(Type t) { return t == Type::Never || t == Type::Error; }

// "expected int, found bool"
std::string need(Type expected, Type actual) {
    return "expected " + type_name(expected) + ", found " + type_name(actual);
}

// "1 argument", "2 arguments"
std::string count_text(size_t n, const std::string& word) {
    return std::to_string(n) + " " + word + (n == 1 ? "" : "s");
}

// 편집 거리: a를 b로 바꾸는 데 필요한 글자 삽입·삭제·교체 횟수 (레벤슈타인 거리)
size_t edit_distance(const std::string& a, const std::string& b) {
    std::vector<size_t> prev(b.size() + 1), cur(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) prev[j] = j;
    for (size_t i = 1; i <= a.size(); ++i) {
        cur[0] = i;
        for (size_t j = 1; j <= b.size(); ++j) {
            size_t replace = prev[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1);
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, replace});
        }
        std::swap(prev, cur);
    }
    return prev[b.size()];
}

// 후보 중 가장 비슷한 이름을 찾는다. 없으면 빈 문자열 (docs/spec/diagnostics.md#이름-제안)
std::string closest_name(const std::string& name, const std::vector<std::string>& candidates) {
    if (name.size() <= 1) return "";
    size_t limit = name.size() <= 5 ? 1 : 2;
    std::string best;
    size_t best_dist = limit + 1;
    for (const std::string& c : candidates) {
        if (c == name) continue;
        size_t d = edit_distance(name, c);
        if (d < best_dist || (d == best_dist && !best.empty() && c < best)) {
            best = c;
            best_dist = d;
        }
    }
    return best_dist <= limit ? best : "";
}

std::string suggestion(const std::string& name, const std::vector<std::string>& candidates) {
    std::string best = closest_name(name, candidates);
    return best.empty() ? "" : "a similar name exists: '" + best + "'";
}

// 정수 타입 이름이면 그 타입 (int는 따로 다룬다)
std::optional<Type> int_type_named(const std::string& name) {
    for (const IntTypeName& n : kIntTypes) {
        if (name == n.name) return n.type;
    }
    return std::nullopt;
}

// 표준 라이브러리 안에서만 쓰는 내부 함수
std::optional<BuiltinSig> internal_fn(const std::string& name) {
    TypeTable& tt = type_table();
    if (name == "__qy_print") return BuiltinSig{Builtin::Print, {Type::Str}, Type::Unit};
    if (name == "__qy_int_to_str") return BuiltinSig{Builtin::IntToStr, {Type::Int}, Type::Str};
    if (name == "__qy_u64_to_str") return BuiltinSig{Builtin::U64ToStr, {Type::U64}, Type::Str};
    if (name == "__qy_f64_to_str") return BuiltinSig{Builtin::FloatToStr, {Type::F64}, Type::Str};
    if (name == "__qy_f32_to_str") return BuiltinSig{Builtin::FloatToStr, {Type::F32}, Type::Str};
    if (name == "__qy_bool_to_str") return BuiltinSig{Builtin::BoolToStr, {Type::Bool}, Type::Str};
    if (name == "__qy_args") return BuiltinSig{Builtin::Args, {}, tt.array_of(Type::Str)};
    if (name == "__qy_read_file") return BuiltinSig{Builtin::ReadFile, {Type::Str}, Type::Str};
    if (name == "__qy_write_file") return BuiltinSig{Builtin::WriteFile, {Type::Str, Type::Str}, Type::Unit};
    if (name == "__qy_read_stdin") return BuiltinSig{Builtin::ReadStdin, {}, Type::Str};
    if (name == "__qy_read_line") return BuiltinSig{Builtin::ReadLine, {}, Type::Str};
    if (name == "__qy_eprint") return BuiltinSig{Builtin::Eprint, {Type::Str}, Type::Unit};
    if (name == "__qy_exit") return BuiltinSig{Builtin::Exit, {Type::Int}, Type::Never};
    if (name == "__qy_stdin_eof") return BuiltinSig{Builtin::StdinEof, {}, Type::Bool};
    if (name == "__qy_io_error") return BuiltinSig{Builtin::IoError, {}, Type::Str};
    return std::nullopt;
}

// 식이 가리키는 저장 위치의 뿌리 변수. a, a.x, a[i].y 모두 a다. 저장 위치가 아니면(임시 값) kNoLocal.
LocalId place_root(const Expr& e) {
    if (auto* n = std::get_if<NameExpr>(&e.kind)) return n->local;
    if (auto* f = std::get_if<FieldExpr>(&e.kind)) return f->field >= 0 ? place_root(*f->base) : kNoLocal;
    if (auto* i = std::get_if<IndexExpr>(&e.kind)) return place_root(*i->base);
    return kNoLocal;
}

void Sema::run() {
    tt_.clear();
    tt_.traits.push_back(TraitDef{"Eq", {}, -1, true, {}, {}});
    tt_.traits.push_back(TraitDef{"Hash", {}, -1, true, {}, {{"hash", -1}}});

    check_attributes();
    declare_items();
    build_import_tables();
    resolve_type_decls();
    check_recursive_structs();
    resolve_impl_targets();
    collect_signatures();
    check_impls();
    check_field_method_names();
    check_main();
    // 반환 타입을 추론하는 함수는 처음 불릴 때 먼저 검사한다(need_ret_type). 이미 검사했으면 건너뛴다
    fn_check_.assign(prog_.fns.size(), FnCheck::NotYet);
    for (size_t i = 0; i < prog_.fns.size(); ++i) {
        // 익명 함수는 바깥 함수를 검사할 때 함께 검사한다
        if (prog_.fns[i].has_body && !prog_.fns[i].is_lambda() && fn_check_[i] == FnCheck::NotYet) check_fn(prog_.fns[i]);
    }
}

}  // namespace qy::sema

namespace qy {

void analyze(Program& program, Diagnostics& diag, bool require_main) { sema::Sema(program, diag, require_main).run(); }

}  // namespace qy
