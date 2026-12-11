// qylang 컴파일러 드라이버.
// 0단계: 명령줄 인자만 해석한다. 실제 컴파일은 1단계에서 구현한다.

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#ifndef QY_VERSION
#define QY_VERSION  "x.x.x"
#endif

namespace {

void print_usage() {
    std::fprintf(stderr,
                 "사용법:\n"
                 "  qylang build <파일.qy> [-o <출력 파일>] [--emit-c]\n"
                 "  qylang --version\n");
}

struct BuildOptions {
    std::string input;
    std::string output = "a.out";
    bool emit_c = false;  // 실행 파일 대신 생성한 C 코드를 출력한다
};

int run_build(const BuildOptions& opts) {
    std::fprintf(stderr, "qylang: '%s' 컴파일은 아직 구현되지 않았습니다 (1단계 작업).\n",
                 opts.input.c_str());
    return 1;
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

    BuildOptions opts;
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "-o") {
            if (i + 1 >= args.size()) {
                std::fprintf(stderr, "qylang: -o 뒤에 출력 파일 이름이 필요합니다\n");
                return 2;
            }
            opts.output = args[++i];
        } else if (args[i] == "--emit-c") {
            opts.emit_c = true;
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

    return run_build(opts);
}
