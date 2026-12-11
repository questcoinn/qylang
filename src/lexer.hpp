// 소스를 토큰으로 나눈다.
#pragma once

#include <vector>

#include "diagnostic.hpp"
#include "token.hpp"

namespace qy {

// 줄바꿈 규칙 (Go의 자동 세미콜론과 비슷하다):
//   줄바꿈 바로 앞 토큰이 문장을 끝낼 수 있는 토큰(정수, 이름, ')', '}')이고
//   소괄호 안이 아니면 Newline 토큰을 만든다. 그 밖의 줄바꿈은 무시한다.
//   그래서 `1 +` 처럼 연산자로 끝난 줄이나 괄호 안의 줄바꿈은 다음 줄로 이어진다.
//
// 알 수 없는 문자는 에러를 보고하고 Error 토큰으로 남긴다. 마지막 토큰은 항상 Eof다.
std::vector<Token> lex(const SourceFile& src, Diagnostics& diag);

}  // namespace qy
