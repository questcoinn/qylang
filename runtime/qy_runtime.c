#include "qy_runtime.h"

#include <errno.h>
#include <gc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <locale.h>
#include <windows.h>
#include <shellapi.h>
#endif

static int qy_argc;
static char **qy_argv;

/* ---- 호출 경로 (-g 빌드, docs/internals/runtime.md#패닉) ---- */

qy_frame qy_trace[QY_TRACE_CAP];
int64_t qy_trace_depth;

#define QY_TRACE_INNER 20 /* 패닉한 쪽에서 보여 줄 프레임 수 */
#define QY_TRACE_OUTER 5  /* main 쪽에서 보여 줄 프레임 수 */

static void qy_print_frame(int64_t i, qy_loc panic_loc) {
    /* 마지막 칸은 그보다 깊은 프레임들이 함께 덮어쓴다 */
    if (i >= QY_TRACE_CAP - 1) {
        fprintf(stderr, "  at <frame not recorded>\n");
        return;
    }
    /* 가장 안쪽 프레임의 위치는 패닉한 곳이다. 나머지는 그 프레임이 안쪽 함수를 부른 곳이다 */
    const qy_loc *at = i == qy_trace_depth - 1 ? &panic_loc : qy_trace[i].at;
    if (at) {
        fprintf(stderr, "  at %s (%s:%d:%d)\n", qy_trace[i].fn, at->file, (int)at->line, (int)at->col);
    } else {
        fprintf(stderr, "  at %s\n", qy_trace[i].fn);
    }
}

/* -g가 아닌 빌드는 프레임을 쌓지 않아 깊이가 0이고, 아무것도 출력하지 않는다 */
static void qy_print_trace(qy_loc panic_loc) {
    int64_t n = qy_trace_depth;
    if (n <= QY_TRACE_INNER + QY_TRACE_OUTER) {
        for (int64_t i = n - 1; i >= 0; i--) qy_print_frame(i, panic_loc);
        return;
    }
    for (int64_t i = n - 1; i >= n - QY_TRACE_INNER; i--) qy_print_frame(i, panic_loc);
    fprintf(stderr, "  ... %lld frames omitted\n", (long long)(n - QY_TRACE_INNER - QY_TRACE_OUTER));
    for (int64_t i = QY_TRACE_OUTER - 1; i >= 0; i--) qy_print_frame(i, panic_loc);
}

void qy_panic(qy_loc loc, const char *msg) {
    fflush(stdout); /* 패닉 전에 출력한 내용이 먼저 보이도록 */
    fprintf(stderr, "panic: %s (%s:%d:%d)\n", msg, loc.file, (int)loc.line, (int)loc.col);
    qy_print_trace(loc);
    exit(101);
}

qy_loc qy_caller;

void qy_panic_str(qy_loc loc, qy_str msg) {
    fflush(stdout);
    fprintf(stderr, "panic: %.*s (%s:%d:%d)\n", (int)msg.len, msg.ptr, loc.file, (int)loc.line, (int)loc.col);
    qy_print_trace(loc);
    exit(101);
}

/* printf 형식으로 메시지를 만들어 패닉한다 */
static _Noreturn void qy_panicf(qy_loc loc, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void qy_panicf(qy_loc loc, const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    qy_panic(loc, buf);
}



void qy_print_str(qy_str value) {
    fwrite(value.ptr, 1, (size_t)value.len, stdout);
    putchar('\n');
}

void qy_eprint_str(qy_str value) {
    fflush(stdout); /* 앞서 출력한 내용이 먼저 보이도록. 표준 출력은 버퍼를 쓰고 표준 에러는 쓰지 않는다 */
    fwrite(value.ptr, 1, (size_t)value.len, stderr);
    fputc('\n', stderr);
}

/* ---- 배열 ---- */

static void qy_arr_reserve(qy_arr *a, int64_t need, int64_t size) {
    if (need <= a->cap) return;
    int64_t cap = a->cap < 4 ? 4 : a->cap * 2;
    if (cap < need) cap = need;
    void *data = GC_MALLOC((size_t)(cap * size));
    if (a->len > 0) memcpy(data, a->data, (size_t)(a->len * size));
    a->data = data;
    a->cap = cap;
}

void *qy_arr_push(qy_arr *a, int64_t size) {
    qy_arr_reserve(a, a->len + 1, size);
    return (char *)a->data + (a->len++) * size;
}

void *qy_arr_pop(qy_arr *a, int64_t size, qy_loc loc) {
    if (a->len == 0) qy_panic(loc, "pop from an empty array");
    return (char *)a->data + (--a->len) * size;
}

qy_arr qy_arr_from(int64_t n, int64_t size, const void *elems) {
    qy_arr a = {0};
    qy_arr_reserve(&a, n, size);
    memcpy(a.data, elems, (size_t)(n * size));
    a.len = n;
    return a;
}

qy_arr qy_arr_fill(int64_t n, int64_t size, const void *elem, qy_loc loc) {
    if (n < 0) qy_panicf(loc, "negative array size (%lld)", (long long)n);
    qy_arr a = {0};
    if (n == 0) return a;
    qy_arr_reserve(&a, n, size);
    a.len = n;
    // GC_MALLOC은 0으로 채운 메모리를 준다. 원소의 바이트가 모두 0이면([false; n], [0; n]) 쓸 것이 없다
    const unsigned char *bytes = elem;
    int64_t k = 0;
    while (k < size && bytes[k] == 0) k++;
    if (k == size) return a;
    if (size == 1) {
        memset(a.data, bytes[0], (size_t)n);
        return a;
    }
    // 원소 하나를 쓰고, 채운 부분을 두 배씩 늘려 가며 복사한다. 원소마다 memcpy를 부르면 n번 호출한다
    char *data = a.data;
    int64_t total = n * size;
    int64_t filled = size;
    memcpy(data, elem, (size_t)size);
    while (filled < total) {
        int64_t chunk = filled < total - filled ? filled : total - filled;
        memcpy(data + filled, data, (size_t)chunk);
        filled += chunk;
    }
    return a;
}

qy_arr qy_arr_copy(qy_arr a, int64_t size) {
    qy_arr r = {0};
    if (a.len == 0) return r;
    qy_arr_reserve(&r, a.len, size);
    memcpy(r.data, a.data, (size_t)(a.len * size));
    r.len = a.len;
    return r;
}

/* ---- 문자열 ---- */

/* 문자열 바이트는 포인터를 담지 않으므로 GC가 내용을 훑지 않게 ATOMIC으로 할당한다 */
static char *qy_alloc_bytes(int64_t n) { return GC_MALLOC_ATOMIC((size_t)(n > 0 ? n : 1)); }

/* 이어 붙이기로 만든 최근 버퍼 표 (docs/internals/runtime.md#문자열-이어-붙이기).
 * data부터 used까지는 문자열로 내주었고, used부터 end까지는 아무도 보지 않는 빈자리다.
 * a + b에서 a가 used에서 끝나면 b를 빈자리에 써서 복사 없이 늘린다. 문자열은 불변이라, 같은 버퍼를
 * 가리키는 이전 값은 자기 길이까지만 읽고 뒤에 쓴 바이트를 보지 않는다.
 * 표는 전역 변수라 GC가 루트로 훑는다. 그래서 표에 있는 버퍼는 회수되어 다른 값에 다시 쓰이지 않는다 */
typedef struct {
    char *data;
    char *used;
    char *end;
    int64_t appends;  /* 이 버퍼에 이어 붙인 횟수. 두 번째부터 여유를 두고 키운다 */
    uint64_t stamp;   /* 마지막으로 쓴 때. 표가 차면 가장 오래 쓰지 않은 칸을 바꾼다 */
} qy_append_buf;

enum { QY_APPEND_BUFS = 8 };
static qy_append_buf qy_append_bufs[QY_APPEND_BUFS];
static uint64_t qy_append_clock;

/* a와 b를 이은 n바이트를 cap바이트 새 버퍼에 쓰고 표의 칸 e를 그 버퍼로 바꾼다 */
static qy_str qy_append_new(qy_append_buf *e, qy_str a, qy_str b, int64_t cap, int64_t appends) {
    int64_t n = a.len + b.len;
    char *buf = qy_alloc_bytes(cap);
    memcpy(buf, a.ptr, (size_t)a.len);
    memcpy(buf + a.len, b.ptr, (size_t)b.len);
    /* GC는 크기를 할당 단위(16바이트 등)로 올려 잡으므로, 올려 잡은 자리도 빈자리로 쓴다. 마지막 1바이트는
     * 남긴다. GC가 객체 끝 바로 다음을 가리키는 포인터도 이 객체로 보도록 한 바이트를 더 잡기 때문이다 */
    int64_t real = (int64_t)GC_size(buf) - 1;
    if (real > cap) cap = real;
    *e = (qy_append_buf){buf, buf + n, buf + cap, appends, ++qy_append_clock};
    return (qy_str){buf, n};
}

qy_str qy_str_concat(qy_str a, qy_str b) {
    if (a.len == 0) return b;
    if (b.len == 0) return a;
    const char *a_end = a.ptr + a.len;
    qy_append_buf *oldest = &qy_append_bufs[0];
    for (int i = 0; i < QY_APPEND_BUFS; i++) {
        qy_append_buf *e = &qy_append_bufs[i];
        if (e->data == NULL || e->used != a_end) {
            if (e->stamp < oldest->stamp) oldest = e;
            continue;
        }
        /* a의 마지막 바이트가 이 버퍼 안에 있으므로 a 전체가 이 버퍼 안에 있다 */
        if (b.len <= e->end - e->used) {
            memcpy(e->used, b.ptr, (size_t)b.len);
            e->used += b.len;
            e->appends++;
            e->stamp = ++qy_append_clock;
            return (qy_str){a.ptr, a.len + b.len};
        }
        /* 자리가 모자라다. 처음 이어 붙일 때는 딱 맞게 옮기고(a + b + c 같은 한 번짜리 식이 메모리를
         * 두 배로 쓰지 않게), 두 번째부터는 두 배로 키워 옮긴다(반복해서 쌓는 문자열) */
        int64_t n = a.len + b.len;
        return qy_append_new(e, a, b, e->appends == 0 ? n : n * 2, e->appends + 1);
    }
    return qy_append_new(oldest, a, b, a.len + b.len, 0);
}

qy_str qy_str_join(qy_arr parts, qy_str sep) {
    const qy_str *p = parts.data;
    if (parts.len == 0) return (qy_str){"", 0};
    if (parts.len == 1) return p[0];  /* 문자열은 불변이라 공유해도 된다 */
    int64_t len = sep.len * (parts.len - 1);
    for (int64_t i = 0; i < parts.len; ++i) len += p[i].len;
    char *buf = qy_alloc_bytes(len);
    int64_t at = 0;
    for (int64_t i = 0; i < parts.len; ++i) {
        if (i > 0 && sep.len > 0) {
            memcpy(buf + at, sep.ptr, (size_t)sep.len);
            at += sep.len;
        }
        if (p[i].len > 0) memcpy(buf + at, p[i].ptr, (size_t)p[i].len);
        at += p[i].len;
    }
    return (qy_str){buf, len};
}

static void qy_push_str(qy_arr *a, qy_str s) { *(qy_str *)qy_arr_push(a, sizeof(qy_str)) = s; }

qy_arr qy_str_split(qy_str s, qy_str sep, qy_loc loc) {
    if (sep.len == 0) qy_panic(loc, "split separator is an empty string");
    qy_arr out = {0};
    int64_t start = 0;
    for (int64_t i = 0; i + sep.len <= s.len;) {
        if (memcmp(s.ptr + i, sep.ptr, (size_t)sep.len) == 0) {
            qy_push_str(&out, (qy_str){s.ptr + start, i - start});
            i += sep.len;
            start = i;
        } else {
            i++;
        }
    }
    qy_push_str(&out, (qy_str){s.ptr + start, s.len - start});
    return out;
}

static bool qy_is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f'; }

qy_arr qy_str_split_ws(qy_str s) {
    qy_arr out = {0};
    int64_t i = 0;
    while (i < s.len) {
        while (i < s.len && qy_is_space(s.ptr[i])) i++;
        int64_t start = i;
        while (i < s.len && !qy_is_space(s.ptr[i])) i++;
        if (i > start) qy_push_str(&out, (qy_str){s.ptr + start, i - start});
    }
    return out;
}

/* 줄로 나눈다. 줄 끝의 \r\n도 처리하고, 마지막 줄바꿈 뒤의 빈 줄은 넣지 않는다 */
qy_arr qy_str_lines(qy_str s) {
    qy_arr out = {0};
    int64_t start = 0;
    for (int64_t i = 0; i <= s.len; i++) {
        if (i == s.len && start == s.len) break;
        if (i == s.len || s.ptr[i] == '\n') {
            int64_t end = i;
            if (end > start && s.ptr[end - 1] == '\r') end--;
            qy_push_str(&out, (qy_str){s.ptr + start, end - start});
            start = i + 1;
        }
    }
    return out;
}

qy_str qy_str_trim(qy_str s) {
    int64_t a = 0, b = s.len;
    while (a < b && qy_is_space(s.ptr[a])) a++;
    while (b > a && qy_is_space(s.ptr[b - 1])) b--;
    return (qy_str){s.ptr + a, b - a};
}

bool qy_str_contains(qy_str s, qy_str part) {
    if (part.len == 0) return true;
    for (int64_t i = 0; i + part.len <= s.len; i++) {
        if (memcmp(s.ptr + i, part.ptr, (size_t)part.len) == 0) return true;
    }
    return false;
}

bool qy_str_starts_with(qy_str s, qy_str prefix) {
    return prefix.len <= s.len && (prefix.len == 0 || memcmp(s.ptr, prefix.ptr, (size_t)prefix.len) == 0);
}

qy_str qy_int_to_str(int64_t v) {
    char tmp[32];
    int n = snprintf(tmp, sizeof tmp, "%lld", (long long)v);
    char *buf = qy_alloc_bytes(n);
    memcpy(buf, tmp, (size_t)n);
    return (qy_str){buf, n};
}

qy_str qy_u64_to_str(uint64_t v) {
    char tmp[32];
    int n = snprintf(tmp, sizeof tmp, "%llu", (unsigned long long)v);
    char *buf = qy_alloc_bytes(n);
    memcpy(buf, tmp, (size_t)n);
    return (qy_str){buf, n};
}

qy_str qy_float_to_str(double v, bool is_f32) {
    char tmp[64];
    if (isnan(v)) return (qy_str){"NaN", 3};
    if (isinf(v)) return v > 0 ? (qy_str){"inf", 3} : (qy_str){"-inf", 4};
    /* 다시 읽어 같은 값이 되는 가장 짧은 유효 숫자 개수를 찾는다 */
    int digits = 1;
    for (; digits < 17; digits++) {
        snprintf(tmp, sizeof tmp, "%.*e", digits - 1, v);
        if (is_f32 ? strtof(tmp, NULL) == (float)v : strtod(tmp, NULL) == v) break;
    }
    snprintf(tmp, sizeof tmp, "%.*e", digits - 1, v);
    int exp10 = atoi(strchr(tmp, 'e') + 1);
    /* 1e-5 이상 1e16 미만은 소수점 표기, 그 밖은 지수 표기 (1e+20) */
    if (exp10 >= -5 && exp10 < 16) {
        int frac = digits - 1 - exp10;
        snprintf(tmp, sizeof tmp, "%.*f", frac > 0 ? frac : 0, v);
    }
    size_t n = strlen(tmp);
    if (!strpbrk(tmp, ".e")) {
        tmp[n++] = '.';
        tmp[n++] = '0';
        tmp[n] = 0;
    }
    char *buf = qy_alloc_bytes((int64_t)n);
    memcpy(buf, tmp, n);
    return (qy_str){buf, (int64_t)n};
}

qy_str qy_bool_to_str(bool v) { return v ? (qy_str){"true", 4} : (qy_str){"false", 5}; }

/* ---- 입출력 ---- */

qy_arr qy_args(void) {
    qy_arr out = {0};
    for (int i = 0; i < qy_argc; i++) qy_push_str(&out, (qy_str){qy_argv[i], (int64_t)strlen(qy_argv[i])});
    return out;
}

/* fopen에 넘길 수 있게 널 문자로 끝나는 복사본을 만든다 */
static char *qy_cstr(qy_str s) {
    char *buf = qy_alloc_bytes(s.len + 1);
    memcpy(buf, s.ptr, (size_t)s.len);
    buf[s.len] = '\0';
    return buf;
}

/* 파일 끝까지 읽는다. 실패하면 false */
static bool qy_read_all(FILE *f, qy_str *out) {
    int64_t cap = 4096, len = 0;
    char *buf = qy_alloc_bytes(cap);
    for (;;) {
        size_t n = fread(buf + len, 1, (size_t)(cap - len), f);
        len += (int64_t)n;
        if (len < cap) break;
        char *bigger = qy_alloc_bytes(cap * 2);
        memcpy(bigger, buf, (size_t)len);
        buf = bigger;
        cap *= 2;
    }
    if (ferror(f)) return false;
    *out = (qy_str){buf, len};
    return true;
}

static qy_str qy_last_error = {"", 0};
static bool qy_eof = false;

static void qy_set_error(const char *what, const char *path, int err) {
    const char *reason = strerror(err);
    int64_t n = (int64_t)(strlen(what) + strlen(path) + strlen(reason) + 8);
    char *buf = qy_alloc_bytes(n);
    snprintf(buf, (size_t)n, "%s: %s (%s)", what, path, reason);
    qy_last_error = (qy_str){buf, (int64_t)strlen(buf)};
}

qy_str qy_io_error(void) {
    qy_str e = qy_last_error;
    qy_last_error = (qy_str){"", 0};
    return e;
}

qy_str qy_read_file(qy_str path) {
    char *cpath = qy_cstr(path);
    FILE *f = fopen(cpath, "rb");
    if (!f) {
        qy_set_error("cannot read file", cpath, errno);
        return (qy_str){"", 0};
    }
    qy_str text = {"", 0};
    bool ok = qy_read_all(f, &text);
    int err = errno;
    fclose(f);
    if (!ok) {
        qy_set_error("error while reading file", cpath, err);
        return (qy_str){"", 0};
    }
    return text;
}

void qy_write_file(qy_str path, qy_str text) {
    char *cpath = qy_cstr(path);
    FILE *f = fopen(cpath, "wb");
    if (!f) {
        qy_set_error("cannot write file", cpath, errno);
        return;
    }
    size_t n = text.len > 0 ? fwrite(text.ptr, 1, (size_t)text.len, f) : 0;
    bool ok = n == (size_t)text.len;
    int err = errno;
    if (fclose(f) != 0) {
        ok = false;
        err = errno;
    }
    if (!ok) qy_set_error("error while writing file", cpath, err);
}

qy_str qy_read_stdin(void) {
    qy_str text = {"", 0};
    qy_read_all(stdin, &text);
    qy_eof = true;
    return text;
}

qy_str qy_read_line(void) {
    int64_t cap = 128, len = 0;
    char *buf = qy_alloc_bytes(cap);
    int c = EOF;
    while ((c = getchar()) != EOF && c != '\n') {
        if (len == cap) {
            char *bigger = qy_alloc_bytes(cap * 2);
            memcpy(bigger, buf, (size_t)len);
            buf = bigger;
            cap *= 2;
        }
        buf[len++] = (char)c;
    }
    qy_eof = c == EOF && len == 0;
    if (len > 0 && buf[len - 1] == '\r') len--;
    return (qy_str){buf, len};
}

bool qy_stdin_eof(void) { return qy_eof; }

/* ---- 그 밖 ---- */

void *qy_alloc(int64_t size) { return GC_MALLOC((size_t)(size > 0 ? size : 1)); }

bool qy_str_parse_ok(qy_str s, int64_t bits, bool is_signed) {
    int64_t i = 0;
    if (s.len > 0 && (s.ptr[0] == '-' || s.ptr[0] == '+')) i = 1;
    if (i == s.len) return false;
    bool neg = s.ptr[0] == '-';
    uint64_t v = 0;
    uint64_t limit;
    if (is_signed) {
        uint64_t max = (UINT64_C(1) << (bits - 1)) - 1;
        limit = neg ? max + 1 : max;
    } else {
        limit = neg ? 0 : bits == 64 ? UINT64_MAX : (UINT64_C(1) << bits) - 1;
    }
    for (; i < s.len; i++) {
        char c = s.ptr[i];
        if (c < '0' || c > '9') return false;
        uint64_t d = (uint64_t)(c - '0');
        if (d > limit || v > (limit - d) / 10) return false;
        v = v * 10 + d;
    }
    return true;
}

int64_t qy_str_parse_value(qy_str s) {
    int64_t i = 0;
    bool neg = s.len > 0 && s.ptr[0] == '-';
    if (s.len > 0 && (s.ptr[0] == '-' || s.ptr[0] == '+')) i = 1;
    uint64_t v = 0;
    for (; i < s.len; i++) v = v * 10 + (uint64_t)(s.ptr[i] - '0');
    return neg ? (int64_t)(0 - v) : (int64_t)v;
}

/* 실수 표기인가: [+-]? 숫자+ (. 숫자+)? ([eE] [+-]? 숫자+)?, [+-]?inf, NaN.
   실수의 to_str()이 쓰는 표기를 모두 받는다 (docs/spec/data.md#문자열) */
bool qy_str_parse_float_ok(qy_str s) {
    int64_t i = 0, n = s.len;
    const char *p = s.ptr;
    if (n == 3 && memcmp(p, "NaN", 3) == 0) return true;
    if (i < n && (p[i] == '+' || p[i] == '-')) i++;
    if (n - i == 3 && memcmp(p + i, "inf", 3) == 0) return true;
    int64_t start = i;
    while (i < n && p[i] >= '0' && p[i] <= '9') i++;
    if (i == start) return false;
    if (i < n && p[i] == '.') {
        start = ++i;
        while (i < n && p[i] >= '0' && p[i] <= '9') i++;
        if (i == start) return false;
    }
    if (i < n && (p[i] == 'e' || p[i] == 'E')) {
        i++;
        if (i < n && (p[i] == '+' || p[i] == '-')) i++;
        start = i;
        while (i < n && p[i] >= '0' && p[i] <= '9') i++;
        if (i == start) return false;
    }
    return i == n;
}

/* qy_str_parse_float_ok가 참일 때 읽은 값. 범위를 넘으면 inf다. f32는 f32에서 가장 가까운 값으로 읽는다
   (double로 읽고 다시 줄이면 두 번 반올림해 틀릴 수 있다) */
double qy_str_parse_float(qy_str s, bool is_f32) {
    if (s.len == 3 && memcmp(s.ptr, "NaN", 3) == 0) return NAN;
    char small[64];
    char *buf = s.len < (int64_t)sizeof small ? small : qy_alloc_bytes(s.len + 1);
    memcpy(buf, s.ptr, (size_t)s.len);
    buf[s.len] = 0;
    return is_f32 ? (double)strtof(buf, NULL) : strtod(buf, NULL);
}

/* splitmix64의 섞는 단계. 비슷한 정수도 고르게 흩어진다 */
int64_t qy_hash_int(int64_t v) {
    uint64_t x = (uint64_t)v + 0x9E3779B97F4A7C15ULL;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    x ^= x >> 31;
    return (int64_t)(x >> 1); /* 음수가 아니게 한다 */
}

/* FNV-1a */
int64_t qy_hash_str(qy_str s) {
    uint64_t h = 0xCBF29CE484222325ULL;
    for (int64_t i = 0; i < s.len; i++) {
        h ^= (unsigned char)s.ptr[i];
        h *= 0x100000001B3ULL;
    }
    return (int64_t)(h >> 1);
}

#ifdef _WIN32
/* 표준 입출력, 파일 경로, 명령행 인자를 다른 OS처럼 UTF-8과 '\n'으로 맞춘다 (docs/internals/runtime.md#윈도우) */
static void qy_init_windows(void) {
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
    SetConsoleCP(CP_UTF8);
    SetConsoleOutputCP(CP_UTF8);
    setlocale(LC_CTYPE, ".UTF8"); /* fopen이 경로를 UTF-8로 읽는다 */

    wchar_t **wide = CommandLineToArgvW(GetCommandLineW(), &qy_argc);
    qy_argv = GC_MALLOC(sizeof(char *) * (size_t)qy_argc);
    for (int i = 0; i < qy_argc; i++) {
        int n = WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, NULL, 0, NULL, NULL);
        qy_argv[i] = GC_MALLOC_ATOMIC((size_t)n);
        WideCharToMultiByte(CP_UTF8, 0, wide[i], -1, qy_argv[i], n, NULL, NULL);
    }
    LocalFree(wide);
}
#endif

int main(int argc, char **argv) {
    GC_INIT();
#ifdef _WIN32
    (void)argc;
    (void)argv;
    qy_init_windows();
#else
    qy_argc = argc;
    qy_argv = argv;
#endif
    qy_main();
    return 0;
}
