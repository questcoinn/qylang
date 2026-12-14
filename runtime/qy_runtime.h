/* qylang 런타임. qylang이 생성한 C 코드는 이 헤더만 include 한다. */
#ifndef QY_RUNTIME_H
#define QY_RUNTIME_H

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 생성된 코드가 쓰지 않을 수도 있는 선언에 붙여 C 컴파일러 경고를 끈다. */
#define QY_UNUSED __attribute__((unused))

/* qylang str: 불변 UTF-8 바이트열. 널 문자로 끝나지 않을 수 있으므로 길이를 함께 가진다. */
typedef struct {
    const char *ptr;
    int64_t len;
} qy_str;

/* qylang 배열 [T]. {0}은 빈 배열이다 (docs/internals/runtime.md#값-표현) */
typedef struct {
    void *data;
    int64_t len;
    int64_t cap;
} qy_arr;

/* 패닉 메시지에 쓸 qylang 소스 위치 */
typedef struct {
    const char *file;
    int32_t line;
    int32_t col;
} qy_loc;

/* 메시지와 위치를 표준 에러에 출력하고 종료 코드 101로 끝낸다 */
_Noreturn void qy_panic(qy_loc loc, const char *msg);

/* qylang의 panic("...") */
_Noreturn void qy_panic_str(qy_loc loc, qy_str msg);

/* prelude 함수(unwrap 등)를 부른 위치. prelude 안의 panic은 이 위치를 보여 준다. */
extern qy_loc qy_caller;

/* std.io의 print: 문자열을 출력하고 줄을 바꾼다 */
void qy_print_str(qy_str value);

/* 생성된 코드의 진입점. 런타임의 main()이 GC를 초기화한 뒤 부른다 */
void qy_main(void);

/* ---- 배열 ---- */

/* i번째 원소의 주소. 범위를 벗어나면 패닉한다 */
void *qy_arr_at(qy_arr *a, int64_t i, int64_t size, qy_loc loc);
/* 끝에 자리를 하나 늘리고 그 주소를 돌려준다. 호출한 쪽이 값을 쓴다 */
void *qy_arr_push(qy_arr *a, int64_t size);
/* 마지막 원소를 빼고 그 주소를 돌려준다(다음 push 전까지 유효). 비어 있으면 패닉한다 */
void *qy_arr_pop(qy_arr *a, int64_t size, qy_loc loc);
/* 원소 n개를 elems에서 복사해 새 배열을 만든다 */
qy_arr qy_arr_from(int64_t n, int64_t size, const void *elems);
/* elem을 n개 채운 새 배열. n이 음수면 패닉한다 */
qy_arr qy_arr_fill(int64_t n, int64_t size, const void *elem, qy_loc loc);
/* 내용을 새 버퍼로 복사한다(원소 안의 배열은 그대로 공유. 깊은 복사는 생성된 코드가 한다) */
qy_arr qy_arr_copy(qy_arr a, int64_t size);

/* ---- 문자열 ---- */

qy_str qy_str_concat(qy_str a, qy_str b);
/* [str]의 조각 사이에 sep을 넣어 잇는다. 길이를 먼저 더해 한 번만 할당한다 ([str].join, 문자열 보간) */
qy_str qy_str_join(qy_arr parts, qy_str sep);
bool qy_str_eq(qy_str a, qy_str b);
int64_t qy_str_byte_at(qy_str s, int64_t i, qy_loc loc);
/* 바이트 [a, b) 부분 문자열. 범위를 벗어나거나 UTF-8 글자 중간을 자르면 패닉한다 */
qy_str qy_str_slice(qy_str s, int64_t a, int64_t b, qy_loc loc);
qy_arr qy_str_split(qy_str s, qy_str sep, qy_loc loc);
qy_arr qy_str_split_ws(qy_str s);
qy_arr qy_str_lines(qy_str s);
qy_str qy_str_trim(qy_str s);
bool qy_str_contains(qy_str s, qy_str part);
bool qy_str_starts_with(qy_str s, qy_str prefix);
qy_str qy_int_to_str(int64_t v);
qy_str qy_u64_to_str(uint64_t v);
/* 실수를 다시 읽으면 같은 값이 되는 가장 짧은 표기로. 정수 값이어도 ".0"을 붙인다. is_f32면 f32 기준 */
qy_str qy_float_to_str(double v, bool is_f32);
/* 실수 → 정수. 0 쪽으로 버리고, 범위를 넘으면 끝값, NaN은 0 */
int64_t qy_f2i(double v, int64_t min, int64_t max);
uint64_t qy_f2u(double v, uint64_t max);
qy_str qy_bool_to_str(bool v);

/* 정수로 읽을 수 있는가 (앞뒤 공백 없이 [+-]숫자). bits 비트 정수 타입의 범위 안이어야 한다 */
bool qy_str_parse_ok(qy_str s, int64_t bits, bool is_signed);
/* qy_str_parse_ok가 참일 때 읽은 값 (2의 보수 비트) */
int64_t qy_str_parse_value(qy_str s);
/* 실수로 읽을 수 있는가, 읽은 값 (to_f64, to_f32) */
bool qy_str_parse_float_ok(qy_str s);
double qy_str_parse_float(qy_str s, bool is_f32);

/* Hash 트레잇 */
int64_t qy_hash_int(int64_t v);
int64_t qy_hash_str(qy_str s);

/* GC 힙에 size 바이트를 0으로 채워 할당한다 (열거형 변형 값) */
void *qy_alloc(int64_t size);

/* ---- 입출력. 표준 라이브러리만 부른다. 실패하면 qy_io_error()가 마지막 에러를 돌려주고 지운다 ---- */
qy_arr qy_args(void);
qy_str qy_read_file(qy_str path);
void qy_write_file(qy_str path, qy_str text);
qy_str qy_read_stdin(void);
/* 한 줄을 읽는다(줄 끝 '\n', '\r\n' 제외). 읽을 줄이 없으면 qy_stdin_eof()가 참이 된다 */
qy_str qy_read_line(void);
bool qy_stdin_eof(void);
qy_str qy_io_error(void);

/* 정수 연산. 부호 없는 정수로 계산해 오버플로를 감싼다 (docs/internals/runtime.md#정수-연산) */
static inline int64_t qy_add(int64_t a, int64_t b) { return (int64_t)((uint64_t)a + (uint64_t)b); }
static inline int64_t qy_sub(int64_t a, int64_t b) { return (int64_t)((uint64_t)a - (uint64_t)b); }
static inline int64_t qy_mul(int64_t a, int64_t b) { return (int64_t)((uint64_t)a * (uint64_t)b); }
static inline int64_t qy_neg(int64_t a) { return (int64_t)(0 - (uint64_t)a); }

/* 부호 없는 정수 나눗셈·나머지. 0으로 나누면 패닉한다 */
static inline uint64_t qy_divu(uint64_t a, uint64_t b, qy_loc loc) {
    if (b == 0) qy_panic(loc, "division by zero");
    return a / b;
}
static inline uint64_t qy_modu(uint64_t a, uint64_t b, qy_loc loc) {
    if (b == 0) qy_panic(loc, "remainder by zero");
    return a % b;
}

/* 나눗셈은 0 쪽으로 버린다(C와 같음). 0으로 나누면 패닉한다. */
static inline int64_t qy_div(int64_t a, int64_t b, qy_loc loc) {
    if (b == 0) qy_panic(loc, "division by zero");
    if (b == -1) return qy_neg(a); /* INT64_MIN / -1 오버플로 방지 */
    return a / b;
}

/* 나머지의 부호는 왼쪽 피연산자를 따른다(C와 같음). */
static inline int64_t qy_mod(int64_t a, int64_t b, qy_loc loc) {
    if (b == 0) qy_panic(loc, "remainder by zero");
    if (b == -1) return 0; /* INT64_MIN % -1 오버플로 방지 */
    return a % b;
}

/* 오버플로를 검사하는 정수 연산 (-g 빌드). 결과가 타입 범위를 넘으면 패닉한다.
   qy_add_i8 같은 함수를 타입마다 만든다. NAME은 메시지에 보일 qylang 타입 이름이다 */
#define QY_CHECKED_OPS(T, SUFFIX, NAME)                                                                   \
    static inline T qy_add_##SUFFIX(T a, T b, qy_loc loc) {                                              \
        T r;                                                                                             \
        if (__builtin_add_overflow(a, b, &r)) qy_panic(loc, "addition overflowed " NAME); \
        return r;                                                                                        \
    }                                                                                                    \
    static inline T qy_sub_##SUFFIX(T a, T b, qy_loc loc) {                                              \
        T r;                                                                                             \
        if (__builtin_sub_overflow(a, b, &r)) qy_panic(loc, "subtraction overflowed " NAME); \
        return r;                                                                                        \
    }                                                                                                    \
    static inline T qy_mul_##SUFFIX(T a, T b, qy_loc loc) {                                              \
        T r;                                                                                             \
        if (__builtin_mul_overflow(a, b, &r)) qy_panic(loc, "multiplication overflowed " NAME); \
        return r;                                                                                        \
    }
/* 부호 있는 정수만: 부호 바꾸기와 나눗셈 (최솟값 / -1) */
#define QY_CHECKED_SIGNED_OPS(T, SUFFIX, NAME)                                                             \
    static inline T qy_neg_##SUFFIX(T a, qy_loc loc) {                                                     \
        T r;                                                                                               \
        if (__builtin_sub_overflow((T)0, a, &r)) qy_panic(loc, "negation overflowed " NAME); \
        return r;                                                                                          \
    }                                                                                                      \
    static inline T qy_div_##SUFFIX(T a, T b, qy_loc loc) {                                                \
        if (b == 0) qy_panic(loc, "division by zero");                                                   \
        T r;                                                                                               \
        if (b == -1 && __builtin_sub_overflow((T)0, a, &r)) qy_panic(loc, "division overflowed " NAME); \
        return b == -1 ? r : (T)(a / b);                                                                   \
    }
QY_CHECKED_OPS(int8_t, i8, "i8")
QY_CHECKED_OPS(int16_t, i16, "i16")
QY_CHECKED_OPS(int32_t, i32, "i32")
QY_CHECKED_OPS(int64_t, i64, "int")
QY_CHECKED_OPS(uint8_t, u8, "u8")
QY_CHECKED_OPS(uint16_t, u16, "u16")
QY_CHECKED_OPS(uint32_t, u32, "u32")
QY_CHECKED_OPS(uint64_t, u64, "u64")
QY_CHECKED_SIGNED_OPS(int8_t, i8, "i8")
QY_CHECKED_SIGNED_OPS(int16_t, i16, "i16")
QY_CHECKED_SIGNED_OPS(int32_t, i32, "i32")
QY_CHECKED_SIGNED_OPS(int64_t, i64, "int")

#endif /* QY_RUNTIME_H */
