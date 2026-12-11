// 재귀 하향 파서. 식은 Pratt 파싱으로 처리한다.
//
// 1단계 문법:
//   program   = { fn_decl }
//   fn_decl   = "fn" IDENT "(" ")" "{" { stmt } "}"
//   stmt      = expr ( NEWLINE | 다음이 "}" | 파일 끝 )
//   expr      = 정수 | 이름 | "(" expr ")" | "-" expr | expr 이항연산자 expr
//             | expr "(" [ expr { "," expr } ] ")"

#include "parser.hpp"

#include <charconv>
#include <optional>
#include <string>

namespace qy {

namespace {

// 결합력(binding power). 클수록 먼저 묶인다.
constexpr int kAdditiveBp = 10;        // + -
constexpr int kMultiplicativeBp = 20;  // * / %
constexpr int kPrefixBp = 30;          // 단항 -
constexpr int kCallBp = 40;            // f(...)

struct InfixInfo {
    BinaryOp op;
    int left_bp;
    int right_bp;  // 왼쪽 결합이므로 left_bp + 1
};

std::optional<InfixInfo> infix_info(TokenKind kind) {
    switch (kind) {
        case TokenKind::Plus: return InfixInfo{BinaryOp::Add, kAdditiveBp, kAdditiveBp + 1};
        case TokenKind::Minus: return InfixInfo{BinaryOp::Sub, kAdditiveBp, kAdditiveBp + 1};
        case TokenKind::Star: return InfixInfo{BinaryOp::Mul, kMultiplicativeBp, kMultiplicativeBp + 1};
        case TokenKind::Slash: return InfixInfo{BinaryOp::Div, kMultiplicativeBp, kMultiplicativeBp + 1};
        case TokenKind::Percent: return InfixInfo{BinaryOp::Mod, kMultiplicativeBp, kMultiplicativeBp + 1};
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

    const Token& peek() const { return toks_[pos_]; }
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
    void sync_to_next_stmt() {
        while (!check(TokenKind::Eof) && !check(TokenKind::RBrace)) {
            if (advance().kind == TokenKind::Newline) return;
        }
    }

    // 선언 에러 복구: 다음 'fn'까지 건너뛴다.
    void sync_to_next_fn() {
        while (!check(TokenKind::Eof) && !check(TokenKind::KwFn)) advance();
    }

    FnDecl parse_fn() {
        if (!check(TokenKind::KwFn)) {
            fail(peek(), "최상위에는 함수 선언만 올 수 있습니다 (현재: " + describe(peek()) + ")");
        }
        advance();
        const Token& name = expect(TokenKind::Ident, "함수 이름");
        expect(TokenKind::LParen, "'('");
        if (!check(TokenKind::RParen)) fail(peek(), "아직 함수 매개변수는 지원하지 않습니다");
        advance();
        expect(TokenKind::LBrace, "'{'");

        FnDecl fn{std::string(name.text), name.span, {}};
        skip_newlines();
        while (!check(TokenKind::RBrace) && !check(TokenKind::Eof)) {
            try {
                fn.body.push_back(parse_stmt());
            } catch (const Bail&) {
                sync_to_next_stmt();
            }
            skip_newlines();
        }
        expect(TokenKind::RBrace, "'}'");
        return fn;
    }

    Stmt parse_stmt() {
        ExprPtr expr = parse_expr(0);
        Span span = expr->span;
        if (!match(TokenKind::Newline) && !check(TokenKind::RBrace) && !check(TokenKind::Eof)) {
            fail(peek(), "문장 뒤에 줄바꿈 필요 (현재: " + describe(peek()) + ")");
        }
        return Stmt{span, ExprStmt{std::move(expr)}};
    }

    ExprPtr parse_expr(int min_bp) {
        ExprPtr lhs = parse_prefix();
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
                continue;
            }

            auto info = infix_info(tok.kind);
            if (!info || info->left_bp < min_bp) break;
            Span op_span = tok.span;
            advance();
            ExprPtr rhs = parse_expr(info->right_bp);
            Span span{lhs->span.start, rhs->span.end};
            lhs = make_expr(span, BinaryExpr{info->op, std::move(lhs), std::move(rhs), op_span});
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
            case TokenKind::Minus: {
                advance();
                ExprPtr operand = parse_expr(kPrefixBp);
                Span span{tok.span.start, operand->span.end};
                return make_expr(span, UnaryExpr{UnaryOp::Neg, std::move(operand)});
            }
            default:
                fail(tok, "식 필요 (현재: " + describe(tok) + ")");
        }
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
