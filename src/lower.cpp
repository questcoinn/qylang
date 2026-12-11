// AST → IR 변환.
//
// lower_expr()는 식의 값을 담은 ir::Value를 돌려준다. 값이 없으면 nullopt인데, 이유는 둘 중 하나다.
//   - 식의 타입이 () (반환값 없는 함수 호출, else 없는 if 등)
//   - 식의 타입이 Never (실행이 return/break/continue로 빠져나갔다)
// 값이 필요한 자리에서 nullopt를 받으면 빠져나간 경우뿐이므로(sema가 ()를 막는다),
// 이후 코드는 실행되지 않는다. 그때는 더 만들지 않고 nullopt를 그대로 돌려준다.

#include "lower.hpp"

#include <functional>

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

class FnLowerer {
public:
    FnLowerer(const Program& prog, const SourceFile& src, const FnDecl& fn) : prog_(prog), src_(src), fn_(fn) {}

    ir::Function run() {
        out_.name = fn_.name;
        out_.ret = fn_.ret_type;
        out_.num_params = static_cast<int>(fn_.params.size());
        for (const LocalInfo& local : fn_.locals) {
            out_.locals.push_back(ir::LocalInfo{local.name, local.type, local.is_param});
        }

        cur_ = &out_.body;
        std::optional<ir::Value> value = lower_block(fn_.body);
        if (fn_.body.type == Type::Never) {
            // 모든 경로가 이미 return했다. C 컴파일러에 이를 알려 경고를 막는다.
            if (fn_.ret_type != Type::Unit) emit(ir::Unreachable{});
        } else if (fn_.ret_type != Type::Unit) {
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

    bool is_mutable_var(ir::LocalId id) const {
        return id < static_cast<ir::LocalId>(fn_.locals.size()) && fn_.locals[id].is_mut;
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
        std::optional<ir::Value> init = lower_expr(*s.init);
        if (init) emit(ir::Assign{s.local, ir::Use{*init}});
    }

    void lower(const AssignStmt& s) {
        std::optional<ir::Value> value = lower_expr(*s.value);
        if (!value) return;
        ir::LocalId dst = std::get<NameExpr>(s.target->kind).local;
        if (s.op) {
            emit(ir::Assign{dst, ir::Binary{to_ir(*s.op), ir::Local{dst}, *value, loc(s.op_span)}});
        } else {
            emit(ir::Assign{dst, ir::Use{*value}});
        }
    }

    void lower(const ReturnStmt& s) {
        if (!s.value) {
            emit(ir::Return{std::nullopt});
            return;
        }
        std::optional<ir::Value> value = lower_expr(*s.value);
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
            if (!always_true) {
                ir::If check{*cond, {}, {}};
                check.else_block.push_back(ir::Stmt{ir::Break{}});
                emit(std::move(check));
            }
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

        ir::LocalId t = new_temp(e.type);
        ir::UnOp op = u.op == UnaryOp::Neg ? ir::UnOp::Neg : ir::UnOp::Not;
        emit(ir::Assign{t, ir::Unary{op, *operand}});
        return ir::Local{t};
    }

    std::optional<ir::Value> lower(const Expr& e, const BinaryExpr& b) {
        if (b.op == BinaryOp::And || b.op == BinaryOp::Or) return lower_short_circuit(b);

        auto operands = lower_operands({b.lhs.get(), b.rhs.get()});
        if (!operands) return std::nullopt;
        ir::LocalId t = new_temp(e.type);
        emit(ir::Assign{t, ir::Binary{to_ir(b.op), (*operands)[0], (*operands)[1], loc(b.op_span)}});
        return ir::Local{t};
    }

    // a && b  →  t = a; if t { t = b }
    // a || b  →  t = a; if t { } else { t = b }
    std::optional<ir::Value> lower_short_circuit(const BinaryExpr& b) {
        std::optional<ir::Value> lhs = lower_expr(*b.lhs);
        if (!lhs) return std::nullopt;
        ir::LocalId t = new_temp(Type::Bool);
        emit(ir::Assign{t, ir::Use{*lhs}});

        ir::Block rhs_block;
        with_block(rhs_block, [&] {
            std::optional<ir::Value> rhs = lower_expr(*b.rhs);
            if (rhs) emit(ir::Assign{t, ir::Use{*rhs}});
        });

        ir::If branch{ir::Local{t}, {}, {}};
        (b.op == BinaryOp::And ? branch.then_block : branch.else_block) = std::move(rhs_block);
        emit(std::move(branch));
        return ir::Local{t};
    }

    std::optional<ir::Value> lower(const Expr& e, const CallExpr& call) {
        std::vector<const Expr*> arg_exprs;
        for (const ExprPtr& arg : call.args) arg_exprs.push_back(arg.get());
        auto args = lower_operands(arg_exprs);
        if (!args) return std::nullopt;

        if (call.fn == kPrintFn) {
            emit(ir::Print{(*args)[0], call.args[0]->type});
            return std::nullopt;
        }
        if (call.fn == kPanicFn) {
            emit(ir::Panic{(*args)[0], loc(e.span)});
            return std::nullopt;  // 타입이 !이므로 이후 코드는 만들지 않는다
        }
        if (prog_.fns[call.fn].ret_type == Type::Unit) {
            emit(ir::CallStmt{call.fn, std::move(*args)});
            return std::nullopt;
        }
        ir::LocalId t = new_temp(e.type);
        emit(ir::Assign{t, ir::Call{call.fn, std::move(*args)}});
        return ir::Local{t};
    }

    // if c { a } else { b }  →  t = <c>; if t { ...; r = a } else { ...; r = b }
    std::optional<ir::Value> lower(const Expr& e, const IfExpr& ife) {
        std::optional<ir::Value> cond = lower_expr(*ife.cond);
        if (!cond) return std::nullopt;

        std::optional<ir::LocalId> result;
        if (is_value_type(e.type)) result = new_temp(e.type);

        ir::If branch{*cond, {}, {}};
        with_block(branch.then_block, [&] {
            std::optional<ir::Value> v = lower_block(ife.then_block);
            if (result && v) emit(ir::Assign{*result, ir::Use{*v}});
        });
        if (ife.else_expr) {
            with_block(branch.else_block, [&] {
                std::optional<ir::Value> v = lower_expr(*ife.else_expr);
                if (result && v) emit(ir::Assign{*result, ir::Use{*v}});
            });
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
            cur_->insert(cur_->begin() + static_cast<std::ptrdiff_t>(ends[k]),
                         ir::Stmt{ir::Assign{copy, ir::Use{*local}}});
            values[k] = ir::Local{copy};
        }
        return values;
    }

    const Program& prog_;
    const SourceFile& src_;
    const FnDecl& fn_;
    ir::Function out_;
    ir::Block* cur_ = nullptr;
};

}  // namespace

ir::Program lower(const Program& program, const SourceFile& src) {
    ir::Program out;
    out.source_path = src.path();
    for (const FnDecl& fn : program.fns) out.fns.push_back(FnLowerer(program, src, fn).run());
    return out;
}

}  // namespace qy
