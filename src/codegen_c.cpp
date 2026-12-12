// IR → C 코드. 이름 규칙과 생성 규칙 (docs/internals/pipeline.md#c-코드-생성)

#include "codegen_c.hpp"

#include <cmath>
#include <cstdio>
#include <cstdio>
#include <functional>
#include <map>
#include <set>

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

// C 이름에 쓸 수 있는 글자만 남긴다
std::string ident(const std::string& s) {
    std::string out;
    for (char c : s) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        if (ok) {
            out.push_back(c);
        } else if (!out.empty() && out.back() != '_') {
            out.push_back('_');
        }
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out;
}

std::string c_type(Type t) {
    TypeTable& tt = type_table();
    switch (t.kind) {
        case Type::Kind::Int: return "int64_t";
        case Type::Kind::I8: return "int8_t";
        case Type::Kind::I16: return "int16_t";
        case Type::Kind::I32: return "int32_t";
        case Type::Kind::U8: return "uint8_t";
        case Type::Kind::U16: return "uint16_t";
        case Type::Kind::U32: return "uint32_t";
        case Type::Kind::U64: return "uint64_t";
        case Type::Kind::F32: return "float";
        case Type::Kind::F64: return "double";
        case Type::Kind::Bool: return "bool";
        case Type::Kind::Str: return "qy_str";
        case Type::Kind::Unit: return "uint8_t";
        case Type::Kind::Struct: return "qys" + std::to_string(t.id) + "_" + tt.sdef(t).name;
        case Type::Kind::Enum: return "qye" + std::to_string(t.id) + "_" + tt.edef(t).name;
        case Type::Kind::Array: return "qy_arr";
        default: return "void";
    }
}

const char* c_zero(Type t) {
    if (t.is_integer() || t.is_float() || t == Type::Unit) return "0";
    if (t == Type::Bool) return "false";
    return "{0}";
}

// 타입마다 다른 도우미 함수 이름에 붙일 이름
std::string type_key(Type t) {
    switch (t.kind) {
        case Type::Kind::Array: return "a" + std::to_string(t.id);
        case Type::Kind::Struct: return "s" + std::to_string(t.id);
        case Type::Kind::Enum: return "e" + std::to_string(t.id);
        default: return "x";
    }
}

std::string copy_fn(Type t) { return "qy_copy_" + type_key(t); }

// 오버플로를 검사하는 런타임 함수의 이름 끝 (qy_add_i8 등). int는 i64다
std::string int_suffix(Type t) { return t == Type::Int ? "i64" : type_name(t); }
std::string eq_fn(Type t) { return "qy_eq_" + type_key(t); }
std::string payload_type(Type e, int variant) { return "qyev" + std::to_string(e.id) + "_" + std::to_string(variant); }

class CGen {
public:
    CGen(const ir::Program& prog, bool line_directives)
        : prog_(prog), tt_(type_table()), line_directives_(line_directives) {}

    std::string run() {
        collect_types();

        // 함수 본문을 먼저 만든다. 본문을 만들며 필요한 비교 함수를 모은다
        std::string bodies;
        std::swap(out_, bodies);
        for (size_t i = 0; i < prog_.fns.size(); ++i) emit_fn(i);
        std::swap(out_, bodies);

        out_ += "// qylang이 생성한 코드. 원본: " + prog_.files[0] + "\n";
        out_ += "#include \"qy_runtime.h\"\n\n";
        out_ += "static const char *const qy_srcs[] QY_UNUSED = {";
        for (size_t i = 0; i < prog_.files.size(); ++i) out_ += (i ? ", " : "") + c_string_literal(prog_.files[i]);
        out_ += "};\n";

        emit_types();
        emit_constructors();
        emit_copy_fns();
        emit_eq_fns();

        out_ += "\n";
        for (size_t i = 0; i < prog_.fns.size(); ++i) {
            if (static_cast<int>(i) != prog_.main_fn) out_ += signature(i) + ";\n";
        }
        out_ += bodies;
        return out_;
    }

private:
    // ---- 쓰는 타입 모으기 ----

    void collect_types() {
        for (const ir::Function& fn : prog_.fns) {
            for (const ir::LocalInfo& l : fn.locals) use_type(l.type);
            use_type(fn.ret);
        }
    }

    void use_type(Type t) {
        if (!t.is_adt() && !t.is_array()) return;
        if (!seen_.insert(t).second) return;
        if (t.is_array()) {
            arrays_.push_back(t);
            use_type(tt_.elem(t));
        } else if (t.is_struct()) {
            for (size_t i = 0; i < tt_.sdef(t).fields.size(); ++i) use_type(tt_.field_type(t, static_cast<int>(i)));
            structs_.push_back(t);
        } else {
            enums_.push_back(t);
            for (size_t v = 0; v < tt_.edef(t).variants.size(); ++v) {
                for (Type p : tt_.payload_types(t, static_cast<int>(v))) use_type(p);
            }
        }
    }

    // ---- 타입 정의 ----

    // 자기 자신을 값으로 담는 열거형은 변형 값을 GC 힙에 두고 {tag, p}로 나타낸다.
    // 나머지 열거형은 변형 값을 {tag, u} 안에 바로 담는다 (docs/internals/runtime.md#열거형).
    bool boxed(Type e) { return tt_.enum_boxed(e); }

    void emit_payload_struct(Type e, int v) {
        std::vector<Type> payload = tt_.payload_types(e, v);
        if (payload.empty()) return;
        out_ += "typedef struct {";
        for (size_t i = 0; i < payload.size(); ++i) out_ += " " + c_type(payload[i]) + " f" + std::to_string(i) + ";";
        out_ += " } " + payload_type(e, v) + ";\n";
    }

    // 힙에 두는 열거형은 크기가 일정하므로 먼저 정의한다. 구조체와 값을 바로 담는 열거형은
    // 값으로 담는 타입을 먼저 정의한다. 힙에 두는 열거형의 변형 값은 모든 타입이 정의된 뒤에 정의한다.
    void emit_types() {
        if (structs_.empty() && enums_.empty()) return;
        out_ += "\n";
        for (Type e : enums_) {
            if (boxed(e)) out_ += "typedef struct { int32_t tag; void *p; } " + c_type(e) + ";\n";
        }
        for (Type s : structs_) out_ += "typedef struct " + c_type(s) + " " + c_type(s) + ";\n";
        std::set<Type> done;
        std::function<void(Type)> emit_def = [&](Type t) {
            if (!done.insert(t).second) return;
            if (t.is_struct()) {
                const StructDef& def = tt_.sdef(t);
                for (size_t i = 0; i < def.fields.size(); ++i) {
                    Type f = tt_.field_type(t, static_cast<int>(i));
                    if (f.is_struct() || (f.is_adt() && !boxed(f))) emit_def(f);
                }
                out_ += "struct " + c_type(t) + " {\n";
                for (size_t i = 0; i < def.fields.size(); ++i) {
                    out_ += "    " + c_type(tt_.field_type(t, static_cast<int>(i))) + " f_" + def.fields[i].name + ";\n";
                }
                if (def.fields.empty()) out_ += "    char unused_;  // C는 빈 구조체를 허용하지 않는다\n";
                out_ += "};\n";
                return;
            }
            size_t n = tt_.edef(t).variants.size();
            bool any = false;
            for (size_t v = 0; v < n; ++v) {
                for (Type p : tt_.payload_types(t, static_cast<int>(v))) {
                    if (p.is_struct() || (p.is_adt() && !boxed(p))) emit_def(p);
                    any = true;
                }
            }
            for (size_t v = 0; v < n; ++v) emit_payload_struct(t, static_cast<int>(v));
            out_ += "typedef struct { int32_t tag;";
            if (any) {
                out_ += " union {";
                for (size_t v = 0; v < n; ++v) {
                    if (tt_.payload_types(t, static_cast<int>(v)).empty()) continue;
                    out_ += " " + payload_type(t, static_cast<int>(v)) + " v" + std::to_string(v) + ";";
                }
                out_ += " } u;";
            }
            out_ += " } " + c_type(t) + ";\n";
        };
        for (Type s : structs_) emit_def(s);
        for (Type e : enums_) {
            if (!boxed(e)) emit_def(e);
        }
        for (Type e : enums_) {
            if (!boxed(e)) continue;
            for (size_t v = 0; v < tt_.edef(e).variants.size(); ++v) emit_payload_struct(e, static_cast<int>(v));
        }
    }

    // 값이 있는 변형마다 만드는 함수. 힙에 두는 열거형은 값을 GC 힙에 복사하고 핸들을 돌려준다
    void emit_constructors() {
        for (Type e : enums_) {
            for (size_t v = 0; v < tt_.edef(e).variants.size(); ++v) {
                std::vector<Type> payload = tt_.payload_types(e, static_cast<int>(v));
                if (payload.empty()) continue;
                std::string pt = payload_type(e, static_cast<int>(v));
                std::string params;
                for (size_t i = 0; i < payload.size(); ++i) {
                    params += (i ? ", " : "") + c_type(payload[i]) + " a" + std::to_string(i);
                }
                out_ += "static inline QY_UNUSED " + c_type(e) + " " + ctor_name(e, static_cast<int>(v)) + "(" + params +
                        ") {\n";
                if (!boxed(e)) {
                    out_ += "    return (" + c_type(e) + "){.tag = " + std::to_string(v) + ", .u.v" + std::to_string(v) +
                            " = {" + args_list(payload.size()) + "}};\n}\n";
                    continue;
                }
                out_ += "    " + pt + " *p = qy_alloc(sizeof *p);\n";
                for (size_t i = 0; i < payload.size(); ++i) {
                    out_ += "    p->f" + std::to_string(i) + " = a" + std::to_string(i) + ";\n";
                }
                out_ += "    return (" + c_type(e) + "){" + std::to_string(v) + ", p};\n}\n";
            }
        }
    }

    static std::string args_list(size_t n) {
        std::string r;
        for (size_t i = 0; i < n; ++i) r += (i ? ", a" : "a") + std::to_string(i);
        return r;
    }

    static std::string ctor_name(Type e, int variant) {
        return "qyc" + std::to_string(e.id) + "_" + std::to_string(variant);
    }

    // 배열이 든 타입마다 깊은 복사 함수를 만든다. 서로 부를 수 있으므로 선언을 먼저 모두 쓴다.
    // 열거형은 값을 바꿀 수 없으므로 복사하지 않는다.
    void emit_copy_fns() {
        std::vector<Type> types;
        for (Type a : arrays_) types.push_back(a);
        for (Type s : structs_) {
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
                const StructDef& def = tt_.sdef(t);
                for (size_t i = 0; i < def.fields.size(); ++i) {
                    Type f = tt_.field_type(t, static_cast<int>(i));
                    const std::string& name = def.fields[i].name;
                    if (tt_.contains_array(f)) out_ += "    v.f_" + name + " = " + copy_fn(f) + "(v.f_" + name + ");\n";
                }
                out_ += "    return v;\n";
            }
            out_ += "}\n";
        }
    }

    // == 의 C 식. 필요한 비교 함수를 eq_types_에 모은다
    std::string eq_expr(Type t, const std::string& a, const std::string& b) {
        if (t.is_integer() || t.is_float() || t == Type::Bool) return "(" + a + " == " + b + ")";
        if (t == Type::Unit) return "true";
        if (t == Type::Str) return "qy_str_eq(" + a + ", " + b + ")";
        if (!eq_seen_.count(t)) {
            eq_seen_.insert(t);
            eq_types_.push_back(t);
        }
        return eq_fn(t) + "(" + a + ", " + b + ")";
    }

    // 구조 비교 함수. 비교 함수가 다른 비교 함수를 부르면 목록이 늘어난다
    void emit_eq_fns() {
        std::vector<std::string> defs;
        for (size_t k = 0; k < eq_types_.size(); ++k) {
            Type t = eq_types_[k];
            std::string ct = c_type(t);
            std::string d = "static bool " + eq_fn(t) + "(" + ct + " a, " + ct + " b) {\n";
            if (t.is_array()) {
                Type elem = tt_.elem(t);
                std::string et = c_type(elem);
                d += "    if (a.len != b.len) return false;\n";
                d += "    for (int64_t i = 0; i < a.len; i++) {\n";
                d += "        if (!" + eq_expr(elem, "((" + et + " *)a.data)[i]", "((" + et + " *)b.data)[i]") +
                     ") return false;\n";
                d += "    }\n    return true;\n";
            } else if (t.is_struct()) {
                const StructDef& def = tt_.sdef(t);
                d += "    return true";
                for (size_t i = 0; i < def.fields.size(); ++i) {
                    std::string f = "f_" + def.fields[i].name;
                    d += " && " + eq_expr(tt_.field_type(t, static_cast<int>(i)), "a." + f, "b." + f);
                }
                d += ";\n";
            } else {
                d += "    if (a.tag != b.tag) return false;\n";
                d += "    switch (a.tag) {\n";
                for (size_t v = 0; v < tt_.edef(t).variants.size(); ++v) {
                    std::vector<Type> payload = tt_.payload_types(t, static_cast<int>(v));
                    if (payload.empty()) continue;
                    std::string pt = payload_type(t, static_cast<int>(v));
                    d += "        case " + std::to_string(v) + ": {\n";
                    if (boxed(t)) {
                        d += "            const " + pt + " *x = a.p, *y = b.p;\n";
                    } else {
                        std::string m = ".u.v" + std::to_string(v);
                        d += "            const " + pt + " *x = &a" + m + ", *y = &b" + m + ";\n";
                    }
                    d += "            return true";
                    for (size_t i = 0; i < payload.size(); ++i) {
                        std::string f = "f" + std::to_string(i);
                        d += " && " + eq_expr(payload[i], "x->" + f, "y->" + f);
                    }
                    d += ";\n        }\n";
                }
                d += "        default: return true;\n    }\n";
            }
            d += "}\n";
            defs.push_back(std::move(d));
        }
        if (eq_types_.empty()) return;
        out_ += "\n";
        for (Type t : eq_types_) {
            out_ += "static bool " + eq_fn(t) + "(" + c_type(t) + " a, " + c_type(t) + " b);\n";
        }
        for (const std::string& d : defs) out_ += d;
    }

    // ---- 함수 ----

    std::string fn_name(size_t index) const {
        if (static_cast<int>(index) == prog_.main_fn) return "qy_main";
        return "qyf" + std::to_string(index) + "_" + ident(prog_.fns[index].name);
    }

    std::string local(const ir::Function& fn, ir::LocalId id) const {
        const ir::LocalInfo& info = fn.locals[id];
        if (info.is_ref) return "(*p_" + info.name + ")";
        if (info.is_param) return "p_" + info.name;
        if (info.name.empty()) return "t" + std::to_string(id);
        return "v" + std::to_string(id) + "_" + info.name;
    }

    static std::string ret_type(Type t) { return t == Type::Unit ? "void" : c_type(t); }

    std::string signature(size_t index) const {
        const ir::Function& fn = prog_.fns[index];
        bool is_main = static_cast<int>(index) == prog_.main_fn;
        std::string s = is_main ? "" : "static ";
        s += ret_type(fn.ret) + " " + fn_name(index) + "(";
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
        out_ += "\n";
        line_directive(fn.loc);
        out_ += signature(index) + " {";
        // #line을 넣을 때는 변수 선언을 함수 이름 줄에 붙여, 선언이 qylang의 다음 줄들로 잡히지 않게 한다
        std::string sep = line_directives_ ? " " : "\n    ";
        // 쓰지 않는 매개변수는 qylang이 이미 경고했으므로 C 컴파일러 경고는 끈다
        for (int i = 0; i < fn.num_params; ++i) out_ += sep + "(void)p_" + fn.locals[i].name + ";";
        for (size_t i = fn.num_params; i < fn.locals.size(); ++i) {
            Type t = fn.locals[i].type;
            out_ += sep + c_type(t) + " " + local(fn, static_cast<ir::LocalId>(i)) + " QY_UNUSED = " + c_zero(t) + ";";
        }
        out_ += "\n";
        emit_block(fn.body, 1);
        out_ += "}\n";
    }

    // ---- 값과 위치 ----

    std::string value(const ir::Value& v) const {
        if (auto* c = std::get_if<ir::ConstInt>(&v)) {
            // INT64_C(-9223372036854775808)는 양수 리터럴의 부호 반전으로 읽혀 범위를 넘는다
            if (!c->type.is_signed()) return "UINT64_C(" + std::to_string(static_cast<uint64_t>(c->value)) + ")";
            if (c->value == INT64_MIN) return "INT64_MIN";
            return "INT64_C(" + std::to_string(c->value) + ")";
        }
        if (auto* c = std::get_if<ir::ConstFloat>(&v)) {
            // 16진 실수 표기는 값을 정확히 나타낸다 (C99)
            char buf[64];
            if (std::isinf(c->value)) return c->value > 0 ? "(1.0 / 0.0)" : "(-1.0 / 0.0)";
            std::snprintf(buf, sizeof buf, "%a", c->value);
            return c->type == Type::F32 ? "((float)" + std::string(buf) + ")" : "(" + std::string(buf) + ")";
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
        return "(qy_loc){qy_srcs[" + std::to_string(l.file) + "], " + std::to_string(l.line) + ", " +
               std::to_string(l.col) + "}";
    }

    // 저장 위치를 C lvalue로 쓴다. 원소는 qy_arr_at()이 범위를 검사하고 주소를 돌려준다.
    std::string place(const ir::Place& p) {
        std::string s = local(*fn_, p.base);
        Type t = fn_->locals[p.base].type;
        for (const ir::Proj& proj : p.projs) {
            if (auto* f = std::get_if<ir::ProjField>(&proj)) {
                s = "(" + s + ").f_" + tt_.sdef(t).fields[f->index].name;
                t = tt_.field_type(t, f->index);
            } else if (auto* v = std::get_if<ir::ProjVariant>(&proj)) {
                if (boxed(t)) {
                    s = "((" + payload_type(t, v->variant) + " *)(" + s + ").p)->f" + std::to_string(v->index);
                } else {
                    s = "(" + s + ").u.v" + std::to_string(v->variant) + ".f" + std::to_string(v->index);
                }
                t = tt_.payload_types(t, v->variant)[v->index];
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

    std::string rvalue(const ir::Rvalue& rv) {
        if (auto* u = std::get_if<ir::Use>(&rv)) return value(u->value);
        if (auto* r = std::get_if<ir::Read>(&rv)) return place(r->place);
        if (auto* c = std::get_if<ir::Copy>(&rv)) return copy_fn(c->type) + "(" + value(c->value) + ")";
        if (auto* u = std::get_if<ir::Unary>(&rv)) {
            if (u->op == ir::UnOp::Not) return "!" + value(u->operand);
            if (u->type.is_float()) return "(-" + value(u->operand) + ")";
            if (u->checked) return "qy_neg_" + int_suffix(u->type) + "(" + value(u->operand) + ", " + loc(u->loc) + ")";
            if (u->type == Type::Int) return "qy_neg(" + value(u->operand) + ")";
            return "(" + c_type(u->type) + ")qy_neg(" + value(u->operand) + ")";
        }
        if (auto* b = std::get_if<ir::Binary>(&rv)) return binary(*b);
        if (auto* c = std::get_if<ir::Call>(&rv)) {
            std::string a;
            for (const ir::Arg& arg : c->args) {
                if (!a.empty()) a += ", ";
                auto* p = std::get_if<ir::Place>(&arg);
                a += p ? "&(" + place(*p) + ")" : value(std::get<ir::Value>(arg));
            }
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
        if (auto* lit = std::get_if<ir::EnumLit>(&rv)) {
            if (lit->args.empty()) {
                if (!boxed(lit->type)) return "(" + c_type(lit->type) + "){.tag = " + std::to_string(lit->variant) + "}";
                return "(" + c_type(lit->type) + "){" + std::to_string(lit->variant) + ", NULL}";
            }
            return ctor_name(lit->type, lit->variant) + "(" + args(lit->args) + ")";
        }
        if (auto* tag = std::get_if<ir::Tag>(&rv)) return "(int64_t)(" + place(tag->place) + ").tag";
        const auto& fill = std::get<ir::ArrayFill>(rv);
        std::string et = c_type(tt_.elem(fill.type));
        // (E[]){v}: 원소 하나짜리 배열 리터럴. 원소가 구조체나 배열이어도 v로 초기화할 수 있다
        return "qy_arr_fill(" + value(fill.count) + ", sizeof(" + et + "), (" + et + "[]){" + value(fill.elem) +
               "}, " + loc(fill.loc) + ")";
    }

    std::string binary(const ir::Binary& b) {
        std::string l = value(b.lhs), r = value(b.rhs);
        if (b.op == ir::BinOp::Eq || b.op == ir::BinOp::Ne) {
            std::string eq = eq_expr(b.operand_type, l, r);
            return b.op == ir::BinOp::Eq ? eq : "!" + eq;
        }
        if (b.operand_type == Type::Str) {
            switch (b.op) {
                case ir::BinOp::Add: return "qy_str_concat(" + l + ", " + r + ")";
                case ir::BinOp::Lt: return "qy_str_cmp(" + l + ", " + r + ") < 0";
                case ir::BinOp::Le: return "qy_str_cmp(" + l + ", " + r + ") <= 0";
                case ir::BinOp::Gt: return "qy_str_cmp(" + l + ", " + r + ") > 0";
                case ir::BinOp::Ge: return "qy_str_cmp(" + l + ", " + r + ") >= 0";
                default: break;
            }
        }
        Type t = b.operand_type;
        if (t.is_float()) {
            // 실수는 IEEE 754 그대로: 0으로 나누면 inf나 NaN, 오버플로는 inf. %는 sema가 막는다
            switch (b.op) {
                case ir::BinOp::Add: return "(" + l + " + " + r + ")";
                case ir::BinOp::Sub: return "(" + l + " - " + r + ")";
                case ir::BinOp::Mul: return "(" + l + " * " + r + ")";
                case ir::BinOp::Div: return "(" + l + " / " + r + ")";
                case ir::BinOp::Lt: return l + " < " + r;
                case ir::BinOp::Le: return l + " <= " + r;
                case ir::BinOp::Gt: return l + " > " + r;
                case ir::BinOp::Ge: return l + " >= " + r;
                default: break;
            }
        }
        if (b.checked && !(b.op == ir::BinOp::Div && !t.is_signed())) {
            // 오버플로하면 패닉하는 연산 (-g 빌드). 부호 없는 나눗셈은 오버플로하지 않으므로 아래로 간다
            const char* name = b.op == ir::BinOp::Add   ? "qy_add_"
                               : b.op == ir::BinOp::Sub ? "qy_sub_"
                               : b.op == ir::BinOp::Mul ? "qy_mul_"
                                                        : "qy_div_";
            return name + int_suffix(t) + "(" + l + ", " + r + ", " + loc(b.loc) + ")";
        }
        if (t.is_integer() && t != Type::Int && b.op != ir::BinOp::Lt && b.op != ir::BinOp::Le &&
            b.op != ir::BinOp::Gt && b.op != ir::BinOp::Ge) {
            // 좁은 정수와 부호 없는 정수: 64비트로 계산한 뒤 잘라서 감싼다
            std::string ct = "(" + c_type(t) + ")";
            if (t.is_signed()) {
                ir::Binary wide = b;
                wide.operand_type = Type::Int;
                return ct + "(" + binary(wide) + ")";
            }
            std::string ul = "(uint64_t)(" + l + ")", ur = "(uint64_t)(" + r + ")";
            switch (b.op) {
                case ir::BinOp::Add: return ct + "(" + ul + " + " + ur + ")";
                case ir::BinOp::Sub: return ct + "(" + ul + " - " + ur + ")";
                case ir::BinOp::Mul: return ct + "(" + ul + " * " + ur + ")";
                case ir::BinOp::Div: return ct + "qy_divu(" + ul + ", " + ur + ", " + loc(b.loc) + ")";
                case ir::BinOp::Mod: return ct + "qy_modu(" + ul + ", " + ur + ", " + loc(b.loc) + ")";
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
            default: break;
        }
        return "0";
    }

    std::string intrinsic(const ir::Intrinsic& in) {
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
            case Builtin::StrParseOk:
                return "qy_str_parse_ok(" + arg(0) + ", " + std::to_string(in.ret.bits()) + ", " +
                       (in.ret.is_signed() ? "true" : "false") + ")";
            case Builtin::StrParseValue: return "(" + c_type(in.ret) + ")qy_str_parse_value(" + arg(0) + ")";
            case Builtin::IntConv:
                if (in.elem.is_float() && in.ret.is_integer()) {
                    // 실수 → 정수: 0 쪽으로 버리고 범위를 넘으면 끝값, NaN은 0 (C의 미정의 동작을 피한다)
                    if (!in.ret.is_signed()) {
                        std::string max = in.ret.bits() == 64 ? "UINT64_MAX" : "UINT64_C(" + std::to_string((uint64_t{1} << in.ret.bits()) - 1) + ")";
                        return "(" + c_type(in.ret) + ")qy_f2u(" + arg(0) + ", " + max + ")";
                    }
                    int64_t max = in.ret.bits() == 64 ? INT64_MAX : (int64_t{1} << (in.ret.bits() - 1)) - 1;
                    std::string mx = in.ret.bits() == 64 ? "INT64_MAX" : "INT64_C(" + std::to_string(max) + ")";
                    std::string mn = in.ret.bits() == 64 ? "INT64_MIN" : "INT64_C(" + std::to_string(-max - 1) + ")";
                    return "(" + c_type(in.ret) + ")qy_f2i(" + arg(0) + ", " + mn + ", " + mx + ")";
                }
                return "(" + c_type(in.ret) + ")(" + arg(0) + ")";
            case Builtin::FloatToStr:
                return std::string("qy_float_to_str(") + arg(0) + ", " + (in.elem == Type::F32 ? "true" : "false") + ")";
            case Builtin::IntToStr: return "qy_int_to_str(" + arg(0) + ")";
            case Builtin::U64ToStr: return "qy_u64_to_str(" + arg(0) + ")";
            case Builtin::BoolToStr: return "qy_bool_to_str(" + arg(0) + ")";
            case Builtin::HashInt: return "qy_hash_int((int64_t)(" + arg(0) + "))";
            case Builtin::HashStr: return "qy_hash_str(" + arg(0) + ")";
            case Builtin::HashBool: return "qy_hash_int(" + arg(0) + " ? 1 : 0)";
            case Builtin::Args: return "qy_args()";
            case Builtin::ReadFile: return "qy_read_file(" + arg(0) + ")";
            case Builtin::WriteFile: return "qy_write_file(" + arg(0) + ", " + arg(1) + ")";
            case Builtin::ReadStdin: return "qy_read_stdin()";
            case Builtin::ReadLine: return "qy_read_line()";
            case Builtin::StdinEof: return "qy_stdin_eof()";
            case Builtin::IoError: return "qy_io_error()";
            case Builtin::None:
            case Builtin::Print:
            case Builtin::Panic:
            case Builtin::StrToInt:
            case Builtin::WrapAdd:
            case Builtin::WrapSub:
            case Builtin::WrapMul:
                break;  // lowering이 따로 처리한다
        }
        return "0";
    }

    // ---- 문장 ----

    void line(int depth, const std::string& text) { out_ += std::string(depth * 4, ' ') + text + "\n"; }

    void emit_block(const ir::Block& block, int depth) {
        for (const ir::Stmt& s : block) emit_stmt(s, depth);
    }

    // 다음 C 줄이 qylang 소스의 어느 줄인지 알린다 (docs/internals/pipeline.md#디버그-정보)
    void line_directive(ir::SrcLoc l) {
        if (!line_directives_ || l.line == 0) return;
        out_ += "#line " + std::to_string(l.line) + " " + c_string_literal(prog_.files[l.file]) + "\n";
    }

    void emit_stmt(const ir::Stmt& stmt, int depth) {
        line_directive(stmt.loc);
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
            line(depth, "qy_panic_str(" + (s->at_caller ? std::string("qy_caller") : loc(s->loc)) + ", " +
                            value(s->message) + ");");
        } else if (auto* s = std::get_if<ir::SetCaller>(&k)) {
            line(depth, "qy_caller = " + loc(s->loc) + ";");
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
    bool line_directives_;
    const ir::Function* fn_ = nullptr;
    std::string out_;

    std::set<Type> seen_;
    std::vector<Type> arrays_, structs_, enums_;
    std::set<Type> eq_seen_;
    std::vector<Type> eq_types_;
};

}  // namespace

std::string generate_c(const ir::Program& program, bool line_directives) {
    return CGen(program, line_directives).run();
}

}  // namespace qy
