/**
 * @file arith.c
 * @brief libFuzzer target for the arithmetic evaluator (src/arith.c).
 */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/exec.h"
#include "../src/expand.h"
#include "../src/parser.h"
#include "../src/shell.h"
#include "../src/sys.h"
#include "../src/var.h"

/* Minimal stubs for symbols referenced by util.c / arith.c. */
options opt;
const char *arg0 = "fuzz-arith";
int cur_lineno = 1;
varscope *var_scope;
redirsave *redir_top;
input_src *input;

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

[[noreturn]] void exit_shell(int status) {
    (void)status;
    abort();
}

/* Tiny 4-slot variable table so assignments and recursive refs are fuzzed. */
static struct {
    char name[16];
    char val[32];
} fvars[4];
static size_t nfvars;

const char *var_get_n(const char *name, size_t nlen) {
    for (size_t i = 0; i < nfvars; i++) {
        if (strlen(fvars[i].name) == nlen &&
            memcmp(fvars[i].name, name, nlen) == 0)
            return fvars[i].val;
    }
    return nullptr;
}

void var_set_n(const char *name, size_t nlen, const char *val, unsigned flags) {
    (void)flags;
    if (nlen == 0 || nlen >= sizeof fvars[0].name)
        return;
    for (size_t i = 0; i < nfvars; i++) {
        if (strlen(fvars[i].name) == nlen &&
            memcmp(fvars[i].name, name, nlen) == 0) {
            snprintf(fvars[i].val, sizeof fvars[i].val, "%s", val);
            return;
        }
    }
    if (nfvars < ARRAY_LEN(fvars)) {
        memcpy(fvars[nfvars].name, name, nlen);
        fvars[nfvars].name[nlen] = '\0';
        snprintf(fvars[nfvars].val, sizeof fvars[nfvars].val, "%s", val);
        nfvars++;
    }
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size == 0 || size > 512)
        return 0;
    char *expr = malloc(size + 1);
    if (!expr)
        return 0;
    memcpy(expr, data, size);
    expr[size] = '\0';

    out2.fd = -1;
    nfvars = 0;
    stack_init();
    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        (void)arith_eval(expr);
    }
    exc_handler = prev;
    arith_unwind();
    free(expr);
    return 0;
}
