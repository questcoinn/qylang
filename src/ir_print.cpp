// IR을 사람이 읽을 수 있는 텍스트로 출력한다 (qylang build --emit-ir).
//
//   fn fib(n#0: int) -> int {
//     t1: bool = n#0 < 2
//     if t1 { ... } else { ... }
//     return t5
//   }
//
// 변수는 이름#번호, 임시 변수는 t번호로 쓴다.

#include <set>

#include "ir.hpp"

namespace qy::ir {

namespace {

const char* bin_op_text(BinOp op) {
    switch (op) {
        case BinOp::Add: return "+";
        case BinOp::Sub: return "-";
        case BinOp::Mul: return "*";
        case BinOp::Div: return "/";
        case BinOp::Mod: return "%";
        case BinOp::Lt: return "<";
        case BinOp::Le: return "<=";
        case BinOp::Gt: return ">";
        case BinOp::Ge: return ">=";
        case BinOp::Eq: return "==";
        case BinOp::Ne: return "!=";
    }
    return "?";
}

std::string quote(const std::string& bytes) {
    std::string out = "\"";
    for (char c : bytes) {
        switch (c) {
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            case '\r': out += "\\r"; break;
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            default: out.push_back(c); break;
        }
    }
    return out + "\"";
}

class Printer {
public:
    explicit Printer(const Program& prog) : prog_(prog) {}

    std::string run() {
        for (const Function& fn : prog_.fns) print_fn(fn);
        return out_;
    }

private:
    void print_fn(const Function& fn) {
        fn_ = &fn;
        out_ += "fn " + fn.name + "(";
        for (int i = 0; i < fn.num_params; ++i) {
            if (i > 0) out_ += ", ";
            out_ += local(i) + ": " + type_name(fn.locals[i].type);
        }
        out_ += ")";
        if (fn.ret != Type::Unit) out_ += " -> " + type_name(fn.ret);
        out_ += " {\n";
        print_block(fn.body, 1);
        out_ += "}\n\n";
    }

    std::string local(LocalId id) const {
        const LocalInfo& info = fn_->locals[id];
        if (info.name.empty()) return "t" + std::to_string(id);
        return info.name + "#" + std::to_string(id);
    }

    std::string value(const Value& v) const {
        if (auto* c = std::get_if<ConstInt>(&v)) return std::to_string(c->value);
        if (auto* c = std::get_if<ConstBool>(&v)) return c->value ? "true" : "false";
        if (auto* c = std::get_if<ConstStr>(&v)) return quote(c->bytes);
        return local(std::get<Local>(v).id);
    }

    std::string args(const std::vector<Value>& vs) const {
        std::string s;
        for (size_t i = 0; i < vs.size(); ++i) s += (i ? ", " : "") + value(vs[i]);
        return s;
    }

    std::string rvalue(const Rvalue& rv) const {
        if (auto* u = std::get_if<Use>(&rv)) return value(u->value);
        if (auto* u = std::get_if<Unary>(&rv)) return (u->op == UnOp::Neg ? "-" : "!") + value(u->operand);
        if (auto* b = std::get_if<Binary>(&rv)) return value(b->lhs) + " " + bin_op_text(b->op) + " " + value(b->rhs);
        const Call& c = std::get<Call>(rv);
        return prog_.fns[c.fn].name + "(" + args(c.args) + ")";
    }

    void line(int depth, const std::string& text) { out_ += std::string(depth * 2, ' ') + text + "\n"; }

    void print_block(const Block& block, int depth) {
        for (const Stmt& s : block) print_stmt(s, depth);
    }

    void print_stmt(const Stmt& stmt, int depth) {
        const auto& k = stmt.kind;
        if (auto* s = std::get_if<Assign>(&k)) {
            // 임시 변수는 처음 대입할 때 타입을 보여 준다
            std::string dst = local(s->dst);
            if (fn_->locals[s->dst].name.empty() && !shown_.count(fn_->name + dst)) {
                shown_.insert(fn_->name + dst);
                dst += ": " + type_name(fn_->locals[s->dst].type);
            }
            line(depth, dst + " = " + rvalue(s->rvalue));
        } else if (auto* s = std::get_if<CallStmt>(&k)) {
            line(depth, prog_.fns[s->fn].name + "(" + args(s->args) + ")");
        } else if (auto* s = std::get_if<Print>(&k)) {
            line(depth, "print_" + type_name(s->type) + " " + value(s->value));
        } else if (auto* s = std::get_if<If>(&k)) {
            line(depth, "if " + value(s->cond) + " {");
            print_block(s->then_block, depth + 1);
            if (!s->else_block.empty()) {
                line(depth, "} else {");
                print_block(s->else_block, depth + 1);
            }
            line(depth, "}");
        } else if (auto* s = std::get_if<Loop>(&k)) {
            line(depth, "loop {");
            print_block(s->body, depth + 1);
            line(depth, "}");
        } else if (std::holds_alternative<Break>(k)) {
            line(depth, "break");
        } else if (std::holds_alternative<Continue>(k)) {
            line(depth, "continue");
        } else if (auto* s = std::get_if<Return>(&k)) {
            line(depth, s->value ? "return " + value(*s->value) : "return");
        } else if (auto* s = std::get_if<Panic>(&k)) {
            line(depth, "panic " + value(s->message));
        } else {
            line(depth, "unreachable");
        }
    }

    const Program& prog_;
    const Function* fn_ = nullptr;
    std::string out_;
    std::set<std::string> shown_;
};

}  // namespace

std::string to_string(const Program& program) { return Printer(program).run(); }

}  // namespace qy::ir
