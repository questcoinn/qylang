/* qylang 런타임. LLVM이 만든 코드는 qy_runtime_llvm.c의 감싸는 함수를 거쳐 부른다 (docs/internals/llvm.md#런타임-호출) */
#ifndef QY_RUNTIME_H
#define QY_RUNTIME_H

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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

/* 표준 라이브러리 함수(unwrap 등)를 부른 위치. 표준 라이브러리 안의 panic은 이 위치를 보여 준다. */
extern qy_loc qy_caller;

/* 호출 경로의 한 프레임. -g로 빌드한 사용자 함수가 들어올 때 fn을 쓰고, 다른 함수를 부르기 전에 at을 쓴다.
 * 깊이가 칸 수를 넘으면 마지막 칸에 겹쳐 쓴다 (docs/internals/runtime.md#패닉) */
typedef struct {
    const char *fn;
    const qy_loc *at;
} qy_frame;

#define QY_TRACE_CAP 65536
extern qy_frame qy_trace[QY_TRACE_CAP];
extern int64_t qy_trace_depth; /* 쌓인 프레임 수 */

/* std.io의 print: 문자열을 출력하고 줄을 바꾼다 */
void qy_print_str(qy_str value);
void qy_eprint_str(qy_str value);

/* 생성된 코드의 진입점. 런타임의 main()이 GC를 초기화한 뒤 부른다 */
void qy_main(void);

/* ---- 배열 ---- */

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


#endif /* QY_RUNTIME_H */
