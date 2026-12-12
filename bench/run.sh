#!/usr/bin/env bash
# qylang 벤치마크
#
# bench/*.qy 를 컴파일하고, 출력이 같은 이름의 .expected 와 같은지 확인한 뒤
# 여러 번 실행해 걸린 시간과 최대 메모리를 잰다. 결과는 마크다운 표로 출력한다.
#
# 사용법:
#   bench/run.sh            전체 실행
#   bench/run.sh sort       파일 이름에 sort 가 들어간 벤치마크만 실행
#
# 환경 변수:
#   RUNS=10                 실행 횟수 (기본 5). 중앙값과 최솟값을 보여 준다
#   QY_CC=clang             생성된 C 코드를 컴파일할 C 컴파일러 (기본 cc)
#   QYLANG=...              쓸 컴파일러 (기본 build/qylang)
#   BACKEND=c               쓸 백엔드 (기본은 컴파일러의 기본 백엔드)

set -u

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
QYLANG="${QYLANG:-$ROOT/build/qylang}"
BUILD_FLAGS=()
[ -n "${BACKEND:-}" ] && BUILD_FLAGS=("--backend=$BACKEND")
OUT="$ROOT/bench/.out"
RUNS="${RUNS:-5}"
FILTER="${1:-}"

if [ ! -x "$QYLANG" ]; then
    echo "컴파일러가 없습니다: $QYLANG"
    echo "먼저 빌드하세요: cmake -S . -B build && cmake --build build"
    exit 2
fi
if [ ! -x /usr/bin/time ]; then
    echo "/usr/bin/time 이 없습니다. 최대 메모리를 재는 데 필요합니다."
    exit 2
fi

mkdir -p "$OUT"

# 최대 메모리(KB). Linux의 GNU time과 macOS의 BSD time은 옵션과 단위가 다르다
max_rss_kb() {
    if [ "$(uname)" = "Darwin" ]; then
        /usr/bin/time -l "$1" 2>&1 >/dev/null | awk '/maximum resident set size/ { print int($1 / 1024) }'
    else
        /usr/bin/time -f '%M' "$1" 2>&1 >/dev/null | tail -n 1
    fi
}

# 한 번 실행해 걸린 시간(초, 소수 셋째 자리)
wall_time() {
    local TIMEFORMAT='%3R'
    { time "$1" > /dev/null 2>&1; } 2>&1
}

echo "백엔드: ${BACKEND:-기본}"
echo "C 컴파일러: ${QY_CC:-cc} ($("${QY_CC:-cc}" --version 2>/dev/null | head -n 1))"
echo "실행 횟수: $RUNS"
echo
echo "| 벤치마크 | 중앙값 (초) | 최솟값 (초) | 최대 메모리 (MB) |"
echo "|---|---:|---:|---:|"

failed=0
for src in "$ROOT"/bench/*.qy; do
    name="$(basename "$src" .qy)"
    case "$name" in *"$FILTER"*) ;; *) continue ;; esac
    exe="$OUT/$name"

    if ! "$QYLANG" build ${BUILD_FLAGS[@]+"${BUILD_FLAGS[@]}"} "$src" -o "$exe" 2> "$OUT/$name.build.err"; then
        echo "| $name | 컴파일 실패 | | |"
        sed 's/^/     /' "$OUT/$name.build.err" >&2
        failed=1
        continue
    fi

    # 결과가 틀리면 시간을 잴 의미가 없다
    "$exe" > "$OUT/$name.actual" 2>&1
    if ! diff -u "$ROOT/bench/$name.expected" "$OUT/$name.actual" > "$OUT/$name.diff" 2>&1; then
        echo "| $name | 출력이 다름 | | |"
        sed 's/^/     /' "$OUT/$name.diff" >&2
        failed=1
        continue
    fi

    times=()
    for _ in $(seq "$RUNS"); do
        times+=("$(wall_time "$exe")")
    done
    sorted=$(printf '%s\n' "${times[@]}" | sort -n)
    min=$(echo "$sorted" | head -n 1)
    median=$(echo "$sorted" | sed -n "$(( (RUNS + 1) / 2 ))p")
    rss_kb=$(max_rss_kb "$exe")
    rss_mb=$(awk -v kb="$rss_kb" 'BEGIN { printf "%.1f", kb / 1024 }')

    echo "| $name | $median | $min | $rss_mb |"
done

exit $failed
