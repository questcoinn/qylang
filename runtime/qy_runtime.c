#include "qy_runtime.h"

#include <gc.h>
#include <stdio.h>
#include <stdlib.h>

void qy_panic(qy_loc loc, const char *msg) {
    fflush(stdout); /* 패닉 전에 출력한 내용이 먼저 보이도록 */
    fprintf(stderr, "panic: %s (%s:%d:%d)\n", msg, loc.file, (int)loc.line, (int)loc.col);
    exit(101);
}

void qy_print_int(int64_t value) { printf("%lld\n", (long long)value); }

int main(void) {
    GC_INIT();
    qy_main();
    return 0;
}
