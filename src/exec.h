/**
 * @file exec.h
 * @brief Command evaluation, redirection, jobs, traps and builtins.
 * @note The unwind snapshot and the exception handler live in shell.h.
 */
#ifndef ZASH_EXEC_H
#define ZASH_EXEC_H

#include <limits.h>
#include <signal.h>

#include "ast.h"
#include "sys.h"
#include "../include/zash_builtin.h"

/* ---- evaluation (exec.c) --------------------------------------------- */

/**
 * @brief Flags for eval_node().
 */
enum : unsigned {
    EV_EXIT = 1u << 0,   /**< the shell exits after this: exec is allowed */
    EV_TESTED = 1u << 1, /**< status is being tested: errexit does not apply */
};

/**
 * @brief Flags for run_input().
 */
enum : unsigned {
    RI_TOP = 1u << 0,       /**< the main loop: recover from errors if a tty */
    RI_EXEC_LAST = 1u << 1, /**< the last command may replace the shell */
    RI_RECOVER = 1u << 2,   /**< a startup file: recover, but no prompt */
    RI_TESTED = 1u << 3,    /**< eval or `.` being tested: no errexit */
    RI_CACHE = 1u << 4,     /**< eval_string(): offer the parse to its cache */
};

/**
 * @brief Kinds of non-local exit handled without exceptions.
 */
typedef enum skip_type : uint8_t {
    SKIP_NONE,
    SKIP_BREAK,
    SKIP_CONTINUE,
    SKIP_RETURN,
} skip_type;

extern skip_type skip_kind;   /**< a break/continue/return is in progress */
extern int skip_count;        /**< loop levels left for break/continue */
extern bool cmd_tested;       /**< the builtin running has its status tested */
extern bool pure_subshell;    /**< a pure builtin runs in place of a subshell */
extern bool subshell_jobless; /**< running `( )` in the shell: no jobs */
extern unsigned long commands_run; /**< commands run_input() has run */

/**
 * @brief `local -` in the function running: the options to put back when
 * it returns.
 */
typedef struct local_opts {
    bool set;      /**< `local -` was used */
    options saved; /**< the options when it was */
} local_opts;
extern local_opts *func_local_opts; /**< nullptr outside a function */
extern int loop_depth;
extern int func_depth;
extern int dot_depth;
extern pid_t last_bg_pid; /**< $! */

UNITY_STATIC int eval_string(const char *s, unsigned flags);
UNITY_STATIC int eval_string_caught(const char *s, int *caught);
#ifdef ZASH_FUZZ
/* Defined by fuzz/exec.c: true once an input has evaluated too many nodes. */
bool fuzz_step_limit(void);
#endif
UNITY_STATIC int run_input(unsigned flags);
[[nodiscard]] UNITY_STATIC char *cmdsub_run(node *n, size_t *len);
UNITY_STATIC void exec_init(void);
[[noreturn]] UNITY_STATIC void shell_exec(char **argv, char **envp);
[[nodiscard]] UNITY_STATIC int shell_exec_try(char **argv, char **envp);

/* ---- command table --------------------------------------------------- */

/**
 * @brief Builtin properties.
 */
enum : unsigned {
    BI_SPECIAL = 1u << 0, /**< POSIX special builtin */
    BI_PURE = 1u << 1,
    BI_CD = 1u << 2, /**< changes directory state; see builtin_cd_isolated() */
    /** Only writes, through out1 and out2, and never looks at a descriptor:
     *  its redirections of 1 and 2 need not move the shell's own
     *  (run_writer()). */
    BI_WRITER = 1u << 3,
    /** Changes what a command substitution run without a fork cannot put
     *  back (cmdsub_forkless()): job, trap, alias or limit state. */
    BI_FORK = 1u << 4,
    BI_UMASK = 1u << 5,   /**< `umask`: can be passed via SPAWN_SETUMASK */
    BI_DYNAMIC = 1u << 6, /**< dynamically loaded `.so` plugin builtin */
};

/**
 * @brief A builtin command.
 */
typedef struct builtin {
    const char *name;
    int (*fn)(int argc, char **argv);
    unsigned flags;
} builtin;

extern const builtin builtins[];
extern const size_t nbuiltins;

UNITY_STATIC int builtin_invoke(const builtin *bi, int argc, char **argv);
UNITY_STATIC const builtin *cmd_builtin_get(const char *name);
UNITY_STATIC const builtin *cmd_builtin_set(const char *name,
                                            const builtin *bi);
UNITY_STATIC int dynbuiltin_load(const char *path, int nnames, char **names);
UNITY_STATIC int dynbuiltin_unload(int nnames, char **names);
UNITY_STATIC void dynbuiltin_list(void);
UNITY_STATIC void dynbuiltin_each(void (*fn)(const char *, void *), void *arg);

/**
 * @brief A shell function.
 */
typedef struct func {
    node *body;
    arena *arena;
    int refs;
    bool ksh;      /**< defined with `function name { }` */
    bool trace;    /**< `typeset -ft`: trace execution */
    bool autoload; /**< `typeset -fu`: load from FPATH on first call */
    int line;      /**< line of the definition; $FUNC_LINENO counts from it */
} func;

/**
 * @brief What a command name can refer to.
 */
typedef enum cmdkind : uint8_t {
    C_NOTFOUND,
    C_BUILTIN,
    C_FUNC,
    C_EXTERNAL
} cmdkind;

/**
 * @brief The result of looking a command name up.
 */
typedef struct cmdinfo {
    cmdkind kind;
    int err; /**< errno from the PATH search: EACCES is 126, else 127 */
    const builtin *bi;
    func *fn;
    const char *path;
} cmdinfo;

/**
 * @brief Flags for find_command().
 */
enum : unsigned {
    FC_NOFUNC = 1u << 0,  /**< skip functions (the `command` builtin) */
    FC_DEFPATH = 1u << 1, /**< search the default PATH (command -p) */
};

UNITY_STATIC void find_command(const char *name, cmdinfo *ci, unsigned flags,
                               cmdent **known);
UNITY_STATIC void builtin_cd_isolated(int argc, char **argv, int *status);
UNITY_STATIC int builtin_cd_resolve(int argc, char **argv, const char **dir_out,
                                    const char **pwd_out, const char **old_out,
                                    bool *print_out);
UNITY_STATIC int builtin_umask_parse(int argc, char **argv, mode_t *mask_out,
                                     bool *has_mask, bool *symbolic_out);
UNITY_STATIC void builtin_umask_format(mode_t mask, bool symbolic, strbuf *sb);

/** @brief The working directory saved by cwd_save(). */
typedef struct cwdsave {
    int fd;         /**< open on ".", above the script's descriptors */
    bool have_path; /**< path holds getcwd() */
    char *curdir;   /**< the logical directory, on the heap */
    char path[PATH_MAX];
} cwdsave;
UNITY_STATIC void cwd_save(cwdsave *c);
/** @brief The descriptor `read` keeps read-ahead of, or -1 (builtin.c). */
extern int read_ahead_fd;
void read_sync(void);
UNITY_STATIC void read_sync_file(int fd);
UNITY_STATIC void cwd_restore(cwdsave *c);
UNITY_STATIC size_t getopts_pos(void);
UNITY_STATIC void getopts_set_pos(size_t pos);

UNITY_STATIC void forkless_need_fork(void);
UNITY_STATIC bool forkless_active(void);
UNITY_STATIC void forkless_before_cd(void);
UNITY_STATIC void pwd_init(void);
UNITY_STATIC bool func_unset(const char *name);
UNITY_STATIC void func_each(void (*fn)(const char *name, void *arg), void *arg);
UNITY_STATIC bool func_set_attr(const char *name, bool autoload, bool trace,
                                bool clear_trace);
UNITY_STATIC int func_print(const char *name, bool names_only);
UNITY_STATIC void hash_clear(void);
UNITY_STATIC void hash_print(void);
UNITY_STATIC bool is_exec_file(const char *path);
[[nodiscard]] char *path_search(const char *name, const char *path,
                                bool executable);

/* ---- redirection (redir.c) ------------------------------------------- */

/**
 * @brief The data sets a command's redirections write.
 *
 * Each is staged in a file and written when the command has ended
 * (sys_mvs_open_out()).  Only z/OS ever has any.
 */
typedef struct mvs_outs {
    void **v; /**< handles for sys_mvs_close_out() */
    int n;
} mvs_outs;

[[nodiscard]] UNITY_STATIC bool mvs_outs_finish(mvs_outs *o, bool commit);

/**
 * @brief The descriptors a redir_push() replaced, for redir_pop().
 */
typedef struct redirsave {
    struct redirsave *prev;
    int n;
    struct {
        int fd;
        int copy; /**< where the old descriptor was moved; -1 if it was closed
                   */
    } *e;
    mvs_outs outs;
    bool stdin_set; /**< the list redirects descriptor 0, even onto itself */
} redirsave;

extern redirsave *redir_top;

/** redirsave copy: nothing to put back (redir_forget_saved()). */
enum : int { SAVE_FORGOTTEN = -2 };
UNITY_STATIC void redir_forget_saved(void);
extern unsigned fd_open_mask;

[[nodiscard]] UNITY_STATIC bool redir_push(const redir *list, redirsave *sv);
UNITY_STATIC void redir_push_fd(redirsave *sv, int fd, int src);
[[nodiscard]] UNITY_STATIC bool redir_pop(bool keep);
void redir_unwind(redirsave *to);

/**
 * @brief The descriptors a child should start with, expressed without changing
 * the shell's own: child descriptor i is to be the shell's map[i].
 */
typedef struct fdplan {
    int map[SYS_NFD];
    int *temps; /**< descriptors opened for the plan, to close afterwards */
    int ntemps;
    mvs_outs outs;
} fdplan;

UNITY_STATIC void plan_init(fdplan *p, int in, int out);
[[nodiscard]] UNITY_STATIC bool plan_redirs(fdplan *p, const redir *list);
UNITY_STATIC int plan_errfd(const fdplan *p);
UNITY_STATIC void plan_close(fdplan *p);
[[nodiscard]] UNITY_STATIC bool plan_finish(fdplan *p, bool commit);
UNITY_STATIC void plan_apply(fdplan *p);

/* ---- jobs (jobs.c) --------------------------------------------------- */

typedef struct job job;
extern job *job_list;
extern job *job_launching;

/**
 * @brief Child CPU accumulator active during `eval_time()`.
 *
 * Linked onto a stack in jobs.c so nested `time` commands and forked
 * subshells stay isolated.  When sys_wait_rusage_exact() is true (Linux),
 * `wait4()` fills `child_u_us`/`child_s_us` directly per waited child;
 * otherwise (z/OS 3.1, where `BPX4WTE` truncates to 10 ms ticks and omits
 * grandchildren), `eval_time()` diffs `getrusage(RUSAGE_CHILDREN)` and
 * subtracts `excl_u_us`/`excl_s_us` from unrelated `jobs_reap()` reaps.
 */
typedef struct time_scope {
    struct time_scope *prev;
    unsigned long gen;
    long long child_u_us;
    long long child_s_us;
    long long excl_u_us;
    long long excl_s_us;
} time_scope;

UNITY_STATIC void jobs_time_begin(time_scope *ts);
UNITY_STATIC void jobs_time_end(time_scope *ts);

UNITY_STATIC int wait_fg(pid_t pid);
UNITY_STATIC void jobs_add(pid_t pid, const node *n);
UNITY_STATIC void jobs_reap(void);
UNITY_STATIC void jobs_notify(void);
UNITY_STATIC void jobs_forget(void);
UNITY_STATIC int jobs_stopped(void);

UNITY_STATIC bool jc_active(void);
UNITY_STATIC void jc_sync(void);
UNITY_STATIC void jc_exit(void);
UNITY_STATIC int job_tty(void);
[[nodiscard]] UNITY_STATIC job *job_begin(const node *n, bool fg);
UNITY_STATIC pid_t job_launch_pgid(void);
UNITY_STATIC void job_child_setup(void);
UNITY_STATIC void job_add_proc(job *j, pid_t pid);
UNITY_STATIC int job_wait_fg(job *j);
UNITY_STATIC int job_status_of(const job *j, pid_t pid);
UNITY_STATIC void job_release(job *j);
UNITY_STATIC void job_end_bg(job *j);
UNITY_STATIC int job_signal(const char *spec, int sig);

UNITY_STATIC int builtin_wait(int argc, char **argv);
UNITY_STATIC int builtin_jobs(int argc, char **argv);
UNITY_STATIC int builtin_fg(int argc, char **argv);
UNITY_STATIC int builtin_bg(int argc, char **argv);

/* ---- unparse.c ------------------------------------------------------- */

UNITY_STATIC char *node_text(const node *n);

/*
 * Unwinding: the unwind snapshot and exc_catch() live in shell.h, and the
 * exception itself is raised by exc_raise() in util.c.
 */

/* ---- traps (trap.c) -------------------------------------------------- */

extern volatile sig_atomic_t trap_pending;
extern bool trap_err_set;
extern int trap_status; /**< `$?` before the running trap action, or -1 */
extern bool trap_debug_set;
UNITY_STATIC void trap_jobctl(bool on);
UNITY_STATIC void trap_note(int sig);
UNITY_STATIC void trap_run_err(void);
UNITY_STATIC void trap_run_debug(void);
UNITY_STATIC void trap_push_func(char **saved_exit, char **saved_err);
UNITY_STATIC void trap_pop_func(char *saved_exit, char *saved_err,
                                bool run_exit);

UNITY_STATIC void trap_init(void);
void trap_poll(void);
UNITY_STATIC bool trap_can_run(void);

/** What trap_wait_begin() changed, for trap_wait_end() to put back. */
typedef struct trap_wait {
    sigset_t old;    /**< the signal mask from before */
    sigset_t asleep; /**< the mask to sleep with: SIGCHLD gets through */
    bool chld;       /**< SIGCHLD was given a handler */
} trap_wait;

[[nodiscard]] UNITY_STATIC bool trap_wait_begin(trap_wait *w);
UNITY_STATIC void trap_wait_end(const trap_wait *w);
UNITY_STATIC void trap_reset_child(void);
UNITY_STATIC void trap_reset_exec(void);
UNITY_STATIC void trap_sig_default(int sig);
UNITY_STATIC bool trap_after_last(void);
UNITY_STATIC void trap_run_exit(void);
UNITY_STATIC void trap_async_ignore(void);
extern int redir_interrupted;
UNITY_STATIC int redir_fail_status(void); /**< see eval_background() */
UNITY_STATIC const sigset_t *trap_spawn_defaults(void);
UNITY_STATIC int builtin_trap(int argc, char **argv);
UNITY_STATIC int builtin_kill(int argc, char **argv);

/* ---- builtins in their own files ------------------------------------- */

UNITY_STATIC int builtin_test(int argc, char **argv);
UNITY_STATIC bool test_unary(char op, const char *arg);
UNITY_STATIC bool test_files(const char *a, char op, const char *b);
UNITY_STATIC int eval_cond(const cond *c);
UNITY_STATIC int builtin_printf(int argc, char **argv);
UNITY_STATIC int builtin_command(int argc, char **argv);
UNITY_STATIC int builtin_exec(int argc, char **argv);
UNITY_STATIC int builtin_read_reply(void);
UNITY_STATIC int builtin_print(int argc, char **argv);
UNITY_STATIC int builtin_whence(int argc, char **argv);
UNITY_STATIC int builtin_setvar(int argc, char **argv);
UNITY_STATIC int builtin_typeset(int argc, char **argv);
UNITY_STATIC int builtin_let(int argc, char **argv);
UNITY_STATIC int builtin_ulimit(int argc, char **argv);
MVS_STATIC int builtin_tag(int argc, char **argv);
MVS_STATIC int builtin_alloc(int argc, char **argv);
MVS_STATIC int builtin_free(int argc, char **argv);
MVS_STATIC int builtin_withdd(int argc, char **argv);
MVS_STATIC int builtin_steplib(int argc, char **argv);
MVS_STATIC int builtin_sysinfo(int argc, char **argv);
UNITY_STATIC int builtin_fc(int argc, char **argv);
UNITY_STATIC int builtin_alias(int argc, char **argv);
UNITY_STATIC int builtin_unalias(int argc, char **argv);
UNITY_STATIC void describe_line(const char *name, const char *what,
                                const char *terse, bool verbose);
UNITY_STATIC bool describe_in_shell(const char *name, bool verbose, bool all,
                                    unsigned flags, cmdinfo *ci);
UNITY_STATIC int describe_command(const char *name, bool verbose,
                                  unsigned flags);
UNITY_STATIC void getopts_reset(const char *value);
UNITY_STATIC bool out_escaped(output *o, const char *s, bool echo_style);

#endif
