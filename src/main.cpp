// qylang 명령줄 진입점. 인자를 해석해 driver에 넘긴다.

#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "driver.hpp"

#ifndef QY_VERSION
#define QY_VERSION  "x.x.x"
#endif

namespace {

void print_usage() {
    std::fprintf(stderr,
                 "사용법:\n"
                 "  qylang build <파일.qy> [-o <출력 파일>] [-g] [--backend=llvm|c] [--emit-c | --emit-ir | --emit-llvm]\n"
                 "  qylang --version\n"
                 "\n"
                 "  -g               디버그 정보를 넣는다. 디버거에서 qylang 소스 줄을 본다 (최적화하지 않음, C 백엔드)\n"
                 "  --backend=llvm   LLVM으로 코드를 만든다 (기본값, LLVM을 넣고 빌드했을 때)\n"
                 "  --backend=c      C 코드를 만들어 C 컴파일러로 컴파일한다 (LLVM 없이 빌드했을 때의 기본값)\n"
                 "  --emit-c         실행 파일 대신 생성한 C 코드를 출력한다 (-o가 없으면 표준 출력)\n"
                 "  --emit-ir        실행 파일 대신 중간 표현(IR)을 출력한다 (-o가 없으면 표준 출력)\n"
                 "  --emit-llvm      실행 파일 대신 LLVM IR을 출력한다 (-o가 없으면 표준 출력)\n"
                 "  QY_CC            사용할 C 컴파일러 (기본값: cc)\n");
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string_view> args(argv + 1, argv + argc);

    if (args.empty()) {
        print_usage();
        return 2;
    }

    if (args[0] == "--version") {
        std::printf("qylang %s\n", QY_VERSION);
        return 0;
    }

    if (args[0] != "build") {
        std::fprintf(stderr, "qylang: 알 수 없는 명령 '%.*s'\n",
                     static_cast<int>(args[0].size()), args[0].data());
        print_usage();
        return 2;
    }

    qy::BuildOptions opts;
    std::optional<bool> llvm;  // --backend로 고른 백엔드. 없으면 아래에서 정한다
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "-o") {
            if (i + 1 >= args.size()) {
                std::fprintf(stderr, "qylang: -o 뒤에 출력 파일 이름이 필요합니다\n");
                return 2;
            }
            opts.output = args[++i];
            opts.output_given = true;
        } else if (args[i] == "--backend=c") {
            llvm = false;
        } else if (args[i] == "--backend=llvm") {
            llvm = true;
        } else if (args[i] == "--emit-llvm") {
            opts.emit_llvm = true;
        } else if (args[i] == "-g") {
            opts.debug = true;
        } else if (args[i] == "--emit-c") {
            opts.emit_c = true;
        } else if (args[i] == "--emit-ir") {
            opts.emit_ir = true;
        } else if (opts.input.empty()) {
            opts.input = args[i];
        } else {
            std::fprintf(stderr, "qylang: 입력 파일은 하나만 줄 수 있습니다\n");
            return 2;
        }
    }

    if (opts.input.empty()) {
        print_usage();
        return 2;
    }
    // 기본은 LLVM이다(D7). LLVM 없이 빌드했거나, -g·--emit-c처럼 C 백엔드만 되는 옵션이면 C를 쓴다
    if (!llvm) llvm = opts.emit_llvm || (qy::have_llvm() && !opts.debug && !opts.emit_c);
    opts.llvm = *llvm;
    if (opts.llvm && !qy::have_llvm()) {
        std::fprintf(stderr, "qylang: 이 qylang은 LLVM 없이 빌드되어 --backend=llvm을 쓸 수 없습니다\n");
        return 2;
    }
    if (opts.emit_llvm && !opts.llvm) {
        std::fprintf(stderr, "qylang: --emit-llvm은 --backend=c와 함께 쓸 수 없습니다\n");
        return 2;
    }
    if (opts.llvm && (opts.debug || opts.emit_c)) {
        std::fprintf(stderr, "qylang: --backend=llvm은 아직 -g와 --emit-c를 지원하지 않습니다\n");
        return 2;
    }

    return qy::run_build(opts);
}
