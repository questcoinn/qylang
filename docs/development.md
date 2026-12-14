# 개발 안내

qylang 컴파일러를 빌드하고, 테스트하고, 고칠 때 필요한 것을 모았다. 고칠 때 지킬 규칙은 [AGENTS.md](../AGENTS.md)에 있다.

## 준비

macOS와 Linux를 지원한다. C 컴파일러(`cc`, clang 또는 gcc), CMake, Boehm GC가 필요하다.

macOS:

```bash
brew install cmake bdw-gc
```

Linux (Debian/Ubuntu):

```bash
sudo apt install build-essential cmake libgc-dev
```

Fedora는 `sudo dnf install gcc cmake gc-devel`, Arch는 `sudo pacman -S base-devel cmake gc`로 설치한다. GC를 다른 경로에 설치했다면 `cmake -S . -B build -DCMAKE_PREFIX_PATH=<설치 경로>`로 알려 준다.

기본 백엔드인 LLVM 백엔드를 쓰려면 LLVM 개발 패키지도 설치한다. 없으면 C 백엔드만 빌드된다. CMake가 찾았는지는 설정할 때 출력하는 `LLVM ...: building the LLVM backend` 줄로 알 수 있다. 빌드 폴더를 만든 뒤에 LLVM을 설치했으면 `cmake -S . -B build`를 다시 실행해야 찾는다(`cmake --build`만으로는 다시 찾지 않는다).

```bash
sudo apt install llvm-dev   # Debian/Ubuntu
brew install llvm           # macOS
```

## 빌드

```bash
cmake -S . -B build
cmake --build build
```

## 사용

```bash
./build/qylang build examples/02_arith.qy -o arith
./arith
```

| 옵션·환경 변수 | 설명 |
|---|---|
| `-o <파일>` | 출력 파일 |
| `--backend=llvm` | LLVM으로 코드를 만든다 ([internals/llvm.md](internals/llvm.md)). LLVM을 넣고 빌드했을 때의 기본값이다 |
| `--backend=c` | C 코드를 만들어 C 컴파일러로 컴파일한다. LLVM 없이 빌드했을 때의 기본값이다 |
| `--emit-llvm` | 실행 파일 대신 LLVM IR을 출력한다 |
| `-g` | 디버그 정보를 넣는다. 디버거에서 qylang 소스 줄과 변수를 본다. 정수 연산이 범위를 넘으면 패닉한다([오버플로](spec/types.md#연산)). 최적화하지 않는다 |
| `--emit-c` | 실행 파일 대신 생성한 C 코드를 출력한다 |
| `--emit-ir` | 실행 파일 대신 중간 표현(IR)을 출력한다 |
| `QY_CC` | 생성한 C 코드를 컴파일할 C 컴파일러 (기본값 `cc`) |
| `QY_STD` | 표준 라이브러리 폴더 (기본값은 빌드할 때 정한 저장소의 `std/`) |

`qylang lsp`는 에디터가 띄우는 언어 서버다([internals/lsp.md](internals/lsp.md)). 직접 실행할 일은 없다.

### 디버거로 보기

`-g`로 빌드하면 gdb에서 qylang 파일과 줄, 함수 이름으로 중단점을 걸고 호출 스택과 변수를 볼 수 있다.

```bash
./build/qylang build -g examples/02_arith.qy -o arith
gdb ./arith
```

```
(gdb) break 02_arith.qy:5
(gdb) break fib                # 메서드는 'Point.dist2', 제네릭은 'max<int>'처럼 따옴표로 감싼다
(gdb) run
(gdb) bt
(gdb) info locals
(gdb) p nums.len
(gdb) p *nums.data@nums.len    # 배열 원소
```

LLVM 백엔드(기본)는 함수와 변수를 qylang 이름으로 보여 준다. 타입이 어떻게 보이는지는 [internals/llvm.md](internals/llvm.md#디버그-정보)에 있다.

C 백엔드(`--backend=c`)에서는 함수와 변수가 생성된 C 이름으로 보인다. 매개변수 `n`은 `p_n`, 변수 `x`는 `v3_x`처럼 번호가 붙고, 임시 변수는 `t1`처럼 보인다. 이름 규칙은 [internals/pipeline.md](internals/pipeline.md#c-코드-생성)에 있다.

## 테스트

```bash
tests/run.sh
```

- `tests/run/*.qy`: 컴파일·실행한 출력을 같은 이름의 `.expected`와 비교한다. 같은 이름의 `.stdin`은 표준 입력으로, `.args`는 한 줄에 하나씩 명령행 인자로 넘긴다. `.flags`가 있으면 그 내용(예: `-g`, `#` 뒤는 주석)을 빌드 옵션으로 쓰고 `DEBUG=1`을 따르지 않는다. 오버플로를 감싸는지, 패닉하는지 보는 테스트가 쓴다. 테스트 프로그램은 저장소 루트에서 실행된다.
- `tests/errors/*.qy`: 컴파일이 실패해야 하며, 에러 메시지를 `.expected`와 비교한다.
- `tests/warnings/*.qy`: 컴파일이 성공해야 하며, 경고 메시지를 `.expected`와 비교한다.
- `tests/lsp/*.jsonl`: 한 줄에 하나씩 쓴 LSP 메시지를 `qylang lsp`에 보내고, 받은 메시지와 종료 코드를 `.expected`와 비교한다. `#`으로 시작하는 줄은 주석이다. `{{ROOT}}`는 저장소 경로로, `{{FILE:경로}}`는 그 파일의 내용(JSON 문자열 안에 넣을 수 있게 이스케이프한 것)으로 바뀐다. 백엔드와 상관없다.
- `tests/run.sh fib`처럼 이름 일부를 주면 해당 테스트만 실행한다.
- `UPDATE=1 tests/run.sh`는 실제 출력으로 `.expected`를 덮어쓴다.
- `BACKEND=c tests/run.sh`로 C 백엔드로 돌린다.
- `DEBUG=1 tests/run.sh`로 모든 테스트를 `-g`로 빌드한다. `BACKEND=c`와 함께 쓸 수 있다.
- `QY_CC=clang tests/run.sh`처럼 C 컴파일러를 바꿔 돌릴 수 있다.

## 벤치마크

```bash
bench/run.sh
```

`bench/*.qy`를 컴파일해 출력을 확인하고, 걸린 시간과 최대 메모리를 잰다. 프로그램 설명은 [bench/README.md](../bench/README.md)에, 기준 수치와 최적화 기록은 [internals/performance.md](internals/performance.md)에 있다.

## 에디터 확장

에디터 확장은 `editors/`에 있다. 구조와 문법 강조 규칙은 [internals/editors.md](internals/editors.md)에 있다. Node.js가 필요하다.

```bash
cd editors/vscode
npm install
npm test
```

`npm test`는 `test/grammar.qy`로 문법 강조가 맞는지 확인한다.

VS Code에 설치하려면 확장 파일(`.vsix`)을 만들어 설치한다.

```bash
npm run package
code --install-extension qylang-0.1.0.vsix
```

확장은 `.qy` 파일을 열면 `qylang lsp`를 띄워 에러와 경고를 보여 주고, F12(정의로 이동)와 자동 완성을 지원한다. 에러는 파일을 열 때와 저장할 때 바뀐다. `qylang`이 `PATH`에 없으면 VS Code 설정 `qylang.server.path`에 컴파일러 경로(예: `/home/me/qylang/build/qylang`)를 넣고 창을 다시 연다(`Developer: Reload Window`).

`npm run package`는 먼저 `npm run build`로 코드를 `dist/extension.js` 하나로 묶는다. 확장을 고치면서 바로 보려면 `npm run build`를 실행한 뒤 VS Code로 `editors/vscode` 폴더를 열고 F5를 누른다. 확장이 켜진 새 창이 뜬다.

tree-sitter 문법은 `editors/tree-sitter-qylang/`에 있다. tree-sitter CLI는 `npm install`이 그 폴더에만 설치한다.

```bash
cd editors/tree-sitter-qylang
npm install
npm test
```

`npm test`는 `grammar.js`로 파서를 다시 만들고(`src/`), 구문 트리 테스트와 강조 테스트를 돌린 뒤, 저장소의 모든 qylang 프로그램을 에러 없이 읽는지 확인한다. `grammar.js`를 고쳤으면 다시 만든 `src/`도 함께 커밋한다.

### Neovim에서 보기

플러그인 없이 Neovim에 들어 있는 tree-sitter로 볼 수 있다. `:Inspect`, `:InspectTree`가 있는 0.9 이상이 필요하고, 0.11에서 확인했다. 파서를 빌드해 Neovim 데이터 폴더에 넣고, 강조 쿼리 폴더를 링크로 연결한다. 링크로 두면 저장소의 쿼리를 고칠 때 바로 반영된다.

```bash
cd editors/tree-sitter-qylang
mkdir -p ~/.local/share/nvim/site/parser ~/.local/share/nvim/site/queries
npx tree-sitter build -o ~/.local/share/nvim/site/parser/qylang.so
ln -s "$PWD/queries" ~/.local/share/nvim/site/queries/qylang
```

`init.vim`에 다음을 `lua << EOF`와 `EOF` 줄까지 그대로 넣어 `.qy` 파일을 qylang으로 열고 tree-sitter 강조를 켠다. 두 줄이 빠지면 Neovim이 Lua 코드를 Vim 명령으로 읽어 `E79`, `E480` 에러가 난다. `init.lua`를 쓴다면 반대로 두 줄을 빼고 그 사이만 넣는다.

```vim
lua << EOF
vim.filetype.add({ extension = { qy = 'qylang' } })
vim.api.nvim_create_autocmd('FileType', {
  pattern = 'qylang',
  callback = function() vim.treesitter.start() end,
})
EOF
```

`.qy` 파일을 열고 `:InspectTree`로 구문 트리를, `:Inspect`로 커서 위치의 강조 이름을 본다. `grammar.js`를 고쳤으면 `tree-sitter build`를 다시 실행하고 Neovim을 다시 연다.

## 폴더 구조

| 폴더 | 내용 |
|---|---|
| `src/` | 컴파일러 (C++20). 단계별 파일은 [internals/pipeline.md](internals/pipeline.md) |
| `runtime/` | 생성된 C 코드와 함께 링크되는 런타임 (C) |
| `std/` | 표준 라이브러리 (qylang) |
| `examples/` | 예제 프로그램 |
| `tests/` | 테스트 하네스와 테스트 케이스 |
| `bench/` | 벤치마크 프로그램과 측정 스크립트 |
| `editors/` | 에디터 확장 ([internals/editors.md](internals/editors.md)) |
| `docs/` | 문서 ([docs/README.md](README.md)) |
