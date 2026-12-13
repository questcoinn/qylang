// qylang 명령줄 진입점. 인자를 해석해 driver에 넘긴다.

#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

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
        "  qylang build <file.qy> [-o <output>] [-g] [--backend=llvm|c] [--emit-c | --emit-ir | --emit-llvm]\n"
        "  qylang lsp\n"
        "  qylang --version\n"
        "\n"
        "  -g               add debug info and check integer overflow; shows qylang lines and variables in a debugger (no optimization)\n"
        "  --backend=llvm   generate code with LLVM (default when built with LLVM)\n"
        "  --backend=c      generate C and compile it with a C compiler (default when built without LLVM)\n"
        "  --emit-c         print the generated C code instead of an executable (stdout without -o)\n"
        "  --emit-ir        print the intermediate representation (IR) instead of an executable (stdout without -o)\n"
        "  --emit-llvm      print LLVM IR instead of an executable (stdout without -o)\n"
        "  QY_CC            C compiler to use (default: cc)\n"
        "\n"
        "  lsp              run a language server for editors over stdin/stdout\n"
    );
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
    std::optional<bool> llvm;  // --backend로 고른 백엔드. 없으면 아래에서 정한다
    for (size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "-o") {
            if (i + 1 >= args.size()) {
                std::fprintf(stderr, "qylang: -o requires an output file name\n");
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
            std::fprintf(stderr, "qylang: only one input file can be given\n");
            return 2;
        }
    }

    if (opts.input.empty()) {
        print_usage();
        return 2;
    }
    // 기본은 LLVM이다(D7). LLVM 없이 빌드했거나 --emit-c면 C를 쓴다
    if (!llvm) llvm = opts.emit_llvm || (qy::have_llvm() && !opts.emit_c);
    opts.llvm = *llvm;
    if (opts.llvm && !qy::have_llvm()) {
        std::fprintf(stderr, "qylang: --backend=llvm is unavailable because this qylang was built without LLVM\n");
        return 2;
    }
    if (opts.emit_llvm && !opts.llvm) {
        std::fprintf(stderr, "qylang: --emit-llvm cannot be used with --backend=c\n");
        return 2;
    }
    if (opts.llvm && opts.emit_c) {
        std::fprintf(stderr, "qylang: --emit-c cannot be used with --backend=llvm\n");
        return 2;
    }

    return qy::run_build(opts);
}
