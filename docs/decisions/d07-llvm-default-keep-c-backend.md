# D7. 기본 백엔드: LLVM, C 백엔드는 남긴다

- 일자: 2026-12-12 (6단계)
- 상태: 바뀜 (→ D9)

## 배경

[D4](d04-c-backend-then-llvm.md)에서 C 백엔드로 시작하고 6단계에서 LLVM으로 옮길지 다시 보기로 했다. 6단계에서 LLVM 백엔드를 `--backend=llvm`으로 추가했고, 테스트 128개가 두 백엔드에서 모두 통과한다. 기본 백엔드를 정해야 했다.

그때의 상황:

- LLVM 백엔드는 sieve, sort, word_count에서 C 백엔드(gcc)보다 12~40% 빠르고 json은 같다. fib만 35% 느린데, 같은 C 코드를 clang으로 컴파일해도 같은 차이가 나서 qylang이 아니라 gcc와 LLVM의 차이다([D9](d09-llvm-only-remove-c-backend.md#배경)에 표가 있다).
- LLVM은 빌드할 때 선택 사항이다. LLVM 개발 패키지가 없으면 C 백엔드만 들어간다.
- LLVM 백엔드는 아직 `-g`(디버그 정보)를 만들지 못한다.

## 결정사항

- 기본 백엔드는 LLVM이다. LLVM 없이 빌드한 qylang은 C 백엔드가 기본이다.
- C 백엔드는 남긴다. `--backend=c`로 고를 수 있다.
- `-g`와 `--emit-c`를 주면 백엔드를 고르지 않았을 때 C 백엔드를 쓴다. `--backend=llvm`과 함께 주면 에러다.
- 테스트는 두 백엔드로 모두 돌린다(`BACKEND=c tests/run.sh`).

## 결정근거

| 선택지 | 장점 | 단점 |
|---|---|---|
| LLVM 기본, C 남김 | LLVM 없는 기계에서도 빌드된다. `-g`를 C 백엔드로 계속 쓴다. | 백엔드 두 개를 함께 고쳐야 하고 테스트도 두 번 돌린다. |
| LLVM만 남김 | 코드 생성이 하나라 고칠 곳이 하나다. | LLVM을 반드시 설치해야 한다. `-g`를 LLVM에 먼저 만들어야 한다. |
| C 기본, LLVM은 옵션 | 지금과 같아 바꿀 것이 없다. | 더 빠른 백엔드를 일부러 골라야 쓴다. |

LLVM 백엔드가 대부분의 벤치마크에서 빠르므로 기본으로 한다. C 백엔드를 지우면 LLVM 설치가 필수가 되고 `-g`도 잃으므로 남긴다.

## 영향

- 바뀌는 것: `qylang build`가 옵션 없이 LLVM 백엔드를 쓴다. 새 기능을 넣을 때 `codegen_c.cpp`와 `codegen_llvm.cpp`를 함께 고친다.
- 바뀐 것: 2026-12-12에 LLVM 백엔드에도 `-g`를 만들었다([llvm.md](../internals/llvm.md#디버그-정보)). 이제 `-g`도 기본으로 LLVM 백엔드를 쓴다.
- 앞으로 할 일: C 백엔드를 남길지 다시 본다. 남는 이유는 LLVM 없이 빌드할 수 있다는 것뿐이다.

---

## 참고

- [llvm.md](../internals/llvm.md): LLVM 백엔드와 성능 비교
- [development.md](../development.md#준비): LLVM 설치
