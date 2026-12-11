// 토큰을 AST로 바꾼다.
#pragma once

#include <vector>

#include "ast.hpp"
#include "diagnostic.hpp"
#include "token.hpp"

namespace qy {

// 문법 에러는 diag에 보고한다. 에러가 난 문장은 건너뛰고 다음 문장부터 계속 파싱한다.
// 에러가 있으면 돌려받은 Program은 불완전하므로 쓰지 않는다.
Program parse(const std::vector<Token>& tokens, const SourceFile& src, Diagnostics& diag);

}  // namespace qy
