/*
 * LLVM 백엔드가 부르는 런타임 함수 (docs/internals/llvm.md#런타임-호출).
 * qy_str, qy_arr, qy_loc를 값으로 주고받는 C 호출 규약은 플랫폼마다 달라서, 여기서는 모두 포인터로 받고
 * 결과는 out에 쓴다. bool은 int64_t로 돌려준다.
 */
#include <stdio.h>
#include <stdlib.h>

#include "qy_runtime.h"

_Noreturn void qyl_panic(const qy_loc *loc, const char *msg) { qy_panic(*loc, msg); }
_Noreturn void qyl_panic_str(const qy_loc *loc, const qy_str *msg) { qy_panic_str(*loc, *msg); }
void qyl_print_str(const qy_str *s) { qy_print_str(*s); }
void qyl_eprint_str(const qy_str *s) { qy_eprint_str(*s); }
/* 범위(0..255)는 std/env.qy의 exit가 검사한다. exit는 표준 출력의 버퍼도 비운다 */
_Noreturn void qyl_exit(int64_t code) { exit((int)code); }

_Noreturn void qyl_panic_index(const qy_loc *loc, int64_t i, int64_t len) {
    char msg[128];
    snprintf(msg, sizeof msg, "index out of bounds (index %lld, length %lld)", (long long)i, (long long)len);
    qy_panic(*loc, msg);
}
/* s.slice(a, b)의 범위 검사와 UTF-8 글자 경계 검사는 LLVM IR로 만들고, 실패했을 때만 부른다 */
_Noreturn void qyl_panic_slice_range(const qy_loc *loc, int64_t a, int64_t b, int64_t len) {
    char msg[128];
    snprintf(msg, sizeof msg, "invalid slice range (%lld..%lld, length %lld)", (long long)a, (long long)b,
             (long long)len);
    qy_panic(*loc, msg);
}
_Noreturn void qyl_panic_slice_utf8(const qy_loc *loc, int64_t a, int64_t b) {
    char msg[128];
    snprintf(msg, sizeof msg, "slice splits a UTF-8 character (%lld..%lld)", (long long)a, (long long)b);
    qy_panic(*loc, msg);
}
void *qyl_arr_pop(qy_arr *a, int64_t size, const qy_loc *loc) { return qy_arr_pop(a, size, *loc); }
void qyl_arr_from(qy_arr *out, int64_t n, int64_t size, const void *elems) { *out = qy_arr_from(n, size, elems); }
void qyl_arr_fill(qy_arr *out, int64_t n, int64_t size, const void *elem, const qy_loc *loc) {
    *out = qy_arr_fill(n, size, elem, *loc);
}
void qyl_arr_copy(qy_arr *out, const qy_arr *a, int64_t size) { *out = qy_arr_copy(*a, size); }

void qyl_str_concat(qy_str *out, const qy_str *a, const qy_str *b) { *out = qy_str_concat(*a, *b); }
void qyl_str_join(qy_str *out, const qy_arr *parts, const qy_str *sep) { *out = qy_str_join(*parts, *sep); }
void qyl_str_split(qy_arr *out, const qy_str *s, const qy_str *sep, const qy_loc *loc) {
    *out = qy_str_split(*s, *sep, *loc);
}
void qyl_str_split_ws(qy_arr *out, const qy_str *s) { *out = qy_str_split_ws(*s); }
void qyl_str_lines(qy_arr *out, const qy_str *s) { *out = qy_str_lines(*s); }
void qyl_str_trim(qy_str *out, const qy_str *s) { *out = qy_str_trim(*s); }
int64_t qyl_str_contains(const qy_str *s, const qy_str *part) { return qy_str_contains(*s, *part); }
int64_t qyl_str_starts_with(const qy_str *s, const qy_str *prefix) { return qy_str_starts_with(*s, *prefix); }
void qyl_int_to_str(qy_str *out, int64_t v) { *out = qy_int_to_str(v); }
void qyl_u64_to_str(qy_str *out, uint64_t v) { *out = qy_u64_to_str(v); }
void qyl_float_to_str(qy_str *out, double v, int64_t is_f32) { *out = qy_float_to_str(v, is_f32 != 0); }
void qyl_bool_to_str(qy_str *out, int64_t v) { *out = qy_bool_to_str(v != 0); }
int64_t qyl_str_parse_ok(const qy_str *s, int64_t bits, int64_t is_signed) {
    return qy_str_parse_ok(*s, bits, is_signed != 0);
}
int64_t qyl_str_parse_value(const qy_str *s) { return qy_str_parse_value(*s); }
int64_t qyl_str_parse_float_ok(const qy_str *s) { return qy_str_parse_float_ok(*s); }
double qyl_str_parse_float(const qy_str *s, int64_t is_f32) { return qy_str_parse_float(*s, is_f32 != 0); }
int64_t qyl_hash_str(const qy_str *s) { return qy_hash_str(*s); }

void qyl_args(qy_arr *out) { *out = qy_args(); }
void qyl_read_file(qy_str *out, const qy_str *path) { *out = qy_read_file(*path); }
void qyl_write_file(const qy_str *path, const qy_str *text) { qy_write_file(*path, *text); }
void qyl_read_stdin(qy_str *out) { *out = qy_read_stdin(); }
void qyl_read_line(qy_str *out) { *out = qy_read_line(); }
int64_t qyl_stdin_eof(void) { return qy_stdin_eof(); }
void qyl_io_error(qy_str *out) { *out = qy_io_error(); }
