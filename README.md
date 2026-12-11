# qylang

컴파일러 원리를 배우려고 만드는 정적 타입 컴파일 언어. qylang 소스를 C 코드로 변환하고 clang으로 실행 파일을 만든다.

- 설계 결정: [DECISIONS.md](DECISIONS.md)
- 진행 순서: [ROADMAP.md](ROADMAP.md)
- 언어 모양: [examples/](examples/)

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

`--emit-c`를 붙이면 실행 파일 대신 생성한 C 코드를 출력한다. C 컴파일러는 기본으로 `cc`를 쓰고, 환경 변수 `QY_CC`로 바꿀 수 있다.

`--emit-ir`를 붙이면 컴파일러 내부의 중간 표현(IR)을 출력한다.

현재 5단계까지 구현되어 있다. 변수, `if`/`while`/`for`, 함수와 재귀, `panic`, 구조체와 메서드, 배열을 쓸 수 있다. 구조체와 배열은 값 타입이라 대입하면 복사된다. 열거형과 `match`(빠진 경우 검사 포함), `Option`/`Result`와 `?`, 제네릭 함수·구조체, 트레잇을 지원한다. 프로그램을 여러 파일(모듈)로 나눠 `import`로 가져오고, 표준 라이브러리 `std.fs`, `std.env`, `std.io`, `std.map`으로 파일·입출력·해시 맵을 쓴다. 쓰지 않는 변수 같은 문제는 경고로 알려 주고, 오타 난 이름에는 비슷한 이름을 제안한다.

출력도 표준 라이브러리 함수다. `import std.io` 뒤에 `io.print(x)`로 부르고, `Display` 트레잇을 구현한 값이면 무엇이든 출력한다(D22).

```
import std.io

fn main() {
    io.print("hello")
}
```

표준 라이브러리는 `std/` 폴더에 qylang으로 쓰여 있다. 컴파일러는 빌드할 때 정한 경로에서 찾고, 환경 변수 `QY_STD`로 다른 폴더를 쓸 수 있다.

## 테스트

```bash
tests/run.sh
```

- `tests/run/*.qy`: 컴파일·실행한 출력을 같은 이름의 `.expected`와 비교한다. 같은 이름의 `.stdin`은 표준 입력으로, `.args`는 한 줄에 하나씩 명령행 인자로 넘긴다. 테스트 프로그램은 저장소 루트에서 실행된다.
- `tests/errors/*.qy`: 컴파일이 실패해야 하며, 에러 메시지를 `.expected`와 비교한다.
- `tests/warnings/*.qy`: 컴파일이 성공해야 하며, 경고 메시지를 `.expected`와 비교한다.
- `tests/run.sh fib`처럼 이름 일부를 주면 해당 테스트만 실행한다.
- `UPDATE=1 tests/run.sh`는 실제 출력으로 `.expected`를 덮어쓴다. 결과를 눈으로 확인한 뒤에만 쓴다.

## 벤치마크

```bash
bench/run.sh
```

`bench/*.qy`를 컴파일해 출력을 확인하고, 걸린 시간과 최대 메모리를 잰다. 프로그램 설명과 기준 수치는 [bench/README.md](bench/README.md)에 있다.

## 폴더 구조

| 폴더 | 내용 |
|---|---|
| `src/` | 컴파일러 (C++20) |
| `runtime/` | 생성된 C 코드와 함께 링크되는 런타임 (C) |
| `examples/` | 목표 예제 프로그램 |
| `tests/` | 테스트 하네스와 테스트 케이스 |
| `bench/` | 벤치마크 프로그램과 측정 스크립트 |
