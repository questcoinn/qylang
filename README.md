# qylang

정적 타입 컴파일 언어. qylang 소스를 LLVM으로 컴파일해 실행 파일을 만든다.

```
import std.io

fn fib(n: int) => int {
    if n < 2 { n } else { fib(n - 1) + fib(n - 2) }
}

fn main() {
    io.print(fib(20))
}
```

## 빠른 시작

macOS(arm64), Linux(x86_64, arm64), 윈도우(x86_64)를 지원한다. CMake, Boehm GC, LLVM 23이 필요하다. 윈도우에서는 MSYS2의 CLANG64로 설치한다. 설치 방법은 [개발 안내](docs/development.md#준비)에 있다.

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
| [docs/backlog.md](docs/backlog.md) | 남은 일 |
| [docs/development.md](docs/development.md) | 빌드, 테스트, 벤치마크 |
| [examples/](examples/) | 예제 프로그램 |

전체 문서 지도는 [docs/README.md](docs/README.md)에 있다.
