# qylang 문서

문서는 무엇에 답하는지에 따라 네 갈래로 나눴다.

| 질문 | 문서 |
|---|---|
| qylang은 어떻게 동작하나? | [spec/](spec/) 언어 명세 |
| 왜 그렇게 정했나? | [decisions/](decisions/) 큰 방향의 설계 결정. 규칙 하나하나의 이유는 명세와 내부 구조의 그 내용 옆에 있다 |
| 컴파일러는 어떻게 만들었나? | [internals/](internals/) 컴파일러·런타임 구조, 성능 |
| 무엇을 어떤 순서로 하나? 어떻게 빌드·테스트하나? | [roadmap.md](roadmap.md), [development.md](development.md) |

## 언어 명세 ([spec/](spec/))

지금 qylang이 어떻게 동작하는지 주제별로 적는다. 언어를 쓰는 사람이 읽는 문서다. 바뀐 이력은 남기지 않고 지금 규칙만 둔다.

[문법](spec/syntax.md) · [타입](spec/types.md) · [변수와 제어 흐름](spec/control-flow.md) · [구조체·배열·문자열](spec/data.md) · [열거형과 match](spec/enums.md) · [제네릭과 트레잇](spec/generics.md) · [모듈](spec/modules.md) · [표준 라이브러리](spec/stdlib.md) · [에러와 경고](spec/diagnostics.md)

## 설계 결정 ([decisions/](decisions/))

목적, 구현 언어, 메모리 관리, 백엔드, IR처럼 명세에 담기지 않는 큰 방향의 결정을 적는다. 고려한 선택지와 고른 이유, 앞으로의 계획이다.

## 내부 구조 ([internals/](internals/))

컴파일러와 런타임을 고치는 사람이 읽는 문서다.

- [pipeline.md](internals/pipeline.md): 컴파일 단계, 드라이버, C 코드 이름 규칙
- [ir.md](internals/ir.md): 고수준 IR, 값 복사를 넣는 규칙
- [runtime.md](internals/runtime.md): 값 표현, GC, 패닉
- [llvm.md](internals/llvm.md): LLVM 백엔드, 런타임 호출 방식, C 백엔드와의 성능 비교
- [performance.md](internals/performance.md): 벤치마크 수치와 최적화 기록

## 진행과 개발

- [roadmap.md](roadmap.md): 단계별 목표와 할 일, 결과
- [development.md](development.md): 설치, 빌드, 사용법, 테스트, 벤치마크, 작업 규칙

## 새 내용은 어디에

| 쓸 내용 | 고칠 곳 |
|---|---|
| 언어 규칙을 새로 정하거나 바꿨다 | spec/의 해당 문서. 이유가 있으면 규칙 옆에 쓴다 |
| 컴파일러 구현 방식을 바꿨다 | internals/. 다른 방법을 두고 골랐으면 그 이유도 쓴다 |
| 선택지를 비교한 큰 방향을 정했다 | decisions/에 결정 문서 ([쓰는 법](decisions/README.md#결정-문서-쓰기)) |
| 최적화를 넣고 수치를 쟀다 | internals/performance.md |
| 단계를 마쳤다 | roadmap.md의 결과 |
| 빌드·테스트 방법이 바뀌었다 | development.md |
