// 토큰 정의.
#pragma once

#include <string>
#include <string_view>

#include "source.hpp"

namespace qy {

enum class TokenKind {
    Eof,
    Error,    // 알 수 없는 문자. lexer가 이미 에러를 보고했으므로 파서는 다시 보고하지 않는다
    Newline,  // 문장을 끝내는 줄바꿈. 규칙은 lexer.hpp 참고
    Int,
    Ident,
    KwFn,
    LParen,
    RParen,
    LBrace,
    RBrace,
    Comma,
    Plus,
    Minus,
    Star,
    Slash,
    Percent,
};

struct Token {
    TokenKind kind;
    Span span;
    std::string_view text;  // 소스 텍스트를 가리킨다
};

// 에러 메시지용 설명. 예: "')'", "줄바꿈", "이름 'foo'"
std::string describe(const Token& tok);
std::string describe(TokenKind kind);

}  // namespace qy
