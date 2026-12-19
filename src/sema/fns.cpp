// 의미 분석: 함수 검사: 반환 타입 추론, 추론 마무리, 변수 범위, 검사 상태 저장. Sema 클래스 선언은 sema_impl.hpp에 있다.
#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "sema_impl.hpp"

namespace qy::sema {

void Sema::check_fn(FnDecl& fn) {
    auto id = static_cast<FnId>(&fn - prog_.fns.data());
    fn_check_[id] = FnCheck::InProgress;
    checking_.push_back(id);
    var_base_ = tt_.var_count();
    fn_ = &fn;
    module_ = fn.module;
    ctx_ = &fn.type_params;
    tt_.param_names = &fn.type_params;
    fn.locals.clear();
    scopes_.clear();
    scopes_.emplace_back();
    loop_depth_ = 0;
    origins_.clear();
    obligations_.clear();
    never_vars_.clear();
    int_lits_.clear();
    int_pats_.clear();
    float_lits_.clear();
    negs_.clear();

    check_body(fn);
    finish_inference(fn);
    if (fn.infer_ret) fn.ret_type = tt_.zonk(fn.ret_type);
    warn_unused_locals(fn);
    ctx_ = nullptr;
    checking_.pop_back();
    fn_check_[id] = FnCheck::Done;
}

// 매개변수를 선언하고 본문을 검사한다. 반환 타입을 추론하는 함수면 여기서 정한다. 함수와 익명 함수가 함께 쓴다
void Sema::check_body(FnDecl& fn) {
    auto id = static_cast<FnId>(&fn - prog_.fns.data());
    std::string title = fn.is_lambda() ? "anonymous function" : "function '" + fn.display_name() + "'";
    for (size_t i = 0; i < fn.params.size(); ++i) {
        const Param& p = fn.params[i];
        bool is_mut = (i == 0 && fn.self_kind == SelfKind::Mut) || p.is_mut;
        declare(p.name, p.name_span, fn.param_types[i], is_mut, /*is_param=*/true);
    }
    // 추론할 반환 타입은 return 값, ?, 마지막 식과 맞춰 가며 정한다
    bool infer = fn.infer_ret;
    // 출처(origin)를 남기지 않는다. 정해지지 않으면 그 원인이 된 식([], None 등)이 에러를 낸다
    if (infer) fn.ret_type = tt_.new_var();

    // 함수 본문은 매개변수와 같은 범위다. 매개변수와 같은 이름으로 다시 선언하면 에러다.
    Type body = shallow(check_block(fn.body, /*new_scope=*/false, fn.ret_type));
    Span end = fn.body.tail ? fn.body.tail->span : fn.body.rbrace;
    if (infer && shallow(fn.ret_type).is_var()) {
        // return 값이 없었다: 마지막 식의 타입이다. 모든 경로가 빠져나가면 ()
        unify(fn.ret_type, body == Type::Never || body == Type::Error ? Type::Unit : body);
    }
    if (infer) fn.ret_type = shallow(fn.ret_type);
    if (recursive_.count(id)) fn.ret_type = Type::Error;  // 이미 에러를 냈다

    if (fn.ret_type == Type::Never) {
        // 돌아오지 않는 함수: 본문의 모든 경로가 빠져나가야 한다
        if (body != Type::Never && body != Type::Error) {
            diag_.error(body == Type::Unit ? fn.body.rbrace : end,
                        title + " has return type !, but its body can reach the end",
                        "end every path with panic, env.exit or another function that returns !");
        }
    } else if (!(body == Type::Never || body == Type::Error || fn.ret_type == Type::Error)) {
        if (fn.ret_type == Type::Unit) {
            if (body != Type::Unit) {
                diag_.error(end, "the expression at the end of " + title + " produces a value of type " + type_name(body) +
                                     ", but the function has no return type",
                            no_return_type_help(fn, body));
            }
        } else if (body == Type::Unit) {
            diag_.error(fn.body.rbrace, title + " must return a value of type " + type_name(fn.ret_type) +
                                            ", but its body ends without one");
        } else if (!fits(body, fn.ret_type)) {
            diag_.error(end, "return value: " + need(fn.ret_type, body));
        }
    }
}

std::string Sema::no_return_type_help(const FnDecl& fn, Type body) const {
    if (fn.name == "main" && fn.module == 0 && !fn.is_method()) return {};  // main은 값을 돌려줄 수 없다
    std::string why = fn.owner_kind == OwnerKind::TraitImpl ? "methods that implement a trait need a written return type; "
                      : fn.is_method()                       ? "exported methods need a written return type; "
                      : fn.exported                          ? "exported functions need a written return type; "
                                                             : "";
    return why + "write it after the parameters: => " + type_name(body);
}

// 반환 타입을 쓰기 전에 부른다. 반환 타입을 추론하는 함수를 아직 검사하지 않았으면 지금 검사한다.
// 검사하는 중인 함수를 다시 만나면 자기 자신이나 서로를 부르는 것이다. 반환 타입을 알기 전에 써야
// 하므로 그 순환의 함수마다 에러를 낸다
void Sema::need_ret_type(FnId f) {
    if (!prog_.fns[f].infer_ret || fn_check_[f] == FnCheck::Done) return;
    if (fn_check_[f] == FnCheck::InProgress) {
        for (auto it = std::find(checking_.begin(), checking_.end(), f); it != checking_.end(); ++it) {
            report_recursive(*it);
        }
        return;
    }
    SavedFnState saved = save_fn_state();
    check_fn(prog_.fns[f]);
    restore_fn_state(std::move(saved));
}

void Sema::report_recursive(FnId f) {
    if (recursive_.count(f)) return;
    recursive_.insert(f);
    const FnDecl& fn = prog_.fns[f];
    diag_.error(fn.name_span, "cannot infer the return type of " + std::string(fn.is_method() ? "method" : "function") + " '" +
                                  fn.display_name() + "' because it calls itself (directly or through other functions)",
                "write the return type after the parameters (e.g. => int)");
}

// 함수 검사가 끝나면 추론 변수를 실제 타입으로 바꾼다. 정해지지 않은 변수는 에러다.
void Sema::finish_inference(FnDecl& fn) {
    solve_obligations();
    // 정해지지 않은 정수 리터럴은 int다
    for (auto [v, kind] : tt_.num_vars()) {
        if (v.id < var_base_) continue;  // 먼저 검사하던 함수의 변수 (그 함수가 끝날 때 정한다)
        Type t = shallow(v);
        if (t.is_var()) tt_.bind(t, kind == TypeTable::NumVar::Int ? Type::Int : Type::F64);
    }
    solve_obligations();  // 리터럴이 int로 정해져 구현을 찾을 수 있게 된 의무
    check_int_ranges();
    // 트레잇을 아예 구현하지 않은 타입이면 그 제약에서 정할 타입 인자도 정할 수 없다. 원인인 이 에러만 알리고,
    // 남은 타입 인자는 에러 타입으로 정해 "추론할 수 없다"가 함께 나오지 않게 한다
    for (Obligation& ob : obligations_) {
        Type t = tt_.zonk(ob.type);
        if (ob.args.empty() || t == Type::Error || tt_.has_var(t) || implemented_args(t, ob.trait).has_value()) continue;
        TraitRef need{ob.trait, ob.args};
        diag_.error(ob.span, "type '" + type_name(t) + "' does not implement " + trait_ref_name(need) +
                                 " (required by " + ob.what + ")",
                    bound_help(t, need));
        ob.reported = true;
        for (Type a : ob.args) bind_leftover(a);
    }
    std::set<int> reported;
    for (const VarOrigin& o : origins_) {
        Type t = tt_.zonk(o.var);
        if (!tt_.has_var(t)) continue;
        // 값을 만들지 않는 식(panic 등)만 들어간 자리는 타입이 정해지지 않아도 된다
        if (t.is_var() && never_vars_.count(t.id)) continue;
        if (!reported.insert(o.span.start).second) continue;
        if (o.what == "empty array") {
            diag_.error(o.span, "cannot infer the element type of an empty array", "add a type annotation (e.g. let v: [int] = [])");
        } else if (o.what.rfind("type of parameter", 0) == 0) {
            diag_.error(o.span, "cannot infer type: " + o.what, "write the parameter type (e.g. fn(x: int) { ... })");
        } else if (o.what.find("function value") != std::string::npos) {
            diag_.error(o.span, "cannot infer type: " + o.what,
                        "write the function type where it is used (e.g. let f: fn([int]) => int = first)");
        } else {
            diag_.error(o.span, "cannot infer type: " + o.what,
                        "add a type annotation to the variable (e.g. let x: Option<int> = None)");
        }
    }
    // 남은 변수는 에러 타입으로 정해 연쇄 에러를 막는다
    for (const VarOrigin& o : origins_) bind_leftover(o.var);
    for (const Obligation& ob : obligations_) {
        Type t = tt_.zonk(ob.type);
        if (ob.reported || t == Type::Error || tt_.has_var(t)) continue;
        TraitRef need{ob.trait, ob.args};
        if (!satisfies(t, need)) {
            diag_.error(ob.span, "type '" + type_name(t) + "' does not implement " + trait_ref_name(need) +
                                     " (required by " + ob.what + ")",
                        bound_help(t, need));
        }
    }
    for (LocalInfo& l : fn.locals) l.type = tt_.zonk(l.type);
    zonk_block(fn.body);
}

// 리터럴이 타입 범위 안에 있는가, 부호 없는 정수에 -를 쓰지 않았는가. 타입이 모두 정해진 뒤에 본다
void Sema::check_int_ranges() {
    auto range_text = [](Type t) {
        if (!t.is_signed()) {
            return std::string("0 to ") + (t.bits() == 64 ? "18446744073709551615" : std::to_string((uint64_t{1} << t.bits()) - 1));
        }
        if (t.bits() == 64) return std::string("-9223372036854775808 to 9223372036854775807");
        int64_t max = (int64_t{1} << (t.bits() - 1)) - 1;
        return std::to_string(-max - 1) + " to " + std::to_string(max);
    };
    auto check = [&](Type t, uint64_t mag, bool neg, Span span) {
        t = tt_.zonk(t);
        if (!t.is_integer() || int_fits(t, mag, neg)) return;
        if (neg && !t.is_signed()) return;  // 아래 negs_에서 따로 알린다
        diag_.error(span, "integer literal out of range for " + type_name(t) + ": " + (neg ? "-" : "") + std::to_string(mag),
                    "the range of " + type_name(t) + " is " + range_text(t));
    };
    for (Expr* e : int_lits_) {
        const IntLit& lit = std::get<IntLit>(e->kind);
        check(e->type, lit.value, lit.negated, e->span);
    }
    for (Pattern* p : int_pats_) {
        const LitPat& lit = std::get<LitPat>(p->kind);
        uint64_t bits = static_cast<uint64_t>(std::get<int64_t>(lit.value));
        check(p->type, lit.negative ? 0 - bits : bits, lit.negative, p->span);
    }
    for (Expr* e : float_lits_) {
        Type t = tt_.zonk(e->type);
        const std::string& text = std::get<FloatLit>(e->kind).text;
        bool inf = t == Type::F32 ? std::isinf(std::strtof(text.c_str(), nullptr))
                                  : std::isinf(std::strtod(text.c_str(), nullptr));
        if (t.is_float() && inf) diag_.error(e->span, "float literal out of range for " + type_name(t) + ": " + text);
    }
    for (Expr* e : negs_) {
        Type t = tt_.zonk(e->type);
        if (t.is_integer() && !t.is_signed()) {
            diag_.error(e->span, "unary '-' cannot be applied to unsigned type " + type_name(t));
        }
    }
}

void Sema::bind_leftover(Type t) {
    t = shallow(t);
    if (t.is_var()) {
        tt_.bind(t, Type::Error);
        return;
    }
    if (t.is_array()) bind_leftover(tt_.elem(t));
    if (t.is_adt()) {
        std::vector<Type> args = tt_.inst(t).args;
        for (Type a : args) bind_leftover(a);
    }
}

void Sema::zonk_block(Block& b) {
    b.type = tt_.zonk(b.type);
    for (Stmt& s : b.stmts) zonk_stmt(s);
    if (b.tail) zonk_expr(*b.tail);
}

void Sema::zonk_stmt(Stmt& stmt) {
    std::visit(
        [&](auto& s) {
            using T = std::decay_t<decltype(s)>;
            if constexpr (std::is_same_v<T, ExprStmt>) {
                zonk_expr(*s.expr);
            } else if constexpr (std::is_same_v<T, LetStmt>) {
                zonk_expr(*s.init);
            } else if constexpr (std::is_same_v<T, AssignStmt>) {
                zonk_expr(*s.target);
                zonk_expr(*s.value);
            } else if constexpr (std::is_same_v<T, ReturnStmt>) {
                if (s.value) zonk_expr(*s.value);
            } else if constexpr (std::is_same_v<T, WhileStmt>) {
                zonk_expr(*s.cond);
                zonk_block(s.body);
            } else if constexpr (std::is_same_v<T, ForStmt>) {
                zonk_expr(*s.iter);
                if (s.range_end) zonk_expr(*s.range_end);
                zonk_block(s.body);
            }
        },
        stmt.kind);
}

void Sema::zonk_pattern(Pattern& p) {
    p.type = tt_.zonk(p.type);
    if (auto* v = std::get_if<VariantPat>(&p.kind)) {
        for (Pattern& a : v->args) zonk_pattern(a);
    } else if (auto* o = std::get_if<OrPat>(&p.kind)) {
        for (Pattern& a : o->alts) zonk_pattern(a);
    }
}

void Sema::zonk_expr(Expr& e) {
    e.type = tt_.zonk(e.type);
    std::visit(
        [&](auto& n) {
            using T = std::decay_t<decltype(n)>;
            if constexpr (std::is_same_v<T, UnaryExpr>) {
                zonk_expr(*n.operand);
            } else if constexpr (std::is_same_v<T, BinaryExpr>) {
                zonk_expr(*n.lhs);
                zonk_expr(*n.rhs);
            } else if constexpr (std::is_same_v<T, CallExpr>) {
                zonk_expr(*n.callee);
                for (auto& a : n.args) zonk_expr(*a);
                for (Type& t : n.type_args) t = tt_.zonk(t);
            } else if constexpr (std::is_same_v<T, FieldExpr>) {
                zonk_expr(*n.base);
            } else if constexpr (std::is_same_v<T, IndexExpr>) {
                zonk_expr(*n.base);
                zonk_expr(*n.index);
            } else if constexpr (std::is_same_v<T, StructLit>) {
                for (auto& f : n.fields) zonk_expr(*f.value);
            } else if constexpr (std::is_same_v<T, EnumLit>) {
                for (auto& a : n.args) zonk_expr(*a);
            } else if constexpr (std::is_same_v<T, ArrayLit>) {
                for (auto& a : n.elems) zonk_expr(*a);
            } else if constexpr (std::is_same_v<T, ArrayFill>) {
                zonk_expr(*n.elem);
                zonk_expr(*n.count);
            } else if constexpr (std::is_same_v<T, IfExpr>) {
                zonk_expr(*n.cond);
                zonk_block(n.then_block);
                if (n.else_expr) zonk_expr(*n.else_expr);
            } else if constexpr (std::is_same_v<T, BlockExpr>) {
                zonk_block(n.block);
            } else if constexpr (std::is_same_v<T, MatchExpr>) {
                zonk_expr(*n.scrutinee);
                for (MatchArm& arm : n.arms) {
                    zonk_pattern(arm.pattern);
                    if (arm.guard) zonk_expr(*arm.guard);
                    zonk_expr(*arm.body);
                }
            } else if constexpr (std::is_same_v<T, TryExpr>) {
                zonk_expr(*n.inner);
            } else if constexpr (std::is_same_v<T, InterpExpr>) {
                for (auto& x : n.exprs) zonk_expr(*x);
            } else if constexpr (std::is_same_v<T, FnRef>) {
                for (Type& t : n.type_args) t = tt_.zonk(t);
            } else if constexpr (std::is_same_v<T, LambdaExpr>) {
                // 익명 함수는 바깥 함수의 추론 변수를 함께 쓰므로 바깥 함수가 끝날 때 함께 정한다
                FnDecl& lam = prog_.fns[n.fn];
                for (Type& t : lam.param_types) t = tt_.zonk(t);
                lam.ret_type = tt_.zonk(lam.ret_type);
                for (LocalInfo& l : lam.locals) l.type = tt_.zonk(l.type);
                zonk_block(lam.body);
            }
        },
        e.kind);
}

// 쓰지 않는 변수·매개변수, 바꾸지 않는 mut 변수. 이름이 _로 시작하면 경고하지 않는다.
// @allow(unused)가 붙은 함수는 쓰지 않는 변수·매개변수 경고만 내지 않는다.
void Sema::warn_unused_locals(const FnDecl& fn) {
    for (size_t i = 0; i < fn.locals.size(); ++i) {
        const LocalInfo& local = fn.locals[i];
        bool is_self = i == 0 && fn.self_kind != SelfKind::None;
        if (is_self) {
            // self를 쓰지 않는 메서드는 흔하므로 경고하지 않는다. mut self만 검사한다.
            if (fn.self_kind == SelfKind::Mut && !local.assigned) {
                diag_.warning(local.span, "method '" + fn.display_name() + "' does not modify self, so mut is not needed");
            }
            continue;
        }
        if (local.name.empty() || local.name[0] == '_') continue;
        // mut 매개변수는 바꾸기만 해도 부른 쪽에 전해지므로 쓴 것으로 본다
        bool used = local.used || (local.is_param && local.is_mut && local.assigned);
        if (!used) {
            if (fn.allow_unused) continue;
            diag_.warning(local.span,
                          std::string(local.is_param ? "unused parameter" : "unused variable") + " '" +
                              local.name + "'",
                          "if this is intentional, prefix the name with _ (e.g. '_" + local.name + "')");
        } else if (local.is_mut && !local.assigned) {
            diag_.warning(local.span, std::string(local.is_param ? "parameter" : "variable") + " '" + local.name +
                                          "' is never modified, so mut is not needed");
        }
    }
}

LocalId Sema::declare(const std::string& name, Span span, Type type, bool is_mut, bool is_param) {
    auto& scope = scopes_.back();
    if (scope.count(name)) {
        diag_.error(span, "variable '" + name + "' is already declared in this block");
    }
    auto id = static_cast<LocalId>(fn_->locals.size());
    fn_->locals.push_back(LocalInfo{name, type, is_mut, is_param, span});
    scope[name] = id;
    return id;
}

static LocalId find_local(const std::vector<std::unordered_map<std::string, LocalId>>& scopes, const std::string& name) {
    for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
        auto found = it->find(name);
        if (found != it->end()) return found->second;
    }
    return kNoLocal;
}

LocalId Sema::lookup(const std::string& name, Span use) {
    if (LocalId id = find_local(scopes_, name); id != kNoLocal) return id;
    return capture(name, lambda_frames_.size(), use);
}

bool Sema::is_local(const std::string& name) const {
    if (find_local(scopes_, name) != kNoLocal) return true;
    for (const LambdaFrame& f : lambda_frames_) {
        if (find_local(f.scopes, name) != kNoLocal) return true;
    }
    return false;
}

// level번째(1부터) 익명 함수가 바깥 변수 name을 잡는다. 바로 바깥에 없으면 바깥 익명 함수가 먼저 잡게 한다.
// 잡은 변수는 만들 때 값을 복사해 두므로, 바뀔 수 있는 변수를 잡으면 바깥에서 바꾼 값과 달라진다. 그래서
// 바꿀 수 없는 변수만 잡는다 (docs/spec/control-flow.md#익명-함수)
LocalId Sema::capture(const std::string& name, size_t level, Span use) {
    if (level == 0) return kNoLocal;
    LambdaFrame& f = lambda_frames_[level - 1];
    LocalId outer = find_local(f.scopes, name);
    if (outer == kNoLocal) outer = capture(name, level - 1, use);
    if (outer == kNoLocal) return kNoLocal;
    for (const Capture& c : f.lam->captures) {
        if (c.outer == outer) return c.inner;
    }
    LocalInfo& src = f.outer->locals[outer];
    src.used = true;
    if (src.is_mut) {
        std::string copy = name == "self" ? "s" : name + "2";
        diag_.error(use, "an anonymous function cannot capture '" + name + "' because it can be modified",
                    "copy it into an immutable variable first (e.g. let " + copy + " = " + name + ")");
    }
    LocalInfo info{name, src.type, false, false, src.span};
    info.used = true;
    info.is_capture = true;
    auto inner = static_cast<LocalId>(f.lam->locals.size());
    f.lam->locals.push_back(info);
    f.lam->captures.push_back(Capture{outer, inner});
    return inner;
}

// 익명 함수 fn(x) { ... }. 바깥 함수의 추론 중에 함께 검사한다: 매개변수와 반환 타입은 적은 것, 아니면 넘기는
// 자리의 함수 타입(hint_)에서 정하고, 그것도 없으면 본문에서 추론한다. 바깥 함수의 타입 매개변수를 그대로 쓴다
Type Sema::check(Expr&, LambdaExpr& l) {
    FnDecl& lam = prog_.fns[l.fn];
    Type hint = shallow(hint_);
    std::optional<FnSig> want;
    if (hint.is_fn() && tt_.fn_sig(hint).params.size() == lam.params.size()) want = tt_.fn_sig(hint);
    lam.module = fn_->module;
    lam.type_params = fn_->type_params;
    lam.allow_unused = fn_->allow_unused;
    lam.owner = fn_->display_name();
    lam.param_types.clear();
    std::vector<bool> muts;
    for (size_t i = 0; i < lam.params.size(); ++i) {
        const Param& p = lam.params[i];
        Type t = p.typed ? resolve_type(p.type) : want ? want->params[i] : fresh(p.name_span, "type of parameter '" + p.name + "'");
        lam.param_types.push_back(t);
        muts.push_back(p.is_mut);
    }
    lam.infer_ret = false;
    if (lam.ret) {
        lam.ret_type = resolve_ret_type(*lam.ret);
    } else if (want) {
        lam.ret_type = want->ret;
    } else {
        lam.infer_ret = true;
    }

    // 본문은 새 변수 범위다. 바깥 변수는 lookup이 lambda_frames_를 따라가 잡는다
    FnDecl* outer = fn_;
    int saved_loop = loop_depth_;
    std::unordered_set<LocalId> saved_pattern_locals = std::move(pattern_locals_);
    pattern_locals_.clear();
    lambda_frames_.push_back(LambdaFrame{outer, std::move(scopes_), &lam});
    fn_ = &lam;
    lam.locals.clear();
    lam.captures.clear();
    scopes_.clear();
    scopes_.emplace_back();
    loop_depth_ = 0;  // break, continue는 바깥 반복문으로 가지 못한다
    check_body(lam);
    warn_unused_locals(lam);
    fn_ = outer;
    scopes_ = std::move(lambda_frames_.back().scopes);
    lambda_frames_.pop_back();
    loop_depth_ = saved_loop;
    pattern_locals_ = std::move(saved_pattern_locals);
    l.captured.clear();
    for (const Capture& c : lam.captures) l.captured.push_back(c.outer);
    return tt_.fn_of(FnSig{lam.param_types, muts, lam.ret_type});
}

// 지금 보이는 변수 이름들 (이름 제안용)
std::vector<std::string> Sema::visible_locals() const {
    std::vector<std::string> names;
    for (const LambdaFrame& f : lambda_frames_) {
        for (const auto& scope : f.scopes) {
            for (const auto& [name, id] : scope) names.push_back(name);
        }
    }
    for (const auto& scope : scopes_) {
        for (const auto& [name, id] : scope) names.push_back(name);
    }
    return names;
}

// 부를 수 있는 함수 이름들 (이름 제안용)
std::vector<std::string> Sema::callable_names() const {
    std::vector<std::string> names = kBuiltinFns;
    for (const auto* table : {&items_[module_], &imported_[module_]}) {
        for (const auto& [name, item] : *table) {
            if (item.kind == Item::Kind::Fn) names.push_back(name);
        }
    }
    for (const auto& [name, v] : bare_variants_) names.push_back(name);
    return names;
}

// 값이 expected 타입인지 검사한다. 틀리면 "<문맥>: int 필요 (현재: bool)" 에러.
void Sema::expect_type(const Expr& e, Type expected, const std::string& context) {
    if (!fits(e.type, expected)) diag_.error(e.span, context + ": " + need(expected, e.type));
}

// target이 바꿀 수 있는 저장 위치인지 검사한다. method가 비어 있지 않으면 그 메서드를 부르는 경우다.
// as_arg: f(mut x)처럼 mut 매개변수에 넘기는 인자
void Sema::require_mutable(const Expr& target, const std::string& method, bool as_arg) {
    LocalId root = place_root(target);
    bool whole = std::holds_alternative<NameExpr>(target.kind) && !as_arg;
    std::string via = as_arg            ? " (argument passed to a mut parameter)"
                      : method.empty() ? ""
                                       : " (method that modifies the value: '" + method + "')";
    if (root == kNoLocal) {
        if (target.type != Type::Error) diag_.error(target.span, "cannot modify a temporary value" + via);
        return;
    }
    LocalInfo& info = fn_->locals[root];
    info.assigned = true;
    if (info.is_mut) return;
    bool is_self = root == 0 && fn_->self_kind != SelfKind::None;
    if (is_self) {
        diag_.error(target.span, "declare the method with 'mut self' to modify self" + via);
    } else if (info.is_param) {
        diag_.error(target.span, whole && method.empty() ? "cannot assign to parameter '" + info.name + "'"
                                                         : "cannot modify parameter '" + info.name + "'" + via);
    } else if (info.is_capture) {
        diag_.error(target.span,
                    whole && method.empty() ? "cannot assign to captured variable '" + info.name + "'"
                                            : "cannot modify captured variable '" + info.name + "'" + via,
                    "an anonymous function only reads the variables it captures");
    } else if (info.is_loop_var) {
        diag_.error(target.span,
                    whole && method.empty() ? "cannot assign to loop variable '" + info.name + "'"
                                            : "cannot modify loop variable '" + info.name + "'" + via,
                    "copy it into a 'let mut' variable to modify it (e.g. let mut v = " + info.name + ")");
    } else if (info.name.empty() || pattern_locals_.count(root)) {
        diag_.error(target.span, "cannot modify a match pattern variable: '" + info.name + "'" + via);
    } else if (whole && method.empty()) {
        diag_.error(target.span,
                    "cannot assign to immutable variable '" + info.name + "'; declare it with 'let mut' to modify it");
    } else {
        diag_.error(target.span,
                    "cannot modify immutable variable '" + info.name + "'" + via + "; declare it with 'let mut' to modify it");
    }
}

Sema::SavedFnState Sema::save_fn_state() {
    SavedFnState s{fn_, module_, ctx_, tt_.param_names, std::move(scopes_), loop_depth_, hint_, std::move(origins_),
                   std::move(obligations_), std::move(never_vars_), std::move(int_lits_), std::move(int_pats_),
                   std::move(float_lits_), std::move(negs_), std::move(pattern_locals_), bind_mode_, pat_bindings_,
                   std::move(rebound_), var_base_, std::move(lambda_frames_)};
    lambda_frames_.clear();  // 새로 검사하는 함수는 이 익명 함수들의 바깥이 아니다
    return s;
}

void Sema::restore_fn_state(SavedFnState&& s) {
    fn_ = s.fn;
    module_ = s.module;
    ctx_ = s.ctx;
    tt_.param_names = s.param_names;
    scopes_ = std::move(s.scopes);
    loop_depth_ = s.loop_depth;
    hint_ = s.hint;
    origins_ = std::move(s.origins);
    obligations_ = std::move(s.obligations);
    never_vars_ = std::move(s.never_vars);
    int_lits_ = std::move(s.int_lits);
    int_pats_ = std::move(s.int_pats);
    float_lits_ = std::move(s.float_lits);
    negs_ = std::move(s.negs);
    pattern_locals_ = std::move(s.pattern_locals);
    bind_mode_ = s.bind_mode;
    pat_bindings_ = s.pat_bindings;
    rebound_ = std::move(s.rebound);
    var_base_ = s.var_base;
    lambda_frames_ = std::move(s.lambda_frames);
}

}  // namespace qy::sema
