# 모듈

```
// geometry/point.qy
export struct Point { export x: int, export y: int }

export fn origin() => Point {
    Point { x: 0, y: 0 }
}

fn helper() => int { 0 }   // 공개하지 않는다

// main.qy
import geometry.point
import std.io

fn main() {
    let p = point.Point { x: 1, y: 2 }
    io.print(p.x + point.origin().x)
}
```

## 모듈과 경로

- 파일 하나가 모듈 하나다. 폴더 경로가 모듈 경로가 된다(`geometry/point.qy` → `geometry.point`).
- 모듈 파일은 처음 컴파일한 파일이 있는 폴더를 기준으로 찾는다. `import geometry.point`는 `geometry/point.qy`를 읽는다.
- `std.`로 시작하는 모듈은 표준 라이브러리 폴더에서 찾는다([stdlib.md](stdlib.md)).
- 프로그램 전체를 한 번에 컴파일해 실행 파일 하나를 만든다.

## 가져오기

- `import geometry.point`로 가져오고, 가져온 모듈은 마지막 이름(`point`)으로 쓴다.
- 다른 모듈의 선언은 `point.Point`, `point.origin()`, `map.Map<str, int>`, `shapes.Shape.Circle(1)`처럼 모듈 이름을 붙여 쓴다.
- 가져온 모듈 이름과 같은 이름의 지역 변수, 함수, 타입을 선언하면 에러다. 별칭(`import a.b as c`)은 없다.

### 이름 골라 가져오기

```
import geometry.point.{Point, origin}
import std.io.{print}

fn main() {
    let p = Point { x: 1, y: 2 }
    print(p.x + origin().x)
}
```

- `import 모듈.{이름, ...}`은 모듈에서 `export`한 함수, 구조체, 열거형, 트레잇을 골라 가져온다. 가져온 이름은 모듈 이름 없이 쓴다. 타입을 가져오면 메서드와 변형도 `Point.new()`, `Shape.Circle(1)`처럼 쓴다.
- 이 형태는 모듈 이름을 가져오지 않는다. `point.origin()`처럼 모듈 이름도 쓰려면 `import geometry.point`를 따로 넣는다. 두 형태를 함께 써도 된다.
- 이름은 쉼표로 구분하고 줄을 바꿔 써도 된다. 마지막 쉼표는 있어도 된다. 빈 목록 `{}`은 에러다.
- 다음은 에러다: 모듈에 없거나 공개되지 않은 이름, 같은 이름을 두 번 가져오기, 이 모듈의 선언과 같은 이름, 가져온 모듈 이름과 같은 이름. 열거형의 변형(`Circle`)만 따로 가져올 수는 없다.
- 지역 변수는 가져온 이름을 가린다. 이 모듈의 선언과 같다. 가져온 이름은 prelude의 이름보다 먼저 찾는다.
- 모듈이 서로를 가져오는 순환은 에러다.

## 공개 범위

```
// bank.qy
export struct Account {
    export owner: str,
    balance: int,                 // 이 모듈 안에서만 쓴다
} impl {
    export fn open(owner: str) => Account {
        Account { owner, balance: 0 }
    }

    export fn total(self) => int {
        self.balance
    }

    fn checked(self, n: int) => int {   // 이 모듈 안에서만 쓴다
        if n < 0 { 0 } else { n }
    }
}

// main.qy
import bank

fn main() {
    let a = bank.Account.open("민지")
    a.owner                       // 된다
    a.total()                     // 된다
    a.balance                     // 에러: 비공개 필드
    a.checked(1)                  // 에러: 비공개 메서드
    bank.Account { owner: "수아", balance: 5 }   // 에러: 비공개 필드가 있다
}
```

- 기본은 비공개다. 다른 모듈에 공개할 선언에는 `export`를 붙인다. 선언, 구조체 필드, 메서드가 모두 같은 규칙을 따른다.
- `export struct`, `export enum`, `export trait`은 타입 이름을 공개한다. 필드와 메서드는 따로 `export`를 붙여 하나씩 공개한다(`export x: int`, `export fn get(self)`).
- 비공개 필드와 메서드는 선언한 모듈(파일) 안이면 어디서나 쓸 수 있다. 그 타입의 메서드가 아닌 함수나 다른 타입의 메서드도 쓸 수 있다. 비공개 함수와 타입이 같은 모듈 안에서 보이는 것과 같은 단위다.
- 비공개 필드는 다른 모듈에서 읽을 수도 바꿀 수도 없다. 읽기만 공개하는 방법은 없다. 읽게 하려면 값을 돌려주는 공개 메서드를 둔다(위의 `total`).
- 비공개 필드가 하나라도 있는 구조체는 다른 모듈에서 리터럴로 만들 수 없다. 숨긴 필드는 밖에서 이름을 쓸 수 없어 값을 줄 수도 없기 때문이다. 그 모듈이 공개한 함수나 정적 메서드로 만든다(위의 `Account.open`). 그래서 모듈은 잘못된 값이 밖에서 만들어지는 것을 막을 수 있다.
- 열거형의 변형은 `export enum`이면 모두 공개다. 다른 모듈에서 `match`할 때 모든 변형을 다뤄야 하는데, 숨긴 변형이 있으면 빠짐없이 다룰 방법이 없기 때문이다.
- 함수는 `export fn`으로 하나씩 공개한다.
- 트레잇 구현은 따로 공개하지 않는다([generics.md](generics.md#트레잇)). 트레잇 선언과 트레잇 구현 안의 메서드에도 `export`를 붙이지 않는다. 붙이면 에러다. 트레잇이 보이면 그 메서드도 쓸 수 있어야 하기 때문이다.

## prelude

`std/prelude.qy`는 모든 모듈이 가져오기 없이 쓴다. prelude가 `export`한 이름은 모듈 이름 없이 쓴다(`Option`, `Some`, `Display` 등). 내용은 [stdlib.md](stdlib.md#prelude)에 있다.
