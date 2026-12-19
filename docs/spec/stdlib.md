# 표준 라이브러리

표준 라이브러리는 [std/](../../std/) 폴더에 qylang으로 쓰여 있다. `import std.이름`으로 가져온다. 컴파일러는 [라이브러리 폴더](../internals/pipeline.md#라이브러리-폴더)의 `std/`에서 찾는다.

내장 함수는 `panic` 하나뿐이다([diagnostics.md](diagnostics.md#실행-중-패닉)). 출력도 `std.io`의 함수다.

## prelude

모든 모듈이 가져오기 없이 쓴다([std/prelude.qy](../../std/prelude.qy)).

| 이름 | 설명 |
|---|---|
| `Option<T>` | `Some(T)`, `None` ([enums.md](enums.md#option과-result)) |
| `Result<T, E>` | `Ok(T)`, `Err(E)` |
| `trait Display` | `to_str(self) => str`. 정수·실수 타입, `bool`, `str`에 구현되어 있다 |
| `trait Iterator<T>` | `next(mut self) => Option<T>`. 구현한 값은 `for`로 돈다([control-flow.md](control-flow.md#반복자)) |
| `CharIter` | `s.iter_chars()`가 돌려주는 글자 반복자([data.md](data.md#문자열)) |

`Option`의 메서드:

| 메서드 | 설명 |
|---|---|
| `unwrap() => T` | 값을 꺼낸다. `None`이면 패닉 |
| `unwrap_or(default) => T` | `None`이면 default |
| `is_some()`, `is_none()` | |

`Result`의 메서드:

| 메서드 | 설명 |
|---|---|
| `unwrap() => T` | 성공 값을 꺼낸다. `Err`이면 패닉 |
| `unwrap_or(default) => T` | `Err`이면 default |
| `is_ok()`, `is_err()` | |

prelude 함수 안에서 패닉이 나면, 패닉 위치는 prelude 안이 아니라 그 함수를 부른 곳으로 보여 준다. 고칠 곳은 부른 쪽이기 때문이다.

## std.io

| 함수 | 설명 |
|---|---|
| `print<T: Display>(x: T)` | `x.to_str()`을 출력하고 줄을 바꾼다 |
| `eprint<T: Display>(x: T)` | `print`와 같지만 표준 에러에 쓴다. 앞서 `print`로 쓴 내용이 먼저 보이도록 표준 출력을 먼저 비운다 |
| `read_line() => Option<str>` | 표준 입력에서 한 줄. 끝의 줄바꿈은 뺀다. 입력이 끝나면 `None` |
| `read_all() => str` | 남은 표준 입력 전체 |

```
import std.io

fn main() {
    io.print("hello")
}
```

사용자 타입도 `for 타입 impl Display`를 쓰면 `io.print`로 출력할 수 있다. 배열은 출력할 수 없으므로 원소를 하나씩 출력한다.

## std.fs

| 함수 | 설명 |
|---|---|
| `read_file(path) => Result<str, str>` | 파일 내용 전체 |
| `write_file(path, text) => Result<(), str>` | 파일을 text로 덮어쓴다 |

에러 값은 경로와 이유를 담은 메시지다.

## std.env

| 함수 | 설명 |
|---|---|
| `args() => [str]` | 명령줄 인자. `args()[0]`은 프로그램 경로다 |
| `exit(code: int) => !` | 종료 코드 `code`로 프로그램을 끝낸다. 버퍼에 남은 표준 출력도 내보낸다 |

`main`이 끝나면 종료 코드는 0이고, 패닉하면 101이다. `exit`의 `code`가 0..255 밖이면 패닉한다. 운영체제는 종료 코드의 아래 8비트만 남겨서, 그대로 두면 `exit(256)`이 성공(0)으로 보이기 때문이다.

## std.map

`Map<K: Hash + Eq, V>`: 해시 맵. 다른 값처럼 값 타입이다.

| 메서드 | 설명 |
|---|---|
| `map.new()`, `map.Map.new()` | 빈 맵 |
| `set(k, v)` | 값을 넣는다. 키가 있으면 바꾼다 (`mut`) |
| `update(k, default, f: fn(mut V))` | 키의 값을 `f`로 그 자리에서 바꾼다. 키가 없으면 `default`를 넣고 바꾼다 (`mut`) |
| `get(k) => Option<V>` | |
| `contains(k) => bool` | |
| `remove(k) => Option<V>` | 지운 값. 없었으면 `None` (`mut`) |
| `len() => int` | |
| `keys() => [K]` | 키를 넣은 순서대로 |

```
import std.map

fn inc(mut n: int) {
    n += 1
}

let mut counts: map.Map<str, int> = map.new()
counts.update("a", 0, inc)
```

`update`는 키를 한 번만 찾고 값을 복사하지 않는다. `counts.set(k, counts.get(k).unwrap_or(0) + 1)`은 키를 두 번 찾고, 값이 배열이면 배열을 통째로 복사한다. `f`가 새 값을 돌려주는 `fn(V) => V`가 아니라 값을 바꾸는 `fn(mut V)`인 까닭도 같다. 새 값을 돌려받으면 `Map<str, [int]>`에 원소 하나를 넣을 때마다 배열을 복사한다.
