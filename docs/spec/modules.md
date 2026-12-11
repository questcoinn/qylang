# 모듈

```
// geometry/point.qy
export struct Point { x: int, y: int }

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
- 모듈이 서로를 가져오는 순환은 에러다.

## 공개 범위

- 기본은 비공개다. 다른 모듈에 공개할 선언에는 `export`를 붙인다.
- `export struct`, `export enum`, `export trait`은 타입을 통째로 공개한다. 필드, 메서드, 변형이 모두 공개되고 필드별로 숨기는 방법은 없다.
- 함수는 `export fn`으로 하나씩 공개한다.
- 트레잇 구현은 따로 공개하지 않는다([generics.md](generics.md#트레잇)).

## prelude

`std/prelude.qy`는 모든 모듈이 가져오기 없이 쓴다. prelude가 `export`한 이름은 모듈 이름 없이 쓴다(`Option`, `Some`, `Display` 등). 내용은 [stdlib.md](stdlib.md#prelude)에 있다.
