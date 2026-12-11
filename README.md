# qylang

컴파일러 원리를 배우려고 만드는 정적 타입 컴파일 언어. qylang 소스를 C 코드로 변환하고 clang으로 실행 파일을 만든다.

- 설계 결정: [DECISIONS.md](DECISIONS.md)
- 진행 순서: [ROADMAP.md](ROADMAP.md)
- 언어 모양: [examples/](examples/)

## 준비

macOS arm64 기준.

```bash
brew install cmake bdw-gc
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

`--emit-c`를 붙이면 실행 파일 대신 생성한 C 코드를 출력한다. C 컴파일러는 기본으로 `cc`를 쓰고, 환경 변수 `QY_CC`로 바꿀 수 있다.

`--emit-ir`를 붙이면 컴파일러 내부의 중간 표현(IR)을 출력한다.

현재 4단계까지 구현되어 있다. 변수, `if`/`while`/`for`, 함수와 재귀, `panic`, 구조체와 메서드, 배열을 쓸 수 있다. 구조체와 배열은 값 타입이라 대입하면 복사된다. 문자열은 연결, 비교, `split` 같은 기본 메서드를 지원하고, `args`, `read_file`, `write_file`, `read_stdin`으로 입출력을 한다. 쓰지 않는 변수 같은 문제는 경고로 알려 주고, 오타 난 이름에는 비슷한 이름을 제안한다.

## 테스트

```bash
tests/run.sh
```

- `tests/run/*.qy`: 컴파일·실행한 출력을 같은 이름의 `.expected`와 비교한다. 같은 이름의 `.stdin`은 표준 입력으로, `.args`는 한 줄에 하나씩 명령행 인자로 넘긴다. 테스트 프로그램은 저장소 루트에서 실행된다.
- `tests/errors/*.qy`: 컴파일이 실패해야 하며, 에러 메시지를 `.expected`와 비교한다.
- `tests/warnings/*.qy`: 컴파일이 성공해야 하며, 경고 메시지를 `.expected`와 비교한다.
- `tests/run.sh fib`처럼 이름 일부를 주면 해당 테스트만 실행한다.
- `UPDATE=1 tests/run.sh`는 실제 출력으로 `.expected`를 덮어쓴다. 결과를 눈으로 확인한 뒤에만 쓴다.

## 폴더 구조

| 폴더 | 내용 |
|---|---|
| `src/` | 컴파일러 (C++20) |
| `runtime/` | 생성된 C 코드와 함께 링크되는 런타임 (C) |
| `examples/` | 목표 예제 프로그램 |
| `tests/` | 테스트 하네스와 테스트 케이스 |
