// 토큰을 AST로 바꾼다.
#pragma once

#include <vector>

#include "ast.hpp"
#include "diagnostic.hpp"
#include "token.hpp"

namespace qy {

// 파일 하나(모듈 module)를 파싱해 선언을 program에 더한다. program.modules[module]의 import 목록도 채운다.
// 문법 에러는 diag에 보고한다. 에러가 난 문장은 건너뛰고 다음 문장부터 계속 파싱한다.
// 에러가 있으면 Program은 불완전하므로 쓰지 않는다.
void parse_module(const std::vector<Token>& tokens, const SourceFile& src, Diagnostics& diag, Program& program,
                  int module);

}  // namespace qy
