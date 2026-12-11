// IR → C 코드.
//
// 이름 규칙:
//   qylang 함수 main   → qy_main (런타임의 C main()이 부른다)
//   qylang 함수 foo    → qyf_foo
//   매개변수 n          → p_n
//   변수 x (번호 3)     → v3_x      (섀도잉된 같은 이름도 번호로 구분된다)
//   임시 변수 (번호 7)   → t7
//
// 지역 변수는 모두 함수 맨 앞에서 0으로 초기화해 선언한다. IR의 변수 번호가 함수 안에서
// 유일하므로 C의 블록 범위를 신경 쓸 필요가 없다.

#include "codegen_c.hpp"

#include <cstdio>

namespace qy {

namespace {

// C 문자열 리터럴 안에 넣을 수 있게 이스케이프한다
std::string c_string_literal(std::string_view s) {
    std::string out = "\"";
    for (char c : s) {
        auto u = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out.push_back('\\');
            out.push_back(c);
        } else if (u < 0x20 || u == 0x7F) {
            char buf[8];
            std::snprintf(buf, sizeof buf, "\\%03o", u);  // 8진수는 최대 3자리라 뒤 문자와 섞이지 않는다
            out += buf;
        } else {
            out.push_back(c);
        }
    }
    out.push_back('"');
    return out;
}

const char* c_type(Type t) {
    switch (t) {
        case Type::Int: return "int64_t";
        case Type::Bool: return "bool";
        case Type::Str: return "qy_str";
        default: return "void";
    }
}

const char* c_zero(Type t) {
    switch (t) {
        case Type::Int: return "0";
        case Type::Bool: return "false";
        case Type::Str: return "{0}";
        default: return "0";
    }
}

class CGen {
public:
    explicit CGen(const ir::Program& prog) : prog_(prog) {}

    std::string run() {
        out_ += "// qylang이 생성한 코드. 원본: " + prog_.source_path + "\n";
        out_ += "#include \"qy_runtime.h\"\n\n";
        out_ += "static const char qy_src[] = " + c_string_literal(prog_.source_path) + ";\n\n";

        for (const ir::Function& fn : prog_.fns) {
            if (fn.name != "main") out_ += signature(fn) + ";\n";
        }
        for (const ir::Function& fn : prog_.fns) emit_fn(fn);
        return out_;
    }

private:
    static std::string fn_name(const std::string& name) { return name == "main" ? "qy_main" : "qyf_" + name; }

    std::string local(const ir::Function& fn, ir::LocalId id) const {
        const ir::LocalInfo& info = fn.locals[id];
        if (info.is_param) return "p_" + info.name;
        if (info.name.empty()) return "t" + std::to_string(id);
        return "v" + std::to_string(id) + "_" + info.name;
    }

    std::string signature(const ir::Function& fn) const {
        std::string s = fn.name == "main" ? "" : "static ";
        s += std::string(c_type(fn.ret)) + " " + fn_name(fn.name) + "(";
        if (fn.num_params == 0) s += "void";
        for (int i = 0; i < fn.num_params; ++i) {
            if (i > 0) s += ", ";
            s += std::string(c_type(fn.locals[i].type)) + " " + local(fn, i);
        }
        return s + ")";
    }

    void emit_fn(const ir::Function& fn) {
        fn_ = &fn;
        out_ += "\n" + signature(fn) + " {\n";
        // 쓰지 않는 매개변수는 qylang이 이미 경고했으므로 C 컴파일러 경고는 끈다
        for (int i = 0; i < fn.num_params; ++i) {
            out_ += "    (void)" + local(fn, static_cast<ir::LocalId>(i)) + ";\n";
        }
        for (size_t i = fn.num_params; i < fn.locals.size(); ++i) {
            Type t = fn.locals[i].type;
            out_ += "    " + std::string(c_type(t)) + " " + local(fn, static_cast<ir::LocalId>(i)) + " = " +
                    c_zero(t) + ";\n";
        }
        emit_block(fn.body, 1);
        out_ += "}\n";
    }

    std::string value(const ir::Value& v) const {
        if (auto* c = std::get_if<ir::ConstInt>(&v)) {
            // INT64_C(-9223372036854775808)는 양수 리터럴의 부호 반전으로 읽혀 범위를 넘는다
            if (c->value == INT64_MIN) return "INT64_MIN";
            return "INT64_C(" + std::to_string(c->value) + ")";
        }
        if (auto* c = std::get_if<ir::ConstBool>(&v)) return c->value ? "true" : "false";
        if (auto* c = std::get_if<ir::ConstStr>(&v)) {
            return "(qy_str){" + c_string_literal(c->bytes) + ", " + std::to_string(c->bytes.size()) + "}";
        }
        return local(*fn_, std::get<ir::Local>(v).id);
    }

    std::string args(const std::vector<ir::Value>& vs) const {
        std::string s;
        for (size_t i = 0; i < vs.size(); ++i) s += (i ? ", " : "") + value(vs[i]);
        return s;
    }

    std::string loc(ir::SrcLoc l) const {
        return "(qy_loc){qy_src, " + std::to_string(l.line) + ", " + std::to_string(l.col) + "}";
    }

    std::string rvalue(const ir::Rvalue& rv) const {
        if (auto* u = std::get_if<ir::Use>(&rv)) return value(u->value);
        if (auto* u = std::get_if<ir::Unary>(&rv)) {
            return u->op == ir::UnOp::Neg ? "qy_neg(" + value(u->operand) + ")" : "!" + value(u->operand);
        }
        if (auto* c = std::get_if<ir::Call>(&rv)) return fn_name(prog_.fns[c->fn].name) + "(" + args(c->args) + ")";

        const auto& b = std::get<ir::Binary>(rv);
        std::string l = value(b.lhs), r = value(b.rhs);
        switch (b.op) {
            case ir::BinOp::Add: return "qy_add(" + l + ", " + r + ")";
            case ir::BinOp::Sub: return "qy_sub(" + l + ", " + r + ")";
            case ir::BinOp::Mul: return "qy_mul(" + l + ", " + r + ")";
            case ir::BinOp::Div: return "qy_div(" + l + ", " + r + ", " + loc(b.loc) + ")";
            case ir::BinOp::Mod: return "qy_mod(" + l + ", " + r + ", " + loc(b.loc) + ")";
            case ir::BinOp::Lt: return l + " < " + r;
            case ir::BinOp::Le: return l + " <= " + r;
            case ir::BinOp::Gt: return l + " > " + r;
            case ir::BinOp::Ge: return l + " >= " + r;
            case ir::BinOp::Eq: return l + " == " + r;
            case ir::BinOp::Ne: return l + " != " + r;
        }
        return "0";
    }

    void line(int depth, const std::string& text) { out_ += std::string(depth * 4, ' ') + text + "\n"; }

    void emit_block(const ir::Block& block, int depth) {
        for (const ir::Stmt& s : block) emit_stmt(s, depth);
    }

    void emit_stmt(const ir::Stmt& stmt, int depth) {
        const auto& k = stmt.kind;
        if (auto* s = std::get_if<ir::Assign>(&k)) {
            line(depth, local(*fn_, s->dst) + " = " + rvalue(s->rvalue) + ";");
        } else if (auto* s = std::get_if<ir::CallStmt>(&k)) {
            line(depth, fn_name(prog_.fns[s->fn].name) + "(" + args(s->args) + ");");
        } else if (auto* s = std::get_if<ir::Print>(&k)) {
            line(depth, "qy_print_" + type_name(s->type) + "(" + value(s->value) + ");");
        } else if (auto* s = std::get_if<ir::If>(&k)) {
            emit_if(*s, depth);
        } else if (auto* s = std::get_if<ir::Loop>(&k)) {
            line(depth, "for (;;) {");
            emit_block(s->body, depth + 1);
            line(depth, "}");
        } else if (std::holds_alternative<ir::Break>(k)) {
            line(depth, "break;");
        } else if (std::holds_alternative<ir::Continue>(k)) {
            line(depth, "continue;");
        } else if (auto* s = std::get_if<ir::Return>(&k)) {
            line(depth, s->value ? "return " + value(*s->value) + ";" : "return;");
        } else if (auto* s = std::get_if<ir::Panic>(&k)) {
            line(depth, "qy_panic_str(" + loc(s->loc) + ", " + value(s->message) + ");");
        } else {
            line(depth, "__builtin_unreachable();");
        }
    }

    void emit_if(const ir::If& s, int depth) {
        std::string cond = value(s.cond);
        if (s.then_block.empty() && !s.else_block.empty()) {
            // if c {} else { X }  →  if (!c) { X }
            line(depth, "if (!" + cond + ") {");
            emit_block(s.else_block, depth + 1);
            line(depth, "}");
            return;
        }
        line(depth, "if (" + cond + ") {");
        emit_block(s.then_block, depth + 1);
        if (!s.else_block.empty()) {
            line(depth, "} else {");
            emit_block(s.else_block, depth + 1);
        }
        line(depth, "}");
    }

    const ir::Program& prog_;
    const ir::Function* fn_ = nullptr;
    std::string out_;
};

}  // namespace

std::string generate_c(const ir::Program& program) { return CGen(program).run(); }

}  // namespace qy
