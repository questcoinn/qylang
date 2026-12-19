// 의미 분석: 호출: 함수, 메서드, 정적 메서드, 함수 값, 내장 메서드. Sema 클래스 선언은 sema_impl.hpp에 있다.
#include <algorithm>

#include "sema_impl.hpp"

namespace qy::sema {

Type Sema::check(Expr& e, CallExpr& call) {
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
Type Sema::check_callee_value(Expr& e, CallExpr& call, Type callee_type, const std::string& what) {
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

Type Sema::check_name_call(Expr& e, CallExpr& call, NameExpr& callee) {
    const std::string& name = callee.name;

    if (is_local(name)) {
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
Type Sema::check_path_call(Expr& e, CallExpr& call, const PathRes& path) {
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
Type Sema::finish_call(Expr& e, CallExpr& call, const std::vector<Type>& targs, bool receiver, const std::string& what) {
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
Type Sema::check_static_call(Expr& e, CallExpr& call, FieldExpr& field, const PathRes& owner) {
    call.callee->type = Type::Error;
    field.base->type = Type::Error;
    bool is_enum = owner.kind == PathRes::Kind::Enum;
    const auto& methods = is_enum ? tt_.enums[owner.id].methods : tt_.structs[owner.id].methods;
    std::string kind = is_enum ? "enum" : "struct";
    std::string type_display = is_enum ? tt_.enums[owner.id].name : tt_.structs[owner.id].name;
    auto it = methods.find(field.name);
    if (it == methods.end()) {
        std::vector<std::string> names = visible_method_names(methods);
        if (is_enum) {
            for (const VariantDef& v : tt_.enums[owner.id].variants) names.push_back(v.name);
        }
        diag_.error(field.name_span, kind + " '" + type_display + "' has no method '" + field.name + "'",
                    suggestion(field.name, names));
        check_args_loose(call);
        return Type::Error;
    }
    const FnDecl& target = prog_.fns[it->second];
    note_ref(field.name_span, target.name_span);
    if (!member_visible(target.module, target.exported)) {
        diag_.error(field.name_span, "method '" + field.name + "' of " + kind + " '" + type_display + "' is private",
                    private_help(target.module));
        check_args_loose(call);
        return Type::Error;
    }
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
Type Sema::check_method_call(Expr& e, CallExpr& call, FieldExpr& field, bool base_checked) {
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
        for (const TraitRef& b : p.bounds) {
            const TraitDef& trait = tt_.traits[b.trait];
            auto it = trait.methods.find(field.name);
            if (it == trait.methods.end()) continue;
            call.trait = b.trait;
            call.trait_method = field.name;
            if (it->second >= 0) note_ref(field.name_span, prog_.fns[it->second].name_span);
            if (b.trait == kHashTrait) return check_args(e, call, {}, "method 'hash'") ? Type::Never : Type::Int;
            // 메서드 선언의 트레잇 타입 매개변수에 제약의 타입 인자를 넣는다: I: Source<T>면 next()는 Option<T>
            const FnDecl& decl = prog_.fns[it->second];
            call.mut_receiver = decl.self_kind == SelfKind::Mut;
            if (call.mut_receiver) require_mutable(*field.base, field.name);
            std::vector<Type> params;
            for (size_t i = 1; i < decl.param_types.size(); ++i) params.push_back(tt_.subst(decl.param_types[i], b.args));
            bool diverges = check_args(e, call, params, "method '" + trait.name + "." + field.name + "'",
                                       param_muts(decl, true));
            return diverges ? Type::Never : tt_.subst(decl.ret_type, b.args);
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
            if (!member_visible(target.module, target.exported)) {
                note_ref(field.name_span, target.name_span);
                diag_.error(field.name_span,
                            "method '" + field.name + "' of " + std::string(recv.is_enum() ? "enum" : "struct") + " '" +
                                type_display + "' is private",
                            private_help(target.module));
                check_args_loose(call);
                return Type::Error;
            }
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
    // @generic 구현이면 대상 타입에 맞춰 정한 타입 매개변수를 메서드의 타입 인자로 넘긴다
    if (auto m = select_impl(recv, [&](const ImplDef& impl) { return impl.methods.count(field.name) > 0; })) {
        const ImplDef& impl = tt_.impls[m->impl];
        auto it = impl.methods.find(field.name);
        std::optional<std::vector<Type>> targs = m->args;
        const FnDecl& target = prog_.fns[it->second];
        call.fn = it->second;
        note_ref(field.name_span, target.name_span);
        call.mut_receiver = target.self_kind == SelfKind::Mut;
        if (call.mut_receiver) require_mutable(*field.base, field.name);
        return finish_call(e, call, *targs, true, "method '" + target.display_name() + "'");
    }

    // s.find(조건)은 prelude의 __qy_str_find(s, 조건)을 부른다. 글자를 나누는 일을 CharIter와 같은 코드로 한다
    if (recv == Type::Str && field.name == "find" && prog_.str_find_fn != kNoFn) {
        call.fn = prog_.str_find_fn;
        return finish_call(e, call, {}, true, "method 'find'");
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
        std::vector<std::string> names = visible_method_names(methods);
        for (const ImplDef& impl : tt_.impls) {
            if (impl_args(impl, recv, true)) {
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
            if (impl_args(impl, recv, true)) {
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
std::optional<BuiltinSig> Sema::builtin_method(Type recv, const std::string& name) {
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
        if (name == "iter_chars" && prog_.char_iter_struct >= 0) {
            return BuiltinSig{Builtin::StrIterChars, {}, tt_.struct_of(prog_.char_iter_struct, {})};
        }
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

std::vector<std::string> Sema::builtin_method_names(Type recv) const {
    if (recv.is_array()) {
        if (tt_.elem(recv) == Type::Str) return {"len", "push", "pop", "join"};
        return {"len", "push", "pop"};
    }
    std::vector<std::string> convs;
    for (const IntTypeName& n : kIntTypes) convs.push_back(std::string("to_") + n.name);
    if (recv == Type::Str) {
        std::vector<std::string> names = {"len",  "byte_at",  "slice",       "split", "split_whitespace", "lines",
                                          "iter_chars", "trim", "contains", "starts_with", "find", "hash", "to_int"};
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
bool Sema::check_args(const Expr& e, CallExpr& call, const std::vector<Type>& params, const std::string& what, const std::vector<bool>& muts) {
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
void Sema::check_mut_args(CallExpr& call, const std::string& what, const std::vector<bool>& muts) {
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
void Sema::reject_mut_args(const CallExpr& call, const std::string& what) {
    for (size_t i = 0; i < call.args.size() && i < call.mut_args.size(); ++i) {
        if (call.mut_args[i]) diag_.error(call.args[i]->span, "cannot pass mut arguments to " + what);
    }
}

// 함수의 매개변수마다 mut 매개변수인지. receiver면 self를 뺀다
std::vector<bool> Sema::param_muts(const FnDecl& fn, bool receiver) {
    std::vector<bool> muts;
    for (size_t i = receiver ? 1 : 0; i < fn.params.size(); ++i) muts.push_back(fn.params[i].is_mut);
    return muts;
}

// 타입을 맞춰 볼 수 없을 때(에러가 난 호출) 인자만 검사한다. 빠져나가는 인자가 있으면 true.
bool Sema::check_args_loose(CallExpr& call) {
    bool diverges = false;
    for (ExprPtr& arg : call.args) {
        if (shallow(check_expr(*arg)) == Type::Never) diverges = true;
        // 부를 대상을 모르면 익명 함수의 매개변수 타입을 정할 곳이 없다. 원인은 이미 알렸으므로
        // 에러 타입으로 정해 "타입을 추론할 수 없다"가 함께 나오지 않게 한다
        if (auto* l = std::get_if<LambdaExpr>(&arg->kind)) {
            for (Type t : prog_.fns[l->fn].param_types) bind_leftover(t);
        }
    }
    return diverges;
}

}  // namespace qy::sema
