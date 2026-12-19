// 의미 분석: 이름 해석: 최상위 이름, 모듈, 타입 표기, 이름 경로. Sema 클래스 선언은 sema_impl.hpp에 있다.
#include <algorithm>

#include "sema_impl.hpp"

namespace qy::sema {

// 이름을 쓴 곳과 그 선언을 기록한다 (Program::name_refs). 같은 곳을 여러 번 기록해도 된다
void Sema::note_ref(Span use, std::optional<Span> def) {
    if (def && use.end > use.start) {
        prog_.name_refs.push_back({use, *def});
        warn_deprecated(use, *def);
    }
}

// 이름을 적은 곳마다 부른다(note_ref). @deprecated가 붙은 선언을 가리키면 경고한다.
// @deprecated가 붙은 선언 안에서는 경고하지 않는다. 옛 타입의 메서드는 반환 타입과 리터럴에
// 그 타입을 적을 수밖에 없고, 옛 함수가 다른 옛 함수를 부르는 것은 함께 사라질 코드다
void Sema::warn_deprecated(Span use, Span def) {
    auto it = deprecated_.find(def.start);
    if (it == deprecated_.end()) return;
    if (deprecated_scope_ || (fn_ && in_deprecated_fn(*fn_))) return;
    if (!deprecated_warned_.insert(use.start).second) return;
    diag_.warning(use, it->second.what + " is deprecated", it->second.message);
}

// @deprecated가 붙은 함수·메서드, 또는 @deprecated가 붙은 구조체·열거형·트레잇의 메서드
bool Sema::in_deprecated_fn(const FnDecl& fn) const {
    auto has = [](const std::vector<Attribute>& attrs) { return has_attribute(attrs, "deprecated"); };
    if (has(fn.attributes)) return true;
    switch (fn.owner_kind) {
        case OwnerKind::Struct: return has(prog_.structs[fn.owner_decl].attributes);
        case OwnerKind::Enum: return has(prog_.enums[fn.owner_decl].attributes);
        case OwnerKind::Trait: return has(prog_.traits[fn.owner_decl].attributes);
        default: return false;
    }
}

// 선언의 이름 위치. 기본 제공 트레잇(Eq, Hash)처럼 소스에 없으면 nullopt
std::optional<Span> Sema::path_def(const PathRes& p) const {
    switch (p.kind) {
        case PathRes::Kind::Module: {
            uint32_t base = prog_.modules[p.id].source_base;
            return Span{base, base};
        }
        case PathRes::Kind::Struct: return tt_.structs[p.id].name_span;
        case PathRes::Kind::Enum: return tt_.enums[p.id].name_span;
        case PathRes::Kind::Trait:
            if (tt_.traits[p.id].module < 0) return std::nullopt;
            return tt_.traits[p.id].name_span;
        case PathRes::Kind::Fn: return prog_.fns[p.id].name_span;
        case PathRes::Kind::Variant: return tt_.enums[p.id].variants[p.variant].span;
        case PathRes::Kind::Error: return std::nullopt;
    }
    return std::nullopt;
}

std::optional<Span> Sema::item_def(const Item& item) { return path_def(item_path(item, "")); }

// 지금 모듈에서 보이는 최상위 이름: 자기 모듈, 이름으로 가져온 선언, 그다음 prelude
const Item* Sema::find_item(const std::string& name) const {
    if (auto it = items_[module_].find(name); it != items_[module_].end()) return &it->second;
    if (auto it = imported_[module_].find(name); it != imported_[module_].end()) return &it->second;
    if (auto it = prelude_.find(name); it != prelude_.end()) return &it->second;
    return nullptr;
}

bool Sema::item_exported(const Item& item) const {
    switch (item.kind) {
        case Item::Kind::Struct: return tt_.structs[item.id].exported;
        case Item::Kind::Enum: return tt_.enums[item.id].exported;
        case Item::Kind::Trait: return tt_.traits[item.id].exported;
        case Item::Kind::Fn: return prog_.fns[item.id].exported;
    }
    return false;
}

// 구조체·열거형의 필드나 메서드를 지금 모듈에서 쓸 수 있는가. export했거나 선언한 모듈 안이면 쓴다
bool Sema::member_visible(int decl_module, bool exported) const { return exported || decl_module == module_; }

// 비공개 필드·메서드 에러의 도움말
std::string Sema::private_help(int decl_module) const {
    return "without 'export' it can only be used in module '" + prog_.modules[decl_module].path + "'";
}

// 지금 모듈에서 쓸 수 있는 메서드 이름 (이름 제안용)
std::vector<std::string> Sema::visible_method_names(const std::unordered_map<std::string, int>& methods) const {
    std::vector<std::string> names;
    for (const auto& [name, fn] : methods) {
        if (member_visible(prog_.fns[fn].module, prog_.fns[fn].exported)) names.push_back(name);
    }
    std::sort(names.begin(), names.end());
    return names;
}

// 다른 모듈의 선언. 없거나 공개되지 않았으면 에러를 보고하고 nullopt
std::optional<Item> Sema::module_item(int module, const std::string& name, Span span) {
    const Module& m = prog_.modules[module];
    auto it = items_[module].find(name);
    if (it == items_[module].end()) {
        diag_.error(span, "module '" + m.name + "' has no declaration '" + name + "'",
                    suggestion(name, keys_of(items_[module])));
        return std::nullopt;
    }
    if (!item_exported(it->second)) {
        diag_.error(span, "declaration is not exported: '" + name + "'",
                    "add export before the declaration in module '" + m.path + "' to use it");
        return std::nullopt;
    }
    return it->second;
}

std::optional<int> Sema::find_module(const std::string& alias) const {
    auto it = imports_[module_].find(alias);
    if (it == imports_[module_].end()) return std::nullopt;
    return it->second;
}

// 트레잇 이름과 타입 인자 → 트레잇 참조. Source<int>, Show. 틀렸으면 에러를 보고하고 nullopt.
// 타입 인자는 지금 문맥(ctx_)의 타입 매개변수를 쓸 수 있다
std::optional<TraitRef> Sema::resolve_trait(const TypeExpr& t) {
    if (t.name == kCompletionName) {
        complete_traits(t.qual);
        return std::nullopt;
    }
    std::optional<int> trait;
    if (t.qual.empty() && t.name == "Eq") trait = kEqTrait;
    if (t.qual.empty() && t.name == "Hash") trait = kHashTrait;
    if (!trait) trait = resolve_trait_name(t);
    if (!trait) return std::nullopt;
    const TraitDef& def = tt_.traits[*trait];
    if (t.args.size() != def.generics.size()) {
        diag_.error(t.span, "trait '" + t.name + "': expected " + count_text(def.generics.size(), "type argument") +
                                ", found " + std::to_string(t.args.size()));
        return std::nullopt;
    }
    TraitRef ref{*trait, {}};
    for (const TypeExpr& a : t.args) {
        Type r = resolve_type(a);
        if (r == Type::Error) return std::nullopt;
        ref.args.push_back(r);
    }
    return ref;
}

// 트레잇 이름 → 트레잇 번호. 없으면 에러를 보고하고 nullopt
std::optional<int> Sema::resolve_trait_name(const TypeExpr& t) {
    std::optional<Item> item;
    if (!t.qual.empty()) {
        auto m = find_module(t.qual);
        if (!m) {
            diag_.error(t.span, "unknown module '" + t.qual + "'", suggestion(t.qual, keys_of(imports_[module_])));
            return std::nullopt;
        }
        item = module_item(*m, t.name, t.span);
        if (!item) return std::nullopt;
    } else if (const Item* found = find_item(t.name)) {
        item = *found;
    }
    if (!item) {
        std::vector<std::string> names = {"Eq", "Hash"};
        for (const auto* table : {&items_[module_], &imported_[module_]}) {
            for (const auto& [n, it] : *table) {
                if (it.kind == Item::Kind::Trait) names.push_back(n);
            }
        }
        diag_.error(t.span, "unknown trait '" + t.name + "'", suggestion(t.name, names));
        return std::nullopt;
    }
    if (item->kind != Item::Kind::Trait) {
        diag_.error(t.span, "not a trait: '" + t.name + "'");
        return std::nullopt;
    }
    note_ref(t.span, item_def(*item));
    return item->id;
}

// 반환 타입 자리에서만 !를 받는다. !인 값은 만들 수 없으므로 변수, 매개변수, 배열 원소의 타입으로는
// 쓸 데가 없고, 코드 생성에서 크기가 없는 타입을 따로 다루지 않아도 된다
Type Sema::resolve_ret_type(const TypeExpr& t) { return t.is_never ? Type::Never : resolve_type(t); }

Type Sema::resolve_type(const TypeExpr& t) {
    if (t.name == kCompletionName) {
        complete_types(t.qual);
        return Type::Error;
    }
    if (t.is_unit) return Type::Unit;
    if (t.is_never) {
        diag_.error(t.span, "'!' can only be used as a return type");
        return Type::Error;
    }
    if (t.is_fn) {
        FnSig sig;
        for (size_t i = 0; i < t.args.size(); ++i) {
            Type p = resolve_type(t.args[i]);
            if (p == Type::Error) return Type::Error;
            sig.params.push_back(p);
            sig.muts.push_back(t.muts[i]);
        }
        if (t.elem) {
            sig.ret = resolve_ret_type(*t.elem);
            if (sig.ret == Type::Error) return Type::Error;
        }
        return tt_.fn_of(std::move(sig));
    }
    if (t.elem) {
        Type elem = resolve_type(*t.elem);
        return elem == Type::Error ? Type::Error : tt_.array_of(elem);
    }
    auto no_args = [&](Type r) {
        if (!t.args.empty()) diag_.error(t.span, "type '" + t.name + "' does not take type arguments");
        return r;
    };
    if (t.qual.empty()) {
        if (ctx_) {
            for (size_t i = 0; i < ctx_->size(); ++i) {
                if ((*ctx_)[i].name == t.name) {
                    note_ref(t.span, (*ctx_)[i].span);
                    return no_args(Type(Type::Kind::Param, static_cast<int32_t>(i)));
                }
            }
        }
        if (t.name == "int") return no_args(Type::Int);
        if (auto it = int_type_named(t.name)) return no_args(*it);
        if (t.name == "f32") return no_args(Type::F32);
        if (t.name == "f64") return no_args(Type::F64);
        if (t.name == "bool") return no_args(Type::Bool);
        if (t.name == "str") return no_args(Type::Str);
    }

    std::optional<Item> item;
    if (!t.qual.empty()) {
        auto m = find_module(t.qual);
        if (!m) {
            diag_.error(t.span, "unknown module '" + t.qual + "'", suggestion(t.qual, keys_of(imports_[module_])));
            return Type::Error;
        }
        item = module_item(*m, t.name, t.span);
        if (!item) return Type::Error;
    } else if (const Item* found = find_item(t.name)) {
        item = *found;
    }

    if (!item || item->kind == Item::Kind::Fn) {
        std::vector<std::string> names = {"int", "bool", "str"};
        for (const IntTypeName& n : kIntTypes) names.push_back(n.name);
        for (const IntTypeName& n : kFloatTypes) names.push_back(n.name);
        for (const auto* table : {&items_[module_], &imported_[module_]}) {
            for (const auto& [n, it] : *table) {
                if (it.kind == Item::Kind::Struct || it.kind == Item::Kind::Enum) names.push_back(n);
            }
        }
        for (const auto& [n, it] : prelude_) names.push_back(n);
        if (ctx_) {
            for (const TypeParamInfo& p : *ctx_) names.push_back(p.name);
        }
        std::string help = suggestion(t.name, names);
        if (help.empty() && impl_head_) help = "to implement for every type, declare it with @generic(" + t.name + ")";
        diag_.error(t.span, "unknown type '" + t.name + "' (available: int, i8-i64, u8-u64, f32, f64, bool, str, [type], struct and enum names)",
                    help);
        return Type::Error;
    }
    if (item->kind == Item::Kind::Trait) {
        diag_.error(t.span, "a trait cannot be used as a type: '" + t.name + "'",
                    "use it as a type parameter bound (e.g. fn f<T: " + t.name + ">(x: T))");
        return Type::Error;
    }
    note_ref(t.span, item_def(*item));
    bool is_enum = item->kind == Item::Kind::Enum;
    const std::vector<TypeParamInfo>& generics =
        is_enum ? tt_.enums[item->id].generics : tt_.structs[item->id].generics;
    if (t.args.size() != generics.size()) {
        diag_.error(t.span, "type '" + t.name + "': expected " + count_text(generics.size(), "type argument") +
                                ", found " + std::to_string(t.args.size()));
        return Type::Error;
    }
    std::vector<Type> args;
    for (const TypeExpr& a : t.args) {
        Type r = resolve_type(a);
        if (r == Type::Error) return Type::Error;
        args.push_back(r);
    }
    for (size_t i = 0; i < args.size(); ++i) {
        for (const TraitRef& b : generics[i].bounds) {
            TraitRef need{b.trait, {}};
            for (Type a : b.args) need.args.push_back(tt_.subst(a, args));
            if (!satisfies(args[i], need)) {
                diag_.error(t.args[i].span, "type '" + type_name(args[i]) + "' does not implement " + trait_ref_name(need) +
                                                " (required by " + generics[i].name + " of type '" +
                                                t.name + "')",
                            bound_help(args[i], need));
            }
        }
    }
    return tt_.adt(is_enum, item->id, std::move(args));
}

// 이름 경로를 해석한다. 지역 변수이거나 경로가 아니면 nullopt.
// 경로의 일부가 틀렸으면 에러를 보고하고 Kind::Error를 돌려준다.
std::optional<PathRes> Sema::resolve_path(const Expr& e) {
    if (auto* n = std::get_if<NameExpr>(&e.kind)) {
        if (n->name == "self" || lookup(n->name) != kNoLocal) return std::nullopt;
        std::optional<PathRes> res;
        if (auto m = find_module(n->name)) {
            res = PathRes{PathRes::Kind::Module, *m, -1, n->name};
        } else if (const Item* item = find_item(n->name)) {
            res = item_path(*item, n->name);
        } else if (auto it = bare_variants_.find(n->name); it != bare_variants_.end()) {
            res = PathRes{PathRes::Kind::Variant, it->second.first, it->second.second, n->name};
        }
        if (res) note_ref(e.span, path_def(*res));
        return res;
    }
    auto* f = std::get_if<FieldExpr>(&e.kind);
    if (!f) return std::nullopt;
    std::optional<PathRes> base = resolve_path(*f->base);
    if (!base) return std::nullopt;
    if (base->kind == PathRes::Kind::Error) return base;
    if (f->name == kCompletionName) {  // shapes.|Shape.Circle(1)처럼 경로 가운데를 완성한다
        complete_path(*base);
        return PathRes{PathRes::Kind::Error, -1, -1, ""};
    }
    if (base->kind == PathRes::Kind::Module) {
        std::optional<Item> item = module_item(base->id, f->name, f->name_span);
        if (!item) return PathRes{PathRes::Kind::Error, -1, -1, ""};
        PathRes res = item_path(*item, f->name);
        note_ref(f->name_span, path_def(res));
        return res;
    }
    if (base->kind == PathRes::Kind::Enum) {
        const EnumDef& def = tt_.enums[base->id];
        if (auto it = def.variant_index.find(f->name); it != def.variant_index.end()) {
            PathRes res{PathRes::Kind::Variant, base->id, it->second, def.name + "." + f->name};
            note_ref(f->name_span, path_def(res));
            return res;
        }
    }
    return std::nullopt;
}

PathRes Sema::item_path(const Item& item, const std::string& name) {
    switch (item.kind) {
        case Item::Kind::Struct: return {PathRes::Kind::Struct, item.id, -1, name};
        case Item::Kind::Enum: return {PathRes::Kind::Enum, item.id, -1, name};
        case Item::Kind::Trait: return {PathRes::Kind::Trait, item.id, -1, name};
        case Item::Kind::Fn: return {PathRes::Kind::Fn, item.id, -1, name};
    }
    return {PathRes::Kind::Error, -1, -1, ""};
}

// 보여 줄 변형 이름. Option, Result의 변형은 이름만
std::string Sema::variant_display(int enum_decl, int variant) const {
    const EnumDef& def = tt_.enums[enum_decl];
    if (enum_decl == prog_.option_enum || enum_decl == prog_.result_enum) return def.variants[variant].name;
    return def.name + "." + def.variants[variant].name;
}

}  // namespace qy::sema
