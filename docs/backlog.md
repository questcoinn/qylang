# 남은 일

해 볼 만한 일을 주제별로 모았다. 자세한 내용이 다른 문서에 있으면 링크만 두고, 이 문서에만 있는 내용은 여기에 다 쓴다.

일을 마치면 여기서 지운다. 규칙은 [명세](spec/)에, 구현 방식은 [내부 구조](internals/)에 쓴다.

## 언어

- **글자 다루기:** 글자 하나를 나타내는 리터럴도 타입도 없다. 그래서 [examples/14_json.qy](../examples/14_json.qy)는 `byte_at`이 돌려주는 숫자로 `match`한다(`110 => ...`이 `n`이다). 문자열 패턴(`match s.slice(i, i + 1) { "n" => ... }`)은 글자마다 새 문자열을 할당하고, UTF-8 글자의 중간을 자르면 패닉해서 파서에는 쓸 수 없다. 방법은 세 가지다.
  - **바이트 리터럴 `b'n'`:** `int`나 `u8` 값이 된다. 범위가 가장 작고 JSON 예제를 바로 고친다.
  - **`char` 타입과 `chars()`:** 유니코드 글자 단위로 다룬다. 타입, 런타임, UTF-8 디코딩이 필요하다.
  - **상수 선언(`const QUOTE = 34`):** 숫자에 이름을 붙인다.
  - **`chars() => [str]`:** 문자열을 한 글자짜리 `str`의 배열로 바꾼다. 새 타입과 리터럴이 필요 없고 `match cs[pos] { "n" => ... }`처럼 기존 문자열 패턴을 쓴다. 글자 번호로 O(1)에 접근하고 글자 중간이라는 경우가 없다. 원래 문자열의 메모리를 가리키므로 글자마다 할당하지 않지만, 배열이 글자마다 16바이트(`str` 핸들)를 쓴다. 글자 조각을 다시 문자열로 합칠 메서드(`join` 등)가 따로 필요하다. 한 글자인지는 컴파일러가 보장하지 못한다(`"nu"` 패턴은 에러 없이 절대 맞지 않는다).
- **문자열 크기 비교 연산자 빼기:** 지금은 `< <= > >=`로 문자열을 바이트 사전순으로 비교할 수 있다([data.md](spec/data.md#문자열)). 의도한 규칙이 아니고, 연산자는 꼭 필요한 것만 둔다는 결정([D8](decisions/d08-few-operators.md))과도 맞지 않는다. 연산자로는 `==`, `!=`만 남긴다. 쓰는 곳은 `tests/run/string_ops.qy`와 `examples/09_strings.qy`(복사본 `tests/run/ex_strings.qy`)뿐이다. 정렬처럼 크기 비교가 필요한 곳을 위해 메서드를 둘지는 그때 정한다.
- **`()` 비교 맞추기:** `() == ()`는 에러("expected a value")인데, `()` 필드가 있는 구조체(`struct Q { u: () }`)끼리는 `==`가 되고 참이 나온다. 명세는 "모든 필드가 비교 가능한 구조체"만 비교할 수 있다고 한다([types.md](spec/types.md#비교)). `()`도 비교할 수 있게 하거나, `()`가 든 구조체·열거형·배열의 비교를 막는다.
- **값 안의 NaN 비교 규칙:** `[0.0 / 0.0] == [0.0 / 0.0]`, `Some(NaN) == Some(NaN)`은 거짓이다. 구조 비교가 원소마다 실수 규칙(`NaN`은 어떤 값과도 같지 않다)을 그대로 따르기 때문이다. 실수 하나의 규칙은 명세에 있지만([types.md](spec/types.md#실수)), 배열·구조체·열거형 안에 든 경우는 적혀 있지 않다. 이대로 둘지 정해 명세에 적는다.
- **문자열 보간:** 지금은 `"값: " + n.to_str()`처럼 쓴다([data.md](spec/data.md#문자열)).
- **제네릭 타입에 트레잇 구현:** `impl Show for Pair<int, str>`는 에러다. 배열과 `()`에도 구현할 수 없다([generics.md](spec/generics.md#트레잇)).
- **`if let`, `while let`** ([enums.md](spec/enums.md))
- **`?`의 에러 타입 자동 변환:** 지금은 에러 타입이 같아야 해서 `main`에서 `?`를 쓸 수 없다([enums.md](spec/enums.md)).
- **트레잇의 기본 구현과 정적 메서드, 트레잇 객체(동적 디스패치)** ([generics.md](spec/generics.md#트레잇))
- **타입 인자를 적는 호출 `f<int>()`** ([generics.md](spec/generics.md#제네릭))
- **`import a.b as c` 별칭, 열거형 변형만 골라 가져오기** ([modules.md](spec/modules.md))
- **필드별 공개 범위** ([modules.md](spec/modules.md))
- **구조체 필드의 기본값, 고정 크기 배열** ([data.md](spec/data.md))

## 도구

- **튜토리얼:** 처음 보는 사람이 문서만 읽고 설치해서 예제를 실행할 수 있게 한다. 명세는 언어 규칙을 주제별로 적은 문서라, 처음 배우는 순서로 읽기에는 맞지 않는다.
- **경고를 에러로 바꾸는 옵션** ([diagnostics.md](spec/diagnostics.md))
- **패닉의 스택 트레이스:** 지금은 패닉한 위치 하나만 보여 준다([runtime.md](internals/runtime.md#패닉)).
- **문법 에러가 있어도 의미 분석하기:** 지금은 문법 에러가 있으면 의미 분석을 하지 않는다. 그래서 LSP의 정의로 이동이 되지 않고, 자동 완성은 키워드만 보낸다([lsp.md](internals/lsp.md#자동-완성)). 파서가 에러에서 회복한 불완전한 AST를 의미 분석이 받아도 되는지 검증해야 해서 일이 크다.
- **패키지 관리와 빌드 설정 파일:** 지금은 `import`가 파일 경로로 모듈을 찾고, 받아 올 외부 패키지도 없다. 작은 범위로 끝까지 가는 목적([D1](decisions/d01-learning-first-small-scope.md))에 비해 일이 크다.
- **self-hosting:** 컴파일러를 qylang으로 다시 짠다([D2](decisions/d02-compiler-in-cpp20.md)).

## 런타임과 백엔드

- **GC 교체:** Boehm GC를 직접 만든 마크-스윕 GC로 바꾼다([D3](decisions/d03-tracing-gc-with-boehm.md)).
- **C 백엔드를 남길지:** C 백엔드를 남기는 이유는 LLVM 없이 빌드할 수 있다는 것뿐이다([D7](decisions/d07-llvm-default-keep-c-backend.md)).
- **재귀 열거형의 할당:** 자기 자신을 담는 열거형은 변형 값을 힙에 둔다. 이 할당이 문제가 되면 자기 자신을 담는 필드만 포인터로 둔다([D6](decisions/d06-enum-inline-unless-recursive.md)).
- **LLVM 백엔드에서 `--emit-c`, 런타임 호출 줄이기** ([llvm.md](internals/llvm.md#아직-안-되는-것))
- **json 벤치마크에서 LLVM 백엔드의 최대 메모리가 14% 많은 원인** ([llvm.md](internals/llvm.md#성능))
- **배열 범위 검사 없애기:** 반복 범위로 안전함이 보이면 검사를 뺀다([performance.md](internals/performance.md)).
- **macOS(arm64)에서 LLVM 백엔드 확인:** Linux(x86_64)에서만 돌려 봤다.
- **크로스 컴파일**
