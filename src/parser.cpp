// 재귀 하향 파서. 식은 Pratt 파싱으로 처리한다.
//
// 문법 (4단계):
//   program    = { fn_decl | struct_decl }
//   fn_decl    = "fn" IDENT "(" [ params ] ")" [ "=>" type ] block
//   params     = param { "," param }        메서드는 첫 매개변수로 "self" 또는 "mut self"를 쓸 수 있다
//   param      = IDENT ":" type
//   struct_decl= "struct" IDENT "{" [ field { (","|NEWLINE) field } ] "}" [ "impl" "{" { fn_decl } "}" ]
//   field      = IDENT ":" type
//   type       = IDENT | "[" type "]"
//   block      = "{" { stmt } "}"                        마지막 문장이 식이면 블록의 값
//   stmt       = ( let | assign | return | "break" | "continue" | while | for | expr ) 문장끝
//   문장끝      = NEWLINE | 다음이 "}" | 파일 끝
//   let        = "let" [ "mut" ] IDENT [ ":" type ] "=" expr
//   assign     = place ( "=" | "+=" | "-=" | "*=" | "/=" | "%=" ) expr     place: 이름, 필드, 원소
//   return     = "return" [ expr ]
//   while      = "while" expr⁰ block
//   for        = "for" IDENT [ "," IDENT ] "in" expr⁰ [ ".." expr⁰ ] block
//   expr       = 정수 | 문자열 | "true" | "false" | 이름 | "self" | "(" expr ")" | block | if
//              | 구조체리터럴 | "[" [ expr { "," expr } ] "]" | "[" expr ";" expr "]"
//              | ("-" | "!") expr | expr 이항연산자 expr
//              | expr "(" [ expr { "," expr } ] ")" | expr "." IDENT | expr "[" expr "]"
//   구조체리터럴 = IDENT "{" [ 필드값 { (","|NEWLINE) 필드값 } ] "}"     필드값 = IDENT [ ":" expr ]
//   if         = "if" expr⁰ block [ "else" ( if | block ) ]
//
//   expr⁰: 구조체 리터럴을 괄호 없이 쓸 수 없는 식. `if p == Point { ... } {`에서 어느 '{'가
//          블록인지 정할 수 없기 때문이다 (D16).
//
// 이항 연산자 우선순위 (낮은 것부터): ||, &&, 비교(== != < <= > >=), + -, * / %
// 비교 연산자는 이어 쓸 수 없다 (a < b < c는 에러).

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
    Parser(const std::vector<Token>& tokens, const SourceFile& src, Diagnostics& diag)
        : toks_(tokens), src_(src), diag_(diag) {}

    Program parse_program() {
        Program program;
        skip_newlines();
        while (!check(TokenKind::Eof)) {
            try {
                if (check(TokenKind::KwStruct)) {
                    parse_struct(program);
                } else if (check(TokenKind::KwFn)) {
                    program.fns.push_back(parse_fn(""));
                } else {
                    fail(peek(), "최상위에는 함수나 구조체 선언만 올 수 있습니다 (현재: " + describe(peek()) + ")");
                }
            } catch (const Bail&) {
                sync_to_next_decl();
            }
            skip_newlines();
        }
        return program;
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
        if (check(TokenKind::DotDot)) fail(peek(), "'..' 범위는 for 문에서만 쓸 수 있습니다 (예: for i in 0..10)");
        fail(peek(), missing_token_span(), what + " 필요 (현재: " + describe(peek()) + ")");
    }

    // 빠진 토큰을 가리킬 위치. 다음 토큰이 다른 줄에 있거나 파일 끝이면,
    // 다음 토큰 대신 직전 토큰 바로 뒤를 가리키는 편이 읽기 쉽다.
    //   print(1 + 2       <- 여기서 ')'가 빠졌다고 알려 준다
    //   }
    Span missing_token_span() const {
        const Token& cur = peek();
        if (pos_ == 0) return cur.span;
        const Token& prev = toks_[pos_ - 1];
        // Newline 토큰의 끝은 다음 줄 시작이므로, 줄바꿈 문자 자체를 가리킨다
        uint32_t after_prev = prev.kind == TokenKind::Newline ? prev.span.start : prev.span.end;
        std::string_view gap = src_.text().substr(after_prev, cur.span.start - after_prev);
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

    // 선언 에러 복구: 다음 'fn'이나 'struct'까지 건너뛴다.
    // fn과 struct는 파싱을 시작할 때 바로 소비하므로 같은 자리에서 다시 멈추지 않는다.
    void sync_to_next_decl() {
        while (!check(TokenKind::Eof) && !check(TokenKind::KwFn) && !check(TokenKind::KwStruct)) advance();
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

    // owner: 메서드면 구조체 이름
    FnDecl parse_fn(const std::string& owner) {
        expect(TokenKind::KwFn, "'fn'");
        const Token& name = expect(TokenKind::Ident, "함수 이름");
        FnDecl fn;
        fn.name = std::string(name.text);
        fn.name_span = name.span;
        fn.owner = owner;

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
            diag_.error(peek().span, "반환 타입은 '=>'로 씁니다 (예: fn f() => int)");
            advance();
            fn.ret = parse_type();
        }
        fn.body = parse_block();
        return fn;
    }

    void parse_param(FnDecl& fn) {
        // self, mut self
        bool is_mut_self = check(TokenKind::KwMut) && peek_at(1).kind == TokenKind::KwSelf;
        if (check(TokenKind::KwSelf) || is_mut_self) {
            const Token& first = advance();
            const Token& self_tok = is_mut_self ? advance() : first;
            if (fn.owner.empty()) {
                fail(self_tok, "self는 impl 블록 안의 메서드에서만 쓸 수 있습니다");
            }
            if (!fn.params.empty()) {
                fail(self_tok, "self는 첫 번째 매개변수여야 합니다");
            }
            fn.self_kind = is_mut_self ? SelfKind::Mut : SelfKind::Value;
            fn.params.push_back(Param{"self", self_tok.span, TypeExpr{fn.owner, self_tok.span, nullptr}});
            return;
        }
        const Token& pname = expect(TokenKind::Ident, "매개변수 이름");
        expect(TokenKind::Colon, "':'");
        fn.params.push_back(Param{std::string(pname.text), pname.span, parse_type()});
    }

    TypeExpr parse_type() {
        if (check(TokenKind::LBracket)) {
            const Token& lb = advance();
            auto elem = std::make_shared<TypeExpr>(parse_type());
            const Token& rb = expect(TokenKind::RBracket, "']'");
            return TypeExpr{"", Span{lb.span.start, rb.span.end}, std::move(elem)};
        }
        const Token& tok = expect(TokenKind::Ident, "타입 이름");
        return TypeExpr{std::string(tok.text), tok.span, nullptr};
    }

    // struct Point { x: int, y: int } impl { fn ... }
    void parse_struct(Program& program) {
        advance();  // struct
        const Token& name = expect(TokenKind::Ident, "구조체 이름");
        StructDecl decl{std::string(name.text), name.span, {}};
        expect(TokenKind::LBrace, "'{'");
        skip_newlines();
        while (!check(TokenKind::RBrace)) {
            const Token& fname = expect(TokenKind::Ident, "필드 이름");
            expect(TokenKind::Colon, "':'");
            decl.fields.push_back(FieldDecl{std::string(fname.text), fname.span, parse_type()});
            // 필드는 쉼표나 줄바꿈으로 구분한다
            bool separated = match(TokenKind::Comma);
            if (check(TokenKind::Newline)) separated = true;
            skip_newlines();
            if (!separated && !check(TokenKind::RBrace)) {
                fail(peek(), "필드 사이에 ',' 또는 줄바꿈 필요 (현재: " + describe(peek()) + ")");
            }
        }
        advance();  // }
        program.structs.push_back(std::move(decl));

        // '}' 다음 줄에서 시작하는 impl도 받아 준다 (else와 같음)
        if (check(TokenKind::Newline) && peek_at(1).kind == TokenKind::KwImpl) advance();
        if (!match(TokenKind::KwImpl)) return;

        expect(TokenKind::LBrace, "'{'");
        skip_newlines();
        while (!check(TokenKind::RBrace) && !check(TokenKind::Eof)) {
            if (!check(TokenKind::KwFn)) {
                fail(peek(), "impl 블록에는 메서드(fn)만 올 수 있습니다 (현재: " + describe(peek()) + ")");
            }
            program.fns.push_back(parse_fn(std::string(name.text)));
            skip_newlines();
        }
        expect(TokenKind::RBrace, "'}'");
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
            fail_unexpected("문장 뒤에 줄바꿈");
        }
        return stmt;
    }

    Stmt parse_stmt_body() {
        const Token& start = peek();
        switch (start.kind) {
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
        const Token& name = expect(TokenKind::Ident, "변수 이름");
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
        const Token& first = expect(TokenKind::Ident, "반복 변수 이름");
        f.first = std::string(first.text);
        f.first_span = first.span;
        if (match(TokenKind::Comma)) {
            const Token& second = expect(TokenKind::Ident, "반복 변수 이름");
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
            diag_.error(expr->span, "대입할 수 없는 대상입니다 (변수, 필드, 배열 원소만 대입할 수 있습니다)");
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
                {
                    NoStructLit guard(*this, false);
                    if (!check(TokenKind::RParen)) {
                        do {
                            args.push_back(parse_expr(0));
                        } while (match(TokenKind::Comma));
                    }
                }
                const Token& rparen = expect(TokenKind::RParen, "')'");
                Span span{lhs->span.start, rparen.span.end};
                CallExpr call;
                call.callee = std::move(lhs);
                call.args = std::move(args);
                call.lparen = lparen;
                lhs = make_expr(span, std::move(call));
                lhs_is_comparison = false;
                continue;
            }
            if (tok.kind == TokenKind::Dot) {
                if (kCallBp < min_bp) break;
                advance();
                const Token& name = expect(TokenKind::Ident, "필드나 메서드 이름");
                Span span{lhs->span.start, name.span.end};
                lhs = make_expr(span, FieldExpr{std::move(lhs), std::string(name.text), name.span});
                lhs_is_comparison = false;
                continue;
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
                fail(tok, "비교 연산자는 이어 쓸 수 없습니다. '&&'로 나눠 쓰세요 (예: a < b && b < c)");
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

    ExprPtr parse_prefix() {
        const Token& tok = peek();
        switch (tok.kind) {
            case TokenKind::Int: {
                advance();
                int64_t value = 0;
                auto [ptr, ec] = std::from_chars(tok.text.data(), tok.text.data() + tok.text.size(), value);
                if (ec != std::errc{}) {
                    fail(tok, "정수가 너무 큽니다 (최대 9223372036854775807)");
                }
                return make_expr(tok.span, IntLit{value});
            }
            case TokenKind::Str:
                advance();
                return make_expr(tok.span, StrLit{decode_string_literal(tok.text)});
            case TokenKind::KwTrue:
                advance();
                return make_expr(tok.span, BoolLit{true});
            case TokenKind::KwFalse:
                advance();
                return make_expr(tok.span, BoolLit{false});
            case TokenKind::Ident:
                advance();
                if (check(TokenKind::LBrace) && !no_struct_lit_) return parse_struct_lit(tok);
                // if/while/for 머리에서 '{'는 본문의 시작으로 읽는다. 다만 `P { x: 1 }`처럼
                // '{' 뒤에 '이름:'이 오면 본문일 수 없으니, 구조체 리터럴로 읽고 괄호를 쓰라고 알려 준다.
                if (check(TokenKind::LBrace) && peek_at(1).kind == TokenKind::Ident &&
                    peek_at(2).kind == TokenKind::Colon) {
                    ExprPtr lit = parse_struct_lit(tok);
                    diag_.error(lit->span, "조건식 안에서는 구조체 리터럴을 괄호로 감싸야 합니다",
                                "예: (" + std::string(tok.text) + " { ... })");
                    return lit;
                }
                return make_expr(tok.span, NameExpr{std::string(tok.text)});
            case TokenKind::KwSelf:
                advance();
                return make_expr(tok.span, NameExpr{"self"});
            case TokenKind::LBracket:
                return parse_array_lit();
            case TokenKind::LParen: {
                advance();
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
            default:
                fail(tok, "식 필요 (현재: " + describe(tok) + ")");
        }
    }

    // 이름 토큰(name)은 이미 읽었다. 다음 토큰이 '{'
    ExprPtr parse_struct_lit(const Token& name) {
        NoStructLit guard(*this, false);
        advance();  // {
        StructLit lit{std::string(name.text), name.span, {}, {}};
        skip_newlines();
        while (!check(TokenKind::RBrace)) {
            const Token& fname = expect(TokenKind::Ident, "필드 이름");
            ExprPtr value;
            if (match(TokenKind::Colon)) {
                value = parse_expr(0);
            } else {
                // 단축 표기: Point { x } 는 Point { x: x }
                value = make_expr(fname.span, NameExpr{std::string(fname.text)});
            }
            lit.fields.push_back(StructLitField{std::string(fname.text), fname.span, std::move(value)});
            bool separated = match(TokenKind::Comma);
            if (check(TokenKind::Newline)) separated = true;
            skip_newlines();
            if (!separated && !check(TokenKind::RBrace)) {
                fail(peek(), "필드 사이에 ',' 또는 줄바꿈 필요 (현재: " + describe(peek()) + ")");
            }
        }
        const Token& rbrace = advance();
        return make_expr(Span{name.span.start, rbrace.span.end}, std::move(lit));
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
    size_t pos_ = 0;
    bool no_struct_lit_ = false;
};

}  // namespace

Program parse(const std::vector<Token>& tokens, const SourceFile& src, Diagnostics& diag) {
    return Parser(tokens, src, diag).parse_program();
}

}  // namespace qy
