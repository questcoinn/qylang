#include "driver.hpp"

#ifdef _WIN32
#include <llvm/ADT/SmallString.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Program.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif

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

#include "codegen_llvm.hpp"
#include "diagnostic.hpp"
#include "ir.hpp"
#include "lexer.hpp"
#include "lower.hpp"
#include "parser.hpp"
#include "sema.hpp"
#include "source.hpp"

#ifndef _WIN32
extern char** environ;
#endif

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
#ifdef _WIN32
    // 윈도우는 명령행을 문자열 하나로 넘겨 인자마다 따옴표로 감싸야 한다. 그 일을 하는 LLVM 함수를 쓴다
    llvm::ErrorOr<std::string> program = llvm::sys::findProgramByName(args[0]);
    if (!program) return ENOENT;
    std::vector<llvm::StringRef> argv(args.begin(), args.end());
    bool failed = false;
    exit_code = llvm::sys::ExecuteAndWait(*program, argv, std::nullopt, {}, 0, 0, nullptr, &failed);
    return failed ? ENOEXEC : 0;
#else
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
#endif
}

// 이 qylang 실행 파일의 경로. 심볼릭 링크를 따라간 실제 위치다
std::optional<fs::path> exe_path() {
#ifdef __APPLE__
    uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buf(size, '\0');
    if (_NSGetExecutablePath(buf.data(), &size) != 0) return std::nullopt;
    fs::path path(buf.c_str());
#elif defined(_WIN32)
    fs::path path = llvm::sys::fs::getMainExecutable(nullptr, nullptr);
#else
    fs::path path = "/proc/self/exe";
#endif
    std::error_code ec;
    fs::path real = fs::canonical(path, ec);
    if (ec) return std::nullopt;
    return real;
}

// 표준 라이브러리 폴더와 런타임 라이브러리 폴더 (docs/internals/pipeline.md#라이브러리-폴더)
struct LibDirs {
    fs::path std;
    fs::path runtime;
};

// QY_HOME, 빌드 폴더에서 실행하면 저장소의 std/와 빌드 폴더의 runtime/,
// 아니면 <실행 파일 폴더>/../lib/qylang 순서로 정한다
const LibDirs& lib_dirs() {
    static const LibDirs dirs = [] {
        auto in_home = [](const fs::path& home) { return LibDirs{home / "std", home / "runtime"}; };
        if (const char* env = std::getenv("QY_HOME"); env && *env) return in_home(env);
        std::optional<fs::path> exe = exe_path();
        if (!exe) return in_home("lib/qylang");
        std::error_code ec;
        if (fs::equivalent(exe->parent_path(), QY_BUILD_DIR, ec)) {
            return LibDirs{fs::path(QY_SOURCE_DIR) / "std", fs::path(QY_BUILD_DIR) / "runtime"};
        }
        return in_home((exe->parent_path() / ".." / "lib" / "qylang").lexically_normal());
    }();
    return dirs;
}

// 라이브러리 폴더를 찾지 못했을 때 에러 뒤에 붙이는 안내
void print_home_hint() {
    std::fprintf(stderr, "        set QY_HOME to the qylang library folder (the one with std/ and runtime/)\n");
}

// 런타임 라이브러리 폴더의 libgc.a, 없으면 빌드할 때 CMake가 찾은 GC를 링크한다. 그 폴더에도
// 정적 libgc.a가 있으면 그것을 쓴다. Linux에서는 -lpthread도 넘긴다 (docs/internals/pipeline.md#드라이버).
std::vector<std::string> gc_link_args() {
    std::vector<std::string> args;
    fs::path bundled = lib_dirs().runtime / "libgc.a";
    fs::path static_lib = fs::path(QY_GC_LIB_DIR) / "libgc.a";
    if (fs::exists(bundled)) {
        args.push_back(bundled.generic_string());
    } else if (fs::exists(static_lib)) {
        args.push_back(static_lib.generic_string());
    } else {
        args.push_back(std::string("-L") + QY_GC_LIB_DIR);
        args.push_back("-lgc");
    }
#ifdef __linux__
    args.push_back("-lpthread");
#endif
    return args;
}

// C 컴파일러로 오브젝트 파일과 런타임 라이브러리를 링크해 실행 파일을 만든다
int run_cc(const std::string& object, const fs::path& runtime_lib, const std::string& output) {
    const char* env_cc = std::getenv("QY_CC");
    std::string cc = (env_cc && *env_cc) ? env_cc : "cc";

    std::vector<std::string> args = {cc, object, runtime_lib.generic_string()};
    for (std::string& a : gc_link_args()) args.push_back(std::move(a));
#ifdef _WIN32
    args.push_back("-Wl,--stack,8388608");  // 윈도우의 기본 스택 1MB를 Linux의 기본값 8MB로 늘린다
#endif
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
        return 1;
    }
    return 0;
}

#ifdef __APPLE__
// macOS는 디버그 정보를 실행 파일에 넣지 않고 오브젝트 파일에 둔 채 가리키기만 한다. 오브젝트 파일은 임시
// 파일이라 지우므로, 지우기 전에 dsymutil로 <실행 파일>.dSYM에 모은다. C 컴파일러가 소스를 컴파일하면서
// 링크할 때는 이 일을 알아서 하지만, 오브젝트 파일만 링크할 때는 하지 않는다
int run_dsymutil(const std::string& output) {
    int exit_code = 0;
    int err = spawn_and_wait({"dsymutil", output}, exit_code);
    if (err != 0) {
        std::fprintf(stderr, "qylang: failed to run dsymutil: %s\n", std::strerror(err));
        return 1;
    }
    if (exit_code != 0) {
        std::fprintf(stderr, "qylang: dsymutil failed (exit code %d)\n", exit_code);
        return 1;
    }
    return 0;
}
#endif

// 임시 파일 경로를 만든다. suffix는 ".c" 같은 확장자
std::optional<std::string> temp_path(const std::string& suffix) {
#ifdef _WIN32
    llvm::SmallString<128> path;
    if (std::error_code ec = llvm::sys::fs::createTemporaryFile("qylang", suffix.substr(1), path)) {
        std::fprintf(stderr, "qylang: cannot create temporary file: %s\n", ec.message().c_str());
        return std::nullopt;
    }
    return std::string(path);
#else
    std::string path = (fs::temp_directory_path() / ("qylang-XXXXXX" + suffix)).string();
    int fd = mkstemps(path.data(), static_cast<int>(suffix.size()));
    if (fd < 0) {
        std::fprintf(stderr, "qylang: cannot create temporary file: %s\n", std::strerror(errno));
        return std::nullopt;
    }
    close(fd);
    return path;
#endif
}

// LLVM으로 오브젝트 파일을 만들고, C 컴파일러로 런타임과 함께 링크한다
int compile_llvm(const ir::Program& program, const std::string& output, bool debug) {
    fs::path runtime = lib_dirs().runtime / (debug ? "libqyrt_g.a" : "libqyrt.a");
    if (!fs::exists(runtime)) {
        std::fprintf(stderr, "qylang: cannot find runtime: %s\n", runtime.generic_string().c_str());
        print_home_hint();
        return 1;
    }
    std::optional<std::string> obj = temp_path(".o");
    if (!obj) return 1;
    std::string err = generate_llvm(program, LlvmOptions{*obj, false, !debug, debug});
    if (!err.empty()) {
        std::fprintf(stderr, "qylang: %s\n", err.c_str());
        fs::remove(*obj);
        return 1;
    }
    int rc = run_cc(*obj, runtime, output);
#ifdef __APPLE__
    if (rc == 0 && debug) rc = run_dsymutil(output);
#endif
    fs::remove(*obj);
    return rc;
}

// 표준 라이브러리 폴더
std::string std_dir() { return lib_dirs().std.generic_string(); }

// import를 따라가며 모듈 파일을 모두 읽고 파싱한다 (docs/internals/pipeline.md#모듈-읽기).
class ModuleLoader {
public:
    ModuleLoader(SourceMap& sources, Diagnostics& diag, Program& program, const OpenFiles* open_files = nullptr)
        : sources_(sources), diag_(diag), prog_(program), open_files_(open_files) {}

    bool load_program(const std::string& entry_path, const std::string& entry_text) {
        std::string error;
        if (load_program(entry_path, entry_text, error)) return true;
        std::fprintf(stderr, "qylang: %s\n", error.c_str());
        if (std_missing_) print_home_hint();
        return false;
    }

    bool load_program(const std::string& entry_path, const std::string& entry_text, std::string& error) {
        root_ = fs::path(entry_path).parent_path();
        // 시작 파일이 표준 라이브러리 파일이면(에디터에서 std/io.qy를 열 때) 그 std 모듈로 읽는다.
        // 사용자 모듈로 읽으면 내부 함수(__qy_*)를 쓸 수 없고, prelude는 두 번 읽혀 Option이 둘이 된다
        std_dir_ = fs::absolute(std_dir()).lexically_normal();
        std::optional<std::string> std_name = std_module_name(entry_path);
        int main_module = std_name ? add_module("std." + *std_name, std_display(*std_name), entry_text, true)
                                   : add_module("main", entry_path, entry_text, false);
        int prelude_module = main_module;
        if (std_name != "prelude") {
            std::string prelude_path = (std_dir_ / "prelude.qy").generic_string();
            std::optional<std::string> prelude = read(prelude_path);
            if (!prelude) {
                error = "cannot find standard library: " + prelude_path;
                std_missing_ = true;
                return false;
            }
            prelude_module = add_module("std.prelude", std_display("prelude"), *prelude, true);
        }
        prog_.modules[prelude_module].is_prelude = true;
        resolve_imports(prelude_module);
        if (main_module != prelude_module) resolve_imports(main_module);
        return true;
    }

private:
    // path가 표준 라이브러리 폴더 바로 안의 .qy 파일이면 모듈 이름(io, prelude 등).
    // 이 qylang의 라이브러리 폴더가 아니어도 prelude.qy가 있는 std 폴더면 표준 라이브러리로 보고, 이번 검사는
    // 그 폴더의 모듈을 쓴다(std_dir_). 설치한 qylang으로 저장소의 std/를 고칠 때, 설치된 prelude와 고치는
    // prelude를 함께 읽어 Option이 둘이 되지 않게 하려는 것이다
    std::optional<std::string> std_module_name(const std::string& path) {
        fs::path p = fs::absolute(path).lexically_normal();
        if (p.extension() != ".qy") return std::nullopt;
        fs::path dir = p.parent_path();
        if (dir != std_dir_) {
            if (dir.filename() != "std" || !fs::exists(dir / "prelude.qy")) return std::nullopt;
            std_dir_ = dir;
        }
        return p.stem().string();
    }

    // 표준 라이브러리 모듈의 표시 경로. 이 qylang의 라이브러리 폴더면 std/io.qy로 줄여 쓴다.
    // 다른 std 폴더면 전체 경로를 쓴다. disk_path가 std/를 이 qylang의 폴더로 바꾸기 때문이다
    std::string std_display(const std::string& name) const {
        if (std_dir_ == fs::absolute(std_dir()).lexically_normal()) return "std/" + name + ".qy";
        return (std_dir_ / (name + ".qy")).generic_string();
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
            fs::path file = is_std ? std_dir_ : root_;
            for (size_t k = is_std ? 1 : 0; k < imp.path.size(); ++k) file /= imp.path[k];
            file += ".qy";
            std::optional<std::string> text = read(file.generic_string());
            if (!text) {
                diag_.error(imp.span, "module not found: '" + path + "' (looked for: " +
                                          (is_std ? "std/" + file.filename().string() : file.generic_string()) + ")");
                continue;
            }
            std::string display = is_std ? std_display(file.stem().string()) : file.generic_string();
            int id = add_module(path, display, *text, is_std);
            prog_.modules[module].imports[i].module = id;
            resolve_imports(id);
        }
        visiting_.pop_back();
    }

    // 에디터에 열린 파일이면 그 내용을, 아니면 디스크의 내용을 읽는다
    std::optional<std::string> read(const std::string& path) const {
        if (open_files_) {
            auto it = open_files_->find(fs::absolute(path).lexically_normal().generic_string());
            if (it != open_files_->end()) return it->second;
        }
        return read_file(path);
    }

    SourceMap& sources_;
    Diagnostics& diag_;
    Program& prog_;
    const OpenFiles* open_files_;
    fs::path root_;
    fs::path std_dir_;  // 이번 검사에서 std 모듈을 읽는 폴더 (std_module_name)
    std::map<std::string, int> by_path_;
    std::vector<int> visiting_;
    bool std_missing_ = false;
};

// --emit-ir 결과를 -o 파일이나 표준 출력에 쓴다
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
        return fs::absolute(fs::path(std_dir()) / source_path.substr(4)).lexically_normal().generic_string();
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

    if (opts.emit_llvm) {
        std::string err =
            generate_llvm(ir_program, LlvmOptions{opts.output_given ? opts.output : "-", true, !opts.debug, opts.debug});
        if (!err.empty()) std::fprintf(stderr, "qylang: %s\n", err.c_str());
        return err.empty() ? 0 : 1;
    }
    return compile_llvm(ir_program, opts.output, opts.debug);
}

}  // namespace qy
