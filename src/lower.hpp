// AST → IR 변환 (lowering).
#pragma once

#include "ast.hpp"
#include "ir.hpp"
#include "source.hpp"

namespace qy {

// sema가 에러 없이 끝난 Program만 넘긴다.
// check_overflow: 정수 연산이 범위를 넘으면 패닉하게 한다 (-g 빌드)
ir::Program lower(const Program& program, const SourceMap& sources, bool check_overflow);

}  // namespace qy
