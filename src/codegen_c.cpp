// IR → C 코드.
//
// 이름 규칙:
//   qylang 함수 main          → qy_main (런타임의 C main()이 부른다)
//   qylang 함수 foo           → qyf_foo
//   메서드 Point.dist2 (번호 3) → qym3_Point_dist2  (번호를 넣어 이름이 겹치지 않게 한다)
//   구조체 Point              → qys_Point, 필드 x → f_x
//   매개변수 n                 → p_n  (mut self는 포인터 p_self로 받고 (*p_self)로 쓴다)
//   변수 x (번호 3)            → v3_x      (섀도잉된 같은 이름도 번호로 구분된다)
//   임시 변수 (번호 7)          → t7
//
// 배열은 모두 런타임의 qy_arr {data, len, cap}이다. 원소에 접근할 때 원소 타입으로 캐스팅한다.
// 배열이 든 타입마다 깊은 복사 함수(qy_copy_a번호, qy_copy_s번호)를 만든다.
//
// 지역 변수는 모두 함수 맨 앞에서 0으로 초기화해 선언한다. IR의 변수 번호가 함수 안에서
// 유일하므로 C의 블록 범위를 신경 쓸 필요가 없다. 쓰지 않는 변수는 qylang이 이미 경고하므로
// QY_UNUSED를 붙여 C 컴파일러 경고를 끈다.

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

std::string c_type(Type t) {
    switch (t.kind) {
        case Type::Kind::Int: return "int64_t";
        case Type::Kind::Bool: return "bool";
        case Type::Kind::Str: return "qy_str";
        case Type::Kind::Struct: return "qys_" + type_table().def(t).name;
        case Type::Kind::Array: return "qy_arr";
        default: return "void";
    }
}

const char* c_zero(Type t) {
    if (t == Type::Int) return "0";
    if (t == Type::Bool) return "false";
    return "{0}";
}

// 깊은 복사 함수 이름
std::string copy_fn(Type t) {
    return t.is_array() ? "qy_copy_a" + std::to_string(t.id) : "qy_copy_s" + std::to_string(t.id);
}

class CGen {
public:
    explicit CGen(const ir::Program& prog) : prog_(prog), tt_(type_table()) {}

    std::string run() {
        out_ += "// qylang이 생성한 코드. 원본: " + prog_.source_path + "\n";
        out_ += "#include \"qy_runtime.h\"\n\n";
        out_ += "static const char qy_src[] QY_UNUSED = " + c_string_literal(prog_.source_path) + ";\n";

        emit_structs();
        emit_copy_fns();

        out_ += "\n";
        for (size_t i = 0; i < prog_.fns.size(); ++i) {
            if (prog_.fns[i].name != "main") out_ += signature(i) + ";\n";
        }
        for (size_t i = 0; i < prog_.fns.size(); ++i) emit_fn(i);
        return out_;
    }

private:
    // ---- 타입 정의 ----

    // 구조체가 다른 구조체를 값으로 담으면 그 구조체를 먼저 정의해야 한다
    void emit_structs() {
        if (tt_.structs.empty()) return;
        out_ += "\n";
        for (const StructDef& def : tt_.structs) out_ += "typedef struct qys_" + def.name + " qys_" + def.name + ";\n";
        std::vector<bool> done(tt_.structs.size(), false);
        for (size_t i = 0; i < tt_.structs.size(); ++i) emit_struct(static_cast<int>(i), done);
    }

    void emit_struct(int id, std::vector<bool>& done) {
        if (done[id]) return;
        done[id] = true;
        const StructDef& def = tt_.structs[id];
        for (const FieldDef& f : def.fields) {
            if (f.type.is_struct()) emit_struct(f.type.id, done);
        }
        out_ += "struct qys_" + def.name + " {\n";
        for (const FieldDef& f : def.fields) out_ += "    " + c_type(f.type) + " f_" + f.name + ";\n";
        if (def.fields.empty()) out_ += "    char unused_;  // C는 빈 구조체를 허용하지 않는다\n";
        out_ += "};\n";
    }

    // 배열이 든 타입마다 깊은 복사 함수를 만든다. 서로 부를 수 있으므로 선언을 먼저 모두 쓴다.
    void emit_copy_fns() {
        std::vector<Type> types;
        for (size_t i = 0; i < tt_.array_count(); ++i) types.push_back(tt_.array_at(i));
        for (size_t i = 0; i < tt_.structs.size(); ++i) {
            Type s = Type::struct_type(static_cast<int32_t>(i));
            if (tt_.contains_array(s)) types.push_back(s);
        }
        if (types.empty()) return;

        out_ += "\n";
        for (Type t : types) out_ += "static inline QY_UNUSED " + c_type(t) + " " + copy_fn(t) + "(" + c_type(t) + " v);\n";
        for (Type t : types) {
            out_ += "static inline " + c_type(t) + " " + copy_fn(t) + "(" + c_type(t) + " v) {\n";
            if (t.is_array()) {
                Type elem = tt_.elem(t);
                std::string et = c_type(elem);
                out_ += "    qy_arr r = qy_arr_copy(v, sizeof(" + et + "));\n";
                if (tt_.contains_array(elem)) {
                    out_ += "    for (int64_t i = 0; i < r.len; i++) ((" + et + " *)r.data)[i] = " + copy_fn(elem) +
                            "(((" + et + " *)r.data)[i]);\n";
                }
                out_ += "    return r;\n";
            } else {
                for (const FieldDef& f : tt_.def(t).fields) {
                    if (tt_.contains_array(f.type)) out_ += "    v.f_" + f.name + " = " + copy_fn(f.type) + "(v.f_" + f.name + ");\n";
                }
                out_ += "    return v;\n";
            }
            out_ += "}\n";
        }
    }

    // ---- 함수 ----

    std::string fn_name(size_t index) const {
        const std::string& name = prog_.fns[index].name;
        if (name == "main") return "qy_main";
        auto dot = name.find('.');
        if (dot == std::string::npos) return "qyf_" + name;
        return "qym" + std::to_string(index) + "_" + name.substr(0, dot) + "_" + name.substr(dot + 1);
    }

    std::string local(const ir::Function& fn, ir::LocalId id) const {
        const ir::LocalInfo& info = fn.locals[id];
        if (info.is_ref) return "(*p_" + info.name + ")";
        if (info.is_param) return "p_" + info.name;
        if (info.name.empty()) return "t" + std::to_string(id);
        return "v" + std::to_string(id) + "_" + info.name;
    }

    std::string signature(size_t index) const {
        const ir::Function& fn = prog_.fns[index];
        std::string s = fn.name == "main" ? "" : "static ";
        s += c_type(fn.ret) + " " + fn_name(index) + "(";
        if (fn.num_params == 0) s += "void";
        for (int i = 0; i < fn.num_params; ++i) {
            if (i > 0) s += ", ";
            const ir::LocalInfo& p = fn.locals[i];
            s += c_type(p.type) + (p.is_ref ? " *p_" : " p_") + p.name;
        }
        return s + ")";
    }

    void emit_fn(size_t index) {
        const ir::Function& fn = prog_.fns[index];
        fn_ = &fn;
        out_ += "\n" + signature(index) + " {\n";
        // 쓰지 않는 매개변수는 qylang이 이미 경고했으므로 C 컴파일러 경고는 끈다
        for (int i = 0; i < fn.num_params; ++i) out_ += "    (void)p_" + fn.locals[i].name + ";\n";
        for (size_t i = fn.num_params; i < fn.locals.size(); ++i) {
            Type t = fn.locals[i].type;
            out_ += "    " + c_type(t) + " " + local(fn, static_cast<ir::LocalId>(i)) + " QY_UNUSED = " + c_zero(t) + ";\n";
        }
        emit_block(fn.body, 1);
        out_ += "}\n";
    }

    // ---- 값과 위치 ----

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

    // 저장 위치를 C lvalue로 쓴다. 원소는 qy_arr_at()이 범위를 검사하고 주소를 돌려준다.
    std::string place(const ir::Place& p) const {
        std::string s = local(*fn_, p.base);
        Type t = fn_->locals[p.base].type;
        for (const ir::Proj& proj : p.projs) {
            if (auto* f = std::get_if<ir::ProjField>(&proj)) {
                const FieldDef& fd = tt_.def(t).fields[f->index];
                s = "(" + s + ").f_" + fd.name;
                t = fd.type;
            } else {
                const auto& ix = std::get<ir::ProjIndex>(proj);
                Type elem = tt_.elem(t);
                std::string et = c_type(elem);
                s = "(*(" + et + " *)qy_arr_at(&(" + s + "), " + value(ix.index) + ", sizeof(" + et + "), " +
                    loc(ix.loc) + "))";
                t = elem;
            }
        }
        return s;
    }

    // ---- 계산 ----

    std::string rvalue(const ir::Rvalue& rv) const {
        if (auto* u = std::get_if<ir::Use>(&rv)) return value(u->value);
        if (auto* r = std::get_if<ir::Read>(&rv)) return place(r->place);
        if (auto* c = std::get_if<ir::Copy>(&rv)) return copy_fn(c->type) + "(" + value(c->value) + ")";
        if (auto* u = std::get_if<ir::Unary>(&rv)) {
            return u->op == ir::UnOp::Neg ? "qy_neg(" + value(u->operand) + ")" : "!" + value(u->operand);
        }
        if (auto* b = std::get_if<ir::Binary>(&rv)) return binary(*b);
        if (auto* c = std::get_if<ir::Call>(&rv)) {
            std::string a = args(c->args);
            if (c->self_ref) a = "&(" + place(*c->self_ref) + ")" + (a.empty() ? "" : ", " + a);
            return fn_name(c->fn) + "(" + a + ")";
        }
        if (auto* in = std::get_if<ir::Intrinsic>(&rv)) return intrinsic(*in);
        if (auto* lit = std::get_if<ir::StructLit>(&rv)) {
            return "(" + c_type(lit->type) + "){" + (lit->fields.empty() ? "0" : args(lit->fields)) + "}";
        }
        if (auto* lit = std::get_if<ir::ArrayLit>(&rv)) {
            if (lit->elems.empty()) return "(qy_arr){0}";
            std::string et = c_type(tt_.elem(lit->type));
            return "qy_arr_from(" + std::to_string(lit->elems.size()) + ", sizeof(" + et + "), (" + et + "[]){" +
                   args(lit->elems) + "})";
        }
        const auto& fill = std::get<ir::ArrayFill>(rv);
        std::string et = c_type(tt_.elem(fill.type));
        // (E[]){v}: 원소 하나짜리 배열 리터럴. 원소가 구조체나 배열이어도 v로 초기화할 수 있다
        return "qy_arr_fill(" + value(fill.count) + ", sizeof(" + et + "), (" + et + "[]){" + value(fill.elem) +
               "}, " + loc(fill.loc) + ")";
    }

    std::string binary(const ir::Binary& b) const {
        std::string l = value(b.lhs), r = value(b.rhs);
        if (b.operand_type == Type::Str) {
            switch (b.op) {
                case ir::BinOp::Add: return "qy_str_concat(" + l + ", " + r + ")";
                case ir::BinOp::Eq: return "qy_str_eq(" + l + ", " + r + ")";
                case ir::BinOp::Ne: return "!qy_str_eq(" + l + ", " + r + ")";
                case ir::BinOp::Lt: return "qy_str_cmp(" + l + ", " + r + ") < 0";
                case ir::BinOp::Le: return "qy_str_cmp(" + l + ", " + r + ") <= 0";
                case ir::BinOp::Gt: return "qy_str_cmp(" + l + ", " + r + ") > 0";
                case ir::BinOp::Ge: return "qy_str_cmp(" + l + ", " + r + ") >= 0";
                default: break;
            }
        }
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

    std::string intrinsic(const ir::Intrinsic& in) const {
        auto arg = [&](size_t i) { return value(in.args[i]); };
        std::string l = loc(in.loc);
        std::string et = in.elem == Type::Error ? "" : c_type(in.elem);
        switch (in.op) {
            case Builtin::ArrLen: return "(" + arg(0) + ").len";
            case Builtin::ArrPush:
                return "*(" + et + " *)qy_arr_push(&(" + place(*in.target) + "), sizeof(" + et + ")) = " + arg(0);
            case Builtin::ArrPop:
                return "*(" + et + " *)qy_arr_pop(&(" + place(*in.target) + "), sizeof(" + et + "), " + l + ")";
            case Builtin::StrLen: return "(" + arg(0) + ").len";
            case Builtin::StrByteAt: return "qy_str_byte_at(" + arg(0) + ", " + arg(1) + ", " + l + ")";
            case Builtin::StrSlice: return "qy_str_slice(" + arg(0) + ", " + arg(1) + ", " + arg(2) + ", " + l + ")";
            case Builtin::StrSplit: return "qy_str_split(" + arg(0) + ", " + arg(1) + ", " + l + ")";
            case Builtin::StrSplitWs: return "qy_str_split_ws(" + arg(0) + ")";
            case Builtin::StrLines: return "qy_str_lines(" + arg(0) + ")";
            case Builtin::StrTrim: return "qy_str_trim(" + arg(0) + ")";
            case Builtin::StrContains: return "qy_str_contains(" + arg(0) + ", " + arg(1) + ")";
            case Builtin::StrStartsWith: return "qy_str_starts_with(" + arg(0) + ", " + arg(1) + ")";
            case Builtin::IntToStr: return "qy_int_to_str(" + arg(0) + ")";
            case Builtin::BoolToStr: return "qy_bool_to_str(" + arg(0) + ")";
            case Builtin::Args: return "qy_args()";
            case Builtin::ReadFile: return "qy_read_file(" + arg(0) + ", " + l + ")";
            case Builtin::WriteFile: return "qy_write_file(" + arg(0) + ", " + arg(1) + ", " + l + ")";
            case Builtin::ReadStdin: return "qy_read_stdin()";
            case Builtin::None:
            case Builtin::Print:
            case Builtin::Panic:
                break;  // lowering이 따로 처리한다
        }
        return "0";
    }

    // ---- 문장 ----

    void line(int depth, const std::string& text) { out_ += std::string(depth * 4, ' ') + text + "\n"; }

    void emit_block(const ir::Block& block, int depth) {
        for (const ir::Stmt& s : block) emit_stmt(s, depth);
    }

    void emit_stmt(const ir::Stmt& stmt, int depth) {
        const auto& k = stmt.kind;
        if (auto* s = std::get_if<ir::Assign>(&k)) {
            std::string dst = place(s->dst);
            line(depth, dst + " = " + rvalue(s->rvalue) + ";");
            // [값; n]: 원소가 배열을 담고 있으면 원소마다 따로 복사해야 서로 공유하지 않는다
            if (auto* fill = std::get_if<ir::ArrayFill>(&s->rvalue)) {
                Type elem = tt_.elem(fill->type);
                if (tt_.contains_array(elem)) {
                    std::string et = c_type(elem);
                    std::string slot = "((" + et + " *)(" + dst + ").data)[k]";
                    line(depth, "for (int64_t k = 1; k < (" + dst + ").len; k++) " + slot + " = " + copy_fn(elem) +
                                    "(" + slot + ");");
                }
            }
        } else if (auto* s = std::get_if<ir::Eval>(&k)) {
            line(depth, rvalue(s->rvalue) + ";");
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
    TypeTable& tt_;
    const ir::Function* fn_ = nullptr;
    std::string out_;
};

}  // namespace

std::string generate_c(const ir::Program& program) { return CGen(program).run(); }

}  // namespace qy
