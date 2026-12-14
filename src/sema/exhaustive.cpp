// 의미 분석: match 빠짐 검사. Sema 클래스 선언은 sema_impl.hpp에 있다.
#include <algorithm>

#include "sema_impl.hpp"

namespace qy::sema {

bool Sema::is_wild(const Pattern* p) {
    if (!p) return true;
    if (std::holds_alternative<WildPat>(p->kind) || std::holds_alternative<UnitPat>(p->kind)) return true;
    if (auto* id = std::get_if<IdentPat>(&p->kind)) return id->variant < 0;
    return false;
}

std::optional<Ctor> Sema::head_ctor(const Pattern* p) {
    if (is_wild(p)) return std::nullopt;
    if (auto* id = std::get_if<IdentPat>(&p->kind)) return Ctor{Ctor::Kind::Variant, id->variant, ""};
    if (auto* v = std::get_if<VariantPat>(&p->kind)) {
        if (v->variant < 0) return std::nullopt;  // 에러가 난 패턴은 와일드카드로 본다
        return Ctor{Ctor::Kind::Variant, v->variant, ""};
    }
    if (auto* l = std::get_if<LitPat>(&p->kind)) {
        if (auto* i = std::get_if<int64_t>(&l->value)) return Ctor{Ctor::Kind::Int, *i, ""};
        if (auto* b = std::get_if<bool>(&l->value)) return Ctor{Ctor::Kind::Bool, *b ? 1 : 0, ""};
        return Ctor{Ctor::Kind::Str, 0, std::get<std::string>(l->value)};
    }
    return std::nullopt;
}

// 생성자 c로 시작하는 행을 펼친다. 와일드카드는 arity개의 와일드카드가 된다
std::vector<Sema::Row> Sema::specialize(const std::vector<Row>& rows, const Ctor& c, size_t arity) {
    std::vector<Row> out;
    for (const Row& r : rows) {
        std::optional<Ctor> h = head_ctor(r[0]);
        Row nr;
        if (!h) {
            nr.assign(arity, nullptr);
        } else if (*h == c) {
            if (auto* v = std::get_if<VariantPat>(&r[0]->kind)) {
                for (const Pattern& a : v->args) nr.push_back(&a);
            }
            nr.resize(arity, nullptr);
        } else {
            continue;
        }
        nr.insert(nr.end(), r.begin() + 1, r.end());
        out.push_back(std::move(nr));
    }
    return out;
}

// 첫 열의 | 패턴을 여러 행으로 푼다
std::vector<Sema::Row> Sema::expand_or(const std::vector<Row>& rows) {
    std::vector<Row> out;
    for (const Row& r : rows) {
        if (r.empty() || !r[0] || !std::holds_alternative<OrPat>(r[0]->kind)) {
            out.push_back(r);
            continue;
        }
        for (const Pattern& alt : std::get<OrPat>(r[0]->kind).alts) {
            Row nr = r;
            nr[0] = &alt;
            for (Row& x : expand_or({nr})) out.push_back(std::move(x));
        }
    }
    return out;
}

std::string Sema::ctor_text(Type t, const Ctor& c, const std::vector<std::string>& subs) {
    switch (c.kind) {
        case Ctor::Kind::Bool: return c.i ? "true" : "false";
        case Ctor::Kind::Int: return std::to_string(c.i);
        case Ctor::Kind::Str: return "\"" + c.s + "\"";
        case Ctor::Kind::Variant: {
            std::string s = variant_display(tt_.inst(t).decl, static_cast<int>(c.i));
            if (subs.empty()) return s;
            s += "(";
            for (size_t i = 0; i < subs.size(); ++i) s += (i ? ", " : "") + subs[i];
            return s + ")";
        }
    }
    return "_";
}

std::vector<Type> Sema::ctor_types(Type t, const Ctor& c) {
    if (c.kind == Ctor::Kind::Variant && t.is_enum()) return tt_.payload_types(t, static_cast<int>(c.i));
    return {};
}

// q가 rows에 대해 쓸모 있으면(rows가 잡지 못하는 값이 q에 걸리면) 그런 값의 예를 돌려준다
std::optional<std::vector<std::string>> Sema::useful(std::vector<Row> rows, const std::vector<Type>& types, Row q) {
    if (q.empty()) {
        if (rows.empty()) return std::vector<std::string>{};
        return std::nullopt;
    }
    if (q[0] && std::holds_alternative<OrPat>(q[0]->kind)) {
        for (const Pattern& alt : std::get<OrPat>(q[0]->kind).alts) {
            Row nq = q;
            nq[0] = &alt;
            if (auto w = useful(rows, types, nq)) return w;
        }
        return std::nullopt;
    }
    rows = expand_or(rows);
    Type t = tt_.zonk(types[0]);
    std::vector<Type> rest_types(types.begin() + 1, types.end());

    auto try_ctor = [&](const Ctor& c, const Row& sub_q) -> std::optional<std::vector<std::string>> {
        std::vector<Type> sub = ctor_types(t, c);
        std::vector<Row> srows = specialize(rows, c, sub.size());
        std::vector<Type> ntypes = sub;
        ntypes.insert(ntypes.end(), rest_types.begin(), rest_types.end());
        Row nq = sub_q;
        nq.resize(sub.size(), nullptr);
        nq.insert(nq.end(), q.begin() + 1, q.end());
        auto w = useful(srows, ntypes, nq);
        if (!w) return std::nullopt;
        std::vector<std::string> subs(w->begin(), w->begin() + static_cast<long>(sub.size()));
        std::vector<std::string> out{ctor_text(t, c, subs)};
        out.insert(out.end(), w->begin() + static_cast<long>(sub.size()), w->end());
        return out;
    };

    if (std::optional<Ctor> c = head_ctor(q[0])) {
        Row sub_q;
        if (auto* v = std::get_if<VariantPat>(&q[0]->kind)) {
            for (const Pattern& a : v->args) sub_q.push_back(&a);
        }
        return try_ctor(*c, sub_q);
    }

    // q가 와일드카드: 첫 열에 나온 생성자들이 모든 경우를 덮는지 본다
    std::vector<Ctor> all;
    if (t.is_enum()) {
        for (size_t v = 0; v < tt_.edef(t).variants.size(); ++v) all.push_back({Ctor::Kind::Variant, static_cast<int64_t>(v), ""});
    } else if (t == Type::Bool) {
        all = {{Ctor::Kind::Bool, 1, ""}, {Ctor::Kind::Bool, 0, ""}};
    }
    std::vector<Ctor> seen;
    for (const Row& r : rows) {
        if (auto h = head_ctor(r[0])) {
            if (std::find(seen.begin(), seen.end(), *h) == seen.end()) seen.push_back(*h);
        }
    }
    bool complete = !all.empty() && std::all_of(all.begin(), all.end(), [&](const Ctor& c) {
        return std::find(seen.begin(), seen.end(), c) != seen.end();
    });
    if (complete) {
        for (const Ctor& c : all) {
            if (auto w = try_ctor(c, {})) return w;
        }
        return std::nullopt;
    }
    // 덮지 못하면 와일드카드 행만 남긴다 (default matrix)
    std::vector<Row> drows;
    for (const Row& r : rows) {
        if (!head_ctor(r[0])) drows.emplace_back(r.begin() + 1, r.end());
    }
    auto w = useful(drows, rest_types, Row(q.begin() + 1, q.end()));
    if (!w) return std::nullopt;
    std::string missing = "_";
    for (const Ctor& c : all) {
        if (std::find(seen.begin(), seen.end(), c) == seen.end()) {
            std::vector<std::string> subs(ctor_types(t, c).size(), "_");
            missing = ctor_text(t, c, subs);
            break;
        }
    }
    if (all.empty() && !seen.empty()) missing = "_";
    std::vector<std::string> out{missing};
    out.insert(out.end(), w->begin(), w->end());
    return out;
}

void Sema::check_exhaustive(Expr& e, MatchExpr& m, Type scrut) {
    Type t = tt_.zonk(scrut);
    if (tt_.has_var(t)) {
        diag_.error(m.scrutinee->span, "cannot infer the type of the match value", "add a type annotation to the variable");
        return;
    }
    std::vector<Row> rows;
    std::vector<Type> types{t};
    for (MatchArm& arm : m.arms) {
        if (!useful(rows, types, {&arm.pattern})) {
            diag_.warning(arm.pattern.span, "unreachable match arm", "earlier arms already cover every case here");
        }
        if (!arm.guard) rows.push_back({&arm.pattern});
    }
    if (auto w = useful(rows, types, {nullptr})) {
        diag_.error(m.arms.empty() ? e.span : m.scrutinee->span,
                    "match does not cover every case (missing: " + (*w)[0] + ")",
                    "add an arm for the missing case, or handle the rest with _ => ...");
    }
}

}  // namespace qy::sema
