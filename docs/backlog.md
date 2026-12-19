# 남은 일

해 볼 만한 일을 주제별로 모았다. 자세한 내용이 다른 문서에 있으면 링크만 두고, 이 문서에만 있는 내용은 여기에 다 쓴다.

일을 마치면 여기서 지운다. 규칙은 [명세](spec/)에, 구현 방식은 [내부 구조](internals/)에 쓴다.

## 언어

- **반복자를 더 반영하기:** 글자와 그 바이트 위치(`s.iter_char_indices()`. 바이트 위치로 `slice`할 수 있다), 맵의 키와 값(`m.iter_keys()`). 이름은 [관례](spec/data.md#문자열)대로 `iter_`로 시작한다. 맵 반복자는 `Map<K, V>`처럼 제네릭 타입의 반복자라 아래 "제네릭 타입에 트레잇 구현"이 먼저 필요하다.
  - **정할 것:** 글자와 위치를 함께 주는 방법. qylang에는 튜플이 없고 반복자 `for`는 변수를 하나만 받는다.
    - `iter_char_indices()`가 위치와 글자를 담은 prelude 구조체(`CharAt { pos: int, c: str }` 같은)를 준다. 글자마다 위치가 필요한 코드에서 편하다
    - `CharIter`에 다음 글자의 바이트 위치를 묻는 메서드를 둔다. 새 타입이 없고, 읽은 구간을 `slice` 한 번으로 잘라 낼 수 있다. 글자를 `+=`로 모으는 JSON 예제 파서는 바이트 파서보다 약 2.5배 느린데(0.69초와 0.27초), 구간을 한 번에 잘라 내면 글자마다 부르는 `+=`가 없어진다. `CharIter`의 필드 `pos`와 이름이 겹친다
- **메서드와 변형 생성자를 값으로:** 지금은 최상위 함수만 값으로 쓸 수 있다([함수 값](spec/control-flow.md#함수-값)). `Point.sum`은 `fn(Point) => int`, `Some`은 `fn(T) => Option<T>`가 된다. `Point.sum`이 정적 메서드 호출과 같은 모양이라 따로 정한다. 기본 타입 메서드(`int.to_str`)도 함께 본다.
- **익명 함수와 캡처(클로저):** 식 안에서 함수를 만들고, 바깥 지역 변수를 쓸 수 있게 한다.
  - **정할 것:**
    - 문법: `fn(n: int) => int { n + 1 }`처럼 선언과 같은 모양으로 쓸지, 매개변수 타입을 생략하고 넘기는 자리에서 추론할지
    - 캡처 규칙: 값 타입 의미론([types.md](spec/types.md#값-타입-의미론))에 맞춰 만들 때 복사할지. 복사하면 클로저 안에서 바깥 `let mut` 변수를 바꿔도 바깥에는 보이지 않는다. 바꾸는 캡처를 아예 막을지 정한다
    - 함수 값 비교: 지금 함수 값은 비교할 수 없다([control-flow.md](spec/control-flow.md#함수-값)). 비교를 넣는다면 클로저는 "같은 함수"의 뜻(가리키는 함수가 같은지, 잡은 값까지 같은지)을 정해야 한다
    - 표현은 함수 값과 같은 {함수 포인터, 환경} 쌍으로 정해 두었다([llvm.md](internals/llvm.md#함수-값)). 환경을 GC로 할당하고 잡은 값을 담는다
- **상수 선언 문법:** 지금은 상수를 선언할 방법이 없다. 쓸 곳: `inf`·`NaN`(지금은 `0.0 / 0.0`처럼 계산으로만 만든다), JSON 예제의 바이트 값(`const QUOTE = 34`). 새 문법이라 에디터 문법(VS Code, tree-sitter)도 고쳐야 한다.
- **모듈에 정의한 상수의 `import`, `export`:** 다른 모듈의 상수를 `math.INF`처럼 쓰거나 `import std.math.{INF}`로 골라 가져온다. 함수·타입과 같은 공개 범위 규칙을 따를지 정한다([modules.md](spec/modules.md)).
- **속성 `@generic`, `@allow(unused)`, `@deprecated`:** [속성](spec/syntax.md#속성) 문법은 있고 정의된 속성이 없다. `@inline`은 넣지 않는다. 함수를 펼칠지는 LLVM이 정한다.
  - `@generic(T)`: 제네릭 타입에 트레잇을 구현할 때 타입 매개변수를 적는다(아래 "제네릭 타입에 트레잇 구현").
  - `@allow(unused)`: 붙인 선언 안에서 쓰지 않는 변수·매개변수 경고를 끈다([diagnostics.md](spec/diagnostics.md#경고)).
  - `@deprecated("설명")`: 붙인 선언을 쓰는 곳에 경고를 낸다.
  - 첫 속성을 넣을 때 같은 속성을 한 선언에 두 번 붙이면 에러로 한다. 지금은 모든 속성이 모르는 속성 에러라 이 규칙을 시험할 수 없다.
- **제네릭 타입에 트레잇 구현:** `impl Show for Pair<int, str>`는 에러다. 배열과 `()`에도 구현할 수 없다([generics.md](spec/generics.md#트레잇)).
  - 범위: 타입 인자를 정한 타입(`Pair<int, str>`)과 모든 타입 인자(`Box<T>`)에 구현한다. 배열과 `()`는 넣지 않는다.
  - 트레잇 구현의 문법을 `for 타입 impl 트레잇 { }`으로 바꾸고 `impl 트레잇 for 타입`은 없앤다. 타입이 앞, `impl`이 뒤라 구조체에 붙은 `impl { }`과 같은 순서로 읽힌다. 붙은 `impl { }`은 그대로 둔다.
  - 타입 매개변수는 `@generic` 속성으로 적는다. `impl<T>`처럼 따로 선언하는 자리를 두지 않고, 대상 타입에 쓴 이름이 매개변수인지 기존 타입인지 헷갈리지 않게 한다(`Box<Strng>` 같은 오타가 조용히 "모든 타입에 대한 구현"이 되지 않는다).

    ```
    for Pair<int, str> impl Display { ... }

    @generic(T)
    for Box<T: Display> impl Display { ... }
    ```

  - **정할 것:** `@generic`에 적는 이름이 타입 선언의 이름(`struct Box<T>`의 `T`)과 같아야 하는지.
- **`if let`, `while let`** ([enums.md](spec/enums.md))
- **`?`의 에러 타입 자동 변환:** 지금은 에러 타입이 같아야 해서 `main`에서 `?`를 쓸 수 없다([enums.md](spec/enums.md)).
- **트레잇의 기본 구현과 정적 메서드, 트레잇 객체(동적 디스패치)** ([generics.md](spec/generics.md#트레잇))
- **타입 인자를 적는 호출 `f<int>()`** ([generics.md](spec/generics.md#제네릭))
- **`import a.b as c` 별칭, 열거형 변형만 골라 가져오기** ([modules.md](spec/modules.md))
- **고정 크기 배열** ([data.md](spec/data.md))

## 표준 라이브러리

- **`Ord` 트레잇:** 문자열 크기 비교 연산자를 뺀 뒤로 문자열의 순서를 비교할 방법이 없다. 단어 목록을 정렬하려면 `byte_at`으로 비교 함수를 직접 짜야 한다. 연산자는 더하지 않으므로([D8](decisions/d08-few-operators.md)) `compare(self, other) => int`를 가진 기본 제공 트레잇 `Ord`를 둔다. 정수 타입과 `str`에 구현하고(실수는 아래),  `fn sort<T: Ord>(mut v: [T])`처럼 제네릭 함수가 쓰게 한다.
  - **정할 것:** trait 메서드가 같은 타입의 값을 받으려면 구현하는 타입을 가리키는 이름이 필요하다. 지금 trait에는 없다([generics.md](spec/generics.md#트레잇)). `Self` 타입을 trait 문법에 넣을지, `Eq`·`Hash`처럼 `Ord`만 컴파일러가 특별히 다룰지 정한다.
  - **실수에 구현할지 정한다:** `NaN`은 어떤 값과도 순서가 없다. 실수끼리 `<`는 쓰는데 `Ord`가 없으면 규칙이 어긋나 보이고, 실수 배열을 제네릭 `sort`로 정렬할 수 없다. 선택지는 셋이다.
    - **구현하지 않는다:** `Hash`가 실수에 없는 것과 같은 이유다. Rust가 이렇게 한다. 실수 배열은 따로 짠 함수로 정렬한다.
    - **구현하고 `NaN`이면 패닉한다:** `NaN`이 아니면 `compare`와 연산자의 답이 늘 같다(`-0.0`과 `0.0`도 같다). 정수를 0으로 나누면 패닉하는 것과 같은 방식이다.
    - **구현하고 `NaN`에 자리를 정한다(IEEE 754 totalOrder):** 패닉 없이 늘 정렬된다. 대신 `NaN`과 `-0.0`에서 `compare`와 연산자의 답이 다르다(`-0.0 == 0.0`인데 `compare`는 `-0.0`을 작다고 본다).
- **배열의 `map`, `filter`, 비교 함수를 받는 정렬:** [함수 값](spec/control-flow.md#함수-값)으로 만들 수 있다. `map`이 생기면 원소를 문자열로 바꾼 뒤 `join`할 수 있으므로, `join`을 `[T: Display]`로 넓힐지도 이때 정한다([data.md](spec/data.md#배열)).

## 도구

- **튜토리얼:** 처음 보는 사람이 문서만 읽고 설치해서 예제를 실행할 수 있게 한다. 명세는 언어 규칙을 주제별로 적은 문서라, 처음 배우는 순서로 읽기에는 맞지 않는다.
- **경고를 에러로 바꾸는 옵션** ([diagnostics.md](spec/diagnostics.md))
- **문법 에러가 있어도 의미 분석하기:** 지금은 문법 에러가 있으면 의미 분석을 하지 않는다. 그래서 LSP의 정의로 이동이 되지 않고, 자동 완성은 키워드만 보낸다([lsp.md](internals/lsp.md#자동-완성)). 파서가 에러에서 회복한 불완전한 AST를 의미 분석이 받아도 되는지 검증해야 해서 일이 크다.
- **패키지 관리와 빌드 설정 파일:** 지금은 `import`가 파일 경로로 모듈을 찾고, 받아 올 외부 패키지도 없다. 작은 범위로 끝까지 가는 목적([D1](decisions/d01-learning-first-small-scope.md))에 비해 일이 크다.
- **self-hosting:** 컴파일러를 qylang으로 다시 짠다([D2](decisions/d02-compiler-in-cpp20.md)).
- **컴파일러 배포:** `cmake --install`로 만든 묶음([설치](development.md#설치))은 다른 기계로 옮길 수 있지만, LLVM 공유 라이브러리를 빌드한 기계의 경로로 동적 링크한다. LLVM을 정적으로 링크하거나 `libLLVM`을 묶음에 넣고 rpath로 찾게 하면, LLVM이 없는 기계에서도 쓸 수 있다. 어느 쪽이든 묶음이 수십~수백 MB로 커지므로(지금 묶음은 1MB 안팎이다), 지원할 OS, CPU와 함께 정한다. 릴리스 묶음은 [릴리스](development.md#릴리스) 워크플로가 만든다.
  - **C 컴파일러는 계속 있어야 한다:** 실행 파일을 링크하려면 macOS는 시스템 SDK(`libSystem`)가, Linux는 `crt1.o`와 libc 개발 파일이 있어야 한다. 둘 다 C 컴파일러(Xcode Command Line Tools, gcc)와 함께 설치되므로, LLVM의 `lld`를 넣어도 사용자가 설치할 것은 줄지 않는다. 줄이려면 Zig처럼 libc까지 묶음에 넣어야 한다.

## 런타임과 백엔드

- **GC 교체:** Boehm GC를 직접 만든 마크-스윕 GC로 바꾼다([D3](decisions/d03-tracing-gc-with-boehm.md)).
- **재귀 열거형의 할당:** 자기 자신을 담는 열거형은 변형 값을 힙에 둔다. 이 할당이 문제가 되면 자기 자신을 담는 필드만 포인터로 둔다([D6](decisions/d06-enum-inline-unless-recursive.md)).
- **LLVM 백엔드에서 런타임 호출 줄이기** ([llvm.md](internals/llvm.md#아직-안-되는-것))
- **크로스 컴파일**
