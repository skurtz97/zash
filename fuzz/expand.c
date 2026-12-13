/**
 * @file expand.c
 * @brief libFuzzer target for word and parameter expansion (src/expand.c).
 *
 * Parses the input as arguments to a simple command (`x <input>`) and runs
 * expand_words() with noglob set and cmdsub_run() stubbed, exercising
 * parameter expansion, `${x#pat}` / `${x%%pat}`, arithmetic `$((...))`,
 * tilde expansion, and IFS field splitting under ASan/UBSan.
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

/* Minimal stubs for symbols referenced by util.c / expand.c / var.c. */
options opt;
const char *arg0 = "fuzz-expand";
int cur_lineno = 1;
int lineno_base;
redirsave *redir_top;
pid_t last_bg_pid;

void redir_unwind(redirsave *to) {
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
const char *sys_info(sys_info_kind kind) {
    (void)kind;
    return nullptr;
}
bool sys_has_catalog(void) {
    return false;
}
bool sys_setid(void) {
    return false;
}
bool sys_is_mvs_path(const char *path) {
    (void)path;
    return false;
}
bool sys_catalog_list(const char *filter, mvs_name_fn *fn, void *arg,
                      bool *truncated) {
    (void)filter;
    (void)fn;
    (void)arg;
    if (truncated)
        *truncated = false;
    return false;
}
bool sys_pds_members(const char *dsn, mvs_name_fn *fn, void *arg) {
    (void)dsn;
    (void)fn;
    (void)arg;
    return false;
}
bool sys_dd_names(mvs_name_fn *fn, void *arg) {
    (void)fn;
    (void)arg;
    return false;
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
const char *option_letters(void) {
    return "";
}
pid_t shell_pid(void) {
    return 1000;
}
char *cmdsub_run(node *n, size_t *len) {
    (void)n;
    *len = 3;
    return arena_strndup(&scratch, "sub", 3);
}

[[noreturn]] void exit_shell(int status) {
    (void)status;
    abort();
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    static bool initialized;
    if (!initialized) {
        initialized = true;
        out2.fd = -1;
        stack_init();
        var_set("x", "hello/world/foo.bar", 0);
        var_set("a", "42", 0);
        var_set("empty", "", 0);
        var_set("IFS", " \t\n:", 0);
        static char *pargs[] = {"one", "two", "three", nullptr};
        shellparam.n = 3;
        shellparam.p = pargs;
    }
    if (size == 0 || size > 512)
        return 0;

    /* Prefix with `c ` so the parser produces an N_SIMPLE whose args are the
     * fuzz input. */
    char *src = malloc(size + 3);
    if (!src)
        return 0;
    src[0] = 'c';
    src[1] = ' ';
    memcpy(src + 2, data, size);
    src[size + 2] = '\0';

    opt = (options){.noglob = true};
    arena *pa = arena_new();
    arena_marker smark = arena_mark(&scratch);
    varscope vs;
    scope_push(&vs, true, false);

    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        input_push_string(src, size + 2);
        bool eof = false;
        node *n = parse_command(pa, &eof);
        input_pop();
        if (n && n->kind == N_SIMPLE && n->u.simple.args) {
            int argc = 0;
            (void)expand_words(n->u.simple.args, &argc, true);
        }
    }
    exc_handler = prev;
    scope_pop();
    arena_release(&scratch, smark);
    arena_unref(pa);
    free(src);
    return 0;
}
