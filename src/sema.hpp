// 의미 분석: 이름 해석과 타입 검사.
#pragma once

#include "ast.hpp"
#include "diagnostic.hpp"

namespace qy {

// 의미 분석: "sema가 채움" 필드를 채우고 규칙 위반을 diag에 보고한다 (docs/internals/pipeline.md#의미-분석).
// require_main이 false면 main 함수가 없어도 에러로 보지 않는다. 에디터가 main이 없는 모듈 파일만
// 검사할 때 쓴다 (docs/internals/lsp.md). 이때는 IR로 바꿀 수 없다.
void analyze(Program& program, Diagnostics& diag, bool require_main = true);

}  // namespace qy
