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
            std::snprintf(buf, sizeof buf, "\\%03o", u);
            out += buf;
        } else {
            out.push_back(c);
        }
    }
    out.push_back('"');
    return out;
}

class CGen {
public:
    CGen(const SourceFile& src, Diagnostics& diag) : src_(src), diag_(diag) {}

    std::string generate(const Program& program) {
        const FnDecl* main_fn = nullptr;
        for (const FnDecl& fn : program.fns) {
            if (fn.name != "main") {
                diag_.error(fn.name_span, "아직 main 이외의 함수는 지원하지 않습니다");
            } else if (main_fn) {
                diag_.error(fn.name_span, "main 함수가 이미 선언되어 있습니다");
            } else {
                main_fn = &fn;
            }
        }
        if (!main_fn) {
            diag_.error("main 함수가 없습니다");
            return {};
        }

        out_ += "// qylang이 생성한 코드. 원본: " + src_.path() + "\n";
        out_ += "#include \"qy_runtime.h\"\n\n";
        out_ += "static const char qy_src[] = " + c_string_literal(src_.path()) + ";\n\n";
        out_ += "void qy_main(void) {\n";
        for (const Stmt& stmt : main_fn->body) gen_stmt(stmt);
        out_ += "}\n";
        return out_;
    }

private:
    void gen_stmt(const Stmt& stmt) {
        const Expr& expr = *std::get<ExprStmt>(stmt.kind).expr;
        if (const auto* call = std::get_if<CallExpr>(&expr.kind)) {
            gen_call_stmt(expr, *call);
        } else {
            out_ += "    (void)" + gen_expr(expr) + ";\n";
        }
    }

    void gen_call_stmt(const Expr& expr, const CallExpr& call) {
        const auto* name = std::get_if<NameExpr>(&call.callee->kind);
        if (!name) {
            diag_.error(call.callee->span, "호출할 수 없는 식입니다");
            return;
        }
        if (name->name != "print") {
            diag_.error(call.callee->span, "알 수 없는 함수 '" + name->name + "'");
            return;
        }
        if (call.args.size() != 1) {
            diag_.error(expr.span,
                        "print는 인자를 1개 받습니다 (현재 " + std::to_string(call.args.size()) + "개)");
            return;
        }
        out_ += "    qy_print_int(" + gen_expr(*call.args[0]) + ");\n";
    }

    // 소스 위치를 런타임 패닉 메시지용 C 값으로 만든다
    std::string loc(Span span) const {
        auto [line, col] = src_.line_col(span.start);
        return "(qy_loc){qy_src, " + std::to_string(line) + ", " + std::to_string(col) + "}";
    }

    std::string gen_expr(const Expr& expr) {
        return std::visit([&](const auto& node) { return gen(expr, node); }, expr.kind);
    }

    std::string gen(const Expr&, const IntLit& lit) {
        return "INT64_C(" + std::to_string(lit.value) + ")";
    }

    std::string gen(const Expr& expr, const NameExpr& name) {
        diag_.error(expr.span, "알 수 없는 이름 '" + name.name + "'");
        return "0";
    }

    std::string gen(const Expr&, const UnaryExpr& unary) {
        switch (unary.op) {
            case UnaryOp::Neg: return "qy_neg(" + gen_expr(*unary.operand) + ")";
        }
        return "0";
    }

    std::string gen(const Expr&, const BinaryExpr& bin) {
        std::string lhs = gen_expr(*bin.lhs);
        std::string rhs = gen_expr(*bin.rhs);
        switch (bin.op) {
            case BinaryOp::Add: return "qy_add(" + lhs + ", " + rhs + ")";
            case BinaryOp::Sub: return "qy_sub(" + lhs + ", " + rhs + ")";
            case BinaryOp::Mul: return "qy_mul(" + lhs + ", " + rhs + ")";
            case BinaryOp::Div: return "qy_div(" + lhs + ", " + rhs + ", " + loc(bin.op_span) + ")";
            case BinaryOp::Mod: return "qy_mod(" + lhs + ", " + rhs + ", " + loc(bin.op_span) + ")";
        }
        return "0";
    }

    std::string gen(const Expr& expr, const CallExpr& call) {
        const auto* name = std::get_if<NameExpr>(&call.callee->kind);
        if (name && name->name == "print") {
            diag_.error(expr.span, "print는 값을 돌려주지 않으므로 식 안에서 쓸 수 없습니다");
        } else if (name) {
            diag_.error(call.callee->span, "알 수 없는 함수 '" + name->name + "'");
        } else {
            diag_.error(call.callee->span, "호출할 수 없는 식입니다");
        }
        return "0";
    }

    const SourceFile& src_;
    Diagnostics& diag_;
    std::string out_;
};

}  // namespace

std::string generate_c(const Program& program, const SourceFile& src, Diagnostics& diag) {
    return CGen(src, diag).generate(program);
}

}  // namespace qy
