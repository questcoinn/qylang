// 의미 분석: 블록과 문장. Sema 클래스 선언은 sema_impl.hpp에 있다.
#include "sema_impl.hpp"

namespace qy::sema {

Type Sema::check_block(Block& block, bool new_scope, Type hint) {
    if (new_scope) scopes_.emplace_back();
    bool diverged = false;
    bool warned_unreachable = false;
    // 앞 문장이 빠져나간 뒤의 코드는 실행되지 않는다. 블록마다 첫 위치에만 경고한다.
    auto warn_if_unreachable = [&](Span span) {
        if (diverged && !warned_unreachable) {
            diag_.warning(span, "unreachable code",
                          "control already leaves earlier through return, break, continue, panic, or a call to a function that returns !");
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

void Sema::check_stmt(Stmt& stmt) {
    std::visit([&](auto& s) { check(stmt, s); }, stmt.kind);
}

void Sema::check(Stmt& stmt, ExprStmt& s) { stmt.diverges = shallow(check_expr(*s.expr)) == Type::Never; }

void Sema::check(Stmt& stmt, LetStmt& s) {
    Type var_type;
    Type init;
    if (s.type) {
        var_type = resolve_type(*s.type);
        init = check_expr(*s.init, var_type);
        if (!fits(init, var_type)) diag_.error(s.init->span, "variable '" + s.name + "': " + need(var_type, init));
    } else {
        init = check_expr(*s.init);
        Type r = shallow(init);
        if (r == Type::Unit) {
            diag_.error(s.init->span, "an expression with no value (type ()) cannot be stored in a variable");
            var_type = Type::Error;
        } else if (r == Type::Never) {
            diag_.error(s.init->span, "this expression never produces a value (every path leaves through return, break, or continue)");
            var_type = Type::Error;
        } else {
            var_type = init;
        }
    }
    // 초기값을 먼저 검사한 뒤 선언한다. let x = x + 1 의 오른쪽 x는 바깥 변수다.
    s.local = declare(s.name, s.name_span, var_type, s.is_mut, /*is_param=*/false);
    stmt.diverges = shallow(init) == Type::Never;
}

// 대입 대상(이름, 필드, 원소)을 검사한다. 대입은 읽기가 아니므로 뿌리 변수를 used로 표시하지 않는다.
Type Sema::check_target(Expr& e) {
    if (auto* n = std::get_if<NameExpr>(&e.kind)) {
        LocalId id = lookup(n->name, e.span);
        if (id == kNoLocal) {
            const Item* item = find_item(n->name);
            if (item && item->kind == Item::Kind::Fn) {
                diag_.error(e.span, "cannot assign to a function name: '" + n->name + "'");
            } else {
                diag_.error(e.span, "unknown name '" + n->name + "'", suggestion(n->name, visible_locals()));
            }
            e.type = Type::Error;
            return e.type;
        }
        n->local = id;
        note_ref(e.span, fn_->locals[id].span);
        e.type = fn_->locals[id].type;
        return e.type;
    }
    if (auto* f = std::get_if<FieldExpr>(&e.kind)) {
        Type base = check_target(*f->base);
        e.type = field_type(*f, base);
        return e.type;
    }
    if (auto* ix = std::get_if<IndexExpr>(&e.kind)) {
        Type base = check_target(*ix->base);
        check_expr(*ix->index);
        e.type = index_type(*ix, base);
        return e.type;
    }
    return check_expr(e);  // 파서가 막으므로 오지 않는다
}

void Sema::check(Stmt& stmt, AssignStmt& s) {
    Type target_type = check_target(*s.target);
    if (target_type != Type::Error) require_mutable(*s.target, "");

    std::string what;
    if (auto* n = std::get_if<NameExpr>(&s.target->kind)) {
        what = "variable '" + n->name + "'";
    } else if (auto* f = std::get_if<FieldExpr>(&s.target->kind)) {
        what = "field '" + f->name + "'";
    } else {
        what = "array element";
    }

    Type value = check_expr(*s.value, target_type);
    if (s.op) {
        std::string op = std::string("'") + binary_op_text(*s.op) + "='";
        bool str_ok = *s.op == BinaryOp::Add && shallow(target_type) == Type::Str;
        if (str_ok) {
            expect_type(*s.value, Type::Str, "right side of " + op);
        } else {
            Type tt = shallow(target_type);
            if (*s.op == BinaryOp::Mod && float_like(tt)) {
                float_mod_error(s.op_span, "operator " + op, tt);
            } else if (!num_like(tt) && !fits(target_type, Type::Int)) {
                diag_.error(s.op_span, "operator " + op + " can only be used with " + (*s.op == BinaryOp::Add ? "numbers or str" : std::string("numbers")) +
                                           " (found " + type_name(target_type) + ")");
            } else {
                expect_type(*s.value, shallow(target_type), "right side of " + op);
            }
        }
    } else if (!fits(value, target_type)) {
        diag_.error(s.value->span, what + ": " + need(target_type, value));
    }
    stmt.diverges = shallow(value) == Type::Never;
}

void Sema::check(Stmt& stmt, ReturnStmt& s) {
    Type ret = fn_->ret_type;
    if (ret == Type::Never) {
        if (s.value) check_expr(*s.value);
        diag_.error(stmt.span, "function '" + fn_->display_name() + "' has return type ! and cannot return");
    } else if (s.value) {
        Type value = check_expr(*s.value, ret);
        if (ret == Type::Unit) {
            diag_.error(stmt.span, "a function without a return type can only use return without a value");
        } else if (!fits(value, ret)) {
            diag_.error(s.value->span, "return value: " + need(ret, value));
        }
    } else if (shallow(ret).is_var()) {
        unify(ret, Type::Unit);  // 반환 타입을 추론하는 함수의 값 없는 return
    } else if (ret != Type::Unit && ret != Type::Error) {
        diag_.error(stmt.span, "return needs a value of type " + type_name(ret));
    }
    stmt.diverges = true;
}

void Sema::check(Stmt& stmt, BreakStmt&) {
    if (loop_depth_ == 0) {
        diag_.error(stmt.span, "break can only be used inside a loop",
                    fn_->is_lambda() ? "an anonymous function cannot break a loop outside it" : "");
    }
    stmt.diverges = true;
}

void Sema::check(Stmt& stmt, ContinueStmt&) {
    if (loop_depth_ == 0) {
        diag_.error(stmt.span, "continue can only be used inside a loop",
                    fn_->is_lambda() ? "an anonymous function cannot continue a loop outside it" : "");
    }
    stmt.diverges = true;
}

void Sema::check(Stmt& stmt, WhileStmt& s) {
    check_expr(*s.cond);
    expect_type(*s.cond, Type::Bool, "while condition");
    ++loop_depth_;
    check_block(s.body);  // 본문의 값은 버린다
    --loop_depth_;
    stmt.diverges = false;
}

void Sema::check(Stmt& stmt, ForStmt& s) {
    Type iter = shallow(check_expr(*s.iter));
    Type index_type = Type::Error;
    Type elem_type = Type::Error;
    bool has_index = false;
    bool has_elem = false;

    if (s.range_end) {
        check_expr(*s.range_end, iter);
        index_type = check_int_operands(*s.iter, *s.range_end, s.range_end->span, "range", "range start", "range end");
        if (float_like(index_type)) {
            diag_.error(s.iter->span, "range loops only work with integers (found " + type_name(index_type) + ")");
            index_type = Type::Error;
        }
        if (s.second) diag_.error(s.second_span, "a range loop takes only one variable");
        has_index = true;
    } else {
        iter = default_int(iter);
        if (iter.is_var()) {
            Type elem = fresh(s.iter->span, "element type of the loop target");
            unify(iter, tt_.array_of(elem));
            iter = shallow(iter);
        }
        std::optional<std::vector<Type>> item;  // Iterator<T>를 구현하면 {T}
        if (prog_.iterator_trait >= 0 && !skip(iter)) item = implemented_args(iter, prog_.iterator_trait);
        if (iter.is_array()) {
            elem_type = tt_.elem(iter);
        } else if (item) {
            // 반복자는 복사하지 않고 그 자리의 next()를 부른다. 변수면 it.next()처럼 바꿀 수 있어야 한다
            s.over_iterator = true;
            elem_type = (*item)[0];
            if (place_root(*s.iter) != kNoLocal) require_mutable(*s.iter, "next");
            if (s.second) diag_.error(s.second_span, "an iterator loop takes only one variable");
        } else if (iter == Type::Str) {
            diag_.error(s.iter->span, "cannot iterate over a string directly",
                        "iterate over its characters with s.iter_chars()");
        } else if (!skip(iter)) {
            diag_.error(s.iter->span, "for loop target: expected an array or an iterator, found " + type_name(iter),
                        iter.is_adt() ? "implement Iterator<T> for '" + type_name(iter) + "' to iterate over it"
                                      : "integer ranges are written like 'for i in 0..n'");
        }
        has_elem = true;
        has_index = s.second.has_value();
        index_type = s.over_iterator ? Type::Error : Type::Int;  // 반복자의 for i, x는 위에서 에러를 냈다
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

}  // namespace qy::sema
