# 열거형과 match

## 열거형

```
enum Expr {
    Num(int)
    Neg(Expr)
    Add(Expr, Expr)
} impl {
    fn eval(self) => int {
        match self {
            Expr.Num(n) => n
            Expr.Neg(e) => -e.eval()
            Expr.Add(a, b) => a.eval() + b.eval()
        }
    }
}

let e = Expr.Add(Expr.Num(1), Expr.Neg(Expr.Num(3)))
```

- 변형은 값을 순서대로만 담는다: `Circle(int)`, `Rect(int, int)`, `Empty`. 이름 붙은 필드가 필요하면 구조체를 담는다.
- 변형은 항상 열거형 이름을 붙여 쓴다: `Shape.Circle(2)`, `Shape.Empty`. 다른 모듈의 열거형은 `shapes.Shape.Circle(1)`이다. `Option`, `Result`의 변형만 예외로 `Some(x)`, `None`, `Ok(x)`, `Err(e)`처럼 이름 없이 쓴다.
- 자기 자신을 담는 열거형(`Add(Expr, Expr)`)을 표시 없이 쓸 수 있다.
- 열거형은 값 타입이다. 값 전체를 다시 대입할 수는 있지만, 변형 안의 값을 그 자리에서 바꾸는 방법은 없다.
- 메서드는 구조체처럼 `enum ... { } impl { }`에 정의한다.
- 변형 이름은 한 열거형 안에서 겹칠 수 없고, 같은 열거형의 메서드 이름과도 겹칠 수 없다.

## match

```
fn precedence(op: str) => int {
    match op {
        "+" | "-" => 1
        "*" | "/" => 2
        _ => 0
    }
}
```

- `match 값 { 패턴 => 식 ... }`은 식이다. 모든 팔의 타입이 같아야 한다.
- 팔은 쉼표 또는 줄바꿈으로 구분한다. 식 자리에 `{ }` 블록을 쓸 수 있다.
- `return`, `break`, `continue`는 문장이라 팔의 값 자리에 바로 쓸 수 없고 블록으로 감싼다: `None => { return Err("...") }`.
- 팔은 위에서부터 차례로 시험한다.
- 모든 경우를 다뤘는지 검사한다. 빠진 경우가 있으면 예를 들어 알려 주는 에러를 낸다(예: `Shape.Empty`가 빠졌습니다).
- 앞 팔들이 이미 모든 경우를 다뤄서 실행될 수 없는 팔은 경고한다.
- `if let`, `while let`은 없다. 패턴 하나만 볼 때도 `match`를 쓴다.

## 패턴

| 패턴 | 예 |
|---|---|
| 변형 | `Shape.Rect(w, h)`, `Some(x)`, `None`. 안에 다시 패턴을 쓸 수 있다: `Err(ParseError.BadDigit(c))` |
| 변수 바인딩 | `x` (불변) |
| 무시 | `_` |
| 리터럴 | `1`, `-1`, `"+"`, `true` |
| 값 없음 | `()`, 예: `Ok(()) => ...` |
| 묶기 | `"+" \| "-"` |
| 가드 | `Expr.Num(n) if n < 0 => ...` |

- `int`와 `str` 리터럴만으로는 모든 경우를 다룰 수 없으므로 `_`나 바인딩 팔이 필요하다.
- `|`로 묶은 패턴들은 같은 이름의 변수를 같은 타입으로 바인딩해야 한다.
- 가드가 있는 팔은 빠짐없이 다뤘는지 검사할 때 없는 것으로 본다.

## Option과 Result

prelude에 qylang으로 정의한 제네릭 열거형이다. 모든 모듈에서 가져오기 없이 쓴다.

```
enum Option<T> { Some(T), None }
enum Result<T, E> { Ok(T), Err(E) }
```

- 타입이 정해지지 않는 `None`, `Ok(1)`(E를 모름), `Err("x")`(T를 모름)는 변수 타입이나 반환 타입 같은 주변 타입에서 정한다. 정할 수 없으면 타입을 적으라는 에러를 낸다.
- 메서드(`unwrap`, `unwrap_or` 등)는 [stdlib.md](stdlib.md#prelude)에 있다.

## `?` 연산자

복구할 수 있는 실패는 `Result`와 `?`로, 복구할 수 없는 실패는 패닉으로 다룬다. 예외(`try`/`catch`)는 없다.

```
fn sum_two(a: str, b: str) => Result<int, str> {
    let x = parse_digit(a)?
    let y = parse_digit(b)?
    Ok(x + y)
}
```

- 후위 연산자다. `Result`에 쓰면 `Ok(v)`는 `v`가 되고, `Err(e)`면 함수가 바로 `Err(e)`를 돌려준다. `Option`에 쓰면 `None`일 때 함수가 `None`을 돌려준다.
- 같은 종류를 돌려주는 함수 안에서만 쓸 수 있다. `Result`는 에러 타입 E가 같아야 하고 자동 변환은 없다. 그래서 `main`에서는 쓸 수 없다.
