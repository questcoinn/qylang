#include "sema.hpp"

#include <algorithm>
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

class Sema {
public:
    Sema(Program& program, Diagnostics& diag) : prog_(program), diag_(diag) {}

    void run() {
        collect_signatures();
        check_main();
        for (FnDecl& fn : prog_.fns) check_fn(fn);
    }

private:
    // ---- 선언 ----

    void collect_signatures() {
        for (size_t i = 0; i < prog_.fns.size(); ++i) {
            FnDecl& fn = prog_.fns[i];
            if (is_builtin(fn.name)) {
                diag_.error(fn.name_span, "내장 함수와 같은 이름으로 함수를 선언할 수 없습니다: '" + fn.name + "'");
            } else if (fn_ids_.count(fn.name)) {
                diag_.error(fn.name_span, "이미 선언된 함수 '" + fn.name + "'");
            } else {
                fn_ids_[fn.name] = static_cast<FnId>(i);
            }
            fn.param_types.clear();
            for (const Param& p : fn.params) fn.param_types.push_back(resolve_type(p.type));
            fn.ret_type = fn.ret ? resolve_type(*fn.ret) : Type::Unit;
        }
    }

    Type resolve_type(const TypeExpr& t) {
        if (t.name == "int") return Type::Int;
        if (t.name == "bool") return Type::Bool;
        if (t.name == "str") return Type::Str;
        diag_.error(t.span, "알 수 없는 타입 '" + t.name + "' (사용 가능: int, bool, str)",
                    suggestion(t.name, {"int", "bool", "str"}));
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
            declare(p.name, p.name_span, fn.param_types[i], /*is_mut=*/false, /*is_param=*/true);
        }

        // 함수 본문은 매개변수와 같은 범위다. 매개변수와 같은 이름으로 다시 선언하면 에러다.
        Type body = check_block(fn.body, /*new_scope=*/false);
        warn_unused_locals(fn);
        Span end = fn.body.tail ? fn.body.tail->span : fn.body.rbrace;

        if (body == Type::Never || body == Type::Error || fn.ret_type == Type::Error) return;
        if (fn.ret_type == Type::Unit) {
            if (body != Type::Unit) {
                diag_.error(end, "함수 끝의 식이 " + type_name(body) + " 값을 만들지만, 함수 '" + fn.name +
                                     "'에는 반환 타입이 없습니다");
            }
        } else if (body == Type::Unit) {
            diag_.error(fn.body.rbrace, "함수 '" + fn.name + "'는 " + type_name(fn.ret_type) +
                                            " 값을 돌려줘야 하는데, 마지막에 값이 없습니다");
        } else if (body != fn.ret_type) {
            diag_.error(end, "반환값: " + need(fn.ret_type, body));
        }
    }

    // 쓰지 않는 변수·매개변수, 바꾸지 않는 mut 변수. 이름이 _로 시작하면 경고하지 않는다.
    void warn_unused_locals(const FnDecl& fn) {
        for (const LocalInfo& local : fn.locals) {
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
        std::vector<std::string> names = {"print", "panic"};
        for (const auto& [name, id] : fn_ids_) names.push_back(name);
        return names;
    }

    static bool is_builtin(const std::string& name) { return name == "print" || name == "panic"; }
    bool is_fn_name(const std::string& name) const { return is_builtin(name) || fn_ids_.count(name); }

    // 값이 expected 타입인지 검사한다. 틀리면 "<문맥>: int 필요 (현재: bool)" 에러.
    void expect_type(const Expr& e, Type expected, const std::string& context) {
        if (!compatible(e.type, expected)) diag_.error(e.span, context + ": " + need(expected, e.type));
    }

    // ---- 블록과 문장 ----

    Type check_block(Block& block, bool new_scope = true) {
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
            type = check_expr(*block.tail);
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
        Type init = check_expr(*s.init);
        Type var_type;
        if (s.type) {
            var_type = resolve_type(*s.type);
            if (!compatible(init, var_type)) diag_.error(s.init->span, "변수 '" + s.name + "': " + need(var_type, init));
        } else if (init == Type::Unit) {
            diag_.error(s.init->span, "값이 없는 식(타입 ())은 변수에 담을 수 없습니다");
            var_type = Type::Error;
        } else if (init == Type::Never) {
            diag_.error(s.init->span, "이 식은 값을 만들지 않습니다 (모든 경로가 return, break, continue로 빠져나갑니다)");
            var_type = Type::Error;
        } else {
            var_type = init;
        }
        // 초기값을 먼저 검사한 뒤 선언한다. let x = x + 1 의 오른쪽 x는 바깥 변수다.
        s.local = declare(s.name, s.name_span, var_type, s.is_mut, /*is_param=*/false);
        stmt.diverges = init == Type::Never;
    }

    void check(Stmt& stmt, AssignStmt& s) {
        auto& target = std::get<NameExpr>(s.target->kind);
        Type target_type = Type::Error;
        LocalId id = lookup(target.name);
        if (id == kNoLocal) {
            if (is_fn_name(target.name)) {
                diag_.error(s.target->span, "함수 이름에는 대입할 수 없습니다: '" + target.name + "'");
            } else {
                diag_.error(s.target->span, "알 수 없는 이름 '" + target.name + "'",
                            suggestion(target.name, visible_locals()));
            }
        } else {
            LocalInfo& info = fn_->locals[id];
            info.assigned = true;  // 대입은 읽기가 아니므로 used는 바꾸지 않는다
            target.local = id;
            target_type = info.type;
            if (info.is_param) {
                diag_.error(s.target->span, "매개변수 '" + target.name + "'에는 대입할 수 없습니다");
            } else if (!info.is_mut) {
                diag_.error(s.target->span, "불변 변수 '" + target.name +
                                                "'에 대입할 수 없습니다. 바꾸려면 'let mut'로 선언하세요");
            }
        }
        s.target->type = target_type;

        Type value = check_expr(*s.value);
        if (s.op) {
            std::string op = std::string("'") + binary_op_text(*s.op) + "='";
            if (!compatible(target_type, Type::Int)) {
                diag_.error(s.op_span, op + " 연산은 int 변수에만 쓸 수 있습니다 (현재: " + type_name(target_type) + ")");
            }
            expect_type(*s.value, Type::Int, op + " 오른쪽");
        } else if (!compatible(value, target_type)) {
            diag_.error(s.value->span, "변수 '" + target.name + "': " + need(target_type, value));
        }
        stmt.diverges = value == Type::Never;
    }

    void check(Stmt& stmt, ReturnStmt& s) {
        Type ret = fn_->ret_type;
        if (s.value) {
            Type value = check_expr(*s.value);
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

    // ---- 식 ----

    Type check_expr(Expr& e) {
        e.type = std::visit([&](auto& node) { return check(e, node); }, e.kind);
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

        Type result;
        if (is_arithmetic(b.op)) {
            expect_type(*b.lhs, Type::Int, op);
            expect_type(*b.rhs, Type::Int, op);
            result = Type::Int;
        } else if (b.op == BinaryOp::And || b.op == BinaryOp::Or) {
            expect_type(*b.lhs, Type::Bool, op);
            expect_type(*b.rhs, Type::Bool, op);
            result = Type::Bool;
        } else if (b.op == BinaryOp::Eq || b.op == BinaryOp::Ne) {
            check_equality(b, lt, rt, op);
            result = Type::Bool;
        } else {  // < <= > >=
            expect_type(*b.lhs, Type::Int, op);
            expect_type(*b.rhs, Type::Int, op);
            result = Type::Bool;
        }

        // 왼쪽이 빠져나가면 전체가 빠져나간다. &&, ||의 오른쪽은 실행되지 않을 수도 있으므로 예외다.
        if (lt == Type::Never) return Type::Never;
        if (rt == Type::Never && b.op != BinaryOp::And && b.op != BinaryOp::Or) return Type::Never;
        return result;
    }

    void check_equality(const BinaryExpr& b, Type lt, Type rt, const std::string& op) {
        auto skip = [](Type t) { return t == Type::Never || t == Type::Error; };
        if (skip(lt) || skip(rt)) return;
        if (lt == Type::Str || rt == Type::Str) {
            diag_.error(b.op_span, "아직 문자열 비교는 지원하지 않습니다 (4단계에서 추가)");
            return;
        }
        for (const Expr* side : {b.lhs.get(), b.rhs.get()}) {
            if (!is_value_type(side->type)) {
                diag_.error(side->span, op + ": 값 필요 (현재: " + type_name(side->type) + ")");
                return;
            }
        }
        if (lt != rt) {
            diag_.error(b.op_span, op + "의 양쪽 타입이 다릅니다 (" + type_name(lt) + ", " + type_name(rt) + ")");
        }
    }

    Type check(Expr& e, CallExpr& call) {
        auto* callee = std::get_if<NameExpr>(&call.callee->kind);
        if (!callee) {
            diag_.error(call.callee->span, "호출할 수 없는 식입니다");
            check_args(call);
            return Type::Error;
        }
        const std::string& name = callee->name;

        if (LocalId id = lookup(name); id != kNoLocal) {
            diag_.error(call.callee->span, "호출할 수 없는 값입니다: '" + name + "' (" +
                                               type_name(fn_->locals[id].type) + " 변수)");
            check_args(call);
            return Type::Error;
        }

        if (name == "print") {
            call.fn = kPrintFn;
            bool diverges = check_args(call);
            if (call.args.size() != 1) {
                diag_.error(e.span, "print는 인자를 1개 받습니다 (현재 " + std::to_string(call.args.size()) + "개)");
            } else {
                Type t = call.args[0]->type;
                if (!is_value_type(t) && t != Type::Never && t != Type::Error) {
                    diag_.error(call.args[0]->span, "print할 수 없는 값입니다 (타입: " + type_name(t) + ")");
                }
            }
            return diverges ? Type::Never : Type::Unit;
        }

        // panic("메시지"): 위치와 메시지를 출력하고 프로그램을 끝낸다. 돌아오지 않으므로 타입은 !
        if (name == "panic") {
            call.fn = kPanicFn;
            check_args(call);
            if (call.args.size() != 1) {
                diag_.error(e.span, "panic은 인자를 1개 받습니다 (현재 " + std::to_string(call.args.size()) + "개)");
            } else {
                expect_type(*call.args[0], Type::Str, "panic 메시지");
            }
            return Type::Never;
        }

        auto it = fn_ids_.find(name);
        if (it == fn_ids_.end()) {
            diag_.error(call.callee->span, "알 수 없는 함수 '" + name + "'", suggestion(name, callable_names()));
            check_args(call);
            return Type::Error;
        }

        call.fn = it->second;
        const FnDecl& target = prog_.fns[call.fn];
        bool diverges = check_args(call);
        if (call.args.size() != target.params.size()) {
            diag_.error(e.span, "함수 '" + name + "'의 인자 수: " + std::to_string(target.params.size()) +
                                    "개 필요 (현재: " + std::to_string(call.args.size()) + "개)");
        }
        for (size_t i = 0; i < call.args.size() && i < target.params.size(); ++i) {
            expect_type(*call.args[i], target.param_types[i],
                        "함수 '" + name + "'의 인자 " + std::to_string(i + 1));
        }
        return diverges ? Type::Never : target.ret_type;
    }

    // 인자를 모두 검사한다. 빠져나가는 인자가 있으면 true.
    bool check_args(CallExpr& call) {
        bool diverges = false;
        for (ExprPtr& arg : call.args) {
            if (check_expr(*arg) == Type::Never) diverges = true;
        }
        return diverges;
    }

    Type check(Expr&, IfExpr& ife) {
        Type cond = check_expr(*ife.cond);
        expect_type(*ife.cond, Type::Bool, "if 조건");
        Type then_type = check_block(ife.then_block);

        Type result;
        if (ife.else_expr) {
            Type else_type = check_expr(*ife.else_expr);
            result = join_branches(ife, then_type, else_type);
        } else {
            result = Type::Unit;
            if (then_type != Type::Unit && then_type != Type::Never && then_type != Type::Error) {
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

    Type check(Expr&, BlockExpr& b) { return check_block(b.block); }

    Program& prog_;
    Diagnostics& diag_;
    std::unordered_map<std::string, FnId> fn_ids_;

    // 지금 검사 중인 함수
    FnDecl* fn_ = nullptr;
    std::vector<std::unordered_map<std::string, LocalId>> scopes_;
    int loop_depth_ = 0;
};

}  // namespace

void analyze(Program& program, Diagnostics& diag) { Sema(program, diag).run(); }

}  // namespace qy
