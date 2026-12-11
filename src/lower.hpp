// AST → IR 변환 (lowering).
#pragma once

#include "ast.hpp"
#include "ir.hpp"
#include "source.hpp"

namespace qy {

// sema가 에러 없이 끝난 Program만 넘긴다.
ir::Program lower(const Program& program, const SourceMap& sources);

}  // namespace qy
