// 컴파일 전체 흐름:
//   읽기 → lexer → 파서 → 의미 분석 → IR 변환 → C 코드 생성 → C 컴파일러 호출
#pragma once

#include <string>

namespace qy {

struct BuildOptions {
    std::string input;
    std::string output = "a.out";
    bool output_given = false;  // -o를 직접 줬는지
    bool emit_c = false;        // 실행 파일 대신 생성한 C 코드를 출력한다
    bool emit_ir = false;       // 실행 파일 대신 IR을 출력한다
    bool debug = false;         // -g: 디버그 정보를 넣고 최적화하지 않는다
    bool llvm = false;          // --backend=llvm: C 대신 LLVM으로 코드를 만든다
    bool emit_llvm = false;     // 실행 파일 대신 LLVM IR을 출력한다 (--backend=llvm일 때)
};

// LLVM 백엔드를 넣고 빌드했는가
bool have_llvm();

// 성공하면 0, 실패하면 1. C 컴파일러 선택 (docs/internals/pipeline.md#드라이버)
int run_build(const BuildOptions& opts);

}  // namespace qy
