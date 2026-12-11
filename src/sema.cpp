#include "sema.hpp"

#include <algorithm>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace qy {

namespace {

// actual 타입의 값을 expected 자리에 쓸 수 있는가.
// Never(값을 만들지 않고 빠져나감)와 Error(이미 보고함)는 어디든 맞는 것으로 본다.
bool compatible(Type actual, Type expected) {
    return actual == expected || actual == Type::Never || actual == Type::Error || expected == Type::Error;
}

bool skip(Type t) { return t == Type::Never || t == Type::Error; }

// "int 필요 (현재: bool)"
std::string need(Type expected, Type actual) {
    return type_name(expected) + " 필요 (현재: " + type_name(actual) + ")";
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

// 오타로 보이는 이름에 대해 후보 중 가장 비슷한 이름을 찾는다. 없으면 빈 문자열.
// 5글자 이하는 1글자, 6글자 이상은 2글자까지 다른 것만 비슷하다고 본다.
// 한 글자 이름은 다른 한 글자 이름과 모두 1글자 차이라 제안하지 않는다.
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
    return best.empty() ? "" : "비슷한 이름이 있습니다: '" + best + "'";
}

// ---- 내장 함수와 내장 메서드 ----

const std::vector<std::string> kBuiltinFns = {"print", "panic", "args", "read_file", "write_file", "read_stdin"};

struct MethodSig {
    Builtin builtin;
    std::vector<Type> params;  // self 제외
    Type ret;
    bool mut_self;
};

// int, bool, str, 배열에 붙은 내장 메서드
std::optional<MethodSig> builtin_method(Type recv, const std::string& name) {
    TypeTable& tt = type_table();
    if (recv.is_array()) {
        Type elem = tt.elem(recv);
        if (name == "len") return MethodSig{Builtin::ArrLen, {}, Type::Int, false};
        if (name == "push") return MethodSig{Builtin::ArrPush, {elem}, Type::Unit, true};
        if (name == "pop") return MethodSig{Builtin::ArrPop, {}, elem, true};
        return std::nullopt;
    }
    if (recv == Type::Str) {
        Type strs = tt.array_of(Type::Str);
        if (name == "len") return MethodSig{Builtin::StrLen, {}, Type::Int, false};
        if (name == "byte_at") return MethodSig{Builtin::StrByteAt, {Type::Int}, Type::Int, false};
        if (name == "slice") return MethodSig{Builtin::StrSlice, {Type::Int, Type::Int}, Type::Str, false};
        if (name == "split") return MethodSig{Builtin::StrSplit, {Type::Str}, strs, false};
        if (name == "split_whitespace") return MethodSig{Builtin::StrSplitWs, {}, strs, false};
        if (name == "lines") return MethodSig{Builtin::StrLines, {}, strs, false};
        if (name == "trim") return MethodSig{Builtin::StrTrim, {}, Type::Str, false};
        if (name == "contains") return MethodSig{Builtin::StrContains, {Type::Str}, Type::Bool, false};
        if (name == "starts_with") return MethodSig{Builtin::StrStartsWith, {Type::Str}, Type::Bool, false};
        return std::nullopt;
    }
    if (recv == Type::Int && name == "to_str") return MethodSig{Builtin::IntToStr, {}, Type::Str, false};
    if (recv == Type::Bool && name == "to_str") return MethodSig{Builtin::BoolToStr, {}, Type::Str, false};
    return std::nullopt;
}

std::vector<std::string> builtin_method_names(Type recv) {
    if (recv.is_array()) return {"len", "push", "pop"};
    if (recv == Type::Str) {
        return {"len", "byte_at", "slice", "split", "split_whitespace", "lines", "trim", "contains", "starts_with"};
    }
    if (recv == Type::Int || recv == Type::Bool) return {"to_str"};
    return {};
}

// 식이 가리키는 저장 위치의 뿌리 변수. a, a.x, a[i].y 모두 a다. 저장 위치가 아니면(임시 값) kNoLocal.
LocalId place_root(const Expr& e) {
    if (auto* n = std::get_if<NameExpr>(&e.kind)) return n->local;
    if (auto* f = std::get_if<FieldExpr>(&e.kind)) return place_root(*f->base);
    if (auto* i = std::get_if<IndexExpr>(&e.kind)) return place_root(*i->base);
    return kNoLocal;
}

class Sema {
public:
    Sema(Program& program, Diagnostics& diag) : prog_(program), diag_(diag), tt_(type_table()) {}

    void run() {
        tt_.clear();
        collect_structs();
        collect_signatures();
        check_main();
        for (FnDecl& fn : prog_.fns) check_fn(fn);
    }

private:
    // ---- 선언 ----

    void collect_structs() {
        // 이름을 먼저 모두 등록해야 필드가 뒤에 선언된 구조체를 가리킬 수 있다
        for (const StructDecl& s : prog_.structs) {
            if (s.name == "int" || s.name == "bool" || s.name == "str") {
                diag_.error(s.name_span, "기본 타입 이름은 구조체 이름으로 쓸 수 없습니다: '" + s.name + "'");
            } else if (struct_ids_.count(s.name)) {
                diag_.error(s.name_span, "이미 선언된 구조체 '" + s.name + "'");
            } else {
                struct_ids_[s.name] = static_cast<int>(tt_.structs.size());
            }
            StructDef def;
            def.name = s.name;
            def.name_span = s.name_span;
            tt_.structs.push_back(std::move(def));
        }
        for (size_t i = 0; i < prog_.structs.size(); ++i) {
            const StructDecl& s = prog_.structs[i];
            StructDef& def = tt_.structs[i];
            for (const FieldDecl& f : s.fields) {
                if (def.field_index.count(f.name)) {
                    diag_.error(f.name_span, "이 구조체에 이미 '" + f.name + "' 필드가 있습니다");
                    continue;
                }
                def.field_index[f.name] = static_cast<int>(def.fields.size());
                def.fields.push_back(FieldDef{f.name, f.name_span, resolve_type(f.type)});
            }
        }
        check_recursive_structs();
    }

    // 구조체가 자기 자신을 값으로 담으면 크기가 무한하다. 배열은 내용을 힙에 두므로 괜찮다.
    void check_recursive_structs() {
        std::vector<int> state(tt_.structs.size(), 0);  // 0: 아직, 1: 방문 중, 2: 끝
        std::vector<int> path;                          // 지금 방문 중인 구조체들
        std::function<void(int)> visit = [&](int id) {
            state[id] = 1;
            path.push_back(id);
            for (const FieldDef& f : tt_.structs[id].fields) {
                if (!f.type.is_struct()) continue;
                if (state[f.type.id] == 1) {
                    // 순환을 이루는 구조체들: path에서 f.type부터 끝까지
                    auto from = std::find(path.begin(), path.end(), f.type.id);
                    std::string cycle;
                    for (auto it = from; it != path.end(); ++it) cycle += tt_.structs[*it].name + " → ";
                    cycle += tt_.structs[f.type.id].name;
                    std::string msg = from + 1 == path.end()
                                          ? "구조체가 자기 자신을 값으로 담고 있어 크기가 무한합니다 (" + cycle + ")"
                                          : "구조체들이 서로를 값으로 담고 있어 크기가 무한합니다 (" + cycle + ")";
                    diag_.error(f.span, msg, "배열로 감싸면 됩니다 (예: " + f.name + ": [" + type_name(f.type) + "])");
                } else if (state[f.type.id] == 0) {
                    visit(f.type.id);
                }
            }
            path.pop_back();
            state[id] = 2;
        };
        for (size_t i = 0; i < tt_.structs.size(); ++i) {
            if (state[i] == 0) visit(static_cast<int>(i));
        }
    }

    void collect_signatures() {
        for (size_t i = 0; i < prog_.fns.size(); ++i) {
            FnDecl& fn = prog_.fns[i];
            auto id = static_cast<FnId>(i);
            if (fn.is_method()) {
                auto it = struct_ids_.find(fn.owner);
                fn.owner_id = it == struct_ids_.end() ? -1 : it->second;
                if (fn.owner_id >= 0) {
                    StructDef& def = tt_.structs[fn.owner_id];
                    if (def.field_index.count(fn.name)) {
                        diag_.error(fn.name_span, "필드와 같은 이름의 메서드는 만들 수 없습니다: '" + fn.name + "'");
                    } else if (def.methods.count(fn.name)) {
                        diag_.error(fn.name_span, "이미 선언된 메서드 '" + fn.display_name() + "'");
                    } else {
                        def.methods[fn.name] = id;
                    }
                }
            } else if (is_builtin(fn.name)) {
                diag_.error(fn.name_span, "내장 함수와 같은 이름으로 함수를 선언할 수 없습니다: '" + fn.name + "'");
            } else if (fn_ids_.count(fn.name)) {
                diag_.error(fn.name_span, "이미 선언된 함수 '" + fn.name + "'");
            } else {
                fn_ids_[fn.name] = id;
            }
            fn.param_types.clear();
            for (const Param& p : fn.params) fn.param_types.push_back(resolve_type(p.type));
            fn.ret_type = fn.ret ? resolve_type(*fn.ret) : Type::Unit;
        }
    }

    Type resolve_type(const TypeExpr& t) {
        if (t.elem) {
            Type elem = resolve_type(*t.elem);
            return elem == Type::Error ? Type::Error : tt_.array_of(elem);
        }
        if (t.name == "int") return Type::Int;
        if (t.name == "bool") return Type::Bool;
        if (t.name == "str") return Type::Str;
        if (auto it = struct_ids_.find(t.name); it != struct_ids_.end()) return Type::struct_type(it->second);
        std::vector<std::string> names = {"int", "bool", "str"};
        for (const auto& [name, id] : struct_ids_) names.push_back(name);
        diag_.error(t.span, "알 수 없는 타입 '" + t.name + "' (사용 가능: int, bool, str, [타입], 구조체 이름)",
                    suggestion(t.name, names));
        return Type::Error;
    }

    void check_main() {
        auto it = fn_ids_.find("main");
        if (it == fn_ids_.end()) {
            diag_.error("main 함수가 없습니다");
            return;
        }
        const FnDecl& main_fn = prog_.fns[it->second];
        if (!main_fn.params.empty()) {
            diag_.error(main_fn.params[0].name_span, "main은 매개변수를 받을 수 없습니다");
        }
        if (main_fn.ret) diag_.error(main_fn.ret->span, "main은 값을 돌려줄 수 없습니다");
    }

    void check_fn(FnDecl& fn) {
        fn_ = &fn;
        fn.locals.clear();
        scopes_.clear();
        scopes_.emplace_back();
        loop_depth_ = 0;

        for (size_t i = 0; i < fn.params.size(); ++i) {
            const Param& p = fn.params[i];
            bool is_mut = i == 0 && fn.self_kind == SelfKind::Mut;
            declare(p.name, p.name_span, fn.param_types[i], is_mut, /*is_param=*/true);
        }

        // 함수 본문은 매개변수와 같은 범위다. 매개변수와 같은 이름으로 다시 선언하면 에러다.
        Type body = check_block(fn.body, /*new_scope=*/false, fn.ret_type);
        warn_unused_locals(fn);
        Span end = fn.body.tail ? fn.body.tail->span : fn.body.rbrace;

        if (body == Type::Never || body == Type::Error || fn.ret_type == Type::Error) return;
        if (fn.ret_type == Type::Unit) {
            if (body != Type::Unit) {
                diag_.error(end, "함수 끝의 식이 " + type_name(body) + " 값을 만들지만, 함수 '" + fn.display_name() +
                                     "'에는 반환 타입이 없습니다");
            }
        } else if (body == Type::Unit) {
            diag_.error(fn.body.rbrace, "함수 '" + fn.display_name() + "'는 " + type_name(fn.ret_type) +
                                            " 값을 돌려줘야 하는데, 마지막에 값이 없습니다");
        } else if (body != fn.ret_type) {
            diag_.error(end, "반환값: " + need(fn.ret_type, body));
        }
    }

    // 쓰지 않는 변수·매개변수, 바꾸지 않는 mut 변수. 이름이 _로 시작하면 경고하지 않는다.
    void warn_unused_locals(const FnDecl& fn) {
        for (size_t i = 0; i < fn.locals.size(); ++i) {
            const LocalInfo& local = fn.locals[i];
            bool is_self = i == 0 && fn.self_kind != SelfKind::None;
            if (is_self) {
                // self를 쓰지 않는 메서드는 흔하므로 경고하지 않는다. mut self만 검사한다.
                if (fn.self_kind == SelfKind::Mut && !local.assigned) {
                    diag_.warning(local.span, "메서드 '" + fn.display_name() + "'에서 self를 바꾸지 않으므로 mut가 필요 없습니다");
                }
                continue;
            }
            if (local.name.empty() || local.name[0] == '_') continue;
            if (!local.used) {
                diag_.warning(local.span,
                              std::string(local.is_param ? "쓰지 않는 매개변수" : "쓰지 않는 변수") + " '" +
                                  local.name + "'",
                              "일부러 쓰지 않는다면 이름 앞에 _를 붙이세요 (예: '_" + local.name + "')");
            } else if (local.is_mut && !local.assigned) {
                diag_.warning(local.span, "변수 '" + local.name + "'의 값을 바꾸지 않으므로 mut가 필요 없습니다");
            }
        }
    }

    // ---- 범위와 변수 ----

    LocalId declare(const std::string& name, Span span, Type type, bool is_mut, bool is_param) {
        auto& scope = scopes_.back();
        if (scope.count(name)) {
            diag_.error(span, "이 블록에 이미 '" + name + "' 변수가 있습니다");
        }
        auto id = static_cast<LocalId>(fn_->locals.size());
        fn_->locals.push_back(LocalInfo{name, type, is_mut, is_param, span});
        scope[name] = id;
        return id;
    }

    LocalId lookup(const std::string& name) const {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
            auto found = it->find(name);
            if (found != it->end()) return found->second;
        }
        return kNoLocal;
    }

    // 지금 보이는 변수 이름들 (이름 제안용)
    std::vector<std::string> visible_locals() const {
        std::vector<std::string> names;
        for (const auto& scope : scopes_) {
            for (const auto& [name, id] : scope) names.push_back(name);
        }
        return names;
    }

    // 부를 수 있는 함수 이름들 (이름 제안용)
    std::vector<std::string> callable_names() const {
        std::vector<std::string> names = kBuiltinFns;
        for (const auto& [name, id] : fn_ids_) names.push_back(name);
        return names;
    }

    std::vector<std::string> struct_names() const {
        std::vector<std::string> names;
        for (const auto& [name, id] : struct_ids_) names.push_back(name);
        return names;
    }

    static bool is_builtin(const std::string& name) {
        return std::find(kBuiltinFns.begin(), kBuiltinFns.end(), name) != kBuiltinFns.end();
    }
    bool is_fn_name(const std::string& name) const { return is_builtin(name) || fn_ids_.count(name); }

    // 이름이 변수가 아니고 구조체 이름인가 (Point.new 같은 정적 메서드 호출)
    std::optional<int> type_name_expr(const Expr& e) const {
        auto* n = std::get_if<NameExpr>(&e.kind);
        if (!n || lookup(n->name) != kNoLocal) return std::nullopt;
        auto it = struct_ids_.find(n->name);
        if (it == struct_ids_.end()) return std::nullopt;
        return it->second;
    }

    // 값이 expected 타입인지 검사한다. 틀리면 "<문맥>: int 필요 (현재: bool)" 에러.
    void expect_type(const Expr& e, Type expected, const std::string& context) {
        if (!compatible(e.type, expected)) diag_.error(e.span, context + ": " + need(expected, e.type));
    }

    // target이 바꿀 수 있는 저장 위치인지 검사한다. method가 비어 있지 않으면 그 메서드를 부르는 경우다.
    void require_mutable(const Expr& target, const std::string& method) {
        LocalId root = place_root(target);
        bool whole = std::holds_alternative<NameExpr>(target.kind);
        std::string via = method.empty() ? "" : " (값을 바꾸는 메서드: '" + method + "')";
        if (root == kNoLocal) {
            if (target.type != Type::Error) diag_.error(target.span, "임시 값은 바꿀 수 없습니다" + via);
            return;
        }
        LocalInfo& info = fn_->locals[root];
        info.assigned = true;
        if (info.is_mut) return;
        bool is_self = root == 0 && fn_->self_kind != SelfKind::None;
        if (is_self) {
            diag_.error(target.span, "self를 바꾸려면 메서드를 'mut self'로 선언하세요" + via);
        } else if (info.is_param) {
            diag_.error(target.span, whole && method.empty() ? "매개변수 '" + info.name + "'에는 대입할 수 없습니다"
                                                             : "매개변수 '" + info.name + "'의 값은 바꿀 수 없습니다" + via);
        } else if (info.is_loop_var) {
            diag_.error(target.span,
                        whole && method.empty() ? "반복 변수 '" + info.name + "'에는 대입할 수 없습니다"
                                                : "반복 변수 '" + info.name + "'의 값은 바꿀 수 없습니다" + via,
                        "바꾸려면 'let mut' 변수에 복사하세요 (예: let mut v = " + info.name + ")");
        } else if (whole && method.empty()) {
            diag_.error(target.span,
                        "불변 변수 '" + info.name + "'에 대입할 수 없습니다. 바꾸려면 'let mut'로 선언하세요");
        } else {
            diag_.error(target.span,
                        "불변 변수 '" + info.name + "'의 값을 바꿀 수 없습니다. 바꾸려면 'let mut'로 선언하세요" + via);
        }
    }

    // ---- 블록과 문장 ----

    Type check_block(Block& block, bool new_scope = true, Type hint = Type::Error) {
        if (new_scope) scopes_.emplace_back();
        bool diverged = false;
        bool warned_unreachable = false;
        // 앞 문장이 빠져나간 뒤의 코드는 실행되지 않는다. 블록마다 첫 위치에만 경고한다.
        auto warn_if_unreachable = [&](Span span) {
            if (diverged && !warned_unreachable) {
                diag_.warning(span, "도달할 수 없는 코드입니다",
                              "앞에서 return, break, continue, panic 등으로 이미 빠져나갑니다");
                warned_unreachable = true;
            }
        };
        for (Stmt& stmt : block.stmts) {
            warn_if_unreachable(stmt.span);
            check_stmt(stmt);
            if (stmt.diverges) diverged = true;
        }
        Type type = Type::Unit;
        if (block.tail) {
            warn_if_unreachable(block.tail->span);
            type = check_expr(*block.tail, hint);
        }
        if (diverged) type = Type::Never;
        if (new_scope) scopes_.pop_back();
        block.type = type;
        return type;
    }

    void check_stmt(Stmt& stmt) {
        std::visit([&](auto& s) { check(stmt, s); }, stmt.kind);
    }

    void check(Stmt& stmt, ExprStmt& s) { stmt.diverges = check_expr(*s.expr) == Type::Never; }

    void check(Stmt& stmt, LetStmt& s) {
        Type var_type;
        Type init;
        if (s.type) {
            var_type = resolve_type(*s.type);
            init = check_expr(*s.init, var_type);
            if (!compatible(init, var_type)) diag_.error(s.init->span, "변수 '" + s.name + "': " + need(var_type, init));
        } else {
            init = check_expr(*s.init);
            if (init == Type::Unit) {
                diag_.error(s.init->span, "값이 없는 식(타입 ())은 변수에 담을 수 없습니다");
                var_type = Type::Error;
            } else if (init == Type::Never) {
                diag_.error(s.init->span, "이 식은 값을 만들지 않습니다 (모든 경로가 return, break, continue로 빠져나갑니다)");
                var_type = Type::Error;
            } else {
                var_type = init;
            }
        }
        // 초기값을 먼저 검사한 뒤 선언한다. let x = x + 1 의 오른쪽 x는 바깥 변수다.
        s.local = declare(s.name, s.name_span, var_type, s.is_mut, /*is_param=*/false);
        stmt.diverges = init == Type::Never;
    }

    // 대입 대상(이름, 필드, 원소)을 검사한다. 대입은 읽기가 아니므로 뿌리 변수를 used로 표시하지 않는다.
    Type check_target(Expr& e) {
        if (auto* n = std::get_if<NameExpr>(&e.kind)) {
            LocalId id = lookup(n->name);
            if (id == kNoLocal) {
                if (is_fn_name(n->name)) {
                    diag_.error(e.span, "함수 이름에는 대입할 수 없습니다: '" + n->name + "'");
                } else {
                    diag_.error(e.span, "알 수 없는 이름 '" + n->name + "'", suggestion(n->name, visible_locals()));
                }
                e.type = Type::Error;
                return e.type;
            }
            n->local = id;
            e.type = fn_->locals[id].type;
            return e.type;
        }
        if (auto* f = std::get_if<FieldExpr>(&e.kind)) {
            Type base = check_target(*f->base);
            e.type = field_type(e, *f, base);
            return e.type;
        }
        if (auto* ix = std::get_if<IndexExpr>(&e.kind)) {
            Type base = check_target(*ix->base);
            check_expr(*ix->index);
            e.type = index_type(e, *ix, base);
            return e.type;
        }
        return check_expr(e);  // 파서가 막으므로 오지 않는다
    }

    void check(Stmt& stmt, AssignStmt& s) {
        Type target_type = check_target(*s.target);
        if (target_type != Type::Error) require_mutable(*s.target, "");

        std::string what;
        if (auto* n = std::get_if<NameExpr>(&s.target->kind)) {
            what = "변수 '" + n->name + "'";
        } else if (auto* f = std::get_if<FieldExpr>(&s.target->kind)) {
            what = "필드 '" + f->name + "'";
        } else {
            what = "배열 원소";
        }

        Type value = check_expr(*s.value, target_type);
        if (s.op) {
            std::string op = std::string("'") + binary_op_text(*s.op) + "='";
            bool str_ok = *s.op == BinaryOp::Add && target_type == Type::Str;
            if (str_ok) {
                expect_type(*s.value, Type::Str, op + " 오른쪽");
            } else {
                if (!compatible(target_type, Type::Int)) {
                    diag_.error(s.op_span, op + " 연산은 " + (*s.op == BinaryOp::Add ? "int나 str" : std::string("int")) +
                                               "에만 쓸 수 있습니다 (현재: " + type_name(target_type) + ")");
                }
                expect_type(*s.value, Type::Int, op + " 오른쪽");
            }
        } else if (!compatible(value, target_type)) {
            diag_.error(s.value->span, what + ": " + need(target_type, value));
        }
        stmt.diverges = value == Type::Never;
    }

    void check(Stmt& stmt, ReturnStmt& s) {
        Type ret = fn_->ret_type;
        if (s.value) {
            Type value = check_expr(*s.value, ret);
            if (ret == Type::Unit) {
                diag_.error(stmt.span, "반환 타입이 없는 함수에서는 값 없이 return만 쓸 수 있습니다");
            } else if (!compatible(value, ret)) {
                diag_.error(s.value->span, "반환값: " + need(ret, value));
            }
        } else if (ret != Type::Unit && ret != Type::Error) {
            diag_.error(stmt.span, "return에 " + type_name(ret) + " 값 필요");
        }
        stmt.diverges = true;
    }

    void check(Stmt& stmt, BreakStmt&) {
        if (loop_depth_ == 0) diag_.error(stmt.span, "break는 반복문 안에서만 쓸 수 있습니다");
        stmt.diverges = true;
    }

    void check(Stmt& stmt, ContinueStmt&) {
        if (loop_depth_ == 0) diag_.error(stmt.span, "continue는 반복문 안에서만 쓸 수 있습니다");
        stmt.diverges = true;
    }

    void check(Stmt& stmt, WhileStmt& s) {
        check_expr(*s.cond);
        expect_type(*s.cond, Type::Bool, "while 조건");
        ++loop_depth_;
        check_block(s.body);  // 본문의 값은 버린다
        --loop_depth_;
        stmt.diverges = false;
    }

    void check(Stmt& stmt, ForStmt& s) {
        Type iter = check_expr(*s.iter);
        Type index_type = Type::Error;
        Type elem_type = Type::Error;
        bool has_index = false;
        bool has_elem = false;

        if (s.range_end) {
            check_expr(*s.range_end);
            expect_type(*s.iter, Type::Int, "범위 시작");
            expect_type(*s.range_end, Type::Int, "범위 끝");
            if (s.second) diag_.error(s.second_span, "범위 반복에는 변수를 하나만 쓸 수 있습니다");
            index_type = Type::Int;
            has_index = true;
        } else {
            if (iter.is_array()) {
                elem_type = tt_.elem(iter);
            } else if (iter == Type::Str) {
                diag_.error(s.iter->span, "문자열은 바로 반복할 수 없습니다",
                            "split_whitespace()나 lines()로 나눈 배열을 반복하세요");
            } else if (!skip(iter)) {
                diag_.error(s.iter->span, "for 반복 대상: 배열 필요 (현재: " + type_name(iter) + ")",
                            "정수 범위는 'for i in 0..n'처럼 씁니다");
            }
            has_elem = true;
            has_index = s.second.has_value();
            index_type = Type::Int;
        }

        // 반복 변수는 본문 블록 바깥 범위에 둔다. 본문에서 같은 이름으로 다시 선언(가리기)할 수 있다.
        scopes_.emplace_back();
        if (has_index && has_elem) {
            s.index_local = declare(s.first, s.first_span, index_type, false, false);
            s.elem_local = declare(*s.second, s.second_span, elem_type, false, false);
        } else if (has_elem) {
            s.elem_local = declare(s.first, s.first_span, elem_type, false, false);
        } else {
            s.index_local = declare(s.first, s.first_span, index_type, false, false);
        }
        if (s.index_local != kNoLocal) fn_->locals[s.index_local].is_loop_var = true;
        if (s.elem_local != kNoLocal) fn_->locals[s.elem_local].is_loop_var = true;
        ++loop_depth_;
        check_block(s.body);
        --loop_depth_;
        scopes_.pop_back();
        stmt.diverges = iter == Type::Never;
    }

    // ---- 식 ----

    // hint: 이 식이 들어갈 자리의 타입. 빈 배열 [] 처럼 스스로 타입을 정할 수 없는 식이 쓴다.
    Type check_expr(Expr& e, Type hint = Type::Error) {
        Type saved = hint_;
        hint_ = hint;
        e.type = std::visit([&](auto& node) { return check(e, node); }, e.kind);
        hint_ = saved;
        return e.type;
    }

    Type check(Expr&, IntLit&) { return Type::Int; }
    Type check(Expr&, BoolLit&) { return Type::Bool; }
    Type check(Expr&, StrLit&) { return Type::Str; }

    Type check(Expr& e, NameExpr& name) {
        LocalId id = lookup(name.name);
        if (id != kNoLocal) {
            name.local = id;
            fn_->locals[id].used = true;
            return fn_->locals[id].type;
        }
        if (is_fn_name(name.name)) {
            diag_.error(e.span, "함수 이름은 값으로 쓸 수 없습니다: '" + name.name + "'");
        } else if (struct_ids_.count(name.name)) {
            diag_.error(e.span, "구조체 이름은 값으로 쓸 수 없습니다: '" + name.name + "'",
                        "값을 만들려면 " + name.name + " { ... }처럼 씁니다");
        } else if (name.name == "self") {
            diag_.error(e.span, "self는 impl 블록의 메서드 안에서만 쓸 수 있습니다");
        } else {
            diag_.error(e.span, "알 수 없는 이름 '" + name.name + "'", suggestion(name.name, visible_locals()));
        }
        return Type::Error;
    }

    Type check(Expr&, UnaryExpr& u) {
        Type t = check_expr(*u.operand);
        if (t == Type::Never) return Type::Never;
        if (u.op == UnaryOp::Neg) {
            expect_type(*u.operand, Type::Int, "'-' 연산");
            return Type::Int;
        }
        expect_type(*u.operand, Type::Bool, "'!' 연산");
        return Type::Bool;
    }

    Type check(Expr&, BinaryExpr& b) {
        Type lt = check_expr(*b.lhs);
        Type rt = check_expr(*b.rhs);
        std::string op = std::string("'") + binary_op_text(b.op) + "' 연산";

        Type result = Type::Bool;
        if (b.op == BinaryOp::And || b.op == BinaryOp::Or) {
            expect_type(*b.lhs, Type::Bool, op);
            expect_type(*b.rhs, Type::Bool, op);
        } else if (b.op == BinaryOp::Eq || b.op == BinaryOp::Ne) {
            check_equality(b, lt, rt, op);
        } else {
            // 산술 연산과 대소 비교. + 와 대소 비교는 문자열끼리도 된다.
            bool str_allowed = b.op == BinaryOp::Add || is_comparison(b.op);
            bool any_str = lt == Type::Str || rt == Type::Str;
            if (str_allowed && any_str) {
                if (!skip(lt) && !skip(rt) && lt != rt) {
                    Type other = lt == Type::Str ? rt : lt;
                    std::string help = other == Type::Int || other == Type::Bool
                                           ? "값을 문자열로 바꾸려면 to_str()을 쓰세요 (예: n.to_str())"
                                           : "";
                    diag_.error(b.op_span,
                                op + "의 양쪽 타입이 다릅니다 (" + type_name(lt) + ", " + type_name(rt) + ")", help);
                }
                if (b.op == BinaryOp::Add) result = Type::Str;
            } else {
                expect_type(*b.lhs, Type::Int, op);
                expect_type(*b.rhs, Type::Int, op);
                if (is_arithmetic(b.op)) result = Type::Int;
            }
        }

        // 왼쪽이 빠져나가면 전체가 빠져나간다. &&, ||의 오른쪽은 실행되지 않을 수도 있으므로 예외다.
        if (lt == Type::Never) return Type::Never;
        if (rt == Type::Never && b.op != BinaryOp::And && b.op != BinaryOp::Or) return Type::Never;
        return result;
    }

    void check_equality(const BinaryExpr& b, Type lt, Type rt, const std::string& op) {
        if (skip(lt) || skip(rt)) return;
        for (const Expr* side : {b.lhs.get(), b.rhs.get()}) {
            if (!is_value_type(side->type)) {
                diag_.error(side->span, op + ": 값 필요 (현재: " + type_name(side->type) + ")");
                return;
            }
            if (side->type.is_struct() || side->type.is_array()) {
                diag_.error(b.op_span, op + ": 구조체와 배열은 아직 비교할 수 없습니다 (현재: " +
                                           type_name(side->type) + ")",
                            "필드나 원소를 하나씩 비교하세요");
                return;
            }
        }
        if (lt != rt) {
            diag_.error(b.op_span, op + "의 양쪽 타입이 다릅니다 (" + type_name(lt) + ", " + type_name(rt) + ")");
        }
    }

    // ---- 호출 ----

    Type check(Expr& e, CallExpr& call) {
        if (auto* callee = std::get_if<NameExpr>(&call.callee->kind)) return check_fn_call(e, call, *callee);
        if (auto* field = std::get_if<FieldExpr>(&call.callee->kind)) {
            if (auto sid = type_name_expr(*field->base)) return check_static_call(e, call, *field, *sid);
            return check_method_call(e, call, *field);
        }
        diag_.error(call.callee->span, "호출할 수 없는 식입니다");
        check_args_loose(call);
        return Type::Error;
    }

    Type check_fn_call(Expr& e, CallExpr& call, NameExpr& callee) {
        const std::string& name = callee.name;

        if (LocalId id = lookup(name); id != kNoLocal) {
            diag_.error(call.callee->span, "호출할 수 없는 값입니다: '" + name + "' (" +
                                               type_name(fn_->locals[id].type) + " 변수)");
            check_args_loose(call);
            return Type::Error;
        }

        if (name == "print") {
            call.builtin = Builtin::Print;
            bool diverges = check_args_loose(call);
            if (call.args.size() != 1) {
                diag_.error(e.span, "print는 인자를 1개 받습니다 (현재 " + std::to_string(call.args.size()) + "개)");
            } else {
                Type t = call.args[0]->type;
                if (!is_printable(t) && !skip(t)) {
                    std::string help = t.is_struct() || t.is_array() ? "필드나 원소를 하나씩 출력하세요" : "";
                    diag_.error(call.args[0]->span, "print할 수 없는 값입니다 (타입: " + type_name(t) + ")", help);
                }
            }
            return diverges ? Type::Never : Type::Unit;
        }

        // panic("메시지"): 위치와 메시지를 출력하고 프로그램을 끝낸다. 돌아오지 않으므로 타입은 !
        if (name == "panic") {
            call.builtin = Builtin::Panic;
            check_args_loose(call);
            if (call.args.size() != 1) {
                diag_.error(e.span, "panic은 인자를 1개 받습니다 (현재 " + std::to_string(call.args.size()) + "개)");
            } else {
                expect_type(*call.args[0], Type::Str, "panic 메시지");
            }
            return Type::Never;
        }

        struct Sig {
            Builtin b;
            std::vector<Type> params;
            Type ret;
        };
        std::optional<Sig> builtin;
        if (name == "args") builtin = Sig{Builtin::Args, {}, tt_.array_of(Type::Str)};
        if (name == "read_file") builtin = Sig{Builtin::ReadFile, {Type::Str}, Type::Str};
        if (name == "write_file") builtin = Sig{Builtin::WriteFile, {Type::Str, Type::Str}, Type::Unit};
        if (name == "read_stdin") builtin = Sig{Builtin::ReadStdin, {}, Type::Str};
        if (builtin) {
            call.builtin = builtin->b;
            bool diverges = check_args(e, call, builtin->params, "함수 '" + name + "'");
            return diverges ? Type::Never : builtin->ret;
        }

        auto it = fn_ids_.find(name);
        if (it == fn_ids_.end()) {
            if (struct_ids_.count(name)) {
                diag_.error(call.callee->span, "구조체는 함수처럼 부를 수 없습니다: '" + name + "'",
                            "값을 만들려면 " + name + " { ... }처럼 쓰거나 정적 메서드(예: " + name + ".new())를 부르세요");
            } else {
                diag_.error(call.callee->span, "알 수 없는 함수 '" + name + "'", suggestion(name, callable_names()));
            }
            check_args_loose(call);
            return Type::Error;
        }

        call.fn = it->second;
        const FnDecl& target = prog_.fns[call.fn];
        bool diverges = check_args(e, call, target.param_types, "함수 '" + name + "'");
        return diverges ? Type::Never : target.ret_type;
    }

    // Point.new(1, 2)
    Type check_static_call(Expr& e, CallExpr& call, FieldExpr& field, int struct_id) {
        const StructDef& def = tt_.structs[struct_id];
        call.callee->type = Type::Error;
        field.base->type = Type::Error;
        auto it = def.methods.find(field.name);
        if (it == def.methods.end()) {
            std::vector<std::string> names;
            for (const auto& [n, id] : def.methods) names.push_back(n);
            diag_.error(field.name_span, "구조체 '" + def.name + "'에 '" + field.name + "' 메서드가 없습니다",
                        suggestion(field.name, names));
            check_args_loose(call);
            return Type::Error;
        }
        const FnDecl& target = prog_.fns[it->second];
        if (target.self_kind != SelfKind::None) {
            diag_.error(field.name_span, "self를 받는 메서드는 구조체 이름으로 부를 수 없습니다: '" + field.name + "'",
                        "값.메서드(...) 형태로 부르세요 (예: p." + field.name + "(...))");
            check_args_loose(call);
            return Type::Error;
        }
        call.fn = it->second;
        bool diverges = check_args(e, call, target.param_types, "메서드 '" + target.display_name() + "'");
        return diverges ? Type::Never : target.ret_type;
    }

    // p.dist2(q), v.push(1), s.len()
    Type check_method_call(Expr& e, CallExpr& call, FieldExpr& field) {
        Type recv = check_expr(*field.base);
        call.callee->type = Type::Error;
        if (skip(recv)) {
            bool diverges = check_args_loose(call);
            return recv == Type::Never || diverges ? Type::Never : Type::Error;
        }
        call.has_receiver = true;

        if (recv.is_struct()) {
            const StructDef& def = tt_.structs[recv.id];
            auto it = def.methods.find(field.name);
            if (it == def.methods.end()) {
                if (def.field_index.count(field.name)) {
                    diag_.error(field.name_span, "필드는 호출할 수 없습니다: '" + field.name + "'");
                } else {
                    std::vector<std::string> names;
                    for (const auto& [n, id] : def.methods) names.push_back(n);
                    diag_.error(field.name_span, "구조체 '" + def.name + "'에 '" + field.name + "' 메서드가 없습니다",
                                suggestion(field.name, names));
                }
                check_args_loose(call);
                return Type::Error;
            }
            const FnDecl& target = prog_.fns[it->second];
            if (target.self_kind == SelfKind::None) {
                diag_.error(field.name_span, "self가 없는 정적 메서드는 값으로 부를 수 없습니다: '" + field.name + "'",
                            def.name + "." + field.name + "(...)처럼 구조체 이름으로 부르세요");
                check_args_loose(call);
                return Type::Error;
            }
            call.fn = it->second;
            call.mut_receiver = target.self_kind == SelfKind::Mut;
            if (call.mut_receiver) require_mutable(*field.base, field.name);
            std::vector<Type> params(target.param_types.begin() + 1, target.param_types.end());
            bool diverges = check_args(e, call, params, "메서드 '" + target.display_name() + "'");
            return diverges ? Type::Never : target.ret_type;
        }

        auto sig = builtin_method(recv, field.name);
        if (!sig) {
            diag_.error(field.name_span, type_name(recv) + " 타입에는 '" + field.name + "' 메서드가 없습니다",
                        suggestion(field.name, builtin_method_names(recv)));
            check_args_loose(call);
            return Type::Error;
        }
        call.builtin = sig->builtin;
        call.mut_receiver = sig->mut_self;
        if (sig->mut_self) require_mutable(*field.base, field.name);
        bool diverges = check_args(e, call, sig->params, "메서드 '" + field.name + "'");
        return diverges ? Type::Never : sig->ret;
    }

    // 인자를 매개변수 타입과 맞춰 검사한다. 빠져나가는 인자가 있으면 true.
    bool check_args(const Expr& e, CallExpr& call, const std::vector<Type>& params, const std::string& what) {
        bool diverges = false;
        for (size_t i = 0; i < call.args.size(); ++i) {
            Type hint = i < params.size() ? params[i] : Type::Error;
            if (check_expr(*call.args[i], hint) == Type::Never) diverges = true;
        }
        if (call.args.size() != params.size()) {
            diag_.error(e.span, what + "의 인자 수: " + std::to_string(params.size()) + "개 필요 (현재: " +
                                    std::to_string(call.args.size()) + "개)");
        }
        for (size_t i = 0; i < call.args.size() && i < params.size(); ++i) {
            expect_type(*call.args[i], params[i], what + "의 인자 " + std::to_string(i + 1));
        }
        return diverges;
    }

    // 타입을 맞춰 볼 수 없을 때(에러가 난 호출) 인자만 검사한다. 빠져나가는 인자가 있으면 true.
    bool check_args_loose(CallExpr& call) {
        bool diverges = false;
        for (ExprPtr& arg : call.args) {
            if (check_expr(*arg) == Type::Never) diverges = true;
        }
        return diverges;
    }

    // ---- 필드, 인덱스, 리터럴 ----

    Type check(Expr& e, FieldExpr& f) {
        Type base = check_expr(*f.base);
        return field_type(e, f, base);
    }

    Type field_type(const Expr&, FieldExpr& f, Type base) {
        if (skip(base)) return base;
        if (base.is_struct()) {
            const StructDef& def = tt_.structs[base.id];
            auto it = def.field_index.find(f.name);
            if (it != def.field_index.end()) {
                f.field = it->second;
                return def.fields[it->second].type;
            }
            if (def.methods.count(f.name)) {
                diag_.error(f.name_span, "메서드는 괄호를 붙여 불러야 합니다: '" + f.name + "'", "예: " + f.name + "(...)");
            } else {
                std::vector<std::string> names;
                for (const FieldDef& fd : def.fields) names.push_back(fd.name);
                diag_.error(f.name_span, "구조체 '" + def.name + "'에 '" + f.name + "' 필드가 없습니다",
                            suggestion(f.name, names));
            }
            return Type::Error;
        }
        if (builtin_method(base, f.name)) {
            diag_.error(f.name_span, "메서드는 괄호를 붙여 불러야 합니다: '" + f.name + "'", "예: " + f.name + "()");
        } else {
            diag_.error(f.name_span, "필드 '" + f.name + "': 구조체 필요 (현재: " + type_name(base) + ")");
        }
        return Type::Error;
    }

    Type check(Expr& e, IndexExpr& ix) {
        Type base = check_expr(*ix.base);
        check_expr(*ix.index);
        return index_type(e, ix, base);
    }

    Type index_type(const Expr&, IndexExpr& ix, Type base) {
        expect_type(*ix.index, Type::Int, "인덱스");
        if (base == Type::Never || ix.index->type == Type::Never) return Type::Never;
        if (base == Type::Error) return Type::Error;
        if (base.is_array()) return tt_.elem(base);
        if (base == Type::Str) {
            diag_.error(ix.base->span, "문자열은 인덱스로 읽을 수 없습니다",
                        "바이트는 s.byte_at(i), 부분 문자열은 s.slice(a, b)로 얻습니다");
        } else {
            diag_.error(ix.base->span, "인덱스: 배열 필요 (현재: " + type_name(base) + ")");
        }
        return Type::Error;
    }

    Type check(Expr&, StructLit& lit) {
        auto it = struct_ids_.find(lit.name);
        if (it == struct_ids_.end()) {
            diag_.error(lit.name_span, "알 수 없는 구조체 '" + lit.name + "'", suggestion(lit.name, struct_names()));
            for (StructLitField& f : lit.fields) check_expr(*f.value);
            return Type::Error;
        }
        const StructDef& def = tt_.structs[it->second];
        std::vector<bool> given(def.fields.size(), false);
        bool diverges = false;
        lit.field_index.assign(lit.fields.size(), -1);
        for (size_t i = 0; i < lit.fields.size(); ++i) {
            StructLitField& f = lit.fields[i];
            auto fi = def.field_index.find(f.name);
            Type expected = fi == def.field_index.end() ? Type::Error : def.fields[fi->second].type;
            if (check_expr(*f.value, expected) == Type::Never) diverges = true;
            if (fi == def.field_index.end()) {
                std::vector<std::string> names;
                for (const FieldDef& fd : def.fields) names.push_back(fd.name);
                diag_.error(f.name_span, "구조체 '" + def.name + "'에 '" + f.name + "' 필드가 없습니다",
                            suggestion(f.name, names));
                continue;
            }
            if (given[fi->second]) {
                diag_.error(f.name_span, "필드 '" + f.name + "'를 두 번 썼습니다");
                continue;
            }
            given[fi->second] = true;
            lit.field_index[i] = fi->second;
            expect_type(*f.value, expected, "필드 '" + f.name + "'");
        }
        std::string missing;
        for (size_t i = 0; i < def.fields.size(); ++i) {
            if (!given[i]) missing += (missing.empty() ? "" : ", ") + def.fields[i].name;
        }
        if (!missing.empty()) diag_.error(lit.name_span, "구조체 '" + def.name + "'의 필드가 빠졌습니다: " + missing);
        return diverges ? Type::Never : Type::struct_type(it->second);
    }

    Type check(Expr& e, ArrayLit& lit) {
        Type hint = hint_;
        Type elem_hint = hint.is_array() ? tt_.elem(hint) : Type::Error;
        if (lit.elems.empty()) {
            if (hint.is_array()) return hint;
            diag_.error(e.span, "빈 배열의 원소 타입을 알 수 없습니다", "타입을 적어 주세요 (예: let v: [int] = [])");
            return Type::Error;
        }
        bool diverges = false;
        Type elem = elem_hint;
        for (ExprPtr& x : lit.elems) {
            Type t = check_expr(*x, elem);
            if (t == Type::Never) diverges = true;
            if (elem == Type::Error && is_value_type(t)) elem = t;
        }
        for (ExprPtr& x : lit.elems) {
            if (x->type == Type::Unit) {
                diag_.error(x->span, "값이 없는 식(타입 ())은 배열에 담을 수 없습니다");
            } else {
                expect_type(*x, elem, "배열 원소");
            }
        }
        if (diverges) return Type::Never;
        return elem == Type::Error ? Type::Error : tt_.array_of(elem);
    }

    Type check(Expr&, ArrayFill& fill) {
        Type hint = hint_;
        Type elem = check_expr(*fill.elem, hint.is_array() ? tt_.elem(hint) : Type::Error);
        Type count = check_expr(*fill.count);
        expect_type(*fill.count, Type::Int, "배열 크기");
        if (elem == Type::Never || count == Type::Never) return Type::Never;
        if (elem == Type::Unit) {
            diag_.error(fill.elem->span, "값이 없는 식(타입 ())은 배열에 담을 수 없습니다");
            return Type::Error;
        }
        return elem == Type::Error ? Type::Error : tt_.array_of(elem);
    }

    // ---- if, 블록 ----

    Type check(Expr&, IfExpr& ife) {
        Type hint = hint_;
        Type cond = check_expr(*ife.cond);
        expect_type(*ife.cond, Type::Bool, "if 조건");
        Type then_type = check_block(ife.then_block, true, hint);

        Type result;
        if (ife.else_expr) {
            Type else_type = check_expr(*ife.else_expr, hint);
            result = join_branches(ife, then_type, else_type);
        } else {
            result = Type::Unit;
            if (then_type != Type::Unit && !skip(then_type)) {
                const Block& b = ife.then_block;
                diag_.error(b.tail ? b.tail->span : b.span,
                            "else가 없는 if는 값을 만들 수 없습니다 (then 블록의 값: " + type_name(then_type) + ")");
                result = Type::Error;  // 이 if를 쓰는 쪽에서 에러가 연쇄로 나지 않게 한다
            }
        }
        return cond == Type::Never ? Type::Never : result;
    }

    Type join_branches(const IfExpr& ife, Type then_type, Type else_type) {
        if (then_type == Type::Error || else_type == Type::Error) return Type::Error;
        if (then_type == Type::Never) return else_type;
        if (else_type == Type::Never) return then_type;
        if (then_type == else_type) return then_type;
        diag_.error(ife.else_expr->span, "if와 else의 값 타입이 다릅니다 (then: " + type_name(then_type) +
                                             ", else: " + type_name(else_type) + ")");
        return Type::Error;
    }

    Type check(Expr&, BlockExpr& b) { return check_block(b.block, true, hint_); }

    Program& prog_;
    Diagnostics& diag_;
    TypeTable& tt_;
    std::unordered_map<std::string, FnId> fn_ids_;     // 함수 (메서드 제외)
    std::unordered_map<std::string, int> struct_ids_;  // 구조체

    // 지금 검사 중인 함수
    FnDecl* fn_ = nullptr;
    std::vector<std::unordered_map<std::string, LocalId>> scopes_;
    int loop_depth_ = 0;
    Type hint_ = Type::Error;
};

}  // namespace

void analyze(Program& program, Diagnostics& diag) { Sema(program, diag).run(); }

}  // namespace qy
