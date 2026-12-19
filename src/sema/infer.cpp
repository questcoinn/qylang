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

// 타입 t가 트레잇 trait을 구현할 때 그 타입 인자. 타입 매개변수면 제약에 적은 것, 아니면 구현(impl)에 적은 것이다.
// 한 타입은 같은 트레잇을 한 번만 구현하므로 하나로 정해진다. 구현하지 않으면 nullopt.
// 구현의 제약(Box<T: Show>의 Show)은 보지 않는다. 제약을 지키는지는 satisfies가 본다
std::optional<std::vector<Type>> Sema::implemented_args(Type t, int trait) {
    if (t.is_param()) {
        if (!ctx_ || t.id >= static_cast<int>(ctx_->size())) return std::nullopt;
        for (const TraitRef& b : (*ctx_)[t.id].bounds) {
            if (b.trait == trait) return b.args;
        }
        return std::nullopt;
    }
    std::optional<ImplMatch> m = select_impl(t, [&](const ImplDef& impl) { return impl.trait == trait; });
    if (!m) return std::nullopt;
    std::vector<Type> args;
    for (Type a : tt_.impls[m->impl].trait_args) args.push_back(tt_.subst(a, m->args));
    return args;
}

std::optional<std::vector<Type>> Sema::impl_args(const ImplDef& impl, Type t, bool loose) {
    std::vector<std::optional<Type>> slots(impl.generics.size());
    if (!tt_.match_target(impl.target, tt_.zonk(t), slots, loose)) return std::nullopt;
    std::vector<Type> args;
    for (const auto& s : slots) args.push_back(s ? *s : Type::Error);
    return args;
}

// want를 만족하고 타입 t에 맞는 구현. t에 아직 정해지지 않은 타입이 남아 있으면(Pair { a: 1, b: "x" }의 1)
// 맞을 수 있는 구현이 하나뿐일 때 그 구현으로 정하고 t의 남은 타입을 구현의 대상 타입에 맞춘다
std::optional<ImplMatch> Sema::select_impl(Type t, const std::function<bool(const ImplDef&)>& want) {
    t = tt_.zonk(t);
    int found = -1;
    for (size_t i = 0; i < tt_.impls.size(); ++i) {
        const ImplDef& impl = tt_.impls[i];
        if (!want(impl)) continue;
        if (auto args = impl_args(impl, t)) return ImplMatch{static_cast<int>(i), *args};
        if (!tt_.has_var(t) || !impl_args(impl, t, true)) continue;
        if (found >= 0) return std::nullopt;  // 둘 이상이면 아직 정할 수 없다
        found = static_cast<int>(i);
    }
    if (found < 0) return std::nullopt;
    // @generic의 이름은 모두 대상 타입에 나오므로 args가 모두 t의 한 부분으로 정해져 있다
    std::vector<Type> args = *impl_args(tt_.impls[found], t, true);
    if (!unify(t, tt_.subst(tt_.impls[found].target, args))) return std::nullopt;
    for (Type& a : args) a = tt_.zonk(a);
    return ImplMatch{found, args};
}

// 타입이 트레잇을 만족하는가. 추론 변수가 남아 있으면 일단 true (함수 끝에서 다시 본다).
// 트레잇의 타입 인자는 구현의 것과 맞춰 본다. 추론 변수면 여기서 정해진다
bool Sema::satisfies(Type t, const TraitRef& ref) {
    t = tt_.zonk(t);
    if (t == Type::Error || t == Type::Never || tt_.has_var(t)) return true;
    if (t.is_param() && (!ctx_ || t.id >= static_cast<int>(ctx_->size()))) return true;
    if (!t.is_param() && ref.trait == kEqTrait) {
        std::set<std::pair<int, int>> visiting;
        return is_eq_type(t, visiting);
    }
    if (!t.is_param() && ref.trait == kHashTrait) return t.is_integer() || t == Type::Str || t == Type::Bool;
    std::optional<std::vector<Type>> have = implemented_args(t, ref.trait);
    if (!have) return false;
    for (size_t i = 0; i < ref.args.size() && i < have->size(); ++i) {
        if (!unify(ref.args[i], (*have)[i])) return false;
    }
    if (t.is_param()) return true;
    // @generic(T) for Box<T: Show>: Box<X>가 Show이려면 X도 Show여야 한다
    std::optional<ImplMatch> m = tt_.match_impl(ref.trait, t);
    const ImplDef& impl = tt_.impls[m->impl];
    for (size_t g = 0; g < impl.generics.size(); ++g) {
        for (const TraitRef& b : impl.generics[g].bounds) {
            TraitRef need{b.trait, {}};
            for (Type a : b.args) need.args.push_back(tt_.subst(a, m->args));
            if (!satisfies(m->args[g], need)) return false;
        }
    }
    return true;
}

// 에러 메시지에 쓸 트레잇 이름. Source<int>. 아직 정해지지 않은 타입 인자가 있으면 이름만 쓴다
std::string Sema::trait_ref_name(const TraitRef& ref) {
    std::string s = tt_.traits[ref.trait].name;
    if (ref.args.empty()) return s;
    std::string args;
    for (size_t i = 0; i < ref.args.size(); ++i) {
        Type a = tt_.zonk(ref.args[i]);
        if (tt_.has_var(a) || a == Type::Error) return s;
        args += (i ? ", " : "") + type_name(a);
    }
    return s + "<" + args + ">";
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
std::string Sema::bound_help(Type t, const TraitRef& ref) {
    if (t == Type::Unit) return "this expression has no value (type ())";
    if (t.is_array()) return "arrays cannot implement traits; handle the elements one by one";
    if (t.is_fn()) return "function values cannot implement traits";
    // 같은 트레잇을 다른 타입 인자로 구현했다
    std::optional<std::vector<Type>> have = implemented_args(t, ref.trait);
    if (have && !have->empty() && *have != ref.args) {
        return "type '" + type_name(t) + "' implements " + trait_ref_name(TraitRef{ref.trait, *have});
    }
    // 구현은 있는데 그 구현의 제약을 지키지 않는다: @generic(T) for Box<T: Show>와 Box<[int]>
    if (have && !t.is_param()) {
        ImplMatch m = *tt_.match_impl(ref.trait, tt_.zonk(t));
        const ImplDef& impl = tt_.impls[m.impl];
        for (size_t g = 0; g < impl.generics.size(); ++g) {
            for (const TraitRef& b : impl.generics[g].bounds) {
                TraitRef need{b.trait, {}};
                for (Type a : b.args) need.args.push_back(tt_.subst(a, m.args));
                if (satisfies(m.args[g], need)) continue;
                tt_.param_names = &impl.generics;
                std::string pattern = type_name(impl.target);
                tt_.param_names = nullptr;
                return "the implementation for '" + pattern + "' requires " + impl.generics[g].name + ": " +
                       trait_ref_name(need) + ", but " + impl.generics[g].name + " is '" + type_name(m.args[g]) + "'";
            }
        }
    }
    if (t.is_param()) return "add a bound (e.g. " + type_name(t) + ": " + trait_ref_name(ref) + ")";
    if (ref.trait == kEqTrait || ref.trait == kHashTrait) return "";
    return "type '" + type_name(t) + "' needs an implementation of trait '" + tt_.traits[ref.trait].name + "'";
}

// 제네릭 함수·타입의 타입 인자 args가 각 매개변수의 제약을 지켜야 한다는 의무를 남긴다.
// 제약의 타입 인자(I: Source<T>의 T)도 args를 넣어 바꾼다
void Sema::require_bounds(const std::vector<TypeParamInfo>& params, const std::vector<Type>& args, Span span, const std::string& owner) {
    for (size_t i = 0; i < params.size() && i < args.size(); ++i) {
        for (const TraitRef& b : params[i].bounds) {
            std::vector<Type> bargs;
            for (Type a : b.args) bargs.push_back(tt_.subst(a, args));
            obligations_.push_back({args[i], b.trait, std::move(bargs), span, params[i].name + " of " + owner});
        }
    }
    solve_obligations();
}

// 제약의 타입 인자를 구현에서 정한다. count_all<T, I: Source<T>>(words)면 I = Words이고, Words가
// Source<str>를 구현하므로 T = str이다. 한 타입은 같은 트레잇을 한 번만 구현해서 답이 하나다.
// 하나가 정해지면 다른 의무의 타입이 정해질 수 있으므로 더 정할 것이 없을 때까지 되풀이한다
void Sema::solve_obligations() {
    auto open_args = [&](const Obligation& ob) {
        int n = 0;
        for (Type a : ob.args) n += tt_.has_var(tt_.zonk(a)) ? 1 : 0;
        return n;
    };
    bool progress = true;
    while (progress) {
        progress = false;
        for (size_t i = 0; i < obligations_.size(); ++i) {
            int before = open_args(obligations_[i]);
            if (before == 0) continue;
            Type t = tt_.zonk(obligations_[i].type);
            if (t == Type::Error || tt_.has_var(t)) continue;
            std::optional<std::vector<Type>> have = implemented_args(t, obligations_[i].trait);
            if (!have) continue;
            std::vector<Type> want = obligations_[i].args;  // unify가 obligations_를 바꾸지 않지만 복사해 둔다
            for (size_t k = 0; k < want.size() && k < have->size(); ++k) unify(want[k], (*have)[k]);
            if (open_args(obligations_[i]) < before) progress = true;
        }
    }
}

}  // namespace qy::sema
