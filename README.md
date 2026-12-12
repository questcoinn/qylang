# qylang

컴파일러 원리를 배우려고 만드는 정적 타입 컴파일 언어. qylang 소스를 LLVM으로 컴파일해 실행 파일을 만든다. LLVM이 없으면 C 코드로 변환하고 시스템 C 컴파일러로 컴파일한다.

```
import std.io

fn fib(n: int) => int {
    if n < 2 { n } else { fib(n - 1) + fib(n - 2) }
}

fn main() {
    io.print(fib(20))
}
```

현재 5단계까지 구현되어 있고 6단계(최적화)를 진행 중이다. 변수, `if`/`while`/`for`, 함수와 재귀, 구조체와 메서드, 배열과 문자열, 열거형과 `match`, `Option`/`Result`와 `?`, 제네릭과 트레잇, 모듈, 표준 라이브러리(`std.io`, `std.fs`, `std.env`, `std.map`)를 쓸 수 있다.

## 빠른 시작

macOS와 Linux를 지원한다.

```bash
# macOS (llvm은 선택 사항)
brew install cmake bdw-gc llvm
```

```bash
# Debian/Ubuntu (llvm-dev는 선택 사항)
sudo apt install build-essential cmake libgc-dev llvm-dev
```

```bash
cmake -S . -B build
cmake --build build
```

```bash
./build/qylang build examples/03_fib.qy -o fib
./fib
```

다른 배포판 설치, 명령 옵션, 테스트, 벤치마크는 [docs/development.md](docs/development.md)에 있다.

## 문서

| 문서 | 내용 |
|---|---|
| [docs/spec/](docs/spec/) | 언어 명세: qylang이 어떻게 동작하나 |
| [docs/decisions/](docs/decisions/) | 설계 결정: 왜 그렇게 정했나 |
| [docs/internals/](docs/internals/) | 컴파일러·런타임 구조와 성능 기록 |
| [docs/roadmap.md](docs/roadmap.md) | 단계별 진행 순서 |
| [docs/development.md](docs/development.md) | 빌드, 테스트, 벤치마크, 작업 규칙 |
| [examples/](examples/) | 예제 프로그램 |

전체 문서 지도는 [docs/README.md](docs/README.md)에 있다.
