#!/usr/bin/env bash
# qylang 테스트 하네스
#
# tests/run/*.qy     컴파일 후 실행한 표준 출력과 표준 에러를 합쳐 같은 이름의 .expected 와 비교한다.
#                     종료 코드가 0이 아니면 끝에 [exit code N] 줄을 붙인다
#                     (.stdin 은 표준 입력, .args 는 명령행 인자. 둘 다 있을 때만 쓴다)
#                     .stderr 가 있으면 표준 에러만 따로 받아 그 파일과도 비교한다
#                     .flags 가 있으면 그 내용을 빌드 옵션으로 쓴다 (# 뒤는 주석). 이때는 DEBUG=1 을 따르지 않는다
# tests/errors/*.qy  컴파일이 실패해야 하고, 컴파일러의 표준 에러를 .expected 와 비교한다
# tests/warnings/*.qy 컴파일이 성공해야 하고, 컴파일러의 표준 에러(경고)를 .expected 와 비교한다
# tests/lsp/*.jsonl  한 줄에 하나씩 쓴 LSP 메시지를 qylang lsp에 보내고, 받은 메시지(한 줄에 하나)와
#                     끝날 때의 종료 코드를 .expected 와 비교한다. #으로 시작하는 줄은 주석이다.
#                     {{ROOT}}는 저장소 경로로, {{FILE:경로}}는 그 파일 내용을 JSON 문자열 안에 넣을 수
#                     있게 이스케이프한 것으로 바꾼다
# tests/home/        컴파일러를 빌드 폴더 밖으로 복사해 hello.qy를 빌드하고 실행한 출력을 .expected와 비교한다
#                     (cmake --install로 만든 묶음, -g 빌드, 심볼릭 링크, QY_HOME, 묶음이 빠진 경우)
#
# 사용법:
#   tests/run.sh            전체 실행
#   tests/run.sh fib        파일 이름에 fib 가 들어간 테스트만 실행
#
# 기대 출력 갱신: UPDATE=1 tests/run.sh  (실제 출력으로 .expected 를 덮어쓴다)
# -g로 빌드하기: DEBUG=1 tests/run.sh  (디버그 정보, 오버플로 검사, 패닉의 호출 경로를 켠다.
#                                      .flags가 없는 테스트는 호출 경로 줄을 빼고 비교한다)

set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
QYLANG="${QYLANG:-$ROOT/build/qylang}"
BUILD_FLAGS=()
[ "${DEBUG:-0}" = "1" ] && BUILD_FLAGS+=("-g")
OUT="$ROOT/tests/.out"
FILTER="${1:-}"

if [ ! -x "$QYLANG" ]; then
    echo "compiler not found: $QYLANG"
    echo "build it first: cmake -S . -B build && cmake --build build"
    exit 2
fi

mkdir -p "$OUT"
pass=0
fail=0
failed_names=""

report_fail() {
    fail=$((fail + 1))
    failed_names="$failed_names\n  $1"
    echo "FAIL $1"
}

# 패닉의 호출 경로 줄("  at ...", "  ... N frames omitted")을 지운다
strip_trace_lines() {
    grep -Ev '^  (at |\.\.\. [0-9]+ frames omitted$)' "$1" > "$1.tmp"
    mv "$1.tmp" "$1"
}

check_output() {
    # $1: 테스트 이름, $2: 기대 파일, $3: 실제 파일
    if [ "${UPDATE:-0}" = "1" ]; then
        cp "$3" "$2"
        echo "UPDATE $1"
        pass=$((pass + 1))
    elif [ ! -f "$2" ]; then
        report_fail "$1 (missing expected output file: ${2#$ROOT/})"
    elif diff -u "$2" "$3" > "$OUT/$1.diff"; then
        pass=$((pass + 1))
        echo "ok   $1"
    else
        report_fail "$1"
        sed 's/^/     /' "$OUT/$1.diff"
    fi
}

# 실행 테스트
for src in "$ROOT"/tests/run/*.qy; do
    [ -e "$src" ] || continue
    name="run_$(basename "$src" .qy)"
    case "$name" in *"$FILTER"*) ;; *) continue ;; esac
    exe="$OUT/$name"
    flags=(${BUILD_FLAGS[@]+"${BUILD_FLAGS[@]}"})
    strip_trace=0
    [ "${DEBUG:-0}" = "1" ] && strip_trace=1
    if [ -e "${src%.qy}.flags" ]; then
        strip_trace=0
        # 테스트가 정한 옵션: 백엔드는 그대로 두고 -g 여부는 파일을 따른다
        flags=()
        read -r -a extra <<< "$(sed 's/#.*//' "${src%.qy}.flags" | tr '\n' ' ')"
        flags+=(${extra[@]+"${extra[@]}"})
    fi
    # 패닉 메시지의 경로가 실행 위치에 따라 달라지지 않도록 저장소 루트 기준 상대 경로로 넘긴다
    if ! (cd "$ROOT" && "$QYLANG" build ${flags[@]+"${flags[@]}"} "${src#$ROOT/}" -o "$exe") 2> "$OUT/$name.build.err"; then
        report_fail "$name (compile failed)"
        sed 's/^/     /' "$OUT/$name.build.err"
        continue
    fi
    # 같은 이름의 .stdin 이 있으면 표준 입력으로, .args 가 있으면 한 줄에 하나씩 명령행 인자로 넘긴다.
    # 테스트가 상대 경로로 파일을 읽고 쓸 수 있도록 저장소 루트에서 실행한다.
    stdin_file="${src%.qy}.stdin"
    [ -e "$stdin_file" ] || stdin_file=/dev/null
    run_args=()
    if [ -e "${src%.qy}.args" ]; then
        while IFS= read -r arg; do run_args+=("$arg"); done < "${src%.qy}.args"
    fi
    # 표준 출력과 표준 에러를 합쳐 받는다. 그래야 두 출력이 섞이는 순서도 검사한다
    (cd "$ROOT" && "$exe" ${run_args[@]+"${run_args[@]}"}) < "$stdin_file" > "$OUT/$name.actual" 2>&1
    status=$?
    [ "$status" -ne 0 ] && echo "[exit code $status]" >> "$OUT/$name.actual"
    # DEBUG=1이 -g로 빌드한 테스트는 패닉의 호출 경로를 출력한다. 같은 .expected를 쓰도록 그 줄은 뺀다.
    # 호출 경로 자체는 .flags로 -g를 정한 테스트가 검사한다
    [ "$strip_trace" = "1" ] && strip_trace_lines "$OUT/$name.actual"
    check_output "$name" "${src%.qy}.expected" "$OUT/$name.actual"
    # .stderr 가 있으면 표준 에러만 따로 받아 비교한다
    if [ -e "${src%.qy}.stderr" ]; then
        (cd "$ROOT" && "$exe" ${run_args[@]+"${run_args[@]}"}) < "$stdin_file" 2> "$OUT/$name.stderr.actual" > /dev/null
        [ "$strip_trace" = "1" ] && strip_trace_lines "$OUT/$name.stderr.actual"
        check_output "$name.stderr" "${src%.qy}.stderr" "$OUT/$name.stderr.actual"
    fi
done

# 컴파일 에러 테스트
for src in "$ROOT"/tests/errors/*.qy; do
    [ -e "$src" ] || continue
    name="err_$(basename "$src" .qy)"
    case "$name" in *"$FILTER"*) ;; *) continue ;; esac
    # 에러 메시지의 경로가 실행 위치에 따라 달라지지 않도록 저장소 루트 기준 상대 경로로 넘긴다
    if (cd "$ROOT" && "$QYLANG" build ${BUILD_FLAGS[@]+"${BUILD_FLAGS[@]}"} "${src#$ROOT/}" -o "$OUT/$name") 2> "$OUT/$name.actual"; then
        report_fail "$name (compiled, but should have failed)"
        continue
    fi
    check_output "$name" "${src%.qy}.expected" "$OUT/$name.actual"
done

# 경고 테스트
for src in "$ROOT"/tests/warnings/*.qy; do
    [ -e "$src" ] || continue
    name="warn_$(basename "$src" .qy)"
    case "$name" in *"$FILTER"*) ;; *) continue ;; esac
    if ! (cd "$ROOT" && "$QYLANG" build ${BUILD_FLAGS[@]+"${BUILD_FLAGS[@]}"} "${src#$ROOT/}" -o "$OUT/$name") 2> "$OUT/$name.actual"; then
        report_fail "$name (compile failed)"
        sed 's/^/     /' "$OUT/$name.actual"
        continue
    fi
    check_output "$name" "${src%.qy}.expected" "$OUT/$name.actual"
done

# 파일 내용을 JSON 문자열 안에 넣을 수 있게 이스케이프한다 (\\, ", 탭, 줄바꿈)
json_text() {
    sed -e 's/\\/\\\\/g' -e 's/"/\\"/g' -e 's/\t/\\t/g' "$1" | awk '{ printf "%s\\n", $0 }'
}

# LSP 테스트. 메시지마다 Content-Length 헤더를 붙여 보내고, 받은 메시지에서는 헤더를 지운다
# $1: 테스트 이름, $2: 메시지 파일(.jsonl), $3: 실행할 qylang. 기대 출력은 메시지 파일 옆의 .expected다
lsp_test() {
    local name="$1" src="$2" qylang="$3"
    case "$name" in *"$FILTER"*) ;; *) return ;; esac
    # ${#line}이 글자 수가 아니라 바이트 수가 되도록 LC_ALL=C로 센다
    (export LC_ALL=C
     while IFS= read -r line; do
        case "$line" in '#'*) continue ;; esac
        while [[ "$line" =~ \{\{FILE:([^}]*)\}\} ]]; do
            file="${BASH_REMATCH[1]}"
            text="$(json_text "$ROOT/$file")"
            # ${line//pat/"$text"}는 macOS 기본 bash 3.2에서 따옴표까지 넣으므로 앞뒤를 잘라 붙인다
            pat="{{FILE:$file}}"
            line="${line%%"$pat"*}$text${line#*"$pat"}"
        done
        line="${line//\{\{ROOT\}\}/$ROOT}"
        printf 'Content-Length: %d\r\n\r\n%s' "${#line}" "$line"
     done < "$src") | "$qylang" lsp > "$OUT/$name.raw" 2> "$OUT/$name.stderr"
    local code=$?
    { LC_ALL=C sed -e 's/Content-Length: [0-9]*\r$//' -e '/^\r\{0,1\}$/d' "$OUT/$name.raw" |
        sed -e "s|$ROOT|{{ROOT}}|g" | awk 1; echo "exit code $code"; } > "$OUT/$name.actual"
    check_output "$name" "${src%.jsonl}.expected" "$OUT/$name.actual"
}

for src in "$ROOT"/tests/lsp/*.jsonl; do
    [ -e "$src" ] || continue
    lsp_test "lsp_$(basename "$src" .jsonl)" "$src" "$QYLANG"
done

# 설치 위치 테스트. cmake --install로 만든 묶음을 빌드 폴더 밖에 두고, <실행 파일>/../lib/qylang/이나
# QY_HOME에서 표준 라이브러리와 런타임을 찾는지 본다. 출력의 테스트 폴더 경로는 {{OUT}}으로 바꿔 비교한다
HOME_OUT="$OUT/home"
# $1: 테스트 이름, $2: 기대 파일, $3: 빌드 옵션(빈 문자열이면 없음), 나머지: 실행할 qylang.
# tests/home/hello.qy를 빌드하고 실행한다
home_test() {
    local name="home_$1" expected="$2" flags="$3"
    shift 3
    case "$name" in *"$FILTER"*) ;; *) return ;; esac
    { (cd "$ROOT" && "$@" build $flags tests/home/hello.qy -o "$HOME_OUT/$name.exe") 2>&1 && "$HOME_OUT/$name.exe"
      status=$?; [ "$status" -ne 0 ] && echo "[exit code $status]"; } |
        sed "s|$(cd "$HOME_OUT" && pwd -P)|{{OUT}}|g" > "$OUT/$name.actual"
    check_output "$name" "$ROOT/tests/home/$expected" "$OUT/$name.actual"
}
rm -rf "$HOME_OUT"
mkdir -p "$HOME_OUT"/bare/bin "$HOME_OUT"/link "$HOME_OUT"/no_runtime/bin "$HOME_OUT"/no_runtime/lib/qylang
BUILD_DIR="$(dirname "$QYLANG")"
if [ ! -f "$BUILD_DIR/cmake_install.cmake" ]; then
    report_fail "home (not a CMake build folder: $BUILD_DIR)"
elif ! cmake --install "$BUILD_DIR" --prefix "$HOME_OUT/install" > "$OUT/home_install.log" 2>&1; then
    report_fail "home (cmake --install failed)"
    sed 's/^/     /' "$OUT/home_install.log"
else
    case "home_install_files" in *"$FILTER"*)
        # 정렬 순서가 로캘에 따라 달라지지 않게 바이트 순서로 정렬한다(en_US.UTF-8은 '_'를 '.'보다 앞에 둔다)
        (cd "$HOME_OUT/install" && find . | LC_ALL=C sort) > "$OUT/home_install_files.actual"
        check_output home_install_files "$ROOT/tests/home/install_files.expected" "$OUT/home_install_files.actual"
    esac
    cp "$QYLANG" "$HOME_OUT/bare/bin/qylang"
    cp "$QYLANG" "$HOME_OUT/no_runtime/bin/qylang"
    ln -s "$ROOT/std" "$HOME_OUT/no_runtime/lib/qylang/std"
    # Homebrew처럼 다른 폴더에 실행 파일의 심볼릭 링크만 두는 경우. 링크를 따라간 위치에서 찾아야 한다
    ln -s "$HOME_OUT/install/bin/qylang" "$HOME_OUT/link/qylang"
    home_test install hello.expected "" "$HOME_OUT/install/bin/qylang"
    home_test install_g hello.expected "-g" "$HOME_OUT/install/bin/qylang"
    home_test symlink hello.expected "" "$HOME_OUT/link/qylang"
    home_test env hello.expected "" env QY_HOME="$HOME_OUT/install/lib/qylang" "$HOME_OUT/bare/bin/qylang"
    home_test missing missing.expected "" "$HOME_OUT/bare/bin/qylang"
    home_test no_runtime no_runtime.expected "" "$HOME_OUT/no_runtime/bin/qylang"
    # 설치한 qylang으로 저장소의 std/ 파일을 연다. 설치된 std가 아니라 연 파일의 std 폴더로 검사해야 한다
    lsp_test home_lsp_std_files "$ROOT/tests/lsp/std_files.jsonl" "$HOME_OUT/install/bin/qylang"
fi

echo
echo "passed $pass, failed $fail"
if [ "$fail" -gt 0 ]; then
    printf "failed tests:%b\n" "$failed_names"
    exit 1
fi
