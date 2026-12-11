# 개발 안내

qylang 컴파일러를 빌드하고, 테스트하고, 고칠 때 필요한 것을 모았다.

## 준비

macOS와 Linux를 지원한다. C 컴파일러(`cc`, clang 또는 gcc), CMake, Boehm GC가 필요하다.

macOS:

```bash
brew install cmake bdw-gc
```

Linux (Debian/Ubuntu):

```bash
sudo apt install build-essential cmake libgc-dev
```

Fedora는 `sudo dnf install gcc cmake gc-devel`, Arch는 `sudo pacman -S base-devel cmake gc`로 설치한다. GC를 다른 경로에 설치했다면 `cmake -S . -B build -DCMAKE_PREFIX_PATH=<설치 경로>`로 알려 준다.

## 빌드

```bash
cmake -S . -B build
cmake --build build
```

## 사용

```bash
./build/qylang build examples/02_arith.qy -o arith
./arith
```

| 옵션·환경 변수 | 설명 |
|---|---|
| `-o <파일>` | 출력 파일 |
| `--emit-c` | 실행 파일 대신 생성한 C 코드를 출력한다 |
| `--emit-ir` | 실행 파일 대신 중간 표현(IR)을 출력한다 |
| `QY_CC` | 생성한 C 코드를 컴파일할 C 컴파일러 (기본값 `cc`) |
| `QY_STD` | 표준 라이브러리 폴더 (기본값은 빌드할 때 정한 저장소의 `std/`) |

## 테스트

```bash
tests/run.sh
```

- `tests/run/*.qy`: 컴파일·실행한 출력을 같은 이름의 `.expected`와 비교한다. 같은 이름의 `.stdin`은 표준 입력으로, `.args`는 한 줄에 하나씩 명령행 인자로 넘긴다. 테스트 프로그램은 저장소 루트에서 실행된다.
- `tests/errors/*.qy`: 컴파일이 실패해야 하며, 에러 메시지를 `.expected`와 비교한다.
- `tests/warnings/*.qy`: 컴파일이 성공해야 하며, 경고 메시지를 `.expected`와 비교한다.
- `tests/run.sh fib`처럼 이름 일부를 주면 해당 테스트만 실행한다.
- `UPDATE=1 tests/run.sh`는 실제 출력으로 `.expected`를 덮어쓴다. 결과를 눈으로 확인한 뒤에만 쓴다.
- `QY_CC=clang tests/run.sh`처럼 C 컴파일러를 바꿔 돌릴 수 있다.

## 벤치마크

```bash
bench/run.sh
```

`bench/*.qy`를 컴파일해 출력을 확인하고, 걸린 시간과 최대 메모리를 잰다. 프로그램 설명은 [bench/README.md](../bench/README.md)에, 기준 수치와 최적화 기록은 [internals/performance.md](internals/performance.md)에 있다.

## 폴더 구조

| 폴더 | 내용 |
|---|---|
| `src/` | 컴파일러 (C++20). 단계별 파일은 [internals/pipeline.md](internals/pipeline.md) |
| `runtime/` | 생성된 C 코드와 함께 링크되는 런타임 (C) |
| `std/` | 표준 라이브러리 (qylang) |
| `examples/` | 예제 프로그램 |
| `tests/` | 테스트 하네스와 테스트 케이스 |
| `bench/` | 벤치마크 프로그램과 측정 스크립트 |
| `docs/` | 문서 ([docs/README.md](README.md)) |

## 작업 규칙

- **테스트 먼저 추가한다.** 기능을 넣기 전에 `tests/`에 그 기능을 쓰는 예제와 기대 출력을 먼저 둔다.
- **에러 메시지도 테스트한다.** 잘못된 입력에 대한 에러 메시지를 `.expected`에 넣어 바뀌면 바로 알 수 있게 한다.
- **결정은 기록한다.** 새로 정하거나 바꾼 것은 [결정 기록](decisions/README.md#결정-기록) 표에 날짜와 이유를 남긴다.
- **명세를 함께 고친다.** 언어 동작이 바뀌면 [spec/](spec/)의 해당 문서를 고친다. 명세에는 지금 규칙만 남긴다.
- **단계를 건너뛰지 않는다.** 특히 1단계에서 백엔드까지 관통하기 전에 타입 시스템이나 최적화에 손대지 않는다.
