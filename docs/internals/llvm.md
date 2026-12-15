# LLVM 백엔드

qylang의 유일한 백엔드다. 고수준 IR을 LLVM IR로 바꾸고, LLVM으로 오브젝트 파일을 만든 뒤 C 컴파일러로 런타임과 함께 링크한다. 코드는 [src/codegen_llvm.cpp](../../src/codegen_llvm.cpp)에 있다. 처음에 함께 두었던 C 백엔드를 없앤 이유는 [D9](../decisions/d09-llvm-only-remove-c-backend.md)에 있다.

## 빌드

LLVM 23.1이 빌드에 꼭 필요하다. 버전을 하나로 고정한 이유는 [D10](../decisions/d10-pin-llvm-23.md)에, 설치 방법은 [development.md](../development.md#준비)에 있다. CMake가 LLVM 23.1(`LLVMConfig.cmake`)을 찾지 못하면 설정 단계에서 멈춘다.

- Linux(x86_64)의 LLVM 23(apt.llvm.org)과 macOS(arm64)의 Homebrew LLVM 23으로 확인했다.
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

런타임이 C로 다루는 모양과 같다([runtime.md](runtime.md#값-표현)).

| qylang | LLVM |
|---|---|
| `int` | `i64` |
| `i8` ~ `i32`, `u8` ~ `u64` | `i8` ~ `i64`. 부호는 타입에 없고 명령(`sdiv`/`udiv`, `slt`/`ult`, `sext`/`zext`)이 정한다 |
| `f32`, `f64` | `float`, `double`. 비교는 ordered(`fcmp olt` 등), `!=`는 `oeq`의 부정이라 NaN에서 참이다. 실수 → 정수는 `llvm.fptosi.sat`, `llvm.fptoui.sat` |
| `bool` | `i1` |
| `()` | `i8` (자리만 차지한다) |
| `str` | `%qy_str = { ptr, i64 }` |
| `[T]` | `%qy_arr = { ptr, i64, i64 }` |
| 함수 값 | `%qy_fn = { ptr, ptr }`. 함수 포인터와 환경 포인터 (아래 [함수 값](#함수-값)) |
| 구조체 | 이름 있는 구조체. 필드가 없으면 `{ i8 }` |
| 힙에 두는 열거형 | `{ i32 tag, ptr }` |
| 값 안에 담는 열거형 | `{ i32 tag, [n x i64] }`. 가장 큰 변형 값이 들어가는 크기다. 변형 값이 없으면 `{ i32 }` |

- 지역 변수는 모두 함수 맨 앞의 `alloca`에 두고 0으로 채운다. LLVM의 최적화(mem2reg)가 레지스터로 옮긴다.
- `mut self`와 `mut` 매개변수는 호출한 쪽 값의 주소(`ptr`)로 받는다.
- qylang 함수끼리는 구조체를 값으로 주고받는다. 모두 내부 함수(internal)라 C 호출 규약을 따를 필요가 없다. `main`만 `qy_main`으로 내보낸다.
- 깊은 복사와 구조 비교는 타입마다 내부 함수를 만든다.

## 함수 값

함수 값은 {함수 포인터, 환경 포인터}다. 함수 포인터가 가리키는 함수는 환경 포인터를 첫 인자로 더 받는다. 지금은 바깥 변수를 잡는 함수가 없어 환경이 늘 null이다. 나중에 클로저를 넣어도 같은 타입에 담고 같은 방법으로 부르게 하려고 지금부터 두 칸을 둔다.

- 함수를 값으로 쓰면 그 함수의 입구 함수(`qyf1_double.value`)를 하나 만든다. 환경 인자를 받아 버리고 원래 함수를 부른다. 함수 값을 쓰지 않는 직접 호출은 원래 함수를 그대로 부르므로 인자가 늘지 않는다. 입구 함수는 O2에서 원래 함수를 안에 펼쳐 호출이 한 번 더 생기지 않는다.
- 함수 값을 부를 때는 함수 타입(`FnSig`)에서 LLVM 함수 타입을 만든다. `mut` 매개변수는 `ptr`, 반환 타입이 `()`이면 `void`로, 함수를 선언할 때와 같은 규칙이다.
- 디버그 정보에서는 `{fn, env}` 두 포인터로 보인다.

## 런타임 호출

런타임은 C로 쓴 `qy_runtime.c`다. 그런데 `qy_str`, `qy_arr`, `qy_loc`를 값으로 주고받는 C 함수를 LLVM IR에서 부르려면, 플랫폼마다 다른 C 호출 규약(구조체를 레지스터 두 개로 나누는지, 숨은 포인터로 넘기는지)을 직접 맞춰야 한다.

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
- 호출 경로: 표준 라이브러리가 아닌 함수는 첫머리에서 `qy_trace`에 프레임을 넣고, `call`마다 그 앞에서 부르는 위치를 쓰며, `ret`마다 그 앞에서 깊이를 줄인다([runtime.md](runtime.md#패닉)). 부르는 위치는 IR 문장의 위치이고, lowering이 호출 문장에 호출식의 위치(메서드면 메서드 이름)를 단다.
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

- 나머지 런타임 호출은 감싸는 함수를 한 번 더 거치고 값을 메모리에 내렸다 읽는다. 런타임을 LLVM 비트코드로 만들어 함께 최적화하면 없앨 수 있다.
