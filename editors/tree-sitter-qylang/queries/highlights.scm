; qylang 문법 강조. 같은 노드에 여러 패턴이 맞으면 뒤에 쓴 패턴이 이긴다.
; 그래서 넓은 규칙을 앞에, 좁은 규칙을 뒤에 쓴다. 정규식 조건(#match?)은 에디터마다 정규식 문법이 달라서
; (Neovim은 vim 정규식) 글자 범위 정도만 쓰고, 이름 목록은 #any-of?로 쓴다.

; 이름: 대문자로 시작하면 타입이나 변형이다
(identifier) @variable
((identifier) @constructor
  (#match? @constructor "^[A-Z]"))
(field_identifier) @property
((field_identifier) @constructor
  (#match? @constructor "^[A-Z]"))
(self) @variable.builtin
(wildcard_pattern) @variable.builtin
(parameter name: (identifier) @variable.parameter)

; 타입
(type_identifier) @type
((type_identifier) @type.builtin
  (#any-of? @type.builtin "int" "i8" "i16" "i32" "i64" "u8" "u16" "u32" "u64" "f32" "f64" "bool" "str"))
(never_type) @type.builtin
(module_identifier) @module

; 함수
(function_declaration name: (identifier) @function)
(function_signature name: (identifier) @function)
(call_expression function: (identifier) @function.call)
(call_expression
  function: (field_expression
    field: (field_identifier) @function.method.call))
((call_expression
  function: (field_expression
    field: (field_identifier) @constructor))
  (#match? @constructor "^[A-Z]"))
((call_expression function: (identifier) @constructor)
  (#match? @constructor "^[A-Z]"))
((call_expression function: (identifier) @function.builtin)
  (#eq? @function.builtin "panic"))

; 리터럴
(string) @string
(escape_sequence) @string.escape
(integer) @number
(float) @number.float
(boolean) @boolean

; 키워드
[
  "fn"
  "struct"
  "enum"
  "trait"
  "impl"
  "let"
] @keyword

[
  "if"
  "else"
  "match"
] @keyword.conditional

[
  "while"
  "for"
  "in"
  (break_statement)
  (continue_statement)
] @keyword.repeat

"return" @keyword.return
"import" @keyword.import
(visibility) @keyword.modifier
(mutable_specifier) @keyword.modifier

; 속성: @와 이름
(attribute "@" @attribute)
(attribute name: (identifier) @attribute)

; 연산자와 구두점
[
  "+" "-" "*" "/" "%"
  "==" "!=" "<" "<=" ">" ">="
  "&&" "||" "!"
  "=" "+=" "-=" "*=" "/=" "%="
  "=>" ".." "?" "|"
] @operator

["(" ")" "[" "]" "{" "}"] @punctuation.bracket

; 문자열 보간의 { }는 괄호 규칙보다 뒤에 써야 이긴다
(interpolation
  "{" @punctuation.special
  "}" @punctuation.special)
["," "." ":" ";"] @punctuation.delimiter

(comment) @comment
