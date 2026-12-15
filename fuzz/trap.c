/**
 * @file trap.c
 * @brief libFuzzer target for signal name/number parsing (`kill -l`, `trap -p`,
 *        and `trap` set/reset on EXIT/ERR/DEBUG in src/trap.c) under
 *        ASan/UBSan/LSan.
 */
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#include "../src/ast.h"
#include "../src/exec.h"
#include "../src/expand.h"
#include "../src/interact.h"
#include "../src/parser.h"
#include "../src/shell.h"
#include "../src/sys.h"
#include "../src/var.h"

/* Minimal stubs for symbols referenced by trap.c / util.c. */
options opt;
const char *arg0 = "fuzz-trap";
int cur_lineno = 1;
varscope *var_scope;
redirsave *redir_top;
input_src *input;
bool in_subshell;
skip_type skip_kind;
int skip_count;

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
void forkless_need_fork(void) {
}
bool forkless_active(void) {
    return false;
}
int eval_string(const char *s, unsigned flags) {
    (void)s;
    (void)flags;
    return 0;
}
int job_signal(const char *spec, int sig) {
    (void)spec;
    (void)sig;
    return -1;
}
size_t sys_stack_size(void) {
    return 0;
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

    unsigned mode = data[0] % 3u;
    size_t len = size - 1;
    char *buf = malloc(len + 1);
    if (!buf)
        return 0;
    memcpy(buf, data + 1, len);
    buf[len] = '\0';

    char *argv[12];
    int argc = 0;

    out1 = (output){.fd = OUT_MEM};
    out2.fd = -1;
    stack_init();
    arena_marker smark = arena_mark(&scratch);
    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        if (mode == 0) {
            /* 1. `kill -l <arg>` signal name/number/status lookup (never
             * sends). */
            argv[argc++] = "kill";
            argv[argc++] = "-l";
            if (len > 0)
                argv[argc++] = buf;
            argv[argc] = nullptr;
            (void)builtin_kill(argc, argv);
        } else if (mode == 1) {
            /* 2. `trap -p <names...>` signal name parsing and formatting. */
            argv[argc++] = "trap";
            argv[argc++] = "-p";
            char *p = buf;
            char *end = buf + len;
            while (p <= end && argc < 11) {
                argv[argc++] = p;
                char *nul = memchr(p, '\0', (size_t)(end - p));
                if (!nul)
                    break;
                p = nul + 1;
            }
            argv[argc] = nullptr;
            (void)builtin_trap(argc, argv);
        } else {
            /* 3. `trap` set + reset on safe pseudo-signals EXIT/ERR/DEBUG. */
            static const char *const safe_sigs[] = {"EXIT", "ERR", "DEBUG"};
            const char *sig = safe_sigs[(data[0] / 3u) % 3u];
            /* Avoid numeric-only first arg, which resets that real signal. */
            if (buf[0] >= '0' && buf[0] <= '9')
                buf[0] = ':';
            char *set_argv[] = {"trap", buf, (char *)sig, nullptr};
            (void)builtin_trap(3, set_argv);
            char *show_argv[] = {"trap", "-p", (char *)sig, nullptr};
            (void)builtin_trap(3, show_argv);
            char *clr_argv[] = {"trap", "-", (char *)sig, nullptr};
            (void)builtin_trap(3, clr_argv);
        }
    }
    exc_handler = prev;
    free(out1.buf);
    out1 = (output){.fd = -1};
    arena_release(&scratch, smark);
    free(buf);
    return 0;
}
