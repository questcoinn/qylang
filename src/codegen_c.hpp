// IR을 C 코드로 바꾼다.
#pragma once

#include <string>

#include "ir.hpp"

namespace qy {

// line_directives가 참이면 문장마다 #line을 넣어 디버거가 qylang 소스 줄을 보게 한다
std::string generate_c(const ir::Program& program, bool line_directives = false);

}  // namespace qy
