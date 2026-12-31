// AST → IR 변환. 값 복사, 반환 move, match 풀기 규칙 (docs/internals/ir.md)

#include "lower.hpp"

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <map>
#include <set>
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

// 식 안에서 변수 이름이 몇 번 나오는지 센다. 반복문 안에서 나오면 여러 번 계산되므로 2로 센다.
// 내용(필드, 원소)을 바꿀 수 있는 변수도 모은다. 통째로 다시 대입하는 것(v = [1])은 전의 배열을 바꾸지 않으므로 뺀다.
class NameCounter {
public:
    std::map<LocalId, int> counts;
    std::set<LocalId> changed;

    void expr(const Expr& e, bool in_loop) {
        std::visit([&](const auto& node) { visit(node, in_loop); }, e.kind);
    }

private:
    void add(LocalId id, bool in_loop) {
        if (id != kNoLocal) counts[id] += in_loop ? 2 : 1;
    }
    void change(const Expr& place) {
        if (LocalId root = place_root(place); root != kNoLocal) changed.insert(root);
    }
    void opt(const ExprPtr& e, bool in_loop) {
        if (e) expr(*e, in_loop);
    }
    void block(const Block& b, bool in_loop) {
        for (const Stmt& st : b.stmts) stmt(st, in_loop);
        opt(b.tail, in_loop);
    }
    void stmt(const Stmt& st, bool in_loop) {
        std::visit([&](const auto& s) { visit_stmt(s, in_loop); }, st.kind);
    }

    void visit(const IntLit&, bool) {}
    void visit(const FloatLit&, bool) {}
    void visit(const BoolLit&, bool) {}
    void visit(const StrLit&, bool) {}
    void visit(const InterpExpr& s, bool in_loop) {
        for (const ExprPtr& x : s.exprs) expr(*x, in_loop);
    }
    void visit(const UnitLit&, bool) {}
    void visit(const NameExpr& n, bool in_loop) { add(n.local, in_loop); }
    void visit(const UnaryExpr& u, bool in_loop) { expr(*u.operand, in_loop); }
    void visit(const BinaryExpr& b, bool in_loop) {
        expr(*b.lhs, in_loop);
        expr(*b.rhs, in_loop);
    }
    void visit(const CallExpr& c, bool in_loop) {
        expr(*c.callee, in_loop);
        for (const ExprPtr& a : c.args) expr(*a, in_loop);
        if (c.mut_receiver) change(*std::get<FieldExpr>(c.callee->kind).base);
        for (size_t i = 0; i < c.mut_args.size(); ++i) {
            if (c.mut_args[i]) change(*c.args[i]);
        }
    }
    void visit(const FieldExpr& f, bool in_loop) { expr(*f.base, in_loop); }
    void visit(const IndexExpr& i, bool in_loop) {
        expr(*i.base, in_loop);
        expr(*i.index, in_loop);
    }
    void visit(const StructLit& l, bool in_loop) {
        for (const StructLitField& f : l.fields) expr(*f.value, in_loop);
    }
    void visit(const EnumLit& l, bool in_loop) {
        for (const ExprPtr& a : l.args) expr(*a, in_loop);
    }
    void visit(const ArrayLit& l, bool in_loop) {
        for (const ExprPtr& x : l.elems) expr(*x, in_loop);
    }
    void visit(const ArrayFill& f, bool in_loop) {
        expr(*f.elem, in_loop);
        expr(*f.count, in_loop);
    }
    void visit(const IfExpr& i, bool in_loop) {
        expr(*i.cond, in_loop);
        block(i.then_block, in_loop);
        opt(i.else_expr, in_loop);
    }
    void visit(const BlockExpr& b, bool in_loop) { block(b.block, in_loop); }
    void visit(const MatchExpr& m, bool in_loop) {
        expr(*m.scrutinee, in_loop);
        for (const MatchArm& arm : m.arms) {
            opt(arm.guard, in_loop);
            expr(*arm.body, in_loop);
        }
    }
    void visit(const TryExpr& t, bool in_loop) { expr(*t.inner, in_loop); }
    void visit(const FnRef&, bool) {}
    // 익명 함수는 만들 때 잡은 변수를 읽는다. 본문은 다른 함수라 세지 않는다
    void visit(const LambdaExpr& l, bool in_loop) {
        for (LocalId id : l.captured) add(id, in_loop);
    }

    void visit_stmt(const ExprStmt& s, bool in_loop) { expr(*s.expr, in_loop); }
    void visit_stmt(const LetStmt& s, bool in_loop) { expr(*s.init, in_loop); }
    void visit_stmt(const AssignStmt& s, bool in_loop) {
        expr(*s.target, in_loop);
        expr(*s.value, in_loop);
        if (!std::holds_alternative<NameExpr>(s.target->kind)) change(*s.target);
    }
    void visit_stmt(const ReturnStmt& s, bool in_loop) { opt(s.value, in_loop); }
    void visit_stmt(const BreakStmt&, bool) {}
    void visit_stmt(const ContinueStmt&, bool) {}
    void visit_stmt(const WhileStmt& s, bool) {
        expr(*s.cond, true);
        block(s.body, true);
    }
    void visit_stmt(const ForStmt& s, bool) {
        expr(*s.iter, true);
        opt(s.range_end, true);
        block(s.body, true);
        if (s.over_iterator) change(*s.iter);  // next()가 반복자를 바꾼다
    }
};

// 프로그램 전체: 함수 인스턴스(함수 번호 + 타입 인자)를 만들고 번호를 매긴다
class ProgramLowerer {
public:
    ProgramLowerer(const Program& prog, const SourceMap& sources, bool check_overflow)
        : prog_(prog), sources_(sources), check_overflow_(check_overflow) {}

    ir::Program run();

    // 함수 인스턴스의 IR 번호. 처음 보는 인스턴스면 만들 목록에 넣는다
    int instance(FnId fn, const std::vector<Type>& args) {
        auto key = std::make_pair(fn, args);
        if (auto it = ids_.find(key); it != ids_.end()) return it->second;
        int id = static_cast<int>(work_.size());
        ids_[key] = id;
        work_.push_back(key);
        return id;
    }

    const Program& prog_;
    const SourceMap& sources_;
    const bool check_overflow_;

private:
    std::map<std::pair<FnId, std::vector<Type>>, int> ids_;
    std::vector<std::pair<FnId, std::vector<Type>>> work_;
};

class FnLowerer {
public:
    FnLowerer(ProgramLowerer& pl, const FnDecl& fn, std::vector<Type> targs)
        : pl_(pl), prog_(pl.prog_), fn_(fn), targs_(std::move(targs)), tt_(type_table()) {}

    ir::Function run() {
        out_.name = fn_.display_name();
        if (!targs_.empty()) {
            out_.name += "<";
            for (size_t i = 0; i < targs_.size(); ++i) out_.name += (i ? ", " : "") + type_name(targs_[i]);
            out_.name += ">";
        }
        ret_ = T(fn_.ret_type);
        out_.ret = ret_;
        out_.loc = loc(fn_.name_span);
        out_.is_std = in_std();
        out_.num_params = static_cast<int>(fn_.params.size());
        if (fn_.is_lambda()) {
            out_.takes_env = true;
            for (const Capture& c : fn_.captures) out_.env.push_back(c.inner);
        }
        for (size_t i = 0; i < fn_.locals.size(); ++i) {
            const LocalInfo& local = fn_.locals[i];
            bool is_param = i < fn_.params.size();
            bool is_ref = is_param && ((i == 0 && fn_.self_kind == SelfKind::Mut) || fn_.params[i].is_mut);
            out_.locals.push_back(ir::LocalInfo{local.name, T(local.type), local.is_param, is_ref});
        }

        cur_ = &out_.body;
        // 본문의 마지막 식은 반환식이다. 문장을 먼저 내리고 마지막 식은 넘기기를 허용하며 내린다
        bool diverged = false;
        for (const Stmt& stmt : fn_.body.stmts) {
            lower_stmt(stmt);
            if (stmt.diverges) {
                diverged = true;
                break;
            }
        }
        if (fn_.body.type == Type::Never) {
            // 모든 경로가 이미 return했다. C 컴파일러에 이를 알려 경고를 막는다.
            if (!diverged && fn_.body.tail) {
                AtLoc at(*this, fn_.body.tail->span);  // 마지막 식이 바로 호출일 때(=> ! 함수의 env.exit(1))
                lower_expr(*fn_.body.tail);
            }
            if (ret_ != Type::Unit) emit(ir::Unreachable{});
        } else if (!diverged && fn_.body.tail) {
            AtLoc at(*this, fn_.body.tail->span);
            with_moves(*fn_.body.tail, [&] {
                std::optional<ir::Value> value = lower_expr(*fn_.body.tail);
                if (ret_ == Type::Unit) return;
                if (!value) value = ir::ConstInt{0};  // 오지 않는다 (sema가 막는다)
                emit(ir::Return{own(*value, ret_)});
            });
        } else if (ret_ != Type::Unit) {
            emit(ir::Return{ir::ConstInt{0}});  // 오지 않는다 (sema가 막는다)
        }
        return std::move(out_);
    }

private:
    // ---- 도우미 ----

    // 타입 매개변수를 이 인스턴스의 실제 타입으로 바꾼다
    Type T(Type t) const { return targs_.empty() ? t : tt_.subst(t, targs_); }

    template <typename S>
    void emit(S&& stmt) {
        cur_->push_back(ir::Stmt{std::forward<S>(stmt), cur_loc_});
    }

    // 살아 있는 동안 내보내는 IR 문장에 span의 위치를 단다
    struct AtLoc {
        FnLowerer& l;
        ir::SrcLoc saved;
        AtLoc(FnLowerer& lowerer, Span span) : l(lowerer), saved(lowerer.cur_loc_) { l.cur_loc_ = l.loc(span); }
        ~AtLoc() { l.cur_loc_ = saved; }
    };

    ir::LocalId new_temp(Type type) {
        out_.locals.push_back(ir::LocalInfo{"", type, false});
        return static_cast<ir::LocalId>(out_.locals.size() - 1);
    }

    // 임시 변수에 계산 결과를 담는다
    ir::Value assign_temp(Type type, ir::Rvalue rv) {
        bool aliases = std::holds_alternative<ir::Read>(rv);
        bool may_change_later = false;
        if (auto* r = std::get_if<ir::Read>(&rv)) {
            // 열거형 안의 값은 만든 뒤 바뀌지 않는다. 가변 변수에 다시 대입해도 전의 배열은 그대로다
            bool in_enum = std::any_of(r->place.projs.begin(), r->place.projs.end(), [](const ir::Proj& proj) {
                return std::holds_alternative<ir::ProjVariant>(proj);
            });
            may_change_later = !in_enum && may_change(ir::Local{r->place.base});
        }
        if (auto* u = std::get_if<ir::Use>(&rv)) {
            aliases = may_alias(u->value);
            may_change_later = may_change(u->value);
        }
        ir::LocalId t = new_temp(type);
        if (aliases) alias_temps_.insert(t);
        if (may_change_later) mut_alias_temps_.insert(t);
        emit(ir::Assign{ir::place_of(t), std::move(rv)});
        return ir::Local{t};
    }

    // 반환식 e를 내리는 동안, e 안에서 한 번만 쓰는 가변 지역 변수를 복사 없이 넘기게 한다
    void with_moves(const Expr& e, const std::function<void()>& body) {
        NameCounter counter;
        counter.expr(e, false);
        std::unordered_set<ir::LocalId> saved = std::move(movable_);
        movable_.clear();
        for (auto [id, n] : counter.counts) {
            const LocalInfo& local = fn_.locals[id];
            if (n == 1 && local.is_mut && !local.is_param) movable_.insert(static_cast<ir::LocalId>(id));
        }
        body();
        movable_ = std::move(saved);
    }

    // 문장을 cur_ 대신 target에 쌓는다
    void with_block(ir::Block& target, const std::function<void()>& body) {
        ir::Block* saved = cur_;
        cur_ = &target;
        body();
        cur_ = saved;
    }

    ir::SrcLoc loc(Span span) const {
        int file = pl_.sources_.index_of(span.start);
        auto [line, col] = pl_.sources_.at(file).line_col(span.start);
        return ir::SrcLoc{static_cast<uint32_t>(file), line, col};
    }

    // 표준 라이브러리 함수 안의 패닉은 그 함수를 부른 사용자 코드의 위치를 보여 준다
    bool in_std() const { return prog_.modules[fn_.module].is_std; }

    bool is_named(ir::LocalId id) const { return id < static_cast<ir::LocalId>(fn_.locals.size()); }

    bool is_mutable_var(ir::LocalId id) const { return is_named(id) && fn_.locals[id].is_mut; }

    // 다른 저장 위치와 내용을 공유할 수 있는 값인가 (위의 "값 타입 의미론" 참고)
    bool may_alias(const ir::Value& v) const {
        auto* local = std::get_if<ir::Local>(&v);
        return local && (is_named(local->id) || alias_temps_.count(local->id));
    }

    // 가변 변수와 내용을 공유할 수 있는 값인가. 그 변수를 바꾸면 이 값도 바뀐다.
    // 불변 변수에서 읽은 값은 may_alias여도 바뀌지 않는다 (docs/internals/ir.md#값-타입-의미론)
    bool may_change(const ir::Value& v) const {
        auto* local = std::get_if<ir::Local>(&v);
        return local && (is_mutable_var(local->id) || mut_alias_temps_.count(local->id));
    }

    // 값을 쓰는 동안 가변 변수가 바뀌어도 그대로여야 하는 자리(match, for, mut 인자와 함께 넘기는 인자)에 쓴다
    ir::Value own_if_may_change(const ir::Value& v, Type type) { return may_change(v) ? own(v, type) : v; }

    // 저장할 값을 준비한다. 공유할 수 있는 배열이 든 값이면 깊은 복사본을 만든다.
    ir::Value own(const ir::Value& v, Type type) {
        if (!may_alias(v) || !tt_.contains_array(type)) return v;
        if (auto* local = std::get_if<ir::Local>(&v); local && movable_.count(local->id)) return v;
        return assign_temp(type, ir::Copy{v, type});
    }

    // 값이 필요한 자리. 타입이 ()이면 자리를 채울 값(0)을 준다. 빠져나갔으면 nullopt
    std::optional<ir::Value> value_of(const Expr& e) {
        std::optional<ir::Value> v = lower_expr(e);
        if (!v && T(e.type) == Type::Unit) return ir::ConstInt{0};
        return v;
    }

    std::optional<ir::Value> lower_owned(const Expr& e) {
        std::optional<ir::Value> v = value_of(e);
        if (!v) return std::nullopt;
        return own(*v, T(e.type));
    }

    ir::Value read(ir::Place place, Type type) { return assign_temp(type, ir::Read{std::move(place)}); }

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
        std::optional<ir::Value> v = value_of(e);
        if (!v) return std::nullopt;
        return place_of_value(*v, T(e.type));
    }

    ir::Place place_of_value(const ir::Value& v, Type type) {
        if (auto* local = std::get_if<ir::Local>(&v)) return ir::place_of(local->id);
        return ir::place_of(std::get<ir::Local>(assign_temp(type, ir::Use{v})).id);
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
                         ir::Stmt{ir::Assign{ir::place_of(copy), ir::Use{*local}}, cur_loc_});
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
        if (block.tail) {
            AtLoc at(*this, block.tail->span);
            return lower_expr(*block.tail);
        }
        return std::nullopt;
    }

    void lower_stmt(const Stmt& stmt) {
        AtLoc at(*this, stmt.span);
        std::visit([&](const auto& s) { lower(s); }, stmt.kind);
    }

    void lower(const ExprStmt& s) { lower_expr(*s.expr); }

    void lower(const LetStmt& s) {
        lets_.insert(s.local);
        std::optional<ir::Value> init = lower_owned(*s.init);
        if (init) emit(ir::Assign{ir::place_of(s.local), ir::Use{*init}});
    }

    void lower(const AssignStmt& s) {
        std::optional<ir::Place> place = lower_place(*s.target);
        if (!place) return;
        size_t mark = cur_->size();
        std::optional<ir::Value> value = value_of(*s.value);
        if (!value) return;
        pin_indices(*place, mark);

        Type type = T(s.target->type);
        if (!s.op) {
            emit(ir::Assign{*place, ir::Use{own(*value, type)}});
            return;
        }
        // 복합 대입: 오른쪽을 계산한 뒤 현재 값을 읽어 연산한다
        ir::Value current = place->projs.empty() ? ir::Value{ir::Local{place->base}} : read(*place, type);
        ir::BinOp op = to_ir(*s.op);
        ir::Value result = assign_temp(type, ir::Binary{op, current, *value, type, loc(s.op_span), checked(op, type)});
        emit(ir::Assign{*place, ir::Use{result}});
    }

    void lower(const ReturnStmt& s) {
        if (!s.value) {
            emit(ir::Return{std::nullopt});
            return;
        }
        std::optional<ir::Value> value;
        with_moves(*s.value, [&] { value = lower_owned(*s.value); });
        if (!value) return;
        if (ret_ == Type::Unit) {
            emit(ir::Return{std::nullopt});
        } else {
            emit(ir::Return{value});
        }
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
        check.else_block.push_back(ir::Stmt{ir::Break{}, cur_loc_});
        emit(std::move(check));
    }

    // for를 loop로 푼다 (docs/internals/ir.md#for-풀기)
    void lower(const ForStmt& s) {
        if (s.over_iterator) return lower_iterator_for(s);
        ir::LocalId counter;
        Type counter_type = Type::Int;
        ir::Value end;
        std::optional<ir::LocalId> array;
        if (s.range_end) {
            auto bounds = lower_operands({s.iter.get(), s.range_end.get()});
            if (!bounds) return;
            counter_type = T(s.iter->type);
            counter = std::get<ir::Local>(assign_temp(counter_type, ir::Use{(*bounds)[0]})).id;
            end = assign_temp(counter_type, ir::Use{(*bounds)[1]});
        } else {
            std::optional<ir::Value> v = lower_expr(*s.iter);
            if (!v) return;
            Type arr_type = T(s.iter->type);
            // 반복을 시작할 때의 값을 돈다. 본문이 원래 변수를 바꿀 수 있으면(가변 변수) 복사해 둔다.
            ir::Rvalue snapshot = may_change(*v) ? ir::Rvalue{ir::Copy{*v, arr_type}} : ir::Rvalue{ir::Use{*v}};
            ir::LocalId arr = new_temp(arr_type);
            emit(ir::Assign{ir::place_of(arr), std::move(snapshot)});
            array = arr;
            counter = std::get<ir::Local>(assign_temp(Type::Int, ir::Use{ir::ConstInt{0}})).id;
            end = assign_temp(Type::Int, ir::Intrinsic{Builtin::ArrLen, {ir::Local{arr}}, std::nullopt,
                                                       tt_.elem(arr_type), loc(s.iter->span)});
        }

        ir::Loop loop;
        with_block(loop.body, [&] {
            ir::Value more =
                assign_temp(Type::Bool, ir::Binary{ir::BinOp::Lt, ir::Local{counter}, end, counter_type, {}});
            emit_break_unless(more);
            if (array) {
                ir::Place elem{*array, {ir::ProjIndex{ir::Local{counter}, loc(s.iter->span)}}};
                emit(ir::Assign{ir::place_of(s.elem_local), ir::Read{elem}});
            }
            if (s.index_local != kNoLocal) emit(ir::Assign{ir::place_of(s.index_local), ir::Use{ir::Local{counter}}});
            emit(ir::Assign{ir::place_of(counter),
                            ir::Binary{ir::BinOp::Add, ir::Local{counter}, ir::ConstInt{1, counter_type}, counter_type, {}}});
            lower_block(s.body);
        });
        emit(std::move(loop));
    }

    // next()로 바꿀 반복자의 위치. 위치가 아닌 식({ it })이면 복사본을 담은 임시 변수라 원래 변수는 바뀌지 않는다
    std::optional<ir::Place> iterator_place(const Expr& e, Type type) {
        if (place_root(e) != kNoLocal) return lower_place(e);
        std::optional<ir::Value> v = value_of(e);
        if (!v) return std::nullopt;
        ir::Value copy = own(*v, type);
        auto* local = std::get_if<ir::Local>(&copy);
        if (local && is_named(local->id)) copy = assign_temp(type, ir::Use{copy});
        return place_of_value(copy, type);
    }

    // for x in it  →  loop { r = it.next(); if tag(r) == None { break }; x = r.Some.0; 본문 }
    // 반복자는 복사하지 않고 그 자리(변수, 필드)의 next()를 부른다. 위치가 아닌 값은 임시 변수에 담아 돈다
    void lower_iterator_for(const ForStmt& s) {
        Type it_type = T(s.iter->type);
        std::optional<ir::Place> place = iterator_place(*s.iter, it_type);
        if (!place) return;
        // its[i]의 i를 본문이 바꿔도 처음 고른 반복자를 돈다
        for (ir::Proj& proj : place->projs) {
            auto* ix = std::get_if<ir::ProjIndex>(&proj);
            if (!ix) continue;
            auto* local = std::get_if<ir::Local>(&ix->index);
            if (local && is_mutable_var(local->id)) ix->index = assign_temp(Type::Int, ir::Use{*local});
        }
        ImplMatch impl = *tt_.match_impl(prog_.iterator_trait, it_type);
        FnId next = tt_.impls[impl.impl].methods.at("next");
        Type option = tt_.subst(prog_.fns[next].ret_type, impl.args);
        const EnumDef& def = tt_.edef(option);
        int some = def.variant_index.at("Some");
        int none = def.variant_index.at("None");

        ir::Loop loop;
        with_block(loop.body, [&] {
            ir::Value r;
            {
                AtLoc at(*this, s.iter->span);
                if (!in_std() && prog_.modules[prog_.fns[next].module].is_std) emit(ir::SetCaller{loc(s.iter->span)});
                r = assign_temp(option, ir::Call{pl_.instance(next, impl.args), {*place}});
            }
            ir::Place result = place_of_value(r, option);
            ir::Value tag = assign_temp(Type::Int, ir::Tag{result});
            ir::Value is_none = assign_temp(Type::Bool, ir::Binary{ir::BinOp::Eq, tag, ir::ConstInt{none}, Type::Int, {}});
            ir::If done{is_none, {}, {}};
            done.then_block.push_back(ir::Stmt{ir::Break{}, cur_loc_});
            emit(std::move(done));
            ir::Place item = result;
            item.projs.push_back(ir::ProjVariant{some, 0});
            emit(ir::Assign{ir::place_of(s.elem_local), ir::Read{item}});
            lower_block(s.body);
        });
        emit(std::move(loop));
    }

    // ---- 식 ----

    std::optional<ir::Value> lower_expr(const Expr& e) {
        return std::visit([&](const auto& node) { return lower(e, node); }, e.kind);
    }

    std::optional<ir::Value> lower(const Expr& e, const FloatLit& lit) {
        Type t = T(e.type);
        double v = t == Type::F32 ? static_cast<double>(std::strtof(lit.text.c_str(), nullptr))
                                  : std::strtod(lit.text.c_str(), nullptr);
        return ir::ConstFloat{v, t};
    }
    std::optional<ir::Value> lower(const Expr& e, const IntLit& lit) {
        return ir::ConstInt{static_cast<int64_t>(lit.value), T(e.type)};
    }
    std::optional<ir::Value> lower(const Expr&, const BoolLit& lit) { return ir::ConstBool{lit.value}; }
    std::optional<ir::Value> lower(const Expr&, const StrLit& lit) { return ir::ConstStr{lit.value}; }

    // "a{x}b": 빈 조각은 빼고, 조각이 하나면 그 값, 둘이면 연결 +, 셋 이상이면 [str]을 만들어
    // 한 번에 잇는다. +를 겹쳐 쓰면 조각마다 중간 문자열을 할당하기 때문이다
    std::optional<ir::Value> lower(const Expr& e, const InterpExpr& interp) {
        std::vector<const Expr*> exprs;
        for (const ExprPtr& x : interp.exprs) exprs.push_back(x.get());
        auto values = lower_operands(exprs);
        if (!values) return std::nullopt;
        std::vector<ir::Value> pieces;
        for (size_t i = 0; i < interp.parts.size(); ++i) {
            if (!interp.parts[i].empty()) pieces.push_back(ir::ConstStr{interp.parts[i]});
            if (i < values->size()) pieces.push_back((*values)[i]);
        }
        if (pieces.empty()) return ir::ConstStr{""};
        if (pieces.size() == 1) return pieces[0];
        if (pieces.size() == 2) {
            return assign_temp(Type::Str, ir::Binary{ir::BinOp::Add, pieces[0], pieces[1], Type::Str, loc(e.span)});
        }
        Type arr = interp.parts_type;
        ir::Value parts = assign_temp(arr, ir::ArrayLit{arr, std::move(pieces)});
        return assign_temp(Type::Str, ir::Intrinsic{Builtin::StrJoin, {parts, ir::ConstStr{""}}, std::nullopt, Type::Str,
                                                    loc(e.span), Type::Str});
    }
    std::optional<ir::Value> lower(const Expr&, const UnitLit&) { return std::nullopt; }
    std::optional<ir::Value> lower(const Expr&, const NameExpr& name) { return ir::Local{name.local}; }

    std::optional<ir::Value> lower(const Expr& e, const UnaryExpr& u) {
        std::optional<ir::Value> operand = lower_expr(*u.operand);
        if (!operand) return std::nullopt;

        // 상수는 바로 계산한다 (-5 같은 음수 리터럴이 흔하다)
        bool check = pl_.check_overflow_ && u.op == UnaryOp::Neg;
        if (auto* c = std::get_if<ir::ConstInt>(&*operand); c && u.op == UnaryOp::Neg) {
            // 최솟값의 부호를 바꾸면 오버플로다. 검사할 때는 실행 중에 패닉하도록 계산을 남긴다
            int bits = c->type.bits();
            bool is_min = c->type.is_signed() &&
                          static_cast<uint64_t>(c->value) << (64 - bits) == uint64_t{1} << 63;
            // -128 같은 음수 리터럴은 sema가 범위를 검사했으므로 늘 계산해 둔다
            bool literal = std::holds_alternative<IntLit>(u.operand->kind);
            if (literal || !(check && is_min)) {
                return ir::ConstInt{static_cast<int64_t>(0 - static_cast<uint64_t>(c->value)), c->type};
            }
        }
        if (auto* c = std::get_if<ir::ConstFloat>(&*operand); c && u.op == UnaryOp::Neg) {
            return ir::ConstFloat{-c->value, c->type};
        }
        if (auto* c = std::get_if<ir::ConstBool>(&*operand); c && u.op == UnaryOp::Not) {
            return ir::ConstBool{!c->value};
        }

        ir::UnOp op = u.op == UnaryOp::Neg ? ir::UnOp::Neg : ir::UnOp::Not;
        return assign_temp(T(e.type), ir::Unary{op, *operand, T(u.operand->type), check, loc(e.span)});
    }

    std::optional<ir::Value> lower(const Expr& e, const BinaryExpr& b) {
        if (b.op == BinaryOp::And || b.op == BinaryOp::Or) return lower_short_circuit(b);

        auto operands = lower_operands({b.lhs.get(), b.rhs.get()});
        if (!operands) return std::nullopt;
        ir::BinOp op = to_ir(b.op);
        Type t = T(b.lhs->type);
        return assign_temp(T(e.type),
                           ir::Binary{op, (*operands)[0], (*operands)[1], t, loc(b.op_span), checked(op, t)});
    }

    // 이 연산에 오버플로 검사를 넣는가. -g 빌드의 정수 덧셈·뺄셈·곱셈·나눗셈이다
    bool checked(ir::BinOp op, Type t) const {
        return pl_.check_overflow_ && t.is_integer() &&
               (op == ir::BinOp::Add || op == ir::BinOp::Sub || op == ir::BinOp::Mul || op == ir::BinOp::Div);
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

    std::optional<ir::Value> lower(const Expr& e, const FnRef& r) {
        std::vector<Type> args;
        for (Type t : r.type_args) args.push_back(T(t));
        return assign_temp(T(e.type), ir::FnValue{pl_.instance(r.fn, args), {}});
    }

    // 익명 함수: 잡은 변수의 지금 값을 환경에 담는다. let 변수와 바깥 익명 함수가 잡은 변수는 내용을 혼자 가지고
    // 바뀌지도 않으므로 배열이 들어 있어도 복사하지 않는다. 매개변수와 for·match로 묶은 변수는 부른 쪽의 가변
    // 변수와 내용을 공유할 수 있고, 익명 함수가 그 호출보다 오래 살 수 있어 복사한다.
    // 익명 함수는 바깥 함수와 같은 타입 인자로 만든다
    std::optional<ir::Value> lower(const Expr& e, const LambdaExpr& l) {
        std::vector<ir::Value> env;
        for (LocalId id : l.captured) {
            bool unshared = lets_.count(id) || fn_.locals[id].is_capture;
            env.push_back(unshared ? ir::Value{ir::Local{id}} : own(ir::Local{id}, T(fn_.locals[id].type)));
        }
        return assign_temp(T(e.type), ir::FnValue{pl_.instance(l.fn, targs_), std::move(env)});
    }

    // 함수 값 호출. 함수 값을 먼저 계산하고 인자를 왼쪽부터 계산한다
    std::optional<ir::Value> lower_value_call(const CallExpr& call, Span call_span) {
        std::vector<const Expr*> all{call.callee.get()};
        std::vector<bool> by_ref{false};
        for (size_t i = 0; i < call.args.size(); ++i) {
            all.push_back(call.args[i].get());
            by_ref.push_back(i < call.mut_args.size() && call.mut_args[i]);
        }
        std::vector<std::optional<ir::Place>> places;
        auto values = lower_operands(all, by_ref, &places);
        if (!values) return std::nullopt;
        if (std::find(by_ref.begin(), by_ref.end(), true) != by_ref.end()) {
            // 바뀌는 인자가 있으면 다른 인자가 그 내용을 공유하지 않도록 복사한다 (메서드 호출과 같다)
            for (size_t i = 0, k = 0; i < all.size(); ++i) {
                if (!by_ref[i]) {
                    (*values)[k] = own_if_may_change((*values)[k], T(all[i]->type));
                    ++k;
                }
            }
        }
        std::vector<ir::Arg> args;
        for (size_t i = 1, k = 1; i < all.size(); ++i) {
            if (places[i]) {
                args.push_back(*places[i]);
            } else {
                args.push_back((*values)[k++]);
            }
        }
        Type fn_type = T(call.callee->type);
        ir::Rvalue rv = ir::CallValue{(*values)[0], std::move(args), fn_type};
        Type ret = tt_.fn_sig(fn_type).ret;
        AtLoc at(*this, call_span);  // 호출 경로와 디버거가 쓰는 위치
        if (ret == Type::Unit || ret == Type::Never) {
            emit(ir::Eval{std::move(rv)});
            if (ret == Type::Never) emit(ir::Unreachable{});  // => ! 함수는 돌아오지 않는다
            return std::nullopt;
        }
        return assign_temp(ret, std::move(rv));
    }

    std::optional<ir::Value> lower(const Expr& e, const CallExpr& call) {
        if (call.indirect) return lower_value_call(call, e.span);
        const auto* field = std::get_if<FieldExpr>(&call.callee->kind);
        // 받는 값(receiver)을 포함한 모든 인자. 바뀌는 인자(mut self, mut 매개변수)는 위치로 넘긴다
        std::vector<const Expr*> all;
        std::vector<bool> by_ref;
        Type recv_type = Type::Error;
        if (call.has_receiver) {
            recv_type = T(field->base->type);
            all.push_back(field->base.get());
            by_ref.push_back(call.mut_receiver);
        }
        for (size_t i = 0; i < call.args.size(); ++i) {
            all.push_back(call.args[i].get());
            by_ref.push_back(i < call.mut_args.size() && call.mut_args[i]);
        }
        std::vector<std::optional<ir::Place>> places;
        auto args = lower_operands(all, by_ref, &places);
        if (!args) return std::nullopt;
        std::vector<const Expr*> arg_exprs;  // 값으로 넘기는 인자. args와 순서가 같다
        for (size_t i = 0; i < all.size(); ++i) {
            if (!by_ref[i]) arg_exprs.push_back(all[i]);
        }
        if (std::find(by_ref.begin(), by_ref.end(), true) != by_ref.end()) {
            // 바뀌는 인자가 있으면 다른 인자가 그 내용을 공유하지 않도록 복사한다. 예: v.push(v[0]), f(mut a, a)
            // 불변 변수에서 읽은 인자는 바뀌는 인자와 내용을 공유하지 않으므로 복사하지 않는다
            for (size_t i = 0; i < args->size(); ++i) {
                (*args)[i] = own_if_may_change((*args)[i], T(arg_exprs[i]->type));
            }
        }
        std::optional<ir::Place> self_ref = call.has_receiver ? places[0] : std::nullopt;

        Builtin builtin = call.builtin;
        FnId fn = call.fn;
        std::vector<Type> fn_args;
        for (Type t : call.type_args) fn_args.push_back(T(t));

        // 타입 매개변수 값의 트레잇 메서드: 실제 타입의 구현을 찾는다
        if (call.trait >= 0) {
            if (call.trait == kHashTrait) {
                builtin = recv_type.is_integer() ? Builtin::HashInt
                          : recv_type == Type::Str   ? Builtin::HashStr
                                                     : Builtin::HashBool;
            } else {
                ImplMatch impl = *tt_.match_impl(call.trait, recv_type);
                fn = tt_.impls[impl.impl].methods.at(call.trait_method);
                fn_args = impl.args;
            }
        }

        if (builtin == Builtin::Print) {
            emit(ir::Print{(*args)[0], T(call.args[0]->type)});
            return std::nullopt;
        }
        if (builtin == Builtin::Panic) {
            emit(ir::Panic{(*args)[0], loc(e.span), in_std()});
            return std::nullopt;  // 타입이 !이므로 이후 코드는 만들지 않는다
        }
        if (builtin == Builtin::ArrPush) (*args)[0] = own((*args)[0], T(call.args[0]->type));
        if (builtin == Builtin::StrToInt) return lower_to_int((*args)[0], T(e.type), loc(e.span));
        if (builtin == Builtin::StrIterChars) {
            Type it = T(e.type);
            return assign_temp(it, ir::StructLit{it, {(*args)[0], ir::ConstInt{0}}});
        }
        if (builtin == Builtin::WrapAdd || builtin == Builtin::WrapSub || builtin == Builtin::WrapMul) {
            // 늘 감싸는 연산: 검사하지 않는 Binary
            ir::BinOp op = builtin == Builtin::WrapAdd   ? ir::BinOp::Add
                           : builtin == Builtin::WrapSub ? ir::BinOp::Sub
                                                         : ir::BinOp::Mul;
            return assign_temp(recv_type, ir::Binary{op, (*args)[0], (*args)[1], recv_type, loc(e.span), false});
        }

        ir::Rvalue rv;
        Type ret;
        if (builtin != Builtin::None) {
            Type elem = recv_type.is_array() ? tt_.elem(recv_type) : recv_type;
            if (!call.has_receiver && !call.args.empty()) elem = T(call.args[0]->type);  // __qy_int_to_str(x)
            rv = ir::Intrinsic{builtin, std::move(*args), self_ref, elem, loc(e.span), T(e.type)};
            ret = T(e.type);
        } else {
            // prelude 함수 안에서 패닉하면 부른 곳을 보여 준다. 메서드면 메서드 이름 위치
            if (!in_std() && prog_.modules[prog_.fns[fn].module].is_std) {
                emit(ir::SetCaller{loc(field ? field->name_span : e.span)});
            }
            std::vector<ir::Arg> call_args;
            for (size_t i = 0, k = 0; i < all.size(); ++i) {
                if (places[i]) {
                    call_args.push_back(*places[i]);
                } else {
                    call_args.push_back((*args)[k++]);
                }
            }
            rv = ir::Call{pl_.instance(fn, fn_args), std::move(call_args)};
            ret = tt_.subst(prog_.fns[fn].ret_type, fn_args);
        }
        // 호출 문장의 위치는 호출식(메서드면 메서드 이름)이다. -g 빌드의 호출 경로와 디버거가 이 위치를 쓴다
        AtLoc at(*this, field ? field->name_span : e.span);
        if (ret == Type::Unit || ret == Type::Never) {
            emit(ir::Eval{std::move(rv)});
            if (ret == Type::Never) emit(ir::Unreachable{});  // => ! 함수는 돌아오지 않는다
            return std::nullopt;
        }
        return assign_temp(ret, std::move(rv));
    }

    // s.to_int()  →  if parse_ok(s) { r = Some(parse_value(s)) } else { r = None }
    ir::Value lower_to_int(const ir::Value& s, Type option, ir::SrcLoc l) {
        const EnumDef& def = tt_.edef(option);
        int some = def.variant_index.at("Some");
        int none = def.variant_index.at("None");
        Type target = tt_.inst(option).args[0];
        ir::Value ok = assign_temp(Type::Bool, ir::Intrinsic{Builtin::StrParseOk, {s}, std::nullopt, Type::Error, l, target});
        ir::LocalId result = new_temp(option);
        ir::If branch{ok, {}, {}};
        with_block(branch.then_block, [&] {
            ir::Value v =
                assign_temp(target, ir::Intrinsic{Builtin::StrParseValue, {s}, std::nullopt, Type::Error, l, target});
            emit(ir::Assign{ir::place_of(result), ir::EnumLit{option, some, {v}}});
        });
        with_block(branch.else_block,
                   [&] { emit(ir::Assign{ir::place_of(result), ir::EnumLit{option, none, {}}}); });
        emit(std::move(branch));
        return ir::Local{result};
    }

    std::optional<ir::Value> lower(const Expr& e, const FieldExpr&) { return read_place(e); }
    std::optional<ir::Value> lower(const Expr& e, const IndexExpr&) { return read_place(e); }

    std::optional<ir::Value> read_place(const Expr& e) {
        std::optional<ir::Place> place = lower_place(e);
        if (!place) return std::nullopt;
        return read(std::move(*place), T(e.type));
    }

    std::optional<ir::Value> lower(const Expr& e, const StructLit& lit) {
        std::vector<const Expr*> exprs;
        for (const StructLitField& f : lit.fields) exprs.push_back(f.value.get());
        auto values = lower_operands(exprs);  // 소스에 쓴 순서대로 계산한다
        if (!values) return std::nullopt;
        std::vector<ir::Value> fields(values->size(), ir::ConstInt{0});
        for (size_t i = 0; i < values->size(); ++i) {
            fields[lit.field_index[i]] = own((*values)[i], T(exprs[i]->type));
        }
        Type type = T(e.type);
        return assign_temp(type, ir::StructLit{type, std::move(fields)});
    }

    std::optional<ir::Value> lower(const Expr& e, const EnumLit& lit) {
        std::vector<const Expr*> exprs;
        for (const ExprPtr& x : lit.args) exprs.push_back(x.get());
        auto values = lower_operands(exprs);
        if (!values) return std::nullopt;
        for (size_t i = 0; i < values->size(); ++i) (*values)[i] = own((*values)[i], T(exprs[i]->type));
        Type type = T(e.type);
        return assign_temp(type, ir::EnumLit{type, lit.variant, std::move(*values)});
    }

    std::optional<ir::Value> lower(const Expr& e, const ArrayLit& lit) {
        std::vector<const Expr*> exprs;
        for (const ExprPtr& x : lit.elems) exprs.push_back(x.get());
        auto values = lower_operands(exprs);
        if (!values) return std::nullopt;
        for (size_t i = 0; i < values->size(); ++i) (*values)[i] = own((*values)[i], T(exprs[i]->type));
        Type type = T(e.type);
        return assign_temp(type, ir::ArrayLit{type, std::move(*values)});
    }

    std::optional<ir::Value> lower(const Expr& e, const ArrayFill& fill) {
        auto values = lower_operands({fill.elem.get(), fill.count.get()});
        if (!values) return std::nullopt;
        ir::Value elem = own((*values)[0], T(fill.elem->type));
        Type type = T(e.type);
        return assign_temp(type, ir::ArrayFill{type, elem, (*values)[1], loc(fill.count->span)});
    }

    // 결과를 담을 임시 변수. 값이 없는 식이면 nullopt
    std::optional<ir::LocalId> result_temp(const Expr& e) {
        Type type = T(e.type);
        if (!is_value_type(type)) return std::nullopt;
        return new_temp(type);
    }

    void store_result(std::optional<ir::LocalId> result, const std::optional<ir::Value>& v) {
        if (!result || !v) return;
        if (may_alias(*v)) alias_temps_.insert(*result);
        if (may_change(*v)) mut_alias_temps_.insert(*result);
        emit(ir::Assign{ir::place_of(*result), ir::Use{*v}});
    }

    // if c { a } else { b }  →  t = <c>; if t { ...; r = a } else { ...; r = b }
    std::optional<ir::Value> lower(const Expr& e, const IfExpr& ife) {
        std::optional<ir::Value> cond = lower_expr(*ife.cond);
        if (!cond) return std::nullopt;

        std::optional<ir::LocalId> result = result_temp(e);
        ir::If branch{*cond, {}, {}};
        with_block(branch.then_block, [&] { store_result(result, lower_block(ife.then_block)); });
        if (ife.else_expr) {
            with_block(branch.else_block, [&] { store_result(result, lower_expr(*ife.else_expr)); });
        }
        emit(std::move(branch));

        if (result) return ir::Local{*result};
        return std::nullopt;
    }

    std::optional<ir::Value> lower(const Expr&, const BlockExpr& b) { return lower_block(b.block); }

    // ---- ? ----

    // r?  →  t = r; if tag(t) == Err { return Err(t.Err.0) }; 값 = t.Ok.0
    std::optional<ir::Value> lower(const Expr& e, const TryExpr& t) {
        std::optional<ir::Value> v = value_of(*t.inner);
        if (!v) return std::nullopt;
        Type inner = T(t.inner->type);
        ir::Place place = place_of_value(*v, inner);
        const EnumDef& def = tt_.edef(inner);
        bool is_result = def.variant_index.count("Ok") > 0;
        int good = def.variant_index.at(is_result ? "Ok" : "Some");
        int bad = def.variant_index.at(is_result ? "Err" : "None");

        ir::Value tag = assign_temp(Type::Int, ir::Tag{place});
        ir::Value is_bad = assign_temp(Type::Bool, ir::Binary{ir::BinOp::Eq, tag, ir::ConstInt{bad}, Type::Int, {}});
        ir::If branch{is_bad, {}, {}};
        with_block(branch.then_block, [&] {
            std::vector<ir::Value> payload;
            if (is_result) {
                ir::Place err = place;
                err.projs.push_back(ir::ProjVariant{bad, 0});
                payload.push_back(read(err, tt_.payload_types(inner, bad)[0]));
            }
            ir::Value r = assign_temp(ret_, ir::EnumLit{ret_, bad, std::move(payload)});
            emit(ir::Return{r});
        });
        emit(std::move(branch));

        Type value_type = T(e.type);
        ir::Place good_place = place;
        good_place.projs.push_back(ir::ProjVariant{good, 0});
        ir::Value out = read(good_place, value_type);
        if (value_type == Type::Unit) return std::nullopt;
        return out;
    }

    // ---- match ----

    std::optional<ir::Value> lower(const Expr& e, const MatchExpr& m) {
        std::optional<ir::Value> v = value_of(*m.scrutinee);
        if (!v) return std::nullopt;
        // 팔 안에서 원래 변수를 바꿔도 묶은 변수는 시작할 때의 값이어야 한다. 배열이 들었으면 복사하고,
        // 아니면 가변 변수의 값을 임시 변수에 고정한다
        Type scrut_type = T(m.scrutinee->type);
        ir::Place scrut = place_of_value(own_if_may_change(*v, scrut_type), scrut_type);
        if (is_mutable_var(scrut.base)) {
            ir::LocalId copy = new_temp(out_.locals[scrut.base].type);
            emit(ir::Assign{ir::place_of(copy), ir::Use{ir::Local{scrut.base}}});
            scrut = ir::place_of(copy);
        }

        std::optional<ir::LocalId> result = result_temp(e);
        ir::LocalId ok = new_temp(Type::Bool);
        emit(ir::Assign{ir::place_of(ok), ir::Use{ir::ConstBool{false}}});
        for (const MatchArm& arm : m.arms) {
            auto body = [&] {
                auto finish = [&] {
                    emit(ir::Assign{ir::place_of(ok), ir::Use{ir::ConstBool{true}}});
                    store_result(result, lower_expr(*arm.body));
                };
                if (!arm.guard) {
                    finish();
                    return;
                }
                std::optional<ir::Value> g = lower_expr(*arm.guard);
                if (!g) return;
                ir::If check{*g, {}, {}};
                with_block(check.then_block, finish);
                emit(std::move(check));
            };
            emit_unless_ok(ok, [&] {
                AtLoc at(*this, arm.span);  // 디버거가 검사하는 갈래의 줄에 멈추게 한다
                test_pattern(arm.pattern, scrut, ok, body);
            });
        }
        if (result) return ir::Local{*result};
        return std::nullopt;
    }

    // if !ok { body }
    void emit_unless_ok(ir::LocalId ok, const std::function<void()>& body) {
        ir::If branch{ir::Local{ok}, {}, {}};
        with_block(branch.else_block, body);
        emit(std::move(branch));
    }

    // place의 값이 패턴에 맞으면 변수를 묶고 cont를 실행하는 코드를 만든다
    void test_pattern(const Pattern& p, const ir::Place& place, ir::LocalId ok, const std::function<void()>& cont) {
        Type type = T(p.type);
        if (std::holds_alternative<WildPat>(p.kind) || std::holds_alternative<UnitPat>(p.kind)) {
            cont();
        } else if (auto* id = std::get_if<IdentPat>(&p.kind)) {
            if (id->variant >= 0) {
                test_tag(place, id->variant, cont);
            } else {
                emit(ir::Assign{ir::place_of(id->local), ir::Read{place}});
                cont();
            }
        } else if (auto* lit = std::get_if<LitPat>(&p.kind)) {
            ir::Value c;
            if (auto* i = std::get_if<int64_t>(&lit->value)) {
                c = ir::ConstInt{*i, type};
            } else if (auto* b = std::get_if<bool>(&lit->value)) {
                c = ir::ConstBool{*b};
            } else {
                c = ir::ConstStr{std::get<std::string>(lit->value)};
            }
            ir::Value cur = read(place, type);
            ir::Value same = assign_temp(Type::Bool, ir::Binary{ir::BinOp::Eq, cur, c, type, {}});
            ir::If branch{same, {}, {}};
            with_block(branch.then_block, cont);
            emit(std::move(branch));
        } else if (auto* vp = std::get_if<VariantPat>(&p.kind)) {
            test_tag(place, vp->variant, [&] { test_args(*vp, 0, place, ok, cont); });
        } else {
            const auto& alts = std::get<OrPat>(p.kind).alts;
            for (size_t i = 0; i < alts.size(); ++i) {
                if (i == 0) {
                    test_pattern(alts[i], place, ok, cont);
                } else {
                    emit_unless_ok(ok, [&] { test_pattern(alts[i], place, ok, cont); });
                }
            }
        }
    }

    void test_args(const VariantPat& vp, size_t i, const ir::Place& place, ir::LocalId ok,
                   const std::function<void()>& cont) {
        if (i == vp.args.size()) {
            cont();
            return;
        }
        ir::Place sub = place;
        sub.projs.push_back(ir::ProjVariant{vp.variant, static_cast<int>(i)});
        test_pattern(vp.args[i], sub, ok, [&] { test_args(vp, i + 1, place, ok, cont); });
    }

    void test_tag(const ir::Place& place, int variant, const std::function<void()>& cont) {
        ir::Value tag = assign_temp(Type::Int, ir::Tag{place});
        ir::Value same = assign_temp(Type::Bool, ir::Binary{ir::BinOp::Eq, tag, ir::ConstInt{variant}, Type::Int, {}});
        ir::If branch{same, {}, {}};
        with_block(branch.then_block, cont);
        emit(std::move(branch));
    }

    // exprs[k]의 값이 가변 변수와 공유하는 배열을 뒤 피연산자가 바꿀 수 있는가.
    // exprs[k]의 값이 공유할 수 있는 변수는 exprs[k]에 이름이 나온다
    bool changed_by_later(const std::vector<const Expr*>& exprs, size_t k) const {
        NameCounter later;
        for (size_t i = k + 1; i < exprs.size(); ++i) later.expr(*exprs[i], false);
        if (later.changed.empty()) return false;
        NameCounter own;
        own.expr(*exprs[k], false);
        return std::any_of(later.changed.begin(), later.changed.end(),
                           [&](LocalId id) { return own.counts.count(id) > 0; });
    }

    // 피연산자를 왼쪽부터 계산한다. by_ref[i]면 값 대신 저장 위치를 places[i]에 둔다(돌려주는 값에는 빠진다).
    // 뒤 피연산자를 계산하는 동안 앞의 가변 변수가 바뀔 수 있으므로, 그런 변수는 계산한 시점의 값을 임시 변수에 둔다.
    // 뒤 피연산자가 배열의 내용을 바꾸면 깊은 복사본을 둔다 (docs/internals/ir.md#계산-순서-고정)
    std::optional<std::vector<ir::Value>> lower_operands(const std::vector<const Expr*>& exprs,
                                                         const std::vector<bool>& by_ref = {},
                                                         std::vector<std::optional<ir::Place>>* places = nullptr) {
        std::vector<std::optional<ir::Value>> values(exprs.size());
        if (places) places->assign(exprs.size(), std::nullopt);
        std::vector<size_t> ends;  // 각 피연산자 계산이 끝난 시점의 문장 수
        for (size_t i = 0; i < exprs.size(); ++i) {
            if (i < by_ref.size() && by_ref[i]) {
                (*places)[i] = lower_place(*exprs[i]);
                if (!(*places)[i]) return std::nullopt;
            } else {
                values[i] = value_of(*exprs[i]);
                if (!values[i]) return std::nullopt;
            }
            ends.push_back(cur_->size());
        }
        for (size_t i = exprs.size(); i-- > 1;) {
            size_t k = i - 1;
            if (cur_->size() == ends[k]) continue;
            if (!values[k]) {
                pin_indices(*(*places)[k], ends[k]);  // 위치의 인덱스 변수
                continue;
            }
            auto* local = std::get_if<ir::Local>(&*values[k]);
            if (!local || !may_change(*local)) continue;
            Type type = out_.locals[local->id].type;
            bool deep = tt_.contains_array(type) && changed_by_later(exprs, k);
            if (!deep && !is_mutable_var(local->id)) continue;  // 이미 임시 변수에 있다
            ir::LocalId copy = new_temp(type);
            if (!deep) {
                alias_temps_.insert(copy);
                mut_alias_temps_.insert(copy);
            }
            ir::Rvalue rv = deep ? ir::Rvalue{ir::Copy{*local, type}} : ir::Rvalue{ir::Use{*local}};
            cur_->insert(cur_->begin() + static_cast<std::ptrdiff_t>(ends[k]),
                         ir::Stmt{ir::Assign{ir::place_of(copy), std::move(rv)}, cur_loc_});
            values[k] = ir::Local{copy};
        }
        std::vector<ir::Value> out;
        for (auto& v : values) {
            if (v) out.push_back(*v);
        }
        return out;
    }

    ProgramLowerer& pl_;
    const Program& prog_;
    const FnDecl& fn_;
    std::vector<Type> targs_;
    TypeTable& tt_;
    Type ret_ = Type::Unit;
    ir::Function out_;
    ir::SrcLoc cur_loc_;  // 지금 내리는 문장의 위치 (AtLoc)
    ir::Block* cur_ = nullptr;
    std::unordered_set<ir::LocalId> alias_temps_;  // 다른 저장 위치와 내용을 공유할 수 있는 임시 변수
    std::unordered_set<ir::LocalId> mut_alias_temps_;  // 그중 가변 변수와 공유할 수 있는 것
    std::unordered_set<ir::LocalId> lets_;             // let으로 선언한 변수. 저장할 때 복사해 내용을 혼자 가진다
    std::unordered_set<ir::LocalId> movable_;      // 반환식에서 복사 없이 넘길 가변 지역 변수
};

ir::Program ProgramLowerer::run() {
    ir::Program out;
    for (size_t i = 0; i < sources_.size(); ++i) out.files.push_back(sources_.at(i).path());
    out.main_fn = instance(prog_.main_fn, {});
    // 함수를 만들다 보면 새 인스턴스가 생긴다. 목록이 끝날 때까지 만든다
    for (size_t i = 0; i < work_.size(); ++i) {
        auto [fn, args] = work_[i];
        ir::Function f = FnLowerer(*this, prog_.fns[fn], args).run();
        out.fns.push_back(std::move(f));
    }
    return out;
}

}  // namespace

ir::Program lower(const Program& program, const SourceMap& sources, bool check_overflow) {
    return ProgramLowerer(program, sources, check_overflow).run();
}

}  // namespace qy
