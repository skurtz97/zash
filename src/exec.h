/*
 * exec.h: command evaluation, redirection, jobs, traps and builtins.
 */
#ifndef ZASH_EXEC_H
#define ZASH_EXEC_H

#include <signal.h>

#include "ast.h"
#include "sys.h"
#include "var.h"

/* ---- evaluation (exec.c) --------------------------------------------- */

enum : unsigned {
    EV_EXIT = 1u << 0,   /* the shell exits after this: exec is allowed */
    EV_TESTED = 1u << 1, /* status is being tested: errexit does not apply */
};

enum : unsigned {
    RI_TOP = 1u << 0,       /* the main loop: recover from errors if a tty */
    RI_EXEC_LAST = 1u << 1, /* the last command may replace the shell */
};

enum skip : unsigned char { SKIP_NONE, SKIP_BREAK, SKIP_CONTINUE, SKIP_RETURN };

extern enum skip skip_kind; /* a break/continue/return is in progress */
extern int skip_count;      /* loop levels left for break/continue */
extern int loop_depth;
extern int func_depth;
extern int dot_depth;
extern pid_t last_bg_pid; /* $! */

int eval_node(struct node *n, unsigned flags);
int eval_string(const char *s, unsigned flags);
int run_input(unsigned flags);
char *cmdsub_run(struct node *n, size_t *len);
void exec_init(void);
[[noreturn]] void shell_exec(char **argv, char **envp);

/* ---- command table --------------------------------------------------- */

enum : unsigned {
    BI_SPECIAL = 1u << 0, /* POSIX special builtin */
    BI_PURE = 1u << 1,    /* only writes to out1/out2: safe to run in the
                             shell in place of a subshell */
};

struct builtin {
    const char *name;
    int (*fn)(int argc, char **argv);
    unsigned flags;
};

extern const struct builtin builtins[];
extern const size_t nbuiltins;

struct func {
    struct node *body;
    struct arena *arena;
    int refs;
};

enum cmdkind : unsigned char { C_NOTFOUND, C_BUILTIN, C_FUNC, C_EXTERNAL };

struct cmdinfo {
    enum cmdkind kind;
    const struct builtin *bi;
    struct func *fn;
    const char *path;
};

enum : unsigned {
    FC_NOFUNC = 1u << 0,  /* skip functions (the `command` builtin) */
    FC_DEFPATH = 1u << 1, /* search the default PATH (command -p) */
};

void find_command(const char *name, struct cmdinfo *ci, unsigned flags);
void func_define(const char *name, struct node *body, struct arena *arena);
bool func_unset(const char *name);
void hash_clear(void);
void hash_print(void);
char *path_search(const char *name, const char *path, bool executable);
int call_function(struct func *fn, int argc, char **argv, unsigned flags);

/* ---- redirection (redir.c) ------------------------------------------- */

struct redirsave {
    struct redirsave *prev;
    int n;
    struct {
        int fd;
        int copy; /* where the old descriptor was moved; -1 if it was closed */
    } *e;
};

extern struct redirsave *redir_top;
extern unsigned fd_open_mask;

[[nodiscard]] bool redir_push(const struct redir *list, struct redirsave *sv);
void redir_push_fd(struct redirsave *sv, int fd, int src);
void redir_pop(bool keep);
void redir_unwind(struct redirsave *to);

/*
 * The descriptors a child should start with, expressed without changing
 * the shell's own: child descriptor i is to be the shell's map[i].
 */
struct fdplan {
    int map[SYS_NFD];
    int *temps; /* descriptors opened for the plan, to close afterwards */
    int ntemps;
};

void plan_init(struct fdplan *p, int in, int out);
[[nodiscard]] bool plan_redirs(struct fdplan *p, const struct redir *list);
void plan_close(struct fdplan *p);
void plan_apply(struct fdplan *p);

/* ---- processes (exec.c) ---------------------------------------------- */

pid_t fork_shell(void);
int wait_fg(pid_t pid);
void jobs_add(pid_t pid);
void jobs_reap(void);
int jobs_wait(pid_t pid);
int jobs_wait_all(void);

/* ---- unwinding ------------------------------------------------------- */

/* State that an exception handler must put back before continuing. */
struct unwind {
    struct varscope *scope;
    struct redirsave *redir;
    struct input *input;
};

void unwind_save(struct unwind *u);
void unwind_restore(const struct unwind *u);

/* ---- traps (trap.c) -------------------------------------------------- */

extern volatile sig_atomic_t trap_pending;

void trap_init(void);
void trap_poll(void);
void trap_reset_child(void);
bool trap_has_exit(void);
void trap_run_exit(void);
const sigset_t *trap_spawn_defaults(void);
int builtin_trap(int argc, char **argv);
int builtin_kill(int argc, char **argv);

/* ---- builtins in their own files ------------------------------------- */

int builtin_test(int argc, char **argv);
int builtin_printf(int argc, char **argv);
int builtin_command(int argc, char **argv);
int builtin_exec(int argc, char **argv);
int describe_command(const char *name, bool verbose);
void getopts_reset(const char *value);
bool out_escaped(struct output *o, const char *s, bool echo_style);

#endif
