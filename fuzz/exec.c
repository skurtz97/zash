/**
 * @file exec.c
 * @brief libFuzzer target for the core AST evaluator (src/exec.c) together
 *        with parsing, expansion, arithmetic, `[[ ]]`, and the real
 *        builtins (src/builtin.c and friends) that are safe to run in-process,
 *        under ASan/UBSan/LSan.
 *
 * Process creation (`fork`, `execve`, `sys_spawn`) and filesystem redirections
 * are stubbed so every input executes in-process with zero disk or process
 * side effects, and `fuzz_step_limit()` caps node evaluations to prevent hangs.
 */
#define ZASH_FUZZ 1

#include <errno.h>
#include <sanitizer/allocator_interface.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#include "../src/exec.c"

/*
 * The real builtins.  builtin.c's own table is renamed out of the way; the
 * harness's table below lists the builtins that are safe to run inside the
 * fuzzer, so the evaluator is fuzzed with the code it really runs.  Left
 * out: anything that changes the fuzzer process itself (cd and the
 * directory stack, exec, trap, ulimit, umask), reads its stdin (read),
 * needs jobs or a terminal (bg, fg, jobs, kill, wait, bind, complete, fc),
 * searches the disk (hash), the z/OS-only builtins, and `builtin`, which
 * would reach the omitted ones through builtin.c's full table.
 */
extern const builtin builtin_c_table[];
extern const size_t builtin_c_count;
#define builtins builtin_c_table
#define nbuiltins builtin_c_count
#include "../src/builtin.c"
#undef builtins
#undef nbuiltins

const builtin builtins[] = {
    {".", b_dot, BI_SPECIAL},
    {":", b_true, BI_SPECIAL | BI_PURE | BI_WRITER},
    {"[", builtin_test, BI_PURE},
    {"alias", builtin_alias, BI_FORK},
    {"autoload", builtin_typeset, BI_FORK},
    {"break", b_break, BI_SPECIAL},
    {"command", builtin_command, 0},
    {"continue", b_continue, BI_SPECIAL},
    {"echo", b_echo, BI_PURE | BI_WRITER},
    {"eval", b_eval, BI_SPECIAL},
    {"exit", b_exit, BI_SPECIAL},
    {"export", b_export, BI_SPECIAL},
    {"false", b_false, BI_PURE | BI_WRITER},
    {"functions", builtin_typeset, 0},
    {"getopts", b_getopts, 0},
    {"integer", builtin_typeset, 0},
    {"let", builtin_let, 0},
    {"local", b_local, 0},
    {"print", builtin_print, BI_PURE | BI_WRITER},
    {"printf", builtin_printf, BI_PURE | BI_WRITER},
    {"pwd", b_pwd, BI_PURE | BI_WRITER},
    {"readonly", b_readonly, BI_SPECIAL},
    {"return", b_return, BI_SPECIAL},
    {"set", b_set, BI_SPECIAL},
    {"setvar", builtin_setvar, 0},
    {"shift", b_shift, BI_SPECIAL},
    {"test", builtin_test, BI_PURE},
    {"times", b_times, BI_SPECIAL},
    {"true", b_true, BI_PURE | BI_WRITER},
    {"type", b_type, BI_PURE | BI_WRITER},
    {"typeset", builtin_typeset, 0},
    {"unalias", builtin_unalias, BI_FORK},
    {"unset", b_unset, BI_SPECIAL},
    {"whence", builtin_whence, BI_PURE | BI_WRITER},
};
const size_t nbuiltins = ARRAY_LEN(builtins);

static unsigned fuzz_steps;
static size_t fuzz_heap; /* bytes allocated when this input began */

/*
 * A step count alone does not bound memory: `x=$x$x` doubles at each step.
 * An input that has allocated a mebibyte has gone far enough.
 */
bool fuzz_step_limit(void) {
    return ++fuzz_steps > 256u ||
           __sanitizer_get_current_allocated_bytes() > fuzz_heap + (1u << 20);
}

/* ---- minimal globals and stubs --------------------------------------- */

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
int sys_pipe(int fd[2]) {
    (void)fd;
    errno = EMFILE;
    return -1;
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
int sys_dynalloc(const char *request, char *msg, size_t msglen) {
    (void)request;
    (void)msg;
    (void)msglen;
    return -1;
}
[[noreturn]] void exit_shell(int status) {
    exitstatus = status;
    exc_raise(EXC_EXIT);
}

static arena_marker builtins_mark; /* cmd_arena with only the builtins in it */

/**
 * @brief Drop all functions, cached paths, and non-builtin ctab entries.
 *
 * The shell never frees an entry: they are in cmd_arena, which goes back to
 * where it was before this input.
 */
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
            } else {
                pp = &e->next;
            }
        }
    }
    arena_release(&cmd_arena, builtins_mark);
}

/** @brief Fuzzer entry point. */
/**
 * @brief Stop if an entry of the table above no longer matches builtin.c's:
 *        same function and flags, so the two cannot drift apart unseen.
 */
static void check_table(void) {
    for (size_t i = 0; i < nbuiltins; i++) {
        size_t k = 0;
        while (k < builtin_c_count &&
               strcmp(builtin_c_table[k].name, builtins[i].name))
            k++;
        if (k == builtin_c_count || builtin_c_table[k].fn != builtins[i].fn ||
            builtin_c_table[k].flags != builtins[i].flags) {
            fprintf(stderr, "fuzz-exec: builtin %s differs from builtin.c\n",
                    builtins[i].name);
            abort();
        }
    }
}

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size < 2 || size > 512)
        return 0;

    static bool initialized;
    if (!initialized) {
        check_table();
        char *empty_env[] = {nullptr};
        var_init(empty_env);
        exec_init();
        builtins_mark = arena_mark(&cmd_arena);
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
    /* $_ outlives an input; release a large buffer from the previous one
     * before sampling the heap baseline. */
    var_fuzz_reset_last_arg();
    var_set("_", "", 0);
    fuzz_steps = 0;
    fuzz_heap = __sanitizer_get_current_allocated_bytes();
    cur_lineno = 0;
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
