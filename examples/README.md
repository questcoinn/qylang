# qylang 예제 프로그램

이 폴더의 예제는 qylang이 어떻게 생겼는지 보여 주는 목표 코드다. 아직 컴파일되지 않는다. 각 파일 첫 줄에 이 예제가 동작해야 하는 단계를, 맨 아래 주석에 기대 출력을 적었다. 해당 단계에 들어가면 예제를 `tests/run/`으로 옮겨 테스트로 쓴다.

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
| `13_word_count.qy` | 4~5 | 파일 읽기, 단어 세기 (4단계 완료 기준 프로그램) |
| `10_enum_match.qy` | 5 | 열거형, `match` |
| `11_option_result.qy` | 5 | `Option`, `Result`, `?`, `panic` |
| `12_generics_traits.qy` | 5 | 제네릭, 트레잇 |
| `modules/` | 5 | `import`, `export` |

## 확정된 문법

[DECISIONS.md](../DECISIONS.md)에서 정한 것이다.

- 중괄호 블록, 줄바꿈으로 문장 구분
- `let` 불변, `let mut` 가변, 타입은 이름 뒤 (`let x: int = 1`)
- `fn name(a: int) => int { ... }`
- 표현식 중심: `if`, 블록, `match`가 값을 반환하고, 블록의 마지막 표현식이 블록의 값
- null 없음, `Option<T>` / `Result<T, E>`
- 모듈은 파일 단위, `import a.b`, 공개는 `export`
- 제네릭은 `<T: Trait>`
- 주석은 `//`, 진입점은 `fn main()`, 출력은 내장 함수 `print(x)`, 나머지 연산은 `%` (D13)
- `print`는 int, bool, str을 받는다. 반복문은 `while`만 있고 무한 반복은 `while true`, 복합 대입 `+=` 등이 있다 (D14)
- `panic("메시지")`로 프로그램을 끝낸다. 이름이 `_`로 시작하는 변수는 쓰지 않아도 경고하지 않는다 (D15)

## 임시 문법 (아직 정하지 않음)

예제를 쓰려고 임시로 고른 것이다. 해당 단계에서 다시 정하고, 정하면 DECISIONS.md에 항목을 추가한다.

| 항목 | 예제에서 쓴 형태 | 정할 단계 |
|---|---|---|
| `for` 반복문 | `for x in arr { }`, `for i in 0..n { }` | 4 |
| 문자열 타입 이름 | `str` | 4 |
| 배열 | 타입 `[int]`, 리터럴 `[1, 2]`, `arr.len()`, `arr.push(x)` | 4 |
| 배열 의미론 | 참조 타입(함수에 넘기면 같은 배열을 수정). 불변 `let` 배열에 `push`를 허용할지 미정 | 4 |
| 구조체 의미론 | 값 타입인지 참조 타입인지 미정 | 4 |
| 메서드 | `impl Point { fn f(self) ... }` | 4 |
| 숫자 → 문자열 | `n.to_str()` | 4 |
| 열거형 변형 접근 | `Shape.Circle(r)` (모듈 경로와 같은 `.` 사용) | 5 |
| `match` 팔 | `패턴 => 표현식,`, 와일드카드 `_` | 5 |
| 트레잇 구현 | `impl Show for Point { }` | 5 |
| 표준 라이브러리 | `std.fs`, `std.env` 모듈 | 4~5 |
