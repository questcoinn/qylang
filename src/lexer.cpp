#include "lexer.hpp"

#include <algorithm>
#include <string>

namespace qy {

std::string describe(TokenKind kind) {
    switch (kind) {
        case TokenKind::Eof: return "end of file";
        case TokenKind::Error: return "unknown character";
        case TokenKind::Newline: return "newline";
        case TokenKind::Int: return "integer";
        case TokenKind::Float: return "float";
        case TokenKind::Str: return "string";
        case TokenKind::Ident: return "identifier";
        case TokenKind::KwFn: return "'fn'";
        case TokenKind::KwLet: return "'let'";
        case TokenKind::KwMut: return "'mut'";
        case TokenKind::KwIf: return "'if'";
        case TokenKind::KwElse: return "'else'";
        case TokenKind::KwWhile: return "'while'";
        case TokenKind::KwBreak: return "'break'";
        case TokenKind::KwContinue: return "'continue'";
        case TokenKind::KwReturn: return "'return'";
        case TokenKind::KwTrue: return "'true'";
        case TokenKind::KwFalse: return "'false'";
        case TokenKind::KwStruct: return "'struct'";
        case TokenKind::KwImpl: return "'impl'";
        case TokenKind::KwSelf: return "'self'";
        case TokenKind::KwFor: return "'for'";
        case TokenKind::KwIn: return "'in'";
        case TokenKind::KwEnum: return "'enum'";
        case TokenKind::KwMatch: return "'match'";
        case TokenKind::KwTrait: return "'trait'";
        case TokenKind::KwImport: return "'import'";
        case TokenKind::KwExport: return "'export'";
        case TokenKind::Pipe: return "'|'";
        case TokenKind::Question: return "'?'";
        case TokenKind::LParen: return "'('";
        case TokenKind::RParen: return "')'";
        case TokenKind::LBrace: return "'{'";
        case TokenKind::RBrace: return "'}'";
        case TokenKind::LBracket: return "'['";
        case TokenKind::RBracket: return "']'";
        case TokenKind::Dot: return "'.'";
        case TokenKind::DotDot: return "'..'";
        case TokenKind::Semicolon: return "';'";
        case TokenKind::Comma: return "','";
        case TokenKind::Colon: return "':'";
        case TokenKind::FatArrow: return "'=>'";
        case TokenKind::Arrow: return "'->'";
        case TokenKind::Plus: return "'+'";
        case TokenKind::Minus: return "'-'";
        case TokenKind::Star: return "'*'";
        case TokenKind::Slash: return "'/'";
        case TokenKind::Percent: return "'%'";
        case TokenKind::Bang: return "'!'";
        case TokenKind::AndAnd: return "'&&'";
        case TokenKind::OrOr: return "'||'";
        case TokenKind::EqEq: return "'=='";
        case TokenKind::BangEq: return "'!='";
        case TokenKind::Lt: return "'<'";
        case TokenKind::LtEq: return "'<='";
        case TokenKind::Gt: return "'>'";
        case TokenKind::GtEq: return "'>='";
        case TokenKind::Eq: return "'='";
        case TokenKind::PlusEq: return "'+='";
        case TokenKind::MinusEq: return "'-='";
        case TokenKind::StarEq: return "'*='";
        case TokenKind::SlashEq: return "'/='";
        case TokenKind::PercentEq: return "'%='";
    }
    return "?";
}

std::string describe(const Token& tok) {
    if (tok.kind == TokenKind::Int || tok.kind == TokenKind::Float || tok.kind == TokenKind::Ident) {
        return describe(tok.kind) + " '" + std::string(tok.text) + "'";
    }
    if (tok.kind == TokenKind::Str) return "string " + std::string(tok.text);
    return describe(tok.kind);
}

std::string decode_string_literal(std::string_view text) {
    std::string out;
    // 앞뒤 따옴표를 뺀다
    for (size_t i = 1; i + 1 < text.size(); ++i) {
        char c = text[i];
        if (c != '\\') {
            out.push_back(c);
            continue;
        }
        char e = text[++i];
        switch (e) {
            case 'n': out.push_back('\n'); break;
            case 't': out.push_back('\t'); break;
            case 'r': out.push_back('\r'); break;
            default: out.push_back(e); break;  // \\ \"
        }
    }
    return out;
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
        case '(': case ')': case '{': case '}': case '[': case ']': case ',': case ':': case ';': case '.':
        case '"':
        case '+': case '-': case '*': case '/': case '%': case '!': case '=':
        case '<': case '>':
            return true;
        case '|': case '?':
            return true;
        case '&':
            return i + 1 < s.size() && s[i + 1] == c;
        default:
            return false;
    }
}

bool ends_statement(TokenKind k) {
    switch (k) {
        case TokenKind::Int:
        case TokenKind::Float:
        case TokenKind::Str:
        case TokenKind::Ident:
        case TokenKind::KwTrue:
        case TokenKind::KwFalse:
        case TokenKind::KwSelf:
        case TokenKind::KwReturn:
        case TokenKind::KwBreak:
        case TokenKind::KwContinue:
        case TokenKind::RParen:
        case TokenKind::RBrace:
        case TokenKind::RBracket:
        case TokenKind::Question:
            return true;
        default:
            return false;
    }
}

const std::pair<std::string_view, TokenKind> kKeywords[] = {
    {"fn", TokenKind::KwFn},       {"let", TokenKind::KwLet},
    {"mut", TokenKind::KwMut},     {"if", TokenKind::KwIf},
    {"else", TokenKind::KwElse},   {"while", TokenKind::KwWhile},
    {"break", TokenKind::KwBreak}, {"continue", TokenKind::KwContinue},
    {"return", TokenKind::KwReturn}, {"true", TokenKind::KwTrue},
    {"false", TokenKind::KwFalse},   {"struct", TokenKind::KwStruct},
    {"impl", TokenKind::KwImpl},     {"self", TokenKind::KwSelf},
    {"for", TokenKind::KwFor},       {"in", TokenKind::KwIn},
    {"enum", TokenKind::KwEnum},     {"match", TokenKind::KwMatch},
    {"trait", TokenKind::KwTrait},   {"import", TokenKind::KwImport},
    {"export", TokenKind::KwExport},
};

TokenKind keyword_or_ident(std::string_view word) {
    for (const auto& [kw, kind] : kKeywords) {
        if (word == kw) return kind;
    }
    return TokenKind::Ident;
}

class Lexer {
public:
    Lexer(const SourceFile& src, Diagnostics& diag) : s_(src.text()), base_(src.base()), diag_(diag) {}

    std::vector<Token> run() {
        while (i_ < s_.size()) step();
        push(TokenKind::Eof, s_.size(), s_.size());
        return std::move(out_);
    }

private:
    void push(TokenKind kind, size_t start, size_t end) {
        out_.push_back({kind, span(start, end), s_.substr(start, end - start)});
    }

    Span span(size_t start, size_t end) const {
        return Span{base_ + static_cast<uint32_t>(start), base_ + static_cast<uint32_t>(end)};
    }

    bool next_is(char c) const { return i_ + 1 < s_.size() && s_[i_ + 1] == c; }

    void step() {
        char c = s_[i_];

        if (c == '\n') {
            // ( ) 와 [ ] 안의 줄바꿈은 문장을 끝내지 않는다
            bool in_parens = !nesting_.empty() && nesting_.back() == '(';
            if (!in_parens && !out_.empty() && ends_statement(out_.back().kind)) {
                push(TokenKind::Newline, i_, i_ + 1);
            }
            ++i_;
            return;
        }
        if (c == ' ' || c == '\t' || c == '\r') {
            ++i_;
            return;
        }
        if (c == '/' && next_is('/')) {
            while (i_ < s_.size() && s_[i_] != '\n') ++i_;
            return;
        }

        size_t start = i_;
        if (is_digit(c)) {
            while (i_ < s_.size() && is_digit(s_[i_])) ++i_;
            // 1.5는 실수다. 1..5(범위)나 1.to_str()(메서드)은 점 뒤가 숫자가 아니므로 정수로 남는다
            if (i_ + 1 < s_.size() && s_[i_] == '.' && is_digit(s_[i_ + 1])) {
                ++i_;
                while (i_ < s_.size() && is_digit(s_[i_])) ++i_;
                push(TokenKind::Float, start, i_);
                return;
            }
            push(TokenKind::Int, start, i_);
            return;
        }
        if (is_ident_start(c)) {
            while (i_ < s_.size() && is_ident_char(s_[i_])) ++i_;
            push(keyword_or_ident(s_.substr(start, i_ - start)), start, i_);
            return;
        }
        if (c == '"') {
            lex_string();
            return;
        }

        // 두 글자 연산자를 먼저 본다
        auto two = [&](char second, TokenKind kind) {
            if (!next_is(second)) return false;
            i_ += 2;
            push(kind, start, i_);
            return true;
        };
        switch (c) {
            case '-': if (two('>', TokenKind::Arrow) || two('=', TokenKind::MinusEq)) return; break;
            case '+': if (two('=', TokenKind::PlusEq)) return; break;
            case '*': if (two('=', TokenKind::StarEq)) return; break;
            case '/': if (two('=', TokenKind::SlashEq)) return; break;
            case '%': if (two('=', TokenKind::PercentEq)) return; break;
            case '=': if (two('=', TokenKind::EqEq) || two('>', TokenKind::FatArrow)) return; break;
            case '!': if (two('=', TokenKind::BangEq)) return; break;
            case '<': if (two('=', TokenKind::LtEq)) return; break;
            case '>': if (two('=', TokenKind::GtEq)) return; break;
            case '&': if (two('&', TokenKind::AndAnd)) return; break;
            case '|': if (two('|', TokenKind::OrOr)) return; break;
            case '.': if (two('.', TokenKind::DotDot)) return; break;
            default: break;
        }

        TokenKind kind;
        switch (c) {
            case '(':
                kind = TokenKind::LParen;
                nesting_.push_back('(');
                break;
            case ')':
                kind = TokenKind::RParen;
                if (!nesting_.empty() && nesting_.back() == '(') nesting_.pop_back();
                break;
            case '{':
                kind = TokenKind::LBrace;
                nesting_.push_back('{');
                break;
            case '}':
                kind = TokenKind::RBrace;
                if (!nesting_.empty() && nesting_.back() == '{') nesting_.pop_back();
                break;
            case '[':
                kind = TokenKind::LBracket;
                nesting_.push_back('(');  // 줄바꿈 처리는 ( 와 같다
                break;
            case ']':
                kind = TokenKind::RBracket;
                if (!nesting_.empty() && nesting_.back() == '(') nesting_.pop_back();
                break;
            case '.': kind = TokenKind::Dot; break;
            case ';': kind = TokenKind::Semicolon; break;
            case ',': kind = TokenKind::Comma; break;
            case ':': kind = TokenKind::Colon; break;
            case '+': kind = TokenKind::Plus; break;
            case '-': kind = TokenKind::Minus; break;
            case '*': kind = TokenKind::Star; break;
            case '/': kind = TokenKind::Slash; break;
            case '%': kind = TokenKind::Percent; break;
            case '!': kind = TokenKind::Bang; break;
            case '=': kind = TokenKind::Eq; break;
            case '<': kind = TokenKind::Lt; break;
            case '>': kind = TokenKind::Gt; break;
            case '|': kind = TokenKind::Pipe; break;
            case '?': kind = TokenKind::Question; break;
            default:
                lex_unknown();
                return;
        }
        ++i_;
        push(kind, start, i_);
    }

    void lex_string() {
        size_t start = i_;
        ++i_;  // 여는 따옴표
        bool ok = true;
        while (i_ < s_.size() && s_[i_] != '"' && s_[i_] != '\n') {
            if (s_[i_] == '\\') {
                char e = i_ + 1 < s_.size() ? s_[i_ + 1] : '\0';
                if (e == 'n' || e == 't' || e == 'r' || e == '\\' || e == '"') {
                    i_ += 2;
                    continue;
                }
                size_t len = e == '\0' || e == '\n' ? 1 : 1 + utf8_char_len(static_cast<unsigned char>(e));
                diag_.error(span(i_, i_ + len), "unsupported escape '" +
                                                    std::string(s_.substr(i_, len)) +
                                                    "' (supported: \\n \\t \\r \\\\ \\\")");
                ok = false;
                i_ += len;
                continue;
            }
            ++i_;
        }
        if (i_ >= s_.size() || s_[i_] != '"') {
            diag_.error(span(start, start + 1), "unterminated string (strings must close on the same line)");
            push(TokenKind::Error, start, i_);
            return;
        }
        ++i_;  // 닫는 따옴표
        push(ok ? TokenKind::Str : TokenKind::Error, start, i_);
    }

    // 붙어 있는 알 수 없는 문자들은 에러 하나로 묶는다
    void lex_unknown() {
        size_t start = i_;
        size_t end = i_;
        do {
            end = std::min(s_.size(), end + utf8_char_len(static_cast<unsigned char>(s_[end])));
        } while (end < s_.size() && !is_known_start(s_, end));
        diag_.error(span(start, end), "unknown character '" + std::string(s_.substr(start, end - start)) + "'");
        push(TokenKind::Error, start, end);
        i_ = end;
    }

    std::string_view s_;
    uint32_t base_;  // 이 파일의 전체 오프셋 시작
    Diagnostics& diag_;
    std::vector<Token> out_;
    std::vector<char> nesting_;  // 열린 괄호 종류: '(' 또는 '{'
    size_t i_ = 0;
};

}  // namespace

std::vector<Token> lex(const SourceFile& src, Diagnostics& diag) { return Lexer(src, diag).run(); }

std::vector<std::string_view> keyword_names() {
    std::vector<std::string_view> names;
    for (const auto& [kw, kind] : kKeywords) names.push_back(kw);
    return names;
}

}  // namespace qy
