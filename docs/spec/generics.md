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

for int impl Show {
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
- 구현은 최상위 어디에서나 `for Point impl Show { ... }`로 쓴다. 타입이 앞, `impl`이 뒤라 구조체에 붙은 `impl { }`과 같은 순서로 읽힌다. `impl Show for Point`로 쓰면 이 모양으로 쓰라는 에러가 난다. `int`, `str`, `bool` 같은 기본 타입에도 구현할 수 있다.
- 트레잇이나 타입 중 하나는 구현을 쓴 모듈에 선언되어 있어야 한다.
- 배열, 함수 타입, `()`에는 구현할 수 없다. 제네릭 타입에는 구현할 수 있다([아래](#제네릭-타입에-구현)).
- 제약은 `T: Show`, 여러 개는 `T: Show + Eq`로 쓴다.
- 트레잇 메서드 호출은 컴파일할 때 정해진다. 트레잇 객체(동적 디스패치)는 없다.
- 타입 자체의 메서드(`impl { }`)와 트레잇 메서드가 같은 이름이면 에러다.
- 트레잇 구현은 따로 공개하지 않는다. 트레잇과 타입이 모두 보이는 곳이면 어디서나 쓸 수 있다. 트레잇 선언과 구현 안의 메서드에도 `export`를 붙이지 않는다([modules.md](modules.md#공개-범위)).

### 타입 매개변수가 있는 트레잇

```
trait Source<T> {
    fn next(mut self) => Option<T>
}

for Count impl Source<int> {
    fn next(mut self) => Option<int> { ... }
}

fn count_all<T, I: Source<T>>(src: I) => int { ... }

count_all(Count { i: 0, end: 5 })   // I = Count, T = int
```

- 트레잇은 `trait Source<T>`처럼 타입 매개변수를 둘 수 있다. 메서드 선언의 매개변수와 반환 타입에 쓴다.
- 트레잇의 타입 매개변수에는 제약을 붙일 수 없다(`trait Source<T: Show>`는 에러). 트레잇 메서드에는 본문이 없어 제약으로 부를 메서드가 없기 때문이다.
- 구현과 제약에는 타입 인자를 적는다: `for Count impl Source<int>`, `I: Source<int>`. 개수가 트레잇의 타입 매개변수와 같아야 한다.
- 구현한 메서드의 시그니처는 트레잇 선언의 타입 매개변수에 구현의 타입 인자를 넣은 것과 같아야 한다. `impl Source<int>`의 `next`는 `fn next(mut self) => Option<int>`다.
- 한 타입은 한 트레잇을 한 번만 구현한다. `for Count impl Source<int>`가 있으면 `for Count impl Source<str>`는 에러다. 그래서 타입이 정해지면 트레잇의 타입 인자도 하나로 정해진다.
- 제약의 타입 인자에는 같은 목록의 다른 타입 매개변수를 쓸 수 있다: `fn count_all<T, I: Source<T>>(src: I)`. 부를 때 `I`가 정해지면 그 타입의 구현에서 `T`를 추론한다. 위 예에서 `Count`는 `Source<int>`를 구현하므로 `T`는 `int`다.
- 함수 본문에서 `src.next()`의 타입은 제약의 타입 인자를 넣은 `Option<T>`다.

### 제네릭 타입에 구현

```
for Pair<int, str> impl Show { ... }      // Pair<int, str>에만

@generic(T)
for Box<T: Show> impl Show {              // T가 Show인 모든 Box<T>에
    fn show(self) => str {
        "Box(" + self.v.show() + ")"
    }
}

@generic(T)
for Pair<T, T> impl Both<T> { ... }       // 두 타입 인자가 같은 Pair에
```

- 타입 인자를 정한 타입(`Pair<int, str>`)에는 그대로 구현한다.
- 모든 타입 인자에 대한 구현은 타입 매개변수를 `@generic(T, ...)` 속성으로 적는다. `impl<T>`처럼 따로 선언하는 자리를 두지 않는다. `@generic`에 적지 않은 이름은 모르는 타입이라 에러다. 그래서 `Box<Strng>` 같은 오타가 조용히 "모든 타입에 대한 구현"이 되지 않는다.
- `@generic`은 트레잇 구현에만 붙인다. 이름이 없거나(`@generic`), 따옴표로 쓰거나, 겹치면 에러다.
- 이름은 자유다. 구조체 선언의 이름(`struct Box<T>`의 `T`)과 같지 않아도 된다.
- `@generic`의 이름은 모두 `for` 뒤의 타입에 나와야 한다. 대상 타입에 없는 이름은 `Box<int>`를 보고도 무엇인지 정할 수 없다. 트레잇의 타입 인자에도 쓸 수 있지만(`for Wrapper<T> impl Iterator<T>`) 거기에만 쓰면 에러다. 거기에만 쓰면 한 타입이 같은 트레잇을 타입 인자마다 따로 구현하는 셈이 되기 때문이다.
- 같은 이름을 두 번 쓰면 두 자리의 타입이 같을 때만 맞는다: `Pair<T, T>`는 `Pair<int, int>`에 맞고 `Pair<int, str>`에는 맞지 않는다.
- 제약은 대상 타입에서 그 이름 뒤에 쓴다: `Box<T: Show>`, `Box<[T: Show + Eq]>`. 이름마다 한 곳에만 쓴다(`Pair<T: Show, T: Show>`는 에러). `@generic`의 이름이 아닌 타입에는 쓸 수 없다(`Box<int: Show>`는 에러). 이름 바로 뒤에 두어 이름과 제약을 한눈에 읽는다.
- 구현의 제약을 지키지 않는 타입은 그 트레잇을 구현하지 않은 것이다. 위 구현이 있어도 `Box<[int]>`는 `Show`가 아니다.
- 메서드 본문은 선언된 제약만으로 검사한다. 제네릭 함수와 같다.
- 구현은 서로 겹치면 안 된다. 두 구현의 대상 타입에 함께 맞는 타입이 하나라도 있으면 에러다: `Box<str>`와 `Box<T>`, `Pair<int, T>`와 `Pair<T, str>`(둘 다 `Pair<int, str>`에 맞는다). 제약은 보지 않는다. 제약까지 보면 다른 모듈에 구현을 하나 더하는 것만으로 서로 멀리 떨어진 두 구현이 겹치게 될 수 있다. 그래서 어떤 타입에든 맞는 구현은 많아야 하나이고, "한 타입은 한 트레잇을 한 번만 구현한다"가 그대로 성립한다.

## 기본 제공 트레잇

| 트레잇 | 구현된 타입 | 설명 |
|---|---|---|
| `Display` | 정수·실수 타입, `bool`, `str`, 직접 구현한 타입 | `to_str(self) => str`. `io.print`가 받는다. prelude에 qylang으로 정의되어 있다. |
| `Iterator<T>` | `CharIter`, 직접 구현한 타입 | `next(mut self) => Option<T>`. `for`가 돈다([control-flow.md](control-flow.md#반복자)). prelude에 qylang으로 정의되어 있다. |
| `Eq` | `==`를 쓸 수 있는 모든 타입 | 자동으로 구현된다. 직접 구현할 수 없다. 제네릭 함수 안에서 `T`끼리 비교하려면 `T: Eq`가 필요하다. |
| `Hash` | 정수 타입, `str`, `bool` | `hash(self) => int`. `map.Map`의 키에 쓴다. |
