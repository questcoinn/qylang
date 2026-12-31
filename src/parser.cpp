// 재귀 하향 파서. 식은 Pratt 파싱으로 처리한다. 문법 (docs/spec/syntax.md#문법-요약)

#include "parser.hpp"

#include <charconv>
#include <optional>
#include <string>

namespace qy {

namespace {

// 결합력(binding power). 클수록 먼저 묶인다.
constexpr int kOrBp = 10;
constexpr int kAndBp = 20;
constexpr int kComparisonBp = 30;
constexpr int kAdditiveBp = 40;
constexpr int kMultiplicativeBp = 50;
constexpr int kPrefixBp = 60;
constexpr int kCallBp = 70;  // 호출, 필드 접근, 인덱스

struct InfixInfo {
    BinaryOp op;
    int left_bp;
    int right_bp;  // 왼쪽 결합이므로 left_bp + 1
};

std::optional<InfixInfo> infix_info(TokenKind kind) {
    auto info = [](BinaryOp op, int bp) { return InfixInfo{op, bp, bp + 1}; };
    switch (kind) {
        case TokenKind::OrOr: return info(BinaryOp::Or, kOrBp);
        case TokenKind::AndAnd: return info(BinaryOp::And, kAndBp);
        case TokenKind::EqEq: return info(BinaryOp::Eq, kComparisonBp);
        case TokenKind::BangEq: return info(BinaryOp::Ne, kComparisonBp);
        case TokenKind::Lt: return info(BinaryOp::Lt, kComparisonBp);
        case TokenKind::LtEq: return info(BinaryOp::Le, kComparisonBp);
        case TokenKind::Gt: return info(BinaryOp::Gt, kComparisonBp);
        case TokenKind::GtEq: return info(BinaryOp::Ge, kComparisonBp);
        case TokenKind::Plus: return info(BinaryOp::Add, kAdditiveBp);
        case TokenKind::Minus: return info(BinaryOp::Sub, kAdditiveBp);
        case TokenKind::Star: return info(BinaryOp::Mul, kMultiplicativeBp);
        case TokenKind::Slash: return info(BinaryOp::Div, kMultiplicativeBp);
        case TokenKind::Percent: return info(BinaryOp::Mod, kMultiplicativeBp);
        default: return std::nullopt;
    }
}

// 대입 연산자. 단순 대입(=)이면 op가 비어 있다.
std::optional<std::optional<BinaryOp>> assign_op(TokenKind kind) {
    switch (kind) {
        case TokenKind::Eq: return std::optional<BinaryOp>{};
        case TokenKind::PlusEq: return BinaryOp::Add;
        case TokenKind::MinusEq: return BinaryOp::Sub;
        case TokenKind::StarEq: return BinaryOp::Mul;
        case TokenKind::SlashEq: return BinaryOp::Div;
        case TokenKind::PercentEq: return BinaryOp::Mod;
        default: return std::nullopt;
    }
}

template <typename T>
ExprPtr make_expr(Span span, T&& kind) {
    return std::make_unique<Expr>(Expr{span, std::forward<T>(kind)});
}

class Parser {
public:
    Parser(const std::vector<Token>& tokens, const SourceFile& src, Diagnostics& diag, Program& program, int module)
        : toks_(tokens), src_(src), diag_(diag), prog_(program), module_(module) {}

    void parse_module() {
        skip_newlines();
        while (!check(TokenKind::Eof)) {
            try {
                parse_top_level();
            } catch (const Bail&) {
                sync_to_next_decl();
            }
            skip_newlines();
        }
    }

private:
    // 에러를 보고한 뒤 현재 문장(또는 선언) 파싱을 그만둘 때 던진다
    struct Bail {};

    // ---- 토큰 다루기 ----

    const Token& peek() const { return toks_[pos_]; }
    const Token& peek_at(size_t ahead) const { return toks_[std::min(pos_ + ahead, toks_.size() - 1)]; }
    bool check(TokenKind kind) const { return peek().kind == kind; }

    const Token& advance() {
        const Token& tok = toks_[pos_];
        if (tok.kind != TokenKind::Eof) ++pos_;
        return tok;
    }

    bool match(TokenKind kind) {
        if (!check(kind)) return false;
        advance();
        return true;
    }

    [[noreturn]] void fail(const Token& at, const std::string& message) { fail(at, at.span, message); }

    // at이 Error 토큰이면 lexer가 이미 보고했으므로 다시 보고하지 않는다
    [[noreturn]] void fail(const Token& at, Span where, const std::string& message) {
        if (at.kind != TokenKind::Error) diag_.error(where, message);
        throw Bail{};
    }

    // 예: "')' 필요 (현재: 줄바꿈)"
    const Token& expect(TokenKind kind, const std::string& what) {
        if (check(kind)) return advance();
        fail_unexpected(what);
    }

    // 기대한 토큰 대신 다른 토큰이 왔다. 흔한 실수는 따로 알려 준다.
    [[noreturn]] void fail_unexpected(const std::string& what) {
        if (check(TokenKind::DotDot)) fail(peek(), "'..' ranges can only be used in for loops (e.g. for i in 0..10)");
        fail(peek(), missing_token_span(), "expected " + what + ", found " + describe(peek()));
    }

    // 빠진 토큰의 위치. 다음 토큰이 다른 줄이거나 파일 끝이면 직전 토큰 바로 뒤를 가리킨다.
    Span missing_token_span() const {
        const Token& cur = peek();
        if (pos_ == 0) return cur.span;
        const Token& prev = toks_[pos_ - 1];
        // Newline 토큰의 끝은 다음 줄 시작이므로, 줄바꿈 문자 자체를 가리킨다
        uint32_t after_prev = prev.kind == TokenKind::Newline ? prev.span.start : prev.span.end;
        std::string_view gap = src_.text().substr(after_prev - src_.base(), cur.span.start - after_prev);
        if (cur.kind == TokenKind::Eof || gap.find('\n') != std::string_view::npos) {
            return Span{after_prev, after_prev};
        }
        return cur.span;
    }

    void skip_newlines() {
        while (match(TokenKind::Newline)) {
        }
    }

    // 문장 에러 복구: 다음 줄바꿈까지 건너뛴다. '}'와 파일 끝은 블록이 처리하도록 남긴다.
    // 건너뛰는 중에 만난 블록은 통째로 건너뛴다.
    void sync_to_next_stmt() {
        int depth = 0;
        while (!check(TokenKind::Eof)) {
            if (check(TokenKind::RBrace)) {
                if (depth == 0) return;
                --depth;
            } else if (check(TokenKind::LBrace)) {
                ++depth;
            } else if (check(TokenKind::Newline) && depth == 0) {
                advance();
                return;
            }
            advance();
        }
    }

    // 선언 에러 복구: 다음 선언 키워드까지 건너뛴다.
    // 선언 키워드는 파싱을 시작할 때 바로 소비하므로 같은 자리에서 다시 멈추지 않는다.
    // 트레잇 구현을 여는 for는 넣지 않는다. 함수 본문의 for 반복문에서 멈추면 그 뒤를 선언으로 잘못 읽는다
    void sync_to_next_decl() {
        while (!check(TokenKind::Eof)) {
            // 이름이 오지 않는 fn은 익명 함수다
            if (check(TokenKind::KwFn) && peek_at(1).kind != TokenKind::Ident) {
                advance();
                continue;
            }
            switch (peek().kind) {
                case TokenKind::KwFn:
                case TokenKind::KwStruct:
                case TokenKind::KwEnum:
                case TokenKind::KwTrait:
                case TokenKind::KwImpl:
                case TokenKind::KwImport:
                case TokenKind::KwExport:
                case TokenKind::At:
                    return;
                default:
                    advance();
            }
        }
    }

    // 구조체 리터럴을 쓸 수 없는 식(if·while 조건, for 반복 대상)을 파싱하는 동안 켠다.
    // 괄호나 블록 안에 들어가면 다시 쓸 수 있다.
    class NoStructLit {
    public:
        NoStructLit(Parser& p, bool value) : p_(p), saved_(p.no_struct_lit_) { p.no_struct_lit_ = value; }
        ~NoStructLit() { p_.no_struct_lit_ = saved_; }

    private:
        Parser& p_;
        bool saved_;
    };

    ExprPtr parse_cond_expr() {
        NoStructLit guard(*this, true);
        return parse_expr(0);
    }

    // ---- 선언 ----

    // @이름, @이름(인자, ...). 여러 개는 같은 줄에 띄어 쓰거나 줄을 바꿔 쓴다. 속성 뒤의 줄바꿈은 건너뛴다
    std::vector<Attribute> parse_attributes() {
        std::vector<Attribute> attrs;
        while (check(TokenKind::At)) {
            const Token& at = advance();
            const Token& name = expect(TokenKind::Ident, "attribute name");
            Attribute attr{std::string(name.text), Span{at.span.start, name.span.end}, {}};
            if (match(TokenKind::LParen)) {
                if (!check(TokenKind::RParen)) {
                    do {
                        attr.args.push_back(parse_attribute_arg());
                    } while (match(TokenKind::Comma));
                }
                attr.span.end = expect(TokenKind::RParen, "')'").span.end;
            }
            attrs.push_back(std::move(attr));
            skip_newlines();
        }
        return attrs;
    }

    // 속성의 인자는 이름과 문자열 리터럴만 받는다. 식을 받으면 언제 계산할지 정해야 하는데 쓸 곳이 없다
    AttributeArg parse_attribute_arg() {
        const Token& tok = peek();
        if (tok.kind == TokenKind::Ident) {
            advance();
            return AttributeArg{false, std::string(tok.text), tok.span};
        }
        if (tok.kind == TokenKind::Str) {
            advance();
            return AttributeArg{true, decode_string_literal(tok.text), tok.span};
        }
        if (tok.kind == TokenKind::StrHead) fail(tok, "string interpolation cannot be used in attribute arguments");
        fail(tok, "expected a name or a string in attribute arguments, found " + describe(tok));
    }

    // 선언 앞의 export. 속성은 export보다 앞에 쓴다
    std::optional<Span> parse_export() {
        if (!check(TokenKind::KwExport)) return std::nullopt;
        Span span = advance().span;
        if (check(TokenKind::At)) fail(peek(), "attributes must be written before 'export' (e.g. @name export fn ...)");
        return span;
    }

    void parse_top_level() {
        target_bounds_ = false;  // 대상 타입을 읽다 문법 에러로 빠져나왔을 수 있다
        std::vector<Attribute> attrs = parse_attributes();
        if (check(TokenKind::KwImport)) {
            if (!attrs.empty()) fail(peek(), attrs[0].span, "attributes can only be placed on declarations, not on import");
            parse_import();
            return;
        }
        std::optional<Span> export_span = parse_export();
        bool exported = export_span.has_value();
        switch (peek().kind) {
            case TokenKind::KwStruct: {
                size_t id = prog_.structs.size();
                parse_struct(exported);
                prog_.structs[id].attributes = std::move(attrs);
                return;
            }
            case TokenKind::KwEnum: {
                size_t id = prog_.enums.size();
                parse_enum(exported);
                prog_.enums[id].attributes = std::move(attrs);
                return;
            }
            case TokenKind::KwTrait: {
                size_t id = prog_.traits.size();
                parse_trait(exported);
                prog_.traits[id].attributes = std::move(attrs);
                return;
            }
            case TokenKind::KwFn: {
                FnDecl fn = parse_fn(OwnerKind::None, "", -1);
                fn.exported = exported;
                fn.attributes = std::move(attrs);
                prog_.fns.push_back(std::move(fn));
                return;
            }
            case TokenKind::KwFor: {
                if (exported) diag_.error(*export_span, "trait implementations cannot be exported (they are not exported separately)");
                size_t id = prog_.impls.size();
                parse_for_impl();
                prog_.impls[id].attributes = std::move(attrs);
                return;
            }
            case TokenKind::KwImpl: {
                size_t id = prog_.impls.size();
                parse_old_impl();
                prog_.impls[id].attributes = std::move(attrs);
                return;
            }
            default:
                if (exported) fail(peek(), "expected fn, struct, enum, or trait after export, found " + describe(peek()));
                if (!attrs.empty()) fail(peek(), "expected a declaration after attributes, found " + describe(peek()));
                fail(peek(), "only functions, structs, enums, traits, trait implementations, and import are allowed at the top level, found " +
                                 describe(peek()));
        }
    }

    // import geometry.point
    // import geometry.point.{origin, Point}
    void parse_import() {
        const Token& kw = advance();
        ImportDecl imp;
        const Token& first = expect(TokenKind::Ident, "module name");
        imp.path.emplace_back(first.text);
        Span span{kw.span.start, first.span.end};
        while (match(TokenKind::Dot)) {
            if (check(TokenKind::LBrace)) {
                const Token& open = advance();
                imp.has_names = true;
                skip_newlines();
                while (!check(TokenKind::RBrace)) {
                    const Token& name = expect(TokenKind::Ident, "name to import");
                    imp.names.push_back(ImportedName{std::string(name.text), name.span});
                    skip_newlines();
                    if (!match(TokenKind::Comma)) break;
                    skip_newlines();
                }
                span.end = expect(TokenKind::RBrace, "'}'").span.end;
                if (imp.names.empty()) {
                    diag_.error(Span{open.span.start, span.end}, "no names to import",
                                "list the names to import inside the braces (e.g. import std.io.{print})");
                }
                break;
            }
            const Token& part = expect(TokenKind::Ident, "module name");
            imp.path.emplace_back(part.text);
            span.end = part.span.end;
        }
        imp.span = span;
        if (!match(TokenKind::Newline) && !check(TokenKind::Eof)) fail_unexpected("newline after import");
        prog_.modules[module_].imports.push_back(std::move(imp));
    }

    // <T, U: Show + Eq>
    std::vector<GenericParam> parse_generics() {
        std::vector<GenericParam> out;
        if (!match(TokenKind::Lt)) return out;
        do {
            const Token& name = expect(TokenKind::Ident, "type parameter name");
            GenericParam g{std::string(name.text), name.span, {}};
            if (match(TokenKind::Colon)) {
                do {
                    g.bounds.push_back(parse_generic_path());
                } while (match(TokenKind::Plus));
            }
            out.push_back(std::move(g));
        } while (match(TokenKind::Comma));
        expect(TokenKind::Gt, "'>'");
        return out;
    }

    // owner: 메서드면 붙은 타입(또는 트레잇) 이름
    FnDecl parse_fn(OwnerKind owner_kind, const std::string& owner, int owner_decl, bool needs_body = true) {
        expect(TokenKind::KwFn, "'fn'");
        const Token& name = expect(TokenKind::Ident, "function name");
        FnDecl fn;
        fn.name = std::string(name.text);
        fn.name_span = name.span;
        fn.module = module_;
        fn.owner_kind = owner_kind;
        fn.owner = owner;
        fn.owner_decl = owner_decl;
        fn.generics = parse_generics();

        expect(TokenKind::LParen, "'('");
        if (!check(TokenKind::RParen)) {
            do {
                parse_param(fn);
            } while (match(TokenKind::Comma));
        }
        expect(TokenKind::RParen, "')'");
        if (match(TokenKind::FatArrow)) {
            fn.ret = parse_type();
        } else if (check(TokenKind::Arrow)) {
            // 다른 언어 습관으로 ->를 쓴 경우. 안내만 하고 반환 타입은 그대로 읽어 에러가 이어지지 않게 한다
            diag_.error(peek().span, "return types are written with '=>' (e.g. fn f() => int)");
            advance();
            fn.ret = parse_type();
        }
        if (needs_body) {
            fn.body = parse_block();
        } else {
            fn.has_body = false;
            if (check(TokenKind::LBrace)) fail(peek(), "methods in a trait declaration cannot have a body");
        }
        return fn;
    }

    // 익명 함수 fn(x, y: int) => int { ... }. 매개변수 타입과 반환 타입은 넘기는 자리에서 정할 수 있으면 생략한다.
    // 함수 선언처럼 prog_.fns에 넣고 식에는 그 번호만 둔다
    ExprPtr parse_lambda() {
        const Token& kw = advance();
        if (check(TokenKind::Ident)) {
            diag_.error(peek().span, "functions cannot be declared inside a function",
                        "use an anonymous function instead (e.g. let f = fn(x: int) => int { x + 1 })");
            throw Bail{};
        }
        FnDecl fn;
        fn.name = "<anonymous>";
        fn.name_span = kw.span;
        fn.module = module_;
        fn.owner_kind = OwnerKind::Lambda;
        expect(TokenKind::LParen, "'('");
        if (!check(TokenKind::RParen)) {
            do {
                if (check(TokenKind::RParen)) break;  // 끝의 쉼표
                bool is_mut = match(TokenKind::KwMut);
                const Token& pname = expect(TokenKind::Ident, "parameter name");
                Param p{std::string(pname.text), pname.span, TypeExpr{}, is_mut};
                if (match(TokenKind::Colon)) {
                    p.type = parse_type();
                } else {
                    p.typed = false;
                }
                fn.params.push_back(std::move(p));
            } while (match(TokenKind::Comma));
        }
        expect(TokenKind::RParen, "')'");
        if (match(TokenKind::FatArrow)) fn.ret = parse_type();
        NoStructLit guard(*this, false);
        fn.body = parse_block();
        Span span{kw.span.start, fn.body.span.end};
        auto id = static_cast<FnId>(prog_.fns.size());
        prog_.fns.push_back(std::move(fn));
        return make_expr(span, LambdaExpr{id, {}});
    }

    void parse_param(FnDecl& fn) {
        // self, mut self
        bool is_mut_self = check(TokenKind::KwMut) && peek_at(1).kind == TokenKind::KwSelf;
        if (check(TokenKind::KwSelf) || is_mut_self) {
            const Token& first = advance();
            const Token& self_tok = is_mut_self ? advance() : first;
            if (fn.owner_kind == OwnerKind::None) {
                fail(self_tok, "self can only be used in methods inside an impl block");
            }
            if (!fn.params.empty()) {
                fail(self_tok, "self must be the first parameter");
            }
            fn.self_kind = is_mut_self ? SelfKind::Mut : SelfKind::Value;
            fn.params.push_back(Param{"self", self_tok.span, TypeExpr{}});
            return;
        }
        bool is_mut = match(TokenKind::KwMut);
        const Token& pname = expect(TokenKind::Ident, "parameter name");
        expect(TokenKind::Colon, "':'");
        fn.params.push_back(Param{std::string(pname.text), pname.span, parse_type(), is_mut});
    }

    // 이름 또는 모듈.이름
    TypeExpr parse_path_type() {
        const Token& first = expect(TokenKind::Ident, "type name");
        TypeExpr t;
        t.name = std::string(first.text);
        t.span = first.span;
        if (check(TokenKind::Dot) && peek_at(1).kind == TokenKind::Ident) {
            advance();
            const Token& second = advance();
            t.qual = t.name;
            t.name = std::string(second.text);
            t.span.end = second.span.end;
        }
        return t;
    }

    TypeExpr parse_type() {
        if (check(TokenKind::KwFn)) return parse_fn_type();
        if (check(TokenKind::Bang)) {
            // 반환 타입이 아닌 자리의 !는 의미 분석이 에러를 낸다. 문법 에러로 두면 의미 분석을 하지 않아
            // 같은 파일의 다른 에러를 함께 보여 주지 못한다
            TypeExpr t;
            t.span = advance().span;
            t.is_never = true;
            return t;
        }
        if (check(TokenKind::LBracket)) {
            const Token& lb = advance();
            auto elem = std::make_shared<TypeExpr>(parse_type_arg());
            const Token& rb = expect(TokenKind::RBracket, "']'");
            TypeExpr t;
            t.span = Span{lb.span.start, rb.span.end};
            t.elem = std::move(elem);
            return t;
        }
        if (check(TokenKind::LParen)) {
            const Token& lp = advance();
            const Token& rp = expect(TokenKind::RParen, "')'");
            TypeExpr t;
            t.span = Span{lp.span.start, rp.span.end};
            t.is_unit = true;
            return t;
        }
        return parse_generic_path();
    }

    // 이름과 타입 인자: Pair<int, str>, Source<T>. 타입과 트레잇(제약, impl)에 함께 쓴다
    TypeExpr parse_generic_path() {
        TypeExpr t = parse_path_type();
        if (match(TokenKind::Lt)) {
            do {
                t.args.push_back(parse_type_arg());
            } while (match(TokenKind::Comma));
            const Token& gt = expect(TokenKind::Gt, "'>'");
            t.span.end = gt.span.end;
        }
        return t;
    }

    // 타입 인자나 배열의 원소 타입. 트레잇 구현의 대상 타입에서는 이름 뒤에 제약을 쓸 수 있다: Box<T: Display>
    TypeExpr parse_type_arg() {
        TypeExpr t = parse_type();
        if (target_bounds_ && match(TokenKind::Colon)) {
            target_bounds_ = false;  // 제약의 트레잇 인자 안에는 쓸 수 없다
            do {
                t.bounds.push_back(parse_generic_path());
            } while (match(TokenKind::Plus));
            target_bounds_ = true;
        }
        return t;
    }

    // 트레잇 구현의 대상 타입 (for 뒤). 타입 인자 안에 제약을 쓸 수 있다
    TypeExpr parse_impl_target() {
        target_bounds_ = true;
        TypeExpr t = parse_type();
        target_bounds_ = false;
        return t;
    }

    // fn(int, mut [str]) => bool. 반환 타입이 없으면 ()를 돌려준다
    TypeExpr parse_fn_type() {
        const Token& kw = advance();
        TypeExpr t;
        t.is_fn = true;
        expect(TokenKind::LParen, "'('");
        if (!check(TokenKind::RParen)) {
            do {
                t.muts.push_back(match(TokenKind::KwMut));
                t.args.push_back(parse_type());
            } while (match(TokenKind::Comma));
        }
        const Token& rp = expect(TokenKind::RParen, "')'");
        t.span = Span{kw.span.start, rp.span.end};
        if (match(TokenKind::FatArrow)) {
            t.elem = std::make_shared<TypeExpr>(parse_type());
            t.span.end = t.elem->span.end;
        } else if (check(TokenKind::Arrow)) {
            diag_.error(peek().span, "return types are written with '=>' (e.g. fn(int) => int)");
            advance();
            t.elem = std::make_shared<TypeExpr>(parse_type());
            t.span.end = t.elem->span.end;
        }
        return t;
    }

    // 쉼표나 줄바꿈으로 구분한 항목들을 '}'까지 읽는다. '{'는 이미 읽었다.
    template <typename F>
    void parse_separated_items(const char* what, F item) {
        skip_newlines();
        while (!check(TokenKind::RBrace)) {
            item();
            bool separated = match(TokenKind::Comma);
            if (check(TokenKind::Newline)) separated = true;
            skip_newlines();
            if (!separated && !check(TokenKind::RBrace)) {
                fail(peek(), "expected ',' or newline between " + std::string(what) + ", found " + describe(peek()));
            }
        }
        advance();  // }
    }

    // struct Point { x: int, y: int } impl { fn ... }
    void parse_struct(bool exported) {
        advance();  // struct
        const Token& name = expect(TokenKind::Ident, "struct name");
        StructDecl decl;
        decl.name = std::string(name.text);
        decl.name_span = name.span;
        decl.module = module_;
        decl.exported = exported;
        decl.generics = parse_generics();
        expect(TokenKind::LBrace, "'{'");
        parse_separated_items("fields", [&] {
            std::vector<Attribute> attrs = parse_attributes();
            bool field_exported = parse_export().has_value();
            const Token& fname = expect(TokenKind::Ident, "field name");
            expect(TokenKind::Colon, "':'");
            decl.fields.push_back(
                FieldDecl{std::string(fname.text), fname.span, parse_type(), field_exported, std::move(attrs)});
        });
        int id = static_cast<int>(prog_.structs.size());
        prog_.structs.push_back(std::move(decl));
        parse_attached_impl(OwnerKind::Struct, std::string(name.text), id);
    }

    // enum Shape { Circle(int), Rect(int, int), Empty } impl { fn ... }
    void parse_enum(bool exported) {
        advance();  // enum
        const Token& name = expect(TokenKind::Ident, "enum name");
        EnumDecl decl;
        decl.name = std::string(name.text);
        decl.name_span = name.span;
        decl.module = module_;
        decl.exported = exported;
        decl.generics = parse_generics();
        expect(TokenKind::LBrace, "'{'");
        parse_separated_items("variants", [&] {
            std::vector<Attribute> attrs = parse_attributes();
            const Token& vname = expect(TokenKind::Ident, "variant name");
            VariantDecl v{std::string(vname.text), vname.span, {}, std::move(attrs)};
            if (match(TokenKind::LParen)) {
                if (!check(TokenKind::RParen)) {
                    do {
                        v.payload.push_back(parse_type());
                    } while (match(TokenKind::Comma));
                }
                expect(TokenKind::RParen, "')'");
            }
            decl.variants.push_back(std::move(v));
        });
        int id = static_cast<int>(prog_.enums.size());
        prog_.enums.push_back(std::move(decl));
        parse_attached_impl(OwnerKind::Enum, std::string(name.text), id);
    }

    // 구조체·열거형 선언 바로 뒤의 impl { ... }
    void parse_attached_impl(OwnerKind kind, const std::string& owner, int owner_decl) {
        // '}' 다음 줄에서 시작하는 impl { }도 받아 준다 (else와 같음)
        size_t ahead = check(TokenKind::Newline) ? 1 : 0;
        if (peek_at(ahead).kind != TokenKind::KwImpl || peek_at(ahead + 1).kind != TokenKind::LBrace) return;
        if (ahead) advance();
        advance();  // impl
        expect(TokenKind::LBrace, "'{'");
        parse_methods(kind, owner, owner_decl);
    }

    void parse_methods(OwnerKind kind, const std::string& owner, int owner_decl, std::vector<FnId>* ids = nullptr) {
        skip_newlines();
        while (!check(TokenKind::RBrace) && !check(TokenKind::Eof)) {
            std::vector<Attribute> attrs = parse_attributes();
            std::optional<Span> export_span = parse_export();
            if (!check(TokenKind::KwFn)) {
                fail(peek(), "expected a method (fn) in impl block, found " + describe(peek()));
            }
            // 본문의 익명 함수가 먼저 prog_.fns에 들어가므로 번호는 읽은 뒤에 정한다
            FnDecl method = parse_fn(kind, owner, owner_decl);
            if (ids) ids->push_back(static_cast<FnId>(prog_.fns.size()));
            prog_.fns.push_back(std::move(method));
            prog_.fns.back().exported = export_span.has_value();
            prog_.fns.back().export_span = export_span;
            prog_.fns.back().attributes = std::move(attrs);
            skip_newlines();
        }
        expect(TokenKind::RBrace, "'}'");
    }

    // trait Show { fn show(self) => str }, trait Source<T> { fn next(mut self) => Option<T> }
    void parse_trait(bool exported) {
        advance();  // trait
        const Token& name = expect(TokenKind::Ident, "trait name");
        TraitDecl decl;
        decl.name = std::string(name.text);
        decl.name_span = name.span;
        decl.module = module_;
        decl.exported = exported;
        decl.generics = parse_generics();
        int id = static_cast<int>(prog_.traits.size());
        expect(TokenKind::LBrace, "'{'");
        skip_newlines();
        while (!check(TokenKind::RBrace) && !check(TokenKind::Eof)) {
            std::vector<Attribute> attrs = parse_attributes();
            std::optional<Span> export_span = parse_export();
            if (!check(TokenKind::KwFn)) {
                fail(peek(), "expected a method declaration (fn) in trait, found " + describe(peek()));
            }
            FnDecl method = parse_fn(OwnerKind::Trait, decl.name, id, /*needs_body=*/false);
            decl.methods.push_back(static_cast<FnId>(prog_.fns.size()));
            prog_.fns.push_back(std::move(method));
            prog_.fns.back().export_span = export_span;
            prog_.fns.back().attributes = std::move(attrs);
            if (!match(TokenKind::Newline) && !check(TokenKind::RBrace)) fail_unexpected("newline after method declaration");
            skip_newlines();
        }
        expect(TokenKind::RBrace, "'}'");
        prog_.traits.push_back(std::move(decl));
    }

    // 최상위의 impl: 구조체·열거형에서 떨어진 impl { }은 에러다. 트레잇 구현의 옛 문법 impl Show for Point는
    // 에러를 내고 새 문법처럼 읽는다. 본문까지 읽어야 메서드의 self에서 엉뚱한 에러가 이어지지 않는다
    void parse_old_impl() {
        const Token& kw = advance();  // impl
        if (check(TokenKind::LBrace)) {
            fail(peek(), "impl { } must directly follow a struct or enum declaration");
        }
        ImplDecl decl;
        decl.trait = parse_generic_path();
        expect(TokenKind::KwFor, "'for'");
        decl.target = parse_impl_target();
        decl.span = Span{kw.span.start, decl.target.span.end};
        diag_.error(decl.span, "trait implementations are written as 'for Type impl Trait { ... }'",
                    "e.g. for Point impl Show { ... }");
        parse_impl_body(std::move(decl));
    }

    // for Point impl Show { fn ... }. 타입이 앞, impl이 뒤라 구조체에 붙은 impl { }과 같은 순서로 읽힌다
    void parse_for_impl() {
        const Token& kw = advance();  // for
        ImplDecl decl;
        decl.target = parse_impl_target();
        expect(TokenKind::KwImpl, "'impl'");
        decl.trait = parse_generic_path();
        decl.span = Span{kw.span.start, decl.trait.span.end};
        parse_impl_body(std::move(decl));
    }

    void parse_impl_body(ImplDecl decl) {
        decl.module = module_;
        int id = static_cast<int>(prog_.impls.size());
        std::string owner = decl.target.name.empty() ? "?" : decl.target.name;
        prog_.impls.push_back(std::move(decl));
        expect(TokenKind::LBrace, "'{'");
        std::vector<FnId> ids;
        parse_methods(OwnerKind::TraitImpl, owner, id, &ids);
        prog_.impls[id].methods = std::move(ids);
    }

    // ---- 블록과 문장 ----

    Block parse_block() {
        NoStructLit guard(*this, false);
        const Token& lbrace = expect(TokenKind::LBrace, "'{'");
        Block block;
        skip_newlines();
        while (!check(TokenKind::RBrace) && !check(TokenKind::Eof)) {
            try {
                block.stmts.push_back(parse_stmt());
            } catch (const Bail&) {
                sync_to_next_stmt();
            }
            skip_newlines();
        }
        const Token& rbrace = expect(TokenKind::RBrace, "'}'");
        block.span = Span{lbrace.span.start, rbrace.span.end};
        block.rbrace = rbrace.span;

        // 마지막 문장이 식이면 블록의 값(tail)이 된다
        if (!block.stmts.empty()) {
            if (auto* last = std::get_if<ExprStmt>(&block.stmts.back().kind)) {
                block.tail = std::move(last->expr);
                block.stmts.pop_back();
            }
        }
        return block;
    }

    Stmt parse_stmt() {
        Stmt stmt = parse_stmt_body();
        if (!match(TokenKind::Newline) && !check(TokenKind::RBrace) && !check(TokenKind::Eof)) {
            fail_unexpected("newline after statement");
        }
        return stmt;
    }

    Stmt parse_stmt_body() {
        const Token& start = peek();
        switch (start.kind) {
            case TokenKind::At: fail(start, "attributes can only be placed on declarations, not on statements");
            case TokenKind::KwLet: return parse_let();
            case TokenKind::KwWhile: return parse_while();
            case TokenKind::KwFor: return parse_for();
            case TokenKind::KwReturn: {
                advance();
                ExprPtr value;
                if (!check(TokenKind::Newline) && !check(TokenKind::RBrace) && !check(TokenKind::Eof)) {
                    value = parse_expr(0);
                }
                Span span{start.span.start, value ? value->span.end : start.span.end};
                return Stmt{span, ReturnStmt{std::move(value)}};
            }
            case TokenKind::KwBreak: advance(); return Stmt{start.span, BreakStmt{}};
            case TokenKind::KwContinue: advance(); return Stmt{start.span, ContinueStmt{}};
            default: return parse_expr_or_assign();
        }
    }

    Stmt parse_let() {
        const Token& kw = advance();
        bool is_mut = match(TokenKind::KwMut);
        const Token& name = expect(TokenKind::Ident, "variable name");
        std::optional<TypeExpr> type;
        if (match(TokenKind::Colon)) type = parse_type();
        expect(TokenKind::Eq, "'='");
        ExprPtr init = parse_expr(0);
        Span span{kw.span.start, init->span.end};
        return Stmt{span, LetStmt{std::string(name.text), name.span, is_mut, std::move(type), std::move(init)}};
    }

    Stmt parse_while() {
        const Token& kw = advance();
        ExprPtr cond = parse_cond_expr();
        Block body = parse_block();
        Span span{kw.span.start, body.span.end};
        return Stmt{span, WhileStmt{std::move(cond), std::move(body)}};
    }

    Stmt parse_for() {
        const Token& kw = advance();
        ForStmt f;
        const Token& first = expect(TokenKind::Ident, "loop variable name");
        f.first = std::string(first.text);
        f.first_span = first.span;
        if (match(TokenKind::Comma)) {
            const Token& second = expect(TokenKind::Ident, "loop variable name");
            f.second = std::string(second.text);
            f.second_span = second.span;
        }
        expect(TokenKind::KwIn, "'in'");
        f.iter = parse_cond_expr();
        if (match(TokenKind::DotDot)) f.range_end = parse_cond_expr();
        f.body = parse_block();
        Span span{kw.span.start, f.body.span.end};
        return Stmt{span, std::move(f)};
    }

    Stmt parse_expr_or_assign() {
        ExprPtr expr = parse_expr(0);
        auto op = assign_op(peek().kind);
        if (!op) return Stmt{expr->span, ExprStmt{std::move(expr)}};

        const Token& op_tok = advance();
        bool is_place = std::holds_alternative<NameExpr>(expr->kind) || std::holds_alternative<FieldExpr>(expr->kind) ||
                        std::holds_alternative<IndexExpr>(expr->kind);
        if (!is_place) {
            diag_.error(expr->span, "invalid assignment target (only variables, fields, and array elements can be assigned)");
            throw Bail{};
        }
        ExprPtr value = parse_expr(0);
        Span span{expr->span.start, value->span.end};
        return Stmt{span, AssignStmt{std::move(expr), *op, std::move(value), op_tok.span}};
    }

    // ---- 식 ----

    ExprPtr parse_expr(int min_bp) {
        ExprPtr lhs = parse_prefix();
        bool lhs_is_comparison = false;  // 비교 연산자를 이어 쓰는지 검사용
        for (;;) {
            const Token& tok = peek();

            if (tok.kind == TokenKind::LParen) {
                if (kCallBp < min_bp) break;
                Span lparen = advance().span;
                std::vector<ExprPtr> args;
                std::vector<bool> mut_args;
                {
                    NoStructLit guard(*this, false);
                    if (!check(TokenKind::RParen)) {
                        do {
                            mut_args.push_back(match(TokenKind::KwMut));
                            args.push_back(parse_expr(0));
                        } while (match(TokenKind::Comma));
                    }
                }
                const Token& rparen = expect(TokenKind::RParen, "')'");
                Span span{lhs->span.start, rparen.span.end};
                CallExpr call;
                call.callee = std::move(lhs);
                call.args = std::move(args);
                call.mut_args = std::move(mut_args);
                call.lparen = lparen;
                lhs = make_expr(span, std::move(call));
                lhs_is_comparison = false;
                continue;
            }
            if (tok.kind == TokenKind::Dot) {
                if (kCallBp < min_bp) break;
                advance();
                const Token& name = expect(TokenKind::Ident, "field or method name");
                Span span{lhs->span.start, name.span.end};
                lhs = make_expr(span, FieldExpr{std::move(lhs), std::string(name.text), name.span});
                lhs_is_comparison = false;
                continue;
            }
            if (tok.kind == TokenKind::Question) {
                if (kCallBp < min_bp) break;
                const Token& q = advance();
                Span span{lhs->span.start, q.span.end};
                lhs = make_expr(span, TryExpr{std::move(lhs)});
                lhs_is_comparison = false;
                continue;
            }
            if (tok.kind == TokenKind::LBrace && is_qualified_name(*lhs)) {
                // point.Point { ... }: 모듈 이름을 붙인 구조체 리터럴
                if (!no_struct_lit_ || looks_like_struct_lit()) {
                    lhs = parse_qualified_struct_lit(std::move(lhs));
                    continue;
                }
                break;
            }
            if (tok.kind == TokenKind::LBracket) {
                if (kCallBp < min_bp) break;
                advance();
                ExprPtr index;
                {
                    NoStructLit guard(*this, false);
                    index = parse_expr(0);
                }
                const Token& rb = expect(TokenKind::RBracket, "']'");
                Span span{lhs->span.start, rb.span.end};
                lhs = make_expr(span, IndexExpr{std::move(lhs), std::move(index)});
                lhs_is_comparison = false;
                continue;
            }

            auto info = infix_info(tok.kind);
            if (!info || info->left_bp < min_bp) break;
            if (is_comparison(info->op) && lhs_is_comparison) {
                fail(tok, "comparison operators cannot be chained; split with '&&' (e.g. a < b && b < c)");
            }
            Span op_span = tok.span;
            advance();
            ExprPtr rhs = parse_expr(info->right_bp);
            Span span{lhs->span.start, rhs->span.end};
            lhs = make_expr(span, BinaryExpr{info->op, std::move(lhs), std::move(rhs), op_span});
            lhs_is_comparison = is_comparison(info->op);
        }
        return lhs;
    }

    // "a{x}b{y}c": StrHead 식 StrMid 식 StrTail. 식 x는 x.to_str() 호출로 감싸 둔다.
    // to_str()을 부르는 일은 메서드 호출과 같으므로 sema와 lowering이 그대로 처리한다
    ExprPtr parse_interp() {
        const Token& head = advance();
        InterpExpr interp;
        interp.parts.push_back(decode_string_literal(head.text));
        while (true) {
            NoStructLit guard(*this, false);
            ExprPtr value = parse_expr(0);
            Span vspan = value->span;
            ExprPtr callee = make_expr(vspan, FieldExpr{std::move(value), "to_str", vspan});
            CallExpr call;
            call.callee = std::move(callee);
            call.lparen = vspan;
            interp.exprs.push_back(make_expr(vspan, std::move(call)));
            if (!check(TokenKind::StrMid) && !check(TokenKind::StrTail)) {
                // 이 줄에서 보간이 닫히지 않았으면 lexer가 이미 보고했다
                if (unclosed_interp_ahead()) throw Bail{};
                fail_unexpected("'}' to close the interpolation");
            }
            const Token& piece = advance();
            interp.parts.push_back(decode_string_literal(piece.text));
            if (piece.kind == TokenKind::StrTail) {
                return make_expr(Span{head.span.start, piece.span.end}, std::move(interp));
            }
        }
    }

    // 줄이 끝나기 전에 lexer가 닫히지 않은 보간 자리에 남긴 Error 토큰이 있는가
    bool unclosed_interp_ahead() const {
        for (size_t i = pos_; i < toks_.size(); ++i) {
            TokenKind k = toks_[i].kind;
            if (k == TokenKind::Newline || k == TokenKind::Eof || k == TokenKind::StrMid || k == TokenKind::StrTail) {
                return false;
            }
            if (k == TokenKind::Error) return true;
        }
        return false;
    }

    ExprPtr parse_prefix() {
        const Token& tok = peek();
        switch (tok.kind) {
            case TokenKind::Int: {
                advance();
                uint64_t value = 0;
                auto [ptr, ec] = std::from_chars(tok.text.data(), tok.text.data() + tok.text.size(), value);
                if (ec != std::errc{}) {
                    fail(tok, "integer literal is too large (max 18446744073709551615)");
                }
                return make_expr(tok.span, IntLit{value});
            }
            case TokenKind::Float:
                advance();
                return make_expr(tok.span, FloatLit{std::string(tok.text)});
            case TokenKind::Str:
                advance();
                return make_expr(tok.span, StrLit{decode_string_literal(tok.text)});
            case TokenKind::StrHead:
                return parse_interp();
            case TokenKind::KwTrue:
                advance();
                return make_expr(tok.span, BoolLit{true});
            case TokenKind::KwFalse:
                advance();
                return make_expr(tok.span, BoolLit{false});
            case TokenKind::Ident:
                advance();
                if (check(TokenKind::LBrace) && !no_struct_lit_) return parse_struct_lit("", tok.span, tok.text);
                // if/while/for 머리에서 '{'는 본문의 시작으로 읽는다. 다만 `P { x: 1 }`처럼
                // '{' 뒤에 '이름:'이 오면 본문일 수 없으니, 구조체 리터럴로 읽고 괄호를 쓰라고 알려 준다.
                if (check(TokenKind::LBrace) && looks_like_struct_lit()) {
                    return parse_struct_lit("", tok.span, tok.text);
                }
                return make_expr(tok.span, NameExpr{std::string(tok.text)});
            case TokenKind::KwSelf:
                advance();
                return make_expr(tok.span, NameExpr{"self"});
            case TokenKind::LBracket:
                return parse_array_lit();
            case TokenKind::LParen: {
                advance();
                if (check(TokenKind::RParen)) {
                    const Token& rparen = advance();
                    return make_expr(Span{tok.span.start, rparen.span.end}, UnitLit{});
                }
                NoStructLit guard(*this, false);
                ExprPtr inner = parse_expr(0);
                const Token& rparen = expect(TokenKind::RParen, "')'");
                inner->span = Span{tok.span.start, rparen.span.end};
                return inner;
            }
            case TokenKind::Minus:
            case TokenKind::Bang: {
                advance();
                ExprPtr operand = parse_expr(kPrefixBp);
                Span span{tok.span.start, operand->span.end};
                UnaryOp op = tok.kind == TokenKind::Minus ? UnaryOp::Neg : UnaryOp::Not;
                return make_expr(span, UnaryExpr{op, std::move(operand)});
            }
            case TokenKind::LBrace: {
                Block block = parse_block();
                Span span = block.span;
                return make_expr(span, BlockExpr{std::move(block)});
            }
            case TokenKind::KwIf:
                return parse_if();
            case TokenKind::KwMatch:
                return parse_match();
            case TokenKind::KwFn:
                return parse_lambda();
            default:
                fail(tok, "expected expression, found " + describe(tok));
        }
    }

    // '{' 뒤에 '이름:'이 오면 블록일 수 없으니 구조체 리터럴이다
    bool looks_like_struct_lit() const {
        return peek_at(1).kind == TokenKind::Ident && peek_at(2).kind == TokenKind::Colon;
    }

    // 모듈.이름 형태인가
    static bool is_qualified_name(const Expr& e) {
        auto* f = std::get_if<FieldExpr>(&e.kind);
        return f && std::holds_alternative<NameExpr>(f->base->kind);
    }

    ExprPtr parse_qualified_struct_lit(ExprPtr path) {
        auto& f = std::get<FieldExpr>(path->kind);
        std::string qual = std::get<NameExpr>(f.base->kind).name;
        Span name_span{path->span.start, f.name_span.end};
        return parse_struct_lit(qual, name_span, f.name);
    }

    // 이름은 이미 읽었다. 다음 토큰이 '{'
    ExprPtr parse_struct_lit(const std::string& qual, Span name_span, std::string_view name) {
        bool in_cond = no_struct_lit_;
        NoStructLit guard(*this, false);
        advance();  // {
        StructLit lit{qual, std::string(name), name_span, {}, {}};
        parse_separated_items("fields", [&] {
            const Token& fname = expect(TokenKind::Ident, "field name");
            ExprPtr value;
            if (match(TokenKind::Colon)) {
                value = parse_expr(0);
            } else {
                // 단축 표기: Point { x } 는 Point { x: x }
                value = make_expr(fname.span, NameExpr{std::string(fname.text)});
            }
            lit.fields.push_back(StructLitField{std::string(fname.text), fname.span, std::move(value)});
        });
        const Token& rbrace = toks_[pos_ - 1];
        ExprPtr e = make_expr(Span{name_span.start, rbrace.span.end}, std::move(lit));
        if (in_cond) {
            diag_.error(e->span, "struct literals in conditions must be wrapped in parentheses",
                        "e.g. (" + std::string(name) + " { ... })");
        }
        return e;
    }

    // match x { 패턴 => 식, ... }
    ExprPtr parse_match() {
        const Token& kw = advance();
        ExprPtr scrutinee = parse_cond_expr();
        NoStructLit guard(*this, false);
        expect(TokenKind::LBrace, "'{'");
        MatchExpr m;
        m.scrutinee = std::move(scrutinee);
        parse_separated_items("match arms", [&] {
            MatchArm arm;
            arm.pattern = parse_pattern();
            if (match(TokenKind::KwIf)) arm.guard = parse_expr(0);
            expect(TokenKind::FatArrow, "'=>'");
            arm.body = parse_expr(0);
            arm.span = Span{arm.pattern.span.start, arm.body->span.end};
            m.arms.push_back(std::move(arm));
        });
        const Token& rbrace = toks_[pos_ - 1];
        return make_expr(Span{kw.span.start, rbrace.span.end}, std::move(m));
    }

    Pattern parse_pattern() {
        Pattern first = parse_single_pattern();
        if (!check(TokenKind::Pipe)) return first;
        OrPat alts;
        Span span = first.span;
        alts.alts.push_back(std::move(first));
        while (match(TokenKind::Pipe)) {
            alts.alts.push_back(parse_single_pattern());
            span.end = alts.alts.back().span.end;
        }
        return Pattern{span, std::move(alts)};
    }

    Pattern parse_single_pattern() {
        const Token& tok = peek();
        switch (tok.kind) {
            case TokenKind::Int:
            case TokenKind::Minus: {
                bool neg = match(TokenKind::Minus);
                const Token& num = expect(TokenKind::Int, "integer");
                uint64_t value = 0;
                auto [ptr, ec] = std::from_chars(num.text.data(), num.text.data() + num.text.size(), value);
                if (ec != std::errc{}) fail(num, "integer literal is too large (max 18446744073709551615)");
                int64_t v = static_cast<int64_t>(neg ? 0 - value : value);
                return Pattern{Span{tok.span.start, num.span.end}, LitPat{v, neg}};
            }
            case TokenKind::Str:
                advance();
                return Pattern{tok.span, LitPat{decode_string_literal(tok.text)}};
            case TokenKind::StrHead: {
                // 에러를 알리고 문자열 끝까지 건너뛴다. 던지지 않아야 match의 다른 팔을 계속 읽는다
                diag_.error(tok.span, "string interpolation cannot be used in a pattern",
                            "match the plain string, or compare in a guard (e.g. s if s == x)");
                int depth = 0;
                Span span = tok.span;
                while (!check(TokenKind::Newline) && !check(TokenKind::Eof)) {
                    const Token& t = advance();
                    span.end = t.span.end;
                    if (t.kind == TokenKind::StrHead) ++depth;
                    if (t.kind == TokenKind::StrTail && --depth == 0) break;
                }
                return Pattern{span, WildPat{}};
            }
            case TokenKind::KwTrue:
                advance();
                return Pattern{tok.span, LitPat{true}};
            case TokenKind::KwFalse:
                advance();
                return Pattern{tok.span, LitPat{false}};
            case TokenKind::LParen: {
                advance();
                const Token& rp = expect(TokenKind::RParen, "')'");
                return Pattern{Span{tok.span.start, rp.span.end}, UnitPat{}};
            }
            case TokenKind::Ident: {
                advance();
                if (tok.text == "_") return Pattern{tok.span, WildPat{}};
                std::vector<std::string> path{std::string(tok.text)};
                Span span = tok.span;
                while (check(TokenKind::Dot)) {
                    advance();
                    const Token& part = expect(TokenKind::Ident, "variant name");
                    path.emplace_back(part.text);
                    span.end = part.span.end;
                }
                Span path_span = span;
                if (check(TokenKind::LParen)) {
                    advance();
                    VariantPat vp;
                    vp.path = std::move(path);
                    vp.path_span = path_span;
                    vp.has_parens = true;
                    if (!check(TokenKind::RParen)) {
                        do {
                            vp.args.push_back(parse_pattern());
                        } while (match(TokenKind::Comma));
                    }
                    const Token& rp = expect(TokenKind::RParen, "')'");
                    span.end = rp.span.end;
                    return Pattern{span, std::move(vp)};
                }
                if (path.size() == 1) return Pattern{span, IdentPat{path[0]}};
                VariantPat vp;
                vp.path = std::move(path);
                vp.path_span = path_span;
                return Pattern{span, std::move(vp)};
            }
            default:
                fail(tok, "expected pattern, found " + describe(tok));
        }
    }

    // [a, b, c] 또는 [값; 개수]
    ExprPtr parse_array_lit() {
        NoStructLit guard(*this, false);
        const Token& lb = advance();
        std::vector<ExprPtr> elems;
        if (!check(TokenKind::RBracket)) {
            elems.push_back(parse_expr(0));
            if (match(TokenKind::Semicolon)) {
                ExprPtr count = parse_expr(0);
                const Token& rb = expect(TokenKind::RBracket, "']'");
                return make_expr(Span{lb.span.start, rb.span.end}, ArrayFill{std::move(elems[0]), std::move(count)});
            }
            while (match(TokenKind::Comma)) {
                if (check(TokenKind::RBracket)) break;  // 끝의 쉼표
                elems.push_back(parse_expr(0));
            }
        }
        const Token& rb = expect(TokenKind::RBracket, "']'");
        return make_expr(Span{lb.span.start, rb.span.end}, ArrayLit{std::move(elems)});
    }

    ExprPtr parse_if() {
        const Token& kw = advance();
        ExprPtr cond = parse_cond_expr();
        Block then_block = parse_block();
        uint32_t end = then_block.span.end;

        // '}' 다음 줄에서 시작하는 else도 받아 준다
        if (check(TokenKind::Newline) && peek_at(1).kind == TokenKind::KwElse) advance();

        ExprPtr else_expr;
        if (match(TokenKind::KwElse)) {
            if (check(TokenKind::KwIf)) {
                else_expr = parse_if();
            } else {
                Block block = parse_block();
                Span span = block.span;
                else_expr = make_expr(span, BlockExpr{std::move(block)});
            }
            end = else_expr->span.end;
        }
        Span span{kw.span.start, end};
        return make_expr(span, IfExpr{std::move(cond), std::move(then_block), std::move(else_expr)});
    }

    const std::vector<Token>& toks_;
    const SourceFile& src_;
    Diagnostics& diag_;
    Program& prog_;
    int module_;
    size_t pos_ = 0;
    bool no_struct_lit_ = false;
    bool target_bounds_ = false;  // 트레잇 구현의 대상 타입을 읽는 중: 타입 인자에 제약을 쓸 수 있다
};

}  // namespace

void parse_module(const std::vector<Token>& tokens, const SourceFile& src, Diagnostics& diag, Program& program,
                  int module) {
    Parser(tokens, src, diag, program, module).parse_module();
}

}  // namespace qy
