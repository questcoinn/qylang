#include "types.hpp"

#include <functional>
#include <set>

namespace qy {

TypeTable& type_table() {
    static TypeTable table;
    return table;
}

void TypeTable::clear() {
    structs.clear();
    enums.clear();
    traits.clear();
    impls.clear();
    array_elems_.clear();
    adts_.clear();
    fn_sigs_.clear();
    adt_ids_.clear();
    boxed_.clear();
    num_vars_.clear();
    vars_.clear();
    param_names = nullptr;
}

Type TypeTable::array_of(Type elem) {
    for (size_t i = 0; i < array_elems_.size(); ++i) {
        if (array_elems_[i] == elem) return Type(Type::Kind::Array, static_cast<int32_t>(i));
    }
    array_elems_.push_back(elem);
    return Type(Type::Kind::Array, static_cast<int32_t>(array_elems_.size() - 1));
}

Type TypeTable::adt(bool is_enum, int decl, std::vector<Type> args) {
    std::string key = (is_enum ? "e" : "s") + std::to_string(decl);
    for (Type a : args) key += "," + std::to_string(static_cast<int>(a.kind)) + ":" + std::to_string(a.id);
    auto kind = is_enum ? Type::Kind::Enum : Type::Kind::Struct;
    if (auto it = adt_ids_.find(key); it != adt_ids_.end()) return Type(kind, it->second);
    int id = static_cast<int>(adts_.size());
    adts_.push_back(AdtInst{is_enum, decl, std::move(args)});
    adt_ids_[key] = id;
    return Type(kind, id);
}

Type TypeTable::fn_of(FnSig sig) {
    for (size_t i = 0; i < fn_sigs_.size(); ++i) {
        const FnSig& f = fn_sigs_[i];
        if (f.params == sig.params && f.muts == sig.muts && f.ret == sig.ret) return Type(Type::Kind::Fn, static_cast<int32_t>(i));
    }
    fn_sigs_.push_back(std::move(sig));
    return Type(Type::Kind::Fn, static_cast<int32_t>(fn_sigs_.size() - 1));
}

// 함수 타입의 매개변수·반환 타입마다 f를 적용한 함수 타입
template <typename F>
static Type map_fn(TypeTable& tt, Type t, F f) {
    FnSig sig = tt.fn_sig(t);  // fn_of가 fn_sigs_를 늘릴 수 있으므로 복사한다
    for (Type& p : sig.params) p = f(p);
    sig.ret = f(sig.ret);
    return tt.fn_of(std::move(sig));
}

Type TypeTable::field_type(Type s, int field) {
    std::vector<Type> args = adts_[s.id].args;
    return subst(structs[adts_[s.id].decl].fields[field].type, args);
}

std::vector<Type> TypeTable::payload_types(Type e, int variant) {
    std::vector<Type> args = adts_[e.id].args;
    std::vector<Type> out;
    for (Type t : enums[adts_[e.id].decl].variants[variant].payload) out.push_back(subst(t, args));
    return out;
}

Type TypeTable::subst(Type t, const std::vector<Type>& args) {
    switch (t.kind) {
        case Type::Kind::Param:
            return t.id < static_cast<int>(args.size()) ? args[t.id] : Type::Error;
        case Type::Kind::Array:
            return array_of(subst(elem(t), args));
        case Type::Kind::Fn:
            return map_fn(*this, t, [&](Type x) { return subst(x, args); });
        case Type::Kind::Struct:
        case Type::Kind::Enum: {
            AdtInst in = adts_[t.id];  // adt()가 adts_를 늘릴 수 있으므로 복사한다
            if (in.args.empty()) return t;
            for (Type& a : in.args) a = subst(a, args);
            return adt(in.is_enum, in.decl, std::move(in.args));
        }
        default:
            return t;
    }
}

Type TypeTable::new_var() {
    vars_.emplace_back();
    return Type(Type::Kind::Var, static_cast<int32_t>(vars_.size() - 1));
}

Type TypeTable::resolve(Type t) const {
    while (t.is_var() && vars_[t.id]) t = *vars_[t.id];
    return t;
}

Type TypeTable::zonk(Type t) {
    t = resolve(t);
    switch (t.kind) {
        case Type::Kind::Array:
            return array_of(zonk(elem(t)));
        case Type::Kind::Fn:
            return map_fn(*this, t, [&](Type x) { return zonk(x); });
        case Type::Kind::Struct:
        case Type::Kind::Enum: {
            AdtInst in = adts_[t.id];
            if (in.args.empty()) return t;
            for (Type& a : in.args) a = zonk(a);
            return adt(in.is_enum, in.decl, std::move(in.args));
        }
        default:
            return t;
    }
}

bool TypeTable::has_var(Type t) {
    t = resolve(t);
    if (t.is_var()) return true;
    if (t.is_array()) return has_var(elem(t));
    if (t.is_fn()) {
        FnSig sig = fn_sig(t);
        for (Type p : sig.params) {
            if (has_var(p)) return true;
        }
        return has_var(sig.ret);
    }
    if (t.is_adt()) {
        for (Type a : adts_[t.id].args) {
            if (has_var(a)) return true;
        }
    }
    return false;
}

bool TypeTable::occurs(Type var, Type t) {
    t = resolve(t);
    if (t == var) return true;
    if (t.is_array()) return occurs(var, elem(t));
    if (t.is_fn()) {
        FnSig sig = fn_sig(t);
        for (Type p : sig.params) {
            if (occurs(var, p)) return true;
        }
        return occurs(var, sig.ret);
    }
    if (t.is_adt()) {
        std::vector<Type> args = adts_[t.id].args;
        for (Type a : args) {
            if (occurs(var, a)) return true;
        }
    }
    return false;
}

bool TypeTable::has_param(Type t) const {
    if (t.is_param()) return true;
    if (t.is_array()) return has_param(array_elems_[t.id]);
    if (t.is_fn()) {
        const FnSig& sig = fn_sigs_[t.id];
        for (Type p : sig.params) {
            if (has_param(p)) return true;
        }
        return has_param(sig.ret);
    }
    if (t.is_adt()) {
        for (Type a : adts_[t.id].args) {
            if (has_param(a)) return true;
        }
    }
    return false;
}

bool TypeTable::contains_array(Type t) {
    if (t.is_array()) return true;
    if (!t.is_struct()) return false;
    // 구조체가 자기 자신을 값으로 담는 경우는 sema가 에러로 막으므로 무한히 돌지 않는다
    const StructDef& def = sdef(t);
    for (size_t i = 0; i < def.fields.size(); ++i) {
        if (contains_array(field_type(t, static_cast<int>(i)))) return true;
    }
    return false;
}

bool TypeTable::enum_boxed(Type e) {
    auto it = boxed_.find(e);
    if (it != boxed_.end()) return it->second;
    std::set<Type> visited;
    std::function<bool(Type)> reaches = [&](Type t) {
        if (t == e) return true;
        if (!t.is_adt() || !visited.insert(t).second) return false;
        if (t.is_struct()) {
            for (size_t i = 0; i < sdef(t).fields.size(); ++i) {
                if (reaches(field_type(t, static_cast<int>(i)))) return true;
            }
            return false;
        }
        for (size_t v = 0; v < edef(t).variants.size(); ++v) {
            for (Type p : payload_types(t, static_cast<int>(v))) {
                if (reaches(p)) return true;
            }
        }
        return false;
    };
    bool r = false;
    for (size_t v = 0; v < edef(e).variants.size() && !r; ++v) {
        for (Type p : payload_types(e, static_cast<int>(v))) r = r || reaches(p);
    }
    boxed_[e] = r;
    return r;
}

int TypeTable::find_impl(int trait, Type target) const {
    for (size_t i = 0; i < impls.size(); ++i) {
        if (impls[i].trait == trait && impls[i].target == target) return static_cast<int>(i);
    }
    return -1;
}

std::string type_name(Type t) {
    TypeTable& tt = type_table();
    t = tt.resolve(t);
    auto with_args = [&](const std::string& name, const std::vector<Type>& args) {
        if (args.empty()) return name;
        std::string s = name + "<";
        for (size_t i = 0; i < args.size(); ++i) s += (i ? ", " : "") + type_name(args[i]);
        return s + ">";
    };
    switch (t.kind) {
        case Type::Kind::Int: return "int";
        case Type::Kind::I8: return "i8";
        case Type::Kind::I16: return "i16";
        case Type::Kind::I32: return "i32";
        case Type::Kind::U8: return "u8";
        case Type::Kind::U16: return "u16";
        case Type::Kind::U32: return "u32";
        case Type::Kind::U64: return "u64";
        case Type::Kind::F32: return "f32";
        case Type::Kind::F64: return "f64";
        case Type::Kind::Bool: return "bool";
        case Type::Kind::Str: return "str";
        case Type::Kind::Unit: return "()";
        case Type::Kind::Never: return "!";
        case Type::Kind::Error: return "<error>";
        case Type::Kind::Struct: return with_args(tt.sdef(t).name, tt.inst(t).args);
        case Type::Kind::Enum: return with_args(tt.edef(t).name, tt.inst(t).args);
        case Type::Kind::Array: return "[" + type_name(tt.elem(t)) + "]";
        case Type::Kind::Param:
            if (tt.param_names && t.id < static_cast<int>(tt.param_names->size())) return (*tt.param_names)[t.id].name;
            return "T" + std::to_string(t.id);
        case Type::Kind::Var: return tt.is_int_var(t) ? "int" : tt.is_float_var(t) ? "f64" : "_";
        case Type::Kind::Fn: {
            const FnSig& sig = tt.fn_sig(t);
            std::string s = "fn(";
            for (size_t i = 0; i < sig.params.size(); ++i) {
                s += std::string(i ? ", " : "") + (sig.muts[i] ? "mut " : "") + type_name(sig.params[i]);
            }
            s += ")";
            if (tt.resolve(sig.ret) != Type::Unit) s += " => " + type_name(sig.ret);
            return s;
        }
    }
    return "?";
}

bool int_fits(Type t, uint64_t magnitude, bool negative) {
    int bits = t.bits();
    if (t.is_signed()) {
        uint64_t max = (uint64_t{1} << (bits - 1)) - 1;
        return negative ? magnitude <= max + 1 : magnitude <= max;
    }
    if (negative) return magnitude == 0;
    return bits == 64 || magnitude <= (uint64_t{1} << bits) - 1;
}

}  // namespace qy
