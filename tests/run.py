#!/usr/bin/env python3
"""qylang 테스트 하네스

tests/run/*.qy      컴파일 후 실행한 표준 출력과 표준 에러를 합쳐 같은 이름의 .expected 와 비교한다.
                    종료 코드가 0이 아니면 끝에 [exit code N] 줄을 붙인다
                    (.stdin 은 표준 입력, .args 는 명령행 인자. 둘 다 있을 때만 쓴다)
                    .stderr 가 있으면 표준 에러만 따로 받아 그 파일과도 비교한다
                    .flags 가 있으면 그 내용을 빌드 옵션으로 쓴다 (# 뒤는 주석). 이때는 -g 를 따르지 않는다
tests/errors/*.qy   컴파일이 실패해야 하고, 컴파일러의 표준 에러를 .expected 와 비교한다
tests/warnings/*.qy 컴파일이 성공해야 하고, 컴파일러의 표준 에러(경고)를 .expected 와 비교한다
tests/lsp/*.jsonl   한 줄에 하나씩 쓴 LSP 메시지를 qylang lsp에 보내고, 받은 메시지(한 줄에 하나)와
                    끝날 때의 종료 코드를 .expected 와 비교한다. #으로 시작하는 줄은 주석이다.
                    {{ROOT}}는 저장소 경로로, {{FILE:경로}}는 그 파일 내용을 JSON 문자열 안에 넣을 수
                    있게 이스케이프한 것으로 바꾼다
tests/home/         컴파일러를 빌드 폴더 밖으로 복사해 hello.qy를 빌드하고 실행한 출력을 .expected와 비교한다
                    (cmake --install로 만든 묶음, -g 빌드, 심볼릭 링크, QY_HOME, 묶음이 빠진 경우)

사용법은 python tests/run.py --help 로 본다.
"""

import argparse
import difflib
import json
import os
import re
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
TESTS = ROOT / "tests"
OUT = TESTS / ".out"
HOME_OUT = OUT / "home"
WINDOWS = os.name == "nt"
EXE = ".exe" if WINDOWS else ""
# LSP의 파일 URI에서 file:// 뒤에 오는 저장소 경로. 윈도우에서는 /D:/a다
URI_ROOT = ROOT.as_uri().removeprefix("file://")

args = argparse.Namespace()


class Fail(Exception):
    def __init__(self, reason, detail=b""):
        super().__init__(reason)
        self.reason = reason
        self.detail = detail


class Skip(Exception):
    pass


def run(cmd, **options):
    options.setdefault("stdin", subprocess.DEVNULL)
    options.setdefault("stdout", subprocess.PIPE)
    options.setdefault("stderr", subprocess.STDOUT)
    options.setdefault("cwd", ROOT)
    result = subprocess.run([str(c) for c in cmd], **options)
    if result.returncode < 0:  # 시그널로 끝나면 셸처럼 128 + 시그널 번호로 쓴다
        result.returncode = 128 - result.returncode
    return result


def exit_line(code):
    return b"[exit code %d]\n" % code if code != 0 else b""


def compare(expected_file, actual):
    """실제 출력을 기대 파일과 비교한다. --update면 기대 파일을 덮어쓴다"""
    if args.update:
        expected_file.write_bytes(actual)
        return
    if not expected_file.exists():
        raise Fail(f"missing expected output file: {expected_file.relative_to(ROOT).as_posix()}")
    expected = expected_file.read_bytes()
    if expected != actual:
        # \r 같은 보이지 않는 차이도 드러나게 줄 끝 문자를 이스케이프해 보여 준다
        def lines(data):
            return [line.replace("\r", "\\r") for line in data.decode("utf-8", "backslashreplace").split("\n")]

        diff = difflib.unified_diff(lines(expected), lines(actual), "expected", "actual", lineterm="")
        raise Fail("", "\n".join(diff).encode())


def strip_trace(output):
    """패닉의 호출 경로 줄("  at ...", "  ... N frames omitted")을 지운다"""
    return re.sub(rb"^  (at .*|\.\.\. [0-9]+ frames omitted)(\n|\Z)", b"", output, flags=re.M)


def build(src, name, flags):
    # 메시지의 경로가 실행 위치와 OS에 따라 달라지지 않도록 저장소 루트 기준 상대 경로로 넘긴다
    exe = OUT / (name + EXE)
    result = run([args.qylang, "build", *flags, src.relative_to(ROOT).as_posix(), "-o", exe],
                 stdout=None, stderr=subprocess.PIPE)
    return exe, result


def debug_flags():
    return ["-g"] if args.debug else []


def run_test(src, name):
    flags, strip = debug_flags(), args.debug
    flags_file = src.with_suffix(".flags")
    if flags_file.exists():
        flags = [f for line in flags_file.read_text("utf-8").splitlines() for f in line.split("#")[0].split()]
        strip = False
    exe, built = build(src, name, flags)
    if built.returncode != 0:
        raise Fail("compile failed", built.stderr)

    args_file = src.with_suffix(".args")
    cmd = [exe, *(args_file.read_text("utf-8").splitlines() if args_file.exists() else [])]
    stdin_file = src.with_suffix(".stdin")
    stdin = stdin_file.read_bytes() if stdin_file.exists() else b""

    # 표준 출력과 표준 에러를 합쳐 받는다. 그래야 두 출력이 섞이는 순서도 검사한다
    result = run(cmd, stdin=None, input=stdin)
    actual = result.stdout + exit_line(result.returncode)
    # -g로 빌드한 테스트는 패닉의 호출 경로를 출력한다. 같은 .expected를 쓰도록 그 줄은 뺀다.
    # 호출 경로 자체는 .flags로 -g를 정한 테스트가 검사한다
    compare(src.with_suffix(".expected"), strip_trace(actual) if strip else actual)

    stderr_file = src.with_suffix(".stderr")
    if stderr_file.exists():
        err = run(cmd, stdin=None, input=stdin, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE).stderr
        compare(stderr_file, strip_trace(err) if strip else err)


def error_test(src, name):
    _, built = build(src, name, debug_flags())
    if built.returncode == 0:
        raise Fail("compiled, but should have failed")
    compare(src.with_suffix(".expected"), built.stderr)


def warning_test(src, name):
    _, built = build(src, name, debug_flags())
    if built.returncode != 0:
        raise Fail("compile failed", built.stderr)
    compare(src.with_suffix(".expected"), built.stderr)


def lsp_test(src, qylang):
    """메시지마다 Content-Length 헤더를 붙여 보내고, 받은 메시지에서는 헤더를 지운다"""
    def file_text(match):
        return json.dumps((ROOT / match[1]).read_bytes().decode("utf-8"), ensure_ascii=False)[1:-1]

    sent = b""
    for line in src.read_bytes().decode("utf-8").splitlines():
        if line.startswith("#"):
            continue
        line = re.sub(r"\{\{FILE:([^}]*)\}\}", file_text, line).replace("{{ROOT}}", URI_ROOT)
        body = line.encode()
        sent += b"Content-Length: %d\r\n\r\n%s" % (len(body), body)

    result = run([qylang, "lsp"], stdin=None, input=sent, stderr=subprocess.PIPE)
    rest, received = result.stdout, b""
    # 헤더의 길이대로 본문을 자른다. 길이나 줄바꿈이 어긋나면 남은 내용이 그대로 출력에 드러난다
    while header := re.match(rb"Content-Length: (\d+)\r\n\r\n", rest):
        end = header.end() + int(header[1])
        received += rest[header.end():end] + b"\n"
        rest = rest[end:]
    actual = (received + rest).replace(URI_ROOT.encode(), b"{{ROOT}}")
    compare(src.with_suffix(".expected"), actual + b"exit code %d\n" % result.returncode)


# 설치 위치 테스트. cmake --install로 만든 묶음을 빌드 폴더 밖에 두고, <실행 파일>/../lib/qylang/이나
# QY_HOME에서 표준 라이브러리와 런타임을 찾는지 본다. 출력의 테스트 폴더 경로는 {{OUT}}으로 바꿔 비교한다

def remove_tree(path):
    # 윈도우는 백신 등이 방금 만든 실행 파일을 열고 있으면 지우지 못한다. 놓을 때까지 잠깐 기다린다
    for attempt in range(20):
        try:
            if path.exists():
                shutil.rmtree(path)
            return
        except OSError:
            if attempt == 19:
                raise
            time.sleep(0.25)


def prepare_home():
    """컴파일러를 설치하고 복사한다. 실패하면 이유를 담은 Fail을 돌려준다"""
    build_dir = args.qylang.parent
    if not (build_dir / "cmake_install.cmake").exists():
        return Fail(f"not a CMake build folder: {build_dir}")
    if not shutil.which("cmake"):
        return Fail("cmake not found in PATH")
    remove_tree(HOME_OUT)
    for folder in ("bare/bin", "link", "no_runtime/bin", "no_runtime/lib/qylang"):
        (HOME_OUT / folder).mkdir(parents=True)
    installed = run(["cmake", "--install", build_dir, "--prefix", HOME_OUT / "install"])
    if installed.returncode != 0:
        return Fail("cmake --install failed", installed.stdout)
    shutil.copy2(args.qylang, HOME_OUT / "bare/bin")
    shutil.copy2(args.qylang, HOME_OUT / "no_runtime/bin")
    shutil.copytree(ROOT / "std", HOME_OUT / "no_runtime/lib/qylang/std")
    return None


def install_files_test():
    top = HOME_OUT / "install"
    names = ["."] + ["./" + p.relative_to(top).as_posix().removesuffix(".exe") for p in top.rglob("*")]
    # 정렬 순서가 로캘에 따라 달라지지 않게 바이트 순서로 정렬한다
    compare(TESTS / "home/install_files.expected", b"".join(n + b"\n" for n in sorted(n.encode() for n in names)))


def home_test(name, expected, qylang, flags=(), env=None):
    """tests/home/hello.qy를 빌드하고 실행한다"""
    exe = HOME_OUT / (name + ".exe")
    result = run([qylang, "build", *flags, "tests/home/hello.qy", "-o", exe], env={**os.environ, **(env or {})})
    output = result.stdout
    if result.returncode == 0:
        result = run([exe])
        output += result.stdout
    output = output.replace(HOME_OUT.as_posix().encode(), b"{{OUT}}") + exit_line(result.returncode)
    compare(TESTS / "home" / expected, output)


def symlink_test(name, installed):
    # Homebrew처럼 다른 폴더에 실행 파일의 심볼릭 링크만 두는 경우. 링크를 따라간 위치에서 찾아야 한다
    link = HOME_OUT / "link" / installed.name
    try:
        link.symlink_to(installed)
    except OSError:
        # 윈도우는 개발자 모드나 관리자 권한이 있어야 링크를 만들 수 있다
        if WINDOWS:
            raise Skip("cannot create symbolic links")
        raise
    home_test(name, "hello.expected", link)


def home_tests():
    binary = "bin/qylang" + EXE
    installed, bare, no_runtime = (HOME_OUT / d / binary for d in ("install", "bare", "no_runtime"))
    return [
        ("home_install_files", install_files_test),
        ("home_install", lambda: home_test("home_install", "hello.expected", installed)),
        ("home_install_g", lambda: home_test("home_install_g", "hello.expected", installed, flags=["-g"])),
        ("home_symlink", lambda: symlink_test("home_symlink", installed)),
        ("home_env", lambda: home_test("home_env", "hello.expected", bare,
                                       env={"QY_HOME": str(HOME_OUT / "install/lib/qylang")})),
        ("home_missing", lambda: home_test("home_missing", "missing.expected", bare)),
        ("home_no_runtime", lambda: home_test("home_no_runtime", "no_runtime.expected", no_runtime)),
        # 설치한 qylang으로 저장소의 std/ 파일을 연다. 설치된 std가 아니라 연 파일의 std 폴더로 검사해야 한다
        ("home_lsp_std_files", lambda: lsp_test(TESTS / "lsp/std_files.jsonl", installed)),
    ]


def source_tests():
    tests = []
    for folder, prefix, test in (("run", "run", run_test), ("errors", "err", error_test),
                                 ("warnings", "warn", warning_test)):
        for src in sorted((TESTS / folder).glob("*.qy")):
            name = f"{prefix}_{src.stem}"
            tests.append((name, lambda test=test, src=src, name=name: test(src, name)))
    for src in sorted((TESTS / "lsp").glob("*.jsonl")):
        tests.append((f"lsp_{src.stem}", lambda src=src: lsp_test(src, args.qylang)))
    return tests


def execute(test):
    try:
        test()
    except (Fail, Skip) as e:
        return e
    except (OSError, UnicodeError) as e:
        return Fail(str(e))
    return None


def main():
    parser = argparse.ArgumentParser(description="qylang 테스트를 돌린다")
    parser.add_argument("filter", nargs="?", default="", help="이름에 이 말이 들어간 테스트만 돌린다 (예: fib)")
    parser.add_argument("-g", dest="debug", action="store_true",
                        help="모든 테스트를 -g로 빌드한다 (.flags가 있는 테스트는 제외)")
    parser.add_argument("--update", action="store_true", help="실제 출력으로 .expected를 덮어쓴다")
    parser.add_argument("--qylang", type=Path, default=ROOT / "build/qylang",
                        help="테스트할 컴파일러 (기본값: build/qylang)")
    parser.parse_args(namespace=args)

    sys.stdout.reconfigure(errors="backslashreplace")
    args.qylang = args.qylang.absolute()
    if WINDOWS and not args.qylang.suffix:
        args.qylang = args.qylang.with_suffix(".exe")
    if not args.qylang.exists():
        print(f"compiler not found: {args.qylang}")
        print("build it first: cmake -S . -B build && cmake --build build")
        return 2
    if run([args.qylang, "--version"]).returncode != 0:
        print(f"cannot run the compiler: {args.qylang}")
        if WINDOWS:
            print(r"add the MSYS2 CLANG64 folder to PATH (e.g. C:\msys64\clang64\bin)")
        return 2

    OUT.mkdir(parents=True, exist_ok=True)
    tests = [t for t in source_tests() if args.filter in t[0]]
    home = [t for t in home_tests() if args.filter in t[0]]
    if home:
        problem = prepare_home()
        if problem:
            home = [("home", lambda: execute_problem(problem))]
    tests += home

    passed, failed = 0, []
    with ThreadPoolExecutor(os.cpu_count()) as pool:
        for (name, _), result in zip(tests, pool.map(execute, [t for _, t in tests])):
            if result is None:
                passed += 1
                print(f"{'UPDATE' if args.update else 'ok  '} {name}", flush=True)
            elif isinstance(result, Skip):
                print(f"skip {name} ({result})", flush=True)
            else:
                failed.append(name)
                print(f"FAIL {name}" + (f" ({result.reason})" if result.reason else ""))
                for line in result.detail.decode("utf-8", "backslashreplace").splitlines():
                    print("     " + line)
                sys.stdout.flush()

    print(f"\npassed {passed}, failed {len(failed)}")
    if failed:
        print("failed tests:")
        for name in failed:
            print("  " + name)
    return 1 if failed else 0


def execute_problem(problem):
    raise problem


if __name__ == "__main__":
    sys.exit(main())
