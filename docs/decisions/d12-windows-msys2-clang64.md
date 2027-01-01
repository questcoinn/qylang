# D12. 윈도우 도구 모음: MSYS2의 CLANG 환경

- 일자: 2027-01-01
- 상태: 결정

## 배경

윈도우에서 컴파일러를 빌드하고 윈도우용 실행 파일을 만들려면 C 컴파일러, 링커, C 런타임을 하나로 정해야 한다. LLVM이 만드는 오브젝트 파일과 링크하는 C 컴파일러가 같은 대상(`windows-gnu`끼리, `windows-msvc`끼리)이어야 하기 때문이다. qylang 사용자가 링크하려고 설치할 것도 이 선택으로 정해진다.

macOS와 Linux에서 arm64를 지원하므로 윈도우도 x86_64와 arm64를 함께 생각한다.

## 결정사항

- x86_64는 MSYS2의 CLANG64로 빌드하고 링크한다.
- arm64는 CLANGARM64로 한다. x86_64가 끝난 뒤에 한다.

## 결정근거

| 선택지 | 장점 | 단점 |
|---|---|---|
| MSYS2 CLANG64, CLANGARM64 | 두 CPU에서 clang, lld, libc++를 똑같이 쓴다. `-lgc`, `.a`, GCC 방식 옵션을 그대로 쓴다. | qylang 사용자도 MSYS2를 설치해야 한다. |
| MSYS2 UCRT64 | gcc라 윈도우에서 쓰는 사람이 더 많다. 나머지는 CLANG64와 비슷하다. | 같은 계열의 arm64 환경이 없어 arm64에는 clang 환경을 더해야 한다. |
| Visual Studio Build Tools | 윈도우의 표준 환경이다. | 링크 옵션, 라이브러리 이름, 컴파일 옵션을 따로 만들고, Boehm GC를 직접 빌드하거나 vcpkg로 받아야 한다. |

MSYS2를 쓰면 macOS, Linux와 같은 링크 방식을 쓸 수 있다. 그중 CLANG 환경은 CPU가 달라도 도구가 같아서 빌드 설정을 하나로 둘 수 있다.

## 영향

- 바뀌는 것: 윈도우에서 qylang을 쓰려면 MSYS2의 clang이 필요하다. Visual Studio만으로는 링크할 수 없다.
- 앞으로 할 일: arm64(CLANGARM64)를 지원한다. MSYS2는 패키지의 최신 버전만 내므로, MSYS2가 LLVM 24로 올라가면 23.1([D10](d10-pin-llvm-23.md))을 어디서 받을지 정한다.

---

## 참고

- [MSYS2 환경 비교](https://www.msys2.org/docs/environments/)
- [D10](d10-pin-llvm-23.md): LLVM을 23.1로 고정한 결정
