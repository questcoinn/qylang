/* qylang 런타임. qylang이 생성한 C 코드는 이 헤더만 include 한다. */
#ifndef QY_RUNTIME_H
#define QY_RUNTIME_H

#include <stdbool.h>
#include <stdint.h>

/* qylang str: 불변 UTF-8 바이트열. 널 문자로 끝나지 않을 수 있으므로 길이를 함께 가진다. */
typedef struct {
    const char *ptr;
    int64_t len;
} qy_str;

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

/* print: 값을 출력하고 줄을 바꾼다 */
void qy_print_int(int64_t value);
void qy_print_bool(bool value);
void qy_print_str(qy_str value);

/* 생성된 코드의 진입점. 런타임의 main()이 GC를 초기화한 뒤 부른다 */
void qy_main(void);

/*
 * 정수 연산.
 * C에서 부호 있는 정수 오버플로는 미정의 동작이므로, 부호 없는 정수로 계산해
 * 2의 보수로 감싼다(wrap). 예: 9223372036854775807 + 1 == -9223372036854775808
 */
static inline int64_t qy_add(int64_t a, int64_t b) { return (int64_t)((uint64_t)a + (uint64_t)b); }
static inline int64_t qy_sub(int64_t a, int64_t b) { return (int64_t)((uint64_t)a - (uint64_t)b); }
static inline int64_t qy_mul(int64_t a, int64_t b) { return (int64_t)((uint64_t)a * (uint64_t)b); }
static inline int64_t qy_neg(int64_t a) { return (int64_t)(0 - (uint64_t)a); }

/* 나눗셈은 0 쪽으로 버린다(C와 같음). 0으로 나누면 패닉한다. */
static inline int64_t qy_div(int64_t a, int64_t b, qy_loc loc) {
    if (b == 0) qy_panic(loc, "0으로 나누었습니다");
    if (b == -1) return qy_neg(a); /* INT64_MIN / -1 오버플로 방지 */
    return a / b;
}

/* 나머지의 부호는 왼쪽 피연산자를 따른다(C와 같음). */
static inline int64_t qy_mod(int64_t a, int64_t b, qy_loc loc) {
    if (b == 0) qy_panic(loc, "0으로 나머지 연산을 했습니다");
    if (b == -1) return 0; /* INT64_MIN % -1 오버플로 방지 */
    return a % b;
}

#endif /* QY_RUNTIME_H */
