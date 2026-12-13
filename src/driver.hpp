// 컴파일 전체 흐름:
//   읽기 → lexer → 파서 → 의미 분석 → IR 변환 → C 코드 생성 → C 컴파일러 호출
#pragma once

#include <map>
#include <string>

#include "ast.hpp"
#include "diagnostic.hpp"
#include "source.hpp"

namespace qy {

struct BuildOptions {
    std::string input;
    std::string output = "a.out";
    bool output_given = false;  // -o를 직접 줬는지
    bool emit_c = false;        // 실행 파일 대신 생성한 C 코드를 출력한다
    bool emit_ir = false;       // 실행 파일 대신 IR을 출력한다
    bool debug = false;         // -g: 디버그 정보를 넣고 최적화하지 않는다
    bool llvm = false;          // LLVM으로 코드를 만든다. false면 C 백엔드 (main()이 기본값을 정한다)
    bool emit_llvm = false;     // 실행 파일 대신 LLVM IR을 출력한다
};

// LLVM 백엔드를 넣고 빌드했는가
bool have_llvm();

// 에디터에 열린 파일: 디스크 경로 → 저장하지 않은 내용
using OpenFiles = std::map<std::string, std::string>;

// 에디터(LSP)용 검사. path 파일과 그 파일이 가져오는 모듈을 읽어 의미 분석까지 하고, 결과는 program에,
// 메시지는 diag에 남긴다. open_files에 있는 파일은 디스크 대신 그 내용을 읽는다. main 함수가 없어도
// 에러로 보지 않는다. 파일이나 표준 라이브러리를 읽지 못하면 false. 이유는 error에 넣는다.
bool check_program(const std::string& path, const OpenFiles& open_files, SourceMap& sources, Diagnostics& diag,
                   Program& program, std::string& error);

// SourceMap에 넣은 파일 경로를 디스크의 경로로 바꾼다. 표준 라이브러리 모듈은 에러 메시지에서
// std/x.qy로 보이도록 줄인 경로로 넣기 때문이다.
std::string disk_path(const std::string& source_path);

// 성공하면 0, 실패하면 1. C 컴파일러 선택 (docs/internals/pipeline.md#드라이버)
int run_build(const BuildOptions& opts);

}  // namespace qy
