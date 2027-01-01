// qylang 명령줄 진입점. 인자를 해석해 driver에 넘긴다.

#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

#include "driver.hpp"
#include "lsp.hpp"

#ifndef QY_VERSION
#define QY_VERSION  "x.x.x"
#endif

namespace {

void print_usage() {
    std::fprintf(
        stderr,
        "usage:\n"
        "  qylang build <file.qy> [-o <output>] [-g] [--emit-ir | --emit-llvm]\n"
        "  qylang lsp\n"
        "  qylang --version\n"
        "\n"
        "  -g               add debug info, check integer overflow and print the call stack on panic;\n"
        "                   shows qylang lines and variables in a debugger (no optimization)\n"
        "  --emit-ir        print the intermediate representation (IR) instead of an executable (stdout without -o)\n"
        "  --emit-llvm      print LLVM IR instead of an executable (stdout without -o)\n"
        "  QY_CC            C compiler that links the executable (default: cc)\n"
        "  QY_HOME          library folder with std/ and runtime/ (default: <qylang>/../lib/qylang)\n"
        "\n"
        "  lsp              run a language server for editors over stdin/stdout\n"
    );
}

}  // namespace

int main(int argc, char** argv) {
#ifdef _WIN32
    // '\n'을 "\r\n"으로 바꾸지 않게 한다. LSP의 Content-Length와 본문 길이가 어긋난다
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
    SetConsoleOutputCP(CP_UTF8);
#endif
    std::vector<std::string_view> args(argv + 1, argv + argc);

    if (args.empty()) {
        print_usage();
        return 2;
    }

    if (args[0] == "--version") {
        std::printf("qylang %s\n", QY_VERSION);
        return 0;
    }

    if (args[0] == "lsp") {
        if (args.size() > 1) {
            std::fprintf(stderr, "qylang: lsp takes no arguments\n");
            return 2;
        }
        return qy::run_lsp();
    }

    if (args[0] != "build") {
        std::fprintf(stderr, "qylang: unknown command '%.*s'\n",
                     static_cast<int>(args[0].size()), args[0].data());
        print_usage();
        return 2;
    }

    qy::BuildOptions opts;
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "-o") {
            if (i + 1 >= args.size()) {
                std::fprintf(stderr, "qylang: -o requires an output file name\n");
                return 2;
            }
            opts.output = args[++i];
            opts.output_given = true;
        } else if (args[i] == "--emit-llvm") {
            opts.emit_llvm = true;
        } else if (args[i] == "-g") {
            opts.debug = true;
        } else if (args[i] == "--emit-ir") {
            opts.emit_ir = true;
        } else if (args[i].size() > 1 && args[i][0] == '-') {
            std::fprintf(stderr, "qylang: unknown option '%.*s'\n", static_cast<int>(args[i].size()), args[i].data());
            return 2;
        } else if (opts.input.empty()) {
            opts.input = args[i];
        } else {
            std::fprintf(stderr, "qylang: only one input file can be given\n");
            return 2;
        }
    }

    if (opts.input.empty()) {
        print_usage();
        return 2;
    }
    return qy::run_build(opts);
}
