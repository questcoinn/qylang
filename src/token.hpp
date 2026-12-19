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
    Float,  // 1.5 (소수점 뒤에 숫자가 있어야 한다)
    Str,  // 따옴표를 포함한 원문. 값은 decode_string_literal()로 얻는다
    // 보간이 있는 문자열 "a{x}b{y}c"는 StrHead("a{) 식 StrMid(}b{) 식 StrTail(}c")로 나뉜다.
    // 조각마다 앞뒤 구분 글자가 하나씩이라 값은 똑같이 decode_string_literal()로 얻는다
    StrHead,
    StrMid,
    StrTail,
    Ident,

    // 키워드
    KwFn,
    KwLet,
    KwMut,
    KwIf,
    KwElse,
    KwWhile,
    KwBreak,
    KwContinue,
    KwReturn,
    KwTrue,
    KwFalse,
    KwStruct,
    KwImpl,
    KwSelf,
    KwFor,
    KwIn,
    KwEnum,
    KwMatch,
    KwTrait,
    KwImport,
    KwExport,

    // 구두점
    LParen,
    RParen,
    LBrace,
    RBrace,
    LBracket,  // [
    RBracket,  // ]
    Dot,       // .
    DotDot,    // .. (for 범위)
    Semicolon, // ; ([값; 개수] 배열 리터럴에서만 쓴다)
    Comma,
    At,  // @ (속성)
    Colon,
    FatArrow,  // => (반환 타입, match 팔)
    Pipe,      // | (match 패턴 묶기)
    Question,  // ? (Result/Option 전파)
    Arrow,     // -> (쓰지 않는다. 반환 타입에 잘못 쓰면 '=>'로 안내하려고 토큰으로 남겨 둔다)

    // 연산자
    Plus,
    Minus,
    Star,
    Slash,
    Percent,
    Bang,       // !
    AndAnd,     // &&
    OrOr,       // ||
    EqEq,       // ==
    BangEq,     // !=
    Lt,         // <
    LtEq,       // <=
    Gt,         // >
    GtEq,       // >=
    Eq,         // =
    PlusEq,     // +=
    MinusEq,    // -=
    StarEq,     // *=
    SlashEq,    // /=
    PercentEq,  // %=
};

struct Token {
    TokenKind kind;
    Span span;
    std::string_view text;  // 소스 텍스트를 가리킨다
};

// 에러 메시지용 설명. 예: "')'", "줄바꿈", "이름 'foo'"
std::string describe(const Token& tok);
std::string describe(TokenKind kind);

// 문자열 리터럴 원문("...")이나 보간 조각("...{, }...{, }...")을 실제 바이트열로 바꾼다.
// 앞뒤 한 글자씩을 떼어 낸다. 이스케이프는 lexer가 이미 검사했다.
std::string decode_string_literal(std::string_view text);

}  // namespace qy
