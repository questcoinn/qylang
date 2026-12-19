// 의미 분석: 식: 리터럴, 이름, 연산자, 필드, 인덱스, if, ?. Sema 클래스 선언은 sema_impl.hpp에 있다.
#include "sema_impl.hpp"

namespace qy::sema {

// hint: 이 식이 들어갈 자리의 타입. 빈 배열 [], None 처럼 스스로 타입을 정할 수 없는 식이 쓴다.
Type Sema::check_expr(Expr& e, Type hint) {
    Type saved = hint_;
    hint_ = hint;
    e.type = std::visit([&](auto& node) { return check(e, node); }, e.kind);
    hint_ = saved;
    return e.type;
}

Type Sema::check(Expr& e, IntLit&) {
    int_lits_.push_back(&e);
    Type hint = shallow(hint_);
    return hint.is_integer() ? hint : fresh_int(e.span);
}

Type Sema::check(Expr& e, FloatLit&) {
    float_lits_.push_back(&e);
    Type hint = shallow(hint_);
    return hint.is_float() ? hint : fresh_float(e.span);
}

Type Sema::check(Expr&, BoolLit&) { return Type::Bool; }

Type Sema::check(Expr&, StrLit&) { return Type::Str; }

// "a{x}b": x마다 Display를 구현했는지 먼저 보고, 파서가 감싸 둔 x.to_str() 호출을 검사한다.
// Display를 먼저 보는 까닭은 두 가지다. Display 없이 to_str이라는 메서드만 둔 타입을 막고,
// 배열처럼 to_str이 없는 타입에 "has no method 'to_str'" 대신 io.print와 같은 에러를 내려고
Type Sema::check(Expr&, InterpExpr& interp) {
    int display = display_trait();
    bool diverges = false;
    for (ExprPtr& part : interp.exprs) {
        auto& call = std::get<CallExpr>(part->kind);
        auto& field = std::get<FieldExpr>(call.callee->kind);
        Type t = default_int(check_expr(*field.base));
        if (display >= 0 && !skip(t) && !may_satisfy(t, display)) {
            diag_.error(field.base->span,
                        "type '" + type_name(t) + "' does not implement Display (required by string interpolation)",
                        bound_help(t, TraitRef{display, {}}));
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
bool Sema::may_satisfy(Type t, int trait) {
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
int Sema::display_trait() const {
    auto it = prelude_.find("Display");
    if (it == prelude_.end() || it->second.kind != Item::Kind::Trait) return -1;
    return it->second.id;
}

Type Sema::check(Expr&, UnitLit&) { return Type::Unit; }

Type Sema::check(Expr& e, NameExpr& name) {
    if (name.name == kCompletionName) {
        complete_names();
        return Type::Error;
    }
    LocalId id = lookup(name.name, e.span);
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
Type Sema::path_value(Expr& e, const PathRes& path) {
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
Type Sema::fn_value(Expr& e, FnId id) {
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

Type Sema::check(Expr& e, FnRef&) { return e.type; }  // sema가 만든 노드라 다시 검사하지 않는다

// 열거형 값을 만든다. e를 EnumLit로 바꾸고 인자를 검사한다
Type Sema::make_enum(Expr& e, int enum_decl, int variant, std::vector<ExprPtr> args) {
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

Type Sema::check(Expr& e, UnaryExpr& u) {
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

Type Sema::check(Expr&, BinaryExpr& b) {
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
void Sema::float_mod_error(Span span, const std::string& op, Type t) {
    diag_.error(span, op + " can only be used with integers (found " + type_name(t) + ")");
}

// 산술·대소 비교의 두 피연산자. 같은 숫자 타입(정수나 실수)이어야 한다. 그 타입을 돌려준다
Type Sema::check_int_operands(const Expr& lhs, const Expr& rhs, Span op_span, const std::string& op, const std::string& lhs_what, const std::string& rhs_what) {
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
std::string Sema::type_name_for_conv(Type t) const {
    t = shallow(t);
    if (t == Type::Int || is_int_var(t)) return "i64";
    if (is_float_var(t)) return "f64";
    return type_name(t);
}

void Sema::check_equality(const BinaryExpr& b, Type lt, Type rt, const std::string& op) {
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

Type Sema::check(Expr& e, FieldExpr& f) {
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

Type Sema::field_type(FieldExpr& f, Type base) {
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
            note_ref(f.name_span, def.fields[it->second].span);
            if (!member_visible(def.module, def.fields[it->second].exported)) {
                diag_.error(f.name_span, "field '" + f.name + "' of struct '" + def.name + "' is private",
                            private_help(def.module));
                return Type::Error;
            }
            f.field = it->second;
            return tt_.field_type(base, it->second);
        }
        if (def.methods.count(f.name)) {
            diag_.error(f.name_span, "methods must be called with parentheses: '" + f.name + "'", "e.g. " + f.name + "(...)");
        } else {
            std::vector<std::string> names;
            for (const FieldDef& fd : def.fields) {
                if (member_visible(def.module, fd.exported)) names.push_back(fd.name);
            }
            diag_.error(f.name_span, "struct '" + def.name + "' has no field '" + f.name + "'",
                        suggestion(f.name, names));
        }
        return Type::Error;
    }
    bool impl_method = false;
    for (const ImplDef& impl : tt_.impls) impl_method = impl_method || (impl.methods.count(f.name) && impl_args(impl, base, true));
    if (builtin_method(base, f.name) || impl_method) {
        diag_.error(f.name_span, "methods must be called with parentheses: '" + f.name + "'", "e.g. " + f.name + "()");
    } else {
        diag_.error(f.name_span, "field '" + f.name + "': expected a struct, found " + type_name(base));
    }
    return Type::Error;
}

Type Sema::check(Expr&, IndexExpr& ix) {
    Type base = check_expr(*ix.base);
    check_expr(*ix.index);
    return index_type(ix, base);
}

Type Sema::index_type(IndexExpr& ix, Type base) {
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

Type Sema::check(Expr& e, StructLit& lit) {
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
    // 비공개 필드는 밖에서 이름을 쓸 수 없으므로 값을 줄 수도 없다. 그 모듈이 공개한 함수로 만든다
    bool has_private = false;
    for (const FieldDef& fd : def.fields) has_private = has_private || !member_visible(def.module, fd.exported);
    if (has_private) {
        diag_.error(lit.name_span,
                    "struct '" + def.name + "' has private fields and cannot be created outside module '" +
                        prog_.modules[def.module].path + "'",
                    "use a function or static method of that module that creates it");
        for (StructLitField& f : lit.fields) check_expr(*f.value);
        return result;
    }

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

Type Sema::check(Expr&, EnumLit&) { return Type::Error; }  // sema가 만드는 노드라 여기 오지 않는다

Type Sema::check(Expr& e, ArrayLit& lit) {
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

Type Sema::check(Expr&, ArrayFill& fill) {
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

Type Sema::check(Expr&, IfExpr& ife) {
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

Type Sema::join_branches(const IfExpr& ife, Type then_type, Type else_type) {
    if (then_type == Type::Error || else_type == Type::Error) return Type::Error;
    if (then_type == Type::Never) return else_type;
    if (else_type == Type::Never) return then_type;
    if (unify(then_type, else_type)) return then_type;
    diag_.error(ife.else_expr->span, "if and else have different types (then: " + type_name(then_type) +
                                         ", else: " + type_name(else_type) + ")");
    return Type::Error;
}

Type Sema::check(Expr&, BlockExpr& b) { return check_block(b.block, true, hint_); }

Type Sema::check(Expr& e, TryExpr& t) {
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

}  // namespace qy::sema
