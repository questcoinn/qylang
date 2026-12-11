# 런타임

생성된 C 코드와 함께 컴파일되는 C 코드다. [runtime/qy_runtime.h](../../runtime/qy_runtime.h), [runtime/qy_runtime.c](../../runtime/qy_runtime.c)에 있다. 생성된 C 코드는 `qy_runtime.h`만 include 한다.

## 시작

C `main()`이 `GC_INIT()`을 부르고 명령줄 인자를 저장한 뒤 qylang의 `main`(`qy_main`)을 부른다.

## 메모리

- 모든 할당은 Boehm GC(`GC_MALLOC`)로 한다. 사용자는 해제하지 않는다. (D3)
- 문자열 내용처럼 포인터가 없는 데이터는 `GC_MALLOC_ATOMIC`으로 할당해 GC가 내용을 훑지 않게 한다.

## 값 표현

| qylang | C 표현 |
|---|---|
| `int` | `int64_t` |
| `bool` | `bool` |
| `()` | `uint8_t` (자리만 차지한다) |
| `str` | `qy_str { const char* ptr; int64_t len; }`. 불변 UTF-8이고 널 문자로 끝나지 않을 수 있다 |
| `[T]` | `qy_arr { data, len, cap }`. 원소 타입과 상관없이 같은 모양이고 원소 크기는 함수에 따로 넘긴다. 내용은 GC 힙에 있다. `{0}`은 빈 배열이다 |
| 구조체 | C 구조체 |
| 열거형 | `{ tag, p }` (아래 참고) |

## 열거형

열거형 값은 태그와, 변형이 담은 값을 둔 GC 힙 블록의 주소로 이루어진다. 자기 자신을 담는 열거형도 크기가 정해진다. 변형 값은 만든 뒤 바뀌지 않으므로 여러 값이 블록을 공유한다.

그래서 `Some(n)`, `Ok(())`처럼 작은 값도 만들 때마다 힙 할당이 한 번 생긴다. 성능에 주는 영향은 [performance.md](performance.md)에 있다.

## 정수 연산

부호 있는 정수 오버플로가 C의 미정의 동작이 되지 않도록 `qy_add` 같은 함수가 부호 없는 정수로 계산한다. 나눗셈·나머지 함수는 0으로 나누기와 `INT64_MIN / -1`을 따로 처리한다.

## 패닉

`qy_panic`은 표준 출력을 먼저 비우고, `panic: 메시지 (파일:줄:열)`을 표준 에러에 출력한 뒤 종료 코드 101로 끝낸다. 위치는 생성된 코드가 `qy_loc`으로 넘긴다. prelude 함수(`unwrap` 등) 안의 패닉은 `qy_caller`에 저장한, 그 함수를 부른 위치를 보여 준다. 스택 트레이스는 아직 없다.

## 해시

`Hash` 트레잇의 구현이다. 정수는 splitmix64의 섞는 단계, 문자열은 FNV-1a를 쓴다.

## 입출력

`std.io`, `std.fs`, `std.env`가 부르는 내부 함수(`__qy_read_file` 등)를 구현한다. 파일 입출력이 실패하면 패닉하지 않고 에러 메시지를 저장해 두고, 표준 라이브러리가 `__qy_io_error()`로 읽어 `Result`로 바꾼다.
