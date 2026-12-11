#include "lexer.hpp"

#include <algorithm>
#include <string>

namespace qy {

std::string describe(TokenKind kind) {
    switch (kind) {
        case TokenKind::Eof: return "파일 끝";
        case TokenKind::Error: return "알 수 없는 문자";
        case TokenKind::Newline: return "줄바꿈";
        case TokenKind::Int: return "정수";
        case TokenKind::Ident: return "이름";
        case TokenKind::KwFn: return "'fn'";
        case TokenKind::LParen: return "'('";
        case TokenKind::RParen: return "')'";
        case TokenKind::LBrace: return "'{'";
        case TokenKind::RBrace: return "'}'";
        case TokenKind::Comma: return "','";
        case TokenKind::Plus: return "'+'";
        case TokenKind::Minus: return "'-'";
        case TokenKind::Star: return "'*'";
        case TokenKind::Slash: return "'/'";
        case TokenKind::Percent: return "'%'";
    }
    return "?";
}

std::string describe(const Token& tok) {
    if (tok.kind == TokenKind::Int || tok.kind == TokenKind::Ident) {
        return describe(tok.kind) + " '" + std::string(tok.text) + "'";
    }
    return describe(tok.kind);
}

namespace {

bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool is_ident_start(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
bool is_ident_char(char c) { return is_ident_start(c) || is_digit(c); }

// s[i]에서 공백, 주석, 알려진 토큰이 시작하는가
bool is_known_start(std::string_view s, size_t i) {
    char c = s[i];
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') return true;
    if (is_digit(c) || is_ident_start(c)) return true;
    switch (c) {
        case '(': case ')': case '{': case '}': case ',':
        case '+': case '-': case '*': case '/': case '%':
            return true;
        default:
            return false;
    }
}

bool ends_statement(TokenKind k) {
    return k == TokenKind::Int || k == TokenKind::Ident || k == TokenKind::RParen ||
           k == TokenKind::RBrace;
}

}  // namespace

std::vector<Token> lex(const SourceFile& src, Diagnostics& diag) {
    std::string_view s = src.text();
    std::vector<Token> out;
    std::vector<char> nesting;  // 열린 괄호 종류: '(' 또는 '{'
    size_t i = 0;

    auto push = [&](TokenKind kind, size_t start, size_t end) {
        out.push_back({kind, Span{static_cast<uint32_t>(start), static_cast<uint32_t>(end)},
                       s.substr(start, end - start)});
    };

    while (i < s.size()) {
        char c = s[i];

        if (c == '\n') {
            bool in_parens = !nesting.empty() && nesting.back() == '(';
            if (!in_parens && !out.empty() && ends_statement(out.back().kind)) {
                push(TokenKind::Newline, i, i + 1);
            }
            ++i;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r') {
            ++i;
            continue;
        }
        if (c == '/' && i + 1 < s.size() && s[i + 1] == '/') {
            while (i < s.size() && s[i] != '\n') ++i;
            continue;
        }

        size_t start = i;
        if (is_digit(c)) {
            while (i < s.size() && is_digit(s[i])) ++i;
            push(TokenKind::Int, start, i);
            continue;
        }
        if (is_ident_start(c)) {
            while (i < s.size() && is_ident_char(s[i])) ++i;
            std::string_view word = s.substr(start, i - start);
            push(word == "fn" ? TokenKind::KwFn : TokenKind::Ident, start, i);
            continue;
        }

        TokenKind kind;
        switch (c) {
            case '(':
                kind = TokenKind::LParen;
                nesting.push_back('(');
                break;
            case ')':
                kind = TokenKind::RParen;
                if (!nesting.empty() && nesting.back() == '(') nesting.pop_back();
                break;
            case '{':
                kind = TokenKind::LBrace;
                nesting.push_back('{');
                break;
            case '}':
                kind = TokenKind::RBrace;
                if (!nesting.empty() && nesting.back() == '{') nesting.pop_back();
                break;
            case ',': kind = TokenKind::Comma; break;
            case '+': kind = TokenKind::Plus; break;
            case '-': kind = TokenKind::Minus; break;
            case '*': kind = TokenKind::Star; break;
            case '/': kind = TokenKind::Slash; break;
            case '%': kind = TokenKind::Percent; break;
            default: {
                // 붙어 있는 알 수 없는 문자들은 에러 하나로 묶는다 (예: "안녕")
                size_t end = i;
                while (end < s.size() && !is_known_start(s, end)) {
                    end = std::min(s.size(), end + utf8_char_len(static_cast<unsigned char>(s[end])));
                }
                std::string msg = "알 수 없는 문자 '" + std::string(s.substr(start, end - start)) + "'";
                diag.error(Span{static_cast<uint32_t>(start), static_cast<uint32_t>(end)}, msg);
                push(TokenKind::Error, start, end);
                i = end;
                continue;
            }
        }
        ++i;
        push(kind, start, i);
    }

    push(TokenKind::Eof, s.size(), s.size());
    return out;
}

}  // namespace qy
