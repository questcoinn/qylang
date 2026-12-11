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
};

// 성공하면 0, 실패하면 1을 돌려준다.
//
// C 컴파일러는 환경 변수 QY_CC가 있으면 그것을, 없으면 PATH의 `cc`를 쓴다.
// QY_CC에는 실행 파일 하나만 쓴다 (인자를 붙일 수 없다).
int run_build(const BuildOptions& opts);

}  // namespace qy
