# 에디터 지원

에디터 확장은 저장소의 `editors/`에 있다. 설치와 테스트 방법은 [development.md](../development.md#에디터-확장)에 있다.

## VS Code 확장 (`editors/vscode/`)

- `package.json`: 확장 정보. `.qy` 파일을 `qylang` 언어로 등록하고, 설정 `qylang.server.path`(언어 서버로 쓸 컴파일러 경로, 기본값 `qylang`)를 둔다.
- `extension.js`: `.qy` 파일을 열면 `qylang lsp`를 띄워 연결한다([lsp.md](lsp.md)). `vscode-languageclient` 패키지를 쓴다. 컴파일 단계를 늘리지 않도록 TypeScript 대신 JavaScript로 쓴다.
- `npm run build`: esbuild로 `extension.js`와 `vscode-languageclient`를 `dist/extension.js` 한 파일로 묶는다. 묶지 않으면 확장 파일에 라이브러리의 JavaScript 파일 160여 개가 들어가고, VS Code가 확장을 켤 때 그 파일을 하나씩 읽는다. `vscode` 모듈은 VS Code가 넣어 주므로 묶지 않는다.
- `.vscodeignore`: 확장 파일(`.vsix`)에 넣을 파일만 남긴다. `dist/extension.js`, `package.json`, 언어 설정, 문법 파일이다.
- `syntaxes/qylang.tmLanguage.json`: 문법 강조 규칙(TextMate 문법).
- `language-configuration.json`: 주석(`//`), 괄호 짝, 자동으로 닫는 괄호와 따옴표, 들여쓰기.
- `test/grammar.qy`: 문법 강조 테스트. 줄마다 아래 주석의 `^`가 가리키는 글자에 어떤 이름(scope)이 붙는지 확인한다.

### 문법 강조 규칙

TextMate 문법은 정규식으로 한 줄씩 칠한다. 컴파일러의 파서를 쓰지 않으므로 문맥은 모르고, 글자 모양만 보고 정한다.

- **타입:** 대문자로 시작하는 이름은 모두 타입으로 칠한다(`Point`, `Option`). qylang에서 구조체, 열거형, 트레잇, 열거형 변형 이름은 대문자로 시작하고 변수와 함수 이름은 소문자로 시작하기 때문이다. 내장 타입(`int`, `i8`~`u64`, `f32`, `f64`, `bool`, `str`)은 따로 칠한다.
- **함수:** `fn` 뒤의 이름은 함수 정의로, 바로 뒤에 `(`가 오는 소문자 이름은 함수 호출로 칠한다. `panic(`은 내장 함수로 칠한다.
- **숫자:** `1.5`는 실수다. `0..n`(범위)와 `1.to_str()`(메서드)의 `.`은 숫자에 포함하지 않는다. 렉서와 같은 규칙이다.
- **문자열:** 이스케이프 `\n \t \r \\ \" \{ \}`만 칠하고, 그 밖의 `\x`는 잘못된 이스케이프로, 짝 없는 `}`는 잘못된 글자로 칠한다. 줄 끝에서 닫히지 않은 문자열도 끝낸다. 렉서가 여러 줄 문자열을 받지 않기 때문이다.
- **보간:** `{`부터 짝이 맞는 `}`까지를 일반 코드로 칠한다. 범위 이름은 `meta.embedded.line`이다. 테마는 `string` 범위 안을 모두 문자열 색으로 칠하는데, `meta.embedded`는 대부분의 테마가 기본 글자색으로 되돌리는 이름이라 보간 식이 코드처럼 보인다. 보간 안의 블록(`{if ok { "a" } else { "b" }}`)은 중괄호 짝을 따로 세어서, 블록의 `}`에서 보간이 끝나지 않게 한다.

## tree-sitter 문법 (`editors/tree-sitter-qylang/`)

Neovim, Helix, Zed처럼 tree-sitter를 쓰는 에디터를 위한 문법이다. TextMate 문법과 달리 파일 전체를 구문 트리로 읽는다.

- `grammar.js`: 문법 규칙. [syntax.md](../spec/syntax.md#문법-요약)의 문법 요약을 따른다.
- `src/scanner.c`: 줄바꿈을 문장 끝 토큰으로 바꾸는 외부 스캐너.
- `src/parser.c` 등 `src/`의 나머지: `tree-sitter generate`가 만든 파일. 에디터가 tree-sitter CLI 없이 빌드할 수 있게 저장소에 넣는다. 직접 고치지 않는다.
- `queries/highlights.scm`: 문법 강조 쿼리.
- `test/corpus/`: 코드와 기대 구문 트리. `test/highlight/`: 문법 강조 테스트.
- `scripts/parse-all.js`: `examples/`, `tests/run/`, `std/`의 모든 `.qy` 파일을 읽어 구문 에러가 없는지 확인한다. 이 문법은 컴파일러 파서와 따로 관리하므로, 실제 코드를 모두 읽을 수 있는지로 둘이 어긋났는지 확인한다.

### 컴파일러 파서와 맞춘 부분

- **줄바꿈:** 컴파일러 렉서는 "줄이 리터럴, 이름, `)` 같은 토큰으로 끝나면 문장이 끝난다"는 규칙을 쓴다. tree-sitter에는 앞 토큰을 보는 방법이 없어서, 스캐너는 그 자리에서 파서가 문장 끝을 받을 수 있을 때만 줄바꿈을 토큰으로 만든다. 연산자나 쉼표 뒤, `( )`와 `[ ]` 안에서는 문장이 끝날 수 없으므로 같은 결과가 된다.
- **다음 줄의 `else`, `impl {`:** 스캐너가 다음 줄의 첫 낱말을 미리 보고 문장을 끝내지 않는다. `impl Show for P`처럼 `{`가 바로 오지 않는 `impl`은 새 선언이므로 문장을 끝낸다.
- **조건 자리의 구조체 리터럴:** 식 규칙을 두 벌 만든다(`expressionRules`). `if`, `while`, `for`, `match`의 머리에 쓰는 쪽은 구조체 리터럴을 뺀다. 두 벌의 노드 이름은 같다.
- 문법 검사를 느슨하게 한 곳이 있다. 비교 연산자를 이어 쓰거나(`a < b < c`), import 목록을 쉼표 없이 줄바꿈으로만 나눠도 에러 없이 읽는다. 컴파일러가 에러로 알려 주므로 에디터에서는 강조만 하면 된다.

### 강조 쿼리 규칙

- 같은 노드에 여러 패턴이 맞으면 뒤에 쓴 패턴이 이긴다. 그래서 `(identifier) @variable` 같은 넓은 규칙을 앞에, 함수 이름처럼 좁은 규칙을 뒤에 쓴다.
- 대문자로 시작하는 이름은 타입이나 변형으로 칠한다. TextMate 문법과 같은 이유다.
- 강조 테스트 파일에는 한글을 쓰지 않는다. tree-sitter CLI 0.27이 주석의 여러 바이트 글자에서 멈추는 버그가 있다.
