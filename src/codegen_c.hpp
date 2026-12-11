// IR을 C 코드로 바꾼다.
#pragma once

#include <string>

#include "ir.hpp"

namespace qy {

std::string generate_c(const ir::Program& program);

}  // namespace qy
