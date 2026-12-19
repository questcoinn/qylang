# 어휘와 문법

## 소스 파일

- 소스 파일은 UTF-8이고 확장자는 `.qy`다. 파일 하나가 모듈 하나다([modules.md](modules.md)).
- 최상위에는 `import`, 함수, 구조체, 열거형, 트레잇, 트레잇 구현(`for 타입 impl 트레잇`)만 올 수 있다. 문장은 함수 안에만 쓴다.
- 진입점은 `fn main()`이다. 프로그램에 정확히 하나 있어야 하고, 처음 컴파일한 파일에 있어야 한다. 매개변수와 반환 타입이 없다.

## 주석

- `//`부터 줄 끝까지가 주석이다. 블록 주석은 없다.

## 줄바꿈과 문장 끝

- 문장은 줄바꿈으로 끝난다. 세미콜론은 쓰지 않고, 한 줄에 문장 두 개를 쓸 수 없다.
- 줄이 다음 토큰으로 끝나면 그 줄바꿈이 문장을 끝낸다: 정수·실수·문자열 리터럴, 이름, `true`, `false`, `self`, `return`, `break`, `continue`, `)`, `]`, `}`, `?`.
- 그 밖의 토큰(연산자, `,`, `{` 등)으로 끝난 줄은 다음 줄로 이어진다. 그래서 긴 식은 연산자를 줄 끝에 두고 나눈다.
- `( )`와 `[ ]` 안의 줄바꿈은 문장을 끝내지 않는다. `{ }` 안에서는 위 규칙을 따른다.
- 블록을 여는 `{`는 앞 부분과 같은 줄에 써야 한다(`fn main() {`). 다음 줄에 쓰면 에러다.
- 예외로 `else`와 `impl`은 앞의 `}` 다음 줄에서 시작해도 된다.

## 키워드

```
fn let mut if else while for in break continue return
true false struct enum impl trait self match import export
```

`panic`은 키워드가 아니라 내장 함수 이름이다([diagnostics.md](diagnostics.md)). 이름이 `__qy_`로 시작하는 함수는 표준 라이브러리 안에서만 부를 수 있다.

## 리터럴

- 정수: 10진수만 쓴다. `18446744073709551615`까지 쓸 수 있고, 타입은 들어갈 자리가 정한다([types.md](types.md#정수)).
- 실수: `1.5`, `2.0`처럼 소수점 앞뒤에 숫자가 있어야 한다. `1.`, `.5`, 지수 표기(`1e3`)는 없다. `1..5`(범위)와 `1.to_str()`은 점 뒤가 숫자가 아니므로 정수다([types.md](types.md#실수)).
- 불리언: `true`, `false`
- 문자열: `"..."`. 이스케이프는 `\n \t \r \\ \" \{ \}`만 있다. 한 줄 안에서 닫아야 한다. `{식}`은 보간이다([data.md](data.md#문자열-보간)).
- 값 없음: `()`. 타입 인자 자리에서 쓴다(`Ok(())`). ([types.md](types.md))
- 배열: `[1, 2, 3]`, `[값; 개수]`. ([data.md](data.md))
- 구조체: `Point { x: 1, y: 2 }`, 줄여 쓰기 `Point { x, y }`. ([data.md](data.md))

## 구분자

구조체 필드, 구조체 리터럴, 열거형 변형, `match` 팔은 쉼표 또는 줄바꿈으로 구분한다. 끝의 쉼표는 있어도 된다. 함수 인자와 배열 리터럴은 쉼표로 구분한다.

## 속성

```
@deprecated("use total()")
export fn sum(xs: [int]) => int { ... }

@one @two(T)
struct Account {
    @three(K, "설명") export owner: str,
}
```

- 속성은 `@이름` 또는 `@이름(인자, ...)`로 쓰고, 선언에 대한 정보를 컴파일러에 준다.
- 정의된 속성은 `@allow`, `@deprecated`([diagnostics.md](diagnostics.md#경고)), `@generic`([generics.md](generics.md#제네릭-타입에-구현))이다. 함수를 펼치라는 `@inline` 같은 최적화 힌트는 없다. 함수를 펼칠지는 LLVM이 정한다. 그 밖의 속성은 "모르는 속성" 에러이고, 비슷한 이름이 있으면 제안한다. 이름을 잘못 쳤을 때 아무 일도 일어나지 않으면 원인을 찾기 어렵기 때문이다.
- 같은 속성을 한 선언에 두 번 붙이면 에러다.
- 선언에만 붙인다: 최상위 선언(함수, 구조체, 열거형, 트레잇, 트레잇 구현), 메서드, 트레잇의 메서드 선언, 필드, 열거형 변형. 문장, 식, `import`에 붙이면 에러다.
- 선언의 맨 앞, `export`보다 앞에 쓴다. 여러 개를 쓸 수 있고, 한 줄에 띄어 써도 줄을 바꿔 써도 된다. 속성 뒤의 줄바꿈은 선언을 끝내지 않는다.
- 인자는 쉼표로 구분한 이름이나 문자열 리터럴이다. 보간(`"{x}"`)은 쓸 수 없다. 인자가 없으면 괄호를 쓰지 않는다. 식을 받지 않는 까닭은, 받으면 언제 어떻게 계산할지 정해야 하는데 이름과 문자열로 충분하기 때문이다.

## 연산자 우선순위

낮은 것부터 높은 것 순서다. 이항 연산자는 모두 왼쪽 결합이다.

| 순위 | 연산자 |
|---|---|
| 1 | `\|\|` |
| 2 | `&&` |
| 3 | `== != < <= > >=` (이어 쓸 수 없다) |
| 4 | `+ -` |
| 5 | `* / %` |
| 6 | 단항 `- !` |
| 7 | 호출 `f()`, 필드 `.x`, 인덱스 `[i]`, `?` |

- 단항 `-`는 이항 연산자보다 먼저 묶인다. `-2 * 3`은 `(-2) * 3`이다.
- 비교 연산자는 이어 쓸 수 없다. `a < b < c`는 에러이고 `a < b && b < c`로 쓴다.
- 대입(`=`, `+=` 등)은 연산자가 아니라 문장이다([control-flow.md](control-flow.md)).

## 조건 자리의 구조체 리터럴

`if`, `while`, `for`, `match`의 머리에는 구조체 리터럴을 바로 쓸 수 없고 괄호로 감싸야 한다. `if p == Point { x: 1 } {`에서 어느 `{`가 블록인지 정할 수 없기 때문이다. 괄호 없이 쓰면 괄호로 감싸라고 알려 주는 에러가 난다.

```
if p == (Point { x: 1, y: 2 }) {
    ...
}
```

## 문법 요약

파서([src/parser.cpp](../../src/parser.cpp))가 따르는 문법이다. 식의 우선순위는 위 [연산자 우선순위](#연산자-우선순위)를 따른다.

```
program    = { import | { attr } ( [ "export" ] ( fn_decl | struct_decl | enum_decl | trait_decl ) | impl_decl ) }
attr       = "@" IDENT [ "(" [ attr_arg { "," attr_arg } ] ")" ]     뒤에 줄바꿈 가능
attr_arg   = IDENT | STRING                                    보간 없는 문자열
import     = "import" IDENT { "." IDENT } [ "." "{" IDENT { "," IDENT } [ "," ] "}" ]     목록 안에서는 줄바꿈 가능
fn_decl    = "fn" IDENT [ generics ] "(" [ params ] ")" [ "=>" type ] block
generics   = "<" IDENT [ ":" path { "+" path } ] { "," ... } ">"
params     = param { "," param }        메서드는 첫 매개변수로 "self" 또는 "mut self"를 쓸 수 있다
param      = [ "mut" ] IDENT ":" type
struct_decl= "struct" IDENT [ generics ] "{" [ field { (","|NEWLINE) field } ] "}" [ impl_block ]
enum_decl  = "enum" IDENT [ generics ] "{" [ variant { (","|NEWLINE) variant } ] "}" [ impl_block ]
variant    = { attr } IDENT [ "(" type { "," type } ")" ]
impl_block = "impl" "{" { { attr } [ "export" ] fn_decl } "}"
trait_decl = "trait" IDENT "{" { { attr } "fn" IDENT "(" params ")" [ "=>" type ] } "}"
impl_decl  = "for" target "impl" path "{" { { attr } fn_decl } "}"
target     = type                     단, 타입 인자와 배열 원소에 제약을 쓸 수 있다: Box<T: Show + Eq>
field      = { attr } [ "export" ] IDENT ":" type
type       = path [ "<" type { "," type } ">" ] | "[" type "]" | "(" ")"
           | "fn" "(" [ [ "mut" ] type { "," [ "mut" ] type } ] ")" [ "=>" type ]     함수 타입
path       = IDENT [ "." IDENT ]                              모듈 이름.타입 이름
block      = "{" { stmt } "}"                        마지막 문장이 식이면 블록의 값
stmt       = ( let | assign | return | "break" | "continue" | while | for | expr ) 문장끝
문장끝      = NEWLINE | 다음이 "}" | 파일 끝
let        = "let" [ "mut" ] IDENT [ ":" type ] "=" expr
assign     = place ( "=" | "+=" | "-=" | "*=" | "/=" | "%=" ) expr     place: 이름, 필드, 원소
return     = "return" [ expr ]
while      = "while" expr⁰ block
for        = "for" IDENT [ "," IDENT ] "in" expr⁰ [ ".." expr⁰ ] block
expr       = 정수 | 실수 | 문자열 | "true" | "false" | 이름 | "self" | "(" expr ")" | "(" ")" | block | if | match
           | 구조체리터럴 | "[" [ expr { "," expr } ] "]" | "[" expr ";" expr "]"
           | ("-" | "!") expr | expr 이항연산자 expr | expr "?"
           | expr "(" [ arg { "," arg } ] ")" | expr "." IDENT | expr "[" expr "]" | lambda
lambda     = "fn" "(" [ lparam { "," lparam } ] ")" [ "=>" type ] block     익명 함수
lparam     = [ "mut" ] IDENT [ ":" type ]                     타입은 넘기는 자리에서 정할 수 있으면 생략
arg        = [ "mut" ] expr                                   mut: mut 매개변수에 넘기는 인자
구조체리터럴 = path "{" [ 필드값 { (","|NEWLINE) 필드값 } ] "}"     필드값 = IDENT [ ":" expr ]
if         = "if" expr⁰ block [ "else" ( if | block ) ]
match      = "match" expr⁰ "{" { arm (","|NEWLINE) } "}"
arm        = pattern [ "if" expr ] "=>" expr
pattern    = 단일패턴 { "|" 단일패턴 }
단일패턴    = "_" | 정수 | "-" 정수 | 문자열 | "true" | "false" | IDENT
           | IDENT { "." IDENT } [ "(" pattern { "," pattern } ")" ]
```

`expr⁰`은 구조체 리터럴을 괄호 없이 쓸 수 없는 식이다([조건 자리의 구조체 리터럴](#조건-자리의-구조체-리터럴)).
