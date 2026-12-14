// 의미 분석: 타입 추론: 추론 변수, unify, 트레잇 제약. Sema 클래스 선언은 sema_impl.hpp에 있다.
#include <algorithm>

#include "sema_impl.hpp"

namespace qy::sema {

Type Sema::fresh(Span span, const std::string& what) {
    Type v = tt_.new_var();
    origins_.push_back({v, span, what});
    return v;
}

std::vector<Type> Sema::fresh_args(const std::vector<TypeParamInfo>& params, Span span, const std::string& owner) {
    std::vector<Type> out;
    for (const TypeParamInfo& p : params) out.push_back(fresh(span, "type argument " + p.name + " of " + owner));
    return out;
}

Type Sema::shallow(Type t) const { return tt_.resolve(t); }

// 정수여야 하는 추론 변수. 정수 리터럴의 타입이고, 함수가 끝날 때까지 정해지지 않으면 int가 된다
Type Sema::fresh_int(Span span) {
    Type v = fresh(span, "integer");
    tt_.mark_num(v, TypeTable::NumVar::Int);
    return v;
}

// 실수여야 하는 추론 변수. 실수 리터럴의 타입이고, 정해지지 않으면 f64가 된다
Type Sema::fresh_float(Span span) {
    Type v = fresh(span, "float");
    tt_.mark_num(v, TypeTable::NumVar::Float);
    return v;
}

bool Sema::is_int_var(Type t) const { return tt_.is_int_var(shallow(t)); }

bool Sema::is_float_var(Type t) const { return tt_.is_float_var(shallow(t)); }

// 정수 타입이거나 정수가 될 추론 변수인가
bool Sema::int_like(Type t) const {
    t = shallow(t);
    return t.is_integer() || is_int_var(t);
}

// 실수 타입이거나 실수가 될 추론 변수인가
bool Sema::float_like(Type t) const {
    t = shallow(t);
    return t.is_float() || is_float_var(t);
}

bool Sema::num_like(Type t) const { return int_like(t) || float_like(t); }

// 정해지지 않은 숫자 변수를 int나 f64로 정한다. 메서드처럼 타입을 바로 알아야 할 때 쓴다
Type Sema::default_int(Type t) {
    if (is_int_var(t)) unify(t, Type::Int);
    if (is_float_var(t)) unify(t, Type::F64);
    return shallow(t);
}

// 두 타입을 같게 만든다. 추론 변수가 있으면 묶는다. 실패하면 묶은 것을 되돌리고 false
bool Sema::unify(Type a, Type b) {
    std::vector<Type> trail;
    flag_trail_.clear();
    bool ok = unify_inner(a, b, trail);
    if (!ok) {
        for (Type v : trail) tt_.unbind(v);
        for (int id : flag_trail_) tt_.unmark_num(Type(Type::Kind::Var, id));
    }
    return ok;
}

bool Sema::unify_inner(Type a, Type b, std::vector<Type>& trail) {
    a = shallow(a);
    b = shallow(b);
    if (a == b) return true;
    if (a.is_var() || b.is_var()) {
        Type var = a.is_var() ? a : b;
        Type other = a.is_var() ? b : a;
        // 이미 에러를 보고한 값: 변수를 에러 타입으로 정해 "타입을 알 수 없다" 에러가 연쇄로 나지 않게 한다
        if (other == Type::Error) {
            tt_.bind(var, Type::Error);
            trail.push_back(var);
            return true;
        }
        if (other == Type::Never) {  // 빠져나가는 식은 어떤 타입이든 된다
            never_vars_.insert(var.id);
            return true;
        }
        if (tt_.occurs(var, other)) return false;
        // 숫자 리터럴의 변수는 같은 종류의 타입(정수/실수)이나 다른 변수와만 맞는다
        if (auto kind = tt_.num_var(var); kind != TypeTable::NumVar::None) {
            if (other.is_var()) {
                auto other_kind = tt_.num_var(other);
                if (other_kind != TypeTable::NumVar::None && other_kind != kind) return false;
                if (tt_.mark_num(other, kind)) flag_trail_.push_back(other.id);
            } else if (kind == TypeTable::NumVar::Int ? !other.is_integer() : !other.is_float()) {
                return false;
            }
        }
        tt_.bind(var, other);
        trail.push_back(var);
        return true;
    }
    if (a == Type::Error || b == Type::Error) return true;
    if (a.is_array() && b.is_array()) return unify_inner(tt_.elem(a), tt_.elem(b), trail);
    if (a.is_fn() && b.is_fn()) {
        const FnSig fa = tt_.fn_sig(a);
        const FnSig fb = tt_.fn_sig(b);
        if (fa.params.size() != fb.params.size() || fa.muts != fb.muts) return false;
        for (size_t i = 0; i < fa.params.size(); ++i) {
            if (!unify_inner(fa.params[i], fb.params[i], trail)) return false;
        }
        return unify_inner(fa.ret, fb.ret, trail);
    }
    if (a.is_adt() && b.is_adt()) {
        const AdtInst ia = tt_.inst(a);
        const AdtInst ib = tt_.inst(b);
        if (ia.is_enum != ib.is_enum || ia.decl != ib.decl) return false;
        for (size_t i = 0; i < ia.args.size(); ++i) {
            if (!unify_inner(ia.args[i], ib.args[i], trail)) return false;
        }
        return true;
    }
    return false;
}

// actual 타입의 값을 expected 자리에 쓸 수 있는가.
// Never(값을 만들지 않고 빠져나감)와 Error(이미 보고함)는 어디든 맞는 것으로 본다.
bool Sema::fits(Type actual, Type expected) {
    actual = shallow(actual);
    if (actual == Type::Error) {
        unify(actual, expected);  // expected가 추론 변수면 에러 타입으로 정한다
        return true;
    }
    if (actual == Type::Never) {
        unify(actual, expected);
        return true;
    }
    if (shallow(expected) == Type::Error) return true;
    return unify(actual, expected);
}

// 타입이 트레잇을 만족하는가. 추론 변수가 남아 있으면 일단 true (함수 끝에서 다시 본다)
bool Sema::satisfies(Type t, int trait) {
    t = tt_.zonk(t);
    if (t == Type::Error || t == Type::Never || tt_.has_var(t)) return true;
    if (t.is_param()) {
        if (!ctx_ || t.id >= static_cast<int>(ctx_->size())) return true;
        const auto& b = (*ctx_)[t.id].bounds;
        return std::find(b.begin(), b.end(), trait) != b.end();
    }
    if (trait == kEqTrait) {
        std::set<std::pair<int, int>> visiting;
        return is_eq_type(t, visiting);
    }
    if (trait == kHashTrait) return t.is_integer() || t == Type::Str || t == Type::Bool;
    return tt_.find_impl(trait, t) >= 0;
}

bool Sema::is_eq_type(Type t, std::set<std::pair<int, int>>& visiting) {
    if (t.is_param()) return satisfies(t, kEqTrait);
    if (t.is_fn()) return false;  // 함수 값은 비교할 수 없다 (docs/spec/functions.md#함수-값)
    if (t.is_array()) return is_eq_type(tt_.elem(t), visiting);
    if (!t.is_adt()) return true;
    auto key = std::make_pair(static_cast<int>(t.kind), t.id);
    if (!visiting.insert(key).second) return true;
    if (t.is_struct()) {
        for (size_t i = 0; i < tt_.sdef(t).fields.size(); ++i) {
            if (!is_eq_type(tt_.field_type(t, static_cast<int>(i)), visiting)) return false;
        }
    } else {
        for (size_t v = 0; v < tt_.edef(t).variants.size(); ++v) {
            for (Type p : tt_.payload_types(t, static_cast<int>(v))) {
                if (!is_eq_type(p, visiting)) return false;
            }
        }
    }
    return true;
}

// 제약을 만족하지 않을 때의 도움말
std::string Sema::bound_help(Type t, int trait) const {
    if (t == Type::Unit) return "this expression has no value (type ())";
    if (t.is_array()) return "arrays cannot implement traits; handle the elements one by one";
    if (t.is_fn()) return "function values cannot implement traits";
    if (t.is_param()) return "add a bound (e.g. " + type_name(t) + ": " + tt_.traits[trait].name + ")";
    if (trait == kEqTrait || trait == kHashTrait) return "";
    return "type '" + type_name(t) + "' needs an implementation of trait '" + tt_.traits[trait].name + "'";
}

void Sema::require_bounds(const std::vector<TypeParamInfo>& params, const std::vector<Type>& args, Span span, const std::string& owner) {
    for (size_t i = 0; i < params.size() && i < args.size(); ++i) {
        for (int b : params[i].bounds) obligations_.push_back({args[i], b, span, params[i].name + " of " + owner});
    }
}

}  // namespace qy::sema
