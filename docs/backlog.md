# 남은 일

해 볼 만한 일을 주제별로 모았다. 자세한 내용이 다른 문서에 있으면 링크만 두고, 이 문서에만 있는 내용은 여기에 다 쓴다.

일을 마치면 여기서 지운다. 규칙은 [명세](spec/)에, 구현 방식은 [내부 구조](internals/)에 쓴다.

## 언어

- **반복자 추가하고 문자열·배열 등에 반영하기:** 값을 하나씩 돌려주는 반복자를 넣고, `for`가 반복자를 돌게 한다. 문자열의 글자처럼 배열로 만들기에는 아까운 것을 반복자로 돌려준다.
  - **계기:** 글자를 하나씩 다룰 방법이 없다. 그래서 [examples/14_json.qy](../examples/14_json.qy)는 `byte_at`이 돌려주는 숫자로 `match`한다(`110 => ...`이 `n`이다). `slice(i, i + 1)`로 한 글자를 자르면 UTF-8 글자의 중간에서 패닉한다.
  - **방식:** Rust처럼 상태를 담은 구조체에 `next() => Option<T>` 메서드를 둔다. 코루틴(`yield`)이 아니라서 실행을 멈췄다 이어 가는 장치가 필요 없다. `for x in it`은 `next()`가 `None`을 줄 때까지 부르는 반복문이 된다.
  - **반영할 곳:** 문자열의 글자(`s.chars()`), 글자와 그 바이트 위치(`s.char_indices()`. 바이트 위치로 `slice`할 수 있다), 맵의 키와 값. 지금 `for`가 도는 배열과 범위(`a..b`)를 반복자로 다시 정의할지도 본다.
  - **정할 것:**
    - 글자 하나의 타입: 한 글자짜리 `str`(새 타입과 리터럴이 없다. 대신 한 글자인지 컴파일러가 보장하지 못한다) 또는 새 `char` 타입
    - 트레잇이 타입 매개변수를 받게 할지(`Iterator<T>`). 지금 트레잇은 받지 못한다([generics.md](spec/generics.md#트레잇))
    - JSON 파서처럼 다음 값을 미리 보는 코드를 위한 `peek()`
- **메서드와 변형 생성자를 값으로:** 지금은 최상위 함수만 값으로 쓸 수 있다([함수 값](spec/control-flow.md#함수-값)). `Point.sum`은 `fn(Point) => int`, `Some`은 `fn(T) => Option<T>`가 된다. `Point.sum`이 정적 메서드 호출과 같은 모양이라 따로 정한다. 기본 타입 메서드(`int.to_str`)도 함께 본다.
- **익명 함수와 캡처(클로저):** 식 안에서 함수를 만들고, 바깥 지역 변수를 쓸 수 있게 한다.
  - **정할 것:**
    - 문법: `fn(n: int) => int { n + 1 }`처럼 선언과 같은 모양으로 쓸지, 매개변수 타입을 생략하고 넘기는 자리에서 추론할지
    - 캡처 규칙: 값 타입 의미론([types.md](spec/types.md#값-타입-의미론))에 맞춰 만들 때 복사할지. 복사하면 클로저 안에서 바깥 `let mut` 변수를 바꿔도 바깥에는 보이지 않는다. 바꾸는 캡처를 아예 막을지 정한다
    - 표현은 함수 값과 같은 {함수 포인터, 환경} 쌍으로 정해 두었다([llvm.md](internals/llvm.md#함수-값)). 환경을 GC로 할당하고 잡은 값을 담는다
- **상수 선언 문법:** 지금은 상수를 선언할 방법이 없다. 쓸 곳: `inf`·`NaN`(지금은 `0.0 / 0.0`처럼 계산으로만 만든다), JSON 예제의 바이트 값(`const QUOTE = 34`). 새 문법이라 에디터 문법(VS Code, tree-sitter)도 고쳐야 한다.
- **모듈에 정의한 상수의 `import`, `export`:** 다른 모듈의 상수를 `math.INF`처럼 쓰거나 `import std.math.{INF}`로 골라 가져온다. 함수·타입과 같은 공개 범위 규칙을 따를지 정한다([modules.md](spec/modules.md)).
- **제네릭 타입에 트레잇 구현:** `impl Show for Pair<int, str>`는 에러다. 배열과 `()`에도 구현할 수 없다([generics.md](spec/generics.md#트레잇)).
- **`if let`, `while let`** ([enums.md](spec/enums.md))
- **`?`의 에러 타입 자동 변환:** 지금은 에러 타입이 같아야 해서 `main`에서 `?`를 쓸 수 없다([enums.md](spec/enums.md)).
- **트레잇의 기본 구현과 정적 메서드, 트레잇 객체(동적 디스패치)** ([generics.md](spec/generics.md#트레잇))
- **타입 인자를 적는 호출 `f<int>()`** ([generics.md](spec/generics.md#제네릭))
- **`import a.b as c` 별칭, 열거형 변형만 골라 가져오기** ([modules.md](spec/modules.md))
- **필드별 공개 범위** ([modules.md](spec/modules.md))
- **구조체 필드의 기본값, 고정 크기 배열** ([data.md](spec/data.md))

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
- **컴파일러 배포:** `cmake --install`로 만든 묶음([설치](development.md#설치))은 다른 기계로 옮길 수 있지만, LLVM 공유 라이브러리를 빌드한 기계의 경로로 동적 링크한다. LLVM을 정적으로 링크하거나 `libLLVM`을 묶음에 넣고 rpath로 찾게 하면, LLVM이 없는 기계에서도 쓸 수 있다. 어느 쪽이든 묶음이 수십~수백 MB로 커지므로, 실제로 배포할 때(OS별 묶음을 CI에서 만들어 GitHub Releases에 올리는 일 등) 지원할 OS, CPU와 함께 정한다.
  - **C 컴파일러는 계속 있어야 한다:** 실행 파일을 링크하려면 macOS는 시스템 SDK(`libSystem`)가, Linux는 `crt1.o`와 libc 개발 파일이 있어야 한다. 둘 다 C 컴파일러(Xcode Command Line Tools, gcc)와 함께 설치되므로, LLVM의 `lld`를 넣어도 사용자가 설치할 것은 줄지 않는다. 줄이려면 Zig처럼 libc까지 묶음에 넣어야 한다.
- **첫 릴리스:** LLVM을 묶기 전에 릴리스 절차부터 만든다. 받는 사람은 LLVM 23과 C 컴파일러를 직접 설치해야 하고, 이 조건을 릴리스 노트에 적는다. 아래 순서로 한다.
  1. **라이선스:** 저장소 루트에 MIT `LICENSE`를 둔다. 저작권자 이름은 아직 정하지 않았다. `editors/vscode/`와 `editors/tree-sitter-qylang/`의 `package.json`, `package-lock.json`, `tree-sitter.json`에 있는 `"license": "UNLICENSED"`도 `"MIT"`로 바꾼다.
  2. **버전:** `CMakeLists.txt`의 `project(qylang VERSION ...)`이 `qylang --version`의 값이 된다. 지금은 `0.0.1`이다. 첫 릴리스 버전을 정해 바꾼다.
  3. **릴리스 워크플로:** `.github/workflows/release.yml`을 `v*` 태그 push로 돌린다. linux-x86_64와 macos-arm64에서 빌드하고, `cmake --install`로 만든 묶음을 `qylang-<버전>-<OS>-<CPU>.tar.gz`로 압축한다. 체크섬 파일과 함께 draft 릴리스에 올린다(`permissions: contents: write`). Linux 묶음은 빌드한 배포판보다 오래된 glibc에서 돌지 않으므로, 어느 Ubuntu에서 빌드할지 정한다.
  4. **태그와 공개:** main의 CI가 통과하면 그 커밋에 `git tag -a v<버전>`을 달고 태그를 push한다. 워크플로가 만든 draft 릴리스에 노트를 쓰고(GitHub의 "Generate release notes"로 초안을 만든다), 빌드하지 않은 환경에서 받아 hello를 실행해 본 뒤 공개한다.

## 런타임과 백엔드

- **GC 교체:** Boehm GC를 직접 만든 마크-스윕 GC로 바꾼다([D3](decisions/d03-tracing-gc-with-boehm.md)).
- **재귀 열거형의 할당:** 자기 자신을 담는 열거형은 변형 값을 힙에 둔다. 이 할당이 문제가 되면 자기 자신을 담는 필드만 포인터로 둔다([D6](decisions/d06-enum-inline-unless-recursive.md)).
- **LLVM 백엔드에서 런타임 호출 줄이기** ([llvm.md](internals/llvm.md#아직-안-되는-것))
- **크로스 컴파일**
