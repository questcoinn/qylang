# 구조체, 배열, 문자열

## 구조체

```
struct Point {
    x: int
    y: int
} impl {
    fn new(x: int, y: int) => Point {
        Point { x, y }
    }
    fn dist2(self, other: Point) => int {
        let dx = self.x - other.x
        let dy = self.y - other.y
        dx * dx + dy * dy
    }
    fn shift(mut self, dx: int) {
        self.x += dx
    }
}
```

### 선언과 리터럴

- 필드는 `이름: 타입`이고 쉼표 또는 줄바꿈으로 구분한다.
- 리터럴은 모든 필드를 한 번씩 줘야 한다. 순서는 자유이고 기본값은 없다.
- 필드 이름과 변수 이름이 같으면 `Point { x, y }`처럼 줄여 쓸 수 있다.
- 구조체는 값 타입이다([types.md](types.md#값-타입-의미론)). 필드는 변수가 `let mut`일 때만 바꿀 수 있다.
- 구조체가 자기 자신을 값으로 담으면(`struct Node { next: Node }`) 크기가 무한이라 에러다. 열거형을 거치는 것(`next: Option<Node>`)이나 배열(`children: [Node]`)은 된다.

### 메서드

- 메서드는 타입 선언의 닫는 `}` 바로 뒤에 붙인 `impl { }` 블록 하나에만 정의한다. 메서드가 없으면 `impl`을 생략한다. 열거형도 같다.
- 첫 매개변수가 `self`면 인스턴스 메서드이고 `p.dist2(q)`로 부른다. `self`는 바꿀 수 없다.
- `mut self` 메서드만 필드를 바꿀 수 있다. 부른 쪽의 변수를 직접 바꾸므로 `let mut` 변수(또는 그 필드·원소)에서만 부를 수 있다.
- `self`가 없는 메서드는 정적 메서드이고 `Point.new(1, 2)`처럼 타입 이름에 `.`을 붙여 부른다. `new`는 키워드가 아니라 관례다.
- 필드와 메서드는 같은 이름을 쓸 수 없다.
- 트레잇 구현은 `impl 트레잇 for 타입 { }`으로 따로 쓴다([generics.md](generics.md#트레잇)).

## 배열

- 타입은 `[T]` 하나이고 길이가 늘어난다. 고정 크기 배열은 없다.
- 리터럴은 `[1, 2, 3]`, 채우기는 `[0; 10]`(0이 10개)이다. 채우는 값에 배열이 들어 있으면 원소마다 따로 복사한다. 개수가 음수면 패닉한다.
- 빈 배열 `[]`은 타입을 알 수 있는 곳에서만 쓴다(`let mut v: [int] = []`).
- 인덱스는 `a[i]`, 수정은 `a[i] = x`, 원소의 필드는 `a[i].x = 1`이다. 범위를 벗어나면 패닉한다.
- 배열은 값 타입이다. `let mut b = a`는 복사본을 만든다.

| 메서드 | 설명 |
|---|---|
| `len() => int` | 원소 개수 |
| `push(x)` | 끝에 넣는다 (`mut`) |
| `pop() => T` | 마지막 원소를 빼서 돌려준다. 비어 있으면 패닉 (`mut`) |

`for`로 도는 방법은 [control-flow.md](control-flow.md#for)에 있다.

## 문자열

- `str`은 불변 UTF-8 바이트열이다. 연결하면 새 문자열이 생긴다.
- 길이와 위치는 바이트 단위다(Go, Rust와 같다). `s[i]` 인덱스는 없다.
- 연결은 `+`, 비교는 `==`, `!=`다. 크기 비교 연산자(`<` 등)는 없다([types.md](types.md#비교)).
- 숫자·bool을 문자열로 바꿀 때는 `x.to_str()`을 쓴다([stdlib.md](stdlib.md#prelude)).

| 메서드 | 설명 |
|---|---|
| `len() => int` | 바이트 수 |
| `byte_at(i) => int` | i번째 바이트 값. 범위를 벗어나면 패닉 |
| `slice(a, b) => str` | a부터 b-1 바이트까지. 범위를 벗어나거나 UTF-8 글자 중간을 자르면 패닉 |
| `split(sep) => [str]` | sep으로 나눈다. 빈 조각도 남긴다(`"a,,b"` → `["a", "", "b"]`, `""` → `[""]`). sep이 빈 문자열이면 패닉 |
| `split_whitespace() => [str]` | 공백(스페이스, 탭, 줄바꿈 등)으로 나눈다. 이어진 공백은 하나로 보고 빈 조각은 남기지 않는다 |
| `lines() => [str]` | `\n`과 `\r\n`으로 나눈다. 마지막 줄바꿈 뒤의 빈 줄은 넣지 않는다(`"a\n"` → `["a"]`) |
| `trim() => str` | 앞뒤 ASCII 공백을 지운다 |
| `contains(s) => bool` | `contains("")`는 true |
| `starts_with(s) => bool` | `starts_with("")`는 true |
| `to_int() => Option<int>` | 10진 정수로 읽는다. 앞에 `+`나 `-` 기호 하나를 붙일 수 있다(`"+5"`는 5). 앞뒤 공백은 허용하지 않고, 범위를 넘으면 `None` |
| `to_i8()` ~ `to_u64() => Option<타입>` | `to_int()`와 같고, 그 정수 타입의 범위를 넘으면 `None`. `to_i64()`는 `to_int()`와 같다 |
| `to_str() => str` | 자기 자신 |
| `hash() => int` | `Hash` 트레잇 |

글자 단위 처리(`chars()`)와 문자열 보간은 아직 없다.
