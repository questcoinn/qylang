// 의미 분석: 이름 해석과 타입 검사.
#pragma once

#include "ast.hpp"
#include "diagnostic.hpp"

namespace qy {

// 의미 분석: "sema가 채움" 필드를 채우고 규칙 위반을 diag에 보고한다 (docs/internals/pipeline.md#의미-분석).
void analyze(Program& program, Diagnostics& diag);

}  // namespace qy
