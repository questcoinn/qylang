// 의미 분석: match와 패턴. Sema 클래스 선언은 sema_impl.hpp에 있다.
#include "sema_impl.hpp"

namespace qy::sema {

Type Sema::check(Expr& e, MatchExpr& m) {
    Type hint = hint_;
    Type scrut = shallow(check_expr(*m.scrutinee));
    Type result = Type::Never;
    bool result_error = false;
    Type first_value = Type::Error;  // 처음 값을 만든 팔의 타입 (에러 메시지용)
    for (MatchArm& arm : m.arms) {
        scopes_.emplace_back();
        std::unordered_map<std::string, LocalId> bindings;
        bind_mode_ = BindMode::Declare;
        pat_bindings_ = &bindings;
        check_pattern(arm.pattern, scrut);
        pat_bindings_ = nullptr;
        if (arm.guard) {
            check_expr(*arm.guard);
            expect_type(*arm.guard, Type::Bool, "match guard");
        }
        Type body_hint = is_value_type(shallow(result)) ? result : hint;
        Type t = shallow(check_expr(*arm.body, body_hint));
        scopes_.pop_back();
        if (t == Type::Error) {
            result_error = true;
        } else if (t != Type::Never) {
            if (result == Type::Never) {
                result = t;
                first_value = t;
            } else if (!unify(t, result)) {
                diag_.error(arm.body->span, "match arms have different types (earlier arm: " + type_name(first_value) +
                                                ", this arm: " + type_name(t) + ")");
                result_error = true;
            }
        }
    }
    if (!skip(scrut)) check_exhaustive(e, m, scrut);
    if (scrut == Type::Never) return Type::Never;
    if (m.arms.empty()) return Type::Never;
    return result_error ? Type::Error : result;
}

// 패턴을 expected 타입의 값에 맞춰 검사하고 변수를 선언한다
void Sema::check_pattern(Pattern& p, Type expected) {
    p.type = expected;
    Type t = shallow(expected);
    std::visit(
        [&](auto& k) {
            using K = std::decay_t<decltype(k)>;
            if constexpr (std::is_same_v<K, WildPat>) {
            } else if constexpr (std::is_same_v<K, UnitPat>) {
                if (!skip(t) && !unify(t, Type::Unit)) {
                    diag_.error(p.span, "pattern type mismatch (value: " + type_name(t) + ", pattern: ())");
                }
            } else if constexpr (std::is_same_v<K, LitPat>) {
                Type lit = std::holds_alternative<int64_t>(k.value)  ? Type::Int
                           : std::holds_alternative<bool>(k.value) ? Type::Bool
                                                                    : Type::Str;
                if (lit == Type::Int) {
                    int_pats_.push_back(&p);
                    if (int_like(t)) return;
                    if (t.is_var()) {
                        unify(t, fresh_int(p.span));
                        return;
                    }
                }
                if (!skip(t) && !unify(t, lit)) {
                    diag_.error(p.span, "pattern type mismatch (value: " + type_name(t) + ", pattern: " + type_name(lit) + ")");
                }
            } else if constexpr (std::is_same_v<K, IdentPat>) {
                if (auto it = bare_variants_.find(k.name); it != bare_variants_.end()) {
                    const VariantDef& v = tt_.enums[it->second.first].variants[it->second.second];
                    note_ref(p.span, v.span);
                    if (!v.payload.empty()) {
                        diag_.error(p.span, "the pattern must list the values of variant '" + k.name + "' (e.g. " + k.name + "(_))");
                        return;
                    }
                    if (match_enum_type(p, t, it->second.first)) k.variant = it->second.second;
                    return;
                }
                bind_name(p, k, expected);
            } else if constexpr (std::is_same_v<K, VariantPat>) {
                check_variant_pattern(p, k, t);
            } else if constexpr (std::is_same_v<K, OrPat>) {
                check_or_pattern(k, expected);
            }
        },
        p.kind);
}

void Sema::bind_name(Pattern& p, IdentPat& k, Type type) {
    auto& bindings = *pat_bindings_;
    if (bind_mode_ == BindMode::Rebind) {
        auto it = bindings.find(k.name);
        if (it == bindings.end()) {
            diag_.error(p.span, "all alternatives joined with '|' must bind the same variables: '" + k.name + "'");
            return;
        }
        k.local = it->second;
        rebound_.insert(k.name);
        if (!unify(fn_->locals[it->second].type, type)) {
            diag_.error(p.span, "variable '" + k.name + "' has different types in alternatives joined with '|'");
        }
        return;
    }
    if (bindings.count(k.name)) {
        diag_.error(p.span, "the same name is bound twice in the pattern: '" + k.name + "'");
        return;
    }
    k.local = declare(k.name, p.span, type, false, false);
    pattern_locals_.insert(k.local);
    bindings[k.name] = k.local;
}

void Sema::check_or_pattern(OrPat& o, Type expected) {
    BindMode saved = bind_mode_;
    auto before = *pat_bindings_;
    for (size_t i = 0; i < o.alts.size(); ++i) {
        if (i == 0) {
            check_pattern(o.alts[i], expected);
            continue;
        }
        bind_mode_ = BindMode::Rebind;
        rebound_.clear();
        check_pattern(o.alts[i], expected);
        for (const auto& [name, id] : *pat_bindings_) {
            if (!before.count(name) && !rebound_.count(name)) {
                diag_.error(o.alts[i].span, "all alternatives joined with '|' must bind the same variables: '" + name + "'");
            }
        }
        bind_mode_ = saved;
    }
}

// 패턴이 enum_decl 열거형 값에 맞는지. 맞으면 true
bool Sema::match_enum_type(const Pattern& p, Type t, int enum_decl) {
    t = default_int(t);
    if (skip(t)) return true;
    if (t.is_var()) {
        const EnumDef& def = tt_.enums[enum_decl];
        unify(t, tt_.enum_of(enum_decl, fresh_args(def.generics, p.span, "enum '" + def.name + "'")));
        return true;
    }
    if (t.is_enum() && tt_.inst(t).decl == enum_decl) return true;
    diag_.error(p.span, "pattern type mismatch (value: " + type_name(t) + ", pattern: " + tt_.enums[enum_decl].name + ")");
    return false;
}

void Sema::check_variant_pattern(Pattern& p, VariantPat& vp, Type t) {
    // 경로 해석: Some, Shape.Circle, shapes.Shape.Circle
    int enum_decl = -1;
    int variant = -1;
    if (vp.path.size() == 1) {
        if (auto it = bare_variants_.find(vp.path[0]); it != bare_variants_.end()) {
            enum_decl = it->second.first;
            variant = it->second.second;
        } else {
            diag_.error(vp.path_span, "unknown variant '" + vp.path[0] + "'",
                        "qualify it with the enum name (e.g. Shape." + vp.path[0] + ")");
        }
    } else {
        std::optional<Item> item;
        const std::string& enum_name = vp.path[vp.path.size() - 2];
        if (vp.path.size() == 3) {
            if (auto m = find_module(vp.path[0])) {
                item = module_item(*m, enum_name, vp.path_span);
            } else {
                diag_.error(vp.path_span, "unknown module '" + vp.path[0] + "'");
            }
        } else if (vp.path.size() == 2) {
            if (const Item* found = find_item(enum_name)) {
                item = *found;
            } else {
                diag_.error(vp.path_span, "unknown enum '" + enum_name + "'");
            }
        } else {
            diag_.error(vp.path_span, "pattern path is too long");
        }
        if (item && item->kind != Item::Kind::Enum) {
            diag_.error(vp.path_span, "not an enum: '" + enum_name + "'");
            item.reset();
        }
        if (item) {
            const EnumDef& def = tt_.enums[item->id];
            auto it = def.variant_index.find(vp.path.back());
            if (it == def.variant_index.end()) {
                std::vector<std::string> names;
                for (const VariantDef& v : def.variants) names.push_back(v.name);
                diag_.error(vp.path_span, "enum '" + def.name + "' has no variant '" + vp.path.back() + "'",
                            suggestion(vp.path.back(), names));
            } else {
                enum_decl = item->id;
                variant = it->second;
            }
        }
    }
    if (enum_decl >= 0) note_ref(vp.path_span, tt_.enums[enum_decl].variants[variant].span);
    if (enum_decl < 0 || !match_enum_type(p, t, enum_decl)) {
        for (Pattern& a : vp.args) check_pattern(a, Type::Error);
        return;
    }
    vp.variant = variant;
    t = shallow(t);
    std::string shown = variant_display(enum_decl, variant);
    std::vector<Type> payload =
        t.is_enum() ? tt_.payload_types(t, variant) : std::vector<Type>(tt_.enums[enum_decl].variants[variant].payload.size(), Type::Error);
    if (!vp.has_parens && !payload.empty()) {
        diag_.error(p.span, "the pattern must list the values of variant '" + shown + "' (e.g. " + shown + "(_))");
        return;
    }
    if (vp.has_parens && vp.args.size() != payload.size()) {
        diag_.error(p.span, "variant '" + shown + "': expected " + count_text(payload.size(), "value") + ", pattern has " +
                                std::to_string(vp.args.size()));
        for (Pattern& a : vp.args) check_pattern(a, Type::Error);
        return;
    }
    for (size_t i = 0; i < vp.args.size(); ++i) check_pattern(vp.args[i], payload[i]);
}

}  // namespace qy::sema
