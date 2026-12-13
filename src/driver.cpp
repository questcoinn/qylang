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
#ifdef QY_HAVE_LLVM
#include "codegen_llvm.hpp"
#endif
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

// 정적 libgc.a가 있으면 그것을 링크한다. Linux에서는 -lpthread도 넘긴다 (docs/internals/pipeline.md#드라이버).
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

// C 컴파일러로 inputs와 런타임을 컴파일해 실행 파일을 만든다. 실패하면 keep_on_error 파일을 남긴다
int run_cc(const std::vector<std::string>& inputs, const std::string& output, bool debug,
           const std::string& keep_on_error) {
    const char* env_cc = std::getenv("QY_CC");
    std::string cc = (env_cc && *env_cc) ? env_cc : "cc";
    std::string runtime_dir = QY_RUNTIME_DIR;

    std::vector<std::string> args = {
        cc,
        "-std=c11",
        debug ? "-O0" : "-O2",
        "-I" + runtime_dir,
        std::string("-I") + QY_GC_INCLUDE_DIR,
    };
    for (const std::string& in : inputs) args.push_back(in);
    args.push_back(runtime_dir + "/qy_runtime.c");
    if (debug) args.push_back("-g");
    for (std::string& a : gc_link_args()) args.push_back(std::move(a));
    args.push_back("-o");
    args.push_back(output);

    int exit_code = 0;
    int err = spawn_and_wait(args, exit_code);
    if (err != 0) {
        std::fprintf(stderr, "qylang: failed to run C compiler '%s': %s\n", cc.c_str(),
                     std::strerror(err));
        std::fprintf(stderr, "        set the QY_CC environment variable to choose a C compiler\n");
        return 1;
    }
    if (exit_code != 0) {
        std::fprintf(stderr, "qylang: C compiler failed (exit code %d)\n", exit_code);
        if (!keep_on_error.empty()) std::fprintf(stderr, "        generated file kept at: %s\n", keep_on_error.c_str());
        return 1;
    }
    return 0;
}

// 임시 파일 경로를 만든다. suffix는 ".c" 같은 확장자
std::optional<std::string> temp_path(const std::string& suffix) {
    std::string path = (fs::temp_directory_path() / ("qylang-XXXXXX" + suffix)).string();
    int fd = mkstemps(path.data(), static_cast<int>(suffix.size()));
    if (fd < 0) {
        std::fprintf(stderr, "qylang: cannot create temporary file: %s\n", std::strerror(errno));
        return std::nullopt;
    }
    close(fd);
    return path;
}

int compile_c(const std::string& c_code, const std::string& output, bool debug) {
    std::optional<std::string> c_path = temp_path(".c");
    if (!c_path) return 1;
    if (!write_file(*c_path, c_code)) {
        std::fprintf(stderr, "qylang: cannot write temporary file: %s\n", c_path->c_str());
        return 1;
    }
    int rc = run_cc({*c_path}, output, debug, *c_path);
    if (rc == 0) fs::remove(*c_path);
    return rc;
}

#ifdef QY_HAVE_LLVM
// LLVM으로 오브젝트 파일을 만들고, C 컴파일러로 런타임과 함께 링크한다
int compile_llvm(const ir::Program& program, const std::string& output, bool debug) {
    std::optional<std::string> obj = temp_path(".o");
    if (!obj) return 1;
    std::string err = generate_llvm(program, LlvmOptions{*obj, false, !debug, debug});
    if (!err.empty()) {
        std::fprintf(stderr, "qylang: %s\n", err.c_str());
        fs::remove(*obj);
        return 1;
    }
    int rc = run_cc({*obj, std::string(QY_RUNTIME_DIR) + "/qy_runtime_llvm.c"}, output, debug, "");
    fs::remove(*obj);
    return rc;
}
#endif

// 표준 라이브러리 폴더. 환경 변수 QY_STD로 바꿀 수 있다
std::string std_dir() {
    const char* env = std::getenv("QY_STD");
    return (env && *env) ? env : QY_STD_DIR;
}

// import를 따라가며 모듈 파일을 모두 읽고 파싱한다 (docs/internals/pipeline.md#모듈-읽기).
class ModuleLoader {
public:
    ModuleLoader(SourceMap& sources, Diagnostics& diag, Program& program, const OpenFiles* open_files = nullptr)
        : sources_(sources), diag_(diag), prog_(program), open_files_(open_files) {}

    bool load_program(const std::string& entry_path, const std::string& entry_text) {
        std::string error;
        if (load_program(entry_path, entry_text, error)) return true;
        std::fprintf(stderr, "qylang: %s\n", error.c_str());
        return false;
    }

    bool load_program(const std::string& entry_path, const std::string& entry_text, std::string& error) {
        root_ = fs::path(entry_path).parent_path();
        // 시작 파일이 표준 라이브러리 파일이면(에디터에서 std/io.qy를 열 때) 그 std 모듈로 읽는다.
        // 사용자 모듈로 읽으면 내부 함수(__qy_*)를 쓸 수 없고, prelude는 두 번 읽혀 Option이 둘이 된다
        std::optional<std::string> std_name = std_module_name(entry_path);
        int main_module = std_name ? add_module("std." + *std_name, "std/" + *std_name + ".qy", entry_text, true)
                                   : add_module("main", entry_path, entry_text, false);
        int prelude_module = main_module;
        if (std_name != "prelude") {
            std::string prelude_path = (fs::path(std_dir()) / "prelude.qy").string();
            std::optional<std::string> prelude = read(prelude_path);
            if (!prelude) {
                error = "cannot find standard library: " + prelude_path;
                return false;
            }
            prelude_module = add_module("std.prelude", "std/prelude.qy", *prelude, true);
        }
        prog_.modules[prelude_module].is_prelude = true;
        resolve_imports(prelude_module);
        if (main_module != prelude_module) resolve_imports(main_module);
        return true;
    }

private:
    // path가 표준 라이브러리 폴더 바로 안의 .qy 파일이면 모듈 이름(io, prelude 등)
    static std::optional<std::string> std_module_name(const std::string& path) {
        fs::path p = fs::absolute(path).lexically_normal();
        fs::path dir = fs::absolute(std_dir()).lexically_normal();
        if (p.extension() != ".qy" || p.parent_path() != dir) return std::nullopt;
        return p.stem().string();
    }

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
        prog_.modules[id].source_base = src.base();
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
                    diag_.error(imp.span, "circular import (" + chain + path + ")");
                }
                prog_.modules[module].imports[i].module = it->second;
                continue;
            }

            bool is_std = imp.path[0] == "std";
            if (is_std && imp.path.size() == 1) {
                diag_.error(imp.span, "expected a standard library module name (e.g. import std.fs)");
                continue;
            }
            fs::path file = is_std ? fs::path(std_dir()) : root_;
            for (size_t k = is_std ? 1 : 0; k < imp.path.size(); ++k) file /= imp.path[k];
            file += ".qy";
            std::optional<std::string> text = read(file.string());
            if (!text) {
                diag_.error(imp.span, "module not found: '" + path + "' (looked for: " +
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

    // 에디터에 열린 파일이면 그 내용을, 아니면 디스크의 내용을 읽는다
    std::optional<std::string> read(const std::string& path) const {
        if (open_files_) {
            auto it = open_files_->find(fs::absolute(path).lexically_normal().string());
            if (it != open_files_->end()) return it->second;
        }
        return read_file(path);
    }

    SourceMap& sources_;
    Diagnostics& diag_;
    Program& prog_;
    const OpenFiles* open_files_;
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
        std::fprintf(stderr, "qylang: cannot write file: %s\n", opts.output.c_str());
        return 1;
    }
    return 0;
}

}  // namespace

bool have_llvm() {
#ifdef QY_HAVE_LLVM
    return true;
#else
    return false;
#endif
}

bool check_program(const std::string& path, const OpenFiles& open_files, SourceMap& sources, Diagnostics& diag,
                   Program& program, std::string& error) {
    std::optional<std::string> text;
    if (auto it = open_files.find(path); it != open_files.end()) {
        text = it->second;
    } else {
        text = read_file(path);
    }
    if (!text) {
        error = "cannot open file: " + path;
        return false;
    }
    if (!ModuleLoader(sources, diag, program, &open_files).load_program(path, *text, error)) return false;
    if (!diag.has_errors()) analyze(program, diag, /*require_main=*/false);
    return true;
}

std::string disk_path(const std::string& source_path) {
    // 사용자 모듈은 시작 파일의 폴더를 앞에 붙인 경로 그대로 넣는다. 시작 파일을 절대 경로로 주면
    // "std/"로 시작할 수 없다
    if (source_path.rfind("std/", 0) == 0) {
        return fs::absolute(fs::path(std_dir()) / source_path.substr(4)).lexically_normal().string();
    }
    return source_path;
}

int run_build(const BuildOptions& opts) {
    std::optional<std::string> text = read_file(opts.input);
    if (!text) {
        std::fprintf(stderr, "qylang: cannot open file: %s\n", opts.input.c_str());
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
        std::fprintf(stderr, "aborting due to %zu error%s\n", diag.error_count(), diag.error_count() == 1 ? "" : "s");
        return 1;
    }
    if (diag.warning_count() > 0) {
        std::fprintf(stderr, "%zu warning%s\n", diag.warning_count(), diag.warning_count() == 1 ? "" : "s");
    }

    ir::Program ir_program = lower(program, sources, /*check_overflow=*/opts.debug);
    if (opts.emit_ir) return emit_text(ir::to_string(ir_program), opts);

    if (opts.llvm) {
#ifdef QY_HAVE_LLVM
        if (opts.emit_llvm) {
            std::string err = generate_llvm(ir_program, LlvmOptions{opts.output_given ? opts.output : "-", true, !opts.debug, opts.debug});
            if (!err.empty()) std::fprintf(stderr, "qylang: %s\n", err.c_str());
            return err.empty() ? 0 : 1;
        }
        return compile_llvm(ir_program, opts.output, opts.debug);
#else
        return 1;  // main()이 미리 막는다
#endif
    }

    std::string c_code = generate_c(ir_program, opts.debug);
    if (opts.emit_c) return emit_text(c_code, opts);

    return compile_c(c_code, opts.output, opts.debug);
}

}  // namespace qy
