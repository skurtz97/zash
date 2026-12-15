/**
 * @file test.c
 * @brief libFuzzer target for the POSIX `test` / `[` expression parser
 *        (src/test.c).
 *
 * Splits the input on NUL bytes into up to 32 operands, alternates between
 * `test` and `[ ... ]`, and runs builtin_test() under ASan/UBSan.
 */
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#include "../src/exec.h"
#include "../src/expand.h"
#include "../src/parser.h"
#include "../src/shell.h"
#include "../src/sys.h"
#include "../src/var.h"

/* Minimal stubs for symbols referenced by util.c / test.c. */
options opt;
const char *arg0 = "fuzz-test";
int cur_lineno = 1;
varscope *var_scope;
redirsave *redir_top;
input_src *input;

void arith_unwind(void) {
}
void redir_unwind(redirsave *to) {
    (void)to;
}
void scope_unwind(varscope *to) {
    (void)to;
}
void input_unwind(input_src *to) {
    (void)to;
}
void trap_poll(void) {
}
size_t sys_stack_size(void) {
    return 0;
}
bool sys_is_mvs_path(const char *path) {
    (void)path;
    return false;
}
mvs_kind sys_mvs_stat(const char *path, bool want_kind) {
    (void)path;
    (void)want_kind;
    return MVSK_NONE;
}
bool sys_mvs_access(const char *path, char op) {
    (void)path;
    (void)op;
    return false;
}

[[noreturn]] void exit_shell(int status) {
    (void)status;
    abort();
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size < 2 || size > 512)
        return 0;

    bool bracket = (data[0] & 1u) != 0;
    const unsigned char *body = data + 1;
    size_t len = size - 1;

    char *buf = malloc(len + 1);
    if (!buf)
        return 0;
    memcpy(buf, body, len);
    buf[len] = '\0';

    static constexpr int MAX_ARGS = 32;
    char *argv[MAX_ARGS + 3];
    int argc = 0;
    argv[argc++] = bracket ? "[" : "test";

    char *p = buf;
    char *end = buf + len;
    while (p <= end && argc < MAX_ARGS + 1) {
        argv[argc++] = p;
        char *nul = memchr(p, '\0', (size_t)(end - p));
        if (!nul)
            break;
        p = nul + 1;
    }
    if (bracket && (data[0] & 2u))
        argv[argc++] = "]";
    argv[argc] = nullptr;

    out2.fd = -1;
    stack_init();
    arena_marker smark = arena_mark(&scratch);
    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        (void)builtin_test(argc, argv);
    }
    exc_handler = prev;
    arena_release(&scratch, smark);
    free(buf);
    return 0;
}
