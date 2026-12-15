/**
 * @file parser.c
 * @brief libFuzzer target for the shell parser and unparser
 *        (src/parser.c, src/unparse.c, src/input.c).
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

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size == 0 || size > 4096)
        return 0;
    char *src = malloc(size + 1);
    if (!src)
        return 0;
    memcpy(src, data, size);
    src[size] = '\0';

    /* Suppress parser diagnostics during fuzzing. */
    out2.fd = -1;
    stack_init();
    arena *pa = arena_new();
    arena_marker smark = arena_mark(&scratch);

    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        input_push_string(src, size);
        for (bool eof = false; !eof;) {
            node *n = parse_command(pa, &eof);
            if (n) {
                char *txt = node_text(n);
                free(txt);
            }
        }
        input_pop();
    }
    exc_handler = prev;
    arena_release(&scratch, smark);
    arena_unref(pa);
    free(src);
    return 0;
}
