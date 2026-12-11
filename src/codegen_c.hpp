// AST를 C 코드로 바꾼다.
#pragma once

#include <string>

#include "ast.hpp"
#include "diagnostic.hpp"

namespace qy {

// 1단계에는 별도의 의미 분석 단계가 없어서, 지원하지 않는 구성(main 이외의 함수,
// print 이외의 호출, 변수 이름 등)도 여기서 검사해 diag에 보고한다.
// 에러가 있으면 돌려받은 문자열은 쓰지 않는다.
std::string generate_c(const Program& program, const SourceFile& src, Diagnostics& diag);

}  // namespace qy
