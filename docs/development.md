# 개발 안내

qylang 컴파일러를 빌드하고, 테스트하고, 고칠 때 필요한 것을 모았다. 고칠 때 지킬 규칙은 [AGENTS.md](../AGENTS.md)에 있다.

## 준비

macOS(arm64), Linux(x86_64, arm64), 윈도우(x86_64)를 지원한다. C 컴파일러(`cc`, clang 또는 gcc), CMake, Boehm GC, LLVM 23 개발 패키지가 필요하다. C 컴파일러는 컴파일러를 빌드할 때 런타임을 컴파일하고, qylang 프로그램을 빌드할 때 실행 파일을 링크하는 데 쓴다.

LLVM은 23.1만 쓴다([D10](decisions/d10-pin-llvm-23.md)). 다른 버전이 있으면 CMake가 설정 단계에서 멈춘다.

macOS:

```bash
brew install cmake bdw-gc llvm@23
```

Homebrew의 `llvm`은 최신 버전을 따라가므로 버전을 붙인 `llvm@23`을 설치한다.

Linux (Debian/Ubuntu): 배포판 apt에는 LLVM 23이 없을 수 있다(Ubuntu 26.04는 22까지 있다). LLVM 프로젝트의 apt 저장소([apt.llvm.org](https://apt.llvm.org/))를 추가해 설치한다.

```bash
sudo apt install build-essential cmake libgc-dev wget lsb-release gnupg
```

```bash
wget https://apt.llvm.org/llvm.sh
```

```bash
sudo bash llvm.sh 23
```

```bash
sudo apt install llvm-23-dev
```

`llvm.sh`는 저장소를 추가하고 clang 23 등을 설치한다. CMake가 찾는 개발 패키지 `llvm-23-dev`는 따로 설치한다. `llvm.sh`가 배포판을 지원하지 않는다(`is not supported by this script`)며 끝나면, apt.llvm.org가 그때 응답하지 않은 것일 수 있다. 스크립트는 먼저 그 배포판의 저장소 주소에 접속해 보고, 실패하면 지원하지 않는 배포판으로 본다. 잠시 뒤 다시 실행한다. CI는 세 번까지 다시 시도한다.

Fedora는 `sudo dnf install gcc cmake gc-devel`, Arch는 `sudo pacman -S base-devel cmake gc`로 설치하고, LLVM 23은 배포판 패키지나 직접 빌드로 준비한다. GC를 다른 경로에 설치했다면 `cmake -S . -B build -DCMAKE_PREFIX_PATH=<설치 경로>`로, LLVM을 다른 경로에 설치했다면 `-DLLVM_DIR=<.../lib/cmake/llvm>`로 알려 준다.

윈도우: [MSYS2](https://www.msys2.org/)를 설치하고, 시작 메뉴의 "MSYS2 CLANG64" 셸에서 아래 패키지를 설치한다. 이 문서의 나머지 명령도 이 셸에서 실행한다. CLANG64를 쓰는 까닭은 [D12](decisions/d12-windows-msys2-clang64.md)에 있다.

```bash
pacman -S mingw-w64-clang-x86_64-{clang,lld,llvm,gc,cmake,ninja}
```

다른 셸에서 `qylang`을 쓰려면 `C:\msys64\clang64\bin`을 `PATH`에 넣는다. `qylang`이 쓰는 LLVM DLL과 링크할 `cc`가 거기 있다. 만든 프로그램은 윈도우에 있는 DLL만 쓰므로 `PATH`와 상관없이 돈다.

## 빌드

```bash
cmake -S . -B build
cmake --build build
```

### 설치

```bash
cmake --install build --prefix ~/.local
```

`<prefix>/bin/qylang`과 [라이브러리 폴더](internals/pipeline.md#라이브러리-폴더) `<prefix>/lib/qylang/`을 만든다. 이 둘을 함께 옮기면 다른 폴더나 OS와 CPU가 같은 다른 기계에서도 쓸 수 있다. 그 기계에는 LLVM 23.1이 빌드한 기계와 같은 경로에 있어야 하고, 링크할 C 컴파일러가 있어야 한다. `--prefix`를 빼면 `/usr/local`에 설치한다.

윈도우(PowerShell)에서는 `--prefix`를 꼭 준다. 빼면 관리자 권한이 필요한 `C:\Program Files (x86)\qylang`에 설치한다.

```powershell
cmake --install build --prefix "$HOME\qylang"
```

`$HOME\qylang\bin`과 `C:\msys64\clang64\bin`을 `PATH`에 넣는다. 뒤의 폴더에는 `qylang.exe`가 쓰는 DLL(`libLLVM-23.dll`, `libc++.dll`)과 링크할 `cc`가 있다. 설치 묶음에는 DLL을 넣지 않는다. 링크하려면 어차피 MSYS2가 필요하기 때문이다. DLL을 찾지 못하면 PowerShell에서는 `qylang`이 에러 메시지 없이 끝난다.

지울 때는 두 곳을 지운다. CMake가 남기는 `build/install_manifest.txt`는 쓰지 않는다. `tests/run.py`가 테스트 폴더에 설치하면서 이 파일을 덮어쓴다.

```bash
rm ~/.local/bin/qylang
rm -rf ~/.local/lib/qylang
```

윈도우에서는 `bin\qylang.exe`와 `lib\qylang`을 지운다.

## 사용

```bash
./build/qylang build examples/02_arith.qy -o arith
./arith
```

| 옵션·환경 변수 | 설명 |
|---|---|
| `-o <파일>` | 출력 파일 |
| `--emit-llvm` | 실행 파일 대신 LLVM IR을 출력한다 |
| `-g` | 디버그 정보를 넣는다. 디버거에서 qylang 소스 줄과 변수를 본다. 정수 연산이 범위를 넘으면 패닉한다([오버플로](spec/types.md#연산)). 최적화하지 않는다 |
| `--emit-ir` | 실행 파일 대신 중간 표현(IR)을 출력한다 |
| `QY_CC` | 실행 파일을 링크할 C 컴파일러 (기본값 `cc`) |
| `QY_HOME` | 라이브러리 폴더. `std/`와 `runtime/`을 담는다. 기본값은 `<qylang이 있는 폴더>/../lib/qylang`이고, `build/qylang`을 빌드한 자리에서 실행하면 저장소다([라이브러리 폴더](internals/pipeline.md#라이브러리-폴더)) |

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

함수와 변수는 qylang 이름으로 보인다. 타입이 어떻게 보이는지는 [internals/llvm.md](internals/llvm.md#디버그-정보)에 있다.

## 테스트

```bash
python tests/run.py
```

Python 3.9 이상이 필요하다. 윈도우에서는 PowerShell에서도 그대로 돌린다(`PATH`에 `C:\msys64\clang64\bin`이 있어야 한다). macOS와 Linux에서 `python`이 없으면 `python3`으로 쓴다. 테스트는 CPU 수만큼 동시에 돌린다.

- `tests/run/*.qy`: 컴파일·실행한 표준 출력과 표준 에러를 합쳐 같은 이름의 `.expected`와 비교한다. 합쳐 받아야 두 출력이 섞이는 순서도 검사할 수 있다. 종료 코드가 0이 아니면 끝에 `[exit code N]` 줄이 붙는다. 같은 이름의 `.stderr`가 있으면 표준 에러만 따로 받아 그 파일과도 비교한다. 같은 이름의 `.stdin`은 표준 입력으로, `.args`는 한 줄에 하나씩 명령행 인자로 넘긴다. `.flags`가 있으면 그 내용(예: `-g`, `#` 뒤는 주석)을 빌드 옵션으로 쓰고 `-g` 실행을 따르지 않는다. 오버플로를 감싸는지, 패닉하는지 보는 테스트가 쓴다. 테스트 프로그램은 저장소 루트에서 실행된다.
- `tests/errors/*.qy`: 컴파일이 실패해야 하며, 에러 메시지를 `.expected`와 비교한다.
- `tests/warnings/*.qy`: 컴파일이 성공해야 하며, 경고 메시지를 `.expected`와 비교한다.
- `tests/lsp/*.jsonl`: 한 줄에 하나씩 쓴 LSP 메시지를 `qylang lsp`에 보내고, 받은 메시지와 종료 코드를 `.expected`와 비교한다. `#`으로 시작하는 줄은 주석이다. `{{ROOT}}`는 저장소 경로로, `{{FILE:경로}}`는 그 파일의 내용(JSON 문자열 안에 넣을 수 있게 이스케이프한 것)으로 바뀐다. `-g`와 상관없다.
- `tests/home/`: 컴파일러를 테스트 폴더로 복사해 `hello.qy`를 빌드하고 실행한 출력을 `.expected`와 비교한다. 컴파일러가 있는 빌드 폴더에서 `cmake --install`을 실행해 설치된 파일 목록을 `install_files.expected`와 비교하고, 설치한 컴파일러(일반, `-g`), 실행 파일의 심볼릭 링크(윈도우에서 개발자 모드나 관리자 권한이 없어 링크를 만들지 못하면 건너뛴다), `QY_HOME`, 묶음이 빠졌을 때의 에러를 본다. 설치한 컴파일러의 LSP로 저장소의 `std/` 파일을 여는 경우(`tests/lsp/std_files.jsonl`)도 본다. 출력의 테스트 폴더 경로는 `{{OUT}}`으로 바뀐다.
- `python tests/run.py fib`처럼 이름 일부를 주면 해당 테스트만 실행한다.
- `python tests/run.py --update`는 실제 출력으로 `.expected`를 덮어쓴다.
- `python tests/run.py -g`로 모든 테스트를 `-g`로 빌드한다. `-g` 빌드는 패닉할 때 호출 경로를 출력하므로, `.flags`가 없는 테스트는 호출 경로 줄(`  at ...`, `  ... N frames omitted`)을 빼고 비교한다. 그래야 같은 `.expected`를 두 빌드에 쓸 수 있다. 호출 경로는 `.flags`로 `-g`를 정한 `tests/run/trace_*.qy`가 검사한다.
- 다른 폴더에 빌드한 컴파일러는 `--qylang build-tmp/qylang`처럼 지정한다.
- 환경 변수 `QY_CC`로 C 컴파일러를 바꿔 돌릴 수 있다.

### CI

GitHub Actions([.github/workflows/ci.yml](../.github/workflows/ci.yml))가 `main`에 푸시할 때와 풀 리퀘스트마다 다음을 돌린다.

- **컴파일러:** Ubuntu(x86_64, arm64), macOS(arm64), 윈도우(x86_64)에서 위의 준비 방법대로 의존성을 설치하고([.github/actions/install-deps](../.github/actions/install-deps/action.yml). 릴리스 워크플로도 쓴다) 빌드한 뒤, `python3 tests/run.py`와 `python3 tests/run.py -g`를 돌린다. 모두 돌리는 까닭은 OS마다 LLVM 패키지와 C 컴파일러(gcc, clang)가 다르고, CPU마다 기계어와 호출 규약이 달라 한쪽에서만 깨질 수 있기 때문이다. arm64 Linux는 C의 `char`에 부호가 없는 점도 나머지 둘과 다르다.
- **에디터 문법:** `editors/vscode/`와 `editors/tree-sitter-qylang/`에서 `npm ci`와 `npm test`를 돌린다. tree-sitter는 테스트하면서 `grammar.js`로 `src/`를 다시 만드므로, 그 뒤 `src/`에 차이가 있으면 실패한다. `grammar.js`만 고치고 만든 파서를 커밋하지 않은 경우를 잡는다.

벤치마크는 실행 시간이 기계마다 달라 CI에서 돌리지 않는다.

## 릴리스

`v`로 시작하는 태그를 push하면 [.github/workflows/release.yml](../.github/workflows/release.yml)이 OS와 CPU별 설치 묶음을 만들어 draft 릴리스에 올린다.

1. `CMakeLists.txt`의 `project(qylang VERSION ...)`을 릴리스할 버전으로 바꿔 main에 합친다. 이 값이 `qylang --version`이 된다.
2. main의 CI가 통과하면 그 커밋에 태그를 달고 push한다.

   ```bash
   git tag -a v0.1.0 -m "qylang 0.1.0"
   ```

   ```bash
   git push origin v0.1.0
   ```

3. 워크플로가 끝나면 GitHub의 draft 릴리스에서 노트를 고친다. 노트 초안은 지난 릴리스 뒤의 풀 리퀘스트 목록으로 만들어져 있다. 받는 사람이 LLVM 23.1과 C 컴파일러를 직접 설치해야 한다는 것([준비](#준비))을 적는다.
4. 빌드하지 않은 기계에서 묶음을 받아 풀고, `bin/qylang`으로 hello를 빌드해 실행해 본 뒤 공개한다.

워크플로가 하는 일:

- **묶음:** Linux x86_64와 arm64는 가장 오래된 Ubuntu에서, macOS arm64와 윈도우 x86_64는 GitHub의 최신 macOS와 윈도우에서 Release로 빌드한다. `cmake --install`로 만든 [설치](#설치) 묶음을 `qylang-<버전>-<OS>-<CPU>.tar.gz`(윈도우는 `.zip`)로 압축하고, SHA-256 체크섬 파일(`.sha256`)과 함께 올린다.
- **가장 오래된 Ubuntu에서 빌드하는 까닭:** 묶음의 `qylang`과 런타임 라이브러리는 빌드한 배포판보다 오래된 glibc에서 돌지 않는다. 그래서 GitHub 러너가 있고 apt.llvm.org가 LLVM 23을 내는 Ubuntu 가운데 가장 오래된 것에서 빌드한다. 지금 쓰는 버전은 release.yml의 `os`에 있다. GitHub가 그 러너를 없애면 그때 남은 가장 오래된 Ubuntu로 바꾼다.
- **검사:** 태그와 `qylang --version`이 다르면 멈춘다. 묶음을 올리기 전에 `python3 tests/run.py`, `python3 tests/run.py -g`를 돌리고, 묶음을 저장소 밖에 풀어 hello를 빌드해 실행해 본다.
- 같은 태그로 다시 돌리면 이미 있는 draft 릴리스에 묶음을 덮어쓴다.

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
| `runtime/` | 생성된 코드와 함께 링크되는 런타임 (C) |
| `std/` | 표준 라이브러리 (qylang) |
| `examples/` | 예제 프로그램 |
| `tests/` | 테스트 하네스와 테스트 케이스 |
| `bench/` | 벤치마크 프로그램과 측정 스크립트 |
| `editors/` | 에디터 확장 ([internals/editors.md](internals/editors.md)) |
| `docs/` | 문서 ([docs/README.md](README.md)) |
