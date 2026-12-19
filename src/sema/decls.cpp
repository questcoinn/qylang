// 의미 분석: 선언 모으기: 이름 표, 타입 선언, impl, 시그니처. Sema 클래스 선언은 sema_impl.hpp에 있다.
#include <algorithm>
#include <functional>

#include "sema_impl.hpp"

namespace qy::sema {

void Sema::declare_items() {
    items_.assign(prog_.modules.size(), {});
    auto add = [&](int module, const std::string& name, Span span, Item item, bool exported) {
        auto& table = items_[module];
        if (name == "int" || name == "bool" || name == "str" || name == "f32" || name == "f64" || int_type_named(name)) {
            if (item.kind == Item::Kind::Struct) {
                diag_.error(span, "a built-in type name cannot be used as a struct name: '" + name + "'");
            } else {
                diag_.error(span, "a built-in type name cannot be used as a name: '" + name + "'");
            }
            return;
        }
        if (auto it = table.find(name); it != table.end()) {
            if (it->second.kind == Item::Kind::Struct && item.kind == Item::Kind::Struct) {
                diag_.error(span, "struct '" + name + "' is already declared");
            } else if (it->second.kind == Item::Kind::Fn && item.kind == Item::Kind::Fn) {
                diag_.error(span, "function '" + name + "' is already declared");
            } else {
                diag_.error(span, "name '" + name + "' is already declared");
            }
            return;
        }
        table[name] = item;
        if (prog_.modules[module].is_prelude && exported) prelude_[name] = item;
    };

    for (size_t i = 0; i < prog_.structs.size(); ++i) {
        const StructDecl& s = prog_.structs[i];
        StructDef def;
        def.name = s.name;
        def.name_span = s.name_span;
        def.module = s.module;
        def.exported = s.exported;
        tt_.structs.push_back(std::move(def));
        add(s.module, s.name, s.name_span, {Item::Kind::Struct, static_cast<int>(i)}, s.exported);
        if (prog_.modules[s.module].is_prelude && s.name == "CharIter") prog_.char_iter_struct = static_cast<int>(i);
    }
    for (size_t i = 0; i < prog_.enums.size(); ++i) {
        const EnumDecl& e = prog_.enums[i];
        EnumDef def;
        def.name = e.name;
        def.name_span = e.name_span;
        def.module = e.module;
        def.exported = e.exported;
        tt_.enums.push_back(std::move(def));
        add(e.module, e.name, e.name_span, {Item::Kind::Enum, static_cast<int>(i)}, e.exported);
    }
    for (size_t i = 0; i < prog_.traits.size(); ++i) {
        const TraitDecl& t = prog_.traits[i];
        int id = static_cast<int>(tt_.traits.size());
        // 트레잇의 타입 매개변수에는 제약을 두지 않는다. 구현이 타입 인자를 정하고, 메서드 선언은 T를 넘기기만 한다
        std::vector<TypeParamInfo> generics;
        for (const GenericParam& g : t.generics) {
            for (const TypeParamInfo& p : generics) {
                if (p.name == g.name) diag_.error(g.span, "duplicate type parameter name: '" + g.name + "'");
            }
            if (!g.bounds.empty()) diag_.error(g.bounds[0].span, "type parameters of a trait cannot have bounds");
            generics.push_back(TypeParamInfo{g.name, g.span, {}});
        }
        tt_.traits.push_back(TraitDef{t.name, t.name_span, t.module, t.exported, std::move(generics), {}});
        trait_ids_.push_back(id);
        if (prog_.modules[t.module].is_prelude && t.name == "Iterator") prog_.iterator_trait = id;
        if (t.name == "Eq" || t.name == "Hash") {
            diag_.error(t.name_span, "a built-in trait name cannot be reused: '" + t.name + "'");
            continue;
        }
        add(t.module, t.name, t.name_span, {Item::Kind::Trait, id}, t.exported);
    }
    for (size_t i = 0; i < prog_.fns.size(); ++i) {
        const FnDecl& fn = prog_.fns[i];
        if (fn.owner_kind != OwnerKind::None) continue;
        bool in_prelude = prog_.modules[fn.module].is_prelude;
        if (in_prelude && fn.name == "__qy_str_find") prog_.str_find_fn = static_cast<FnId>(i);
        // __qy_로 시작하는 이름은 내장 함수와 prelude가 컴파일러를 위해 둔 함수의 몫이다
        if (std::find(kBuiltinFns.begin(), kBuiltinFns.end(), fn.name) != kBuiltinFns.end() ||
            (fn.name.rfind("__qy_", 0) == 0 && !in_prelude)) {
            diag_.error(fn.name_span, "cannot declare a function with the same name as a built-in function: '" + fn.name + "'");
            continue;
        }
        if (fn.name == "main" && fn.module != 0) {
            diag_.error(fn.name_span, "the main function must be in the file being compiled");
        }
        add(fn.module, fn.name, fn.name_span, {Item::Kind::Fn, static_cast<int>(i)}, fn.exported);
    }
}

void Sema::build_import_tables() {
    imports_.assign(prog_.modules.size(), {});
    imported_.assign(prog_.modules.size(), {});
    for (size_t m = 0; m < prog_.modules.size(); ++m) {
        for (const ImportDecl& imp : prog_.modules[m].imports) {
            if (imp.module < 0 || imp.has_names) continue;
            const std::string& alias = prog_.modules[imp.module].name;
            if (imports_[m].count(alias)) {
                diag_.error(imp.span, "a module with this name is already imported: '" + alias + "'");
                continue;
            }
            if (items_[m].count(alias)) {
                diag_.error(imp.span, "a declaration has the same name as an imported module: '" + alias + "'");
            }
            imports_[m][alias] = imp.module;
        }
        for (const ImportDecl& imp : prog_.modules[m].imports) {
            if (imp.module >= 0) note_ref(imp.span, path_def({PathRes::Kind::Module, imp.module, -1, ""}));
        }
        // import a.b.{x, Y}: 이름을 하나씩 가져온다. 모듈 이름을 모두 정한 뒤에 검사한다
        for (const ImportDecl& imp : prog_.modules[m].imports) {
            if (imp.module < 0 || !imp.has_names) continue;
            for (const ImportedName& n : imp.names) {
                std::optional<Item> item = module_item(imp.module, n.name, n.span);
                if (!item) continue;
                note_ref(n.span, item_def(*item));
                if (imported_[m].count(n.name)) {
                    diag_.error(n.span, "this name is already imported: '" + n.name + "'");
                } else if (items_[m].count(n.name)) {
                    diag_.error(n.span, "a declaration has the same name as an imported name: '" + n.name + "'");
                } else if (imports_[m].count(n.name)) {
                    diag_.error(n.span, "this name is the same as an imported module: '" + n.name + "'");
                } else {
                    imported_[m][n.name] = *item;
                }
            }
        }
    }
}

// 구조체·열거형의 타입 매개변수, 필드, 변형
void Sema::resolve_type_decls() {
    // 타입 매개변수를 먼저 모두 정해야 필드가 다른 제네릭 타입의 제약을 검사할 수 있다
    for (size_t i = 0; i < prog_.structs.size(); ++i) {
        deprecated_scope_ = has_attribute(prog_.structs[i].attributes, "deprecated");
        tt_.structs[i].generics = resolve_generics(prog_.structs[i].generics, prog_.structs[i].module, {});
    }
    for (size_t i = 0; i < prog_.enums.size(); ++i) {
        deprecated_scope_ = has_attribute(prog_.enums[i].attributes, "deprecated");
        tt_.enums[i].generics = resolve_generics(prog_.enums[i].generics, prog_.enums[i].module, {});
    }
    deprecated_scope_ = false;
    for (size_t i = 0; i < prog_.structs.size(); ++i) {
        const StructDecl& s = prog_.structs[i];
        module_ = s.module;
        std::vector<TypeParamInfo> generics = tt_.structs[i].generics;
        ctx_ = &generics;
        for (const FieldDecl& f : s.fields) {
            if (tt_.structs[i].field_index.count(f.name)) {
                diag_.error(f.name_span, "field '" + f.name + "' is already declared in this struct");
                continue;
            }
            deprecated_scope_ = has_attribute(s.attributes, "deprecated") || has_attribute(f.attributes, "deprecated");
            Type t = resolve_type(f.type);
            deprecated_scope_ = false;
            StructDef& def = tt_.structs[i];
            def.field_index[f.name] = static_cast<int>(def.fields.size());
            def.fields.push_back(FieldDef{f.name, f.name_span, t, f.exported});
        }
    }
    for (size_t i = 0; i < prog_.enums.size(); ++i) {
        const EnumDecl& e = prog_.enums[i];
        module_ = e.module;
        std::vector<TypeParamInfo> generics = tt_.enums[i].generics;
        ctx_ = &generics;
        for (const VariantDecl& v : e.variants) {
            if (tt_.enums[i].variant_index.count(v.name)) {
                diag_.error(v.name_span, "variant '" + v.name + "' is already declared in this enum");
                continue;
            }
            VariantDef def{v.name, v.name_span, {}};
            deprecated_scope_ = has_attribute(e.attributes, "deprecated") || has_attribute(v.attributes, "deprecated");
            for (const TypeExpr& t : v.payload) def.payload.push_back(resolve_type(t));
            deprecated_scope_ = false;
            EnumDef& ed = tt_.enums[i];
            ed.variant_index[v.name] = static_cast<int>(ed.variants.size());
            ed.variants.push_back(std::move(def));
        }
        if (prog_.modules[e.module].is_prelude) {
            if (e.name == "Option") prog_.option_enum = static_cast<int>(i);
            if (e.name == "Result") prog_.result_enum = static_cast<int>(i);
            for (size_t v = 0; v < e.variants.size(); ++v) {
                bare_variants_[e.variants[v].name] = {static_cast<int>(i), static_cast<int>(v)};
            }
        }
    }
    ctx_ = nullptr;
}

std::vector<TypeParamInfo> Sema::resolve_generics(const std::vector<GenericParam>& gs, int module, std::vector<TypeParamInfo> prefix) {
    module_ = module;
    std::vector<TypeParamInfo> out = std::move(prefix);
    size_t first = out.size();
    for (const GenericParam& g : gs) {
        bool dup = false;
        for (const TypeParamInfo& p : out) dup = dup || p.name == g.name;
        if (dup) diag_.error(g.span, "duplicate type parameter name: '" + g.name + "'");
        out.push_back(TypeParamInfo{g.name, g.span, {}});
    }
    // 제약의 타입 인자에는 같은 목록의 다른 매개변수를 쓸 수 있다: <T, I: Source<T>>
    const std::vector<TypeParamInfo>* saved_ctx = ctx_;
    ctx_ = &out;
    for (size_t i = 0; i < gs.size(); ++i) {
        for (const TypeExpr& b : gs[i].bounds) {
            if (auto ref = resolve_trait(b)) out[first + i].bounds.push_back(std::move(*ref));
        }
    }
    ctx_ = saved_ctx;
    return out;
}

// 구조체가 자기 자신을 값으로 담으면 크기가 무한하다. 배열은 내용을 힙에 두고, 자신을 담는 열거형도 코드 생성기가 힙에 두므로 괜찮다.
void Sema::check_recursive_structs() {
    std::vector<int> state(tt_.structs.size(), 0);  // 0: 아직, 1: 방문 중, 2: 끝
    std::vector<int> path;                          // 지금 방문 중인 구조체들
    std::function<void(int)> visit = [&](int id) {
        state[id] = 1;
        path.push_back(id);
        for (const FieldDef& f : tt_.structs[id].fields) {
            if (!f.type.is_struct()) continue;
            int target = tt_.inst(f.type).decl;
            if (state[target] == 1) {
                // 순환을 이루는 구조체들: path에서 target부터 끝까지
                auto from = std::find(path.begin(), path.end(), target);
                std::string cycle;
                for (auto it = from; it != path.end(); ++it) cycle += tt_.structs[*it].name + " → ";
                cycle += tt_.structs[target].name;
                std::string msg = from + 1 == path.end()
                                      ? "struct has infinite size because it contains itself by value (" + cycle + ")"
                                      : "structs have infinite size because they contain each other by value (" + cycle + ")";
                diag_.error(f.span, msg,
                            "wrap the field in an array or Option (e.g. " + f.name + ": Option<" + type_name(f.type) + ">)");
            } else if (state[target] == 0) {
                visit(target);
            }
        }
        path.pop_back();
        state[id] = 2;
    };
    for (size_t i = 0; i < tt_.structs.size(); ++i) {
        if (state[i] == 0) visit(static_cast<int>(i));
    }
}

// for 타입 impl 트레잇: 트레잇과 대상 타입을 정하고 등록한다 (docs/spec/generics.md#트레잇)
void Sema::resolve_impl_targets() {
    impl_ids_.assign(prog_.impls.size(), -1);
    for (size_t i = 0; i < prog_.impls.size(); ++i) {
        const ImplDecl& d = prog_.impls[i];
        module_ = d.module;
        // @generic(T, ...)의 이름이 타입 매개변수다. 잘못 쓴 인자는 check_generic이 이미 알렸다
        std::vector<TypeParamInfo> generics;
        std::vector<Span> generic_spans;
        for (const Attribute& a : d.attributes) {
            if (a.name != "generic") continue;
            for (const AttributeArg& arg : a.args) {
                bool dup = false;
                for (const TypeParamInfo& g : generics) dup = dup || g.name == arg.text;
                if (arg.is_string || dup) continue;
                generics.push_back(TypeParamInfo{arg.text, arg.span, {}});
            }
        }
        ctx_ = &generics;
        impl_head_ = true;
        std::optional<TraitRef> ref = resolve_trait(d.trait);
        Type target = resolve_type(d.target);
        bool bounds_ok = collect_target_bounds(d.target, generics);
        impl_head_ = false;
        ctx_ = nullptr;
        if (!ref || target == Type::Error || !bounds_ok) continue;
        int trait = ref->trait;
        if (trait == kEqTrait || trait == kHashTrait) {
            diag_.error(d.trait.span, "built-in traits cannot be implemented manually: '" + tt_.traits[trait].name + "'");
            continue;
        }
        if (target.is_array() || target.is_fn() || target == Type::Unit || target.is_param()) {
            diag_.error(d.target.span, "traits can only be implemented for int, bool, str, structs, and enums");
            continue;
        }
        // 대상 타입에 나오지 않는 이름은 Box<int>를 보고도 무엇인지 정할 수 없다. 트레잇 인자에만 쓰면
        // 한 타입이 같은 트레잇을 타입 인자마다 따로 구현하는 셈이 되어 "한 번만 구현한다"가 깨진다
        bool all_used = true;
        for (size_t g = 0; g < generics.size(); ++g) {
            std::vector<std::optional<Type>> probe(generics.size());
            tt_.match_target(target, target, probe);  // 대상 타입에 나온 매개변수만 채워진다
            if (probe[g]) continue;
            tt_.param_names = &generics;
            diag_.error(generics[g].span, "type parameter '" + generics[g].name + "' does not appear in the type '" +
                                              type_name(target) + "'",
                        "every name in @generic must be used in the type after 'for'");
            tt_.param_names = nullptr;
            all_used = false;
        }
        if (!all_used) continue;
        int target_module = -1;
        if (target.is_struct()) target_module = tt_.sdef(target).module;
        if (target.is_enum()) target_module = tt_.edef(target).module;
        if (tt_.traits[trait].module != d.module && target_module != d.module) {
            diag_.error(d.span, "either the trait or the type must be declared in this module");
            continue;
        }
        // 한 타입은 같은 트레잇을 한 번만 구현한다. 타입 인자가 달라도 같다. 그래서 두 구현의 대상 타입이
        // 함께 맞는 타입이 있으면 에러다. 제약은 보지 않는다: 보면 다른 모듈에서 구현을 하나 더하는 것만으로
        // 멀리 떨어진 두 구현이 겹칠 수 있다 (docs/spec/generics.md#트레잇)
        bool overlaps = false;
        for (const ImplDef& prev : tt_.impls) {
            if (prev.trait != trait || !tt_.targets_overlap(prev.target, prev.generics.size(), target, generics.size())) {
                continue;
            }
            tt_.param_names = &prev.generics;
            std::string prev_name = type_name(prev.target);
            tt_.param_names = &generics;
            std::string this_name = type_name(target);
            tt_.param_names = nullptr;
            if (prev_name == this_name) {
                bool other_args = prev.trait_args != ref->args;
                diag_.error(d.span, "trait '" + tt_.traits[trait].name + "' is already implemented for type '" + this_name + "'",
                            other_args ? "a type implements a trait only once, even with different type arguments (already: " +
                                             trait_ref_name(TraitRef{trait, prev.trait_args}) + ")"
                                       : "");
            } else {
                diag_.error(d.span, "this implementation of trait '" + tt_.traits[trait].name + "' for '" + this_name +
                                        "' overlaps the implementation for '" + prev_name + "'",
                            "a type implements a trait only once; make the types after 'for' not overlap");
            }
            overlaps = true;
            break;
        }
        if (overlaps) continue;
        impl_ids_[i] = static_cast<int>(tt_.impls.size());
        tt_.impls.push_back(ImplDef{trait, ref->args, target, d.module, {}, std::move(generics)});
    }
}

// 대상 타입에 쓴 제약(Box<T: Display>)을 그 타입 매개변수에 붙인다. 제약은 @generic의 이름에만,
// 이름마다 한 곳에만 쓴다. 에러가 있으면 false
bool Sema::collect_target_bounds(const TypeExpr& t, std::vector<TypeParamInfo>& generics) {
    bool ok = true;
    if (!t.bounds.empty()) {
        int id = -1;
        if (t.qual.empty() && t.args.empty()) {
            for (size_t g = 0; g < generics.size(); ++g) {
                if (generics[g].name == t.name) id = static_cast<int>(g);
            }
        }
        if (id < 0) {
            diag_.error(t.span, "a bound can only be written on a type parameter declared with @generic",
                        "e.g. @generic(T) for Box<T: Display> impl ...");
            ok = false;
        } else if (!generics[id].bounds.empty()) {
            diag_.error(t.span, "bounds of type parameter '" + t.name + "' are already written",
                        "write the bounds at only one place where '" + t.name + "' appears");
            ok = false;
        } else {
            for (const TypeExpr& b : t.bounds) {
                if (auto r = resolve_trait(b)) generics[id].bounds.push_back(std::move(*r));
            }
        }
    }
    for (const TypeExpr& a : t.args) ok = collect_target_bounds(a, generics) && ok;
    if (t.elem) ok = collect_target_bounds(*t.elem, generics) && ok;
    return ok;
}

// 함수와 메서드의 시그니처
void Sema::collect_signatures() {
    for (size_t i = 0; i < prog_.fns.size(); ++i) {
        FnDecl& fn = prog_.fns[i];
        if (fn.is_lambda()) continue;  // 익명 함수의 타입은 본문을 검사하는 자리에서 정한다
        auto id = static_cast<FnId>(i);
        module_ = fn.module;
        deprecated_scope_ = in_deprecated_fn(fn);

        std::vector<TypeParamInfo> owner_params;
        Type self_type = Type::Error;
        if (fn.owner_kind == OwnerKind::Struct) {
            owner_params = tt_.structs[fn.owner_decl].generics;
            self_type = tt_.struct_of(fn.owner_decl, param_args(owner_params.size()));
        } else if (fn.owner_kind == OwnerKind::Enum) {
            owner_params = tt_.enums[fn.owner_decl].generics;
            self_type = tt_.enum_of(fn.owner_decl, param_args(owner_params.size()));
        } else if (fn.owner_kind == OwnerKind::TraitImpl) {
            int impl = impl_ids_[fn.owner_decl];
            if (impl >= 0) {
                owner_params = tt_.impls[impl].generics;  // @generic(T): 메서드의 앞쪽 타입 매개변수가 된다
                self_type = tt_.impls[impl].target;
            }
        } else if (fn.owner_kind == OwnerKind::Trait) {
            owner_params = tt_.traits[trait_ids_[fn.owner_decl]].generics;
        }
        // 트레잇 메서드는 트레잇이 보이는 곳이면 어디서나 쓴다. 트레잇 구현을 따로 공개하지 않는 것과 같다
        if ((fn.owner_kind == OwnerKind::Trait || fn.owner_kind == OwnerKind::TraitImpl) && fn.export_span) {
            diag_.error(*fn.export_span, "trait methods cannot be exported separately",
                        "a trait method can be used wherever the trait is visible; remove 'export'");
        }
        if ((fn.owner_kind == OwnerKind::Trait || fn.owner_kind == OwnerKind::TraitImpl) && !fn.generics.empty()) {
            diag_.error(fn.generics[0].span, "trait methods cannot have type parameters");
        }
        fn.type_params = resolve_generics(fn.generics, fn.module, owner_params);
        fn.self_type = self_type;
        ctx_ = &fn.type_params;

        fn.param_types.clear();
        for (size_t p = 0; p < fn.params.size(); ++p) {
            bool is_self = p == 0 && fn.self_kind != SelfKind::None;
            fn.param_types.push_back(is_self ? self_type : resolve_type(fn.params[p].type));
        }
        fn.ret_type = fn.ret ? resolve_ret_type(*fn.ret) : Type::Unit;
        // export하지 않은 함수와 메서드는 반환 타입을 적지 않으면 본문에서 추론한다.
        // export한 것은 모듈 밖에 보이는 약속이라 적게 한다. 비공개 타입의 메서드도 그 타입의 값을
        // 공개 함수가 돌려주면 밖에서 부를 수 있으므로 같다 (docs/spec/control-flow.md#함수)
        bool private_owner = (fn.owner_kind == OwnerKind::None || fn.owner_kind == OwnerKind::Struct ||
                              fn.owner_kind == OwnerKind::Enum) &&
                             !fn.exported;
        fn.infer_ret = !fn.ret && fn.has_body && private_owner && !(fn.name == "main" && fn.module == 0 && !fn.is_method());
        ctx_ = nullptr;

        switch (fn.owner_kind) {
            case OwnerKind::Struct: {
                StructDef& def = tt_.structs[fn.owner_decl];
                if (def.field_index.count(fn.name)) {
                    diag_.error(fn.name_span, "a method cannot have the same name as a field: '" + fn.name + "'");
                } else if (def.methods.count(fn.name)) {
                    diag_.error(fn.name_span, "method '" + fn.display_name() + "' is already declared");
                } else {
                    def.methods[fn.name] = id;
                }
                break;
            }
            case OwnerKind::Enum: {
                EnumDef& def = tt_.enums[fn.owner_decl];
                if (def.variant_index.count(fn.name)) {
                    diag_.error(fn.name_span, "a method cannot have the same name as a variant: '" + fn.name + "'");
                } else if (def.methods.count(fn.name)) {
                    diag_.error(fn.name_span, "method '" + fn.display_name() + "' is already declared");
                } else {
                    def.methods[fn.name] = id;
                }
                break;
            }
            case OwnerKind::Trait: {
                TraitDef& def = tt_.traits[trait_ids_[fn.owner_decl]];
                if (fn.self_kind == SelfKind::None) {
                    diag_.error(fn.name_span, "trait methods must take self as the first parameter");
                } else if (def.methods.count(fn.name)) {
                    diag_.error(fn.name_span, "method '" + fn.display_name() + "' is already declared");
                } else {
                    def.methods[fn.name] = id;
                }
                break;
            }
            default:
                break;
        }
    }
    deprecated_scope_ = false;
}

// 트레잇 구현의 메서드도 구조체의 필드와 이름이 같을 수 없다 (구조체 자신의 메서드는 collect_signatures가
// 본다). 그래야 p.x(...)가 메서드 호출인지 필드에 담은 함수 호출인지 늘 하나로 정해진다
void Sema::check_field_method_names() {
    for (const ImplDef& impl : tt_.impls) {
        if (!impl.target.is_struct()) continue;
        const StructDef& def = tt_.sdef(impl.target);
        for (const auto& [name, f] : impl.methods) {
            if (def.field_index.count(name)) {
                diag_.error(prog_.fns[f].name_span, "a method cannot have the same name as a field: '" + name + "'");
            }
        }
    }
}

// 트레잇 구현의 메서드가 트레잇 선언과 맞는지 검사한다
void Sema::check_impls() {
    for (size_t i = 0; i < prog_.impls.size(); ++i) {
        int impl = impl_ids_[i];
        if (impl < 0) continue;
        const ImplDecl& d = prog_.impls[i];
        ImplDef& def = tt_.impls[impl];
        const TraitDef& trait = tt_.traits[def.trait];
        for (FnId f : d.methods) {
            const FnDecl& fn = prog_.fns[f];
            auto it = trait.methods.find(fn.name);
            if (it == trait.methods.end()) {
                diag_.error(fn.name_span, "trait '" + trait.name + "' has no method '" + fn.name + "'",
                            suggestion(fn.name, keys_of(trait.methods)));
                continue;
            }
            if (def.methods.count(fn.name)) {
                diag_.error(fn.name_span, "method '" + fn.display_name() + "' is already declared");
                continue;
            }
            // 트레잇 선언의 타입 매개변수(Param)에 구현의 타입 인자를 넣어 비교한다
            const FnDecl& decl = prog_.fns[it->second];
            bool same = decl.self_kind == fn.self_kind && decl.params.size() == fn.params.size() &&
                        tt_.subst(decl.ret_type, def.trait_args) == fn.ret_type;
            for (size_t p = 1; same && p < fn.params.size(); ++p) {
                same = tt_.subst(decl.param_types[p], def.trait_args) == fn.param_types[p] &&
                       decl.params[p].is_mut == fn.params[p].is_mut;
            }
            if (!same) {
                diag_.error(fn.name_span, "method '" + fn.name + "' does not match its declaration in trait '" + trait.name + "'",
                            "trait declaration: " + signature_text(decl, def.trait_args));
            }
            // 타입 자체의 메서드와 이름이 겹치면 x.show()가 어느 쪽인지 정할 수 없다
            bool clash = false;
            if (def.target.is_struct()) clash = tt_.sdef(def.target).methods.count(fn.name) > 0;
            if (def.target.is_enum()) clash = tt_.edef(def.target).methods.count(fn.name) > 0;
            if (clash) {
                diag_.error(fn.name_span, "a trait method has the same name as a method of the type: '" + fn.name + "'");
            }
            def.methods[fn.name] = f;
        }
        std::string missing;
        for (const auto& [name, f] : trait.methods) {
            if (!def.methods.count(name)) missing += (missing.empty() ? "" : ", ") + name;
        }
        if (!missing.empty()) {
            diag_.error(d.span, "missing methods in implementation of trait '" + trait.name + "': " + missing);
        }
    }
}

// trait_args: 트레잇 메서드 선언이면 타입 매개변수에 넣을 구현의 타입 인자
std::string Sema::signature_text(const FnDecl& fn, const std::vector<Type>& trait_args) {
    std::string s = "fn " + fn.name + "(";
    for (size_t i = 0; i < fn.params.size(); ++i) {
        if (i) s += ", ";
        if (i == 0 && fn.self_kind != SelfKind::None) {
            s += fn.self_kind == SelfKind::Mut ? "mut self" : "self";
        } else {
            Type t = trait_args.empty() ? fn.param_types[i] : tt_.subst(fn.param_types[i], trait_args);
            s += (fn.params[i].is_mut ? "mut " : "") + fn.params[i].name + ": " + type_name(t);
        }
    }
    s += ")";
    Type ret = trait_args.empty() ? fn.ret_type : tt_.subst(fn.ret_type, trait_args);
    if (ret != Type::Unit) s += " => " + type_name(ret);
    return s;
}

std::vector<Type> Sema::param_args(size_t n) {
    std::vector<Type> args;
    for (size_t i = 0; i < n; ++i) args.push_back(Type(Type::Kind::Param, static_cast<int32_t>(i)));
    return args;
}

void Sema::check_main() {
    auto it = items_[0].find("main");
    if (it == items_[0].end() || it->second.kind != Item::Kind::Fn) {
        if (require_main_) diag_.error("no main function");
        return;
    }
    prog_.main_fn = it->second.id;
    const FnDecl& main_fn = prog_.fns[it->second.id];
    if (!main_fn.params.empty()) {
        diag_.error(main_fn.params[0].name_span, "main cannot take parameters");
    }
    if (main_fn.ret) diag_.error(main_fn.ret->span, "main cannot return a value");
    if (!main_fn.generics.empty()) diag_.error(main_fn.generics[0].span, "main cannot have type parameters");
}

// 속성 (docs/spec/syntax.md#속성). 아는 속성은 @allow, @deprecated, @generic이다.
// 모르는 속성을 그냥 넘기면 이름을 잘못 쳐도 아무 일도 일어나지 않아 원인을 찾기 어렵다
void Sema::check_attributes() {
    // 속성이 붙은 선언. fn: 함수·메서드면 그 선언. def, what: @deprecated를 붙일 수 있으면 이름 위치와 경고 문구.
    // no_deprecated: @deprecated를 붙일 수 없는 까닭(에러 문구)
    struct Target {
        FnDecl* fn = nullptr;
        Span def{};
        std::string what;
        std::string no_deprecated;
        bool is_impl = false;  // 트레잇 구현: @generic을 붙일 수 있다
    };
    auto check = [&](const std::vector<Attribute>& attrs, const Target& t) {
        std::set<std::string> seen;
        for (const Attribute& a : attrs) {
            if (a.name != "allow" && a.name != "deprecated" && a.name != "generic") {
                diag_.error(a.span, "unknown attribute '@" + a.name + "'",
                            suggestion(a.name, {"allow", "deprecated", "generic"}));
            } else if (!seen.insert(a.name).second) {
                diag_.error(a.span, "attribute '@" + a.name + "' is given twice");
            } else if (a.name == "generic") {
                // 함수는 fn f<T>로 적고, 다른 선언에는 쓸 곳이 없다
                if (t.is_impl) {
                    check_generic(a);
                } else {
                    diag_.error(a.span, "'@generic' can only be placed on trait implementations (for ... impl)");
                }
            } else if (a.name == "allow") {
                // 경고가 나는 단위에만 붙여, 붙인 곳과 효과가 나는 곳을 같게 한다
                if (t.fn) {
                    check_allow(a, *t.fn);
                } else {
                    diag_.error(a.span, "'@allow' can only be placed on functions and methods");
                }
            } else if (!t.no_deprecated.empty()) {
                bool method = t.fn != nullptr;
                diag_.error(a.span, t.no_deprecated, method ? "put '@deprecated' on the trait instead" : "");
            } else {
                check_deprecated(a, t.def, t.what);
            }
        }
    };
    // 트레잇 메서드는 x.show()가 트레잇 선언의 것인지 구현의 것인지, 제네릭 함수 안에서는 어느 구현인지
    // 바로 정할 수 없어서 @deprecated를 받지 않는다. 트레잇 구현은 이름으로 불리지 않는다
    for (FnDecl& fn : prog_.fns) {
        Target t{&fn, fn.name_span, (fn.is_method() ? "method '" : "function '") + fn.display_name() + "'", ""};
        if (fn.owner_kind == OwnerKind::Trait || fn.owner_kind == OwnerKind::TraitImpl) {
            t.no_deprecated = "'@deprecated' cannot be placed on trait methods";
        }
        check(fn.attributes, t);
    }
    for (const StructDecl& s : prog_.structs) {
        check(s.attributes, Target{nullptr, s.name_span, "struct '" + s.name + "'", ""});
        for (const FieldDecl& f : s.fields) {
            check(f.attributes, Target{nullptr, f.name_span, "field '" + f.name + "' of struct '" + s.name + "'", ""});
        }
    }
    for (const EnumDecl& e : prog_.enums) {
        check(e.attributes, Target{nullptr, e.name_span, "enum '" + e.name + "'", ""});
        for (const VariantDecl& v : e.variants) {
            check(v.attributes, Target{nullptr, v.name_span, "variant '" + e.name + "." + v.name + "'", ""});
        }
    }
    for (const TraitDecl& t : prog_.traits) check(t.attributes, Target{nullptr, t.name_span, "trait '" + t.name + "'", ""});
    for (const ImplDecl& i : prog_.impls) {
        check(i.attributes, Target{nullptr, {}, "", "'@deprecated' cannot be placed on trait implementations", true});
    }
}

// @generic(T, ...): 트레잇 구현의 타입 매개변수 이름. 이름은 자유이고 겹치면 안 된다
void Sema::check_generic(const Attribute& attr) {
    if (attr.args.empty()) {
        diag_.error(attr.span, "'@generic' needs the names of type parameters", "e.g. @generic(T)");
        return;
    }
    std::set<std::string> seen;
    for (const AttributeArg& arg : attr.args) {
        if (arg.is_string) {
            diag_.error(arg.span, "type parameter names in '@generic' are written without quotes", "e.g. @generic(T)");
        } else if (!seen.insert(arg.text).second) {
            diag_.error(arg.span, "duplicate type parameter name: '" + arg.text + "'");
        }
    }
}

// @deprecated 또는 @deprecated("설명"). 설명은 경고의 help 줄에 나온다
void Sema::check_deprecated(const Attribute& attr, Span def, const std::string& what) {
    if (attr.args.size() > 1) {
        diag_.error(attr.args[1].span, "'@deprecated' takes at most one argument", "e.g. @deprecated(\"use total()\")");
        return;
    }
    if (!attr.args.empty() && !attr.args[0].is_string) {
        diag_.error(attr.args[0].span, "the argument of '@deprecated' must be a string",
                    "e.g. @deprecated(\"use " + attr.args[0].text + " instead\")");
        return;
    }
    deprecated_[def.start] = Deprecation{what, attr.args.empty() ? "" : attr.args[0].text};
}

// 선언에 그 이름의 속성이 붙었는가
bool has_attribute(const std::vector<Attribute>& attrs, const std::string& name) {
    for (const Attribute& a : attrs) {
        if (a.name == name) return true;
    }
    return false;
}

// @allow(경고 이름, ...). 끌 수 있는 경고는 unused(쓰지 않는 변수·매개변수) 하나다
void Sema::check_allow(const Attribute& attr, FnDecl& fn) {
    if (attr.args.empty()) {
        diag_.error(attr.span, "'@allow' needs the name of a warning to turn off", "e.g. @allow(unused)");
        return;
    }
    std::set<std::string> seen;
    for (const AttributeArg& arg : attr.args) {
        if (arg.is_string) {
            diag_.error(arg.span, "warning names in '@allow' are written without quotes", "e.g. @allow(unused)");
        } else if (arg.text != "unused") {
            diag_.error(arg.span, "unknown warning name '" + arg.text + "' in '@allow'", suggestion(arg.text, {"unused"}));
        } else if (!seen.insert(arg.text).second) {
            diag_.error(arg.span, "warning name '" + arg.text + "' is given twice in '@allow'");
        } else {
            fn.allow_unused = true;
        }
    }
}

}  // namespace qy::sema
