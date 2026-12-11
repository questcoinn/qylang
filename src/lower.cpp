// AST → IR 변환.
//
// lower_expr()는 식의 값을 담은 ir::Value를 돌려준다. 값이 없으면 nullopt인데, 이유는 둘 중 하나다.
//   - 식의 타입이 () (반환값 없는 함수 호출, else 없는 if 등)
//   - 식의 타입이 Never (실행이 return/break/continue로 빠져나갔다)
// 값이 필요한 자리에서 nullopt를 받으면 빠져나간 경우뿐이므로(sema가 ()를 막는다),
// 이후 코드는 실행되지 않는다. 그때는 더 만들지 않고 nullopt를 그대로 돌려준다.
//
// 값 타입 의미론 (D16, D17)
//   배열은 C에서 {data, len, cap} 핸들이라, 핸들을 그냥 복사하면 두 변수가 같은 내용을 공유한다.
//   그래서 배열이 든 값을 "다른 곳과 공유할 수 있는 값"에서 꺼내 어딘가에 저장할 때 깊은 복사(Copy)를 한다.
//     공유할 수 있는 값: 이름 있는 변수·매개변수, 필드나 원소를 읽은 임시 변수(Read)
//     저장: let, 대입, 구조체·배열 리터럴의 원소, push 인자, 반환값
//   함수 인자로 넘길 때는 복사하지 않는다. 매개변수는 불변이라 받은 쪽이 바꿀 수 없고,
//   받은 쪽이 어딘가에 저장하면 그때 복사한다. 처음 구현이라 필요보다 조금 더 복사할 수 있다.

#include "lower.hpp"

#include <functional>
#include <unordered_set>

namespace qy {

namespace {

ir::BinOp to_ir(BinaryOp op) {
    switch (op) {
        case BinaryOp::Add: return ir::BinOp::Add;
        case BinaryOp::Sub: return ir::BinOp::Sub;
        case BinaryOp::Mul: return ir::BinOp::Mul;
        case BinaryOp::Div: return ir::BinOp::Div;
        case BinaryOp::Mod: return ir::BinOp::Mod;
        case BinaryOp::Lt: return ir::BinOp::Lt;
        case BinaryOp::Le: return ir::BinOp::Le;
        case BinaryOp::Gt: return ir::BinOp::Gt;
        case BinaryOp::Ge: return ir::BinOp::Ge;
        case BinaryOp::Eq: return ir::BinOp::Eq;
        case BinaryOp::Ne: return ir::BinOp::Ne;
        case BinaryOp::And:
        case BinaryOp::Or:
            break;  // 단락 평가로 따로 푼다
    }
    return ir::BinOp::Add;
}

// 식이 가리키는 저장 위치의 뿌리 변수. 저장 위치가 아니면 kNoLocal.
LocalId place_root(const Expr& e) {
    if (auto* n = std::get_if<NameExpr>(&e.kind)) return n->local;
    if (auto* f = std::get_if<FieldExpr>(&e.kind)) return place_root(*f->base);
    if (auto* i = std::get_if<IndexExpr>(&e.kind)) return place_root(*i->base);
    return kNoLocal;
}

class FnLowerer {
public:
    FnLowerer(const Program& prog, const SourceFile& src, const FnDecl& fn)
        : prog_(prog), src_(src), fn_(fn), tt_(type_table()) {}

    ir::Function run() {
        out_.name = fn_.display_name();
        out_.ret = fn_.ret_type;
        out_.num_params = static_cast<int>(fn_.params.size());
        for (size_t i = 0; i < fn_.locals.size(); ++i) {
            const LocalInfo& local = fn_.locals[i];
            bool is_ref = i == 0 && fn_.self_kind == SelfKind::Mut;
            out_.locals.push_back(ir::LocalInfo{local.name, local.type, local.is_param, is_ref});
        }

        cur_ = &out_.body;
        std::optional<ir::Value> value = lower_block(fn_.body);
        if (fn_.body.type == Type::Never) {
            // 모든 경로가 이미 return했다. C 컴파일러에 이를 알려 경고를 막는다.
            if (fn_.ret_type != Type::Unit) emit(ir::Unreachable{});
        } else if (fn_.ret_type != Type::Unit) {
            if (value) value = own(*value, fn_.ret_type);
            emit(ir::Return{value});
        }
        return std::move(out_);
    }

private:
    // ---- 도우미 ----

    template <typename T>
    void emit(T&& stmt) {
        cur_->push_back(ir::Stmt{std::forward<T>(stmt)});
    }

    ir::LocalId new_temp(Type type) {
        out_.locals.push_back(ir::LocalInfo{"", type, false});
        return static_cast<ir::LocalId>(out_.locals.size() - 1);
    }

    // 임시 변수에 계산 결과를 담는다
    ir::Value assign_temp(Type type, ir::Rvalue rv) {
        bool aliases = std::holds_alternative<ir::Read>(rv);
        if (auto* u = std::get_if<ir::Use>(&rv)) aliases = may_alias(u->value);
        ir::LocalId t = new_temp(type);
        if (aliases) alias_temps_.insert(t);
        emit(ir::Assign{ir::place_of(t), std::move(rv)});
        return ir::Local{t};
    }

    // 문장을 cur_ 대신 target에 쌓는다
    void with_block(ir::Block& target, const std::function<void()>& body) {
        ir::Block* saved = cur_;
        cur_ = &target;
        body();
        cur_ = saved;
    }

    ir::SrcLoc loc(Span span) const {
        auto [line, col] = src_.line_col(span.start);
        return ir::SrcLoc{line, col};
    }

    bool is_named(ir::LocalId id) const { return id < static_cast<ir::LocalId>(fn_.locals.size()); }

    bool is_mutable_var(ir::LocalId id) const { return is_named(id) && fn_.locals[id].is_mut; }

    // 다른 저장 위치와 내용을 공유할 수 있는 값인가 (위의 "값 타입 의미론" 참고)
    bool may_alias(const ir::Value& v) const {
        auto* local = std::get_if<ir::Local>(&v);
        return local && (is_named(local->id) || alias_temps_.count(local->id));
    }

    // 저장할 값을 준비한다. 공유할 수 있는 배열이 든 값이면 깊은 복사본을 만든다.
    ir::Value own(const ir::Value& v, Type type) {
        if (!may_alias(v) || !tt_.contains_array(type)) return v;
        return assign_temp(type, ir::Copy{v, type});
    }

    std::optional<ir::Value> lower_owned(const Expr& e) {
        std::optional<ir::Value> v = lower_expr(e);
        if (!v) return std::nullopt;
        return own(*v, e.type);
    }

    // ---- 저장 위치 ----

    // a, a.x, a[i].y 같은 식을 저장 위치로 바꾼다. 인덱스 식은 여기서 계산한다.
    // 저장 위치가 아닌 식(f().x의 f())은 값을 임시 변수에 담아 위치로 쓴다.
    std::optional<ir::Place> lower_place(const Expr& e) {
        if (auto* n = std::get_if<NameExpr>(&e.kind)) return ir::place_of(n->local);
        if (auto* f = std::get_if<FieldExpr>(&e.kind)) {
            std::optional<ir::Place> base = lower_place(*f->base);
            if (!base) return std::nullopt;
            base->projs.push_back(ir::ProjField{f->field});
            return base;
        }
        if (auto* ix = std::get_if<IndexExpr>(&e.kind)) {
            std::optional<ir::Place> base = lower_place(*ix->base);
            if (!base) return std::nullopt;
            std::optional<ir::Value> index = lower_expr(*ix->index);
            if (!index) return std::nullopt;
            base->projs.push_back(ir::ProjIndex{*index, loc(ix->index->span)});
            return base;
        }
        std::optional<ir::Value> v = lower_expr(e);
        if (!v) return std::nullopt;
        if (auto* local = std::get_if<ir::Local>(&*v)) return ir::place_of(local->id);
        return ir::place_of(std::get<ir::Local>(assign_temp(e.type, ir::Use{*v})).id);
    }

    // 위치를 만든 뒤(mark 이후) 다른 문장이 생겼다면, 위치의 인덱스로 쓴 가변 변수를 그 시점 값으로 고정한다.
    //   a[i] = { i += 1; 0 }   // 인덱스는 i를 바꾸기 전 값이어야 한다
    void pin_indices(ir::Place& place, size_t mark) {
        if (cur_->size() == mark) return;
        for (ir::Proj& proj : place.projs) {
            auto* ix = std::get_if<ir::ProjIndex>(&proj);
            if (!ix) continue;
            auto* local = std::get_if<ir::Local>(&ix->index);
            if (!local || !is_mutable_var(local->id)) continue;
            ir::LocalId copy = new_temp(Type::Int);
            cur_->insert(cur_->begin() + static_cast<std::ptrdiff_t>(mark),
                         ir::Stmt{ir::Assign{ir::place_of(copy), ir::Use{*local}}});
            ++mark;
            ix->index = ir::Local{copy};
        }
    }

    // ---- 블록과 문장 ----

    std::optional<ir::Value> lower_block(const Block& block) {
        for (const Stmt& stmt : block.stmts) {
            lower_stmt(stmt);
            if (stmt.diverges) return std::nullopt;  // 나머지는 실행되지 않는다
        }
        if (block.tail) return lower_expr(*block.tail);
        return std::nullopt;
    }

    void lower_stmt(const Stmt& stmt) {
        std::visit([&](const auto& s) { lower(s); }, stmt.kind);
    }

    void lower(const ExprStmt& s) { lower_expr(*s.expr); }

    void lower(const LetStmt& s) {
        std::optional<ir::Value> init = lower_owned(*s.init);
        if (init) emit(ir::Assign{ir::place_of(s.local), ir::Use{*init}});
    }

    void lower(const AssignStmt& s) {
        std::optional<ir::Place> place = lower_place(*s.target);
        if (!place) return;
        size_t mark = cur_->size();
        std::optional<ir::Value> value = lower_expr(*s.value);
        if (!value) return;
        pin_indices(*place, mark);

        Type type = s.target->type;
        if (!s.op) {
            emit(ir::Assign{*place, ir::Use{own(*value, type)}});
            return;
        }
        // 복합 대입: 오른쪽을 계산한 뒤 현재 값을 읽어 연산한다
        ir::Value current = place->projs.empty() ? ir::Value{ir::Local{place->base}}
                                                 : assign_temp(type, ir::Read{*place});
        ir::Value result = assign_temp(type, ir::Binary{to_ir(*s.op), current, *value, type, loc(s.op_span)});
        emit(ir::Assign{*place, ir::Use{result}});
    }

    void lower(const ReturnStmt& s) {
        if (!s.value) {
            emit(ir::Return{std::nullopt});
            return;
        }
        std::optional<ir::Value> value = lower_owned(*s.value);
        if (value) emit(ir::Return{value});
    }

    void lower(const BreakStmt&) { emit(ir::Break{}); }
    void lower(const ContinueStmt&) { emit(ir::Continue{}); }

    // while c { body }  →  loop { <c 계산>; if !c { break }; body }
    void lower(const WhileStmt& s) {
        ir::Loop loop;
        with_block(loop.body, [&] {
            std::optional<ir::Value> cond = lower_expr(*s.cond);
            if (!cond) return;
            bool always_true = std::holds_alternative<ir::ConstBool>(*cond) && std::get<ir::ConstBool>(*cond).value;
            if (!always_true) emit_break_unless(*cond);
            lower_block(s.body);
        });
        emit(std::move(loop));
    }

    void emit_break_unless(const ir::Value& cond) {
        ir::If check{cond, {}, {}};
        check.else_block.push_back(ir::Stmt{ir::Break{}});
        emit(std::move(check));
    }

    // for i in a..b { body }
    //   →  cur = a; end = b; loop { if !(cur < end) break; i = cur; cur = cur + 1; body }
    // for i, x in arr { body }
    //   →  t = arr; k = 0; n = len(t); loop { if !(k < n) break; x = t[k]; i = k; k = k + 1; body }
    // 카운터를 본문 앞에서 늘리므로 continue가 다음 반복으로 바로 넘어갈 수 있다.
    void lower(const ForStmt& s) {
        ir::LocalId counter;
        ir::Value end;
        std::optional<ir::LocalId> array;
        if (s.range_end) {
            auto bounds = lower_operands({s.iter.get(), s.range_end.get()});
            if (!bounds) return;
            counter = std::get<ir::Local>(assign_temp(Type::Int, ir::Use{(*bounds)[0]})).id;
            end = assign_temp(Type::Int, ir::Use{(*bounds)[1]});
        } else {
            std::optional<ir::Value> v = lower_expr(*s.iter);
            if (!v) return;
            Type arr_type = s.iter->type;
            // 반복을 시작할 때의 값을 돈다. 본문이 원래 변수를 바꿀 수 있으면(가변 변수) 복사해 둔다.
            LocalId root = place_root(*s.iter);
            bool copy = root != kNoLocal && fn_.locals[root].is_mut;
            ir::Rvalue snapshot = copy ? ir::Rvalue{ir::Copy{*v, arr_type}} : ir::Rvalue{ir::Use{*v}};
            ir::LocalId arr = new_temp(arr_type);
            emit(ir::Assign{ir::place_of(arr), std::move(snapshot)});
            array = arr;
            counter = std::get<ir::Local>(assign_temp(Type::Int, ir::Use{ir::ConstInt{0}})).id;
            end = assign_temp(Type::Int, ir::Intrinsic{Builtin::ArrLen, {ir::Local{arr}}, std::nullopt,
                                                       tt_.elem(arr_type), loc(s.iter->span)});
        }

        ir::Loop loop;
        with_block(loop.body, [&] {
            ir::Value more = assign_temp(Type::Bool, ir::Binary{ir::BinOp::Lt, ir::Local{counter}, end, Type::Int, {}});
            emit_break_unless(more);
            if (array) {
                ir::Place elem{*array, {ir::ProjIndex{ir::Local{counter}, loc(s.iter->span)}}};
                emit(ir::Assign{ir::place_of(s.elem_local), ir::Read{elem}});
            }
            if (s.index_local != kNoLocal) emit(ir::Assign{ir::place_of(s.index_local), ir::Use{ir::Local{counter}}});
            emit(ir::Assign{ir::place_of(counter),
                            ir::Binary{ir::BinOp::Add, ir::Local{counter}, ir::ConstInt{1}, Type::Int, {}}});
            lower_block(s.body);
        });
        emit(std::move(loop));
    }

    // ---- 식 ----

    std::optional<ir::Value> lower_expr(const Expr& e) {
        return std::visit([&](const auto& node) { return lower(e, node); }, e.kind);
    }

    std::optional<ir::Value> lower(const Expr&, const IntLit& lit) { return ir::ConstInt{lit.value}; }
    std::optional<ir::Value> lower(const Expr&, const BoolLit& lit) { return ir::ConstBool{lit.value}; }
    std::optional<ir::Value> lower(const Expr&, const StrLit& lit) { return ir::ConstStr{lit.value}; }
    std::optional<ir::Value> lower(const Expr&, const NameExpr& name) { return ir::Local{name.local}; }

    std::optional<ir::Value> lower(const Expr& e, const UnaryExpr& u) {
        std::optional<ir::Value> operand = lower_expr(*u.operand);
        if (!operand) return std::nullopt;

        // 상수는 바로 계산한다 (-5 같은 음수 리터럴이 흔하다)
        if (auto* c = std::get_if<ir::ConstInt>(&*operand); c && u.op == UnaryOp::Neg) {
            return ir::ConstInt{static_cast<int64_t>(0 - static_cast<uint64_t>(c->value))};
        }
        if (auto* c = std::get_if<ir::ConstBool>(&*operand); c && u.op == UnaryOp::Not) {
            return ir::ConstBool{!c->value};
        }

        ir::UnOp op = u.op == UnaryOp::Neg ? ir::UnOp::Neg : ir::UnOp::Not;
        return assign_temp(e.type, ir::Unary{op, *operand});
    }

    std::optional<ir::Value> lower(const Expr& e, const BinaryExpr& b) {
        if (b.op == BinaryOp::And || b.op == BinaryOp::Or) return lower_short_circuit(b);

        auto operands = lower_operands({b.lhs.get(), b.rhs.get()});
        if (!operands) return std::nullopt;
        return assign_temp(e.type,
                           ir::Binary{to_ir(b.op), (*operands)[0], (*operands)[1], b.lhs->type, loc(b.op_span)});
    }

    // a && b  →  t = a; if t { t = b }
    // a || b  →  t = a; if t { } else { t = b }
    std::optional<ir::Value> lower_short_circuit(const BinaryExpr& b) {
        std::optional<ir::Value> lhs = lower_expr(*b.lhs);
        if (!lhs) return std::nullopt;
        ir::LocalId t = new_temp(Type::Bool);
        emit(ir::Assign{ir::place_of(t), ir::Use{*lhs}});

        ir::Block rhs_block;
        with_block(rhs_block, [&] {
            std::optional<ir::Value> rhs = lower_expr(*b.rhs);
            if (rhs) emit(ir::Assign{ir::place_of(t), ir::Use{*rhs}});
        });

        ir::If branch{ir::Local{t}, {}, {}};
        (b.op == BinaryOp::And ? branch.then_block : branch.else_block) = std::move(rhs_block);
        emit(std::move(branch));
        return ir::Local{t};
    }

    std::optional<ir::Value> lower(const Expr& e, const CallExpr& call) {
        const auto* field = std::get_if<FieldExpr>(&call.callee->kind);
        std::optional<ir::Place> self_ref;
        std::vector<const Expr*> arg_exprs;
        Type recv_type = Type::Error;
        if (call.has_receiver) {
            recv_type = field->base->type;
            if (call.mut_receiver) {
                self_ref = lower_place(*field->base);
                if (!self_ref) return std::nullopt;
            } else {
                arg_exprs.push_back(field->base.get());
            }
        }
        for (const ExprPtr& arg : call.args) arg_exprs.push_back(arg.get());
        size_t mark = cur_->size();
        auto args = lower_operands(arg_exprs);
        if (!args) return std::nullopt;
        if (self_ref) {
            pin_indices(*self_ref, mark);
            // 받는 값을 바꾸는 동안 인자가 그 내용을 공유하지 않도록 복사한다. 예: v.push(v[0])
            for (size_t i = 0; i < args->size(); ++i) (*args)[i] = own((*args)[i], arg_exprs[i]->type);
        }

        if (call.builtin == Builtin::Print) {
            emit(ir::Print{(*args)[0], call.args[0]->type});
            return std::nullopt;
        }
        if (call.builtin == Builtin::Panic) {
            emit(ir::Panic{(*args)[0], loc(e.span)});
            return std::nullopt;  // 타입이 !이므로 이후 코드는 만들지 않는다
        }
        if (call.builtin == Builtin::ArrPush) (*args)[0] = own((*args)[0], call.args[0]->type);

        ir::Rvalue rv;
        Type ret;
        if (call.builtin != Builtin::None) {
            Type elem = recv_type.is_array() ? tt_.elem(recv_type) : Type::Error;
            rv = ir::Intrinsic{call.builtin, std::move(*args), self_ref, elem, loc(e.span)};
            ret = e.type;
        } else {
            rv = ir::Call{call.fn, std::move(*args), self_ref};
            ret = prog_.fns[call.fn].ret_type;
        }
        if (ret == Type::Unit) {
            emit(ir::Eval{std::move(rv)});
            return std::nullopt;
        }
        return assign_temp(ret, std::move(rv));
    }

    std::optional<ir::Value> lower(const Expr& e, const FieldExpr&) { return read_place(e); }
    std::optional<ir::Value> lower(const Expr& e, const IndexExpr&) { return read_place(e); }

    std::optional<ir::Value> read_place(const Expr& e) {
        std::optional<ir::Place> place = lower_place(e);
        if (!place) return std::nullopt;
        return assign_temp(e.type, ir::Read{std::move(*place)});
    }

    std::optional<ir::Value> lower(const Expr& e, const StructLit& lit) {
        std::vector<const Expr*> exprs;
        for (const StructLitField& f : lit.fields) exprs.push_back(f.value.get());
        auto values = lower_operands(exprs);  // 소스에 쓴 순서대로 계산한다
        if (!values) return std::nullopt;
        std::vector<ir::Value> fields(values->size(), ir::ConstInt{0});
        for (size_t i = 0; i < values->size(); ++i) {
            fields[lit.field_index[i]] = own((*values)[i], exprs[i]->type);
        }
        return assign_temp(e.type, ir::StructLit{e.type, std::move(fields)});
    }

    std::optional<ir::Value> lower(const Expr& e, const ArrayLit& lit) {
        std::vector<const Expr*> exprs;
        for (const ExprPtr& x : lit.elems) exprs.push_back(x.get());
        auto values = lower_operands(exprs);
        if (!values) return std::nullopt;
        for (size_t i = 0; i < values->size(); ++i) (*values)[i] = own((*values)[i], exprs[i]->type);
        return assign_temp(e.type, ir::ArrayLit{e.type, std::move(*values)});
    }

    std::optional<ir::Value> lower(const Expr& e, const ArrayFill& fill) {
        auto values = lower_operands({fill.elem.get(), fill.count.get()});
        if (!values) return std::nullopt;
        ir::Value elem = own((*values)[0], fill.elem->type);
        return assign_temp(e.type, ir::ArrayFill{e.type, elem, (*values)[1], loc(fill.count->span)});
    }

    // if c { a } else { b }  →  t = <c>; if t { ...; r = a } else { ...; r = b }
    std::optional<ir::Value> lower(const Expr& e, const IfExpr& ife) {
        std::optional<ir::Value> cond = lower_expr(*ife.cond);
        if (!cond) return std::nullopt;

        std::optional<ir::LocalId> result;
        if (is_value_type(e.type)) result = new_temp(e.type);

        auto store = [&](const std::optional<ir::Value>& v) {
            if (!result || !v) return;
            if (may_alias(*v)) alias_temps_.insert(*result);
            emit(ir::Assign{ir::place_of(*result), ir::Use{*v}});
        };
        ir::If branch{*cond, {}, {}};
        with_block(branch.then_block, [&] { store(lower_block(ife.then_block)); });
        if (ife.else_expr) {
            with_block(branch.else_block, [&] { store(lower_expr(*ife.else_expr)); });
        }
        emit(std::move(branch));

        if (result) return ir::Local{*result};
        return std::nullopt;
    }

    std::optional<ir::Value> lower(const Expr&, const BlockExpr& b) { return lower_block(b.block); }

    // 피연산자를 왼쪽부터 차례로 계산한다.
    //
    // 변수는 임시 변수에 복사하지 않고 그대로 쓰는데, 그러면 순서가 틀어질 수 있다.
    //   x + { x = 5; 1 }   // 왼쪽 x는 대입 전 값이어야 한다
    // 그래서 앞쪽 피연산자가 가변 변수이고 뒤쪽 피연산자를 계산하며 문장이 생겼다면,
    // 그 변수를 계산 시점에 임시 변수로 복사해 둔다.
    std::optional<std::vector<ir::Value>> lower_operands(const std::vector<const Expr*>& exprs) {
        std::vector<ir::Value> values;
        std::vector<size_t> ends;  // 각 피연산자 계산이 끝난 시점의 문장 수
        for (const Expr* e : exprs) {
            std::optional<ir::Value> v = lower_expr(*e);
            if (!v) return std::nullopt;
            values.push_back(*v);
            ends.push_back(cur_->size());
        }
        for (size_t i = values.size(); i-- > 1;) {
            size_t k = i - 1;
            auto* local = std::get_if<ir::Local>(&values[k]);
            if (!local || !is_mutable_var(local->id) || cur_->size() == ends[k]) continue;
            ir::LocalId copy = new_temp(out_.locals[local->id].type);
            alias_temps_.insert(copy);
            cur_->insert(cur_->begin() + static_cast<std::ptrdiff_t>(ends[k]),
                         ir::Stmt{ir::Assign{ir::place_of(copy), ir::Use{*local}}});
            values[k] = ir::Local{copy};
        }
        return values;
    }

    const Program& prog_;
    const SourceFile& src_;
    const FnDecl& fn_;
    TypeTable& tt_;
    ir::Function out_;
    ir::Block* cur_ = nullptr;
    std::unordered_set<ir::LocalId> alias_temps_;  // 다른 저장 위치와 내용을 공유할 수 있는 임시 변수
};

}  // namespace

ir::Program lower(const Program& program, const SourceFile& src) {
    ir::Program out;
    out.source_path = src.path();
    for (const FnDecl& fn : program.fns) out.fns.push_back(FnLowerer(program, src, fn).run());
    return out;
}

}  // namespace qy
