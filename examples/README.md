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
| `09_strings.qy` | 4 | 문자열 연결, 비교, 길이, 글자 반복자 |
| `13_word_count.qy` | 4, 5 | 파일 읽기, 단어 세기. 5단계에서 `std.fs`, `std.map`을 쓰도록 바꿨다 |
| `10_enum_match.qy` | 5 | 열거형, `match` |
| `11_option_result.qy` | 5 | `Option`, `Result`, `?`, `panic` |
| `12_generics_traits.qy` | 5 | 제네릭, 트레잇 |
| `modules/` | 5 | `import`, `export` |
| `14_json.qy` | 5 | JSON 파서: 재귀 열거형, `?`, 트레잇, `std.map`, 글자 반복자 (5단계 완료 기준 프로그램) |

## 문법

예제가 쓰는 문법은 [언어 명세](../docs/spec/README.md)에 있다. 지금은 임시로 고른 문법이 없다.
