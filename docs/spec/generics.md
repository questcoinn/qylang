# 제네릭과 트레잇

```
trait Show {
    fn show(self) => str
}

struct Pair<A, B> {
    first: A,
    second: B,
} impl {
    fn swap(self) => Pair<B, A> {
        Pair { first: self.second, second: self.first }
    }
}

impl Show for int {
    fn show(self) => str { self.to_str() }
}

fn show_all<T: Show>(items: [T]) => str {
    let mut out = ""
    for x in items {
        out += x.show() + " "
    }
    out
}
```

## 제네릭

- 함수, 구조체, 열거형에 타입 매개변수를 둘 수 있다: `fn f<T: Show>(x: T)`, `struct Pair<A, B>`, `enum Option<T>`. 메서드는 자기 타입의 매개변수를 쓸 수 있다.
- 부를 때 타입 인자는 적지 않는다. 인자 타입, 변수 타입, 반환 타입에서 추론한다. `f<int>()`나 `f::<int>()` 같은 표기는 없다. 추론할 수 없으면 `let v: [int] = empty()`처럼 변수에 타입을 적는다.
- 타입을 적을 때는 `Pair<int, str>`, `Option<[int]>`처럼 쓴다.
- 제네릭 함수 본문은 선언된 제약만으로 검사한다. 타입 매개변수 `T`의 값에는 제약으로 준 트레잇의 메서드만 부를 수 있다. 제약이 없으면 대입, 인자 전달, 반환만 할 수 있다.

## 트레잇

- `trait 이름 { fn 메서드(self, ...) => 타입 }`으로 선언한다. `self`를 받는 메서드 선언만 둔다. 기본 구현과 정적 메서드는 없다.
- 구현은 최상위 어디에서나 `impl Show for Point { ... }`로 쓴다. `int`, `str`, `bool` 같은 기본 타입에도 구현할 수 있다.
- 트레잇이나 타입 중 하나는 구현을 쓴 모듈에 선언되어 있어야 한다.
- 제네릭 타입에는 아직 구현할 수 없다(`impl Show for Pair<int, str>`는 에러). 배열과 `()`에도 구현할 수 없다.
- 제약은 `T: Show`, 여러 개는 `T: Show + Eq`로 쓴다.
- 트레잇 메서드 호출은 컴파일할 때 정해진다. 트레잇 객체(동적 디스패치)는 없다.
- 타입 자체의 메서드(`impl { }`)와 트레잇 메서드가 같은 이름이면 에러다.
- 트레잇 구현은 따로 공개하지 않는다. 트레잇과 타입이 모두 보이는 곳이면 어디서나 쓸 수 있다.

## 기본 제공 트레잇

| 트레잇 | 구현된 타입 | 설명 |
|---|---|---|
| `Display` | 정수·실수 타입, `bool`, `str`, 직접 구현한 타입 | `to_str(self) => str`. `io.print`가 받는다. prelude에 qylang으로 정의되어 있다. |
| `Eq` | `==`를 쓸 수 있는 모든 타입 | 자동으로 구현된다. 직접 구현할 수 없다. 제네릭 함수 안에서 `T`끼리 비교하려면 `T: Eq`가 필요하다. |
| `Hash` | 정수 타입, `str`, `bool` | `hash(self) => int`. `map.Map`의 키에 쓴다. |
