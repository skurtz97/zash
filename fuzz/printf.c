/**
 * @file printf.c
 * @brief libFuzzer target for the `printf` builtin (src/printf.c).
 *
 * Splits the input on NUL bytes into a format string and up to 6 operands
 * and runs builtin_printf() into an in-memory output buffer under ASan/UBSan.
 * An input of odd length runs as `printf -v out ...`, so the -v path (output
 * collected in memory, then assigned) is fuzzed too.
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

/* Minimal stubs for symbols referenced by util.c. */
options opt;
const char *arg0 = "fuzz-printf";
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

/* printf -v: the result goes to var_set_n(), which reads all of it, so
 * ASan sees a short or unterminated value. */
bool pure_subshell;
static volatile size_t fuzz_sink;
void var_set_n(const char *name, size_t nlen, const char *value,
               unsigned flags) {
    (void)flags;
    fuzz_sink = nlen + strlen(name) + strlen(value);
}

[[noreturn]] void exit_shell(int status) {
    (void)status;
    abort();
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size == 0 || size > 256)
        return 0;
    char *buf = malloc(size + 1);
    if (!buf)
        return 0;
    memcpy(buf, data, size);
    buf[size] = '\0';

    char *argv[11];
    int argc = 0;
    argv[argc++] = "printf";
    if (size & 1) {
        argv[argc++] = "-v";
        argv[argc++] = "out";
    }
    char *p = buf;
    char *end = buf + size;
    while (p <= end && argc < 10) {
        argv[argc++] = p;
        char *nul = memchr(p, '\0', (size_t)(end - p));
        if (!nul)
            break;
        p = nul + 1;
    }
    argv[argc] = nullptr;

    out1 = (output){.fd = OUT_MEM};
    out2.fd = -1;
    stack_init();
    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        (void)builtin_printf(argc, argv);
    }
    exc_handler = prev;
    free(out1.buf);
    out1 = (output){.fd = -1};
    free(buf);
    return 0;
}
