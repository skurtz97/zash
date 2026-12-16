/**
 * @file exec.c
 * @brief libFuzzer target for the core AST evaluator (src/exec.c) together
 *        with parsing, expansion, arithmetic, `[[ ]]`, `test`, `printf`, and
 *        safe in-memory builtins under ASan/UBSan/LSan.
 *
 * Process creation (`fork`, `execve`, `sys_spawn`) and filesystem redirections
 * are stubbed so every input executes in-process with zero disk or process
 * side effects, and `fuzz_step_limit()` caps node evaluations to prevent hangs.
 */
#define ZASH_FUZZ 1

#include <errno.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#include "../src/exec.c"

static unsigned fuzz_steps;

bool fuzz_step_limit(void) {
    return ++fuzz_steps > 256u;
}

/* ---- minimal globals and stubs --------------------------------------- */

options opt;
const char *arg0 = "fuzz-exec";
int cur_lineno = 1;
int lineno_base;
redirsave *redir_top;
unsigned fd_open_mask = 7u;
pid_t last_bg_pid;
bool in_subshell;
volatile sig_atomic_t trap_pending;
int trap_status = -1;
bool trap_err_set;
bool trap_debug_set;
job *job_launching;
job *job_list;

static int bi_true(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
static int bi_false(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 1;
}
static int bi_return(int argc, char **argv) {
    long n = exitstatus;
    if (argc > 1 && parse_long(argv[1], &n))
        exitstatus = (int)(n & 0xff);
    skip_kind = SKIP_RETURN;
    return exitstatus;
}
static int bi_break(int argc, char **argv) {
    long n = 1;
    if (argc > 1 && (!parse_long(argv[1], &n) || n < 1))
        n = 1;
    if (loop_depth > 0) {
        skip_kind = SKIP_BREAK;
        skip_count = (int)(n > loop_depth ? loop_depth : n);
    }
    return 0;
}
static int bi_continue(int argc, char **argv) {
    long n = 1;
    if (argc > 1 && (!parse_long(argv[1], &n) || n < 1))
        n = 1;
    if (loop_depth > 0) {
        skip_kind = SKIP_CONTINUE;
        skip_count = (int)(n > loop_depth ? loop_depth : n);
    }
    return 0;
}
static int bi_eval(int argc, char **argv) {
    if (argc <= 1)
        return 0;
    strbuf sb;
    sb_init(&sb, &scratch);
    for (int i = 1; i < argc; i++) {
        if (i > 1)
            sb_putc(&sb, ' ');
        sb_puts(&sb, argv[i]);
    }
    return eval_string(sb_cstr(&sb), cmd_tested ? EV_TESTED : 0);
}
static int bi_unset(int argc, char **argv) {
    bool fn = false;
    int i = 1;
    if (i < argc && !strcmp(argv[i], "-f")) {
        fn = true;
        i++;
    } else if (i < argc && !strcmp(argv[i], "-v")) {
        i++;
    }
    for (; i < argc; i++) {
        if (fn)
            (void)func_unset(argv[i]);
        else
            (void)var_unset(argv[i]);
    }
    return 0;
}
static int bi_local(int argc, char **argv) {
    if (!func_depth)
        return 1;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-')
            continue;
        char *eq = strchr(argv[i], '=');
        if (eq) {
            *eq = '\0';
            if (is_name(argv[i]) && var_make_local(argv[i]))
                var_set(argv[i], eq + 1, 0);
            *eq = '=';
        } else if (is_name(argv[i])) {
            (void)var_make_local(argv[i]);
        }
    }
    return 0;
}
static int bi_shift(int argc, char **argv) {
    long n = 1;
    if (argc > 1 && !parse_long(argv[1], &n))
        return 1;
    if (n < 0 || n > shellparam.n)
        return 1;
    shellparam.p += (int)n;
    shellparam.n -= (int)n;
    return 0;
}

const builtin builtins[] = {
    {":", bi_true, BI_SPECIAL},      {"true", bi_true, 0},
    {"false", bi_false, 0},          {"return", bi_return, BI_SPECIAL},
    {"break", bi_break, BI_SPECIAL}, {"continue", bi_continue, BI_SPECIAL},
    {"eval", bi_eval, BI_SPECIAL},   {"unset", bi_unset, BI_SPECIAL},
    {"local", bi_local, 0},          {"shift", bi_shift, BI_SPECIAL},
    {"test", builtin_test, 0},       {"[", builtin_test, 0},
    {"printf", builtin_printf, 0},   {"print", builtin_print, 0},
    {"let", builtin_let, 0},         {"typeset", builtin_typeset, 0},
    {"setvar", builtin_setvar, 0},   {"alias", builtin_alias, 0},
    {"unalias", builtin_unalias, 0}, {"whence", builtin_whence, 0},
};
const size_t nbuiltins = ARRAY_LEN(builtins);

/* Stubs for redirection, jobs, traps, interactive, and platform syscalls. */
bool redir_push(const redir *list, redirsave *sv) {
    (void)list;
    (void)sv;
    return false;
}
void redir_push_fd(redirsave *sv, int fd, int src) {
    (void)sv;
    (void)fd;
    (void)src;
}
bool redir_pop(bool keep) {
    (void)keep;
    return true;
}
void redir_unwind(redirsave *to) {
    (void)to;
}
void redir_forget_saved(void) {
}
int redir_fail_status(void) {
    return 1;
}
void plan_init(fdplan *p, int in, int out) {
    memset(p, 0, sizeof *p);
    for (int i = 0; i < SYS_NFD; i++)
        p->map[i] = i;
    p->map[0] = in;
    p->map[1] = out;
}
bool plan_redirs(fdplan *p, const redir *list) {
    (void)p;
    (void)list;
    return false;
}
void plan_close(fdplan *p) {
    (void)p;
}
bool plan_finish(fdplan *p, bool commit) {
    (void)p;
    (void)commit;
    return true;
}
void trap_poll(void) {
}
void trap_reset_child(void) {
}
void trap_reset_exec(void) {
}
bool trap_after_last(void) {
    return false;
}
void trap_run_err(void) {
}
void trap_run_debug(void) {
}
void trap_push_func(char **saved_exit, char **saved_err) {
    *saved_exit = nullptr;
    *saved_err = nullptr;
}
void trap_pop_func(char *saved_exit, char *saved_err, bool run_exit) {
    (void)saved_exit;
    (void)saved_err;
    (void)run_exit;
}
void jobs_forget(void) {
}
void jobs_add(pid_t pid, const node *n) {
    (void)pid;
    (void)n;
}
void job_child_setup(void) {
}
void job_add_proc(job *j, pid_t pid) {
    (void)j;
    (void)pid;
}
job *job_begin(const node *n, bool fg) {
    (void)n;
    (void)fg;
    return nullptr;
}
int job_wait_fg(job *j) {
    (void)j;
    return 0;
}
int job_status_of(const job *j, pid_t pid) {
    (void)j;
    (void)pid;
    return 0;
}
void job_release(job *j) {
    (void)j;
}
void job_end_bg(job *j) {
    (void)j;
}
int wait_fg(pid_t pid) {
    (void)pid;
    return 0;
}
bool jc_active(void) {
    return false;
}
void jc_sync(void) {
}
void jobs_reap(void) {
}
void cwd_save(cwdsave *c) {
    memset(c, 0, sizeof *c);
}
void cwd_restore(cwdsave *c) {
    (void)c;
}
size_t getopts_pos(void) {
    return 0;
}
void getopts_set_pos(size_t pos) {
    (void)pos;
}
void getopts_reset(const char *val) {
    (void)val;
}
int builtin_command(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int builtin_exec(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int builtin_read_reply(void) {
    return 1;
}
int describe_command(const char *name, bool verbose, unsigned flags) {
    (void)name;
    (void)verbose;
    (void)flags;
    return 0;
}
void describe_line(const char *name, const char *what, const char *terse,
                   bool verbose) {
    (void)name;
    (void)what;
    (void)terse;
    (void)verbose;
}
bool describe_in_shell(const char *name, bool verbose, bool all, unsigned flags,
                       cmdinfo *ci) {
    (void)name;
    (void)verbose;
    (void)all;
    (void)flags;
    memset(ci, 0, sizeof *ci);
    return false;
}
bool interact_read(input_src *in) {
    (void)in;
    return false;
}
bool interact_refuse_eof(void) {
    return false;
}
const char *expand_quietly(const char *raw, bool escapes) {
    (void)escapes;
    return raw ? raw : "";
}
int option_is_set(const char *name) {
    (void)name;
    return 0;
}
void hist_add(const char *line, size_t len, bool append) {
    (void)line;
    (void)len;
    (void)append;
}
pid_t shell_pid(void) {
    return 1000;
}
const char *option_letters(void) {
    return "";
}
size_t sys_stack_size(void) {
    return 0;
}
int sys_pipe(int fd[2]) {
    (void)fd;
    errno = EMFILE;
    return -1;
}
bool sys_setid(void) {
    return false;
}
pid_t sys_spawn(const spawn_req *req) {
    (void)req;
    errno = ENOENT;
    return -1;
}
int sys_open(const char *path, int flags, mode_t mode) {
    (void)path;
    (void)flags;
    (void)mode;
    errno = ENOENT;
    return -1;
}
int sys_tag_get(const char *path, sys_tag *tag) {
    (void)path;
    memset(tag, 0, sizeof *tag);
    return -1;
}
int sys_tag_get_fd(int fd, sys_tag *tag) {
    (void)fd;
    memset(tag, 0, sizeof *tag);
    return -1;
}
int sys_tag_set(const char *path, const char *codeset, int text) {
    (void)path;
    (void)codeset;
    (void)text;
    return -1;
}
bool sys_has_catalog(void) {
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
int sys_dd_info(const char *ddname, char *out, size_t outsz) {
    (void)ddname;
    (void)out;
    (void)outsz;
    return -1;
}
int sys_dynalloc(const char *request, char *msg, size_t msglen) {
    (void)request;
    (void)msg;
    (void)msglen;
    return -1;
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
int sys_mvs_open_in(const char *path, const char *tmpdir) {
    (void)path;
    (void)tmpdir;
    errno = ENOENT;
    return -1;
}
bool sys_mvs_close_out(void *out, bool commit) {
    (void)out;
    (void)commit;
    return true;
}
void builtin_cd_isolated(int argc, char **argv, int *status) {
    (void)argc;
    (void)argv;
    *status = 1;
}
[[noreturn]] void exit_shell(int status) {
    exitstatus = status;
    exc_raise(EXC_EXIT);
}

/** @brief Free all functions, cached paths, and non-builtin ctab entries. */
static void ctab_reset_funcs(void) {
    for (size_t i = 0; i < CTAB_SIZE; i++) {
        cmdent **pp = &ctab[i];
        while (*pp) {
            cmdent *e = *pp;
            if (e->fn) {
                func_unref(e->fn);
                e->fn = nullptr;
            }
            free(e->path);
            e->path = nullptr;
            if (!e->bi) {
                *pp = e->next;
                free(e);
            } else {
                pp = &e->next;
            }
        }
    }
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size < 2 || size > 512)
        return 0;

    static bool initialized;
    if (!initialized) {
        char *empty_env[] = {nullptr};
        var_init(empty_env);
        exec_init();
        initialized = true;
    }

    unsigned flags = data[0];
    size_t len = size - 1;
    char *src = malloc(len + 1);
    if (!src)
        return 0;
    memcpy(src, data + 1, len);
    src[len] = '\0';

    opt = (options){
        .errexit = (flags & 1u) != 0,
        .nounset = (flags & 2u) != 0,
        .pipefail = (flags & 4u) != 0,
        .noglob = true, /* avoid scanning host filesystem on `*` */
    };
    fuzz_steps = 0;
    exitstatus = 0;
    skip_kind = SKIP_NONE;
    skip_count = 0;
    loop_depth = 0;
    func_depth = 0;
    dot_depth = 0;
    cmd_tested = false;
    func_local_opts = nullptr;
    fl_top = nullptr;

    out1 = (output){.fd = OUT_MEM};
    out2.fd = -1;
    stack_init();
    arena_marker smark = arena_mark(&scratch);
    varscope *top_scope = var_scope;
    varscope fuzz_scope;
    scope_push(&fuzz_scope, true, false);

    char *init_params[] = {"one", "two", "three"};
    params_set(init_params, 3);

    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        (void)eval_string(src, 0);
    }
    exc_handler = prev;

    scope_unwind(top_scope);
    arith_unwind();
    ctab_reset_funcs();
    char *unalias_all[] = {"unalias", "-a", nullptr};
    (void)builtin_unalias(2, unalias_all);
    free(out1.buf);
    out1 = (output){.fd = -1};
    arena_release(&scratch, smark);
    free(src);
    return 0;
}
