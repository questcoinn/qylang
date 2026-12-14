#include <cmath>
#include <cstdlib>
#include "sema.hpp"
#include "lexer.hpp"

#include <algorithm>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace qy {

namespace {

bool skip(Type t) { return t == Type::Never || t == Type::Error; }

// "expected int, found bool"
std::string need(Type expected, Type actual) {
    return "expected " + type_name(expected) + ", found " + type_name(actual);
}

// "1 argument", "2 arguments"
std::string count_text(size_t n, const std::string& word) {
    return std::to_string(n) + " " + word + (n == 1 ? "" : "s");
}

// 편집 거리: a를 b로 바꾸는 데 필요한 글자 삽입·삭제·교체 횟수 (레벤슈타인 거리)
size_t edit_distance(const std::string& a, const std::string& b) {
    std::vector<size_t> prev(b.size() + 1), cur(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) prev[j] = j;
    for (size_t i = 1; i <= a.size(); ++i) {
        cur[0] = i;
        for (size_t j = 1; j <= b.size(); ++j) {
            size_t replace = prev[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1);
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, replace});
        }
        std::swap(prev, cur);
    }
    return prev[b.size()];
}

// 후보 중 가장 비슷한 이름을 찾는다. 없으면 빈 문자열 (docs/spec/diagnostics.md#이름-제안)
std::string closest_name(const std::string& name, const std::vector<std::string>& candidates) {
    if (name.size() <= 1) return "";
    size_t limit = name.size() <= 5 ? 1 : 2;
    std::string best;
    size_t best_dist = limit + 1;
    for (const std::string& c : candidates) {
        if (c == name) continue;
        size_t d = edit_distance(name, c);
        if (d < best_dist || (d == best_dist && !best.empty() && c < best)) {
            best = c;
            best_dist = d;
        }
    }
    return best_dist <= limit ? best : "";
}

std::string suggestion(const std::string& name, const std::vector<std::string>& candidates) {
    std::string best = closest_name(name, candidates);
    return best.empty() ? "" : "a similar name exists: '" + best + "'";
}

template <typename Map>
std::vector<std::string> keys_of(const Map& m) {
    std::vector<std::string> names;
    for (const auto& [name, v] : m) names.push_back(name);
    return names;
}

// ---- 내장 함수와 내장 메서드 ----

const std::vector<std::string> kBuiltinFns = {"panic"};

struct BuiltinSig {
    Builtin builtin;
    std::vector<Type> params;  // self 제외
    Type ret;
    bool mut_self = false;
};

// 정수 타입 이름이면 그 타입 (int는 따로 다룬다)
std::optional<Type> int_type_named(const std::string& name) {
    for (const IntTypeName& n : kIntTypes) {
        if (name == n.name) return n.type;
    }
    return std::nullopt;
}

// 표준 라이브러리 안에서만 쓰는 내부 함수
std::optional<BuiltinSig> internal_fn(const std::string& name) {
    TypeTable& tt = type_table();
    if (name == "__qy_print") return BuiltinSig{Builtin::Print, {Type::Str}, Type::Unit};
    if (name == "__qy_int_to_str") return BuiltinSig{Builtin::IntToStr, {Type::Int}, Type::Str};
    if (name == "__qy_u64_to_str") return BuiltinSig{Builtin::U64ToStr, {Type::U64}, Type::Str};
    if (name == "__qy_f64_to_str") return BuiltinSig{Builtin::FloatToStr, {Type::F64}, Type::Str};
    if (name == "__qy_f32_to_str") return BuiltinSig{Builtin::FloatToStr, {Type::F32}, Type::Str};
    if (name == "__qy_bool_to_str") return BuiltinSig{Builtin::BoolToStr, {Type::Bool}, Type::Str};
    if (name == "__qy_args") return BuiltinSig{Builtin::Args, {}, tt.array_of(Type::Str)};
    if (name == "__qy_read_file") return BuiltinSig{Builtin::ReadFile, {Type::Str}, Type::Str};
    if (name == "__qy_write_file") return BuiltinSig{Builtin::WriteFile, {Type::Str, Type::Str}, Type::Unit};
    if (name == "__qy_read_stdin") return BuiltinSig{Builtin::ReadStdin, {}, Type::Str};
    if (name == "__qy_read_line") return BuiltinSig{Builtin::ReadLine, {}, Type::Str};
    if (name == "__qy_stdin_eof") return BuiltinSig{Builtin::StdinEof, {}, Type::Bool};
    if (name == "__qy_io_error") return BuiltinSig{Builtin::IoError, {}, Type::Str};
    return std::nullopt;
}

// 식이 가리키는 저장 위치의 뿌리 변수. a, a.x, a[i].y 모두 a다. 저장 위치가 아니면(임시 값) kNoLocal.
LocalId place_root(const Expr& e) {
    if (auto* n = std::get_if<NameExpr>(&e.kind)) return n->local;
    if (auto* f = std::get_if<FieldExpr>(&e.kind)) return f->field >= 0 ? place_root(*f->base) : kNoLocal;
    if (auto* i = std::get_if<IndexExpr>(&e.kind)) return place_root(*i->base);
    return kNoLocal;
}

// 모듈의 최상위 이름
struct Item {
    enum class Kind { Struct, Enum, Trait, Fn } kind;
    int id;  // 구조체·열거형 선언 번호, 트레잇 번호(TypeTable), 함수 번호
};

// 이름 경로(a.b.c)를 해석한 결과
struct PathRes {
    enum class Kind { Error, Module, Struct, Enum, Trait, Fn, Variant } kind;
    int id = -1;       // 모듈 번호, 선언 번호, 트레잇 번호, 함수 번호, 변형이면 열거형 선언 번호
    int variant = -1;
    std::string name;  // 보여 줄 이름
};

// ---- match 빠짐 검사용 생성자 ----

struct Ctor {
    enum class Kind { Variant, Bool, Int, Str } kind;
    int64_t i = 0;
    std::string s;
    bool operator==(const Ctor& o) const { return kind == o.kind && i == o.i && s == o.s; }
};

class Sema {
public:
    Sema(Program& program, Diagnostics& diag, bool require_main)
        : prog_(program), diag_(diag), tt_(type_table()), require_main_(require_main) {}

    void run() {
        tt_.clear();
        tt_.traits.push_back(TraitDef{"Eq", {}, -1, true, {}});
        tt_.traits.push_back(TraitDef{"Hash", {}, -1, true, {{"hash", -1}}});

        declare_items();
        build_import_tables();
        resolve_type_decls();
        check_recursive_structs();
        resolve_impl_targets();
        collect_signatures();
        check_impls();
        check_field_method_names();
        check_main();
        // 반환 타입을 추론하는 함수는 처음 불릴 때 먼저 검사한다(need_ret_type). 이미 검사했으면 건너뛴다
        fn_check_.assign(prog_.fns.size(), FnCheck::NotYet);
        for (size_t i = 0; i < prog_.fns.size(); ++i) {
            if (prog_.fns[i].has_body && fn_check_[i] == FnCheck::NotYet) check_fn(prog_.fns[i]);
        }
    }

private:
    // ================= 선언 모으기 =================

    void declare_items() {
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
            tt_.traits.push_back(TraitDef{t.name, t.name_span, t.module, t.exported, {}});
            trait_ids_.push_back(id);
            if (t.name == "Eq" || t.name == "Hash") {
                diag_.error(t.name_span, "a built-in trait name cannot be reused: '" + t.name + "'");
                continue;
            }
            add(t.module, t.name, t.name_span, {Item::Kind::Trait, id}, t.exported);
        }
        for (size_t i = 0; i < prog_.fns.size(); ++i) {
            const FnDecl& fn = prog_.fns[i];
            if (fn.owner_kind != OwnerKind::None) continue;
            if (std::find(kBuiltinFns.begin(), kBuiltinFns.end(), fn.name) != kBuiltinFns.end() ||
                fn.name.rfind("__qy_", 0) == 0) {
                diag_.error(fn.name_span, "cannot declare a function with the same name as a built-in function: '" + fn.name + "'");
                continue;
            }
            if (fn.name == "main" && fn.module != 0) {
                diag_.error(fn.name_span, "the main function must be in the file being compiled");
            }
            add(fn.module, fn.name, fn.name_span, {Item::Kind::Fn, static_cast<int>(i)}, fn.exported);
        }
    }

    void build_import_tables() {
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
    void resolve_type_decls() {
        // 타입 매개변수를 먼저 모두 정해야 필드가 다른 제네릭 타입의 제약을 검사할 수 있다
        for (size_t i = 0; i < prog_.structs.size(); ++i) {
            tt_.structs[i].generics = resolve_generics(prog_.structs[i].generics, prog_.structs[i].module, {});
        }
        for (size_t i = 0; i < prog_.enums.size(); ++i) {
            tt_.enums[i].generics = resolve_generics(prog_.enums[i].generics, prog_.enums[i].module, {});
        }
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
                Type t = resolve_type(f.type);
                StructDef& def = tt_.structs[i];
                def.field_index[f.name] = static_cast<int>(def.fields.size());
                def.fields.push_back(FieldDef{f.name, f.name_span, t});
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
                for (const TypeExpr& t : v.payload) def.payload.push_back(resolve_type(t));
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

    std::vector<TypeParamInfo> resolve_generics(const std::vector<GenericParam>& gs, int module,
                                                std::vector<TypeParamInfo> prefix) {
        module_ = module;
        std::vector<TypeParamInfo> out = std::move(prefix);
        for (const GenericParam& g : gs) {
            bool dup = false;
            for (const TypeParamInfo& p : out) dup = dup || p.name == g.name;
            if (dup) diag_.error(g.span, "duplicate type parameter name: '" + g.name + "'");
            TypeParamInfo info{g.name, g.span, {}};
            for (const TypeExpr& b : g.bounds) {
                int t = resolve_trait(b);
                if (t >= 0) info.bounds.push_back(t);
            }
            out.push_back(std::move(info));
        }
        return out;
    }

    // 구조체가 자기 자신을 값으로 담으면 크기가 무한하다. 배열은 내용을 힙에 두고, 자신을 담는 열거형도 코드 생성기가 힙에 두므로 괜찮다.
    void check_recursive_structs() {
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

    // impl 트레잇 for 타입: 트레잇과 대상 타입을 정하고 등록한다
    void resolve_impl_targets() {
        impl_ids_.assign(prog_.impls.size(), -1);
        for (size_t i = 0; i < prog_.impls.size(); ++i) {
            const ImplDecl& d = prog_.impls[i];
            module_ = d.module;
            ctx_ = nullptr;
            int trait = resolve_trait(d.trait);
            Type target = resolve_type(d.target);
            if (trait < 0 || target == Type::Error) continue;
            if (trait == kEqTrait || trait == kHashTrait) {
                diag_.error(d.trait.span, "built-in traits cannot be implemented manually: '" + tt_.traits[trait].name + "'");
                continue;
            }
            if (target.is_array() || target.is_fn() || target == Type::Unit) {
                diag_.error(d.target.span, "traits can only be implemented for int, bool, str, structs, and enums");
                continue;
            }
            if (tt_.has_param(target) || (target.is_adt() && !tt_.inst(target).args.empty())) {
                diag_.error(d.target.span, "traits cannot be implemented for generic types yet");
                continue;
            }
            int target_module = -1;
            if (target.is_struct()) target_module = tt_.sdef(target).module;
            if (target.is_enum()) target_module = tt_.edef(target).module;
            if (tt_.traits[trait].module != d.module && target_module != d.module) {
                diag_.error(d.span, "either the trait or the type must be declared in this module");
                continue;
            }
            if (tt_.find_impl(trait, target) >= 0) {
                diag_.error(d.span, "trait '" + tt_.traits[trait].name + "' is already implemented for type '" +
                                        type_name(target) + "'");
                continue;
            }
            impl_ids_[i] = static_cast<int>(tt_.impls.size());
            tt_.impls.push_back(ImplDef{trait, target, d.module, {}});
        }
    }

    // 함수와 메서드의 시그니처
    void collect_signatures() {
        for (size_t i = 0; i < prog_.fns.size(); ++i) {
            FnDecl& fn = prog_.fns[i];
            auto id = static_cast<FnId>(i);
            module_ = fn.module;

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
                if (impl >= 0) self_type = tt_.impls[impl].target;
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
            fn.ret_type = fn.ret ? resolve_type(*fn.ret) : Type::Unit;
            // 공개하지 않은 함수와 공개하지 않은 타입의 메서드는 반환 타입을 적지 않으면 본문에서 추론한다.
            // 공개한 것은 모듈 밖에 보이는 약속이라 적게 한다 (docs/spec/control-flow.md#함수)
            bool private_owner = (fn.owner_kind == OwnerKind::None && !fn.exported) ||
                                 (fn.owner_kind == OwnerKind::Struct && !prog_.structs[fn.owner_decl].exported) ||
                                 (fn.owner_kind == OwnerKind::Enum && !prog_.enums[fn.owner_decl].exported);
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
    }

    // 트레잇 구현의 메서드도 구조체의 필드와 이름이 같을 수 없다 (구조체 자신의 메서드는 collect_signatures가
    // 본다). 그래야 p.x(...)가 메서드 호출인지 필드에 담은 함수 호출인지 늘 하나로 정해진다
    void check_field_method_names() {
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
    void check_impls() {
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
                const FnDecl& decl = prog_.fns[it->second];
                bool same = decl.self_kind == fn.self_kind && decl.params.size() == fn.params.size() &&
                            decl.ret_type == fn.ret_type;
                for (size_t p = 1; same && p < fn.params.size(); ++p) {
                    same = decl.param_types[p] == fn.param_types[p] && decl.params[p].is_mut == fn.params[p].is_mut;
                }
                if (!same) {
                    diag_.error(fn.name_span, "method '" + fn.name + "' does not match its declaration in trait '" + trait.name + "'",
                                "trait declaration: " + signature_text(decl));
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

    std::string signature_text(const FnDecl& fn) {
        std::string s = "fn " + fn.name + "(";
        for (size_t i = 0; i < fn.params.size(); ++i) {
            if (i) s += ", ";
            if (i == 0 && fn.self_kind != SelfKind::None) {
                s += fn.self_kind == SelfKind::Mut ? "mut self" : "self";
            } else {
                s += (fn.params[i].is_mut ? "mut " : "") + fn.params[i].name + ": " + type_name(fn.param_types[i]);
            }
        }
        s += ")";
        if (fn.ret_type != Type::Unit) s += " => " + type_name(fn.ret_type);
        return s;
    }

    static std::vector<Type> param_args(size_t n) {
        std::vector<Type> args;
        for (size_t i = 0; i < n; ++i) args.push_back(Type(Type::Kind::Param, static_cast<int32_t>(i)));
        return args;
    }

    void check_main() {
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

    // ================= 자동 완성 =================

    // 사는 동안 타입 매개변수를 T0 대신 선언한 이름(T, K)으로 출력한다
    struct ParamNames {
        ParamNames(TypeTable& tt, const std::vector<TypeParamInfo>* names) : tt_(tt), saved_(tt.param_names) {
            tt.param_names = names;
        }
        ~ParamNames() { tt_.param_names = saved_; }
        TypeTable& tt_;
        const std::vector<TypeParamInfo>* saved_;
    };
    // 에디터가 커서 위치의 낱말을 kCompletionName으로 바꿔 보낸다. 그 이름을 만난 자리에서 쓸 수 있는
    // 이름을 모은다 (docs/internals/lsp.md#자동-완성)

    void add_completion(const std::string& label, Completion::Kind kind, std::string detail = {}) {
        if (label == kCompletionName || label.rfind("__qy_", 0) == 0) return;
        prog_.completions.push_back({label, kind, std::move(detail)});
    }

    // fn(a: int, b: str) => int. self는 이름만 쓴다
    std::string fn_detail(const FnDecl& fn) const {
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

    std::string variant_detail(int enum_decl, int variant) const {
        const EnumDef& def = tt_.enums[enum_decl];
        ParamNames names(tt_, &def.generics);
        std::string out = def.name + "." + def.variants[variant].name;
        const std::vector<Type>& payload = def.variants[variant].payload;
        if (payload.empty()) return out;
        out += "(";
        for (size_t i = 0; i < payload.size(); ++i) out += (i ? ", " : "") + type_name(payload[i]);
        return out + ")";
    }

    void add_item(const std::string& name, const Item& item) {
        switch (item.kind) {
            case Item::Kind::Struct: add_completion(name, Completion::Kind::Struct, "struct"); break;
            case Item::Kind::Enum: add_completion(name, Completion::Kind::Enum, "enum"); break;
            case Item::Kind::Trait: add_completion(name, Completion::Kind::Trait, "trait"); break;
            case Item::Kind::Fn: add_completion(name, Completion::Kind::Function, fn_detail(prog_.fns[item.id])); break;
        }
    }

    // 식 자리의 이름: 변수, 이 모듈의 선언, 가져온 이름과 모듈, prelude, 내장 함수
    void complete_names() {
        prog_.completion_found = true;
        for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
            for (const auto& [name, id] : *scope) {
                add_completion(name, Completion::Kind::Variable, type_name(shallow(fn_->locals[id].type)));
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
    void complete_types(const std::string& qual) {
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

    void complete_traits(const std::string& qual) {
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
    void complete_after_dot(FieldExpr& f) {
        if (std::optional<PathRes> base = resolve_path(*f.base)) {
            complete_path(*base);
            return;
        }
        prog_.completion_found = true;
        complete_members(default_int(check_expr(*f.base)));
    }

    // 경로 뒤의 점: 모듈이면 공개 선언, 열거형이면 변형과 정적 메서드, 구조체면 정적 메서드
    void complete_path(const PathRes& base) {
        prog_.completion_found = true;
        auto add_static = [&](const std::unordered_map<std::string, int>& methods) {
            for (const auto& [name, fn] : methods) {
                if (prog_.fns[fn].self_kind == SelfKind::None) {
                    add_completion(name, Completion::Kind::Method, fn_detail(prog_.fns[fn]));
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

    void complete_members(Type t) {
        t = shallow(t);
        if (t.is_param() && ctx_) {
            for (int trait : (*ctx_)[t.id].bounds) {
                for (const auto& [name, fn] : tt_.traits[trait].methods) {
                    add_completion(name, Completion::Kind::Method, fn >= 0 ? fn_detail(prog_.fns[fn]) : "fn(self) => int");
                }
            }
            return;
        }
        if (t.is_struct()) {
            const StructDef& def = tt_.sdef(t);
            for (size_t i = 0; i < def.fields.size(); ++i) {
                add_completion(def.fields[i].name, Completion::Kind::Field,
                               type_name(tt_.field_type(t, static_cast<int>(i))));
            }
        }
        if (t.is_adt()) {
            const auto& methods = t.is_enum() ? tt_.edef(t).methods : tt_.sdef(t).methods;
            for (const auto& [name, fn] : methods) {
                if (prog_.fns[fn].self_kind != SelfKind::None) {
                    add_completion(name, Completion::Kind::Method, fn_detail(prog_.fns[fn]));
                }
            }
        }
        for (const ImplDef& impl : tt_.impls) {
            if (!(impl.target == t)) continue;
            for (const auto& [name, fn] : impl.methods) add_completion(name, Completion::Kind::Method, fn_detail(prog_.fns[fn]));
        }
        for (const std::string& name : builtin_method_names(t)) {
            std::string detail;
            if (auto sig = builtin_method(t, name)) {
                detail = "fn(self";
                for (Type p : sig->params) detail += ", " + type_name(p);
                detail += ")";
                if (sig->ret != Type::Unit) detail += " => " + type_name(sig->ret);
            }
            add_completion(name, Completion::Kind::Method, detail);
        }
    }

    // ================= 이름 해석 =================

    // 이름을 쓴 곳과 그 선언을 기록한다 (Program::name_refs). 같은 곳을 여러 번 기록해도 된다
    void note_ref(Span use, std::optional<Span> def) {
        if (def && use.end > use.start) prog_.name_refs.push_back({use, *def});
    }

    // 선언의 이름 위치. 기본 제공 트레잇(Eq, Hash)처럼 소스에 없으면 nullopt
    std::optional<Span> path_def(const PathRes& p) const {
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

    std::optional<Span> item_def(const Item& item) { return path_def(item_path(item, "")); }

    // 지금 모듈에서 보이는 최상위 이름: 자기 모듈, 이름으로 가져온 선언, 그다음 prelude
    const Item* find_item(const std::string& name) const {
        if (auto it = items_[module_].find(name); it != items_[module_].end()) return &it->second;
        if (auto it = imported_[module_].find(name); it != imported_[module_].end()) return &it->second;
        if (auto it = prelude_.find(name); it != prelude_.end()) return &it->second;
        return nullptr;
    }

    bool item_exported(const Item& item) const {
        switch (item.kind) {
            case Item::Kind::Struct: return tt_.structs[item.id].exported;
            case Item::Kind::Enum: return tt_.enums[item.id].exported;
            case Item::Kind::Trait: return tt_.traits[item.id].exported;
            case Item::Kind::Fn: return prog_.fns[item.id].exported;
        }
        return false;
    }

    // 다른 모듈의 선언. 없거나 공개되지 않았으면 에러를 보고하고 nullopt
    std::optional<Item> module_item(int module, const std::string& name, Span span) {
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

    std::optional<int> find_module(const std::string& alias) const {
        auto it = imports_[module_].find(alias);
        if (it == imports_[module_].end()) return std::nullopt;
        return it->second;
    }

    // 트레잇 이름 → 트레잇 번호. 없으면 에러를 보고하고 -1
    int resolve_trait(const TypeExpr& t) {
        if (t.name == kCompletionName) {
            complete_traits(t.qual);
            return -1;
        }
        if (t.qual.empty() && t.name == "Eq") return kEqTrait;
        if (t.qual.empty() && t.name == "Hash") return kHashTrait;
        std::optional<Item> item;
        if (!t.qual.empty()) {
            auto m = find_module(t.qual);
            if (!m) {
                diag_.error(t.span, "unknown module '" + t.qual + "'", suggestion(t.qual, keys_of(imports_[module_])));
                return -1;
            }
            item = module_item(*m, t.name, t.span);
            if (!item) return -1;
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
            return -1;
        }
        if (item->kind != Item::Kind::Trait) {
            diag_.error(t.span, "not a trait: '" + t.name + "'");
            return -1;
        }
        note_ref(t.span, item_def(*item));
        return item->id;
    }

    Type resolve_type(const TypeExpr& t) {
        if (t.name == kCompletionName) {
            complete_types(t.qual);
            return Type::Error;
        }
        if (t.is_unit) return Type::Unit;
        if (t.is_fn) {
            FnSig sig;
            for (size_t i = 0; i < t.args.size(); ++i) {
                Type p = resolve_type(t.args[i]);
                if (p == Type::Error) return Type::Error;
                sig.params.push_back(p);
                sig.muts.push_back(t.muts[i]);
            }
            if (t.elem) {
                sig.ret = resolve_type(*t.elem);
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
            diag_.error(t.span, "unknown type '" + t.name + "' (available: int, i8-i64, u8-u64, f32, f64, bool, str, [type], struct and enum names)",
                        suggestion(t.name, names));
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
            for (int b : generics[i].bounds) {
                if (!satisfies(args[i], b)) {
                    diag_.error(t.args[i].span, "type '" + type_name(args[i]) + "' does not implement " + tt_.traits[b].name +
                                                    " (required by " + generics[i].name + " of type '" +
                                                    t.name + "')",
                                bound_help(args[i], b));
                }
            }
        }
        return tt_.adt(is_enum, item->id, std::move(args));
    }

    // 이름 경로를 해석한다. 지역 변수이거나 경로가 아니면 nullopt.
    // 경로의 일부가 틀렸으면 에러를 보고하고 Kind::Error를 돌려준다.
    std::optional<PathRes> resolve_path(const Expr& e) {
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

    PathRes item_path(const Item& item, const std::string& name) {
        switch (item.kind) {
            case Item::Kind::Struct: return {PathRes::Kind::Struct, item.id, -1, name};
            case Item::Kind::Enum: return {PathRes::Kind::Enum, item.id, -1, name};
            case Item::Kind::Trait: return {PathRes::Kind::Trait, item.id, -1, name};
            case Item::Kind::Fn: return {PathRes::Kind::Fn, item.id, -1, name};
        }
        return {PathRes::Kind::Error, -1, -1, ""};
    }

    // 보여 줄 변형 이름. Option, Result의 변형은 이름만
    std::string variant_display(int enum_decl, int variant) const {
        const EnumDef& def = tt_.enums[enum_decl];
        if (enum_decl == prog_.option_enum || enum_decl == prog_.result_enum) return def.variants[variant].name;
        return def.name + "." + def.variants[variant].name;
    }

    // ================= 타입 추론 =================

    Type fresh(Span span, const std::string& what) {
        Type v = tt_.new_var();
        origins_.push_back({v, span, what});
        return v;
    }

    std::vector<Type> fresh_args(const std::vector<TypeParamInfo>& params, Span span, const std::string& owner) {
        std::vector<Type> out;
        for (const TypeParamInfo& p : params) out.push_back(fresh(span, "type argument " + p.name + " of " + owner));
        return out;
    }

    Type shallow(Type t) const { return tt_.resolve(t); }

    // 정수여야 하는 추론 변수. 정수 리터럴의 타입이고, 함수가 끝날 때까지 정해지지 않으면 int가 된다
    Type fresh_int(Span span) {
        Type v = fresh(span, "integer");
        tt_.mark_num(v, TypeTable::NumVar::Int);
        return v;
    }
    // 실수여야 하는 추론 변수. 실수 리터럴의 타입이고, 정해지지 않으면 f64가 된다
    Type fresh_float(Span span) {
        Type v = fresh(span, "float");
        tt_.mark_num(v, TypeTable::NumVar::Float);
        return v;
    }
    bool is_int_var(Type t) const { return tt_.is_int_var(shallow(t)); }
    bool is_float_var(Type t) const { return tt_.is_float_var(shallow(t)); }
    // 정수 타입이거나 정수가 될 추론 변수인가
    bool int_like(Type t) const {
        t = shallow(t);
        return t.is_integer() || is_int_var(t);
    }
    // 실수 타입이거나 실수가 될 추론 변수인가
    bool float_like(Type t) const {
        t = shallow(t);
        return t.is_float() || is_float_var(t);
    }
    bool num_like(Type t) const { return int_like(t) || float_like(t); }
    // 정해지지 않은 숫자 변수를 int나 f64로 정한다. 메서드처럼 타입을 바로 알아야 할 때 쓴다
    Type default_int(Type t) {
        if (is_int_var(t)) unify(t, Type::Int);
        if (is_float_var(t)) unify(t, Type::F64);
        return shallow(t);
    }

    // 두 타입을 같게 만든다. 추론 변수가 있으면 묶는다. 실패하면 묶은 것을 되돌리고 false
    bool unify(Type a, Type b) {
        std::vector<Type> trail;
        flag_trail_.clear();
        bool ok = unify_inner(a, b, trail);
        if (!ok) {
            for (Type v : trail) tt_.unbind(v);
            for (int id : flag_trail_) tt_.unmark_num(Type(Type::Kind::Var, id));
        }
        return ok;
    }

    bool unify_inner(Type a, Type b, std::vector<Type>& trail) {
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
    bool fits(Type actual, Type expected) {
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
    bool satisfies(Type t, int trait) {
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

    bool is_eq_type(Type t, std::set<std::pair<int, int>>& visiting) {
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
    std::string bound_help(Type t, int trait) const {
        if (t == Type::Unit) return "this expression has no value (type ())";
        if (t.is_array()) return "arrays cannot implement traits; handle the elements one by one";
        if (t.is_fn()) return "function values cannot implement traits";
        if (t.is_param()) return "add a bound (e.g. " + type_name(t) + ": " + tt_.traits[trait].name + ")";
        if (trait == kEqTrait || trait == kHashTrait) return "";
        return "type '" + type_name(t) + "' needs an implementation of trait '" + tt_.traits[trait].name + "'";
    }

    void require_bounds(const std::vector<TypeParamInfo>& params, const std::vector<Type>& args, Span span,
                        const std::string& owner) {
        for (size_t i = 0; i < params.size() && i < args.size(); ++i) {
            for (int b : params[i].bounds) obligations_.push_back({args[i], b, span, params[i].name + " of " + owner});
        }
    }

    // ================= 함수 검사 =================

    void check_fn(FnDecl& fn) {
        auto id = static_cast<FnId>(&fn - prog_.fns.data());
        fn_check_[id] = FnCheck::InProgress;
        checking_.push_back(id);
        var_base_ = tt_.var_count();
        fn_ = &fn;
        module_ = fn.module;
        ctx_ = &fn.type_params;
        tt_.param_names = &fn.type_params;
        fn.locals.clear();
        scopes_.clear();
        scopes_.emplace_back();
        loop_depth_ = 0;
        origins_.clear();
        obligations_.clear();
        never_vars_.clear();
        int_lits_.clear();
        int_pats_.clear();
        float_lits_.clear();
        negs_.clear();

        for (size_t i = 0; i < fn.params.size(); ++i) {
            const Param& p = fn.params[i];
            bool is_mut = (i == 0 && fn.self_kind == SelfKind::Mut) || p.is_mut;
            declare(p.name, p.name_span, fn.param_types[i], is_mut, /*is_param=*/true);
        }
        // 추론할 반환 타입은 return 값, ?, 마지막 식과 맞춰 가며 정한다
        bool infer = fn.infer_ret;
        // 출처(origin)를 남기지 않는다. 정해지지 않으면 그 원인이 된 식([], None 등)이 에러를 낸다
        if (infer) fn.ret_type = tt_.new_var();

        // 함수 본문은 매개변수와 같은 범위다. 매개변수와 같은 이름으로 다시 선언하면 에러다.
        Type body = shallow(check_block(fn.body, /*new_scope=*/false, fn.ret_type));
        Span end = fn.body.tail ? fn.body.tail->span : fn.body.rbrace;
        if (infer && shallow(fn.ret_type).is_var()) {
            // return 값이 없었다: 마지막 식의 타입이다. 모든 경로가 빠져나가면 ()
            unify(fn.ret_type, body == Type::Never || body == Type::Error ? Type::Unit : body);
        }
        if (infer) fn.ret_type = shallow(fn.ret_type);
        if (recursive_.count(id)) fn.ret_type = Type::Error;  // 이미 에러를 냈다

        if (!(body == Type::Never || body == Type::Error || fn.ret_type == Type::Error)) {
            if (fn.ret_type == Type::Unit) {
                if (body != Type::Unit) {
                    diag_.error(end, "the expression at the end of function '" + fn.display_name() + "' produces a value of type " + type_name(body) +
                                         ", but the function has no return type",
                                no_return_type_help(fn, body));
                }
            } else if (body == Type::Unit) {
                diag_.error(fn.body.rbrace, "function '" + fn.display_name() + "' must return a value of type " + type_name(fn.ret_type) +
                                                ", but its body ends without one");
            } else if (!fits(body, fn.ret_type)) {
                diag_.error(end, "return value: " + need(fn.ret_type, body));
            }
        }
        finish_inference(fn);
        if (infer) fn.ret_type = tt_.zonk(fn.ret_type);
        warn_unused_locals(fn);
        ctx_ = nullptr;
        checking_.pop_back();
        fn_check_[id] = FnCheck::Done;
    }

    std::string no_return_type_help(const FnDecl& fn, Type body) const {
        if (fn.name == "main" && fn.module == 0 && !fn.is_method()) return {};  // main은 값을 돌려줄 수 없다
        std::string why = fn.owner_kind == OwnerKind::TraitImpl ? "methods that implement a trait need a written return type; "
                          : fn.is_method()                       ? "methods of exported types need a written return type; "
                          : fn.exported                          ? "exported functions need a written return type; "
                                                                 : "";
        return why + "write it after the parameters: => " + type_name(body);
    }

    // 반환 타입을 쓰기 전에 부른다. 반환 타입을 추론하는 함수를 아직 검사하지 않았으면 지금 검사한다.
    // 검사하는 중인 함수를 다시 만나면 자기 자신이나 서로를 부르는 것이다. 반환 타입을 알기 전에 써야
    // 하므로 그 순환의 함수마다 에러를 낸다
    void need_ret_type(FnId f) {
        if (!prog_.fns[f].infer_ret || fn_check_[f] == FnCheck::Done) return;
        if (fn_check_[f] == FnCheck::InProgress) {
            for (auto it = std::find(checking_.begin(), checking_.end(), f); it != checking_.end(); ++it) {
                report_recursive(*it);
            }
            return;
        }
        SavedFnState saved = save_fn_state();
        check_fn(prog_.fns[f]);
        restore_fn_state(std::move(saved));
    }

    void report_recursive(FnId f) {
        if (recursive_.count(f)) return;
        recursive_.insert(f);
        const FnDecl& fn = prog_.fns[f];
        diag_.error(fn.name_span, "cannot infer the return type of " + std::string(fn.is_method() ? "method" : "function") + " '" +
                                      fn.display_name() + "' because it calls itself (directly or through other functions)",
                    "write the return type after the parameters (e.g. => int)");
    }


    // 함수 검사가 끝나면 추론 변수를 실제 타입으로 바꾼다. 정해지지 않은 변수는 에러다.
    void finish_inference(FnDecl& fn) {
        // 정해지지 않은 정수 리터럴은 int다
        for (auto [v, kind] : tt_.num_vars()) {
            if (v.id < var_base_) continue;  // 먼저 검사하던 함수의 변수 (그 함수가 끝날 때 정한다)
            Type t = shallow(v);
            if (t.is_var()) tt_.bind(t, kind == TypeTable::NumVar::Int ? Type::Int : Type::F64);
        }
        check_int_ranges();
        std::set<int> reported;
        for (const VarOrigin& o : origins_) {
            Type t = tt_.zonk(o.var);
            if (!tt_.has_var(t)) continue;
            // 값을 만들지 않는 식(panic 등)만 들어간 자리는 타입이 정해지지 않아도 된다
            if (t.is_var() && never_vars_.count(t.id)) continue;
            if (!reported.insert(o.span.start).second) continue;
            if (o.what == "empty array") {
                diag_.error(o.span, "cannot infer the element type of an empty array", "add a type annotation (e.g. let v: [int] = [])");
            } else if (o.what.find("function value") != std::string::npos) {
                diag_.error(o.span, "cannot infer type: " + o.what,
                            "write the function type where it is used (e.g. let f: fn([int]) => int = first)");
            } else {
                diag_.error(o.span, "cannot infer type: " + o.what,
                            "add a type annotation to the variable (e.g. let x: Option<int> = None)");
            }
        }
        // 남은 변수는 에러 타입으로 정해 연쇄 에러를 막는다
        for (const VarOrigin& o : origins_) bind_leftover(o.var);
        for (const Obligation& ob : obligations_) {
            Type t = tt_.zonk(ob.type);
            if (t == Type::Error || tt_.has_var(t)) continue;
            if (!satisfies(t, ob.trait)) {
                diag_.error(ob.span, "type '" + type_name(t) + "' does not implement " + tt_.traits[ob.trait].name +
                                         " (required by " + ob.what + ")",
                            bound_help(t, ob.trait));
            }
        }
        for (LocalInfo& l : fn.locals) l.type = tt_.zonk(l.type);
        zonk_block(fn.body);
    }

    // 리터럴이 타입 범위 안에 있는가, 부호 없는 정수에 -를 쓰지 않았는가. 타입이 모두 정해진 뒤에 본다
    void check_int_ranges() {
        auto range_text = [](Type t) {
            if (!t.is_signed()) {
                return std::string("0 to ") + (t.bits() == 64 ? "18446744073709551615" : std::to_string((uint64_t{1} << t.bits()) - 1));
            }
            if (t.bits() == 64) return std::string("-9223372036854775808 to 9223372036854775807");
            int64_t max = (int64_t{1} << (t.bits() - 1)) - 1;
            return std::to_string(-max - 1) + " to " + std::to_string(max);
        };
        auto check = [&](Type t, uint64_t mag, bool neg, Span span) {
            t = tt_.zonk(t);
            if (!t.is_integer() || int_fits(t, mag, neg)) return;
            if (neg && !t.is_signed()) return;  // 아래 negs_에서 따로 알린다
            diag_.error(span, "integer literal out of range for " + type_name(t) + ": " + (neg ? "-" : "") + std::to_string(mag),
                        "the range of " + type_name(t) + " is " + range_text(t));
        };
        for (Expr* e : int_lits_) {
            const IntLit& lit = std::get<IntLit>(e->kind);
            check(e->type, lit.value, lit.negated, e->span);
        }
        for (Pattern* p : int_pats_) {
            const LitPat& lit = std::get<LitPat>(p->kind);
            uint64_t bits = static_cast<uint64_t>(std::get<int64_t>(lit.value));
            check(p->type, lit.negative ? 0 - bits : bits, lit.negative, p->span);
        }
        for (Expr* e : float_lits_) {
            Type t = tt_.zonk(e->type);
            const std::string& text = std::get<FloatLit>(e->kind).text;
            bool inf = t == Type::F32 ? std::isinf(std::strtof(text.c_str(), nullptr))
                                      : std::isinf(std::strtod(text.c_str(), nullptr));
            if (t.is_float() && inf) diag_.error(e->span, "float literal out of range for " + type_name(t) + ": " + text);
        }
        for (Expr* e : negs_) {
            Type t = tt_.zonk(e->type);
            if (t.is_integer() && !t.is_signed()) {
                diag_.error(e->span, "unary '-' cannot be applied to unsigned type " + type_name(t));
            }
        }
    }

    void bind_leftover(Type t) {
        t = shallow(t);
        if (t.is_var()) {
            tt_.bind(t, Type::Error);
            return;
        }
        if (t.is_array()) bind_leftover(tt_.elem(t));
        if (t.is_adt()) {
            std::vector<Type> args = tt_.inst(t).args;
            for (Type a : args) bind_leftover(a);
        }
    }

    // ---- AST의 타입을 모두 zonk ----

    void zonk_block(Block& b) {
        b.type = tt_.zonk(b.type);
        for (Stmt& s : b.stmts) zonk_stmt(s);
        if (b.tail) zonk_expr(*b.tail);
    }

    void zonk_stmt(Stmt& stmt) {
        std::visit(
            [&](auto& s) {
                using T = std::decay_t<decltype(s)>;
                if constexpr (std::is_same_v<T, ExprStmt>) {
                    zonk_expr(*s.expr);
                } else if constexpr (std::is_same_v<T, LetStmt>) {
                    zonk_expr(*s.init);
                } else if constexpr (std::is_same_v<T, AssignStmt>) {
                    zonk_expr(*s.target);
                    zonk_expr(*s.value);
                } else if constexpr (std::is_same_v<T, ReturnStmt>) {
                    if (s.value) zonk_expr(*s.value);
                } else if constexpr (std::is_same_v<T, WhileStmt>) {
                    zonk_expr(*s.cond);
                    zonk_block(s.body);
                } else if constexpr (std::is_same_v<T, ForStmt>) {
                    zonk_expr(*s.iter);
                    if (s.range_end) zonk_expr(*s.range_end);
                    zonk_block(s.body);
                }
            },
            stmt.kind);
    }

    void zonk_pattern(Pattern& p) {
        p.type = tt_.zonk(p.type);
        if (auto* v = std::get_if<VariantPat>(&p.kind)) {
            for (Pattern& a : v->args) zonk_pattern(a);
        } else if (auto* o = std::get_if<OrPat>(&p.kind)) {
            for (Pattern& a : o->alts) zonk_pattern(a);
        }
    }

    void zonk_expr(Expr& e) {
        e.type = tt_.zonk(e.type);
        std::visit(
            [&](auto& n) {
                using T = std::decay_t<decltype(n)>;
                if constexpr (std::is_same_v<T, UnaryExpr>) {
                    zonk_expr(*n.operand);
                } else if constexpr (std::is_same_v<T, BinaryExpr>) {
                    zonk_expr(*n.lhs);
                    zonk_expr(*n.rhs);
                } else if constexpr (std::is_same_v<T, CallExpr>) {
                    zonk_expr(*n.callee);
                    for (auto& a : n.args) zonk_expr(*a);
                    for (Type& t : n.type_args) t = tt_.zonk(t);
                } else if constexpr (std::is_same_v<T, FieldExpr>) {
                    zonk_expr(*n.base);
                } else if constexpr (std::is_same_v<T, IndexExpr>) {
                    zonk_expr(*n.base);
                    zonk_expr(*n.index);
                } else if constexpr (std::is_same_v<T, StructLit>) {
                    for (auto& f : n.fields) zonk_expr(*f.value);
                } else if constexpr (std::is_same_v<T, EnumLit>) {
                    for (auto& a : n.args) zonk_expr(*a);
                } else if constexpr (std::is_same_v<T, ArrayLit>) {
                    for (auto& a : n.elems) zonk_expr(*a);
                } else if constexpr (std::is_same_v<T, ArrayFill>) {
                    zonk_expr(*n.elem);
                    zonk_expr(*n.count);
                } else if constexpr (std::is_same_v<T, IfExpr>) {
                    zonk_expr(*n.cond);
                    zonk_block(n.then_block);
                    if (n.else_expr) zonk_expr(*n.else_expr);
                } else if constexpr (std::is_same_v<T, BlockExpr>) {
                    zonk_block(n.block);
                } else if constexpr (std::is_same_v<T, MatchExpr>) {
                    zonk_expr(*n.scrutinee);
                    for (MatchArm& arm : n.arms) {
                        zonk_pattern(arm.pattern);
                        if (arm.guard) zonk_expr(*arm.guard);
                        zonk_expr(*arm.body);
                    }
                } else if constexpr (std::is_same_v<T, TryExpr>) {
                    zonk_expr(*n.inner);
                } else if constexpr (std::is_same_v<T, InterpExpr>) {
                    for (auto& x : n.exprs) zonk_expr(*x);
                } else if constexpr (std::is_same_v<T, FnRef>) {
                    for (Type& t : n.type_args) t = tt_.zonk(t);
                }
            },
            e.kind);
    }

    // 쓰지 않는 변수·매개변수, 바꾸지 않는 mut 변수. 이름이 _로 시작하면 경고하지 않는다.
    void warn_unused_locals(const FnDecl& fn) {
        for (size_t i = 0; i < fn.locals.size(); ++i) {
            const LocalInfo& local = fn.locals[i];
            bool is_self = i == 0 && fn.self_kind != SelfKind::None;
            if (is_self) {
                // self를 쓰지 않는 메서드는 흔하므로 경고하지 않는다. mut self만 검사한다.
                if (fn.self_kind == SelfKind::Mut && !local.assigned) {
                    diag_.warning(local.span, "method '" + fn.display_name() + "' does not modify self, so mut is not needed");
                }
                continue;
            }
            if (local.name.empty() || local.name[0] == '_') continue;
            // mut 매개변수는 바꾸기만 해도 부른 쪽에 전해지므로 쓴 것으로 본다
            bool used = local.used || (local.is_param && local.is_mut && local.assigned);
            if (!used) {
                diag_.warning(local.span,
                              std::string(local.is_param ? "unused parameter" : "unused variable") + " '" +
                                  local.name + "'",
                              "if this is intentional, prefix the name with _ (e.g. '_" + local.name + "')");
            } else if (local.is_mut && !local.assigned) {
                diag_.warning(local.span, std::string(local.is_param ? "parameter" : "variable") + " '" + local.name +
                                              "' is never modified, so mut is not needed");
            }
        }
    }

    // ---- 범위와 변수 ----

    LocalId declare(const std::string& name, Span span, Type type, bool is_mut, bool is_param) {
        auto& scope = scopes_.back();
        if (scope.count(name)) {
            diag_.error(span, "variable '" + name + "' is already declared in this block");
        }
        auto id = static_cast<LocalId>(fn_->locals.size());
        fn_->locals.push_back(LocalInfo{name, type, is_mut, is_param, span});
        scope[name] = id;
        return id;
    }

    LocalId lookup(const std::string& name) const {
        for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
            auto found = it->find(name);
            if (found != it->end()) return found->second;
        }
        return kNoLocal;
    }

    // 지금 보이는 변수 이름들 (이름 제안용)
    std::vector<std::string> visible_locals() const {
        std::vector<std::string> names;
        for (const auto& scope : scopes_) {
            for (const auto& [name, id] : scope) names.push_back(name);
        }
        return names;
    }

    // 부를 수 있는 함수 이름들 (이름 제안용)
    std::vector<std::string> callable_names() const {
        std::vector<std::string> names = kBuiltinFns;
        for (const auto* table : {&items_[module_], &imported_[module_]}) {
            for (const auto& [name, item] : *table) {
                if (item.kind == Item::Kind::Fn) names.push_back(name);
            }
        }
        for (const auto& [name, v] : bare_variants_) names.push_back(name);
        return names;
    }

    // 값이 expected 타입인지 검사한다. 틀리면 "<문맥>: int 필요 (현재: bool)" 에러.
    void expect_type(const Expr& e, Type expected, const std::string& context) {
        if (!fits(e.type, expected)) diag_.error(e.span, context + ": " + need(expected, e.type));
    }

    // target이 바꿀 수 있는 저장 위치인지 검사한다. method가 비어 있지 않으면 그 메서드를 부르는 경우다.
    // as_arg: f(mut x)처럼 mut 매개변수에 넘기는 인자
    void require_mutable(const Expr& target, const std::string& method, bool as_arg = false) {
        LocalId root = place_root(target);
        bool whole = std::holds_alternative<NameExpr>(target.kind) && !as_arg;
        std::string via = as_arg            ? " (argument passed to a mut parameter)"
                          : method.empty() ? ""
                                           : " (method that modifies the value: '" + method + "')";
        if (root == kNoLocal) {
            if (target.type != Type::Error) diag_.error(target.span, "cannot modify a temporary value" + via);
            return;
        }
        LocalInfo& info = fn_->locals[root];
        info.assigned = true;
        if (info.is_mut) return;
        bool is_self = root == 0 && fn_->self_kind != SelfKind::None;
        if (is_self) {
            diag_.error(target.span, "declare the method with 'mut self' to modify self" + via);
        } else if (info.is_param) {
            diag_.error(target.span, whole && method.empty() ? "cannot assign to parameter '" + info.name + "'"
                                                             : "cannot modify parameter '" + info.name + "'" + via);
        } else if (info.is_loop_var) {
            diag_.error(target.span,
                        whole && method.empty() ? "cannot assign to loop variable '" + info.name + "'"
                                                : "cannot modify loop variable '" + info.name + "'" + via,
                        "copy it into a 'let mut' variable to modify it (e.g. let mut v = " + info.name + ")");
        } else if (info.name.empty() || pattern_locals_.count(root)) {
            diag_.error(target.span, "cannot modify a match pattern variable: '" + info.name + "'" + via);
        } else if (whole && method.empty()) {
            diag_.error(target.span,
                        "cannot assign to immutable variable '" + info.name + "'; declare it with 'let mut' to modify it");
        } else {
            diag_.error(target.span,
                        "cannot modify immutable variable '" + info.name + "'" + via + "; declare it with 'let mut' to modify it");
        }
    }

    // ================= 블록과 문장 =================

    Type check_block(Block& block, bool new_scope = true, Type hint = Type::Error) {
        if (new_scope) scopes_.emplace_back();
        bool diverged = false;
        bool warned_unreachable = false;
        // 앞 문장이 빠져나간 뒤의 코드는 실행되지 않는다. 블록마다 첫 위치에만 경고한다.
        auto warn_if_unreachable = [&](Span span) {
            if (diverged && !warned_unreachable) {
                diag_.warning(span, "unreachable code",
                              "control already leaves earlier through return, break, continue, or panic");
                warned_unreachable = true;
            }
        };
        for (Stmt& stmt : block.stmts) {
            warn_if_unreachable(stmt.span);
            check_stmt(stmt);
            if (stmt.diverges) diverged = true;
        }
        Type type = Type::Unit;
        if (block.tail) {
            warn_if_unreachable(block.tail->span);
            type = check_expr(*block.tail, hint);
        }
        if (diverged) type = Type::Never;
        if (new_scope) scopes_.pop_back();
        block.type = type;
        return type;
    }

    void check_stmt(Stmt& stmt) {
        std::visit([&](auto& s) { check(stmt, s); }, stmt.kind);
    }

    void check(Stmt& stmt, ExprStmt& s) { stmt.diverges = shallow(check_expr(*s.expr)) == Type::Never; }

    void check(Stmt& stmt, LetStmt& s) {
        Type var_type;
        Type init;
        if (s.type) {
            var_type = resolve_type(*s.type);
            init = check_expr(*s.init, var_type);
            if (!fits(init, var_type)) diag_.error(s.init->span, "variable '" + s.name + "': " + need(var_type, init));
        } else {
            init = check_expr(*s.init);
            Type r = shallow(init);
            if (r == Type::Unit) {
                diag_.error(s.init->span, "an expression with no value (type ()) cannot be stored in a variable");
                var_type = Type::Error;
            } else if (r == Type::Never) {
                diag_.error(s.init->span, "this expression never produces a value (every path leaves through return, break, or continue)");
                var_type = Type::Error;
            } else {
                var_type = init;
            }
        }
        // 초기값을 먼저 검사한 뒤 선언한다. let x = x + 1 의 오른쪽 x는 바깥 변수다.
        s.local = declare(s.name, s.name_span, var_type, s.is_mut, /*is_param=*/false);
        stmt.diverges = shallow(init) == Type::Never;
    }

    // 대입 대상(이름, 필드, 원소)을 검사한다. 대입은 읽기가 아니므로 뿌리 변수를 used로 표시하지 않는다.
    Type check_target(Expr& e) {
        if (auto* n = std::get_if<NameExpr>(&e.kind)) {
            LocalId id = lookup(n->name);
            if (id == kNoLocal) {
                const Item* item = find_item(n->name);
                if (item && item->kind == Item::Kind::Fn) {
                    diag_.error(e.span, "cannot assign to a function name: '" + n->name + "'");
                } else {
                    diag_.error(e.span, "unknown name '" + n->name + "'", suggestion(n->name, visible_locals()));
                }
                e.type = Type::Error;
                return e.type;
            }
            n->local = id;
            note_ref(e.span, fn_->locals[id].span);
            e.type = fn_->locals[id].type;
            return e.type;
        }
        if (auto* f = std::get_if<FieldExpr>(&e.kind)) {
            Type base = check_target(*f->base);
            e.type = field_type(*f, base);
            return e.type;
        }
        if (auto* ix = std::get_if<IndexExpr>(&e.kind)) {
            Type base = check_target(*ix->base);
            check_expr(*ix->index);
            e.type = index_type(*ix, base);
            return e.type;
        }
        return check_expr(e);  // 파서가 막으므로 오지 않는다
    }

    void check(Stmt& stmt, AssignStmt& s) {
        Type target_type = check_target(*s.target);
        if (target_type != Type::Error) require_mutable(*s.target, "");

        std::string what;
        if (auto* n = std::get_if<NameExpr>(&s.target->kind)) {
            what = "variable '" + n->name + "'";
        } else if (auto* f = std::get_if<FieldExpr>(&s.target->kind)) {
            what = "field '" + f->name + "'";
        } else {
            what = "array element";
        }

        Type value = check_expr(*s.value, target_type);
        if (s.op) {
            std::string op = std::string("'") + binary_op_text(*s.op) + "='";
            bool str_ok = *s.op == BinaryOp::Add && shallow(target_type) == Type::Str;
            if (str_ok) {
                expect_type(*s.value, Type::Str, "right side of " + op);
            } else {
                Type tt = shallow(target_type);
                if (*s.op == BinaryOp::Mod && float_like(tt)) {
                    float_mod_error(s.op_span, "operator " + op, tt);
                } else if (!num_like(tt) && !fits(target_type, Type::Int)) {
                    diag_.error(s.op_span, "operator " + op + " can only be used with " + (*s.op == BinaryOp::Add ? "numbers or str" : std::string("numbers")) +
                                               " (found " + type_name(target_type) + ")");
                } else {
                    expect_type(*s.value, shallow(target_type), "right side of " + op);
                }
            }
        } else if (!fits(value, target_type)) {
            diag_.error(s.value->span, what + ": " + need(target_type, value));
        }
        stmt.diverges = shallow(value) == Type::Never;
    }

    void check(Stmt& stmt, ReturnStmt& s) {
        Type ret = fn_->ret_type;
        if (s.value) {
            Type value = check_expr(*s.value, ret);
            if (ret == Type::Unit) {
                diag_.error(stmt.span, "a function without a return type can only use return without a value");
            } else if (!fits(value, ret)) {
                diag_.error(s.value->span, "return value: " + need(ret, value));
            }
        } else if (shallow(ret).is_var()) {
            unify(ret, Type::Unit);  // 반환 타입을 추론하는 함수의 값 없는 return
        } else if (ret != Type::Unit && ret != Type::Error) {
            diag_.error(stmt.span, "return needs a value of type " + type_name(ret));
        }
        stmt.diverges = true;
    }

    void check(Stmt& stmt, BreakStmt&) {
        if (loop_depth_ == 0) diag_.error(stmt.span, "break can only be used inside a loop");
        stmt.diverges = true;
    }

    void check(Stmt& stmt, ContinueStmt&) {
        if (loop_depth_ == 0) diag_.error(stmt.span, "continue can only be used inside a loop");
        stmt.diverges = true;
    }

    void check(Stmt& stmt, WhileStmt& s) {
        check_expr(*s.cond);
        expect_type(*s.cond, Type::Bool, "while condition");
        ++loop_depth_;
        check_block(s.body);  // 본문의 값은 버린다
        --loop_depth_;
        stmt.diverges = false;
    }

    void check(Stmt& stmt, ForStmt& s) {
        Type iter = shallow(check_expr(*s.iter));
        Type index_type = Type::Error;
        Type elem_type = Type::Error;
        bool has_index = false;
        bool has_elem = false;

        if (s.range_end) {
            check_expr(*s.range_end, iter);
            index_type = check_int_operands(*s.iter, *s.range_end, s.range_end->span, "range", "range start", "range end");
            if (float_like(index_type)) {
                diag_.error(s.iter->span, "range loops only work with integers (found " + type_name(index_type) + ")");
                index_type = Type::Error;
            }
            if (s.second) diag_.error(s.second_span, "a range loop takes only one variable");
            has_index = true;
        } else {
            iter = default_int(iter);
            if (iter.is_var()) {
                Type elem = fresh(s.iter->span, "element type of the loop target");
                unify(iter, tt_.array_of(elem));
                iter = shallow(iter);
            }
            if (iter.is_array()) {
                elem_type = tt_.elem(iter);
            } else if (iter == Type::Str) {
                diag_.error(s.iter->span, "cannot iterate over a string directly",
                            "split it into an array with split_whitespace() or lines() and iterate over that");
            } else if (!skip(iter)) {
                diag_.error(s.iter->span, "for loop target: expected an array, found " + type_name(iter),
                            "integer ranges are written like 'for i in 0..n'");
            }
            has_elem = true;
            has_index = s.second.has_value();
            index_type = Type::Int;
        }

        // 반복 변수는 본문 블록 바깥 범위에 둔다. 본문에서 같은 이름으로 다시 선언(가리기)할 수 있다.
        scopes_.emplace_back();
        if (has_index && has_elem) {
            s.index_local = declare(s.first, s.first_span, index_type, false, false);
            s.elem_local = declare(*s.second, s.second_span, elem_type, false, false);
        } else if (has_elem) {
            s.elem_local = declare(s.first, s.first_span, elem_type, false, false);
        } else {
            s.index_local = declare(s.first, s.first_span, index_type, false, false);
        }
        if (s.index_local != kNoLocal) fn_->locals[s.index_local].is_loop_var = true;
        if (s.elem_local != kNoLocal) fn_->locals[s.elem_local].is_loop_var = true;
        ++loop_depth_;
        check_block(s.body);
        --loop_depth_;
        scopes_.pop_back();
        stmt.diverges = iter == Type::Never;
    }

    // ================= 식 =================

    // hint: 이 식이 들어갈 자리의 타입. 빈 배열 [], None 처럼 스스로 타입을 정할 수 없는 식이 쓴다.
    Type check_expr(Expr& e, Type hint = Type::Error) {
        Type saved = hint_;
        hint_ = hint;
        e.type = std::visit([&](auto& node) { return check(e, node); }, e.kind);
        hint_ = saved;
        return e.type;
    }

    Type check(Expr& e, IntLit&) {
        int_lits_.push_back(&e);
        Type hint = shallow(hint_);
        return hint.is_integer() ? hint : fresh_int(e.span);
    }
    Type check(Expr& e, FloatLit&) {
        float_lits_.push_back(&e);
        Type hint = shallow(hint_);
        return hint.is_float() ? hint : fresh_float(e.span);
    }
    Type check(Expr&, BoolLit&) { return Type::Bool; }
    Type check(Expr&, StrLit&) { return Type::Str; }

    // "a{x}b": x마다 Display를 구현했는지 먼저 보고, 파서가 감싸 둔 x.to_str() 호출을 검사한다.
    // Display를 먼저 보는 까닭은 두 가지다. Display 없이 to_str이라는 메서드만 둔 타입을 막고,
    // 배열처럼 to_str이 없는 타입에 "has no method 'to_str'" 대신 io.print와 같은 에러를 내려고
    Type check(Expr&, InterpExpr& interp) {
        int display = display_trait();
        bool diverges = false;
        for (ExprPtr& part : interp.exprs) {
            auto& call = std::get<CallExpr>(part->kind);
            auto& field = std::get<FieldExpr>(call.callee->kind);
            Type t = default_int(check_expr(*field.base));
            if (display >= 0 && !skip(t) && !may_satisfy(t, display)) {
                diag_.error(field.base->span,
                            "type '" + type_name(t) + "' does not implement Display (required by string interpolation)",
                            bound_help(t, display));
                part->type = Type::Error;
                continue;
            }
            part->type = check_method_call(*part, call, field, true);
            if (part->type == Type::Never) diverges = true;
        }
        interp.parts_type = tt_.array_of(Type::Str);
        return diverges ? Type::Never : Type::Str;
    }

    // 추론 변수가 남아 있어도 트레잇을 구현할 수 있는가. satisfies는 변수가 있으면 true라
    // [1, 2]나 Some(1)을 거르지 못한다. 배열은 트레잇을 구현할 수 없고, 구조체·열거형은
    // 같은 선언에 그 트레잇의 구현이 하나라도 있어야 한다
    bool may_satisfy(Type t, int trait) {
        t = tt_.zonk(t);
        if (t.is_var() || !tt_.has_var(t)) return satisfies(t, trait);
        if (t.is_array()) return false;
        if (!t.is_adt()) return true;
        for (const ImplDef& impl : tt_.impls) {
            if (impl.trait == trait && impl.target.is_adt() && impl.target.is_struct() == t.is_struct() &&
                tt_.inst(impl.target).decl == tt_.inst(t).decl) {
                return true;
            }
        }
        return false;
    }

    // prelude의 Display 트레잇 번호. prelude 없이 검사하는 경우(테스트용)에는 -1
    int display_trait() const {
        auto it = prelude_.find("Display");
        if (it == prelude_.end() || it->second.kind != Item::Kind::Trait) return -1;
        return it->second.id;
    }
    Type check(Expr&, UnitLit&) { return Type::Unit; }

    Type check(Expr& e, NameExpr& name) {
        if (name.name == kCompletionName) {
            complete_names();
            return Type::Error;
        }
        LocalId id = lookup(name.name);
        if (id != kNoLocal) {
            name.local = id;
            note_ref(e.span, fn_->locals[id].span);
            fn_->locals[id].used = true;
            return fn_->locals[id].type;
        }
        if (name.name == "panic") {
            diag_.error(e.span, "a function name cannot be used as a value: '" + name.name + "'");
            return Type::Error;
        }
        if (name.name == "self") {
            diag_.error(e.span, "self can only be used inside methods of an impl block");
            return Type::Error;
        }
        std::optional<PathRes> path = resolve_path(e);
        if (path) return path_value(e, *path);
        std::vector<std::string> names = visible_locals();
        for (const auto& [alias, m] : imports_[module_]) names.push_back(alias);
        std::string help = suggestion(name.name, names);
        for (const ImportDecl& imp : prog_.modules[module_].imports) {
            // import a.b.{x}는 이름만 가져오고 모듈 이름 b는 가져오지 않는다
            if (imp.has_names && imp.module >= 0 && prog_.modules[imp.module].name == name.name) {
                help = "to use it as a module name, also add 'import " + prog_.modules[imp.module].path + "'";
            }
        }
        diag_.error(e.span, "unknown name '" + name.name + "'", help);
        return Type::Error;
    }

    // 이름 경로를 값으로 썼다. 값이 없는 변형이면 열거형 값이 되고, 나머지는 에러다.
    Type path_value(Expr& e, const PathRes& path) {
        switch (path.kind) {
            case PathRes::Kind::Error: return Type::Error;
            case PathRes::Kind::Variant: {
                const VariantDef& v = tt_.enums[path.id].variants[path.variant];
                if (!v.payload.empty()) {
                    std::string shown = variant_display(path.id, path.variant);
                    diag_.error(e.span, "this variant holds values: '" + shown + "'",
                                "e.g. " + shown + "(" + std::string(v.payload.size() == 1 ? "x" : "x, y") + ")");
                    return Type::Error;
                }
                std::vector<ExprPtr> no_args;
                return make_enum(e, path.id, path.variant, std::move(no_args));
            }
            case PathRes::Kind::Fn:
                return fn_value(e, path.id);
            case PathRes::Kind::Struct:
                diag_.error(e.span, "a struct name cannot be used as a value: '" + path.name + "'",
                            "create a value with " + path.name + " { ... }");
                return Type::Error;
            case PathRes::Kind::Enum:
                diag_.error(e.span, "an enum name cannot be used as a value: '" + path.name + "'",
                            "use a variant (e.g. " + path.name + "." + tt_.enums[path.id].variants[0].name + ")");
                return Type::Error;
            case PathRes::Kind::Trait:
                diag_.error(e.span, "a trait name cannot be used as a value: '" + path.name + "'");
                return Type::Error;
            case PathRes::Kind::Module:
                diag_.error(e.span, "a module name cannot be used as a value: '" + path.name + "'");
                return Type::Error;
        }
        return Type::Error;
    }

    // 함수 이름을 값으로 썼다. e를 FnRef로 바꾼다. 제네릭 함수의 타입 인자는 들어갈 자리의 타입(hint_)과
    // 맞춰 보고, 그래도 남으면 함수가 끝날 때 정한다 (호출의 타입 인자와 같다)
    Type fn_value(Expr& e, FnId id) {
        need_ret_type(id);
        const FnDecl& target = prog_.fns[id];
        std::string what = "function value '" + target.name + "'";
        std::vector<Type> targs = fresh_args(target.type_params, e.span, what);
        FnSig sig;
        for (size_t i = 0; i < target.param_types.size(); ++i) {
            sig.params.push_back(tt_.subst(target.param_types[i], targs));
            sig.muts.push_back(target.params[i].is_mut);
        }
        // 반환 타입을 추론하는 중인 함수(재귀)는 에러 타입으로 본다
        bool recursing = fn_check_[id] == FnCheck::InProgress && target.infer_ret;
        sig.ret = recursing ? Type::Error : tt_.subst(target.ret_type, targs);
        Type t = tt_.fn_of(std::move(sig));
        if (shallow(hint_) != Type::Error && !targs.empty()) unify(t, hint_);
        require_bounds(target.type_params, targs, e.span, what);
        e.kind = FnRef{id, std::move(targs)};
        return t;
    }

    Type check(Expr& e, FnRef&) { return e.type; }  // sema가 만든 노드라 다시 검사하지 않는다

    // 열거형 값을 만든다. e를 EnumLit로 바꾸고 인자를 검사한다
    Type make_enum(Expr& e, int enum_decl, int variant, std::vector<ExprPtr> args) {
        Type hint = shallow(hint_);
        const EnumDef& def = tt_.enums[enum_decl];
        std::string shown = variant_display(enum_decl, variant);
        std::vector<Type> targs = fresh_args(def.generics, e.span, "'" + shown + "'");
        Type result = tt_.enum_of(enum_decl, targs);
        if (hint.is_enum() && tt_.inst(hint).decl == enum_decl) unify(result, hint);
        std::vector<Type> payload = tt_.payload_types(result, variant);

        e.kind = EnumLit{variant, std::move(args)};
        auto& lit = std::get<EnumLit>(e.kind);
        bool diverges = false;
        for (size_t i = 0; i < lit.args.size(); ++i) {
            Type h = i < payload.size() ? payload[i] : Type::Error;
            if (shallow(check_expr(*lit.args[i], h)) == Type::Never) diverges = true;
        }
        if (lit.args.size() != payload.size()) {
            diag_.error(e.span, "variant '" + shown + "': expected " + count_text(payload.size(), "value") + ", found " +
                                    std::to_string(lit.args.size()));
        }
        for (size_t i = 0; i < lit.args.size() && i < payload.size(); ++i) {
            const Expr& a = *lit.args[i];
            if (shallow(a.type) == Type::Unit && shallow(payload[i]) != Type::Unit) {
                diag_.error(a.span, "an expression with no value (type ()) cannot be stored in a variant");
                continue;
            }
            expect_type(a, payload[i], "value " + std::to_string(i + 1) + " of variant '" + shown + "'");
        }
        require_bounds(def.generics, targs, e.span, "enum '" + def.name + "'");
        return diverges ? Type::Never : result;
    }

    Type check(Expr& e, UnaryExpr& u) {
        Type t = shallow(check_expr(*u.operand, u.op == UnaryOp::Neg ? hint_ : Type::Error));
        if (t == Type::Never) return Type::Never;
        if (u.op == UnaryOp::Neg) {
            if (auto* lit = std::get_if<IntLit>(&u.operand->kind)) lit->negated = true;
            if (num_like(t)) {
                negs_.push_back(&e);
                return t;
            }
            expect_type(*u.operand, Type::Int, "operator '-'");
            return Type::Int;
        }
        expect_type(*u.operand, Type::Bool, "operator '!'");
        return Type::Bool;
    }

    Type check(Expr&, BinaryExpr& b) {
        bool logic = b.op == BinaryOp::And || b.op == BinaryOp::Or;
        Type lt = shallow(check_expr(*b.lhs, is_arithmetic(b.op) ? hint_ : Type::Error));
        Type rt = shallow(check_expr(*b.rhs, logic ? Type::Error : lt));
        std::string op = "operator '" + std::string(binary_op_text(b.op)) + "'";

        Type result = Type::Bool;
        if (b.op == BinaryOp::And || b.op == BinaryOp::Or) {
            expect_type(*b.lhs, Type::Bool, op);
            expect_type(*b.rhs, Type::Bool, op);
        } else if (b.op == BinaryOp::Eq || b.op == BinaryOp::Ne) {
            check_equality(b, lt, rt, op);
        } else {
            // 산술 연산과 대소 비교. 문자열에는 연결 +만 된다. 대소 비교 연산자는 없다:
            // 연산자는 꼭 필요한 것만 둔다 (docs/decisions/d08-few-operators.md)
            bool any_str = lt == Type::Str || rt == Type::Str;
            if (is_comparison(b.op) && any_str) {
                diag_.error(b.op_span, op + " cannot be used with str", "strings can only be compared with == and !=");
            } else if (b.op == BinaryOp::Add && any_str) {
                if (!skip(lt) && !skip(rt) && !unify(lt, rt)) {
                    Type other = lt == Type::Str ? rt : lt;
                    std::string help = int_like(other) || other == Type::Bool
                                           ? "use to_str() to convert the value to a string (e.g. n.to_str())"
                                           : "";
                    diag_.error(b.op_span,
                                "mismatched types for " + op + " (" + type_name(lt) + ", " + type_name(rt) + ")", help);
                }
                if (b.op == BinaryOp::Add) result = Type::Str;
            } else {
                Type t = check_int_operands(*b.lhs, *b.rhs, b.op_span, op);
                if (b.op == BinaryOp::Mod && float_like(t)) {
                    float_mod_error(b.op_span, op, t);
                    t = Type::Error;
                }
                if (is_arithmetic(b.op)) result = t;
            }
        }

        // 왼쪽이 빠져나가면 전체가 빠져나간다. &&, ||의 오른쪽은 실행되지 않을 수도 있으므로 예외다.
        if (lt == Type::Never) return Type::Never;
        if (rt == Type::Never && b.op != BinaryOp::And && b.op != BinaryOp::Or) return Type::Never;
        return result;
    }

    // 실수에는 %가 없다. 자주 쓰지 않고, 결과의 부호를 정하는 규칙이 언어마다 달라 헷갈리기 때문이다
    void float_mod_error(Span span, const std::string& op, Type t) {
        diag_.error(span, op + " can only be used with integers (found " + type_name(t) + ")");
    }

    // 산술·대소 비교의 두 피연산자. 같은 숫자 타입(정수나 실수)이어야 한다. 그 타입을 돌려준다
    Type check_int_operands(const Expr& lhs, const Expr& rhs, Span op_span, const std::string& op,
                            const std::string& lhs_what = "", const std::string& rhs_what = "") {
        Type lt = shallow(lhs.type);
        Type rt = shallow(rhs.type);
        bool bad = false;
        for (const Expr* side : {&lhs, &rhs}) {
            Type t = shallow(side->type);
            if (!skip(t) && !num_like(t) && !t.is_var()) {
                const std::string& what = side == &lhs ? lhs_what : rhs_what;
                expect_type(*side, Type::Int, what.empty() ? op : what);
                bad = true;
            }
        }
        if (bad) return Type::Int;
        if (skip(lt) || skip(rt)) return skip(lt) ? (skip(rt) ? Type::Int : rt) : lt;
        if (!unify(lt, rt)) {
            bool int_lit_with_float = (is_int_var(lt) && float_like(rt)) || (is_int_var(rt) && float_like(lt));
            diag_.error(op_span, "mismatched types for " + op + " (" + type_name(lt) + ", " + type_name(rt) + ")",
                        int_lit_with_float ? "write float literals with a decimal point (e.g. 1.0)"
                                           : "convert one side with a conversion method (e.g. x.to_" + type_name_for_conv(rt) + "())");
            return Type::Error;  // 이어지는 연산에서 같은 에러가 또 나지 않게 한다
        }
        Type t = shallow(lt);
        if (t.is_var() && !num_like(t)) unify(t, Type::Int);  // 타입을 모르는 두 값: 예전처럼 int
        return shallow(lt);
    }

    // 변환 메서드 이름에 쓸 타입 이름. int는 to_i64(), 정해지지 않은 숫자 변수는 int나 f64다
    std::string type_name_for_conv(Type t) const {
        t = shallow(t);
        if (t == Type::Int || is_int_var(t)) return "i64";
        if (is_float_var(t)) return "f64";
        return type_name(t);
    }

    void check_equality(const BinaryExpr& b, Type lt, Type rt, const std::string& op) {
        if (skip(lt) || skip(rt)) return;
        for (const Expr* side : {b.lhs.get(), b.rhs.get()}) {
            if (!is_value_type(shallow(side->type))) {
                diag_.error(side->span, op + ": expected a value, found " + type_name(side->type));
                return;
            }
        }
        if (!unify(lt, rt)) {
            diag_.error(b.op_span, "mismatched types for " + op + " (" + type_name(lt) + ", " + type_name(rt) + ")");
            return;
        }
        Type t = tt_.zonk(lt);
        if (tt_.has_param(t)) {
            if (!satisfies(t, kEqTrait)) {
                diag_.error(b.op_span, op + ": comparing type parameters requires an Eq bound (found " + type_name(t) + ")",
                            "e.g. fn f<T: Eq>(a: T, b: T)");
            }
            return;
        }
        std::set<std::pair<int, int>> visiting;
        if (!is_eq_type(t, visiting)) {
            diag_.error(b.op_span, op + ": function values cannot be compared (found " + type_name(t) + ")",
                        t.is_fn() ? "" : "type '" + type_name(t) + "' contains a function value");
        }
    }

    // ---- 호출 ----

    Type check(Expr& e, CallExpr& call) {
        if (auto* callee = std::get_if<NameExpr>(&call.callee->kind); callee && callee->name == kCompletionName) {
            complete_names();
            check_args_loose(call);
            return Type::Error;
        }
        if (auto* field = std::get_if<FieldExpr>(&call.callee->kind); field && field->name == kCompletionName) {
            complete_after_dot(*field);
            check_args_loose(call);
            return Type::Error;
        }
        if (auto* callee = std::get_if<NameExpr>(&call.callee->kind)) return check_name_call(e, call, *callee);
        if (auto* field = std::get_if<FieldExpr>(&call.callee->kind)) {
            std::optional<PathRes> path = resolve_path(*call.callee);
            if (path && path->kind != PathRes::Kind::Error) return check_path_call(e, call, *path);
            if (path) {
                check_args_loose(call);
                return Type::Error;
            }
            std::optional<PathRes> base = resolve_path(*field->base);
            // Light.Red.name(): 값이 없는 변형은 값이므로 메서드를 부를 수 있다
            if (base && base->kind == PathRes::Kind::Variant) return check_method_call(e, call, *field);
            if (base) {
                if (base->kind == PathRes::Kind::Struct || base->kind == PathRes::Kind::Enum) {
                    return check_static_call(e, call, *field, *base);
                }
                if (base->kind != PathRes::Kind::Error) path_value(*field->base, *base);
                check_args_loose(call);
                return Type::Error;
            }
            return check_method_call(e, call, *field);
        }
        return check_callee_value(e, call, check_expr(*call.callee), "function value");
    }

    // 함수 값 호출: f(1), fs[0](1), make()(1). callee_type은 callee 식의 타입이다
    Type check_callee_value(Expr& e, CallExpr& call, Type callee_type, const std::string& what) {
        Type t = shallow(default_int(callee_type));  // let x = 1 뒤의 x(2): "type unknown" 대신 int로 알린다
        if (t.is_fn()) {
            call.indirect = true;
            const FnSig sig = tt_.fn_sig(t);
            bool diverges = check_args(e, call, sig.params, what, sig.muts);
            return diverges ? Type::Never : sig.ret;
        }
        bool diverges = check_args_loose(call);
        if (skip(t)) return t == Type::Never || diverges ? Type::Never : Type::Error;
        if (t.is_var()) {
            diag_.error(call.callee->span, "cannot call this value because its type is unknown",
                        "add a type annotation (e.g. let f: fn(int) => int = ...)");
        } else if (auto* n = std::get_if<NameExpr>(&call.callee->kind)) {
            diag_.error(call.callee->span, "cannot call '" + n->name + "' (a variable of type " + type_name(t) + ")");
        } else {
            diag_.error(call.callee->span, "cannot call a value of type " + type_name(t));
        }
        return Type::Error;
    }

    Type check_name_call(Expr& e, CallExpr& call, NameExpr& callee) {
        const std::string& name = callee.name;

        if (lookup(name) != kNoLocal) {
            return check_callee_value(e, call, check_expr(*call.callee), "function value '" + name + "'");
        }

        // panic("메시지"): 위치와 메시지를 출력하고 프로그램을 끝낸다. 돌아오지 않으므로 타입은 !
        if (name == "panic") {
            call.builtin = Builtin::Panic;
            check_args_loose(call);
            if (call.args.size() != 1) {
                diag_.error(e.span, "panic takes 1 argument, found " + std::to_string(call.args.size()));
            } else {
                expect_type(*call.args[0], Type::Str, "panic message");
            }
            return Type::Never;
        }

        if (auto sig = internal_fn(name)) {
            if (!prog_.modules[module_].is_std) {
                diag_.error(call.callee->span, "internal functions can only be used inside the standard library: '" + name + "'");
                check_args_loose(call);
                return Type::Error;
            }
            call.builtin = sig->builtin;
            bool diverges = check_args(e, call, sig->params, "function '" + name + "'");
            return diverges ? Type::Never : sig->ret;
        }

        std::optional<PathRes> path = resolve_path(*call.callee);
        bool io_imported = false;
        for (const auto& [alias, m] : imports_[module_]) io_imported = io_imported || prog_.modules[m].path == "std.io";
        if (!path && name == "print" && !io_imported) {
            diag_.error(call.callee->span, "print is not a built-in function; it is in the std.io module",
                        "add 'import std.io' at the top of the file and call io.print(...)");
            check_args_loose(call);
            return Type::Error;
        }
        if (!path) {
            std::string help = suggestion(name, callable_names());
            if (help.empty()) {
                // 가져온 모듈의 공개 함수 중 비슷한 것: prnt → io.print
                for (const auto& [alias, m] : imports_[module_]) {
                    std::vector<std::string> fns;
                    for (const auto& [n, item] : items_[m]) {
                        if (item.kind == Item::Kind::Fn && item_exported(item)) fns.push_back(n);
                    }
                    std::string best = closest_name(name, fns);
                    if (name == best || std::find(fns.begin(), fns.end(), name) != fns.end()) best = name;
                    if (!best.empty()) {
                        help = "a similar name exists: '" + alias + "." + best + "'";
                        break;
                    }
                }
            }
            diag_.error(call.callee->span, "unknown function '" + name + "'", help);
            check_args_loose(call);
            return Type::Error;
        }
        return check_path_call(e, call, *path);
    }

    // f(x), point.origin(), Shape.Circle(1), Some(x)
    Type check_path_call(Expr& e, CallExpr& call, const PathRes& path) {
        switch (path.kind) {
            case PathRes::Kind::Fn: {
                const FnDecl& target = prog_.fns[path.id];
                call.fn = path.id;
                std::vector<Type> targs = fresh_args(target.type_params, e.span, "function '" + target.name + "'");
                return finish_call(e, call, targs, false, "function '" + target.name + "'");
            }
            case PathRes::Kind::Variant: {
                reject_mut_args(call, "enum variant");
                std::vector<ExprPtr> args = std::move(call.args);
                return make_enum(e, path.id, path.variant, std::move(args));
            }
            case PathRes::Kind::Struct:
                diag_.error(call.callee->span, "a struct cannot be called like a function: '" + path.name + "'",
                            "create a value with " + path.name + " { ... } or call a static method (e.g. " + path.name +
                                ".new())");
                break;
            case PathRes::Kind::Enum:
                diag_.error(call.callee->span, "an enum cannot be called like a function: '" + path.name + "'",
                            "use a variant (e.g. " + path.name + "." + tt_.enums[path.id].variants[0].name + "(...))");
                break;
            case PathRes::Kind::Trait:
                diag_.error(call.callee->span, "a trait cannot be called like a function: '" + path.name + "'");
                break;
            case PathRes::Kind::Module:
                diag_.error(call.callee->span, "a module cannot be called like a function: '" + path.name + "'");
                break;
            case PathRes::Kind::Error:
                break;
        }
        check_args_loose(call);
        return Type::Error;
    }

    // call.fn이 정해진 호출을 마무리한다. targs: 함수의 타입 매개변수에 넣을 타입
    Type finish_call(Expr& e, CallExpr& call, const std::vector<Type>& targs, bool receiver, const std::string& what) {
        need_ret_type(call.fn);
        const FnDecl& target = prog_.fns[call.fn];
        std::vector<Type> params;
        for (size_t i = receiver ? 1 : 0; i < target.param_types.size(); ++i) {
            params.push_back(tt_.subst(target.param_types[i], targs));
        }
        // 반환 타입을 추론하는 중인 함수(재귀)는 에러 타입으로 본다
        Type ret = fn_check_[call.fn] == FnCheck::InProgress && target.infer_ret ? Type::Error : tt_.subst(target.ret_type, targs);
        // 결과가 들어갈 자리의 타입을 먼저 맞춰 보면 인자의 타입을 더 잘 정할 수 있다 (예: let v: [int] = empty())
        if (shallow(hint_) != Type::Error && !targs.empty()) unify(ret, hint_);
        call.type_args = targs;
        bool diverges = check_args(e, call, params, what, param_muts(target, receiver));
        // 인자 수가 틀렸으면 이미 보고했다. 남은 타입 인자는 에러 타입으로 정해 연쇄 에러를 막는다
        if (call.args.size() != params.size()) {
            for (Type t : targs) bind_leftover(t);
        }
        require_bounds(target.type_params, targs, e.span, what);
        return diverges ? Type::Never : ret;
    }

    // Point.new(1, 2)
    Type check_static_call(Expr& e, CallExpr& call, FieldExpr& field, const PathRes& owner) {
        call.callee->type = Type::Error;
        field.base->type = Type::Error;
        bool is_enum = owner.kind == PathRes::Kind::Enum;
        const auto& methods = is_enum ? tt_.enums[owner.id].methods : tt_.structs[owner.id].methods;
        std::string kind = is_enum ? "enum" : "struct";
        std::string type_display = is_enum ? tt_.enums[owner.id].name : tt_.structs[owner.id].name;
        auto it = methods.find(field.name);
        if (it == methods.end()) {
            std::vector<std::string> names = keys_of(methods);
            if (is_enum) {
                for (const VariantDef& v : tt_.enums[owner.id].variants) names.push_back(v.name);
            }
            diag_.error(field.name_span, kind + " '" + type_display + "' has no method '" + field.name + "'",
                        suggestion(field.name, names));
            check_args_loose(call);
            return Type::Error;
        }
        const FnDecl& target = prog_.fns[it->second];
        if (target.self_kind != SelfKind::None) {
            diag_.error(field.name_span, "a method that takes self cannot be called on the " + kind + " name: '" + field.name + "'",
                        "call it on a value (e.g. p." + field.name + "(...))");
            check_args_loose(call);
            return Type::Error;
        }
        call.fn = it->second;
        note_ref(field.name_span, target.name_span);
        std::vector<Type> targs = fresh_args(target.type_params, e.span, "method '" + target.display_name() + "'");
        return finish_call(e, call, targs, false, "method '" + target.display_name() + "'");
    }

    // p.dist2(q), v.push(1), s.len(), x.show()
    // base_checked: 받는 값(field.base)을 이미 검사했다 (문자열 보간)
    Type check_method_call(Expr& e, CallExpr& call, FieldExpr& field, bool base_checked = false) {
        Type recv = default_int(base_checked ? field.base->type : check_expr(*field.base));
        call.callee->type = Type::Error;
        if (skip(recv)) {
            bool diverges = check_args_loose(call);
            return recv == Type::Never || diverges ? Type::Never : Type::Error;
        }
        if (recv.is_var()) {
            diag_.error(field.name_span, "cannot find the method because the value's type is unknown: '" + field.name + "'",
                        "add a type annotation to the variable");
            check_args_loose(call);
            return Type::Error;
        }
        call.has_receiver = true;

        // 타입 매개변수: 제약으로 준 트레잇의 메서드
        if (recv.is_param()) {
            const TypeParamInfo& p = (*ctx_)[recv.id];
            for (int t : p.bounds) {
                const TraitDef& trait = tt_.traits[t];
                auto it = trait.methods.find(field.name);
                if (it == trait.methods.end()) continue;
                call.trait = t;
                call.trait_method = field.name;
                if (it->second >= 0) note_ref(field.name_span, prog_.fns[it->second].name_span);
                if (t == kHashTrait) return check_args(e, call, {}, "method 'hash'") ? Type::Never : Type::Int;
                const FnDecl& decl = prog_.fns[it->second];
                call.mut_receiver = decl.self_kind == SelfKind::Mut;
                if (call.mut_receiver) require_mutable(*field.base, field.name);
                std::vector<Type> params(decl.param_types.begin() + 1, decl.param_types.end());
                bool diverges = check_args(e, call, params, "method '" + trait.name + "." + field.name + "'",
                                           param_muts(decl, true));
                return diverges ? Type::Never : decl.ret_type;
            }
            diag_.error(field.name_span, "type parameter '" + p.name + "' has no method '" + field.name + "'",
                        "add a bound (e.g. " + p.name + ": Show)");
            check_args_loose(call);
            return Type::Error;
        }

        // 구조체·열거형 자체의 메서드
        if (recv.is_adt()) {
            const auto& methods = recv.is_enum() ? tt_.edef(recv).methods : tt_.sdef(recv).methods;
            auto it = methods.find(field.name);
            if (it != methods.end()) {
                const FnDecl& target = prog_.fns[it->second];
                std::string type_display = recv.is_enum() ? tt_.edef(recv).name : tt_.sdef(recv).name;
                if (target.self_kind == SelfKind::None) {
                    diag_.error(field.name_span,
                                "a static method without self cannot be called on a value: '" + field.name + "'",
                                "call it on the " + std::string(recv.is_enum() ? "enum" : "struct") + " name, like " +
                                    type_display + "." + field.name + "(...)");
                    check_args_loose(call);
                    return Type::Error;
                }
                call.fn = it->second;
                note_ref(field.name_span, target.name_span);
                call.mut_receiver = target.self_kind == SelfKind::Mut;
                if (call.mut_receiver) require_mutable(*field.base, field.name);
                std::vector<Type> targs = tt_.inst(recv).args;
                for (size_t i = targs.size(); i < target.type_params.size(); ++i) {
                    targs.push_back(fresh(e.span, "type argument " + target.type_params[i].name + " of method '" +
                                                      target.display_name() + "'"));
                }
                return finish_call(e, call, targs, true, "method '" + target.display_name() + "'");
            }
        }

        // 트레잇 구현의 메서드
        for (const ImplDef& impl : tt_.impls) {
            if (!(impl.target == recv)) continue;
            auto it = impl.methods.find(field.name);
            if (it == impl.methods.end()) continue;
            const FnDecl& target = prog_.fns[it->second];
            call.fn = it->second;
            note_ref(field.name_span, target.name_span);
            call.mut_receiver = target.self_kind == SelfKind::Mut;
            if (call.mut_receiver) require_mutable(*field.base, field.name);
            return finish_call(e, call, {}, true, "method '" + target.display_name() + "'");
        }

        // 기본 타입의 내장 메서드
        if (auto sig = builtin_method(recv, field.name)) {
            call.builtin = sig->builtin;
            call.mut_receiver = sig->mut_self;
            if (sig->mut_self) require_mutable(*field.base, field.name);
            bool diverges = check_args(e, call, sig->params, "method '" + field.name + "'");
            return diverges ? Type::Never : sig->ret;
        }

        if (recv.is_array() && field.name == "join") {
            // join은 [str]에만 있다. "메서드가 없다"고 하면 join이 아예 없는 것처럼 읽히므로 따로 알린다
            Type elem = shallow(tt_.elem(recv));
            if (elem.is_var() && !is_int_var(elem) && !is_float_var(elem)) {
                diag_.error(field.name_span, "cannot find the method because the array's element type is unknown: 'join'",
                            "add a type annotation to the variable (e.g. let xs: [str] = [])");
            } else {
                diag_.error(field.name_span, "'join' needs an array of strings, found '" + type_name(recv) + "'",
                            "convert the elements to str first (e.g. with \"{x}\")");
            }
        } else if (recv.is_struct() && tt_.sdef(recv).field_index.count(field.name)) {
            // 필드에 담은 함수. 필드와 같은 이름의 메서드는 없으므로(check_field_method_names) 뜻이 하나다
            call.has_receiver = false;
            Type t = shallow(field_type(field, recv));
            call.callee->type = t;
            if (t.is_fn()) return check_callee_value(e, call, t, "function value '" + field.name + "'");
            diag_.error(field.name_span, "a field cannot be called: '" + field.name + "'",
                        "its type is " + type_name(t) + ", not a function type");
        } else if (recv.is_adt()) {
            const auto& methods = recv.is_enum() ? tt_.edef(recv).methods : tt_.sdef(recv).methods;
            std::vector<std::string> names = keys_of(methods);
            for (const ImplDef& impl : tt_.impls) {
                if (impl.target == recv) {
                    for (const auto& [n, f] : impl.methods) names.push_back(n);
                }
            }
            std::string kind = recv.is_enum() ? "enum" : "struct";
            std::string type_display = recv.is_enum() ? tt_.edef(recv).name : tt_.sdef(recv).name;
            diag_.error(field.name_span, kind + " '" + type_display + "' has no method '" + field.name + "'",
                        suggestion(field.name, names));
        } else {
            std::vector<std::string> names = builtin_method_names(recv);
            for (const ImplDef& impl : tt_.impls) {
                if (impl.target == recv) {
                    for (const auto& [n, f] : impl.methods) names.push_back(n);
                }
            }
            diag_.error(field.name_span, "type " + type_name(recv) + " has no method '" + field.name + "'",
                        suggestion(field.name, names));
        }
        check_args_loose(call);
        return Type::Error;
    }

    // int, bool, str, 배열에 붙은 내장 메서드
    std::optional<BuiltinSig> builtin_method(Type recv, const std::string& name) {
        if (recv.is_array()) {
            Type elem = tt_.elem(recv);
            if (name == "len") return BuiltinSig{Builtin::ArrLen, {}, Type::Int};
            if (name == "push") return BuiltinSig{Builtin::ArrPush, {elem}, Type::Unit, true};
            if (name == "pop") return BuiltinSig{Builtin::ArrPop, {}, elem, true};
            if (name == "join" && shallow(elem) == Type::Str) return BuiltinSig{Builtin::StrJoin, {Type::Str}, Type::Str};
            return std::nullopt;
        }
        if (recv == Type::Str) {
            Type strs = tt_.array_of(Type::Str);
            if (name == "len") return BuiltinSig{Builtin::StrLen, {}, Type::Int};
            if (name == "byte_at") return BuiltinSig{Builtin::StrByteAt, {Type::Int}, Type::Int};
            if (name == "slice") return BuiltinSig{Builtin::StrSlice, {Type::Int, Type::Int}, Type::Str};
            if (name == "split") return BuiltinSig{Builtin::StrSplit, {Type::Str}, strs};
            if (name == "split_whitespace") return BuiltinSig{Builtin::StrSplitWs, {}, strs};
            if (name == "lines") return BuiltinSig{Builtin::StrLines, {}, strs};
            if (name == "trim") return BuiltinSig{Builtin::StrTrim, {}, Type::Str};
            if (name == "contains") return BuiltinSig{Builtin::StrContains, {Type::Str}, Type::Bool};
            if (name == "starts_with") return BuiltinSig{Builtin::StrStartsWith, {Type::Str}, Type::Bool};
            if (name == "hash") return BuiltinSig{Builtin::HashStr, {}, Type::Int};
            if (name == "to_int" && prog_.option_enum >= 0) {
                return BuiltinSig{Builtin::StrToInt, {}, tt_.enum_of(prog_.option_enum, {Type::Int})};
            }
            // to_i8() ~ to_u64(), to_f32(), to_f64(): 그 타입으로 읽는다
            auto parse = [&](const IntTypeName& n) -> std::optional<BuiltinSig> {
                if (name != std::string("to_") + n.name || prog_.option_enum < 0) return std::nullopt;
                return BuiltinSig{Builtin::StrToInt, {}, tt_.enum_of(prog_.option_enum, {n.type})};
            };
            for (const IntTypeName& n : kIntTypes) {
                if (auto sig = parse(n)) return sig;
            }
            for (const IntTypeName& n : kFloatTypes) {
                if (auto sig = parse(n)) return sig;
            }
            return std::nullopt;
        }
        if (recv.is_integer() || recv.is_float()) {
            for (const IntTypeName& n : kFloatTypes) {
                if (name == std::string("to_") + n.name) return BuiltinSig{Builtin::IntConv, {}, n.type};
            }
        }
        if (recv.is_float()) {
            for (const IntTypeName& n : kIntTypes) {
                if (name == std::string("to_") + n.name) return BuiltinSig{Builtin::IntConv, {}, n.type};
            }
            return std::nullopt;
        }
        if (recv.is_integer()) {
            if (name == "hash") return BuiltinSig{Builtin::HashInt, {}, Type::Int};
            if (name == "wrapping_add") return BuiltinSig{Builtin::WrapAdd, {recv}, recv};
            if (name == "wrapping_sub") return BuiltinSig{Builtin::WrapSub, {recv}, recv};
            if (name == "wrapping_mul") return BuiltinSig{Builtin::WrapMul, {recv}, recv};
            for (const IntTypeName& n : kIntTypes) {
                if (name == std::string("to_") + n.name) return BuiltinSig{Builtin::IntConv, {}, n.type};
            }
            return std::nullopt;
        }
        if (recv == Type::Bool && name == "hash") return BuiltinSig{Builtin::HashBool, {}, Type::Int};
        return std::nullopt;
    }

    std::vector<std::string> builtin_method_names(Type recv) const {
        if (recv.is_array()) {
            if (tt_.elem(recv) == Type::Str) return {"len", "push", "pop", "join"};
            return {"len", "push", "pop"};
        }
        std::vector<std::string> convs;
        for (const IntTypeName& n : kIntTypes) convs.push_back(std::string("to_") + n.name);
        if (recv == Type::Str) {
            std::vector<std::string> names = {"len",  "byte_at",  "slice",       "split", "split_whitespace", "lines",
                                              "trim", "contains", "starts_with", "hash",  "to_int"};
            names.insert(names.end(), convs.begin(), convs.end());
            names.insert(names.end(), {"to_f32", "to_f64"});
            return names;
        }
        convs.insert(convs.end(), {"to_f32", "to_f64"});
        if (recv.is_float()) return convs;
        if (recv.is_integer()) {
            convs.insert(convs.end(), {"hash", "wrapping_add", "wrapping_sub", "wrapping_mul"});
            return convs;
        }
        if (recv == Type::Bool) return {"hash"};
        return {};
    }

    // 인자를 매개변수 타입과 맞춰 검사한다. 빠져나가는 인자가 있으면 true.
    // muts[i]: params[i]가 mut 매개변수인가 (비어 있으면 모두 아니다)
    bool check_args(const Expr& e, CallExpr& call, const std::vector<Type>& params, const std::string& what,
                    const std::vector<bool>& muts = {}) {
        bool diverges = false;
        for (size_t i = 0; i < call.args.size(); ++i) {
            Type hint = i < params.size() ? params[i] : Type::Error;
            if (shallow(check_expr(*call.args[i], hint)) == Type::Never) diverges = true;
        }
        if (call.args.size() != params.size()) {
            diag_.error(e.span, what + ": expected " + count_text(params.size(), "argument") + ", found " +
                                    std::to_string(call.args.size()));
        }
        for (size_t i = 0; i < call.args.size() && i < params.size(); ++i) {
            expect_type(*call.args[i], params[i], "argument " + std::to_string(i + 1) + " of " + what);
        }
        check_mut_args(call, what, muts);
        return diverges;
    }

    // mut 매개변수에는 f(mut x)처럼 mut를 붙여 바꿀 수 있는 위치를 넘긴다. 같은 변수를 두 번 넘길 수 없다
    void check_mut_args(CallExpr& call, const std::string& what, const std::vector<bool>& muts) {
        std::vector<LocalId> roots;  // 바뀌는 변수들. 받는 값이 바뀌면(mut self) 그것도 넣는다
        if (call.has_receiver && call.mut_receiver) {
            if (auto* f = std::get_if<FieldExpr>(&call.callee->kind)) roots.push_back(place_root(*f->base));
        }
        for (size_t i = 0; i < call.args.size(); ++i) {
            const Expr& arg = *call.args[i];
            bool want = i < muts.size() && muts[i];
            bool has = i < call.mut_args.size() && call.mut_args[i];
            std::string nth = "argument " + std::to_string(i + 1) + " of " + what;
            if (want && !has) {
                diag_.error(arg.span, nth + " is a mut parameter, so the call must also say mut",
                            "add mut before the argument (e.g. f(mut x))");
            } else if (!want && has) {
                diag_.error(arg.span, nth + " is not a mut parameter, so it cannot take mut");
            } else if (want && has) {
                require_mutable(arg, "", /*as_arg=*/true);
                LocalId root = place_root(arg);
                if (root == kNoLocal) continue;
                if (std::find(roots.begin(), roots.end(), root) != roots.end()) {
                    diag_.error(arg.span, "cannot pass the same variable '" + fn_->locals[root].name + "' as mut twice",
                                "both parameters would modify the same variable inside the function");
                }
                roots.push_back(root);
            }
        }
    }

    // mut 매개변수가 없는 곳(열거형 변형 등)에서 f(mut x)를 쓰면 에러
    void reject_mut_args(const CallExpr& call, const std::string& what) {
        for (size_t i = 0; i < call.args.size() && i < call.mut_args.size(); ++i) {
            if (call.mut_args[i]) diag_.error(call.args[i]->span, "cannot pass mut arguments to " + what);
        }
    }

    // 함수의 매개변수마다 mut 매개변수인지. receiver면 self를 뺀다
    static std::vector<bool> param_muts(const FnDecl& fn, bool receiver) {
        std::vector<bool> muts;
        for (size_t i = receiver ? 1 : 0; i < fn.params.size(); ++i) muts.push_back(fn.params[i].is_mut);
        return muts;
    }

    // 타입을 맞춰 볼 수 없을 때(에러가 난 호출) 인자만 검사한다. 빠져나가는 인자가 있으면 true.
    bool check_args_loose(CallExpr& call) {
        bool diverges = false;
        for (ExprPtr& arg : call.args) {
            if (shallow(check_expr(*arg)) == Type::Never) diverges = true;
        }
        return diverges;
    }

    // ---- 필드, 인덱스, 리터럴 ----

    Type check(Expr& e, FieldExpr& f) {
        if (f.name == kCompletionName) {
            complete_after_dot(f);
            return Type::Error;
        }
        if (std::optional<PathRes> path = resolve_path(e)) return path_value(e, *path);
        if (auto base_path = resolve_path(*f.base)) {
            if (base_path->kind == PathRes::Kind::Error) return Type::Error;
            if (base_path->kind == PathRes::Kind::Enum) {
                const EnumDef& def = tt_.enums[base_path->id];
                std::vector<std::string> names;
                for (const VariantDef& v : def.variants) names.push_back(v.name);
                diag_.error(f.name_span, "enum '" + def.name + "' has no variant '" + f.name + "'",
                            suggestion(f.name, names));
                return Type::Error;
            }
            return path_value(*f.base, *base_path);
        }
        Type base = check_expr(*f.base);
        return field_type(f, base);
    }

    Type field_type(FieldExpr& f, Type base) {
        base = default_int(base);
        if (skip(base)) return base;
        if (base.is_var()) {
            diag_.error(f.name_span, "cannot find the field because the value's type is unknown: '" + f.name + "'",
                        "add a type annotation to the variable");
            return Type::Error;
        }
        if (base.is_struct()) {
            const StructDef& def = tt_.sdef(base);
            auto it = def.field_index.find(f.name);
            if (it != def.field_index.end()) {
                f.field = it->second;
                note_ref(f.name_span, def.fields[it->second].span);
                return tt_.field_type(base, it->second);
            }
            if (def.methods.count(f.name)) {
                diag_.error(f.name_span, "methods must be called with parentheses: '" + f.name + "'", "e.g. " + f.name + "(...)");
            } else {
                std::vector<std::string> names;
                for (const FieldDef& fd : def.fields) names.push_back(fd.name);
                diag_.error(f.name_span, "struct '" + def.name + "' has no field '" + f.name + "'",
                            suggestion(f.name, names));
            }
            return Type::Error;
        }
        bool impl_method = false;
        for (const ImplDef& impl : tt_.impls) impl_method = impl_method || (impl.target == base && impl.methods.count(f.name));
        if (builtin_method(base, f.name) || impl_method) {
            diag_.error(f.name_span, "methods must be called with parentheses: '" + f.name + "'", "e.g. " + f.name + "()");
        } else {
            diag_.error(f.name_span, "field '" + f.name + "': expected a struct, found " + type_name(base));
        }
        return Type::Error;
    }

    Type check(Expr&, IndexExpr& ix) {
        Type base = check_expr(*ix.base);
        check_expr(*ix.index);
        return index_type(ix, base);
    }

    Type index_type(IndexExpr& ix, Type base) {
        expect_type(*ix.index, Type::Int, "index");
        base = default_int(base);
        if (base == Type::Never || shallow(ix.index->type) == Type::Never) return Type::Never;
        if (base == Type::Error) return Type::Error;
        if (base.is_var()) {
            Type elem = fresh(ix.base->span, "element type of the array");
            unify(base, tt_.array_of(elem));
            return elem;
        }
        if (base.is_array()) return tt_.elem(base);
        if (base == Type::Str) {
            diag_.error(ix.base->span, "strings cannot be indexed",
                        "use s.byte_at(i) for a byte and s.slice(a, b) for a substring");
        } else {
            diag_.error(ix.base->span, "index: expected an array, found " + type_name(base));
        }
        return Type::Error;
    }

    Type check(Expr& e, StructLit& lit) {
        std::optional<Item> item;
        if (!lit.qual.empty()) {
            if (auto m = find_module(lit.qual)) {
                item = module_item(*m, lit.name, lit.name_span);
            } else {
                diag_.error(lit.name_span, "unknown module '" + lit.qual + "'",
                            suggestion(lit.qual, keys_of(imports_[module_])));
            }
            if (!item) {
                for (StructLitField& f : lit.fields) check_expr(*f.value);
                return Type::Error;
            }
        } else if (const Item* found = find_item(lit.name)) {
            item = *found;
        }
        if (!item || item->kind != Item::Kind::Struct) {
            std::vector<std::string> names;
            for (const auto* table : {&items_[module_], &imported_[module_]}) {
                for (const auto& [n, it] : *table) {
                    if (it.kind == Item::Kind::Struct) names.push_back(n);
                }
            }
            diag_.error(lit.name_span, "unknown struct '" + lit.name + "'", suggestion(lit.name, names));
            for (StructLitField& f : lit.fields) check_expr(*f.value);
            return Type::Error;
        }
        const StructDef& def = tt_.structs[item->id];
        note_ref(lit.name_span, def.name_span);
        std::vector<Type> targs = fresh_args(def.generics, e.span, "struct '" + def.name + "'");
        Type result = tt_.struct_of(item->id, targs);
        if (shallow(hint_).is_struct() && tt_.inst(shallow(hint_)).decl == item->id) unify(result, hint_);

        std::vector<bool> given(def.fields.size(), false);
        bool diverges = false;
        lit.field_index.assign(lit.fields.size(), -1);
        for (size_t i = 0; i < lit.fields.size(); ++i) {
            StructLitField& f = lit.fields[i];
            auto fi = def.field_index.find(f.name);
            Type expected = fi == def.field_index.end() ? Type::Error : tt_.field_type(result, fi->second);
            if (shallow(check_expr(*f.value, expected)) == Type::Never) diverges = true;
            if (fi == def.field_index.end()) {
                std::vector<std::string> names;
                for (const FieldDef& fd : def.fields) names.push_back(fd.name);
                diag_.error(f.name_span, "struct '" + def.name + "' has no field '" + f.name + "'",
                            suggestion(f.name, names));
                continue;
            }
            if (given[fi->second]) {
                diag_.error(f.name_span, "field '" + f.name + "' is given twice");
                continue;
            }
            given[fi->second] = true;
            lit.field_index[i] = fi->second;
            note_ref(f.name_span, def.fields[fi->second].span);
            expect_type(*f.value, expected, "field '" + f.name + "'");
        }
        std::string missing;
        for (size_t i = 0; i < def.fields.size(); ++i) {
            if (!given[i]) missing += (missing.empty() ? "" : ", ") + def.fields[i].name;
        }
        if (!missing.empty()) diag_.error(lit.name_span, "missing fields in struct '" + def.name + "': " + missing);
        require_bounds(def.generics, targs, e.span, "struct '" + def.name + "'");
        return diverges ? Type::Never : result;
    }

    Type check(Expr&, EnumLit&) { return Type::Error; }  // sema가 만드는 노드라 여기 오지 않는다

    Type check(Expr& e, ArrayLit& lit) {
        Type hint = shallow(hint_);
        if (lit.elems.empty()) {
            if (hint.is_array()) return hint;
            return tt_.array_of(fresh(e.span, "empty array"));
        }
        bool diverges = false;
        Type elem = hint.is_array() ? tt_.elem(hint) : Type::Error;
        for (ExprPtr& x : lit.elems) {
            Type t = shallow(check_expr(*x, elem));
            if (t == Type::Never) diverges = true;
            if (shallow(elem) == Type::Error && is_value_type(t)) elem = t;
        }
        for (ExprPtr& x : lit.elems) {
            if (shallow(x->type) == Type::Unit) {
                diag_.error(x->span, "an expression with no value (type ()) cannot be stored in an array");
            } else {
                expect_type(*x, elem, "array element");
            }
        }
        if (diverges) return Type::Never;
        return shallow(elem) == Type::Error ? Type::Error : tt_.array_of(elem);
    }

    Type check(Expr&, ArrayFill& fill) {
        Type hint = shallow(hint_);
        Type elem = shallow(check_expr(*fill.elem, hint.is_array() ? tt_.elem(hint) : Type::Error));
        Type count = shallow(check_expr(*fill.count));
        expect_type(*fill.count, Type::Int, "array size");
        if (elem == Type::Never || count == Type::Never) return Type::Never;
        if (elem == Type::Unit) {
            diag_.error(fill.elem->span, "an expression with no value (type ()) cannot be stored in an array");
            return Type::Error;
        }
        return elem == Type::Error ? Type::Error : tt_.array_of(elem);
    }

    // ---- if, 블록 ----

    Type check(Expr&, IfExpr& ife) {
        Type hint = hint_;
        Type cond = shallow(check_expr(*ife.cond));
        expect_type(*ife.cond, Type::Bool, "if condition");
        Type then_type = shallow(check_block(ife.then_block, true, hint));

        Type result;
        if (ife.else_expr) {
            Type else_type = shallow(check_expr(*ife.else_expr, is_value_type(then_type) ? then_type : hint));
            result = join_branches(ife, then_type, else_type);
        } else {
            result = Type::Unit;
            if (then_type != Type::Unit && !skip(then_type)) {
                const Block& b = ife.then_block;
                diag_.error(b.tail ? b.tail->span : b.span,
                            "an if without else cannot produce a value (the then block has type " + type_name(then_type) + ")");
                result = Type::Error;  // 이 if를 쓰는 쪽에서 에러가 연쇄로 나지 않게 한다
            }
        }
        return cond == Type::Never ? Type::Never : result;
    }

    Type join_branches(const IfExpr& ife, Type then_type, Type else_type) {
        if (then_type == Type::Error || else_type == Type::Error) return Type::Error;
        if (then_type == Type::Never) return else_type;
        if (else_type == Type::Never) return then_type;
        if (unify(then_type, else_type)) return then_type;
        diag_.error(ife.else_expr->span, "if and else have different types (then: " + type_name(then_type) +
                                             ", else: " + type_name(else_type) + ")");
        return Type::Error;
    }

    Type check(Expr&, BlockExpr& b) { return check_block(b.block, true, hint_); }

    // ---- ? ----

    Type check(Expr& e, TryExpr& t) {
        Type inner = default_int(check_expr(*t.inner));
        if (skip(inner)) return inner;
        Type ret = shallow(fn_->ret_type);
        bool is_result = inner.is_enum() && tt_.inst(inner).decl == prog_.result_enum;
        bool is_option = inner.is_enum() && tt_.inst(inner).decl == prog_.option_enum;
        if (!is_result && !is_option) {
            if (inner.is_var()) {
                diag_.error(t.inner->span, "cannot use ? because the value's type is unknown", "add a type annotation to the variable");
            } else {
                diag_.error(e.span, "? can only be used on Result or Option values (found " + type_name(inner) + ")");
            }
            return Type::Error;
        }
        int want = is_result ? prog_.result_enum : prog_.option_enum;
        const char* kind = is_result ? "Result" : "Option";
        if (ret.is_var()) {
            // 반환 타입을 추론하는 함수: ?가 처음 정한다. Result면 에러 타입이 같아야 한다
            std::vector<Type> args = {fresh(e.span, "return type of function '" + fn_->name + "'")};
            if (is_result) args.push_back(tt_.inst(inner).args[1]);
            unify(ret, tt_.enum_of(want, args));
            ret = shallow(ret);
        }
        bool ret_ok = ret.is_enum() && tt_.inst(ret).decl == want;
        if (!ret_ok) {
            diag_.error(e.span, "? on a " + std::string(kind) + " value can only be used in a function that returns " + kind + " (function '" +
                                    fn_->display_name() + "' returns " + type_name(ret) + ")");
            return tt_.inst(inner).args[0];
        }
        if (is_result && !unify(tt_.inst(inner).args[1], tt_.inst(ret).args[1])) {
            diag_.error(e.span, "the error type of ? does not match the function's return type (value: " + type_name(inner) +
                                    ", function: " + type_name(ret) + ")",
                        "the error types must be the same; otherwise convert the error with match");
        }
        return tt_.inst(inner).args[0];
    }

    // ================= match =================

    Type check(Expr& e, MatchExpr& m) {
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

    enum class BindMode { Declare, Rebind };

    // 패턴을 expected 타입의 값에 맞춰 검사하고 변수를 선언한다
    void check_pattern(Pattern& p, Type expected) {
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

    void bind_name(Pattern& p, IdentPat& k, Type type) {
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

    void check_or_pattern(OrPat& o, Type expected) {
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
    bool match_enum_type(const Pattern& p, Type t, int enum_decl) {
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

    void check_variant_pattern(Pattern& p, VariantPat& vp, Type t) {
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

    // ---- 빠짐 검사 (Maranget, "Warnings for pattern matching") ----

    using Row = std::vector<const Pattern*>;  // nullptr는 와일드카드

    static bool is_wild(const Pattern* p) {
        if (!p) return true;
        if (std::holds_alternative<WildPat>(p->kind) || std::holds_alternative<UnitPat>(p->kind)) return true;
        if (auto* id = std::get_if<IdentPat>(&p->kind)) return id->variant < 0;
        return false;
    }

    static std::optional<Ctor> head_ctor(const Pattern* p) {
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
    static std::vector<Row> specialize(const std::vector<Row>& rows, const Ctor& c, size_t arity) {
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
    static std::vector<Row> expand_or(const std::vector<Row>& rows) {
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

    std::string ctor_text(Type t, const Ctor& c, const std::vector<std::string>& subs) {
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

    std::vector<Type> ctor_types(Type t, const Ctor& c) {
        if (c.kind == Ctor::Kind::Variant && t.is_enum()) return tt_.payload_types(t, static_cast<int>(c.i));
        return {};
    }

    // q가 rows에 대해 쓸모 있으면(rows가 잡지 못하는 값이 q에 걸리면) 그런 값의 예를 돌려준다
    std::optional<std::vector<std::string>> useful(std::vector<Row> rows, const std::vector<Type>& types, Row q) {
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

    void check_exhaustive(Expr& e, MatchExpr& m, Type scrut) {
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

    // ================= 상태 =================

    struct VarOrigin {
        Type var;
        Span span;
        std::string what;
    };

    struct Obligation {
        Type type;
        int trait;
        Span span;
        std::string what;
    };

    Program& prog_;
    Diagnostics& diag_;
    TypeTable& tt_;
    bool require_main_;

    std::vector<std::unordered_map<std::string, Item>> items_;  // 모듈별 최상위 이름
    std::unordered_map<std::string, Item> prelude_;             // prelude에서 export한 이름
    std::vector<std::unordered_map<std::string, int>> imports_;  // 모듈별: 가져온 모듈 이름 → 모듈 번호
    std::vector<std::unordered_map<std::string, Item>> imported_;  // 모듈별: import a.b.{x}로 가져온 이름
    std::unordered_map<std::string, std::pair<int, int>> bare_variants_;  // Some, None, Ok, Err
    std::vector<int> trait_ids_;  // TraitDecl 번호 → TypeTable 트레잇 번호
    std::vector<int> impl_ids_;   // ImplDecl 번호 → TypeTable impl 번호 (에러면 -1)

    int module_ = 0;                                  // 지금 보고 있는 모듈
    const std::vector<TypeParamInfo>* ctx_ = nullptr;  // 지금 보이는 타입 매개변수

    // 함수 검사 상태 (반환 타입 추론용)
    enum class FnCheck : uint8_t { NotYet, InProgress, Done };
    std::vector<FnCheck> fn_check_;
    std::vector<FnId> checking_;           // 검사 중인 함수들. 바깥 것이 앞이다
    std::unordered_set<FnId> recursive_;   // 반환 타입을 추론하다 순환을 만나 에러를 낸 함수
    int var_base_ = 0;                     // 지금 함수에서 처음 만든 추론 변수 번호

    // 지금 검사 중인 함수
    FnDecl* fn_ = nullptr;
    std::vector<std::unordered_map<std::string, LocalId>> scopes_;
    int loop_depth_ = 0;
    Type hint_ = Type::Error;
    std::vector<VarOrigin> origins_;
    std::vector<Obligation> obligations_;
    std::unordered_set<int> never_vars_;
    std::vector<int> flag_trail_;       // unify가 정수 변수로 표시한 것. 실패하면 되돌린다
    std::vector<Expr*> int_lits_;       // 범위를 검사할 정수 리터럴
    std::vector<Pattern*> int_pats_;    // 범위를 검사할 정수 패턴
    std::vector<Expr*> float_lits_;     // 범위를 검사할 실수 리터럴
    std::vector<Expr*> negs_;           // 정수에 쓴 단항 - (부호 없는 정수면 에러)  // Never와 맞춰 본 추론 변수
    std::unordered_set<LocalId> pattern_locals_;

    // 패턴 검사 상태
    BindMode bind_mode_ = BindMode::Declare;
    std::unordered_map<std::string, LocalId>* pat_bindings_ = nullptr;
    std::unordered_set<std::string> rebound_;

    // 검사 중인 함수의 상태. 다른 함수를 먼저 검사할 때 저장했다가 되돌린다
    struct SavedFnState {
        FnDecl* fn;
        int module;
        const std::vector<TypeParamInfo>* ctx;
        const std::vector<TypeParamInfo>* param_names;
        std::vector<std::unordered_map<std::string, LocalId>> scopes;
        int loop_depth;
        Type hint;
        std::vector<VarOrigin> origins;
        std::vector<Obligation> obligations;
        std::unordered_set<int> never_vars;
        std::vector<Expr*> int_lits;
        std::vector<Pattern*> int_pats;
        std::vector<Expr*> float_lits;
        std::vector<Expr*> negs;
        std::unordered_set<LocalId> pattern_locals;
        BindMode bind_mode;
        std::unordered_map<std::string, LocalId>* pat_bindings;
        std::unordered_set<std::string> rebound;
        int var_base;
    };

    SavedFnState save_fn_state() {
        return {fn_, module_, ctx_, tt_.param_names, std::move(scopes_), loop_depth_, hint_, std::move(origins_),
                std::move(obligations_), std::move(never_vars_), std::move(int_lits_), std::move(int_pats_),
                std::move(float_lits_), std::move(negs_), std::move(pattern_locals_), bind_mode_, pat_bindings_,
                std::move(rebound_), var_base_};
    }

    void restore_fn_state(SavedFnState&& s) {
        fn_ = s.fn;
        module_ = s.module;
        ctx_ = s.ctx;
        tt_.param_names = s.param_names;
        scopes_ = std::move(s.scopes);
        loop_depth_ = s.loop_depth;
        hint_ = s.hint;
        origins_ = std::move(s.origins);
        obligations_ = std::move(s.obligations);
        never_vars_ = std::move(s.never_vars);
        int_lits_ = std::move(s.int_lits);
        int_pats_ = std::move(s.int_pats);
        float_lits_ = std::move(s.float_lits);
        negs_ = std::move(s.negs);
        pattern_locals_ = std::move(s.pattern_locals);
        bind_mode_ = s.bind_mode;
        pat_bindings_ = s.pat_bindings;
        rebound_ = std::move(s.rebound);
        var_base_ = s.var_base;
    }
};

}  // namespace

void analyze(Program& program, Diagnostics& diag, bool require_main) { Sema(program, diag, require_main).run(); }

}  // namespace qy
