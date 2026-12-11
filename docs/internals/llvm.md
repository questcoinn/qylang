# LLVM 백엔드

`qylang build --backend=llvm`은 C 코드 대신 LLVM IR을 만들고, LLVM으로 오브젝트 파일을 만든 뒤 C 컴파일러로 런타임과 함께 링크한다. 코드는 [src/codegen_llvm.cpp](../../src/codegen_llvm.cpp)에 있다. 기본 백엔드는 아직 C다. 백엔드를 고르게 된 배경은 [D4](../decisions/d04-c-backend-then-llvm.md)에 있다.

## 빌드

LLVM은 선택 사항이다. CMake가 LLVM(`LLVMConfig.cmake`)을 찾으면 LLVM 백엔드를 넣고, 찾지 못하면 C 백엔드만 넣는다. 설치 방법은 [development.md](../development.md#준비)에 있다.

- 찾으면 `QY_HAVE_LLVM`이 정의되고 `codegen_llvm.cpp`를 함께 컴파일한다.
- LLVM을 찾았어도 빼려면 `cmake -S . -B build -DQY_WITH_LLVM=OFF`로 빌드한다.
- LLVM 21로 확인했다.

## 과정

1. 고수준 IR([ir.md](ir.md))을 LLVM IR로 바꾼다.
2. `verifyModule`로 LLVM IR을 검사한다. 실패하면 컴파일러 버그다.
3. LLVM의 O2 최적화 파이프라인을 돌린다.
4. 이 기계의 대상(triple)으로 오브젝트 파일을 만든다. CPU는 `generic`이고 위치 독립 코드(PIC)다.
5. C 컴파일러로 오브젝트 파일, `qy_runtime.c`, `qy_runtime_llvm.c`를 함께 링크한다.

`--emit-llvm`은 3단계까지 한 LLVM IR을 출력한다.

## 값 표현

C 백엔드와 같은 모양이다([runtime.md](runtime.md#값-표현)).

| qylang | LLVM |
|---|---|
| `int` | `i64` |
| `bool` | `i1` |
| `()` | `i8` (자리만 차지한다) |
| `str` | `%qy_str = { ptr, i64 }` |
| `[T]` | `%qy_arr = { ptr, i64, i64 }` |
| 구조체 | 이름 있는 구조체. 필드가 없으면 `{ i8 }` |
| 힙에 두는 열거형 | `{ i32 tag, ptr }` |
| 값 안에 담는 열거형 | `{ i32 tag, [n x i64] }`. 가장 큰 변형 값이 들어가는 크기다. 변형 값이 없으면 `{ i32 }` |

- 지역 변수는 모두 함수 맨 앞의 `alloca`에 두고 0으로 채운다. LLVM의 최적화(mem2reg)가 레지스터로 옮긴다.
- `mut self` 매개변수는 호출한 쪽 값의 주소(`ptr`)로 받는다.
- qylang 함수끼리는 구조체를 값으로 주고받는다. 모두 내부 함수(internal)라 C 호출 규약을 따를 필요가 없다. `main`만 `qy_main`으로 내보낸다.
- 깊은 복사와 구조 비교는 타입마다 내부 함수를 만든다(C 백엔드의 `qy_copy_*`, `qy_eq_*`와 같다).

## 런타임 호출

런타임은 C 백엔드와 같은 `qy_runtime.c`를 쓴다. 그런데 `qy_str`, `qy_arr`, `qy_loc`를 값으로 주고받는 C 함수를 LLVM IR에서 부르려면, 플랫폼마다 다른 C 호출 규약(구조체를 레지스터 두 개로 나누는지, 숨은 포인터로 넘기는지)을 직접 맞춰야 한다.

그래서 [runtime/qy_runtime_llvm.c](../../runtime/qy_runtime_llvm.c)에 `qyl_`로 시작하는 감싸는 함수를 두었다. 이 함수들은 구조체를 모두 포인터로 받고, 결과는 첫 인자 `out`에 쓰고, `bool`은 `int64_t`로 돌려준다. 포인터와 정수는 모든 플랫폼에서 같은 방식으로 넘어가므로 LLVM 백엔드는 호출 규약을 신경 쓰지 않는다.

- 원래부터 포인터와 정수만 주고받는 함수(`qy_arr_push`, `qy_alloc`, `qy_hash_int`)는 바로 부른다.
- 정수 연산은 런타임을 부르지 않고 LLVM 명령으로 만든다. `add`, `sub`, `mul`에 `nsw`를 붙이지 않으므로 오버플로는 2의 보수로 감싼다. 나눗셈은 0이면 패닉하고, -1로 나눌 때는 `sdiv` 대신 부호만 바꿔 `INT64_MIN / -1`을 피한다.
- 패닉 위치(`qy_loc`)는 위치마다 상수 전역 변수를 두고 그 주소를 넘긴다.

## 아직 안 되는 것

- `-g`(디버그 정보)와 `--emit-c`는 C 백엔드에서만 된다.
- 런타임 호출마다 감싸는 함수를 한 번 더 거치고 값을 메모리에 내렸다 읽는다. 런타임을 LLVM 비트코드로 만들어 함께 최적화하면 없앨 수 있다.

## 성능

[bench/](../../bench/)로 C 백엔드(gcc)와 번갈아 두 번씩(각 7회) 잰 가장 빠른 실행이다. 기계는 [performance.md](performance.md#기준-수치)와 같다.

| 벤치마크 | C 백엔드 (gcc, 초) | LLVM 백엔드 (초) | 최대 메모리 (MB, C → LLVM) |
|---|---:|---:|---:|
| fib | 0.154~0.157 | 0.213~0.219 | 2.2 → 2.2 |
| json | 0.516~0.553 | 0.522~0.541 | 167~175 → 196 |
| sieve | 0.271~0.288 | 0.310~0.311 | 21.2 → 21.2 |
| sort | 0.285~0.288 | 0.306~0.309 | 37.4 → 37.2~37.4 |
| word_count | 0.759~0.827 | 0.866~0.912 | 15.1 → 16.2 |

- LLVM 백엔드가 C 백엔드보다 빠른 벤치마크는 아직 없다. json만 비슷하다.
- fib는 C 백엔드를 clang으로 컴파일했을 때(0.25초, [performance.md](performance.md#기준-수치))와 비슷하다. gcc와 LLVM의 코드 생성 차이로 보인다.
- 원인을 아직 재 보지 않았다. 런타임 호출을 거치는 문자열·배열 연산이 많은 sieve, sort, word_count가 더 느린 것은 위의 감싸는 함수 때문일 수 있다.
