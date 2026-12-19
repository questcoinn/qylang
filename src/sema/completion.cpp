// 의미 분석: 자동 완성. Sema 클래스 선언은 sema_impl.hpp에 있다.
#include "sema_impl.hpp"
#include "lexer.hpp"

namespace qy::sema {

void Sema::add_completion(const std::string& label, Completion::Kind kind, std::string detail) {
    if (label == kCompletionName || label.rfind("__qy_", 0) == 0) return;
    prog_.completions.push_back({label, kind, std::move(detail)});
}

// fn(a: int, b: str) => int. self는 이름만 쓴다
std::string Sema::fn_detail(const FnDecl& fn) const {
    ParamNames names(tt_, &fn.type_params);
    std::string out = "fn(";
    for (size_t i = 0; i < fn.params.size(); ++i) {
        if (i) out += ", ";
        bool is_self = i == 0 && fn.self_kind != SelfKind::None;
        if (fn.params[i].is_mut || (is_self && fn.self_kind == SelfKind::Mut)) out += "mut ";
        out += fn.params[i].name;
        if (!is_self && i < fn.param_types.size()) out += ": " + type_name(fn.param_types[i]);
    }
    out += ")";
    // 아직 추론하지 않은 반환 타입은 보여 주지 않는다
    if (fn.ret_type != Type::Unit && !shallow(fn.ret_type).is_var()) out += " => " + type_name(fn.ret_type);
    return out;
}

std::string Sema::variant_detail(int enum_decl, int variant) const {
    const EnumDef& def = tt_.enums[enum_decl];
    ParamNames names(tt_, &def.generics);
    std::string out = def.name + "." + def.variants[variant].name;
    const std::vector<Type>& payload = def.variants[variant].payload;
    if (payload.empty()) return out;
    out += "(";
    for (size_t i = 0; i < payload.size(); ++i) out += (i ? ", " : "") + type_name(payload[i]);
    return out + ")";
}

void Sema::add_item(const std::string& name, const Item& item) {
    switch (item.kind) {
        case Item::Kind::Struct: add_completion(name, Completion::Kind::Struct, "struct"); break;
        case Item::Kind::Enum: add_completion(name, Completion::Kind::Enum, "enum"); break;
        case Item::Kind::Trait: add_completion(name, Completion::Kind::Trait, "trait"); break;
        case Item::Kind::Fn: add_completion(name, Completion::Kind::Function, fn_detail(prog_.fns[item.id])); break;
    }
}

// 식 자리의 이름: 변수, 이 모듈의 선언, 가져온 이름과 모듈, prelude, 내장 함수
void Sema::complete_names() {
    prog_.completion_found = true;
    for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
        for (const auto& [name, id] : *scope) {
            add_completion(name, Completion::Kind::Variable, type_name(shallow(fn_->locals[id].type)));
        }
    }
    // 익명 함수 안이면 잡을 수 있는 바깥 변수도 보인다
    for (auto f = lambda_frames_.rbegin(); f != lambda_frames_.rend(); ++f) {
        for (auto scope = f->scopes.rbegin(); scope != f->scopes.rend(); ++scope) {
            for (const auto& [name, id] : *scope) {
                add_completion(name, Completion::Kind::Variable, type_name(shallow(f->outer->locals[id].type)));
            }
        }
    }
    for (const auto* table : {&items_[module_], &imported_[module_], &prelude_}) {
        for (const auto& [name, item] : *table) {
            if (item.kind != Item::Kind::Trait) add_item(name, item);  // 트레잇 이름은 식에 쓸 수 없다
        }
    }
    for (const auto& [alias, m] : imports_[module_]) add_completion(alias, Completion::Kind::Module, prog_.modules[m].path);
    for (const auto& [name, v] : bare_variants_) {
        add_completion(name, Completion::Kind::Variant, variant_detail(v.first, v.second));
    }
    for (const std::string& name : kBuiltinFns) add_completion(name, Completion::Kind::Function, "fn(message: str)");
    for (std::string_view kw : keyword_names()) add_completion(std::string(kw), Completion::Kind::Keyword);
}

// 타입 자리: 기본 타입, 타입 매개변수, 구조체와 열거형, 모듈. qual이 있으면 그 모듈의 공개 타입
void Sema::complete_types(const std::string& qual) {
    prog_.completion_found = true;
    auto add_types = [&](const std::unordered_map<std::string, Item>& table, bool exported_only) {
        for (const auto& [name, item] : table) {
            if ((item.kind == Item::Kind::Struct || item.kind == Item::Kind::Enum) &&
                (!exported_only || item_exported(item))) {
                add_item(name, item);
            }
        }
    };
    if (!qual.empty()) {
        if (auto m = find_module(qual)) add_types(items_[*m], true);
        return;
    }
    for (const char* name : {"int", "bool", "str", "f32", "f64"}) add_completion(name, Completion::Kind::Type);
    for (const IntTypeName& n : kIntTypes) add_completion(n.name, Completion::Kind::Type);
    if (ctx_) {
        for (const TypeParamInfo& p : *ctx_) add_completion(p.name, Completion::Kind::TypeParam);
    }
    for (const auto* table : {&items_[module_], &imported_[module_], &prelude_}) add_types(*table, false);
    for (const auto& [alias, m] : imports_[module_]) add_completion(alias, Completion::Kind::Module, prog_.modules[m].path);
}

void Sema::complete_traits(const std::string& qual) {
    prog_.completion_found = true;
    auto add_traits = [&](const std::unordered_map<std::string, Item>& table, bool exported_only) {
        for (const auto& [name, item] : table) {
            if (item.kind == Item::Kind::Trait && (!exported_only || item_exported(item))) add_item(name, item);
        }
    };
    if (!qual.empty()) {
        if (auto m = find_module(qual)) add_traits(items_[*m], true);
        return;
    }
    add_completion("Eq", Completion::Kind::Trait, "trait");
    add_completion("Hash", Completion::Kind::Trait, "trait");
    for (const auto* table : {&items_[module_], &imported_[module_], &prelude_}) add_traits(*table, false);
}

// 점 뒤: 앞이 경로(모듈, 타입 이름)면 complete_path, 값이면 그 타입의 필드와 메서드
void Sema::complete_after_dot(FieldExpr& f) {
    if (std::optional<PathRes> base = resolve_path(*f.base)) {
        complete_path(*base);
        return;
    }
    prog_.completion_found = true;
    complete_members(default_int(check_expr(*f.base)));
}

// 경로 뒤의 점: 모듈이면 공개 선언, 열거형이면 변형과 정적 메서드, 구조체면 정적 메서드
void Sema::complete_path(const PathRes& base) {
    prog_.completion_found = true;
    auto add_static = [&](const std::unordered_map<std::string, int>& methods) {
        for (const auto& [name, fn] : methods) {
            const FnDecl& f = prog_.fns[fn];
            if (f.self_kind == SelfKind::None && member_visible(f.module, f.exported)) {
                add_completion(name, Completion::Kind::Method, fn_detail(f));
            }
        }
    };
    switch (base.kind) {
        case PathRes::Kind::Module:
            for (const auto& [name, item] : items_[base.id]) {
                if (item_exported(item)) add_item(name, item);
            }
            break;
        case PathRes::Kind::Enum: {
            const EnumDef& def = tt_.enums[base.id];
            for (size_t v = 0; v < def.variants.size(); ++v) {
                add_completion(def.variants[v].name, Completion::Kind::Variant,
                               variant_detail(base.id, static_cast<int>(v)));
            }
            add_static(def.methods);
            break;
        }
        case PathRes::Kind::Struct: add_static(tt_.structs[base.id].methods); break;
        default: break;
    }
}

void Sema::complete_members(Type t) {
    t = shallow(t);
    if (t.is_param() && ctx_) {
        for (const TraitRef& b : (*ctx_)[t.id].bounds) {
            for (const auto& [name, fn] : tt_.traits[b.trait].methods) {
                add_completion(name, Completion::Kind::Method, fn >= 0 ? fn_detail(prog_.fns[fn]) : "fn(self) => int");
            }
        }
        return;
    }
    if (t.is_struct()) {
        const StructDef& def = tt_.sdef(t);
        for (size_t i = 0; i < def.fields.size(); ++i) {
            if (!member_visible(def.module, def.fields[i].exported)) continue;
            add_completion(def.fields[i].name, Completion::Kind::Field,
                           type_name(tt_.field_type(t, static_cast<int>(i))));
        }
    }
    if (t.is_adt()) {
        const auto& methods = t.is_enum() ? tt_.edef(t).methods : tt_.sdef(t).methods;
        for (const auto& [name, fn] : methods) {
            const FnDecl& f = prog_.fns[fn];
            if (f.self_kind != SelfKind::None && member_visible(f.module, f.exported)) {
                add_completion(name, Completion::Kind::Method, fn_detail(f));
            }
        }
    }
    for (const ImplDef& impl : tt_.impls) {
        if (!impl_args(impl, t, true)) continue;
        for (const auto& [name, fn] : impl.methods) add_completion(name, Completion::Kind::Method, fn_detail(prog_.fns[fn]));
    }
    for (const std::string& name : builtin_method_names(t)) {
        std::string detail;
        if (auto sig = builtin_method(t, name)) {
            detail = "fn(self";
            for (Type p : sig->params) detail += ", " + type_name(p);
            detail += ")";
            if (sig->ret != Type::Unit) detail += " => " + type_name(sig->ret);
        } else if (t == Type::Str && name == "find" && prog_.str_find_fn != kNoFn) {
            // prelude의 __qy_str_find(s, 조건)이다. 첫 매개변수가 받는 값(self)이다
            const FnDecl& f = prog_.fns[prog_.str_find_fn];
            detail = "fn(self, " + type_name(f.param_types[1]) + ") => " + type_name(f.ret_type);
        }
        add_completion(name, Completion::Kind::Method, detail);
    }
}

}  // namespace qy::sema
