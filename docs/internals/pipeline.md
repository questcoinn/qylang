# 컴파일 과정

`qylang build foo.qy`는 소스를 LLVM IR로 바꾸고 LLVM으로 오브젝트 파일을 만든 뒤, 시스템 C 컴파일러로 런타임과 함께 링크한다([llvm.md](llvm.md)). `--backend=c`이면, 또는 LLVM 없이 빌드한 qylang이면 LLVM 대신 C 코드를 만들어 C 컴파일러로 컴파일한다([D7](../decisions/d07-llvm-default-keep-c-backend.md)). 아래 그림은 C 백엔드의 과정이다. LLVM 백엔드는 `codegen_c` 자리에 `codegen_llvm`이 들어간다. 이 문서는 각 단계가 무엇을 하고 어느 파일에 있는지 적는다.

```
소스(.qy) ─ lexer ─ parser ─ sema ─ lower ─ codegen_c ─ C 코드 ─ cc ─ 실행 파일
            토큰     AST    타입이   IR                         + runtime/qy_runtime.c
                            붙은 AST                            + libgc
```

| 단계 | 파일 | 하는 일 |
|---|---|---|
| 모듈 읽기 | [src/driver.cpp](../../src/driver.cpp) | 처음 파일과 prelude, `import`한 모듈을 모두 읽고 파싱한다 |
| 어휘 분석 | [src/lexer.cpp](../../src/lexer.cpp) | 토큰과 소스 위치를 만든다. 문장을 끝내는 줄바꿈 토큰을 넣는다 |
| 구문 분석 | [src/parser.cpp](../../src/parser.cpp) | AST를 만든다. 문장·선언은 재귀 하향, 식은 Pratt 파싱 |
| 의미 분석 | [src/sema.cpp](../../src/sema.cpp) | 이름 해석, 타입 검사와 추론, `match` 검사, 경고, 이름 제안 |
| IR 변환 | [src/lower.cpp](../../src/lower.cpp) | AST를 고수준 IR로 바꾼다. 단형화와 값 복사를 여기서 한다 ([ir.md](ir.md)) |
| C 코드 생성 | [src/codegen_c.cpp](../../src/codegen_c.cpp) | IR을 C 코드로 출력한다 |
| LLVM 코드 생성 | [src/codegen_llvm.cpp](../../src/codegen_llvm.cpp) | 기본 백엔드. IR을 LLVM IR로 바꾸고 오브젝트 파일을 만든다 ([llvm.md](llvm.md)) |
| C 컴파일 | [src/driver.cpp](../../src/driver.cpp) | C 컴파일러를 불러 런타임, GC와 함께 링크한다 |

## 모듈 읽기

- 처음 컴파일한 파일에서 시작해 `import`를 따라가며 필요한 모듈을 모두 읽는다. `import geometry.point`는 처음 파일의 폴더 기준 `geometry/point.qy`, `import std.map`은 표준 라이브러리 폴더의 `map.qy`다.
- 모든 모듈은 `std/prelude.qy`를 가져오기 없이 쓴다.
- 표준 라이브러리 폴더는 빌드할 때 CMake가 `QY_STD_DIR`로 정하고, 실행할 때 환경 변수 `QY_STD`로 바꿀 수 있다.
- 문법 에러가 있으면 AST가 불완전하므로 의미 분석을 하지 않는다.

## 의미 분석

[src/sema.cpp](../../src/sema.cpp)가 AST에서 "sema가 채움" 표시가 있는 필드(타입, 지역 변수 번호 등)를 채운다. `lower`는 이 정보를 믿고 IR을 만든다.

- 함수 시그니처를 먼저 모은다. 그래서 함수를 선언 순서와 상관없이 부를 수 있다.
- 반환 타입을 추론하는 함수([명세](../spec/control-flow.md#함수))는 다른 함수보다 먼저, 불리는 함수가 부르는 함수보다 먼저 오도록 검사한다(`inference_order`). 이런 함수는 같은 모듈에서 이름으로만 부를 수 있어서, 본문에서 호출하는 이름만 모으면 순서를 정할 수 있다. 순서를 정하다 순환을 만나면 그 순환의 함수마다 에러를 내고 반환 타입을 Error로 둔다. 검사할 때는 반환 타입을 추론 변수로 두고 `return`, `?`, 마지막 식과 맞춘다. 검사가 끝나면 실제 타입으로 바꾸므로 부르는 쪽은 적은 반환 타입과 똑같이 쓴다.
- 변수 이름을 지역 변수 번호로 해석하고, 모든 식의 타입을 계산하고 검사한다.
- `break`/`continue` 위치, `return` 값, 함수 끝의 값, `main` 시그니처를 검사한다.
- 여러 모듈의 선언이 AST의 `Program` 하나에 모두 들어가고, 선언마다 속한 모듈을 적어 둔다.
- 에러를 모아 두었다가 한꺼번에 출력한다. 에러가 하나라도 있으면 경고는 버린다.
- 에러가 없으면 경고 개수를, 있으면 `aborting due to N errors`를 출력하고 멈춘다.
- 에러 메시지 형식과 열 계산은 [src/diagnostic.cpp](../../src/diagnostic.cpp)에 있다. 열은 글자 단위로 센다.

## 타입 표현

[src/types.hpp](../../src/types.hpp)의 `Type`은 종류(kind)와 번호(id)로 이루어진 작은 값이다. 기본 타입은 번호가 없고, 나머지 번호가 가리키는 정보는 전역 `type_table()`에 있다.

| 종류 | 번호가 가리키는 것 |
|---|---|
| `Struct`, `Enum` | 인스턴스. 선언과 타입 인자의 조합이다(`Pair<int, str>`) |
| `Array` | 원소 타입 |
| `Param` | 지금 검사하는 제네릭 선언의 타입 매개변수 |
| `Var` | 타입 추론 변수. 의미 분석 중에만 쓰고, 함수 검사가 끝나면 실제 타입으로 바꾼다 |

정수 리터럴의 타입은 "정수여야 하는 변수", 실수 리터럴은 "실수여야 하는 변수"로 시작한다(`TypeTable::mark_num`). 이 변수는 같은 종류의 타입이나 다른 변수와만 맞출 수 있고, 함수 검사가 끝날 때까지 정해지지 않으면 `int`나 `f64`가 된다. 리터럴이 타입 범위 안에 있는지는 타입이 모두 정해진 뒤에 검사한다. 메서드를 부르는 값처럼 타입을 바로 알아야 하는 곳에서는 그 자리에서 `int`로 정한다.

같은 조합은 같은 번호를 쓰므로 두 타입이 같은지는 kind와 id만 비교하면 된다.

## 단형화

제네릭 함수와 타입은 쓰인 타입 인자마다 따로 만든다. `lower`가 `main`에서 시작해 부르는 함수 인스턴스(함수 + 타입 인자)를 차례로 만든다. 함수 안의 모든 타입은 타입 매개변수를 실제 타입으로 바꿔 쓰고, 트레잇 메서드 호출은 실제 타입의 구현으로 바꾼다.

## C 코드 생성

이름 규칙 ([src/codegen_c.cpp](../../src/codegen_c.cpp) 맨 위 주석):

| qylang | C |
|---|---|
| 함수 `main` | `qy_main` (런타임의 C `main()`이 부른다) |
| 그 밖의 함수 (IR 번호 3) | `qyf3_이름`, 예: `qyf3_Point_dist2` |
| 구조체 (번호 2) | `qys2_Point`, 필드 `x` → `f_x` |
| 열거형 (번호 5) | `qye5_Shape` = `{tag, u}` 또는 `{tag, p}` ([runtime.md](runtime.md#열거형)), 변형 k의 값 → `qyev5_k`, 공용체 멤버 `u.vk` |
| 매개변수 `n` | `p_n` (`mut self`와 `mut` 매개변수는 포인터 `p_self`, `p_n`) |
| 변수 `x` (번호 3) | `v3_x` |
| 임시 변수 (번호 7) | `t7` |

- 배열이 든 타입마다 깊은 복사 함수(`qy_copy_*`)를, `==`로 비교하는 타입마다 비교 함수(`qy_eq_*`)를 만든다.
- `()` 값은 `uint8_t`로 담고, 반환 타입이 `()`인 함수는 `void`다.
- 배열 원소에 접근할 때는 원소 타입으로 캐스팅한다.
- 지역 변수는 모두 함수 맨 앞에서 0으로 초기화해 선언한다. IR의 변수 번호가 함수 안에서 유일하므로 C의 블록 범위를 신경 쓰지 않아도 된다. 쓰지 않는 변수에는 `QY_UNUSED`를 붙여 C 컴파일러 경고를 끈다.
- 생성된 C 코드는 `-Wall -Wextra -Wpedantic`에서 경고가 없어야 한다.

## 디버그 정보

`-g`로 빌드하면 qylang 소스의 줄을 디버그 정보(DWARF)에 넣는다. LLVM 백엔드는 LLVM의 `DIBuilder`로 직접 넣는다([llvm.md](llvm.md#디버그-정보)). 아래는 두 백엔드가 함께 쓰는 위치 정보와 C 백엔드의 방식이다.

- IR 문장마다 그 문장을 만든 qylang 문장이나 식의 위치(`ir::Stmt::loc`)가 있다. `lower`가 문장, 블록의 마지막 식, 함수 본문의 마지막 식을 내릴 때 그 위치를 단다.
- `match`는 갈래를 검사하는 문장에 그 갈래의 위치를 단다. 그래야 디버거에서 한 줄씩 실행할 때 검사하는 갈래의 줄에 멈춘다.

C 백엔드는 생성된 C 코드에 `#line 줄 "파일.qy"` 지시어를 넣는다. 그러면 C 컴파일러가 디버그 정보(DWARF)에 C 줄 대신 qylang 줄을 적는다.

- 코드 생성기는 문장마다 `#line`을 다시 쓴다. `#line` 뒤의 C 줄은 하나씩 다음 qylang 줄로 세어지기 때문이다.
- 함수 이름 줄에도 `#line`을 넣고, 지역 변수 선언은 함수 이름과 같은 C 줄에 쓴다. 선언을 여러 줄에 쓰면 그 줄들이 qylang의 다음 줄로 잡혀 중단점이 엉뚱한 곳에 걸린다.
- `-g`가 없으면 `#line`을 넣지 않는다. 생성된 C 코드를 읽기 쉽고, C 컴파일 에러가 C 파일의 줄을 가리킨다.

## 드라이버

- C 코드를 임시 파일에 쓰고 C 컴파일러를 `-std=c11 -O2`로 부른다. `-g`면 `-O0 -g`로 부른다. C 컴파일러는 환경 변수 `QY_CC`, 없으면 PATH의 `cc`다. `QY_CC`에는 실행 파일 하나만 쓰고 인자는 붙일 수 없다.
- C 컴파일러가 실패하면 생성된 C 파일을 지우지 않고 경로를 알려 준다.
- Boehm GC는 정적 라이브러리(`libgc.a`)가 있으면 그것으로 링크해, 만든 실행 파일이 GC 패키지 없이도 돌게 한다. Linux에서는 `-lpthread`를 함께 넘긴다. GC 위치는 빌드할 때 CMake가 찾는다.
- `--emit-ir`은 IR을, `--emit-c`는 C 코드를, `--emit-llvm`은 LLVM IR을 출력하고 실행 파일은 만들지 않는다.
- 백엔드는 `--backend`로 고른다. 고르지 않으면 LLVM이고, `--emit-c`를 주었거나 LLVM 없이 빌드했으면 C다.
- LLVM 백엔드도 `-g`면 LLVM 최적화를 끄고, 런타임을 `-O0 -g`로 컴파일한다.
- LLVM 백엔드는 LLVM이 만든 오브젝트 파일을 C 컴파일러로 `qy_runtime.c`, `qy_runtime_llvm.c`와 함께 링크한다.
