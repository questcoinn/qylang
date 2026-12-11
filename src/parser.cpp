// 재귀 하향 파서. 식은 Pratt 파싱으로 처리한다.
//
// 문법 (2단계):
//   program    = { fn_decl }
//   fn_decl    = "fn" IDENT "(" [ param { "," param } ] ")" [ "->" type ] block
//   param      = IDENT ":" type
//   type       = IDENT                                   (int, bool, str)
//   block      = "{" { stmt } "}"                        마지막 문장이 식이면 블록의 값
//   stmt       = ( let | assign | return | "break" | "continue" | while | expr ) 문장끝
//   문장끝      = NEWLINE | 다음이 "}" | 파일 끝
//   let        = "let" [ "mut" ] IDENT [ ":" type ] "=" expr
//   assign     = expr ( "=" | "+=" | "-=" | "*=" | "/=" | "%=" ) expr
//   return     = "return" [ expr ]
//   while      = "while" expr block
//   expr       = 정수 | 문자열 | "true" | "false" | 이름 | "(" expr ")" | block | if
//              | ("-" | "!") expr | expr 이항연산자 expr | expr "(" [ expr { "," expr } ] ")"
//   if         = "if" expr block [ "else" ( if | block ) ]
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
constexpr int kCallBp = 70;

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
                program.fns.push_back(parse_fn());
            } catch (const Bail&) {
                sync_to_next_fn();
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

    // 선언 에러 복구: 다음 'fn'까지 건너뛴다.
    void sync_to_next_fn() {
        while (!check(TokenKind::Eof) && !check(TokenKind::KwFn)) advance();
    }

    // ---- 선언 ----

    FnDecl parse_fn() {
        if (!check(TokenKind::KwFn)) {
            fail(peek(), "최상위에는 함수 선언만 올 수 있습니다 (현재: " + describe(peek()) + ")");
        }
        advance();
        const Token& name = expect(TokenKind::Ident, "함수 이름");
        FnDecl fn;
        fn.name = std::string(name.text);
        fn.name_span = name.span;

        expect(TokenKind::LParen, "'('");
        if (!check(TokenKind::RParen)) {
            do {
                const Token& pname = expect(TokenKind::Ident, "매개변수 이름");
                expect(TokenKind::Colon, "':'");
                fn.params.push_back(Param{std::string(pname.text), pname.span, parse_type()});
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

    TypeExpr parse_type() {
        const Token& tok = expect(TokenKind::Ident, "타입 이름");
        return TypeExpr{std::string(tok.text), tok.span};
    }

    // ---- 블록과 문장 ----

    Block parse_block() {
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
            fail(peek(), "문장 뒤에 줄바꿈 필요 (현재: " + describe(peek()) + ")");
        }
        return stmt;
    }

    Stmt parse_stmt_body() {
        const Token& start = peek();
        switch (start.kind) {
            case TokenKind::KwLet: return parse_let();
            case TokenKind::KwWhile: return parse_while();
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
        ExprPtr cond = parse_expr(0);
        Block body = parse_block();
        Span span{kw.span.start, body.span.end};
        return Stmt{span, WhileStmt{std::move(cond), std::move(body)}};
    }

    Stmt parse_expr_or_assign() {
        ExprPtr expr = parse_expr(0);
        auto op = assign_op(peek().kind);
        if (!op) return Stmt{expr->span, ExprStmt{std::move(expr)}};

        const Token& op_tok = advance();
        if (!std::holds_alternative<NameExpr>(expr->kind)) {
            diag_.error(expr->span, "대입할 수 없는 대상입니다 (변수 이름만 대입할 수 있습니다)");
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
                advance();
                std::vector<ExprPtr> args;
                if (!check(TokenKind::RParen)) {
                    do {
                        args.push_back(parse_expr(0));
                    } while (match(TokenKind::Comma));
                }
                const Token& rparen = expect(TokenKind::RParen, "')'");
                Span span{lhs->span.start, rparen.span.end};
                lhs = make_expr(span, CallExpr{std::move(lhs), std::move(args)});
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
                return make_expr(tok.span, NameExpr{std::string(tok.text)});
            case TokenKind::LParen: {
                advance();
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

    ExprPtr parse_if() {
        const Token& kw = advance();
        ExprPtr cond = parse_expr(0);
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
};

}  // namespace

Program parse(const std::vector<Token>& tokens, const SourceFile& src, Diagnostics& diag) {
    return Parser(tokens, src, diag).parse_program();
}

}  // namespace qy
