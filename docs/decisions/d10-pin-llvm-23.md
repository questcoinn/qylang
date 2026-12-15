# D10. LLVM 버전: 23.1 하나로 고정한다

- 일자: 2026-12-15
- 상태: 결정

## 배경

[D9](d09-llvm-only-remove-c-backend.md)에서 백엔드를 LLVM 하나로 정해 LLVM이 빌드에 꼭 필요해졌다. 그런데 CMake는 버전을 따지지 않고 처음 찾은 LLVM을 썼고, 개발하는 두 기계의 버전이 달랐다.

- macOS(arm64): Homebrew `llvm`, 23
- Linux(x86_64, WSL2 Ubuntu 26.04): apt의 LLVM 21

LLVM은 메이저 버전마다 C++ API가 바뀐다. 그래서 macOS에서 빌드되던 코드가 Linux에서 컴파일되지 않았다. `llvm::ConstantPointerNull::get`에 `llvm::Type*`을 넘겼는데, 이 타입을 받는 함수는 22까지 없다. 반대 방향의 차이도 이미 있었다. LLVM 23부터 끝나지 않은 블록에서 `getTerminator()`를 부르면 assert로 멈춘다([llvm.md](../internals/llvm.md#빌드)).

## 결정사항

- LLVM은 23.1만 쓴다. CMake는 `find_package(LLVM 23.1 ...)`로 찾고, 다른 버전이면 설정 단계에서 멈춘다.
- macOS는 Homebrew `llvm@23`, Linux는 LLVM 프로젝트의 apt 저장소([apt.llvm.org](https://apt.llvm.org/))로 설치한다([development.md](../development.md#준비)).

## 결정근거

| 선택지 | 장점 | 단점 |
|---|---|---|
| 23.1로 고정 | 지금 최신 안정 버전이다. macOS는 이미 23이다. | Ubuntu 26.04 기본 apt에 없어 apt.llvm.org를 추가해야 한다. |
| 22.1로 고정 | Ubuntu 26.04 기본 apt로 설치된다. | 이미 지난 메이저 버전이라 패치가 더 나오지 않는다. macOS를 바꿔야 한다. |
| 여러 버전 허용 (21~23) | 배포판에 있는 LLVM을 그대로 쓴다. | 버전 차이를 두 기계에서 다 빌드해 봐야 알게 된다. 이번 일이 그렇게 생겼다. |

버전을 하나로 고정하면 두 기계가 같은 API를 쓰므로 한쪽에서 빌드되면 다른 쪽에서도 빌드된다. 최적화 결과도 같아져 성능 수치를 기계 사이에서 비교하기 쉬워진다. 23과 22 중에서는 저장소를 하나 추가하는 비용보다, 최신 버전을 쓰고 macOS를 바꾸지 않아도 되는 쪽을 골랐다.

`23`이 아니라 `23.1`로 적는다. LLVM의 `LLVMConfigVersion.cmake`는 메이저와 마이너가 모두 같아야 맞는 버전으로 보는데, `23`만 적으면 `23.0`을 요구한 것이 된다.

## 영향

- 바뀌는 것: Ubuntu 기본 apt만으로는 빌드할 수 없다.
- 앞으로 할 일: LLVM 24가 나오면(2027년 3월쯤) 올릴지 정한다. 올리면 두 기계를 함께 바꾸고 이 문서의 상태를 바꾼다.

---

## 참고

- [D9](d09-llvm-only-remove-c-backend.md): LLVM을 하나뿐인 백엔드로 정한 결정
- [llvm.md](../internals/llvm.md): LLVM 백엔드 구조
