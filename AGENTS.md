# AGENTS.md

qylang 컴파일러를 고칠 때 지킬 규칙이다. 빌드와 테스트 방법은 [docs/development.md](docs/development.md)에 있다.

## 작업 순서

- **테스트를 먼저 넣는다.** 기능을 넣기 전에 `tests/`에 그 기능을 쓰는 예제와 기대 출력을 둔다.
- **에러 메시지도 테스트한다.** 잘못된 입력에 대한 에러 메시지를 `tests/errors/`의 `.expected`에 넣어, 메시지가 바뀌면 바로 알 수 있게 한다.
- **한 번에 하나씩 끝낸다.** 일을 나눴으면 나눈 일마다 소스부터 실행 파일까지 전체가 동작해야 다음 일로 간다.

## 검사

- `UPDATE=1 tests/run.sh`로 `.expected`를 덮어쓰기 전에 실제 출력을 눈으로 확인한다.
- 코드 생성을 고쳤으면 기본(LLVM)과 `BACKEND=c` 두 백엔드로 모두 돌린다.
- 디버그 정보나 오버플로 검사를 고쳤으면 `DEBUG=1`도 더해 네 가지로 모두 돌린다.
- 문법(키워드, 연산자, 리터럴, 문장 구조)을 바꿨으면 `editors/vscode/`와 `editors/tree-sitter-qylang/`의 문법과 테스트도 고치고 두 폴더에서 `npm test`를 돌린다.

## 문서

- **같은 내용은 한 곳에만 쓴다.** 날짜와 바뀐 이력은 쓰지 않는다. git 기록으로 충분하다.

  | 쓸 내용 | 고칠 곳 |
  |---|---|
  | 언어 규칙을 새로 정하거나 바꿨다 | [docs/spec/](docs/spec/)의 해당 문서. 지금 규칙만 남긴다 |
  | 컴파일러 구현 방식을 바꿨다 | [docs/internals/](docs/internals/) |
  | 선택지를 비교한 큰 방향을 정했다 | [docs/decisions/](docs/decisions/)에 결정 문서 ([쓰는 법](docs/decisions/README.md#결정-문서-쓰기)) |
  | 최적화를 넣고 수치를 쟀다 | [docs/internals/performance.md](docs/internals/performance.md) |
  | [남은 일](docs/backlog.md)의 항목을 마쳤다 | 그 항목을 지운다 |
  | 빌드·테스트 방법이 바뀌었다 | [docs/development.md](docs/development.md) |

- **이유도 함께 쓴다.** 나중에 "왜 이렇게 했지?"라고 물을 만한 규칙이나 구현 방식은 명세나 internals의 그 내용 바로 옆에 이유를 쓴다.
- **남은 일의 규칙은 구현하면 명세로 옮긴다.** 구현하기 전에는 [남은 일](docs/backlog.md)에 규칙을 적어 두어도 된다. 구현하면 그 규칙을 명세나 internals로 옮기고, 남은 일에서는 그 항목을 지운다.
