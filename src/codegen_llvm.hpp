// IR → LLVM IR → 오브젝트 파일 (docs/internals/llvm.md). LLVM을 찾았을 때만 빌드한다 (QY_HAVE_LLVM)
#pragma once

#include <string>

#include "ir.hpp"

namespace qy {

struct LlvmOptions {
    std::string output;      // 오브젝트 파일 경로. emit_ir이면 LLVM IR 텍스트를 쓸 경로 ("-"면 표준 출력)
    bool emit_ir = false;    // 오브젝트 대신 LLVM IR 텍스트를 쓴다
    bool optimize = true;    // LLVM의 O2 최적화를 돌린다
    bool debug = false;      // 디버그 정보(DWARF)를 넣는다
};

// 성공하면 빈 문자열, 실패하면 에러 메시지를 돌려준다
std::string generate_llvm(const ir::Program& program, const LlvmOptions& opts);

}  // namespace qy
