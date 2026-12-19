# qylang 언어 명세

이 폴더는 qylang이 **지금 어떻게 동작하는지**를 주제별로 적는다. 컴파일러가 어떻게 구현하는지는 [내부 구조](../internals/)에, 큰 방향을 정한 이유는 [설계 결정](../decisions/)에 있다.

규칙을 새로 정하거나 바꾸면 이 폴더의 해당 문서를 고친다. 명세에는 바뀐 뒤의 규칙만 남긴다. 규칙에 이유가 있으면 규칙 옆에 쓴다. 바뀐 이력은 git 기록으로 본다.

## 문서

| 문서 | 내용 |
|---|---|
| [syntax.md](syntax.md) | 소스 파일, 주석, 줄바꿈, 키워드, 리터럴, 속성, 연산자 우선순위 |
| [types.md](types.md) | 타입 목록, 타입 검사와 추론, 정수(리터럴, 연산, 변환), 실수, 비교, 값 타입 의미론 |
| [control-flow.md](control-flow.md) | 변수, 대입, 블록과 `if`, `while`, `for`, 함수 |
| [data.md](data.md) | 구조체와 메서드, 배열, 문자열 |
| [enums.md](enums.md) | 열거형, `match`와 패턴, `Option`·`Result`와 `?` |
| [generics.md](generics.md) | 제네릭, 트레잇, 기본 제공 트레잇 |
| [modules.md](modules.md) | 모듈, `import`·`export`, 모듈 찾기 |
| [stdlib.md](stdlib.md) | prelude, `std.io`, `std.fs`, `std.env`, `std.map` |
| [diagnostics.md](diagnostics.md) | 컴파일 에러, 경고, 이름 제안, 실행 중 패닉 |

## 한눈에 보기

```
import std.io
import std.map

enum Shape {
    Circle(int)
    Rect(int, int)
}

fn inc(mut n: int) {
    n += 1
}

struct Counter {
    counts: map.Map<str, int>,
} impl {
    fn add(mut self, key: str) {
        self.counts.update(key, 0, inc)   // 함수 값을 넘긴다
    }
}

fn area(s: Shape) => int {
    match s {
        Shape.Circle(r) => 3 * r * r
        Shape.Rect(w, h) => w * h
    }
}

fn main() {
    let mut c = Counter { counts: map.new() }
    for name in ["a", "b", "a"] {
        c.add(name)
    }
    io.print(c.counts.get("a").unwrap())    // 2
    io.print(area(Shape.Rect(2, 3)))         // 6
}
```

- 중괄호 블록, 줄바꿈으로 문장을 끝낸다. 세미콜론은 없다.
- `let`은 불변, `let mut`은 가변이다. 타입은 이름 뒤에 쓴다(`let x: int = 1`).
- 함수는 `fn name(a: int) => int { ... }`, 진입점은 `fn main()`이다.
- 표현식 중심이다. `if`, 블록, `match`가 값을 만들고, 블록의 마지막 식이 블록의 값이다.
- null이 없다. 값이 없을 수 있으면 `Option<T>`, 실패할 수 있으면 `Result<T, E>`와 `?`를 쓴다.
- 구조체, 배열, 열거형은 값 타입이다. 대입하면 복사본이 생긴다.
- 메서드는 타입 선언 바로 뒤의 `impl { }`에 둔다. 값을 바꾸는 메서드는 `mut self`를 받는다.
- 제네릭은 `<T: Trait>`이고 타입 인자는 적지 않고 추론한다.
- 파일 하나가 모듈 하나다. `import a.b`로 가져오고 `export`로 공개한다.
- 출력은 `import std.io` 뒤에 `io.print(x)`로 한다. 내장 함수는 `panic`뿐이다.
