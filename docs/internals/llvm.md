# LLVM 백엔드

LLVM 백엔드는 C 코드 대신 LLVM IR을 만들고, LLVM으로 오브젝트 파일을 만든 뒤 C 컴파일러로 런타임과 함께 링크한다. 코드는 [src/codegen_llvm.cpp](../../src/codegen_llvm.cpp)에 있다. 기본 백엔드이고, `--backend=c`로 C 백엔드를 고를 수 있다. 기본으로 정한 이유는 [D7](../decisions/d07-llvm-default-keep-c-backend.md)에 있다.

## 빌드

LLVM은 선택 사항이다. CMake가 LLVM(`LLVMConfig.cmake`)을 찾으면 LLVM 백엔드를 넣고, 찾지 못하면 C 백엔드만 넣는다. 설치 방법은 [development.md](../development.md#준비)에 있다.

- 찾으면 `QY_HAVE_LLVM`이 정의되고 `codegen_llvm.cpp`를 함께 컴파일한다.
- LLVM을 찾았어도 빼려면 `cmake -S . -B build -DQY_WITH_LLVM=OFF`로 빌드한다.
- Linux(x86_64)의 LLVM 21과 macOS(arm64)의 Homebrew LLVM 23으로 확인했다.
- 블록이 끝났는지는 `getTerminator()` 대신 마지막 명령으로 본다(`terminated`). LLVM 23부터 `getTerminator()`는 끝나지 않은 블록에서 `nullptr`를 돌려주지 않고 assert로 멈춘다.
- CMake에서 C 언어를 켠 뒤 LLVM을 찾는다. Homebrew LLVM 23의 `LLVMConfig.cmake`가 LibEdit을 찾으며 C 헤더를 검사해서, C가 꺼져 있으면 처음 설정할 때 실패한다.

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
| `i8` ~ `i32`, `u8` ~ `u64` | `i8` ~ `i64`. 부호는 타입에 없고 명령(`sdiv`/`udiv`, `slt`/`ult`, `sext`/`zext`)이 정한다 |
| `f32`, `f64` | `float`, `double`. 비교는 ordered(`fcmp olt` 등), `!=`는 `oeq`의 부정이라 NaN에서 참이다. 실수 → 정수는 `llvm.fptosi.sat`, `llvm.fptoui.sat` |
| `bool` | `i1` |
| `()` | `i8` (자리만 차지한다) |
| `str` | `%qy_str = { ptr, i64 }` |
| `[T]` | `%qy_arr = { ptr, i64, i64 }` |
| 구조체 | 이름 있는 구조체. 필드가 없으면 `{ i8 }` |
| 힙에 두는 열거형 | `{ i32 tag, ptr }` |
| 값 안에 담는 열거형 | `{ i32 tag, [n x i64] }`. 가장 큰 변형 값이 들어가는 크기다. 변형 값이 없으면 `{ i32 }` |

- 지역 변수는 모두 함수 맨 앞의 `alloca`에 두고 0으로 채운다. LLVM의 최적화(mem2reg)가 레지스터로 옮긴다.
- `mut self`와 `mut` 매개변수는 호출한 쪽 값의 주소(`ptr`)로 받는다.
- qylang 함수끼리는 구조체를 값으로 주고받는다. 모두 내부 함수(internal)라 C 호출 규약을 따를 필요가 없다. `main`만 `qy_main`으로 내보낸다.
- 깊은 복사와 구조 비교는 타입마다 내부 함수를 만든다(C 백엔드의 `qy_copy_*`, `qy_eq_*`와 같다).

## 런타임 호출

런타임은 C 백엔드와 같은 `qy_runtime.c`를 쓴다. 그런데 `qy_str`, `qy_arr`, `qy_loc`를 값으로 주고받는 C 함수를 LLVM IR에서 부르려면, 플랫폼마다 다른 C 호출 규약(구조체를 레지스터 두 개로 나누는지, 숨은 포인터로 넘기는지)을 직접 맞춰야 한다.

그래서 [runtime/qy_runtime_llvm.c](../../runtime/qy_runtime_llvm.c)에 `qyl_`로 시작하는 감싸는 함수를 두었다. 이 함수들은 구조체를 모두 포인터로 받고, 결과는 첫 인자 `out`에 쓰고, `bool`은 `int64_t`로 돌려준다. 포인터와 정수는 모든 플랫폼에서 같은 방식으로 넘어가므로 LLVM 백엔드는 호출 규약을 신경 쓰지 않는다.

- 원래부터 포인터와 정수만 주고받는 함수(`qy_arr_push`, `qy_alloc`, `qy_hash_int`)는 바로 부른다.
- 자주 쓰는 연산 두 가지는 런타임을 부르지 않고 LLVM IR로 바로 만든다. 감싸는 함수를 거치는 비용이 벤치마크에서 가장 컸던 곳이다.
  - 배열 인덱스: 인덱스를 길이와 부호 없이 비교하고(음수도 함께 걸러진다), 벗어났을 때만 `qyl_panic_index`를 부른다. 패닉 함수에는 `cold`를 붙여 LLVM이 그 분기를 드문 길로 다룬다.
  - 문자열 `==`: 길이가 같고 0이 아닐 때만 `memcmp`를 부른다. 빈 문자열의 포인터는 null일 수 있어서 길이 0은 따로 거른다.
- 정수 연산은 런타임을 부르지 않고 LLVM 명령으로 만든다. `add`, `sub`, `mul`에 `nsw`를 붙이지 않으므로 오버플로는 2의 보수로 감싼다. 나눗셈은 0이면 패닉하고, 부호 있는 정수를 -1로 나눌 때는 `sdiv` 대신 부호만 바꿔 최솟값 / -1을 피한다. 부호 없는 정수는 `udiv`, `urem`이다.
- `-g` 빌드의 오버플로 검사는 `llvm.sadd.with.overflow` 같은 내장 함수로 한다. 넘친 표시가 서면 패닉 블록으로 간다. 검사할 연산은 lowering이 IR의 `checked`로 표시한다([ir.md](ir.md)).
- 패닉 위치(`qy_loc`)는 위치마다 상수 전역 변수를 두고 그 주소를 넘긴다.

## 디버그 정보

`-g`면 LLVM의 `DIBuilder`로 DWARF 디버그 정보를 넣고, LLVM 최적화(IR과 기계어 모두)를 끈다. gdb에서 qylang 이름으로 함수와 변수를 본다.

- 줄: IR 문장마다 그 위치(`ir::Stmt::loc`)를 다음 명령들의 위치로 단다([pipeline.md](pipeline.md#디버그-정보)). 지역 변수를 준비하는 함수 첫머리 명령에는 줄을 달지 않는다. 그래야 함수 중단점이 매개변수를 다 받은 뒤 첫 문장에 걸린다.
- 함수: qylang 이름(`fib`, `Counter.bump`, `first<int>`)으로 넣는다. 링크 이름(`qyf3_fib`)은 넣지 않는다. 넣으면 gdb가 함수를 링크 이름으로 보여 주고 찾는다. `main`은 런타임의 C `main`과 이름이 같아 호출 스택에 둘 다 보인다.
- 변수: 이름 있는 지역 변수와 매개변수만 넣는다. 임시 변수는 넣지 않는다. 변수가 선언된 줄은 IR에 없어서, 모든 변수가 함수 전체에서 보인다. 같은 이름의 변수가 둘이면 gdb는 하나만 보여 준다.
- 언어는 C로 표시한다. gdb가 `p p.x`, `p *nums.data@nums.len` 같은 C 식으로 값을 읽는다.
- 타입:

| qylang | gdb에서 보이는 모양 |
|---|---|
| `int`, `bool` | `int`, `bool` |
| `i8` ~ `u64` | 같은 이름의 정수 |
| `f32`, `f64` | 같은 이름의 실수 |
| `str` | `{ptr = "...", len = n}` |
| `[T]` | `{data, len, cap}`. 원소는 `p *v.data@v.len`으로 본다 |
| 구조체 | 필드 이름 그대로 |
| 열거형 | `{tag = 변형 이름, payload = ...}`. 변형 값은 바이트(`u64` 배열이나 포인터)로만 보인다 |

## 아직 안 되는 것

- `--emit-c`는 C 백엔드에서만 된다. 백엔드를 고르지 않고 주면 C 백엔드를 쓴다.
- 나머지 런타임 호출은 감싸는 함수를 한 번 더 거치고 값을 메모리에 내렸다 읽는다. 런타임을 LLVM 비트코드로 만들어 함께 최적화하면 없앨 수 있다.

## 성능

[bench/](../../bench/)로 C 백엔드(gcc)와 번갈아 두 번씩(각 7회) 잰 가장 빠른 실행이다. 기계는 [performance.md](performance.md#기준-수치)와 같다.

| 벤치마크 | C 백엔드 (gcc, 초) | LLVM 백엔드 (초) | 최대 메모리 (MB, C → LLVM) |
|---|---:|---:|---:|
| fib | 0.158 | 0.214~0.216 | 2.2 → 2.1~2.2 |
| json | 0.546~0.558 | 0.547~0.552 | 167 → 191 |
| sieve | 0.275~0.283 | 0.190~0.196 | 21.2 → 21.2 |
| sort | 0.287~0.291 | 0.171~0.173 | 37.4 → 37.2~49.6 |
| word_count | 0.792~0.847 | 0.693~0.720 | 15.1 → 14.3~15.8 |

- sieve, sort, word_count는 LLVM 백엔드가 12~40% 빠르다. 배열 인덱스와 문자열 비교를 IR로 바로 만든 뒤부터다(그 전에는 sieve 0.31초, sort 0.31초, word_count 0.87초로 C보다 느렸다). C 백엔드는 같은 검사를 런타임 함수 `qy_arr_at` 호출로 한다.
- json은 같다.
- fib는 LLVM 백엔드가 35% 느리다. 같은 C 코드를 clang으로 컴파일해도 0.23초로 LLVM 백엔드와 같아서, qylang이 아니라 gcc와 LLVM의 차이다. gcc는 `-O2`에서 재귀 호출 하나를 반복문으로 바꾼다.
- json의 최대 메모리는 LLVM 백엔드가 14% 많다. 원인은 아직 모른다. 할당하는 양은 같으므로, 스택에 남은 지난 값을 보수적 GC가 살아 있는 포인터로 보는 것일 수 있다.
- 원인은 perf로 쟀다. 사용법은 [performance.md](performance.md#프로파일링)에 있다.
