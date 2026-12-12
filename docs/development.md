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

기본 백엔드인 LLVM 백엔드를 쓰려면 LLVM 개발 패키지도 설치한다. 없으면 C 백엔드만 빌드된다. CMake가 찾았는지는 설정할 때 출력하는 `LLVM ...: LLVM 백엔드를 넣습니다` 줄로 알 수 있다.

```bash
sudo apt install llvm-dev   # Debian/Ubuntu
brew install llvm           # macOS
```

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
| `--backend=llvm` | LLVM으로 코드를 만든다 ([internals/llvm.md](internals/llvm.md)). LLVM을 넣고 빌드했을 때의 기본값이다 |
| `--backend=c` | C 코드를 만들어 C 컴파일러로 컴파일한다. LLVM 없이 빌드했을 때의 기본값이다 |
| `--emit-llvm` | 실행 파일 대신 LLVM IR을 출력한다 |
| `-g` | 디버그 정보를 넣는다. 디버거에서 qylang 소스 줄과 변수를 본다. 정수 연산이 범위를 넘으면 패닉한다([오버플로](spec/types.md#연산)). 최적화하지 않는다 |
| `--emit-c` | 실행 파일 대신 생성한 C 코드를 출력한다 |
| `--emit-ir` | 실행 파일 대신 중간 표현(IR)을 출력한다 |
| `QY_CC` | 생성한 C 코드를 컴파일할 C 컴파일러 (기본값 `cc`) |
| `QY_STD` | 표준 라이브러리 폴더 (기본값은 빌드할 때 정한 저장소의 `std/`) |

### 디버거로 보기

`-g`로 빌드하면 gdb에서 qylang 파일과 줄, 함수 이름으로 중단점을 걸고 호출 스택과 변수를 볼 수 있다.

```bash
./build/qylang build -g examples/02_arith.qy -o arith
gdb ./arith
```

```
(gdb) break 02_arith.qy:5
(gdb) break fib                # 메서드는 'Point.dist2', 제네릭은 'max<int>'처럼 따옴표로 감싼다
(gdb) run
(gdb) bt
(gdb) info locals
(gdb) p nums.len
(gdb) p *nums.data@nums.len    # 배열 원소
```

LLVM 백엔드(기본)는 함수와 변수를 qylang 이름으로 보여 준다. 타입이 어떻게 보이는지는 [internals/llvm.md](internals/llvm.md#디버그-정보)에 있다.

C 백엔드(`--backend=c`)에서는 함수와 변수가 생성된 C 이름으로 보인다. 매개변수 `n`은 `p_n`, 변수 `x`는 `v3_x`처럼 번호가 붙고, 임시 변수는 `t1`처럼 보인다. 이름 규칙은 [internals/pipeline.md](internals/pipeline.md#c-코드-생성)에 있다.

## 테스트

```bash
tests/run.sh
```

- `tests/run/*.qy`: 컴파일·실행한 출력을 같은 이름의 `.expected`와 비교한다. 같은 이름의 `.stdin`은 표준 입력으로, `.args`는 한 줄에 하나씩 명령행 인자로 넘긴다. `.flags`가 있으면 그 내용(예: `-g`, `#` 뒤는 주석)을 빌드 옵션으로 쓰고 `DEBUG=1`을 따르지 않는다. 오버플로를 감싸는지, 패닉하는지 보는 테스트가 쓴다. 테스트 프로그램은 저장소 루트에서 실행된다.
- `tests/errors/*.qy`: 컴파일이 실패해야 하며, 에러 메시지를 `.expected`와 비교한다.
- `tests/warnings/*.qy`: 컴파일이 성공해야 하며, 경고 메시지를 `.expected`와 비교한다.
- `tests/run.sh fib`처럼 이름 일부를 주면 해당 테스트만 실행한다.
- `UPDATE=1 tests/run.sh`는 실제 출력으로 `.expected`를 덮어쓴다. 결과를 눈으로 확인한 뒤에만 쓴다.
- `BACKEND=c tests/run.sh`로 C 백엔드로 돌린다. 코드 생성을 고쳤으면 기본(LLVM)과 C 백엔드로 모두 돌린다.
- `DEBUG=1 tests/run.sh`로 모든 테스트를 `-g`로 빌드한다. 디버그 정보나 오버플로 검사를 고쳤으면 `BACKEND=c`와 함께 네 가지로 모두 돌린다.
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
- **이유도 함께 쓴다.** 나중에 "왜 이렇게 했지?"라고 물을 만한 규칙이나 구현 방식은 명세나 [internals/](internals/)의 그 내용 바로 옆에 이유를 쓴다. 선택지를 비교한 큰 결정은 [결정 문서](decisions/README.md#결정-문서-쓰기)로 쓴다.
- **명세를 함께 고친다.** 언어 동작이 바뀌면 [spec/](spec/)의 해당 문서를 고친다. 명세에는 지금 규칙만 남긴다.
- **같은 내용은 한 곳에만 쓴다.** 규칙은 명세에, 구현 방식은 [internals/](internals/)에, 선택지를 비교한 큰 결정은 [decisions/](decisions/)에 둔다. 날짜는 git 기록으로 충분하다. 구현하기 전에는 로드맵 할 일에 규칙을 적어 두어도 되지만, 구현하면 그 규칙을 명세로 옮기고 로드맵에는 체크와 명세 링크만 남긴다.
- **단계를 건너뛰지 않는다.** 특히 1단계에서 백엔드까지 관통하기 전에 타입 시스템이나 최적화에 손대지 않는다.
