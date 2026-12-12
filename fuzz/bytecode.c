/**
 * @file bytecode.c
 * @brief libFuzzer target for the .zashc decoder (src/bytecode.c).
 *
 * zash runs any file that starts with the .zashc magic, so the decoder reads
 * untrusted bytes. A tree it accepts must hold every invariant the parser
 * guarantees, because the executor relies on them without checking: the
 * harness decodes, walks the whole tree with the unparser, and releases the
 * per-function arenas the way the shell does.
 */
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#include "../src/ast.h"
#include "../src/bytecode.h"
#include "../src/exec.h"
#include "../src/expand.h"
#include "../src/interact.h"
#include "../src/parser.h"
#include "../src/shell.h"
#include "../src/sys.h"
#include "../src/var.h"

/* Minimal stubs for symbols referenced by util.c / input.c / alias.c. */
options opt;
const char *arg0 = "fuzz-bytecode";
int cur_lineno = 1;
varscope *var_scope;
redirsave *redir_top;

void arith_unwind(void) {
}
void redir_unwind(redirsave *to) {
    (void)to;
}
void scope_unwind(varscope *to) {
    (void)to;
}
void trap_poll(void) {
}
size_t sys_stack_size(void) {
    return 0;
}
void sys_input_cvt(int fd) {
    (void)fd;
}
const char *var_get(const char *name) {
    (void)name;
    return nullptr;
}
char *path_search(const char *name, const char *path, bool executable) {
    (void)name;
    (void)path;
    (void)executable;
    return nullptr;
}
bool interact_read(input_src *in) {
    (void)in;
    return false;
}

[[noreturn]] void exit_shell(int status) {
    (void)status;
    abort();
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    out2.fd = -1;
    stack_init();
    arena *a = arena_new();
    arena_marker smark = arena_mark(&scratch);
    node **cmds = nullptr;
    size_t ncmds = 0;

    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        if (zbc_decode(data, size, a, &cmds, &ncmds)) {
            for (size_t i = 0; i < ncmds; i++)
                free(node_text(cmds[i]));
            zbc_free_funcs(cmds, ncmds);
        }
    }
    exc_handler = prev;
    arena_release(&scratch, smark);
    arena_unref(a);
    return 0;
}
