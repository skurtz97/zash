/**
 * @file cond.c
 * @brief libFuzzer target for Korn `[[ expression ]]` parsing and evaluation
 *        (src/parser.c + src/cond.c + src/pattern.c + src/arith.c + src/test.c).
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

/* Minimal stubs for symbols referenced by util.c / expand.c / cond.c / var.c. */
options opt;
const char *arg0 = "fuzz-cond";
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
mvs_kind sys_mvs_stat(const char *path, bool want_kind) {
    (void)path;
    (void)want_kind;
    return MVSK_NONE;
}
bool sys_mvs_access(const char *path, char op) {
    (void)path;
    (void)op;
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
int option_is_set(const char *name) {
    return name && !strcmp(name, "noglob") ? 1 : 0;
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
