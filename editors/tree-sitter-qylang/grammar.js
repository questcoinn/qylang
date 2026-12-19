/**
 * qylang tree-sitter 문법.
 * 규칙은 docs/spec/syntax.md의 문법 요약을 따른다. 줄바꿈으로 문장을 끝내는 규칙은 src/scanner.c가 맡는다.
 */

const PREC = {
  or: 1,
  and: 2,
  compare: 3,
  add: 4,
  mul: 5,
  unary: 6,
  postfix: 7,
};

const commaSep1 = (rule) => seq(rule, repeat(seq(',', rule)));
const commaSep = (rule) => optional(seq(commaSep1(rule), optional(',')));

// 식 규칙을 두 벌 만든다. cond가 true인 쪽은 if, while, for, match의 머리에 쓰는 식으로,
// 괄호 없이 구조체 리터럴을 쓸 수 없다. 노드 이름은 같게 보이도록 alias를 붙인다.
function expressionRules(cond) {
  const p = cond ? 'cond_' : '';
  const self = ($) => $[`_${p}expression`];
  const node = (name) => ($) => (cond ? alias($[`${p}${name}`], $[name]) : $[name]);
  return {
    [`_${p}expression`]: ($) =>
      choice(
        $._primary_expression,
        ...(cond ? [] : [$.struct_expression]),
        node('unary_expression')($),
        node('binary_expression')($),
        node('call_expression')($),
        node('field_expression')($),
        node('index_expression')($),
        node('try_expression')($),
      ),
    [`${p}unary_expression`]: ($) => prec(PREC.unary, seq(field('operator', choice('-', '!')), field('operand', self($)))),
    [`${p}binary_expression`]: ($) => {
      const table = [
        [PREC.or, '||'],
        [PREC.and, '&&'],
        [PREC.compare, choice('==', '!=', '<', '<=', '>', '>=')],
        [PREC.add, choice('+', '-')],
        [PREC.mul, choice('*', '/', '%')],
      ];
      return choice(
        ...table.map(([level, op]) =>
          prec.left(level, seq(field('left', self($)), field('operator', op), field('right', self($)))),
        ),
      );
    },
    [`${p}call_expression`]: ($) => prec(PREC.postfix, seq(field('function', self($)), field('arguments', $.arguments))),
    [`${p}field_expression`]: ($) =>
      prec(PREC.postfix, seq(field('value', self($)), '.', field('field', alias($.identifier, $.field_identifier)))),
    [`${p}index_expression`]: ($) => prec(PREC.postfix, seq(field('value', self($)), '[', field('index', $._expression), ']')),
    [`${p}try_expression`]: ($) => prec(PREC.postfix, seq(self($), '?')),
  };
}

module.exports = grammar({
  name: 'qylang',

  word: ($) => $.identifier,

  extras: ($) => [/[ \t\r\n]/, $.comment],

  externals: ($) => [$._newline, $._error_sentinel],

  supertypes: ($) => [$._expression, $._statement, $._type, $._pattern],

  conflicts: ($) => [
    // m.Point { ... }(다른 모듈의 구조체 리터럴)와 m.x(필드)는 '{'를 봐야 나뉜다
    [$._primary_expression, $.scoped_type_identifier],
  ],

  rules: {
    source_file: ($) => seq(repeat($._newline), repeat(seq($._item, repeat($._newline)))),

    _item: ($) =>
      choice($.import_declaration, $.function_declaration, $.struct_declaration, $.enum_declaration, $.trait_declaration, $.impl_declaration),

    comment: (_) => token(seq('//', /.*/)),

    // 문장과 항목을 나누는 것: 쉼표 하나(뒤에 줄바꿈이 와도 된다) 또는 줄바꿈
    _separator: ($) => choice(seq(',', repeat($._newline)), repeat1($._newline)),

    // ---- 선언 ----

    import_declaration: ($) =>
      seq(
        'import',
        $._module_name,
        repeat(seq('.', $._module_name)),
        optional(seq('.', '{', repeat($._newline), field('names', $.import_list), '}')),
      ),
    _module_name: ($) => alias($.identifier, $.module_identifier),
    import_list: ($) => seq($.identifier, repeat(seq($._separator, $.identifier)), optional($._separator)),

    visibility: (_) => 'export',

    // 선언 앞의 @이름, @이름(인자, ...). 속성 뒤의 줄바꿈은 선언을 끝내지 않는다
    attribute: ($) =>
      seq('@', field('name', $.identifier), optional(seq('(', commaSep(choice($.identifier, $.string)), ')'))),
    _attributes: ($) => repeat1(seq($.attribute, repeat($._newline))),

    function_declaration: ($) =>
      seq(
        optional($._attributes),
        optional($.visibility),
        'fn',
        field('name', $.identifier),
        optional(field('type_parameters', $.type_parameters)),
        field('parameters', $.parameters),
        optional(seq('=>', field('return_type', $._type))),
        field('body', $.block),
      ),

    type_parameters: ($) => seq('<', commaSep1($.type_parameter), '>'),
    type_parameter: ($) =>
      seq(field('name', alias($.identifier, $.type_identifier)), optional(seq(':', $.trait_bounds))),
    trait_bounds: ($) => seq($._trait_ref, repeat(seq('+', $._trait_ref))),
    // 트레잇 이름과 타입 인자: Show, Source<T>
    _trait_ref: ($) => choice($._type_path, $.generic_type),

    parameters: ($) => seq('(', commaSep(choice($.self_parameter, $.parameter)), ')'),
    self_parameter: ($) => seq(optional($.mutable_specifier), $.self),
    parameter: ($) => seq(optional($.mutable_specifier), field('name', $.identifier), ':', field('type', $._type)),
    mutable_specifier: (_) => 'mut',

    // 뒤에 오는 impl { }은 이 선언의 impl 블록으로 읽는다
    struct_declaration: ($) =>
      prec.right(seq(
        optional($._attributes),
        optional($.visibility),
        'struct',
        field('name', alias($.identifier, $.type_identifier)),
        optional(field('type_parameters', $.type_parameters)),
        field('body', $.field_declaration_list),
        optional(field('methods', $.impl_block)),
      )),
    field_declaration_list: ($) =>
      seq('{', repeat($._newline), optional(seq($.field_declaration, repeat(seq($._separator, $.field_declaration)), optional($._separator))), '}'),
    field_declaration: ($) =>
      seq(
        optional($._attributes),
        optional($.visibility),
        field('name', alias($.identifier, $.field_identifier)),
        ':',
        field('type', $._type),
      ),

    enum_declaration: ($) =>
      prec.right(seq(
        optional($._attributes),
        optional($.visibility),
        'enum',
        field('name', alias($.identifier, $.type_identifier)),
        optional(field('type_parameters', $.type_parameters)),
        field('body', $.enum_variant_list),
        optional(field('methods', $.impl_block)),
      )),
    enum_variant_list: ($) =>
      seq('{', repeat($._newline), optional(seq($.enum_variant, repeat(seq($._separator, $.enum_variant)), optional($._separator))), '}'),
    enum_variant: ($) =>
      seq(
        optional($._attributes),
        field('name', alias($.identifier, $.type_identifier)),
        optional(seq('(', commaSep1($._type), ')')),
      ),

    impl_block: ($) => seq('impl', $.declaration_list),
    declaration_list: ($) => seq('{', repeat($._newline), repeat(seq($.function_declaration, repeat($._newline))), '}'),

    trait_declaration: ($) =>
      seq(
        optional($._attributes),
        optional($.visibility),
        'trait',
        field('name', alias($.identifier, $.type_identifier)),
        optional(field('type_parameters', $.type_parameters)),
        field('body', $.trait_body),
      ),
    trait_body: ($) => seq('{', repeat($._newline), repeat(seq($.function_signature, repeat($._newline))), '}'),
    function_signature: ($) =>
      seq(
        optional($._attributes),
        'fn',
        field('name', $.identifier),
        field('parameters', $.parameters),
        optional(seq('=>', field('return_type', $._type))),
      ),

    impl_declaration: ($) =>
      seq(
        optional($._attributes),
        'for',
        field('type', $._type),
        'impl',
        field('trait', $._trait_ref),
        field('body', $.declaration_list),
      ),

    // ---- 타입 ----

    // never_type(!)는 반환 타입에만 쓸 수 있지만, 컴파일러처럼 어느 타입 자리에서나 읽고 검사는 의미 분석에 맡긴다
    _type: ($) => choice($._type_path, $.generic_type, $.array_type, $.unit_type, $.never_type, $.function_type),
    _type_path: ($) => choice(alias($.identifier, $.type_identifier), $.scoped_type_identifier),
    scoped_type_identifier: ($) =>
      seq(field('module', alias($.identifier, $.module_identifier)), '.', field('name', alias($.identifier, $.type_identifier))),
    generic_type: ($) => seq(field('type', $._type_path), field('type_arguments', $.type_arguments)),
    // 트레잇 구현의 대상 타입에서는 타입 인자와 배열 원소에 제약을 쓴다: Box<T: Show>. 다른 자리의 제약은 컴파일러처럼
    // 의미 분석이 아니라 문법 에러지만, 여기서는 너그럽게 읽는다
    type_arguments: ($) => seq('<', commaSep1(choice($._type, $.bounded_type)), '>'),
    array_type: ($) => seq('[', field('element', choice($._type, $.bounded_type)), ']'),
    bounded_type: ($) => seq(field('type', $._type), ':', field('bounds', $.trait_bounds)),
    unit_type: (_) => seq('(', ')'),
    never_type: (_) => '!',
    // fn(int, mut [str]) => bool. 컴파일러처럼 매개변수 끝의 쉼표는 받지 않는다
    function_type: ($) =>
      seq('fn', field('parameters', $.function_type_parameters), optional(seq('=>', field('return_type', $._type)))),
    function_type_parameters: ($) => seq('(', optional(commaSep1(seq(optional($.mutable_specifier), $._type))), ')'),

    // ---- 문장 ----

    block: ($) =>
      seq('{', repeat($._newline), optional(seq($._statement, repeat(seq(repeat1($._newline), $._statement)), repeat($._newline))), '}'),

    _statement: ($) =>
      choice(
        $.let_statement,
        $.assignment_statement,
        $.return_statement,
        $.break_statement,
        $.continue_statement,
        $.while_statement,
        $.for_statement,
        $.expression_statement,
      ),

    let_statement: ($) =>
      seq('let', optional($.mutable_specifier), field('name', $.identifier), optional(seq(':', field('type', $._type))), '=', field('value', $._expression)),
    assignment_statement: ($) =>
      seq(field('left', $._expression), field('operator', choice('=', '+=', '-=', '*=', '/=', '%=')), field('right', $._expression)),
    return_statement: ($) => prec.right(seq('return', optional($._expression))),
    break_statement: (_) => 'break',
    continue_statement: (_) => 'continue',
    while_statement: ($) => seq('while', field('condition', $._cond_expression), field('body', $.block)),
    for_statement: ($) =>
      seq(
        'for',
        field('pattern', $.identifier),
        optional(seq(',', field('pattern', $.identifier))),
        'in',
        field('value', $._cond_expression),
        optional(seq('..', field('end', $._cond_expression))),
        field('body', $.block),
      ),
    expression_statement: ($) => $._expression,

    // ---- 식 ----

    ...expressionRules(false),
    ...expressionRules(true),

    _primary_expression: ($) =>
      choice(
        $.integer,
        $.float,
        $.string,
        $.boolean,
        $.identifier,
        $.self,
        $.unit_expression,
        $.parenthesized_expression,
        $.array_expression,
        $.block,
        $.if_expression,
        $.match_expression,
        $.anonymous_function,
      ),

    // fn(x, y: int) => int { ... }. 매개변수 타입은 생략할 수 있다
    anonymous_function: ($) =>
      seq(
        'fn',
        field('parameters', $.anonymous_parameters),
        optional(seq('=>', field('return_type', $._type))),
        field('body', $.block),
      ),
    anonymous_parameters: ($) => seq('(', commaSep($.anonymous_parameter), ')'),
    anonymous_parameter: ($) =>
      seq(optional($.mutable_specifier), field('name', $.identifier), optional(seq(':', field('type', $._type)))),

    parenthesized_expression: ($) => seq('(', $._expression, ')'),
    unit_expression: (_) => seq('(', ')'),

    array_expression: ($) =>
      seq('[', optional(choice(seq(commaSep1($._expression), optional(',')), seq(field('value', $._expression), ';', field('length', $._expression)))), ']'),

    arguments: ($) => seq('(', commaSep($.argument), ')'),
    argument: ($) => seq(optional($.mutable_specifier), $._expression),

    struct_expression: ($) => seq(field('name', $._type_path), field('body', $.field_initializer_list)),
    field_initializer_list: ($) =>
      seq('{', repeat($._newline), optional(seq($.field_initializer, repeat(seq($._separator, $.field_initializer)), optional($._separator))), '}'),
    field_initializer: ($) =>
      seq(field('field', alias($.identifier, $.field_identifier)), optional(seq(':', field('value', $._expression)))),

    if_expression: ($) =>
      prec.right(seq('if', field('condition', $._cond_expression), field('consequence', $.block), optional(field('alternative', $.else_clause)))),
    else_clause: ($) => seq('else', choice($.block, $.if_expression)),

    match_expression: ($) => seq('match', field('value', $._cond_expression), field('body', $.match_block)),
    match_block: ($) =>
      seq('{', repeat($._newline), optional(seq($.match_arm, repeat(seq($._separator, $.match_arm)), optional($._separator))), '}'),
    match_arm: ($) =>
      seq(field('pattern', $.match_pattern), optional(seq('if', field('guard', $._expression))), '=>', field('value', $._expression)),
    match_pattern: ($) => seq($._pattern, repeat(seq('|', $._pattern))),

    // ---- 패턴 ----

    _pattern: ($) =>
      choice($.wildcard_pattern, $.integer, $.negative_literal, $.string, $.boolean, $.unit_pattern, $.identifier, $.variant_pattern),
    wildcard_pattern: (_) => '_',
    negative_literal: ($) => seq('-', $.integer),
    unit_pattern: (_) => seq('(', ')'),
    variant_pattern: ($) =>
      choice(
        seq(field('path', $.pattern_path), optional($.pattern_arguments)),
        seq(field('path', alias($.identifier, $.type_identifier)), $.pattern_arguments),
      ),
    pattern_path: ($) => seq(alias($.identifier, $.type_identifier), repeat1(seq('.', alias($.identifier, $.type_identifier)))),
    pattern_arguments: ($) => seq('(', commaSep1($.match_pattern), ')'),

    // ---- 낱말 ----

    identifier: (_) => /[A-Za-z_][A-Za-z0-9_]*/,
    self: (_) => 'self',
    boolean: (_) => choice('true', 'false'),
    integer: (_) => /[0-9]+/,
    float: (_) => /[0-9]+\.[0-9]+/,
    string: ($) =>
      seq('"', repeat(choice($.string_content, $.escape_sequence, $.interpolation)), token.immediate('"')),
    // { }는 보간이므로 문자열 내용에서 뺀다. 짝 없는 }는 컴파일러처럼 에러가 된다
    string_content: (_) => token.immediate(prec(1, /[^"\\\n{}]+/)),
    interpolation: ($) => seq(token.immediate('{'), $._expression, '}'),
    escape_sequence: (_) => token.immediate(seq('\\', /./)),
  },
});
