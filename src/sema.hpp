// 의미 분석: 이름 해석과 타입 검사.
#pragma once

#include "ast.hpp"
#include "diagnostic.hpp"

namespace qy {

// AST에서 "sema가 채움" 표시가 있는 필드를 채우고, 규칙 위반을 diag에 보고한다.
//
// 하는 일:
//   - 함수 시그니처를 먼저 모은다. 그래서 함수를 선언 순서와 상관없이 부를 수 있다.
//   - 변수 이름을 지역 변수 번호로 해석한다. 같은 블록 안에서 다시 선언하면 에러,
//     안쪽 블록에서 바깥 변수와 같은 이름을 쓰면 바깥 변수를 가린다.
//   - 모든 식의 타입을 계산하고 검사한다.
//   - break/continue 위치, return 값, 함수 끝의 값, main 시그니처를 검사한다.
//
// 에러가 있으면 AST의 일부 정보가 불완전하므로 lowering으로 넘기지 않는다.
void analyze(Program& program, Diagnostics& diag);

}  // namespace qy
