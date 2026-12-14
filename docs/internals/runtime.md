# 런타임

LLVM이 만든 오브젝트 파일과 함께 링크되는 C 코드다. [runtime/qy_runtime.h](../../runtime/qy_runtime.h), [runtime/qy_runtime.c](../../runtime/qy_runtime.c)에 있다. 생성된 코드는 구조체를 포인터로 넘기는 감싸는 함수([runtime/qy_runtime_llvm.c](../../runtime/qy_runtime_llvm.c))를 거쳐 부른다. 이유는 [llvm.md](llvm.md#런타임-호출)에 있다.

## 시작

C `main()`이 `GC_INIT()`을 부르고 명령줄 인자를 저장한 뒤 qylang의 `main`(`qy_main`)을 부른다.

## 메모리

- 모든 할당은 Boehm GC(`GC_MALLOC`)로 한다. 사용자는 해제하지 않는다. (D3)
- 문자열 내용처럼 포인터가 없는 데이터는 `GC_MALLOC_ATOMIC`으로 할당해 GC가 내용을 훑지 않게 한다.
- `[x; n]`(`qy_arr_fill`)은 원소의 바이트가 모두 0이면 아무것도 쓰지 않는다. 배열 내용은 `GC_MALLOC`으로 할당해 이미 0이기 때문이다. 원소가 1바이트면 `memset`, 그 밖에는 원소 하나를 쓴 뒤 채운 부분을 두 배씩 늘려 가며 복사한다. 원소마다 `memcpy`를 부르면 `[false; 20000001]`에 38ms가 걸렸다([performance.md](performance.md#최적화-기록)).

## 값 표현

| qylang | 런타임의 C 표현 |
|---|---|
| `int` | `int64_t` |
| `i8` ~ `i32`, `u8` ~ `u64` | `int8_t` ~ `int32_t`, `uint8_t` ~ `uint64_t` |
| `f32`, `f64` | `float`, `double` |
| `bool` | `bool` |
| `()` | `uint8_t` (자리만 차지한다) |
| `str` | `qy_str { const char* ptr; int64_t len; }`. 불변 UTF-8이고 널 문자로 끝나지 않을 수 있다 |
| `[T]` | `qy_arr { data, len, cap }`. 원소 타입과 상관없이 같은 모양이고 원소 크기는 함수에 따로 넘긴다. 내용은 GC 힙에 있다. `{0}`은 빈 배열이다 |
| 구조체 | C 구조체 |
| 열거형 | `{ tag, u }` 또는 `{ tag, p }` (아래 참고) |

## 열거형

열거형은 자기 자신을 값으로 담는지에 따라 두 가지로 나타낸다(D6). 어느 쪽인지는 `TypeTable::enum_boxed`([src/types.cpp](../../src/types.cpp))가 정한다. LLVM 타입은 [llvm.md](llvm.md#값-표현)에 있다.

| 열거형 | C 표현 | 예 |
|---|---|---|
| 자기 자신을 값으로 담지 않는다 | `{ tag, u }`. `u`는 변형 값들의 공용체(union)이고 값을 그 안에 바로 담는다 | `Option<int>`, `Result<(), str>`, `enum Json { Arr([Json]) }` |
| 변형 값이나 그 안의 구조체·열거형을 따라가다 자기 자신이 나온다 | `{ tag, p }`. `p`는 변형 값을 둔 GC 힙 블록의 주소다 | `enum List { Cons(int, List) }` |

- 배열은 크기가 일정한 핸들이라 배열 안의 자기 자신은 세지 않는다. 그래서 `Json`처럼 배열로만 자신을 담는 열거형은 값 안에 담는다.
- 여러 열거형이 서로를 담아 고리가 생기면 고리 안의 열거형을 모두 힙에 둔다. 그러면 크기가 정해진다.
- 변형 값은 만든 뒤 바뀌지 않으므로, 힙에 둔 열거형은 여러 값이 블록을 공유한다.

## 정수 연산

정수 연산과 `-g` 빌드의 오버플로 검사는 런타임에 없고 LLVM 명령으로 만든다([llvm.md](llvm.md#런타임-호출)).

- 문자열에서 정수 읽기(`qy_str_parse_ok`)는 타입의 비트 수와 부호를 받아 범위를 검사한다. 읽은 값은 `int64_t`의 2의 보수 비트로 돌려주고, 생성된 코드가 타입으로 자른다.

## 실수

- `qy_float_to_str`는 유효 숫자를 1개부터 늘려 가며 `%.*e`로 써 보고, `strtod`(f32는 `strtof`)로 다시 읽어 같은 값이 되는 가장 짧은 개수를 찾는다. 그다음 지수에 따라 소수점 표기나 지수 표기로 쓴다.
- 문자열에서 실수를 읽을 때(`to_f64()`)는 `qy_str_parse_float_ok`가 형식을 직접 검사한 뒤 `strtod`로 읽는다. `strtod`는 앞 공백, `0x10` 같은 16진 표기, `nan`·`infinity`도 받아서 qylang이 정한 형식보다 넓기 때문이다. `to_f32()`는 `strtof`로 바로 읽는다. `double`로 읽은 뒤 `float`로 줄이면 반올림을 두 번 해서 가장 가까운 값이 아닐 수 있다.

## 패닉

`qy_panic`은 표준 출력을 먼저 비우고, `panic: 메시지 (파일:줄:열)`을 표준 에러에 출력한 뒤 종료 코드 101로 끝낸다. 위치는 생성된 코드가 `qy_loc`으로 넘긴다. 표준 라이브러리 함수(`unwrap`, `env.exit` 등) 안의 패닉은 `qy_caller`에 저장한, 그 함수를 부른 위치를 보여 준다. lowering이 사용자 코드에서 표준 라이브러리 함수를 부르기 전에 `SetCaller`로 위치를 저장하고, 표준 라이브러리 안의 호출에서는 저장하지 않는다. 스택 트레이스는 아직 없다.

## 해시

`Hash` 트레잇의 구현이다. 정수는 splitmix64의 섞는 단계, 문자열은 FNV-1a를 쓴다.

## 입출력

`std.io`, `std.fs`, `std.env`가 부르는 내부 함수(`__qy_read_file` 등)를 구현한다. 파일 입출력이 실패하면 패닉하지 않고 에러 메시지를 저장해 두고, 표준 라이브러리가 `__qy_io_error()`로 읽어 `Result`로 바꾼다.
