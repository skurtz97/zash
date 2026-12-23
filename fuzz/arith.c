/**
 * @file arith.c
 * @brief libFuzzer target for the arithmetic evaluator (src/arith.c).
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

/* Stubs this harness needs beyond the defaults in fuzz/stubs.c. */

/* Four variables, so that assignments and references to a variable whose
 * value is an expression are fuzzed.  A name always means the same record,
 * as in the shell, and an assignment frees the old text, so that the
 * sanitizer sees a value used after it. */
static var fvars[4];

var *var_find(const char *name, size_t nlen, bool create) {
    var *v = &fvars[((unsigned char)name[0] + nlen) % ARRAY_LEN(fvars)];
    if (!v->text) {
        if (!create)
            return nullptr;
        v->flags = V_UNSET;
    }
    return v;
}

void var_assign(var *v, const char *value, unsigned) {
    size_t n = strlen(value) + 1;
    char *text = malloc(n + 1);
    if (!text)
        abort();
    text[0] = '='; /* a name of no bytes */
    memcpy(text + 1, value, n);
    free(v->text);
    v->text = text;
    v->flags = 0;
}

void var_set_n(const char *name, size_t nlen, const char *value,
               unsigned flags) {
    var_assign(var_find(name, nlen, true), value, flags);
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
    stack_init();
    for (size_t i = 0; i < ARRAY_LEN(fvars); i++) {
        free(fvars[i].text);
        fvars[i].text = nullptr;
        fvars[i].flags = V_UNSET; /* a compiled step may still point here */
    }
    /* What follows a `;` is the value of one variable (`c`, `g`, ...), so
     * that a value can be an expression, one that assigns to it included. */
    char *value = strchr(expr, ';');
    if (value) {
        *value = '\0';
        var_assign(&fvars[0], value + 1, 0);
    }
    arena_marker mark = arena_mark(&scratch);
    static uint64_t key;
    key = 0;
    /* Compiled the second time, and found by its key the fourth. */
    for (volatile int i = 0; i < 4; i++) {
        jmploc jl;
        jmploc *prev = exc_handler;
        if (setjmp(jl.buf) == 0) {
            exc_catch(&jl);
            (void)(i == 0 ? arith_eval(expr) : arith_eval_kept(expr, &key));
        }
        exc_handler = prev;
        arith_unwind();
    }
    arena_release(&scratch, mark);
    free(expr);
    return 0;
}
