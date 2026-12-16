/**
 * @file cond.c
 * @brief libFuzzer target for Korn `[[ expression ]]` parsing and evaluation
 *        (src/parser.c + src/cond.c + src/pattern.c + src/arith.c +
 * src/test.c).
 *
 * Wraps arbitrary bytes in `[[ <input> ]]`, parses the conditional AST, and
 * evaluates it with eval_cond() under ASan/UBSan.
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

/* Stubs this harness needs beyond the defaults in fuzz/stubs.c. */

int option_is_set(const char *name) {
    return name && !strcmp(name, "noglob") ? 1 : 0;
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    static bool initialized;
    if (!initialized) {
        initialized = true;
        out2.fd = -1;
        stack_init();
        var_set("x", "hello/world", 0);
        var_set("n", "42", 0);
        var_set("empty", "", 0);
    }
    if (size == 0 || size > 512)
        return 0;

    /* Avoid embedded NULs inside the parser string. */
    char *script = malloc(size + 8);
    if (!script)
        return 0;
    memcpy(script, "[[ ", 3);
    for (size_t i = 0; i < size; i++)
        script[3 + i] = data[i] ? (char)data[i] : ' ';
    memcpy(script + 3 + size, " ]]\n", 5);

    opt.noglob = true;
    arena *pa = arena_new();
    arena_marker smark = arena_mark(&scratch);
    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        input_push_string(script, size + 7);
        bool eof = false;
        node *n = parse_command(pa, &eof);
        input_pop();
        if (n && n->kind == N_COND)
            (void)eval_cond(n->u.cond);
    }
    exc_handler = prev;
    arena_release(&scratch, smark);
    arena_unref(pa);
    free(script);
    return 0;
}
