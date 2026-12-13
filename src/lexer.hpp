// 소스를 토큰으로 나눈다.
#pragma once

#include <vector>

#include "diagnostic.hpp"
#include "token.hpp"

namespace qy {

// 줄바꿈·리터럴 규칙 (docs/spec/syntax.md)
// 알 수 없는 문자는 에러를 보고하고 Error 토큰으로 남긴다. 마지막 토큰은 항상 Eof다.
std::vector<Token> lex(const SourceFile& src, Diagnostics& diag);

// 키워드 목록 (자동 완성용)
std::vector<std::string_view> keyword_names();

}  // namespace qy
