# qylang 예제 프로그램

이 폴더의 예제는 qylang이 어떻게 생겼는지 보여 준다. 지금은 모두 컴파일된다. 각 파일 첫 줄에 이 예제가 동작하게 된 단계를, 맨 아래 주석에 기대 출력을 적었다. 같은 내용을 `tests/run/ex_*.qy`로 복사해 테스트로 쓴다.

| 파일 | 단계 | 다루는 기능 |
|---|---|---|
| `02_arith.qy` | 1 | 정수 사칙연산, 우선순위, 단항 `-` |
| `01_hello.qy` | 2 | 문자열 리터럴 출력 |
| `03_fib.qy` | 2 | 재귀, `if` 표현식 |
| `04_fizzbuzz.qy` | 2 | `while`, `let mut`, `else if` |
| `05_primes.qy` | 2 | `bool`, `break`, `return`, `&&` |
| `06_expressions.qy` | 2 | 블록 표현식 |
| `07_struct.qy` | 4 | 구조체, 메서드 |
| `08_array_sort.qy` | 4 | 동적 배열, `for`, 범위 |
| `09_strings.qy` | 4 | 문자열 연결, 비교, 길이 |
| `13_word_count.qy` | 4, 5 | 파일 읽기, 단어 세기. 5단계에서 `std.fs`, `std.map`을 쓰도록 바꿨다 |
| `10_enum_match.qy` | 5 | 열거형, `match` |
| `11_option_result.qy` | 5 | `Option`, `Result`, `?`, `panic` |
| `12_generics_traits.qy` | 5 | 제네릭, 트레잇 |
| `modules/` | 5 | `import`, `export` |
| `14_json.qy` | 5 | JSON 파서: 재귀 열거형, `?`, 트레잇, `std.map` (5단계 완료 기준 프로그램) |

## 확정된 문법

[DECISIONS.md](../DECISIONS.md)에서 정한 것이다.

- 중괄호 블록, 줄바꿈으로 문장 구분
- `let` 불변, `let mut` 가변, 타입은 이름 뒤 (`let x: int = 1`)
- `fn name(a: int) => int { ... }`
- 표현식 중심: `if`, 블록, `match`가 값을 반환하고, 블록의 마지막 표현식이 블록의 값
- null 없음, `Option<T>` / `Result<T, E>`
- 모듈은 파일 단위, `import a.b`, 공개는 `export`
- 제네릭은 `<T: Trait>`
- 주석은 `//`, 진입점은 `fn main()`, 나머지 연산은 `%` (D13)
- 반복문은 `while`만 있고 무한 반복은 `while true`, 복합 대입 `+=` 등이 있다 (D14)
- 출력은 `import std.io` 뒤에 `io.print(x)`. `Display` 트레잇을 구현한 값(int, bool, str, 그리고 직접 구현한 타입)을 받는다 (D22)
- `panic("메시지")`로 프로그램을 끝낸다. 이름이 `_`로 시작하는 변수는 쓰지 않아도 경고하지 않는다 (D15)
- 구조체는 값 타입. 메서드는 `struct Point { ... } impl { ... }`, 수정은 `mut self`, 정적 메서드는 `Point.new()` (D16)
- 배열 `[int]`은 값 타입이고 늘어난다. `for x in arr`, `for i in 0..n`, `for i, x in arr`. 문자열은 바이트 단위(`len`, `slice`), 변환은 `n.to_str()` (D17)
- 열거형 변형은 `Shape.Circle(r)`, match 팔은 `패턴 => 식`을 쉼표 또는 줄바꿈으로 구분한다. 리터럴 패턴, `|`, `if` 가드를 쓸 수 있다 (D18)
- `Option`, `Result`, `?` 연산자 (D19)
- 제네릭 `fn f<T: Show>`, `struct Pair<A, B>`, 트레잇 구현 `impl Show for Point { }`, 자동 구조 비교 `==` (D20)
- 표준 라이브러리 `std.fs`, `std.env`, `std.io`, `std.map`. 입출력은 내장 함수 대신 이 모듈들로 한다 (D21)

## 임시 문법

지금은 임시로 고른 문법이 없다. 예제가 쓰는 문법은 모두 위의 확정 목록에 있다.
