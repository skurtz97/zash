/**
 * @file history.c
 * @brief libFuzzer target for command history and `fc` range/substitution
 *        parsing (src/history.c).
 *
 * Pre-populates a history list and drives `fc -l` (list with numeric,
 * negative, and prefix-string ranges + `-r`/`-n`) and `fc -s old=new`
 * substitution parsing under ASan/UBSan/LSan without executing commands.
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

/* Every command, editor included, "fails": fc never reads the temp file. */
int eval_string_caught(const char *s, int *caught) {
    (void)s;
    *caught = 0;
    return 1;
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    static bool initialized;
    if (!initialized) {
        initialized = true;
        stack_init();
        static const char *const seed[] = {
            "echo hello world",     "printf '%s\\n' alpha beta",
            "ls -la /tmp",          "for i in 1 2 3; do echo $i; done",
            "var=value; echo $var",
        };
        for (size_t i = 0; i < ARRAY_LEN(seed); i++)
            hist_add(seed[i], strlen(seed[i]), false);
    }
    if (size < 2 || size > 512)
        return 0;

    unsigned mode = data[0] & 3u;
    size_t len = size - 1;
    char *buf = malloc(len + 1);
    if (!buf)
        return 0;
    memcpy(buf, data + 1, len);
    buf[len] = '\0';

    char *argv[10];
    int argc = 0;
    argv[argc++] = "fc";
    if (mode == 0)
        argv[argc++] = "-l";
    else if (mode == 1)
        argv[argc++] = "-lnr";
    else if (mode == 2)
        argv[argc++] = "-s";
    else
        argv[argc++] = "-lr";

    char *p = buf;
    char *end = buf + len;
    while (p <= end && argc < 9) {
        argv[argc++] = p;
        char *nul = memchr(p, '\0', (size_t)(end - p));
        if (!nul)
            break;
        p = nul + 1;
    }
    argv[argc] = nullptr;

    out1 = (output){.fd = OUT_MEM};
    out2.fd = -1;
    arena_marker smark = arena_mark(&scratch);
    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        /* History expansion reads the input as a typed line, against the
         * seeded history; buf is not cut at the first NUL. */
        strbuf sb;
        sb_init(&sb, &scratch);
        (void)hist_expand(buf, len, &sb);
        (void)builtin_fc(argc, argv);
    }
    exc_handler = prev;
    free(out1.buf);
    out1 = (output){.fd = -1};
    arena_release(&scratch, smark);
    free(buf);
    return 0;
}
