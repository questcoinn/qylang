#include "driver.hpp"

#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <algorithm>
#include <vector>

#include "codegen_c.hpp"
#include "diagnostic.hpp"
#include "ir.hpp"
#include "lexer.hpp"
#include "lower.hpp"
#include "parser.hpp"
#include "sema.hpp"
#include "source.hpp"

extern char** environ;

namespace qy {

namespace {

namespace fs = std::filesystem;

std::optional<std::string> read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool write_file(const std::string& path, const std::string& content) {
    std::ofstream out(path, std::ios::binary);
    out << content;
    return static_cast<bool>(out);
}

// 프로그램을 실행하고 끝날 때까지 기다린다.
// 실행 자체를 못 하면 errno 값을, 실행했으면 0을 돌려주고 종료 코드를 exit_code에 담는다.
int spawn_and_wait(const std::vector<std::string>& args, int& exit_code) {
    std::vector<char*> argv;
    for (const std::string& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);

    pid_t pid;
    int rc = posix_spawnp(&pid, argv[0], nullptr, nullptr, argv.data(), environ);
    if (rc != 0) return rc;

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return errno;
    }
    exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    return 0;
}

// Boehm GC는 정적 라이브러리가 있으면 그것을 링크한다.
// 만든 실행 파일이 GC 패키지 설치(Homebrew, libgc-dev 등)에 의존하지 않게 하기 위해서다.
// Linux에서 정적 libgc.a는 pthread를 쓰므로 -lpthread를 함께 넘긴다
// (glibc 2.34 이전에는 pthread가 libc와 분리되어 있다).
std::vector<std::string> gc_link_args() {
    std::vector<std::string> args;
    fs::path static_lib = fs::path(QY_GC_LIB_DIR) / "libgc.a";
    if (fs::exists(static_lib)) {
        args.push_back(static_lib.string());
    } else {
        args.push_back(std::string("-L") + QY_GC_LIB_DIR);
        args.push_back("-lgc");
    }
#ifdef __linux__
    args.push_back("-lpthread");
#endif
    return args;
}

int compile_c(const std::string& c_code, const std::string& output) {
    std::string c_path = (fs::temp_directory_path() / "qylang-XXXXXX.c").string();
    int fd = mkstemps(c_path.data(), 2);
    if (fd < 0) {
        std::fprintf(stderr, "qylang: 임시 파일을 만들 수 없습니다: %s\n", std::strerror(errno));
        return 1;
    }
    close(fd);
    if (!write_file(c_path, c_code)) {
        std::fprintf(stderr, "qylang: 임시 파일에 쓸 수 없습니다: %s\n", c_path.c_str());
        return 1;
    }

    const char* env_cc = std::getenv("QY_CC");
    std::string cc = (env_cc && *env_cc) ? env_cc : "cc";
    std::string runtime_dir = QY_RUNTIME_DIR;

    std::vector<std::string> args = {
        cc,
        "-std=c11",
        "-O2",
        "-I" + runtime_dir,
        std::string("-I") + QY_GC_INCLUDE_DIR,
        c_path,
        runtime_dir + "/qy_runtime.c",
    };
    for (std::string& a : gc_link_args()) args.push_back(std::move(a));
    args.push_back("-o");
    args.push_back(output);

    int exit_code = 0;
    int err = spawn_and_wait(args, exit_code);
    if (err != 0) {
        std::fprintf(stderr, "qylang: C 컴파일러 '%s'를 실행하지 못했습니다: %s\n", cc.c_str(),
                     std::strerror(err));
        std::fprintf(stderr, "        환경 변수 QY_CC로 C 컴파일러 경로를 지정할 수 있습니다.\n");
        fs::remove(c_path);
        return 1;
    }
    if (exit_code != 0) {
        std::fprintf(stderr, "qylang: C 컴파일러가 실패했습니다 (종료 코드 %d).\n", exit_code);
        std::fprintf(stderr, "        생성된 C 파일을 남겨 둡니다: %s\n", c_path.c_str());
        return 1;
    }
    fs::remove(c_path);
    return 0;
}

// 표준 라이브러리 폴더. 환경 변수 QY_STD로 바꿀 수 있다
std::string std_dir() {
    const char* env = std::getenv("QY_STD");
    return (env && *env) ? env : QY_STD_DIR;
}

// 모듈 파일을 찾아 읽고 파싱한다. import를 따라가며 필요한 모듈을 모두 읽는다.
//   import geometry.point → (처음 컴파일한 파일의 폴더)/geometry/point.qy
//   import std.map        → (표준 라이브러리 폴더)/map.qy
// 모든 모듈은 prelude(std/prelude.qy)를 가져오기 없이 쓴다.
class ModuleLoader {
public:
    ModuleLoader(SourceMap& sources, Diagnostics& diag, Program& program)
        : sources_(sources), diag_(diag), prog_(program) {}

    bool load_program(const std::string& entry_path, const std::string& entry_text) {
        root_ = fs::path(entry_path).parent_path();
        int main_module = add_module("main", entry_path, entry_text, false);
        std::string prelude_path = (fs::path(std_dir()) / "prelude.qy").string();
        std::optional<std::string> prelude = read_file(prelude_path);
        if (!prelude) {
            std::fprintf(stderr, "qylang: 표준 라이브러리를 찾을 수 없습니다: %s\n", prelude_path.c_str());
            return false;
        }
        int prelude_module = add_module("std.prelude", "std/prelude.qy", *prelude, true);
        prog_.modules[prelude_module].is_prelude = true;
        resolve_imports(prelude_module);
        resolve_imports(main_module);
        return true;
    }

private:
    int add_module(const std::string& module_path, const std::string& display_path, const std::string& text,
                   bool is_std) {
        int id = static_cast<int>(prog_.modules.size());
        Module m;
        m.path = module_path;
        m.name = module_path.substr(module_path.rfind('.') + 1);
        m.is_std = is_std;
        prog_.modules.push_back(std::move(m));
        by_path_[module_path] = id;
        const SourceFile& src = sources_.add(display_path, text);
        std::vector<Token> tokens = lex(src, diag_);
        parse_module(tokens, src, diag_, prog_, id);
        return id;
    }

    // module이 가져오는 모듈을 모두 읽는다. 순환은 에러다.
    void resolve_imports(int module) {
        visiting_.push_back(module);
        for (size_t i = 0; i < prog_.modules[module].imports.size(); ++i) {
            ImportDecl imp = prog_.modules[module].imports[i];
            std::string path;
            for (size_t k = 0; k < imp.path.size(); ++k) path += (k ? "." : "") + imp.path[k];

            if (auto it = by_path_.find(path); it != by_path_.end()) {
                auto cycle = std::find(visiting_.begin(), visiting_.end(), it->second);
                if (cycle != visiting_.end()) {
                    std::string chain;
                    for (auto c = cycle; c != visiting_.end(); ++c) chain += prog_.modules[*c].path + " → ";
                    diag_.error(imp.span, "모듈을 서로 가져오는 순환이 있습니다 (" + chain + path + ")");
                }
                prog_.modules[module].imports[i].module = it->second;
                continue;
            }

            bool is_std = imp.path[0] == "std";
            if (is_std && imp.path.size() == 1) {
                diag_.error(imp.span, "표준 라이브러리 모듈 이름이 필요합니다 (예: import std.fs)");
                continue;
            }
            fs::path file = is_std ? fs::path(std_dir()) : root_;
            for (size_t k = is_std ? 1 : 0; k < imp.path.size(); ++k) file /= imp.path[k];
            file += ".qy";
            std::optional<std::string> text = read_file(file.string());
            if (!text) {
                diag_.error(imp.span, "모듈을 찾을 수 없습니다: '" + path + "' (찾아본 파일: " +
                                          (is_std ? "std/" + file.filename().string() : file.string()) + ")");
                continue;
            }
            std::string display = is_std ? "std/" + file.filename().string() : file.string();
            int id = add_module(path, display, *text, is_std);
            prog_.modules[module].imports[i].module = id;
            resolve_imports(id);
        }
        visiting_.pop_back();
    }

    SourceMap& sources_;
    Diagnostics& diag_;
    Program& prog_;
    fs::path root_;
    std::map<std::string, int> by_path_;
    std::vector<int> visiting_;
};

// --emit-c, --emit-ir 결과를 -o 파일이나 표준 출력에 쓴다
int emit_text(const std::string& text, const BuildOptions& opts) {
    if (!opts.output_given) {
        std::fwrite(text.data(), 1, text.size(), stdout);
        return 0;
    }
    if (!write_file(opts.output, text)) {
        std::fprintf(stderr, "qylang: 파일에 쓸 수 없습니다: %s\n", opts.output.c_str());
        return 1;
    }
    return 0;
}

}  // namespace

int run_build(const BuildOptions& opts) {
    std::optional<std::string> text = read_file(opts.input);
    if (!text) {
        std::fprintf(stderr, "qylang: 파일을 열 수 없습니다: %s\n", opts.input.c_str());
        return 1;
    }

    SourceMap sources;
    Diagnostics diag(sources);
    Program program;
    if (!ModuleLoader(sources, diag, program).load_program(opts.input, *text)) return 1;
    // 문법 에러가 있으면 AST가 불완전하므로 의미 분석을 하지 않는다
    if (!diag.has_errors()) analyze(program, diag);

    diag.flush();
    if (diag.has_errors()) {
        std::fprintf(stderr, "에러 %zu개로 컴파일을 중단했습니다.\n", diag.error_count());
        return 1;
    }
    if (diag.warning_count() > 0) std::fprintf(stderr, "경고 %zu개\n", diag.warning_count());

    ir::Program ir_program = lower(program, sources);
    if (opts.emit_ir) return emit_text(ir::to_string(ir_program), opts);

    std::string c_code = generate_c(ir_program);
    if (opts.emit_c) return emit_text(c_code, opts);

    return compile_c(c_code, opts.output);
}

}  // namespace qy
