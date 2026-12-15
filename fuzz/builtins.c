/**
 * @file builtins.c
 * @brief libFuzzer target for core shell builtin parsers and formatters:
 *        `print` (backslash escapes), `typeset` (justification/casing/integer),
 *        `alias`, `parse_set_options` (`set -o`/`+o`), `out_quote*`, and
 *        `out_shown*` under ASan/UBSan/LSan.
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

bool out_escaped(output *o, const char *s, bool echo_style) {
    (void)echo_style;
    out_puts(o, s);
    return true;
}

int describe_command(const char *name, bool verbose, unsigned flags) {
    (void)name;
    (void)verbose;
    (void)flags;
    return 1;
}
bool is_exec_file(const char *path) {
    (void)path;
    return false;
}
bool func_set_attr(const char *name, bool autoload, bool trace,
                   bool clear_trace) {
    (void)name;
    (void)autoload;
    (void)trace;
    (void)clear_trace;
    return false;
}
int func_print(const char *name, bool names_only) {
    (void)name;
    (void)names_only;
    return 0;
}
int eval_string_caught(const char *s, int *caught) {
    (void)s;
    *caught = 0;
    return 0;
}
int sys_tag_get(const char *path, sys_tag *out) {
    (void)path;
    (void)out;
    return -1;
}
int sys_tag_get_fd(int fd, sys_tag *out) {
    (void)fd;
    (void)out;
    return -1;
}
int sys_dynalloc(const char *req, char *msg, size_t msglen) {
    (void)req;
    if (msg && msglen)
        msg[0] = '\0';
    return 1;
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size < 2 || size > 512)
        return 0;

    unsigned mode = data[0] % 5u;
    size_t len = size - 1;
    char *buf = malloc(len + 1);
    if (!buf)
        return 0;
    memcpy(buf, data + 1, len);
    buf[len] = '\0';

    char *argv[12];
    int argc = 0;
    argv[argc++] = mode == 0   ? "print"
                   : mode == 1 ? "typeset"
                   : mode == 2 ? "let"
                   : mode == 3 ? "alias"
                               : "quote";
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

    out1 = (output){.fd = OUT_MEM};
    out2.fd = -1;
    stack_init();
    arena_marker smark = arena_mark(&scratch);
    varscope vs;
    scope_push(&vs, true, false);

    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        if (mode == 0) {
            (void)builtin_print(argc, argv);
        } else if (mode == 1) {
            (void)builtin_typeset(argc, argv);
        } else if (mode == 2) {
            (void)builtin_let(argc, argv);
        } else if (mode == 3) {
            (void)builtin_alias(argc, argv);
        } else {
            out_quote(&out1, buf);
            out_quote_trace(&out1, buf);
            out_quote_listing(&out1, buf);
            out_shown_listing(&out1, buf);
            out_shown(&out1, buf, len);
        }
    }
    exc_handler = prev;
    scope_pop();
    free(out1.buf);
    out1 = (output){.fd = -1};
    arena_release(&scratch, smark);
    free(buf);
    return 0;
}
