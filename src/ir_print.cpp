// IR을 텍스트로 출력한다 (--emit-ir). 변수는 이름#번호, 임시 변수는 t번호로 쓴다.

#include <cstdio>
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
        // 같은 함수 인스턴스가 여러 번 나오지 않으므로 이름이 겹치지 않는다
        return out_;
    }

private:
    void print_fn(const Function& fn) {
        fn_ = &fn;
        out_ += "fn " + fn.name + "(";
        for (int i = 0; i < fn.num_params; ++i) {
            if (i > 0) out_ += ", ";
            out_ += local(i) + ": " + (fn.locals[i].is_ref ? "&mut " : "") + type_name(fn.locals[i].type);
        }
        out_ += ")";
        if (fn.ret != Type::Unit) out_ += " => " + type_name(fn.ret);
        // 익명 함수가 환경에서 받는 변수
        if (fn.takes_env) {
            std::string env;
            for (LocalId id : fn.env) env += (env.empty() ? "" : ", ") + local(id);
            out_ += " env[" + env + "]";
        }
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
        if (auto* c = std::get_if<ConstInt>(&v)) {
            if (c->type == Type::Int) return std::to_string(c->value);
            std::string n = c->type.is_signed() ? std::to_string(c->value) : std::to_string(static_cast<uint64_t>(c->value));
            return n + type_name(c->type);  // 200u8
        }
        if (auto* c = std::get_if<ConstFloat>(&v)) {
            char buf[64];
            std::snprintf(buf, sizeof buf, "%.17g", c->value);
            return std::string(buf) + type_name(c->type);  // 1.5f64
        }
        if (auto* c = std::get_if<ConstBool>(&v)) return c->value ? "true" : "false";
        if (auto* c = std::get_if<ConstStr>(&v)) return quote(c->bytes);
        return local(std::get<Local>(v).id);
    }

    std::string args(const std::vector<Value>& vs) const {
        std::string s;
        for (size_t i = 0; i < vs.size(); ++i) s += (i ? ", " : "") + value(vs[i]);
        return s;
    }

    // a.x[i] 형태. 필드는 이름으로 보여 준다
    std::string place(const Place& p) const {
        std::string s = local(p.base);
        Type t = fn_->locals[p.base].type;
        TypeTable& tt = type_table();
        for (const Proj& proj : p.projs) {
            if (auto* f = std::get_if<ProjField>(&proj)) {
                s += "." + tt.sdef(t).fields[f->index].name;
                t = tt.field_type(t, f->index);
            } else if (auto* v = std::get_if<ProjVariant>(&proj)) {
                s += "." + tt.edef(t).variants[v->variant].name + "." + std::to_string(v->index);
                t = tt.payload_types(t, v->variant)[v->index];
            } else {
                s += "[" + value(std::get<ProjIndex>(proj).index) + "]";
                t = tt.elem(t);
            }
        }
        return s;
    }

    std::string rvalue(const Rvalue& rv) const {
        if (auto* u = std::get_if<Use>(&rv)) return value(u->value);
        if (auto* r = std::get_if<Read>(&rv)) return place(r->place);
        if (auto* c = std::get_if<Copy>(&rv)) return "copy " + value(c->value);
        // (검사): -g 빌드에서 오버플로하면 패닉하는 연산
        if (auto* u = std::get_if<Unary>(&rv)) {
            return (u->op == UnOp::Neg ? "-" : "!") + value(u->operand) + (u->checked ? " (checked)" : "");
        }
        if (auto* b = std::get_if<Binary>(&rv)) {
            return value(b->lhs) + " " + bin_op_text(b->op) + " " + value(b->rhs) + (b->checked ? " (checked)" : "");
        }
        auto call_args = [&](const std::vector<Arg>& args) {
            std::string a;
            for (const Arg& arg : args) {
                if (!a.empty()) a += ", ";
                auto* p = std::get_if<Place>(&arg);
                a += p ? "&mut " + place(*p) : value(std::get<Value>(arg));
            }
            return "(" + a + ")";
        };
        if (auto* c = std::get_if<Call>(&rv)) return prog_.fns[c->fn].name + call_args(c->args);
        // 함수 값: fn 이름, 환경이 있으면 fn 이름[값, ...]. 함수 값 호출: (값)(인자)
        if (auto* f = std::get_if<FnValue>(&rv)) {
            return "fn " + prog_.fns[f->fn].name + (prog_.fns[f->fn].takes_env ? "[" + args(f->env) + "]" : "");
        }
        if (auto* c = std::get_if<CallValue>(&rv)) return "(" + value(c->callee) + ")" + call_args(c->args);
        if (auto* in = std::get_if<Intrinsic>(&rv)) {
            std::string a = args(in->args);
            if (in->target) a = "&mut " + place(*in->target) + (a.empty() ? "" : ", " + a);
            return std::string("@") + builtin_name(in->op) + "(" + a + ")";
        }
        if (auto* lit = std::get_if<StructLit>(&rv)) return type_name(lit->type) + " { " + args(lit->fields) + " }";
        if (auto* lit = std::get_if<ArrayLit>(&rv)) return "[" + args(lit->elems) + "]";
        if (auto* lit = std::get_if<EnumLit>(&rv)) {
            std::string s = type_name(lit->type) + "." + type_table().edef(lit->type).variants[lit->variant].name;
            return lit->args.empty() ? s : s + "(" + args(lit->args) + ")";
        }
        if (auto* tag = std::get_if<Tag>(&rv)) return "tag " + place(tag->place);
        const ArrayFill& fill = std::get<ArrayFill>(rv);
        return "[" + value(fill.elem) + "; " + value(fill.count) + "]";
    }

    static const char* builtin_name(Builtin b) {
        switch (b) {
            case Builtin::None: return "none";
            case Builtin::Print: return "print";
            case Builtin::Panic: return "panic";
            case Builtin::Args: return "args";
            case Builtin::ReadFile: return "read_file";
            case Builtin::WriteFile: return "write_file";
            case Builtin::Eprint: return "eprint";
            case Builtin::Exit: return "exit";
            case Builtin::ReadStdin: return "read_stdin";
            case Builtin::ReadLine: return "read_line";
            case Builtin::StdinEof: return "stdin_eof";
            case Builtin::IoError: return "io_error";
            case Builtin::StrToInt: return "str_to_int";
            case Builtin::StrParseOk: return "str_parse_ok";
            case Builtin::StrParseValue: return "str_parse_value";
            case Builtin::HashInt: return "hash_int";
            case Builtin::HashStr: return "hash_str";
            case Builtin::HashBool: return "hash_bool";
            case Builtin::ArrLen: return "arr_len";
            case Builtin::ArrPush: return "arr_push";
            case Builtin::ArrPop: return "arr_pop";
            case Builtin::StrLen: return "str_len";
            case Builtin::StrByteAt: return "str_byte_at";
            case Builtin::StrSlice: return "str_slice";
            case Builtin::StrSplit: return "str_split";
            case Builtin::StrSplitWs: return "str_split_whitespace";
            case Builtin::StrLines: return "str_lines";
            case Builtin::StrIterChars: return "str_iter_chars";
            case Builtin::StrTrim: return "str_trim";
            case Builtin::StrJoin: return "str_join";
            case Builtin::StrContains: return "str_contains";
            case Builtin::StrStartsWith: return "str_starts_with";
            case Builtin::IntToStr: return "int_to_str";
            case Builtin::U64ToStr: return "u64_to_str";
            case Builtin::FloatToStr: return "float_to_str";
            case Builtin::IntConv: return "int_conv";
            case Builtin::WrapAdd: return "wrapping_add";
            case Builtin::WrapSub: return "wrapping_sub";
            case Builtin::WrapMul: return "wrapping_mul";
            case Builtin::BoolToStr: return "bool_to_str";
        }
        return "?";
    }

    void line(int depth, const std::string& text) { out_ += std::string(depth * 2, ' ') + text + "\n"; }

    void print_block(const Block& block, int depth) {
        for (const Stmt& s : block) print_stmt(s, depth);
    }

    void print_stmt(const Stmt& stmt, int depth) {
        const auto& k = stmt.kind;
        if (auto* s = std::get_if<Assign>(&k)) {
            // 임시 변수는 처음 대입할 때 타입을 보여 준다
            std::string dst = place(s->dst);
            const LocalInfo& base = fn_->locals[s->dst.base];
            if (s->dst.projs.empty() && base.name.empty() && !shown_.count(fn_->name + dst)) {
                shown_.insert(fn_->name + dst);
                dst += ": " + type_name(base.type);
            }
            line(depth, dst + " = " + rvalue(s->rvalue));
        } else if (auto* s = std::get_if<Eval>(&k)) {
            line(depth, rvalue(s->rvalue));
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
            line(depth, std::string(s->at_caller ? "panic_at_caller " : "panic ") + value(s->message));
        } else if (std::holds_alternative<SetCaller>(k)) {
            line(depth, "set_caller");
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
