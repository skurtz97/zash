/**
 * @file exec.c
 * @brief The evaluator.
 *
 * The guiding rule (see DESIGN.md, "Process creation"): do the work in the
 * shell when the language allows it, create a process with spawn() when
 * one is needed, and fork() only when a copy of the shell itself is
 * required.  Everything a spawned child needs is prepared here in the
 * parent: its arguments, its environment and a plan for its descriptors.
 */
#include "exec.h"
#include "var.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

#include "expand.h"
#include "interact.h"
#include "parser.h"
#include "sys.h"
#include "vector.h"

/* POSIX may leave PIPE_BUF undefined when the limit varies by file (z/OS
   does); _POSIX_PIPE_BUF is the guaranteed minimum. */
#ifndef PIPE_BUF
#define PIPE_BUF _POSIX_PIPE_BUF
#endif

skip_type skip_kind;
int skip_count;
bool cmd_tested;
local_opts *func_local_opts;
int loop_depth;
int func_depth;
int dot_depth;
/**
 * @brief How deep functions, and separately `eval` and `.`, may nest.
 *
 * ksh93's limit.  The stack check (stack_low()) stays underneath, for a
 * small stack and for the recursion that is not counted.
 */
static constexpr int NEST_MAX = 1024;
/** @brief run_input() levels in progress: `eval`, `.`, scripts. */
static int input_depth;
long stat_spawns;
long stat_forks;
bool in_subshell;

/**
 * @brief A command substitution ran while the current command was expanded.
 */
static bool cmdsub_ran;
/**
 * @brief Its exit status: the status of a command that is only assignments.
 */
static int cmdsub_status;

/**
 * @brief A command substitution being run without a fork (cmdsub_forkless()).
 *
 * Its subshell is the shell itself, with what it changes put back at the
 * end.  What cannot be put back (forkless_need_fork()) forks the subshell
 * there and then: the child carries on from that point, and the shell
 * unwinds to here and collects the child's output after its own.
 */
typedef struct forkless {
    struct forkless *prev; /**< the substitution this one runs inside */
    jmploc jl;             /**< where the shell unwinds to */
    bool child;            /**< this process is the subshell forked off */
    pid_t pid;             /**< in the shell: that subshell */
    int rd;                /**< in the shell: its output, or -1 */
    bool cwd_saved;        /**< `cd` ran: cwd holds where the shell was */
    cwdsave cwd;
} forkless;

static int eval_node(node *n, unsigned flags);

/** @brief The innermost forkless substitution, or nullptr. */
static forkless *fl_top;

/* ---- command table --------------------------------------------------- */

/**
 * @brief Number of buckets in the command table.
 */
static constexpr size_t CTAB_SIZE = 256;
/**
 * @brief PATH used by `command -p` and when PATH is unset.
 */
static const char default_path[] = "/bin:/usr/bin";

/**
 * @brief One name in the command table.
 *
 * One hash table answers "what is this command name?": it holds builtins,
 * functions and the paths of external commands already found in PATH.
 */
struct cmdent {
    struct cmdent *next;
    const builtin *bi;
    func *fn;
    char *path;
    unsigned hash; /**< full hash of name: rules out collisions cheaply */
    char name[];
};

static cmdent *ctab[CTAB_SIZE];
static arena cmd_arena; /**< the entries, which are never freed */

/**
 * @brief Find a name in the command table.
 * @param name   Command name.
 * @param create Add an empty entry if it is not there.
 * @return The entry, or nullptr.
 */
static cmdent *cmd_lookup(const char *name, bool create) {
    unsigned h = 5381;
    for (const char *p = name; *p; p++)
        h = h * 33 + (unsigned char)*p;
    cmdent **bucket = &ctab[h % CTAB_SIZE];
    for (cmdent *e = *bucket; e; e = e->next) {
        if (e->hash == h && streq(e->name, name))
            return e;
    }
    if (!create)
        return nullptr;
    size_t len = strlen(name) + 1;
    cmdent *e = arena_alloc(&cmd_arena, sizeof *e + len);
    *e = (cmdent){.next = *bucket, .hash = h};
    memcpy(e->name, name, len);
    *bucket = e;
    return e;
}

/**
 * @brief Forget every remembered command path (`hash -r`, or PATH changed).
 */
UNITY_STATIC void hash_clear(void) {
    for (size_t i = 0; i < CTAB_SIZE; i++) {
        for (cmdent *e = ctab[i]; e; e = e->next) {
            free(e->path);
            e->path = nullptr;
        }
    }
}

/**
 * @brief Print the remembered command paths (`hash`).
 */
UNITY_STATIC void hash_print(void) {
    for (size_t i = 0; i < CTAB_SIZE; i++) {
        for (const cmdent *e = ctab[i]; e; e = e->next) {
            if (e->path)
                out_printf(&out1, "%s\n", e->path);
        }
    }
}

/**
 * @brief Add a difference of two timevals, in microseconds, to a total.
 */
static long long tv_diff(struct timeval a, struct timeval b) {
    return (long long)(b.tv_sec - a.tv_sec) * 1000000 +
           (long long)(b.tv_usec - a.tv_usec);
}

/**
 * @brief Print one line of `time` output.
 * @param label "real", "user" or "sys".
 * @param us    The time in microseconds.
 * @param posix `-p`: seconds with two decimals. Else `0m0.000s`.
 */
static void put_time(const char *label, long long us, bool posix) {
    if (us < 0)
        us = 0;
    if (posix)
        out_printf(&out2, "%s %lld.%02lld", label, us / 1000000,
                   us % 1000000 / 10000);
    else
        out_printf(&out2, "%s\t%lldm%lld.%03llds", label, us / 60000000,
                   us / 1000000 % 60, us % 1000000 / 1000);
}

/**
 * @brief Run `time pipeline` and report where the time went.
 *
 * The report goes to standard error after the pipeline finishes:
 *
 *     real    0m1.204s
 *     user    0m0.310s  (shell 0m0.010s, children 0m0.300s)
 *     sys     0m0.052s  (shell 0m0.002s, children 0m0.050s)
 *
 * The split is what an external `time` cannot give: CPU the shell itself
 * used (builtins, expansion, loops) against CPU used by the processes it
 * ran, which is the first question when a script costs too much.  With
 * `-p` the three POSIX lines are printed and nothing else.
 *
 * @param n     The N_TIME node.
 * @param flags Evaluation flags for the pipeline. `EV_EXIT` is dropped
 *              because the shell must survive to print the report.
 * @return Status of the pipeline (0 if there is none).
 */
static int eval_time(const node *n, unsigned flags) {
    struct rusage s0;
    struct rusage c0 = {};
    struct rusage s1;
    struct rusage c1 = {};
    struct timeval t0;
    struct timeval t1;
    bool exact_wait = sys_wait_rusage_exact();
    time_scope ts = {};
    jmploc jl;
    jmploc *prev = exc_handler;
    volatile int caught = 0;
    volatile int status = 0;

    getrusage(RUSAGE_SELF, &s0);
    if (!exact_wait)
        getrusage(RUSAGE_CHILDREN, &c0);
    gettimeofday(&t0, nullptr);
    jobs_time_begin(&ts);
    if (setjmp(jl.buf)) {
        caught = exc_code;
    } else {
        exc_catch(&jl);
        if (n->u.time.body)
            status = eval_node(n->u.time.body, flags & ~EV_EXIT);
    }
    exc_handler = prev;
    jobs_time_end(&ts);
    if (caught)
        exc_raise(caught);
    gettimeofday(&t1, nullptr);
    getrusage(RUSAGE_SELF, &s1);
    if (!exact_wait)
        getrusage(RUSAGE_CHILDREN, &c1);
    bool posix = n->u.time.posix;
    long long self[2] = {
        tv_diff(s0.ru_utime, s1.ru_utime),
        tv_diff(s0.ru_stime, s1.ru_stime),
    };
    long long kids[2];
    if (exact_wait) {
        kids[0] = ts.child_u_us;
        kids[1] = ts.child_s_us;
    } else {
        kids[0] = tv_diff(c0.ru_utime, c1.ru_utime) - ts.excl_u_us;
        kids[1] = tv_diff(c0.ru_stime, c1.ru_stime) - ts.excl_s_us;
    }
    static const char *const label[2] = {"user", "sys"};
    out_flush(&out1);
    put_time("real", tv_diff(t0, t1), posix);
    out_putc(&out2, '\n');
    for (int i = 0; i < 2; i++) {
        put_time(label[i], self[i] + kids[i], posix);
        if (!posix) {
            put_time("  (shell", self[i], true);
            put_time("s, children", kids[i], true);
            out_puts(&out2, "s)");
        }
        out_putc(&out2, '\n');
    }
    out_flush(&out2);
    return status;
}

/**
 * @brief Is this byte allowed in an MVS job name?
 */
static bool jobname_char(char c) {
    return (c >= 'A' && c <= 'I') || (c >= 'J' && c <= 'R') ||
           (c >= 'S' && c <= 'Z') || (c >= '0' && c <= '9') || c == '@' ||
           c == '#' || c == '$';
}

/**
 * @brief Does an environment vector define a variable?
 * @param envp The vector.
 * @param name The name followed by `=`.
 */
static bool env_has(char **envp, const char *name) {
    size_t n = strlen(name);
    for (; *envp; envp++) {
        if (!simd_strncmp(*envp, name, n))
            return true;
    }
    return false;
}

/**
 * @brief Does an environment vector contain an exact `NAME=VALUE` entry?
 */
static bool env_is(char **envp, const char *entry) {
    for (; *envp; envp++) {
        if (streq(*envp, entry))
            return true;
    }
    return false;
}

/**
 * @brief Format an MVS job name (1..8 upper-case characters) from `argv[0]`.
 *
 * Used by `set -o jobnames` with `__spawn2()`'s `SPAWN_SETJOBNAME`, so that
 * each command is visible under its own name in SDSF, SMF type 30 records
 * and WLM classification without mutating the child's environment vector.
 *
 * @param name `argv[0]`.
 * @param out  Buffer of at least 9 bytes.
 * @return `out` if at least one valid character was written, else nullptr.
 */
static const char *zos_jobname(const char *name, char out[9]) {
    const char *base = simd_strrchr(name, '/');
    base = base ? base + 1 : name;
    char *p = out;
    for (; *base && p - out < 8; base++) {
        char c = (char)toupper((unsigned char)*base);
        if (!jobname_char(c) || (p == out && c >= '0' && c <= '9'))
            continue;
        *p++ = c;
    }
    *p = '\0';
    return p > out ? out : nullptr;
}

/**
 * @brief Add `_BPX_SHAREAS=YES` to a foreground command's environment when
 *        `set -o shareas` is on and the user did not set `_BPX_SHAREAS`.
 *
 * Background commands and pipeline stages are left alone: they outlive or
 * run beside the shell, and a shared address space serialises storage and
 * is torn down with its owner.  A variable the user has exported, or given
 * on the command itself, is never overridden.
 *
 * @param envp The command's environment.
 * @return The environment to use, in scratch memory.
 */
static char **zos_environ(char **envp) {
    if (env_has(envp, "_BPX_SHAREAS="))
        return envp;
    static char shareas[] = "_BPX_SHAREAS=YES";
    size_t n = 0;
    while (envp[n])
        n++;
    char **env = arena_alloc(&scratch, (n + 2) * sizeof *env);
    memcpy(env, envp, n * sizeof *env);
    env[n] = shareas;
    env[n + 1] = nullptr;
    return env;
}

/**
 * @brief PATH hook: remembered paths are no longer valid.
 */
static void path_changed([[maybe_unused]] const char *value) {
    hash_clear();
}

/**
 * @brief Is `path` a regular file (or z/OS external link) the shell may
 * execute?
 */
UNITY_STATIC bool is_exec_file(const char *path) {
    struct stat st;
    if (stat(path, &st) == 0)
        return S_ISREG(st.st_mode) && access(path, X_OK) == 0;
    return SYS_MVS && sys_is_extlink(path);
}

/**
 * @brief Search a path list for a file.
 * @param name       File name without a slash.
 * @param path       Colon-separated directories.
 * @param executable Require a regular file with execute permission.
 * @return The full path in scratch memory, or nullptr.  errno is EACCES
 *         when a file was found but is not a runnable regular file, and
 *         ENOENT when nothing matched (the caller reports 126 or 127).
 */
char *path_search(const char *name, const char *path, bool executable) {
    bool denied = false;
    size_t nlen = strlen(name);
    for (const char *p = path;;) {
        const char *colon = simd_strchr(p, ':');
        size_t dlen = colon ? (size_t)(colon - p) : strlen(p);
        char *full = arena_alloc(&scratch, dlen + nlen + 2);
        if (dlen) {
            memcpy(full, p, dlen);
            full[dlen] = '/';
            memcpy(full + dlen + 1, name, nlen + 1);
        } else {
            memcpy(full, name, nlen + 1);
        }
        struct stat st;
        if (SYS_MVS && executable) {
            if (lstat(full, &st) == 0) {
                if (S_ISREG(st.st_mode) && access(full, X_OK) == 0)
                    return full;
                if (S_ISLNK(st.st_mode)) {
                    if (sys_is_extlink(full))
                        return full;
                    if (stat(full, &st) == 0) {
                        if (S_ISREG(st.st_mode) && access(full, X_OK) == 0)
                            return full;
                        denied = true;
                    }
                } else {
                    denied = true;
                }
            }
        } else if (stat(full, &st) == 0) {
            if (S_ISREG(st.st_mode) && (!executable || access(full, X_OK) == 0))
                return full;
            denied = true;
        }
        if (!colon) {
            errno = denied ? EACCES : ENOENT;
            return nullptr;
        }
        p = colon + 1;
    }
}

/**
 * @brief PATH from a `PATH=... command` prefix, used for that one lookup.
 */
static const char *path_override;

/**
 * @brief The slow half of find_command(): the name is not a builtin, a
 *        function or a remembered path, so search `PATH`, then `FPATH`.
 */
static NOINLINE void find_in_path(const char *name, cmdinfo *ci,
                                  unsigned flags) {
    cmdent *e;
    const char *path = (flags & FC_DEFPATH) ? default_path
                       : path_override      ? path_override
                                            : var_get("PATH");
    char *full = path_search(name, path ? path : default_path, true);
    if (!full) {
        int saved_err = errno;
        if (!(flags & (FC_NOFUNC | FC_DEFPATH)) && is_name(name)) {
            const char *fpath = var_get("FPATH");
            if (fpath && *fpath && path_search(name, fpath, false)) {
                func_set_attr(name, true, false, false);
                e = cmd_lookup(name, false);
                if (e && e->fn) {
                    ci->kind = C_FUNC;
                    ci->fn = e->fn;
                    return;
                }
            }
        }
        ci->err = saved_err;
        return;
    }
    ci->kind = C_EXTERNAL;
    ci->path = full;
    if (!(flags & FC_DEFPATH) && !path_override) {
        e = cmd_lookup(name, true);
        e->path = xstrdup(full);
        ci->path = e->path;
    }
}

/**
 * @brief Say what a name's entry in the command table makes it.
 * @return false if it has to be looked for in PATH.
 */
static inline bool command_of(const cmdent *e, cmdinfo *ci, unsigned flags) {
    if (e->bi && (e->bi->flags & BI_SPECIAL)) {
        ci->kind = C_BUILTIN;
        ci->bi = e->bi;
    } else if (e->fn && !(flags & FC_NOFUNC)) {
        ci->kind = C_FUNC;
        ci->fn = e->fn;
    } else if (e->bi) {
        ci->kind = C_BUILTIN;
        ci->bi = e->bi;
    } else if (e->path && !(flags & FC_DEFPATH) && !path_override) {
        ci->kind = C_EXTERNAL;
        ci->path = e->path;
    } else {
        return false;
    }
    return true;
}

/** @brief find_command() for a name whose entry is not known, or does not
 *         say. */
static NOINLINE void find_unknown(const char *name, cmdinfo *ci, unsigned flags,
                                  cmdent **known) {
    if (!known || !*known) {
        if (simd_strchr(name, '/')) {
            ci->kind = C_EXTERNAL;
            ci->path = name;
            return;
        }
        cmdent *e = cmd_lookup(name, false);
        if (known)
            *known = e;
        if (e && command_of(e, ci, flags))
            return;
    }
    find_in_path(name, ci, flags);
}

/**
 * @brief Work out what a command name refers to.
 *
 * Order: special builtins, functions, regular builtins, then PATH.  A path
 * found in PATH is remembered for next time.
 *
 * @param name  The command name.
 * @param ci    Receives the answer.
 * @param flags FC_NOFUNC to skip functions, FC_DEFPATH to search the
 *              default PATH.
 * @param known Where the caller keeps the entry of this name, or nullptr.
 */
UNITY_STATIC void find_command(const char *name, cmdinfo *ci, unsigned flags,
                               cmdent **known) {
    *ci = (cmdinfo){.kind = C_NOTFOUND};
    if (known && *known && command_of(*known, ci, flags))
        return;
    find_unknown(name, ci, flags, known);
}

/**
 * @brief Drop a reference to a function body, freeing it with the last one.
 */
static void func_unref(func *fn) {
    if (--fn->refs == 0) {
        if (fn->arena)
            arena_unref(fn->arena);
        free(fn);
    }
}

/**
 * @brief Define (or redefine) a function.
 * @param name  Its name.
 * @param body  Its body.
 * @param owner Arena that owns the body. A reference is taken.
 * @param ksh   True when defined with `function name { }`.
 * @param line  Line of the definition.
 */
static void func_define(const char *name, node *body, arena *owner, bool ksh,
                        int line) {
    cmdent *e = cmd_lookup(name, true);
    bool trace = e->fn ? e->fn->trace : false;
    if (e->fn)
        func_unref(e->fn);
    e->fn = xmalloc(sizeof *e->fn);
    *e->fn = (func){body, owner, 1, ksh, trace, false, line};
    owner->refs++;
}

/**
 * @brief Set ksh88 function attributes (`typeset -fu`, `typeset -ft`, `+ft`).
 * @return true on success, false if tracing a non-existent function.
 */
UNITY_STATIC bool func_set_attr(const char *name, bool autoload, bool trace,
                                bool clear_trace) {
    cmdent *e = cmd_lookup(name, autoload);
    if (!e)
        return false;
    if (!e->fn) {
        if (!autoload)
            return false;
        e->fn = xmalloc(sizeof *e->fn);
        *e->fn =
            (func){nullptr, nullptr, 1, true, trace && !clear_trace, true, 0};
        return true;
    }
    if (autoload && !e->fn->body)
        e->fn->autoload = true;
    if (trace)
        e->fn->trace = true;
    if (clear_trace)
        e->fn->trace = false;
    return true;
}

/**
 * @brief Print one function definition (or just its name) for `typeset -f`.
 */
static void print_one_func(const char *name, const func *fn, bool names_only) {
    if (names_only) {
        out_printf(&out1, "%s\n", name);
        return;
    }
    if (fn->autoload && !fn->body) {
        out_printf(&out1, "typeset -fu %s\n", name);
        return;
    }
    char *body = node_text(fn->body);
    if (fn->ksh)
        out_printf(&out1, "function %s %s\n", name, body);
    else
        out_printf(&out1, "%s() %s\n", name, body);
    free(body);
}

/**
 * @brief Print one or all functions for `typeset -f` / `typeset +f`.
 * @param name       Function name, or nullptr for all functions.
 * @param names_only True for `typeset +f` (names only).
 * @return 0 on success, 1 if `name` was not found.
 */
UNITY_STATIC int func_print(const char *name, bool names_only) {
    if (name) {
        cmdent *e = cmd_lookup(name, false);
        if (!e || !e->fn)
            return 1;
        print_one_func(name, e->fn, names_only);
        return 0;
    }
    for (size_t i = 0; i < CTAB_SIZE; i++) {
        for (const cmdent *e = ctab[i]; e; e = e->next) {
            if (e->fn)
                print_one_func(e->name, e->fn, names_only);
        }
    }
    return 0;
}

/**
 * @brief Call a function for the name of every shell function.
 * @param fn  Callback.
 * @param arg Passed through to the callback.
 */
UNITY_STATIC void func_each(void (*fn)(const char *name, void *arg),
                            void *arg) {
    for (size_t i = 0; i < CTAB_SIZE; i++) {
        for (const cmdent *e = ctab[i]; e; e = e->next) {
            if (e->fn)
                fn(e->name, arg);
        }
    }
}

/**
 * @brief Remove a function.
 * @return false if there was none.
 */
UNITY_STATIC bool func_unset(const char *name) {
    cmdent *e = cmd_lookup(name, false);
    if (!e || !e->fn)
        return false;
    func_unref(e->fn);
    e->fn = nullptr;
    return true;
}

/**
 * @brief Fill the command table with the builtins and attach variable hooks.
 */
UNITY_STATIC void exec_init(void) {
    for (size_t i = 0; i < nbuiltins; i++)
        cmd_lookup(builtins[i].name, true)->bi = &builtins[i];
    var_find("PATH", 4, true)->hook = path_changed;
    var_find("OPTIND", 6, true)->hook = getopts_reset;
}

/** @brief Look up a builtin currently registered in the command table. */
UNITY_STATIC const builtin *cmd_builtin_get(const char *name) {
    const cmdent *e = cmd_lookup(name, false);
    return e ? e->bi : nullptr;
}

/** @brief Install or replace a builtin in the command table; returns prior. */
UNITY_STATIC const builtin *cmd_builtin_set(const char *name,
                                            const builtin *bi) {
    cmdent *e = cmd_lookup(name, bi != nullptr);
    if (!e)
        return nullptr;
    const builtin *prev = e->bi;
    e->bi = bi;
    return prev;
}

/* ---- processes ------------------------------------------------------- */

/**
 * @brief fork() a copy of the shell, returning -1 on failure without raising.
 */
static pid_t fork_shell_try(void) {
#ifdef ZASH_FUZZ
    errno = EAGAIN;
    return -1;
#else
    flush_all();
    read_sync();       /* the child shares the file offsets */
    (void)shell_pid(); /* fix $$ before the pid changes */
    pid_t pid = fork();
    if (pid < 0)
        return -1;
    if (pid == 0) {
        in_subshell = true;
        fl_top = nullptr; /* a real subshell: nothing to hand on */
        stat_spawns = stat_forks = 0;
        if (job_launching)
            job_child_setup(); /* while SIGTTOU is still ignored */
        jobs_forget();
        trap_reset_child();
    } else {
        stat_forks++;
        if (job_launching)
            job_add_proc(job_launching, pid);
    }
    return pid;
#endif
}

/**
 * @brief fork() a copy of the shell.
 *
 * The child is a subshell: it forgets the parent's jobs and traps, and
 * under job control joins the process group of the job being launched.
 *
 * @return 0 in the child, the child's pid in the parent.  A failed fork
 *         raises an error.
 */
static pid_t fork_shell(void) {
    pid_t pid = fork_shell_try();
    if (pid < 0)
        sh_error("cannot fork: %s", strerror(errno));
    /*
     * The child runs a command already parsed.  Not so the child of
     * forkless_need_fork(), which calls fork_shell_try() itself: it
     * carries on with the input being read, a `.` file perhaps.
     */
    if (pid == 0)
        input_close_fds();
    return pid;
}

/**
 * @brief Run a command as the whole remaining life of this (forked) process.
 */
[[noreturn]] static void child_eval(node *n) {
    jmploc jl;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        eval_node(n, EV_EXIT);
    }
    exit_shell(exitstatus);
}

/* ---- running external programs --------------------------------------- */

/**
 * @brief Is the start of this file a binary rather than a script?
 *
 * FreeBSD sh's test.  POSIX lets a script carry a binary payload after
 * its text, so a NUL byte alone does not make a binary; it does unless a
 * line ends before it that has a lowercase letter, `$` or a backquote in
 * it, which shell text has and the header of an ELF or PNG file does not.
 *
 * @param data The first bytes of the file.
 * @param len  How many.
 */
static bool is_binary(const char *data, size_t len) {
    const char *nul = simd_memchr(data, '\0', len);
    if (!nul)
        return false;
    bool letter = false;
    for (const char *p = data; p < nul; p++) {
        if (islower((unsigned char)*p) || *p == '$' || *p == '`')
            letter = true;
        if (letter && *p == '\n')
            return false;
    }
    return true;
}

/**
 * @brief Build the argument vector for a file the system refused to execute
 * (ENOEXEC): the interpreter named on its `#!` line, or this shell.
 * @param path The file.
 * @param argv The arguments it was to be run with.
 * @return The new vector in scratch memory, or nullptr if the file is not
 *         a script.
 */
static char **script_argv(const char *path, char **argv) {
    char head[256];
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return nullptr;
    ssize_t n = read(fd, head, sizeof head - 1);
    close(fd);
    if (n < 0)
        return nullptr;
    if (is_binary(head, (size_t)n)) {
        errno = ENOEXEC; /* a binary we cannot run, not a script */
        return nullptr;
    }
    head[n] = '\0';

    int argc = 0;
    while (argv[argc])
        argc++;
    char **nv = arena_alloc(&scratch, ((size_t)argc + 4) * sizeof *nv);
    int k = 0;
    if (head[0] == '#' && head[1] == '!') {
        char *p = head + 2;
        p[simd_strcspn(p, "\n")] = '\0';
        p += strspn(p, " \t");
        char *interp = p;
        p += simd_strcspn(p, " \t");
        if (*p) {
            *p++ = '\0';
            p += strspn(p, " \t");
        }
        size_t alen = strlen(p);
        while (alen && (p[alen - 1] == ' ' || p[alen - 1] == '\t'))
            alen--;
        if (!*interp) {
            errno = ENOEXEC;
            return nullptr;
        }
        nv[k++] = arena_strndup(&scratch, interp, strlen(interp));
        if (alen)
            nv[k++] = arena_strndup(&scratch, p, alen);
    } else {
        nv[k++] = (char *)shell_path();
    }
    nv[k++] = (char *)path;
    for (int i = 1; i < argc; i++)
        nv[k++] = argv[i];
    nv[k] = nullptr;
    return nv;
}

/**
 * @brief Report that a command could not be run.
 * @return 127 if it does not exist, otherwise 126.
 */
static int exec_error(const char *name, int errnum) {
    bool missing = errnum == ENOENT || errnum == ENOTDIR;
    sh_warn("%s: %s", name, missing ? "not found" : strerror(errnum));
    return missing ? 127 : 126;
}

/** @brief An environment with `text` (`NAME=value`) in place of any NAME. */
static char **env_put(char **envp, const char *text) {
    size_t nlen = (size_t)(simd_strchr(text, '=') - text) + 1;
    size_t n = 0;
    while (envp[n])
        n++;
    char **env = arena_alloc(&scratch, (n + 2) * sizeof *env);
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        if (simd_strncmp(envp[i], text, nlen) != 0)
            env[k++] = envp[i];
    }
    size_t len = strlen(text) + 1;
    env[k] = arena_alloc(&scratch, len);
    memcpy(env[k++], text, len);
    env[k] = nullptr;
    return env;
}

/**
 * @brief The environment for a program that replaces the shell.
 *
 * A spawned program inherits the shell's conversion state, and one started
 * with exec does not, so the last command of a script read its files
 * unconverted when `_BPXK_AUTOCVT` was unset.  The variable is the only way
 * to hand the state on: no callable service carries it over an exec.
 */
[[maybe_unused]] static char **exec_env(char **envp) {
    if (!sys_autocvt_on())
        return envp;
    for (char **e = envp; *e; e++) {
        if (STR_PREFIX(*e, "_BPXK_AUTOCVT="))
            return envp;
    }
    return env_put(envp, "_BPXK_AUTOCVT=ON");
}

/**
 * @brief Replace the shell with a program.  Does not return.
 */
[[noreturn]] static void exec_path([[maybe_unused]] const char *path,
                                   [[maybe_unused]] char **argv,
                                   [[maybe_unused]] char **envp) {
#ifdef ZASH_FUZZ
    exit_shell(127);
#else
    flush_all();
    read_sync();
    trap_reset_exec(); /* not trap_reset_child: see below, a failed exec runs
                        * the EXIT trap */
    COVERAGE_FLUSH();
    if (SYS_MVS)
        envp = exec_env(envp);
    execve(path, argv, envp);
    if (errno == ENOEXEC) {
        char **nv = script_argv(path, argv);
        if (nv)
            execve(nv[0], nv, envp);
    }
    int status = exec_error(argv[0], errno);
    flush_all();
    exit_shell(status); /* runs the EXIT trap */
#endif
}

/**
 * @brief Find the program `exec` should run.
 * @return Its path, or nullptr if it is not found.
 */
static const char *exec_lookup(char **argv) {
    errno = 0; /* path_search leaves EACCES here for a found, unrun file */
    cmdinfo ci;
    find_command(argv[0], &ci, FC_NOFUNC, nullptr);
    if (ci.kind == C_EXTERNAL)
        return ci.path;
    if (simd_strchr(argv[0], '/'))
        return nullptr;
    const char *search = var_get("PATH");
    return path_search(argv[0], search ? search : default_path, true);
}

/**
 * @brief The `exec` builtin with a command: find it and replace the shell.
 */
UNITY_STATIC void shell_exec(char **argv, char **envp) {
    const char *path = exec_lookup(argv);
    if (!path) {
        int status = exec_error(argv[0], errno ? errno : ENOENT);
        flush_all();
        exit_shell(status);
    }
    exec_path(path, argv, envp);
}

/**
 * @brief `exec` for a shell that must survive a failure.
 *
 * POSIX 2.8.1: a special built-in that fails does not end an interactive
 * shell, so the error is reported and returned.  The program is exec'd
 * without resetting the shell's traps first, since it may still be here
 * afterwards.
 *
 * @return The status to report if the exec did not happen.
 */
UNITY_STATIC int shell_exec_try([[maybe_unused]] char **argv,
                                [[maybe_unused]] char **envp) {
#ifdef ZASH_FUZZ
    return 127;
#else
    const char *path = exec_lookup(argv);
    if (!path) {
        /* exec_lookup() clears errno and path_search() leaves EACCES there
         * when it found a file it may not run: that is 126, and everything
         * else, including a name that was never found, is 127. */
        int errnum = errno ? errno : ENOENT;
        return exec_error(argv[0], errnum);
    }
    flush_all();
    read_sync();
    COVERAGE_FLUSH();
    if (SYS_MVS)
        envp = exec_env(envp);
    execve(path, argv, envp);
    if (errno == ENOEXEC) {
        char **nv = script_argv(path, argv);
        if (nv)
            execve(nv[0], nv, envp);
    }
    return exec_error(argv[0], errno);
#endif
}

/**
 * @brief The signal mask for the next spawned child, when the shell's own
 * is not the one it should have (eval_background()).
 */
static const sigset_t *spawn_sigmask;

/**
 * @brief Per-spawn working directory and umask overrides for forkless
 *        `(cd ... && cmd)` and `(umask ... && cmd)`.
 */
typedef struct spawn_override {
    const char *cwd;
    mode_t umask;
    bool set_umask;
} spawn_override;

static spawn_override spawn_ov;

/**
 * @brief spawn() a program.
 *
 * On failure the message goes where the command's own stderr would have
 * gone, so `cmd 2>/dev/null` silences it.
 *
 * @param path    Program file.
 * @param argv    Arguments.
 * @param envp    Environment.
 * @param plan    The child's descriptors.
 * @param jobname Optional z/OS MVS job name (1..8 chars), or nullptr.
 * @param status  Receives the exit status to report if the spawn fails.
 * @return The child's pid, or -1.
 */
static pid_t spawn_command(const char *path, char **argv, char **envp,
                           const fdplan *plan, const char *jobname,
                           int *status) {
    spawn_req rq = {
        .path = path,
        .argv = argv,
        .envp = envp,
        .fdmap = plan->map,
        .open_mask = fd_open_mask,
        .sigdfl = trap_spawn_defaults(),
        .sigmask = spawn_sigmask,
        .pgroup = job_launch_pgid(),
        .tty_fd = job_launching ? job_tty() : -1,
        .cwd = spawn_ov.cwd,
        .umask = spawn_ov.umask,
        .set_umask = spawn_ov.set_umask,
        .jobname = jobname,
    };
    flush_all();
    read_sync();
    pid_t pid = sys_spawn(&rq);
    if (pid < 0 && errno == ENOEXEC) {
        char **nv = script_argv(path, argv);
        if (nv) {
            rq.path = nv[0];
            rq.argv = nv;
            pid = sys_spawn(&rq);
        }
    }
    if (pid < 0) {
        /* Report it where the command's own stderr would have gone. */
        int errnum = errno;
        int saved = err_redirect(plan_errfd(plan));
        *status = exec_error(argv[0], errnum);
        err_restore(saved);
        return -1;
    }
    stat_spawns++;
    if (job_launching)
        job_add_proc(job_launching, pid);
    return pid;
}

/* ---- simple commands ------------------------------------------------- */

/**
 * @brief A simple command that has been expanded and looked up.
 */
typedef struct simple_cmd {
    node *n;
    int argc;
    char **argv;
    cmdinfo cmd;
    bool via_command; /**< reached through the `command` builtin */
    char **atext;     /**< the expanded "name=value" of each assignment */
    int nassign;
} simple_cmd;

/**
 * @brief Expand PS4 for `set -x` without recursively tracing the expansion.
 */
static const char *xtrace_prefix(void) {
    const char *ps4 = var_get("PS4");
    if (!ps4)
        return "+ ";
    if (!simd_strpbrk(ps4, "$`\\"))
        return ps4;
    bool saved = opt.xtrace;
    opt.xtrace = false;
    const char *out = expand_quietly(ps4, false);
    opt.xtrace = saved;
    return out;
}

/**
 * @brief Print a command for `set -x`.
 */
static NOINLINE void xtrace(const simple_cmd *sc) {
    out_puts(&out2, xtrace_prefix());
    for (int i = 0; i < sc->argc; i++) {
        if (i)
            out_putc(&out2, ' ');
        out_quote_trace(&out2, sc->argv[i]);
    }
    out_putc(&out2, '\n');
    out_flush(&out2);
}

/**
 * @brief Expand a simple command's words and find out what it names.
 *
 * The words are expanded first and the assignments after them (the POSIX
 * order).  `command name ...` is resolved here to the command it names.
 *
 * @param n  The N_SIMPLE node.
 * @param sc Receives the prepared command.
 */
static void simple_prep(node *n, simple_cmd *sc) {
    sc->n = n;
    sc->via_command = false;
    sc->cmd = (cmdinfo){};
    cmdsub_ran = false;
    cur_lineno = n->lineno;
    sc->atext = nullptr;
    sc->nassign = 0;
    sc->argv = expand_words(n->u.simple.args, &sc->argc, true);
    if (!sc->argc)
        return;
    path_override = nullptr;
    if (n->u.simple.assigns) {
        /* Expanded once, here, after the words (POSIX order). */
        for (const word *w = n->u.simple.assigns; w; w = w->next)
            sc->nassign++;
        sc->atext =
            arena_alloc(&scratch, (size_t)sc->nassign * sizeof *sc->atext);
        int k = 0;
        for (const word *w = n->u.simple.assigns; w; w = w->next) {
            sc->atext[k] = expand_assign(w);
            if (w->assign_len == 4 && !memcmp(sc->atext[k], "PATH", 4))
                path_override = sc->atext[k] + 5;
            k++;
        }
    }
    if (opt.xtrace)
        xtrace(sc);
    unsigned flags = 0;
    for (;;) {
        /* The name as written is the same every time this command runs. */
        word *first = n->u.simple.args;
        find_command(sc->argv[0], &sc->cmd, flags,
                     sc->argv[0] == first->plain ? &first->known.cmd : nullptr);
        if (sc->cmd.kind != C_BUILTIN || sc->cmd.bi->fn != builtin_command) {
            path_override = nullptr;
            return;
        }
        /* "command [-p] name ...": look `name` up afresh, minus functions. */
        int i = 1;
        bool defpath = false;
        if (i < sc->argc && streq(sc->argv[i], "-p")) {
            defpath = true;
            i++;
        }
        if (i < sc->argc && streq(sc->argv[i], "--"))
            i++;
        if (i >= sc->argc || sc->argv[i][0] == '-') {
            path_override = nullptr;
            return; /* -v, -V or nothing: the builtin handles it */
        }
        sc->argv += i;
        sc->argc -= i;
        sc->via_command = true;
        flags = FC_NOFUNC | (defpath ? FC_DEFPATH : 0);
    }
}

/**
 * @brief simple_prep() on behalf of a child: an expansion error is the child's
 * failure, not the shell's.
 * @return false if expansion failed. `$?` holds the status.
 */
static bool guarded_prep(node *n, simple_cmd *sc) {
    jmploc jl;
    jmploc *prev = exc_handler;
    bool ok = true;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        simple_prep(n, sc);
    } else {
        exc_handler = prev;
        if (exc_code == EXC_SUBFORK)
            exc_raise(EXC_SUBFORK);
        ok = false;
    }
    exc_handler = prev;
    return ok;
}

/**
 * @brief Perform one expanded `name=value` assignment.
 */
static void assign_text(const char *text, unsigned flags) {
    size_t nlen = (size_t)(simd_strchr(text, '=') - text);
    var_set_n(text, nlen, text + nlen + 1, flags);
}

/**
 * @brief Perform assignments that stand alone, each seeing the ones before it.
 */
static void assign_words(word *assigns) {
    for (word *w = assigns; w; w = w->next) {
        const char *value = expand_assign_value(w);
        if (!w->known.var)
            w->known.var = var_find(w->parts->u.lit.s, w->assign_len, true);
        var_assign(w->known.var, value, 0);
    }
}

/**
 * @brief Perform a prepared command's assignments permanently (special
 * builtins).
 */
static void assign_all(const simple_cmd *sc, int flags) {
    for (int i = 0; i < sc->nassign; i++)
        assign_text(sc->atext[i], flags);
}

/**
 * @brief Perform a prepared command's assignments for the current scope only,
 * exported, as for `X=1 builtin` and `X=1 function`.
 */
static NOINLINE void assign_temp(const simple_cmd *sc) {
    for (int i = 0; i < sc->nassign; i++) {
        const char *text = sc->atext[i];
        size_t nlen = (size_t)(simd_strchr(text, '=') - text);
        var_save(var_find(text, nlen, true), var_scope);
        var_set_n(text, nlen, text + nlen + 1, V_EXPORT);
    }
}

/**
 * @brief Apply `_TAG_REDIR_*` assignments given on an external command.
 *
 * Assignments before an external command go only into its environment,
 * never into the shell's variables, so the hooks that keep #tag_redir
 * current do not see `_TAG_REDIR_OUT=TXT cmd >f`.  This sets #tag_redir
 * from them for the duration of the redirections, and applies them to
 * the pipe ends the command gets in a pipeline, as /bin/sh does.
 *
 * @param sc    The command.
 * @param saved Receives #tag_redir as it was.
 * @return true if anything changed (call tag_prefix_end()).
 */
static bool tag_prefix_begin(const simple_cmd *sc, tag_mode saved[3]) {
    static const char *const name[3] = {
        "_TAG_REDIR_IN=",
        "_TAG_REDIR_OUT=",
        "_TAG_REDIR_ERR=",
    };
    bool any = false;
    memcpy(saved, tag_redir, sizeof tag_redir);
    for (int i = 0; i < sc->nassign; i++) {
        const char *a = sc->atext[i];
        if (!STR_PREFIX(a, "_TAG_REDIR_"))
            continue;
        for (int k = 0; k < 3; k++) {
            size_t n = strlen(name[k]);
            if (!simd_strncmp(a, name[k], n)) {
                tag_redir[k] = tag_value(a + n);
                any = true;
            }
        }
    }
    return any;
}

/**
 * @brief Tag the pipe ends of a pipeline stage per its prefix, then put
 *        #tag_redir back.
 */
static void tag_prefix_end(const tag_mode saved[3], int in, int out) {
    if (out >= 0 && tag_redir[TAG_OUT] != saved[TAG_OUT])
        sys_redir_tag(out, nullptr, TAG_OUT, tag_redir[TAG_OUT], true);
    if (in >= 0 && tag_redir[TAG_IN] != saved[TAG_IN])
        sys_redir_tag(in, nullptr, TAG_IN, tag_redir[TAG_IN], false);
    memcpy(tag_redir, saved, sizeof tag_redir);
}

/**
 * @brief Is this IBM's `cp` or `mv` copying text files to a data set?
 *
 * Not when the command says itself how to treat the data (`-O`, `-B`,
 * `-X`, a binary `-F`, or `_BPXK_AUTOCVT` given on the command), and not
 * from one data set to another, whose bytes are right as they are.
 */
static bool copies_to_dsn(const simple_cmd *sc) {
    const char *path = sc->cmd.path;
    if (!streq(path, "/bin/cp") && !streq(path, "/bin/mv") &&
        !streq(path, "/usr/bin/cp") && !streq(path, "/usr/bin/mv"))
        return false;
    int last = sc->argc - 1;
    if (last < 2 || !STR_PREFIX(sc->argv[last], "//"))
        return false;
    for (int i = 1; i < last; i++) {
        const char *a = sc->argv[i];
        if (STR_PREFIX(a, "//"))
            return false;
        if (a[0] != '-')
            continue;
        a += 1 + strcspn(a + 1, "BFOPSWX");
        if (!*a)
            continue;
        if (strchr("BOX", *a))
            return false;
        /* The rest take a value: what follows, or the next argument. */
        const char *value = a[1] ? a + 1 : sc->argv[++i];
        if (*a == 'F' && (STR_PREFIX(value, "bin") || STR_PREFIX(value, "rec")))
            return false;
    }
    for (int i = 0; i < sc->nassign; i++) {
        if (STR_PREFIX(sc->atext[i], "_BPXK_AUTOCVT="))
            return false;
    }
    return true;
}

/**
 * @brief Have `cp` and `mv` convert text they copy to a data set.
 *
 * They read the source with conversion off (z/OS UNIX Command Reference,
 * cp, table 8), so an ISO8859-1 file, which is what zash and zopen
 * programs write, would put ASCII in the data set.  `-O u` lets them
 * convert by the source's tag, if `_BPXK_AUTOCVT` is on.  They convert to
 * their own CCSID, IBM-1047 unless `_BPXK_PCCSID` says otherwise.
 * Untagged and binary files are copied as they are.
 *
 * @return false if `ZASH_DSN_CODESET` is unusable (a message was printed).
 */
static bool dsn_copy_args(simple_cmd *sc, char ***envp) {
    static char opt_o[] = "-O";
    static char opt_u[] = "u";
    int ccsid = sys_dsn_ccsid();
    if (ccsid < 0)
        return false;
    size_t n = (size_t)sc->argc;
    char **argv = arena_alloc(&scratch, (n + 3) * sizeof *argv);
    argv[0] = sc->argv[0];
    argv[1] = opt_o;
    argv[2] = opt_u;
    memcpy(argv + 3, sc->argv + 1, n * sizeof *argv); /* and the nullptr */
    sc->argv = argv;
    sc->argc += 2;
    if (!ccsid) {
        *envp = env_put(*envp, "_BPXK_AUTOCVT=ON");
        return true;
    }
    char pccsid[32];
    snprintf(pccsid, sizeof pccsid, "_BPXK_PCCSID=%d", ccsid);
    *envp = env_put(env_put(*envp, "_BPXK_AUTOCVT=ALL"), pccsid);
    return true;
}

/**
 * @brief Close every descriptor `>= min` except those listed in `keep`.
 *
 * Sorts the small keep-list and closes each gap with a single
 * sys_close_range() call (BPX4FCT F_CLOSFD on z/OS, close_range() on Linux).
 */
static void close_above_except(int min, const int *keep, int nkeep) {
    int small[SYS_NFD];
    int *sorted = nkeep <= SYS_NFD
                      ? small
                      : arena_alloc(&scratch, (size_t)nkeep * sizeof *sorted);
    int n = 0;
    for (int i = 0; i < nkeep; i++) {
        if (keep[i] < min)
            continue;
        int v = keep[i];
        int j = n++;
        while (j > 0 && sorted[j - 1] > v) {
            sorted[j] = sorted[j - 1];
            j--;
        }
        sorted[j] = v;
    }
    int cur = min;
    for (int i = 0; i < n; i++) {
        if (sorted[i] > cur)
            sys_close_range(cur, sorted[i] - 1);
        if (sorted[i] >= cur)
            cur = sorted[i] + 1;
    }
    sys_close_range(cur, -1);
}

/**
 * @brief Start a background command that writes a data set, with a process
 *        that waits for it and then writes the staged output.
 *
 * Pipeline stages and command substitutions need no such process: the shell
 * waits for them and writes the data set itself, where `alloc` DDs live.
 *
 * @param plan  The command's plan. It is used up.
 * @param async Receives the waiting process.
 * @return 0, or the status if it could not be started.
 */
static int spawn_dsn_writer(simple_cmd *sc, char **envp, fdplan *plan,
                            pid_t *async) {
    pid_t wpid = fork_shell();
    if (wpid != 0) {
        plan_close(plan);
        (void)plan_finish(plan, false);
        if (wpid < 0)
            return 126;
        *async = wpid;
        return 0;
    }
    int st = 0;
    pid_t cpid =
        spawn_command(sc->cmd.path, sc->argv, envp, plan, nullptr, &st);
    plan_close(plan);
    /* Drop inherited pipe ends, so that the other stages of a pipeline see
     * end of file while this process waits, keeping only our staging fds. */
    int keep_small[SYS_NFD];
    int *keep =
        plan->outs.n <= SYS_NFD
            ? keep_small
            : arena_alloc(&scratch, (size_t)plan->outs.n * sizeof *keep);
    for (int k = 0; k < plan->outs.n; k++)
        keep[k] = sys_mvs_out_fd(plan->outs.v[k]);
    close_above_except(SYS_NFD, keep, plan->outs.n);
    if (cpid < 0) {
        (void)plan_finish(plan, false);
        _exit(st);
    }
    st = wait_fg(cpid);
    if (!plan_finish(plan, true) && st == 0)
        st = 1;
    _exit(st);
}
/**
 * @brief Run an external command.
 *
 * @param sc    The prepared command.
 * @param flags EV_EXIT allows replacing the shell with exec.
 * @param in    Descriptor for its stdin, or -1.
 * @param out   Descriptor for its stdout, or -1.
 * @param async When not nullptr, receives the pid and the command is not
 *              waited for (pipeline stages, `&`, command substitution).
 * @param mvs   When not nullptr (with `async`), receives staged MVS output
 *              handles so the parent shell commits them in its own address
 *              space after waiting (where `alloc` DDs live).
 * @return The exit status. 0 for an async launch.
 */
static int run_external(simple_cmd *sc, unsigned flags, int in, int out,
                        pid_t *async, mvs_outs *mvs) {
    const node *n = sc->n;
    char **envp =
        sc->nassign ? var_environ_with(sc->atext, sc->nassign) : var_environ();
    if (SYS_MVS && opt.shareas && !async && in < 0 && out < 0)
        envp = zos_environ(envp);
    char jbuf[9];
    const char *jobname = nullptr;
    /* _BPX_SHAREAS=MUST rejects SPAWN_SETJOBNAME (EMVSERR 0x0b1b0473). */
    if (SYS_MVS && opt.jobnames && !env_has(envp, "_BPX_JOBNAME=") &&
        !env_is(envp, "_BPX_SHAREAS=MUST"))
        jobname = zos_jobname(sc->argv[0], jbuf);
    bool to_dsn = SYS_MVS && copies_to_dsn(sc);
    if (SYS_MVS && to_dsn && !dsn_copy_args(sc, &envp))
        return 2;

    fdplan plan;
    plan_init(&plan, in, out);
    tag_mode saved_tags[3];
    bool tags = SYS_MVS && sc->nassign && tag_prefix_begin(sc, saved_tags);
    bool planned = plan_redirs(&plan, n->redirs);
    if (SYS_MVS && tags)
        tag_prefix_end(saved_tags, in, out);
    if (!planned) {
        plan_close(&plan);
        (void)plan_finish(&plan, false);
        return redir_fail_status();
    }
    if (SYS_MVS && to_dsn && plan.map[0] > 0)
        sys_dsn_stdin(plan.map[0]);
    if ((flags & EV_EXIT) && !async && !trap_after_last() && !plan.outs.n) {
        /* Nothing comes after this command: become it. */
        plan_apply(&plan);
        exec_path(sc->cmd.path, sc->argv, envp);
    }
    if (SYS_MVS && async && plan.outs.n && !mvs)
        return spawn_dsn_writer(sc, envp, &plan, async);
    /* Under job control a foreground command is a job of its own. */
    job *jb =
        !async && jc_active() && !job_launching ? job_begin(n, true) : nullptr;
    int status = 0;
    pid_t pid =
        spawn_command(sc->cmd.path, sc->argv, envp, &plan, jobname, &status);
    plan_close(&plan);
    if (pid < 0) {
        (void)plan_finish(&plan, false);
        if (jb)
            job_release(jb);
        return status;
    }
    if (async) {
        if (mvs) {
            *mvs = plan.outs;
            plan.outs = (mvs_outs){};
        }
        *async = pid;
        return 0;
    }
    if (jb) {
        status = job_wait_fg(jb);
        job_release(jb);
    } else {
        status = wait_fg(pid);
    }
    if (!plan_finish(&plan, true) && status == 0)
        status = 1;
    return status;
}

/**
 * @brief Flush a builtin's output and turn a write error into a failure.
 */
static NOINLINE int finish_output(int status) {
    out_flush(&out1);
    if (out1.err) {
        if (out1.err != EPIPE)
            sh_warn("write error: %s", strerror(out1.err));
        out1.err = 0;
        if (!status)
            status = 1;
    }
    return status;
}

/** @brief finish_output(), if the builtin wrote anything: most do not. */
static inline int finish_builtin(int status) {
    return out1.len || out1.err ? finish_output(status) : status;
}

/**
 * @brief Run a special builtin reached through `command`.
 *
 * `command` takes away the special properties, and one of them is that
 * an error in a special builtin exits a non-interactive shell.  So an
 * error raised inside it (a syntax error in `command eval`, a missing
 * file or syntax error in `command .`, an arithmetic error) is caught
 * here and becomes the builtin's status, as in dash, bash and ksh93.
 * `exit` still exits.  Only this rare path pays for the setjmp().
 *
 * @param bi The builtin.
 * @param sc The command.
 * @return Its status, or that of the error.
 */
static NOINLINE int run_special_guarded(const builtin *bi, simple_cmd *sc) {
    jmploc jl;
    jmploc *prev = exc_handler;
    arena_marker mark = arena_mark(&scratch);
    int saved_loop = loop_depth;
    int saved_dot = dot_depth;
    int saved_func = func_depth;
    if (setjmp(jl.buf)) {
        exc_handler = prev;
        if (exc_code != EXC_ERROR)
            exc_raise(exc_code);
        arena_release(&scratch, mark);
        loop_depth = saved_loop;
        dot_depth = saved_dot;
        func_depth = saved_func;
        skip_kind = SKIP_NONE;
        return exitstatus ? exitstatus : 2;
    }
    exc_catch(&jl);
    int status = builtin_invoke(bi, sc->argc, sc->argv);
    exc_handler = prev;
    return status;
}

/**
 * @brief Can run_writer() take this builtin's redirections?
 *
 * Only redirections of descriptors 1 and 2: anything else (`<file`, a
 * here-document, `3>file`) must really be in place for the builtin.
 */
static NOINLINE bool writer_redirs(const simple_cmd *sc) {
    if (!(sc->cmd.bi->flags & BI_WRITER) || sc->via_command)
        return false;
    for (const redir *r = sc->n->redirs; r; r = r->next) {
        if (r->fd != 1 && r->fd != 2)
            return false;
    }
    return true;
}

/**
 * @brief Run a builtin that only writes, with its redirections planned.
 *
 * `printf ... >>log` in a loop used to move the shell's descriptor 1 for
 * each line and put it back after: open, save a copy, dup2, close, write,
 * dup2, close.  A builtin that writes only through out1 and out2 can be
 * pointed at the opened file instead, as a command substitution points it
 * at memory: open, write, close.  A closed descriptor (`>&-`) gets an
 * invalid one, so writing fails as it would.
 *
 * @param sc      The command (writer_redirs() is true).
 * @param special It is a special builtin: a failed redirection is fatal.
 * @return Its status.
 */
static NOINLINE int run_writer(simple_cmd *sc, bool special) {
    fdplan plan;
    plan_init(&plan, -1, -1);
    if (!plan_redirs(&plan, sc->n->redirs)) {
        plan_close(&plan);
        (void)plan_finish(&plan, false);
        int status = redir_fail_status();
        if (special && status == 2) { /* POSIX: fatal, unless interrupted */
            exitstatus = 2;
            exc_raise(EXC_ERROR);
        }
        return status;
    }
    /*
     * In a command substitution run without a fork out1 collects in
     * memory.  Output sent elsewhere gets an output of its own, and the
     * collected text stays where it is; output not redirected goes on
     * being collected.
     */
    int target = plan.map[1] == FD_CLOSED ? -1 : plan.map[1];
    bool mem = out1.fd == OUT_MEM;
    bool swap = mem;
    if (target == 1)
        swap = false; /* not redirected: keep collecting */
    output saved1 = out1;
    int saved_out = out1.fd;
    out_flush(&out1);
    int caught = 0;
    int status = 0;
    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf)) {
        /* out2 is put back by the unwinding; out1 and the plan here. */
        caught = exc_code;
        exc_handler = prev;
        out_flush(&out1);
        out1.err = 0;
        goto cleanup;
    }
    exc_catch(&jl);
    if (swap)
        out1 = (output){.fd = target};
    else if (!mem)
        out1.fd = target;
    int saved_err = err_redirect(plan_errfd(&plan));
    status = finish_builtin(builtin_invoke(sc->cmd.bi, sc->argc, sc->argv));
    err_restore(saved_err);

cleanup:
    if (swap) {
        free(out1.buf);
        out1 = saved1;
    } else {
        out1.fd = saved_out;
    }
    exc_handler = prev;
    plan_close(&plan);
    bool finished = plan_finish(&plan, !caught);
    if (caught)
        exc_raise(caught);
    return finished || status ? status : 1;
}

/**
 * @brief Is this `exec` one with no command, whose redirections stay?
 *        `exec >file` and `exec -- >file` both are.
 */
static bool exec_keeps_redirs(const simple_cmd *sc) {
    return sc->argc <= 1 || (sc->argc == 2 && streq(sc->argv[1], "--"));
}

/**
 * @brief Run a builtin with its assignments and redirections.
 *
 * Assignments before a special builtin persist. Before a regular builtin
 * they last only for the call.
 */
static int run_builtin(simple_cmd *sc) {
    const node *n = sc->n;
    const builtin *bi = sc->cmd.bi;
    bool special = (bi->flags & BI_SPECIAL) && !sc->via_command;
    bool scoped = !special && n->u.simple.assigns;
    varscope vs;
    redirsave rs;
    int status;

    if (bi->flags & BI_FORK)
        forkless_need_fork();

    if (scoped) {
        scope_push(&vs, false, false);
        assign_temp(sc);
    } else {
        /* `VAR=val exec cmd` exports VAR to the executed utility. */
        assign_all(sc, bi->fn == builtin_exec && !exec_keeps_redirs(sc)
                           ? V_EXPORT
                           : 0);
    }
    if (n->redirs && writer_redirs(sc)) {
        status = run_writer(sc, special);
    } else if (n->redirs && !redir_push(n->redirs, &rs)) {
        status = redir_fail_status();
        if (special && status == 2) { /* POSIX: fatal here, unless a */
            exitstatus = 2;           /* trapped signal interrupted it */
            exc_raise(EXC_ERROR);
        }
    } else {
        status = finish_builtin(sc->via_command && (bi->flags & BI_SPECIAL)
                                    ? run_special_guarded(bi, sc)
                                    : builtin_invoke(bi, sc->argc, sc->argv));
        /* `exec >file` keeps the redirections; a failed `exec cmd` must put
         * the shell's own descriptors back. */
        if (n->redirs &&
            !redir_pop(bi->fn == builtin_exec && exec_keeps_redirs(sc)) &&
            status == 0)
            status = 1;
    }
    if (scoped)
        scope_pop();
    return status;
}

/**
 * @brief Call a shell function.
 * @param fn    The function.
 * @param argc  Argument count, including the name.
 * @param argv  Arguments. Argv[0] is the name.
 * @param flags EV_TESTED if the status is being tested.
 * @return The function's exit status.
 */
/**
 * @brief Load an autoloaded function (`typeset -fu`) from `$FPATH`.
 * @return The loaded function, or nullptr on failure.
 */
static func *func_autoload(const char *name) {
    const char *fpath = var_get("FPATH");
    if (!fpath || !*fpath)
        return nullptr;
    const char *file = path_search(name, fpath, false);
    if (!file)
        return nullptr;
    int fd = sys_open(file, O_RDONLY, 0);
    if (fd < 0)
        return nullptr;
    int high = sys_dupfd(fd, SYS_NFD);
    close(fd);
    if (high < 0)
        return nullptr;
    input_push_fd(high, false);
    dot_depth++;
    run_input(0);
    dot_depth--;
    input_pop();
    if (skip_kind == SKIP_RETURN)
        skip_kind = SKIP_NONE;
    cmdent *e = cmd_lookup(name, false);
    return e && e->fn && e->fn->body ? e->fn : nullptr;
}

/**
 * @brief Call a shell function.
 * @param fn    The function.
 * @param argc  Argument count.
 * @param argv  Arguments. Argv[0] is the name.
 * @param flags EV_TESTED if the status is being tested.
 * @return The function's exit status.
 */
static int call_function(func *fn, int argc, char **argv, unsigned flags) {
    if (func_depth >= NEST_MAX || stack_low())
        sh_error("%s: functions nested too deeply", argv[0]);
    if (fn->autoload && !fn->body) {
        func *loaded = func_autoload(argv[0]);
        if (!loaded) {
            sh_warn("%s: autoload failed", argv[0]);
            return 127;
        }
        fn = loaded;
    }
    shparam saved_param = shellparam;
    int saved_loop = loop_depth;
    const char *saved_arg0 = arg0;
    options saved_opt;
    bool saved_xtrace = opt.xtrace;
    char *saved_exit_trap = nullptr;
    char *saved_err_trap = nullptr;
    bool ksh = fn->ksh;
    bool traced = fn->trace;
    jmploc jl;
    jmploc *prev = exc_handler;
    bool raised = false;
    local_opts lo = {.set = false};
    local_opts *outer_lo = func_local_opts;
    int saved_base = func_lineno_base;

    fn->refs++;
    /* $FUNC_LINENO: the definition is line 1 (dash's and FreeBSD's
     * $LINENO). */
    func_lineno_base = fn->line > 0 ? fn->line - 1 : 0;
    func_depth++;
    func_local_opts = &lo;
    loop_depth = 0;
    shellparam = (shparam){argc - 1, argv + 1, nullptr};
    if (ksh) {
        saved_opt = opt;
        arg0 = argv[0];
        trap_push_func(&saved_exit_trap, &saved_err_trap);
    }
    if (traced)
        opt.xtrace = true;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        eval_node(fn->body, flags & EV_TESTED);
    } else {
        raised = true;
    }
    exc_handler = prev;
    if (ksh) {
        arg0 = saved_arg0;
        opt = saved_opt;
        trap_pop_func(saved_exit_trap, saved_err_trap, !raised);
    } else if (traced) {
        opt.xtrace = saved_xtrace;
    }
    func_local_opts = outer_lo;
    func_lineno_base = saved_base;
    if (lo.set) { /* `local -`: the function's `set` changes end with it */
        opt = lo.saved;
        jc_sync();
    }
    params_free(&shellparam);
    shellparam = saved_param;
    loop_depth = saved_loop;
    func_depth--;
    func_unref(fn);
    if (raised)
        exc_raise(exc_code);
    if (skip_kind == SKIP_RETURN)
        skip_kind = SKIP_NONE;
    return exitstatus;
}

/**
 * @brief Run a function with its temporary assignments and redirections.
 */
static int run_function(simple_cmd *sc, unsigned flags) {
    const node *n = sc->n;
    varscope vs;
    redirsave rs;
    int status = 2;

    scope_push(&vs, false, true);
    assign_temp(sc);
    if (!n->redirs || redir_push(n->redirs, &rs)) {
        if (n->redirs && (flags & EV_EXIT) && !trap_after_last() &&
            !forkless_active())
            redir_forget_saved(); /* nothing runs after: no putting back */
        status = call_function(sc->cmd.fn, sc->argc, sc->argv, flags);
        if (n->redirs && !redir_pop(false) && status == 0)
            status = 1;
    } else {
        status = redir_fail_status();
    }
    scope_pop();
    return status;
}

/**
 * @brief Run a command that has no command word: assignments and redirections
 * only.
 * @return The status of the last command substitution, else 0.
 */
static int run_assignments(simple_cmd *sc) {
    const node *n = sc->n;
    redirsave rs;
    bool written = true;
    if (n->redirs) { /* "> file" alone still creates the file */
        if (!redir_push(n->redirs, &rs))
            return redir_fail_status();
        written = redir_pop(false);
    }
    assign_words(n->u.simple.assigns);
    if (!written)
        return 1;
    return cmdsub_ran ? cmdsub_status : 0;
}

/**
 * @brief Does one of a command's prefix assignments name a read-only
 *        variable?  Says so, as setting it would.
 */
static NOINLINE bool prefix_readonly(const simple_cmd *sc) {
    for (int i = 0; i < sc->nassign; i++) {
        const char *text = sc->atext[i];
        size_t nlen = (size_t)(simd_strchr(text, '=') - text);
        const var *v = var_find(text, nlen, false);
        if (v && (v->flags & V_READONLY)) {
            sh_warn("%.*s: is read only", (int)nlen, text);
            return true;
        }
    }
    return false;
}

/** @brief Say that a command was not found, or cannot be run. */
static NOINLINE int run_notfound(const simple_cmd *sc) {
    /* The message belongs on the command's stderr, not ours.  A file
     * that exists but cannot be run is 126 (POSIX 2.8.2), not 127. */
    bool denied = sc->cmd.err == EACCES;
    redirsave rs;
    if (sc->n->redirs && !redir_push(sc->n->redirs, &rs))
        return redir_fail_status();
    if (denied)
        sh_warn("%s: %s", sc->argv[0], strerror(EACCES));
    else
        sh_warn("%s: not found", sc->argv[0]);
    if (sc->n->redirs)
        (void)redir_pop(false);
    return denied ? 126 : 127;
}

/**
 * @brief Run a prepared simple command, whatever it turned out to be.
 */
static int simple_run(simple_cmd *sc, unsigned flags) {
    if (!sc->argc)
        return run_assignments(sc);
    /* POSIX 2.8.1: an assignment error before a special builtin ends a
     * script (var_set() raises it); before anything else the command is
     * not run, the shell goes on, and its status is 1. */
    bool special = sc->cmd.kind == C_BUILTIN &&
                   (sc->cmd.bi->flags & BI_SPECIAL) && !sc->via_command;
    if (sc->nassign && !special && prefix_readonly(sc))
        return 1;
    var_set_last_arg(sc->argv[sc->argc - 1]);
    switch (sc->cmd.kind) {
    case C_BUILTIN:
        return run_builtin(sc);
    case C_FUNC:
        return run_function(sc, flags);
    case C_EXTERNAL:
        forkless_need_fork(); /* it writes on descriptor 1 */
        return run_external(sc, flags, -1, -1, nullptr, nullptr);
    case C_NOTFOUND:
        return run_notfound(sc);
    }
    UNREACHABLE();
}

/**
 * @brief Run a prepared simple command as the rest of a forked child's life.
 */
[[noreturn]] static void child_simple(simple_cmd *sc) {
    jmploc jl;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        exitstatus = simple_run(sc, EV_EXIT);
    }
    exit_shell(exitstatus);
}

/**
 * @brief Can this command stand in for a subshell without a process?
 *
 * Only a builtin that does nothing but write to out1/out2, with no
 * redirections or assignments of its own.
 */
static bool is_pure(const simple_cmd *sc) {
    return sc->argc && sc->cmd.kind == C_BUILTIN &&
           (sc->cmd.bi->flags & BI_PURE) && !sc->n->redirs &&
           !sc->n->u.simple.assigns;
}

/** A pure builtin is running in the shell for a subshell (run_pure()). */
bool pure_subshell;

/**
 * @brief Run a pure builtin with its standard output going to `o`.
 * @return Its exit status.
 */
static int run_pure(simple_cmd *sc, output *o) {
    output saved = out1;
    jmploc jl;
    jmploc *prev = exc_handler;
    bool saved_pure = pure_subshell;
    int status;

    if (o != &out1)
        out1 = *o;
    pure_subshell = true;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        status = builtin_invoke(sc->cmd.bi, sc->argc, sc->argv);
    } else {
        pure_subshell = saved_pure;
        if (exc_code == EXC_SUBFORK) {
            exc_handler = prev;
            if (o != &out1)
                out1 = saved;
            exc_raise(EXC_SUBFORK);
        }
        status = exitstatus ? exitstatus : 2;
    }
    exc_handler = prev;
    pure_subshell = saved_pure;
    if (o == &out1)
        return finish_builtin(status);
    out_flush(&out1);
    *o = out1;
    out1 = saved;
    return status;
}

/**
 * @brief Can a subshell run without a process of its own?
 *
 * Its body has to be one command whose name is written literally, that
 * name has to be a builtin which only writes output or changes directory
 * state that can be restored, and neither the subshell nor the command may
 * redirect or assign. Then nothing the parent can see can change. A
 * `fork()` copies the address space on z/OS, 4.7 ms against 0.3 ms for a
 * `spawn()`, and ksh88 does not pay it for `( : )` either.
 */
static bool subshell_in_process(const node *n) {
    const node *b = n->u.body;
    if (n->redirs || !b || b->kind != N_SIMPLE || b->redirs ||
        b->u.simple.assigns || !b->u.simple.args || !b->u.simple.args->plain)
        return false;
    cmdinfo ci;
    find_command(b->u.simple.args->plain, &ci, 0, &b->u.simple.args->known.cmd);
    if (ci.kind != C_BUILTIN)
        return false;
    if (ci.bi->flags & BI_CD)
        return var_is_plain("PWD") && var_is_plain("OLDPWD");
    return (ci.bi->flags & BI_PURE) != 0;
}

/* ---- pipelines ------------------------------------------------------- */

/**
 * @brief One command of a pipeline.
 */
typedef struct stage {
    int in;  /**< read end feeding this stage, or -1 */
    int out; /**< write end this stage feeds, or -1 */
    pid_t pid;
    int status;
    bool deferred; /**< a pure builtin to run in the shell */
    simple_cmd sc;
    mvs_outs mvs; /**< data sets for the shell to write afterwards */
} stage;

/**
 * @brief Close the pipe ends a stage still holds.
 */
static void close_stage(stage *s) {
    if (s->in >= 0)
        close(s->in);
    if (s->out >= 0)
        close(s->out);
    s->in = s->out = -1;
}

/**
 * @brief Report a command that was not found, as its process would have.
 *
 * The message goes where the command's stderr would have gone with `in`
 * and `out` as its standard input and output: down the pipe for
 * `nosuch 2>&1 | cat`, into the substitution for `x=$(nosuch 2>&1)`,
 * nowhere for `nosuch 2>/dev/null` or `nosuch 2>&-`.  No process is made: the
 * redirections are planned (opened, not applied), so the shell's own
 * descriptors do not move.  A diagnostic is bounded (vwarn()), so it fits in
 * the empty pipe of a stage or substitution that nobody is reading yet.
 *
 * @param sc  The command.
 * @param in  Its standard input, or -1 for the shell's.
 * @param out Its standard output, or -1 for the shell's.
 * @return 127, 126 for a file that cannot be run, 2 if a redirection failed.
 */
static int report_notfound(simple_cmd *sc, int in, int out) {
    fdplan plan;
    plan_init(&plan, in, out);
    if (!plan_redirs(&plan, sc->n->redirs)) {
        plan_close(&plan);
        (void)plan_finish(&plan, false);
        return redir_fail_status();
    }
    int saved = err_redirect(plan_errfd(&plan));
    bool denied = sc->cmd.err == EACCES;
    if (denied)
        sh_warn("%s: %s", sc->argv[0], strerror(EACCES));
    else
        sh_warn("%s: not found", sc->argv[0]);
    err_restore(saved);
    plan_close(&plan);
    (void)plan_finish(&plan, true);
    return denied ? 126 : 127;
}

/**
 * @brief Start one stage of a pipeline.
 *
 * An external command is spawned with the pipe ends in its fd plan.  A
 * pure builtin is deferred, to run in the shell once its reader exists.
 * Anything else needs a copy of the shell and is forked.
 *
 * @param st The stages.
 * @param nc Number of stages (for closing pipes in a forked child).
 * @param i  Which stage.
 * @param c  Its command.
 */
static void launch_stage(stage *st, int nc, int i, node *c) {
    stage *s = &st[i];
    bool prepped = false;
    if (c->kind == N_SIMPLE) {
        if (!guarded_prep(c, &s->sc)) {
            s->status = exitstatus;
            close_stage(s);
            return;
        }
        prepped = true;
        if (s->sc.argc && s->sc.cmd.kind == C_EXTERNAL) {
            if (SYS_MVS && s->out >= 0 && i + 1 < nc)
                sys_pipe_writer(st[i + 1].in, s->out, s->sc.cmd.path);
            s->status =
                run_external(&s->sc, 0, s->in, s->out, &s->pid, &s->mvs);
            close_stage(s);
            return;
        }
        if (is_pure(&s->sc) && s->out >= 0) {
            s->deferred = true; /* run once its reader exists */
            return;
        }
        if (s->sc.argc && s->sc.cmd.kind == C_NOTFOUND) {
            s->status = report_notfound(&s->sc, s->in, s->out);
            close_stage(s);
            return;
        }
    }
    pid_t pid = fork_shell();
    if (pid == 0) {
        if (s->in >= 0)
            dup2(s->in, 0);
        if (s->out >= 0)
            dup2(s->out, 1);
        for (int j = 0; j < nc; j++)
            close_stage(&st[j]);
        if (prepped)
            child_simple(&s->sc);
        child_eval(c);
    }
    s->pid = pid;
    close_stage(s);
}

/**
 * @brief Run a deferred pure builtin, sending its output down the pipe.
 *
 * If the reader is already a process, the builtin writes straight into
 * the pipe.  If the reader is this shell (the last stage, or another
 * deferred stage) nobody would drain the pipe while we write, so the
 * output is collected in memory first: up to PIPE_BUF bytes are certain
 * to fit in an empty pipe and cost no process at all. Anything larger is
 * handed to a forked writer.
 *
 * @param st     The stages.
 * @param nc     Number of stages.
 * @param i      Which stage.
 * @param stream false when the far end of the whole pipeline is the shell
 *               (command substitution): then even a writer with a live
 *               reader could fill every pipe in the chain and block.
 */
static void run_deferred(stage *st, int nc, int i, bool stream) {
    stage *s = &st[i];
    if (stream && st[i + 1].pid > 0) {
        char buf[1024];
        output o = {buf, 0, sizeof buf, s->out, 0};
        s->status = run_pure(&s->sc, &o);
        close_stage(s);
        return;
    }
    output o = {.fd = OUT_MEM};
    s->status = run_pure(&s->sc, &o);
    if (o.len <= PIPE_BUF) {
        output direct = {o.buf, o.len, o.len, s->out, 0};
        out_flush(&direct);
    } else {
        pid_t pid = fork_shell();
        if (pid == 0) {
            int out = s->out;
            s->out = -1;
            for (int j = 0; j < nc; j++)
                close_stage(&st[j]); /* or we would never see EPIPE */
            trap_sig_default(SIGPIPE);
            output direct = {o.buf, o.len, o.len, out, 0};
            out_flush(&direct);
            _exit(0);
        }
        s->pid = -pid; /* reap it, but keep the builtin's own status */
    }
    free(o.buf);
    close_stage(s);
}

static void read_all(int fd, strbuf *sb);

/**
 * @brief Close what is left of a pipeline, reap every child, and work out the
 * status.
 * @param st    The stages.
 * @param nc    Number of commands.
 * @param total Number of stage slots (one more when capturing).
 * @param jb   The job, under job control. Else nullptr.
 * @return Status of the last command, or with `pipefail` of the last one
 *         that failed.
 */
static int pipe_finish(stage *st, int nc, int total, job *jb) {
    for (int i = 0; i < total; i++)
        close_stage(&st[i]);
    if (jb) {
        /* Job control: the job is waited for (and may stop) as a unit. */
        job_wait_fg(jb);
        for (int i = 0; i < nc; i++) {
            if (st[i].pid > 0)
                st[i].status = job_status_of(jb, st[i].pid);
        }
        job_release(jb);
    } else {
        for (int i = 0; i < nc; i++) {
            if (st[i].pid > 0)
                st[i].status = wait_fg(st[i].pid);
            else if (st[i].pid < 0)
                wait_fg(-st[i].pid);
        }
    }
    for (int i = 0; i < nc; i++) {
        if (!mvs_outs_finish(&st[i].mvs, true) && st[i].status == 0)
            st[i].status = 1;
    }
    int status = st[nc - 1].status;
    if (opt.pipefail && !status) {
        for (int i = 0; i < nc; i++) {
            if (st[i].status)
                status = st[i].status;
        }
    }
    return status;
}

/**
 * @brief Run a pipeline.
 *
 * Normally the last stage runs in this shell unless it is an external
 * command.  With `cap`, the pipeline is the body of a command
 * substitution: every stage is launched as a child, the last one writing
 * to a pipe that is collected into `cap`, so `$(grep x f | cut -f1)`
 * costs two spawns and no fork.
 *
 * @param n     The N_PIPE node.
 * @param flags Evaluation flags.
 * @param cap   Where to collect the output, or nullptr.
 * @return The pipeline's exit status.
 */
static int eval_pipe(node *n, unsigned flags, strbuf *cap) {
    int nc = n->u.pipe.n;
    int total = cap ? nc + 1 : nc; /* slot nc holds the capture pipe */
    node **cmds = n->u.pipe.cmds;
    stage *st = arena_alloc(&scratch, (size_t)total * sizeof *st);
    stage *last = &st[nc - 1];
    node *lc = cmds[nc - 1];
    for (int i = 0; i < total; i++)
        st[i] = (stage){.in = -1, .out = -1};

    for (int i = 0; i < total - 1; i++) {
        int p[2];
        if (sys_pipe(p) < 0) {
            int errnum = errno;
            for (int j = 0; j < total; j++)
                close_stage(&st[j]);
            sh_error("cannot create pipe: %s", strerror(errnum));
        }
        st[i].out = p[1];
        st[i + 1].in = p[0];
    }

    /*
     * Whatever preparing the earlier stages does to shell variables must
     * not outlive them: they are, notionally, subshells.
     */
    /*
     * Under job control the pipeline is one job in one process group, and
     * every stage is a process, the last included: a stage running inside
     * the shell could not be stopped with the rest of the job.
     */
    job *jb =
        !cap && jc_active() && !job_launching ? job_begin(n, true) : nullptr;
    varscope vs;
    scope_push(&vs, true, false);
    bool any_deferred = false;
    int nlaunch = cap || jb ? nc : nc - 1;
    for (int i = 0; i < nlaunch; i++) {
        launch_stage(st, total, i, cmds[i]);
        any_deferred |= st[i].deferred;
    }
    scope_pop();

    if (cap || jb) {
        if (any_deferred) {
            struct sigaction ignore = {.sa_handler = SIG_IGN};
            struct sigaction old;
            sigaction(SIGPIPE, &ignore, &old);
            for (int i = nc - 1; i >= 0; i--) {
                if (st[i].deferred)
                    run_deferred(st, total, i, !cap);
            }
            sigaction(SIGPIPE, &old, nullptr);
        }
        if (cap)
            read_all(st[nc].in, cap);
        return pipe_finish(st, nc, total, jb);
    }

    /*
     * The last stage runs in this shell unless it is an external command.
     * An error from here on must not strand the pipes or the children.
     */
    jmploc jl;
    jmploc *prev = exc_handler;
    int saved_loop = loop_depth;
    int saved_dot = dot_depth;
    int saved_func = func_depth;
    volatile bool raised = false;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        bool last_started = false;
        if (lc->kind == N_SIMPLE) {
            simple_prep(lc, &last->sc);
            if (last->sc.argc && last->sc.cmd.kind == C_EXTERNAL) {
                /* Start the reader before any in-shell writer runs. */
                last->status = run_external(&last->sc, 0, last->in, -1,
                                            &last->pid, &last->mvs);
                close_stage(last);
                last_started = true;
            }
        }
        if (any_deferred) {
            /* A reader that has gone away must not kill the shell. */
            struct sigaction ignore = {.sa_handler = SIG_IGN};
            struct sigaction old;
            sigaction(SIGPIPE, &ignore, &old);
            for (int i = nc - 2; i >= 0; i--) {
                if (st[i].deferred)
                    run_deferred(st, nc, i, true);
            }
            sigaction(SIGPIPE, &old, nullptr);
        }
        if (!last_started) {
            redirsave rs;
            redir_push_fd(&rs, 0, last->in);
            last->in = -1;
            if (lc->kind == N_SIMPLE)
                last->status = simple_run(&last->sc, flags & EV_TESTED);
            else
                last->status = eval_node(lc, flags & EV_TESTED);
            if (!redir_pop(false) && last->status == 0)
                last->status = 1;
        }
    } else {
        /*
         * A fatal error in the stage ends the stage, not the script: ksh93
         * and dash both run on after `echo x | echo "${unset?}"`.  Only
         * `exit` in the last stage ends the shell.
         */
        if (exc_code == EXC_EXIT) {
            raised = true;
        } else {
            last->status = exitstatus;
            loop_depth = saved_loop;
            dot_depth = saved_dot;
            func_depth = saved_func;
            skip_kind = SKIP_NONE;
        }
    }
    exc_handler = prev;

    if (raised) {
        pipe_finish(st, nc, total, nullptr);
        exc_raise(exc_code);
    }
    return pipe_finish(st, nc, total, nullptr);
}

/* ---- background commands --------------------------------------------- */

/**
 * @brief Must a background command fork rather than be spawned, because
 *        of what its redirections open?
 *
 * The spawn path opens the redirections in the shell, and a FIFO would
 * make the shell wait for its other end (eval_background()).  Each target
 * is looked at before anything is opened, so the fork path never opens or
 * expands one a second time: a FIFO, or a target whose expansion could
 * have an effect (a command substitution, `${x=y}`, `$((i+=1))`), forks.
 */
static bool bg_redirs_need_fork(const redir *r) {
    for (; r; r = r->next) {
        if (r->op == R_DUPIN || r->op == R_DUPOUT || r->op == R_HERE ||
            r->op == R_HERESTR)
            continue;
        if (!r->target)
            return true;
        for (const wpart *p = r->target->parts; p; p = p->next) {
            if (p->kind == P_CMDSUB || p->kind == P_ARITH ||
                (p->kind == P_PARAM && p->u.param->arg))
                return true;
        }
        const char *path = expand_string(r->target->parts, XS_TILDE);
        struct stat st;
        if (stat(path, &st) == 0 && S_ISFIFO(st.st_mode))
            return true;
    }
    return false;
}

/**
 * @brief Did an enclosing command redirect standard input explicitly?
 *
 * Then a background command inside it keeps that input instead of
 * /dev/null: `{ cat & wait; } <file` reads the file, as in bash and
 * FreeBSD sh.  POSIX puts /dev/null only "before any explicit
 * redirections".  The redirections in force are the save sets on the
 * stack, so an error that unwinds them forgets this too.
 */
static bool stdin_redirected(void) {
    for (const redirsave *sv = redir_top; sv; sv = sv->prev) {
        if (sv->stdin_set)
            return true;
    }
    return false;
}

/**
 * @brief Run a command in the background (`command &`).
 *
 * An external command is spawned. Anything else is forked.  Without job
 * control the child ignores SIGINT and SIGQUIT and reads /dev/null.
 */
static int eval_background(node *body) {
    simple_cmd sc;
    bool prepped = false;
    pid_t pid = 0;
    struct sigaction ignore = {.sa_handler = SIG_IGN};
    varscope vs;

    scope_push(&vs, true, false);
    if (body->kind == N_SIMPLE) {
        if (!guarded_prep(body, &sc)) {
            scope_pop();
            return exitstatus;
        }
        prepped = true;
    }
    /*
     * With job control the command gets a process group of its own and
     * keeps its stdin and signal settings: it is the group, not ignored
     * signals, that protects it from the keyboard.
     */
    job *jb = jc_active() ? job_begin(body, false) : nullptr;
    if (prepped && sc.argc && sc.cmd.kind == C_EXTERNAL &&
        !bg_redirs_need_fork(body->redirs)) {
        /*
         * Without job control the child inherits "ignored", which spawn
         * cannot set, so the shell ignores SIGINT and SIGQUIT itself for
         * the moment.  They are blocked meanwhile, not lost: a SIGINT sent
         * to the shell just then (`{ trap - INT; cmd & wait; } &` and
         * `kill -INT`) is delivered once the shell's own handling is back.
         * The child starts with the mask from before.
         *
         * One gap is left: a signal that arrives after sigprocmask() and
         * before sigaction(SIG_IGN) is pending when SIG_IGN is set, and
         * setting SIG_IGN discards it (POSIX; Linux does).  Only forking
         * closes it, as the child can then ignore the signals by itself;
         * on Linux that costs twice as much per background command.
         * FreeBSD's execution/bg12 hits the gap in about 1% of runs.
         *
         * The redirections are opened here, in the shell.  Opening a FIFO
         * waits for its other end, which may be the shell's own next
         * command (`cmd <fifo & echo x >fifo`), so bg_redirs_need_fork()
         * sent that case down the fork path below, where only the child
         * waits.
         */
        sigset_t block;
        sigset_t old_mask;
        struct sigaction old_int;
        struct sigaction old_quit;
        jmploc jl;
        jmploc *prev = exc_handler;
        int null = -1;
        if (!jb) {
            sigemptyset(&block);
            sigaddset(&block, SIGINT);
            sigaddset(&block, SIGQUIT);
            if (!stdin_redirected())
                null = sys_open("/dev/null", O_RDONLY, 0);
            sigprocmask(SIG_BLOCK, &block, &old_mask);
            sigaction(SIGINT, &ignore, &old_int);
            sigaction(SIGQUIT, &ignore, &old_quit);
            spawn_sigmask = &old_mask;
        }
        bool raised = false;
        if (setjmp(jl.buf) == 0) {
            exc_catch(&jl);
            run_external(&sc, 0, jb ? -1 : null, -1, &pid, nullptr);
        } else {
            raised = true;
        }
        exc_handler = prev;
        if (!jb) {
            spawn_sigmask = nullptr;
            sigaction(SIGINT, &old_int, nullptr);
            sigaction(SIGQUIT, &old_quit, nullptr);
            sigprocmask(SIG_SETMASK, &old_mask, nullptr);
            if (null >= 0)
                close(null);
        }
        if (raised) /* the handler puts the variable scope back */
            exc_raise(exc_code);
        scope_pop();
        if (jb)
            job_end_bg(jb);
        else if (pid > 0)
            jobs_add(pid, body);
        return 0;
    }
    pid = fork_shell();
    if (pid == 0) {
        if (!jb) {
            trap_async_ignore();
            int null = stdin_redirected() ? -1 : open("/dev/null", O_RDONLY);
            if (null >= 0) {
                dup2(null, 0);
                close(null);
            }
        }
        if (prepped)
            child_simple(&sc);
        child_eval(body);
    }
    scope_pop();
    if (jb)
        job_end_bg(jb);
    else
        jobs_add(pid, body);
    return 0;
}

/* ---- command substitution -------------------------------------------- */

/**
 * @brief Read a descriptor to end of file into a string builder.
 */
static void read_all(int fd, strbuf *sb) {
    for (;;) {
        sb_reserve(sb, 4096);
        ssize_t n = read(fd, sb->s + sb->len, 4096);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return;
        sb->len += (size_t)n;
    }
}

/**
 * @brief Run a command substitution in a forked subshell (the general case).
 * @param n  The command.
 * @param sc Its prepared form if it is a simple command, else nullptr.
 * @param sb Receives the output.
 * @return The exit status.
 */
static int cmdsub_fork(node *n, simple_cmd *sc, strbuf *sb) {
    int p[2];
    if (sys_pipe(p) < 0)
        sh_error("cannot create pipe: %s", strerror(errno));
    pid_t pid = fork_shell();
    if (pid == 0) {
        dup2(p[1], 1);
        close(p[0]);
        close(p[1]);
        if (sc)
            child_simple(sc);
        child_eval(n);
    }
    close(p[1]);
    read_all(p[0], sb);
    close(p[0]);
    return wait_fg(pid);
}

/**
 * @brief Collect `$( )` from an external command, or the message of a
 *        missing one, through a pipe.
 *
 * Read even when nothing started: `x=$(/no/such 2>&1)` has its message
 * in the pipe already.  If expanding a redirection raises an error
 * (`x=$(cmd >${u?})`), the pipe is closed before the error goes on.
 *
 * @param sc The command, C_EXTERNAL or C_NOTFOUND.
 * @param sb Receives the output.
 * @return Its status.
 */
static int cmdsub_pipe(simple_cmd *sc, strbuf *sb) {
    int p[2];
    if (sys_pipe(p) < 0)
        sh_error("cannot create pipe: %s", strerror(errno));
    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf)) {
        exc_handler = prev;
        close(p[0]);
        close(p[1]);
        exc_raise(exc_code);
    }
    exc_catch(&jl);
    pid_t pid = 0;
    mvs_outs mvs = {};
    if (SYS_MVS && sc->cmd.kind == C_EXTERNAL)
        sys_pipe_writer(p[0], p[1], sc->cmd.path);
    int status = sc->cmd.kind == C_EXTERNAL
                     ? run_external(sc, 0, -1, p[1], &pid, &mvs)
                     : report_notfound(sc, -1, p[1]);
    exc_handler = prev;
    close(p[1]);
    read_all(p[0], sb);
    if (pid > 0) {
        status = wait_fg(pid);
        if (!mvs_outs_finish(&mvs, true) && status == 0)
            status = 1;
    } else {
        (void)mvs_outs_finish(&mvs, false);
    }
    close(p[0]);
    return status;
}

/* ---- command substitution without a fork ----------------------------- */

/** @brief Is a command substitution running without a fork? */
UNITY_STATIC bool forkless_active(void) {
    return fl_top != nullptr;
}

/**
 * @brief Before `cd` in a forkless substitution: remember where the shell
 *        is, once, so that the end of the substitution can go back.
 */
UNITY_STATIC void forkless_before_cd(void) {
    if (fl_top && !fl_top->cwd_saved) {
        cwd_save(&fl_top->cwd);
        fl_top->cwd_saved = true;
    }
}

/**
 * @brief Make the innermost forkless substitution a real subshell, now.
 *
 * Called before anything whose effect could not be put back: a command
 * that writes on descriptor 1, a pipeline, a background job, a function
 * definition, a trap or job builtin (BI_FORK).  The shell's state at this
 * point is exactly the subshell's, so the child carries on from here with
 * its output going to a pipe, and returns to cmdsub_forkless() only to
 * exit.  The shell unwinds to cmdsub_forkless() (EXC_SUBFORK), which
 * keeps what was collected so far and reads the rest from the pipe.
 * Outside a forkless substitution it does nothing.
 */
UNITY_STATIC void forkless_need_fork(void) {
    forkless *f = fl_top;
    if (!f)
        return;
    int p[2];
    if (sys_pipe(p) < 0)
        sh_error("cannot create pipe: %s", strerror(errno));
    pid_t pid = fork_shell_try(); /* the child's fl_top is nullptr */
    if (pid < 0) {
        int err = errno;
        close(p[0]);
        close(p[1]);
        sh_error("cannot fork: %s", strerror(err));
    }
    if (pid == 0) {
        dup2(p[1], 1);
        close(p[0]);
        close(p[1]);
        free(out1.buf); /* what came before is the shell's to keep */
        out1 = (output){.fd = 1};
        f->child = true;
        return;
    }
    close(p[1]);
    f->pid = pid;
    f->rd = p[0];
    exc_raise(EXC_SUBFORK);
}

/**
 * @brief Can `$(function ...)` run without a fork here?
 *
 * Not when an ERR or DEBUG trap is set, which would run inside the
 * substitution as the shell's own, and not under job control, where `set`
 * would bring job control in line with a subshell's view (jc_sync()).
 */
static bool forkless_ok(void) {
    bool ok = true;
    if (trap_err_set || trap_debug_set || jc_active())
        ok = false;
    return ok;
}

/**
 * @brief Run `$(function ...)` in the shell itself, as ksh93 does.
 *
 * A fork costs about 150 us of CPU on z/OS for the 5 us a short helper
 * function needs (DESIGN.md, "A function in $( )").  The subshell is
 * simulated: output collects in memory, variables in a capturing scope, and the
 * options, working directory, `getopts` position, `$RANDOM`, `SECONDS`
 * and `$_` are put back at the end.  `exit` and errors end the
 * substitution, not the shell.  What cannot be put back forks
 * (forkless_need_fork()), and the output is the part collected here
 * followed by the child's.
 *
 * @param sc The command, a function call.
 * @param sb Receives the output.
 * @return Its exit status.
 */
static int cmdsub_forkless(simple_cmd *sc, strbuf *sb) {
    forkless f = {.prev = fl_top, .pid = -1, .rd = -1};
    forkless *volatile fp = &f; /* changed by forkless_need_fork() */
    output saved_out = out1;
    options saved_opt = opt;
    bool saved_sub = in_subshell;
    int saved_loop = loop_depth;
    int saved_dot = dot_depth;
    int saved_func = func_depth;
    size_t saved_gpos = getopts_pos();
    var_hidden hidden;
    var_hidden_save(&hidden);
    arena_marker mark = arena_mark(&scratch);
    varscope vs;
    jmploc *prev = exc_handler;
    volatile int status;

    scope_push(&vs, true, false);
    out1 = (output){.fd = OUT_MEM};
    in_subshell = true;
    fl_top = fp;
    if (setjmp(fp->jl.buf) == 0) {
        exc_catch(&fp->jl);
        status = simple_run(sc, 0);
    } else {
        status = exitstatus; /* exit, an error, or EXC_SUBFORK (below) */
    }
    exc_handler = prev;
    if (fp->child)
        exit_shell(status); /* the subshell forked off has finished */
    fl_top = fp->prev;
    output got = out1;
    out1 = saved_out;
    scope_pop();
    opt = saved_opt;
    in_subshell = saved_sub;
    loop_depth = saved_loop;
    dot_depth = saved_dot;
    func_depth = saved_func;
    skip_kind = SKIP_NONE;
    getopts_set_pos(saved_gpos);
    var_hidden_restore(&hidden);
    if (fp->cwd_saved)
        cwd_restore(&fp->cwd);
    arena_release(&scratch, mark);
    sb_put(sb, got.buf, got.len);
    free(got.buf);
    if (fp->rd >= 0) {
        read_all(fp->rd, sb);
        close(fp->rd);
        status = wait_fg(fp->pid);
    }
    return status;
}

/**
 * @brief Open the file of `$(<file)`: text is converted as `<` converts it.
 */
static int open_input(const redir *r, const char *path, char *err, size_t errsz,
                      char *left, size_t leftsz) {
    if (MVS_PATH(path))
        return sys_mvs_open_in(path, var_get("TMPDIR"), err, errsz, left,
                               leftsz);
    if (!SYS_MVS)
        return sys_open(path, O_RDONLY, 0);
    tag_mode mode = r->fd == 0 ? tag_redir[TAG_IN] : TAG_UNSET;
    if (mode == TAG_UNSET)
        sys_fifo_tag(path);
    int fd = sys_open(path, O_RDONLY, 0);
    if (fd >= 0)
        sys_redir_tag(fd, path, TAG_IN, mode, false);
    return fd;
}

/** An in-process stand-in for a subshell is running: it has no jobs. */
bool subshell_jobless;

/**
 * @brief Does any word in `w` contain a command substitution?
 */
static bool words_has_cmdsub(const word *w) {
    for (; w; w = w->next) {
        for (const wpart *p = w->parts; p; p = p->next) {
            if (p->kind == P_CMDSUB)
                return true;
        }
    }
    return false;
}

/**
 * @brief Can `w` be expanded before changing the working directory?
 *
 * Rejects command substitutions (which could observe CWD) and, unless
 * `set -f` is active, any unquoted parameter/arithmetic expansion or
 * unquoted glob metacharacter (which would glob against the parent's CWD).
 */
static bool words_cwd_free(const word *w) {
    for (; w; w = w->next) {
        for (const wpart *p = w->parts; p; p = p->next) {
            if (p->kind == P_CMDSUB)
                return false;
            if (opt.noglob || p->quoted)
                continue;
            if (p->kind == P_PARAM || p->kind == P_ARITH)
                return false;
            if (p->kind == P_LIT &&
                simd_has_any4(p->u.lit.s, p->u.lit.len, '*', '?', '[', '('))
                return false;
        }
    }
    return true;
}

/**
 * @brief Does `PATH` contain any relative or empty component?
 */
static bool path_has_relative(void) {
    const char *path = var_get("PATH");
    if (!path)
        path = default_path;
    if (!*path)
        return true;
    for (const char *p = path;;) {
        if (*p != '/')
            return true;
        const char *colon = simd_strchr(p, ':');
        if (!colon)
            return false;
        p = colon + 1;
    }
}

/**
 * @brief Does any assignment word in `a` set `PATH`?
 */
static bool assigns_set_path(const word *a) {
    for (; a; a = a->next) {
        if (a->assign_len == 4 && a->parts && a->parts->kind == P_LIT &&
            a->parts->u.lit.len >= 4 && !memcmp(a->parts->u.lit.s, "PATH", 4))
            return true;
    }
    return false;
}

/**
 * @brief Are all redirections independent of the working directory?
 */
static bool redirs_cwd_free(const redir *r) {
    for (; r; r = r->next) {
        if (r->op == R_DUPIN || r->op == R_DUPOUT || r->op == R_HERE ||
            r->op == R_HERESTR)
            continue;
        if (!r->target || !r->target->plain || r->target->plain[0] != '/')
            return false;
    }
    return true;
}

/**
 * @brief Are all redirections unaffected by a child's `umask`?
 */
static bool redirs_umask_free(const redir *r) {
    for (; r; r = r->next) {
        if (r->op == R_OUT || r->op == R_CLOBBER || r->op == R_APPEND ||
            r->op == R_RDWR)
            return false;
    }
    return true;
}

/**
 * @brief Run `(cd dir && cmd)`, `(umask m && cmd)`, or their `$(...)`
 *        forms without `fork()`, using `sys_spawn()`'s `cwd`/`umask` support.
 *
 * Pre-checks every constraint before touching any state so the fast path
 * never falls back after printing `cd -` output or diagnostics.
 *
 * @param body       The subshell or command-substitution body.
 * @param cap        Output buffer for `$(...)`, or nullptr for `( ... )`.
 * @param status_out Receives the exit status when this function returns true.
 * @return true if handled without forking; false to fall back to fork().
 */
static bool try_subshell_spawn(node *body, strbuf *cap, int *status_out) {
    if (!body || (body->kind != N_AND && body->kind != N_SEQ))
        return false;

    node *pref[2];
    node_kind pop[2];
    unsigned pflag[2];
    int npref;
    node *right = body->u.bin.right;
    node *left = body->u.bin.left;
    if (left->kind == N_AND || left->kind == N_SEQ) {
        pref[0] = left->u.bin.left;
        pop[0] = left->kind;
        pref[1] = left->u.bin.right;
        pop[1] = body->kind;
        npref = 2;
    } else {
        pref[0] = left;
        pop[0] = body->kind;
        npref = 1;
    }

    bool has_cd = false;
    bool has_umask = false;
    for (int i = 0; i < npref; i++) {
        node *p = pref[i];
        if (!p || p->kind != N_SIMPLE || p->redirs || p->u.simple.assigns ||
            !p->u.simple.args || !p->u.simple.args->plain)
            return false;
        cmdinfo ci;
        find_command(p->u.simple.args->plain, &ci, 0,
                     &p->u.simple.args->known.cmd);
        if (ci.kind != C_BUILTIN)
            return false;
        if (ci.bi->flags & BI_CD) {
            if (has_cd || !sys_spawn_has_chdir() || !var_is_plain("PWD") ||
                !var_is_plain("OLDPWD"))
                return false;
            has_cd = true;
            pflag[i] = BI_CD;
        } else if (ci.bi->flags & BI_UMASK) {
            if (has_umask || !sys_spawn_has_umask())
                return false;
            has_umask = true;
            pflag[i] = BI_UMASK;
        } else {
            return false;
        }
    }
    if (npref == 2 && words_has_cmdsub(pref[1]->u.simple.args))
        return false;

    if (!right || right->kind != N_SIMPLE || !right->u.simple.args ||
        !right->u.simple.args->plain ||
        assigns_set_path(right->u.simple.assigns))
        return false;
    if (has_cd) {
        const char *cmd = right->u.simple.args->plain;
        if (cmd[0] != '/' && (simd_strchr(cmd, '/') || path_has_relative()))
            return false;
        if (!words_cwd_free(right->u.simple.args) ||
            !words_cwd_free(right->u.simple.assigns) ||
            !redirs_cwd_free(right->redirs))
            return false;
    }
    if (has_umask && (words_has_cmdsub(right->u.simple.args) ||
                      words_has_cmdsub(right->u.simple.assigns) ||
                      !redirs_umask_free(right->redirs)))
        return false;

    cmdinfo rci;
    find_command(right->u.simple.args->plain, &rci, 0,
                 &right->u.simple.args->known.cmd);
    if (rci.kind != C_EXTERNAL || !rci.path || rci.path[0] != '/')
        return false;

    bool outer_jobless = subshell_jobless;
    if (!cap)
        subshell_jobless = true;
    varscope vs;
    scope_push(&vs, true, false);

    spawn_override ov = {};
    for (int i = 0; i < npref; i++) {
        simple_cmd psc;
        if (!guarded_prep(pref[i], &psc)) {
            subshell_jobless = outer_jobless;
            scope_pop();
            *status_out = exitstatus;
            return true;
        }
        int st;
        if (pflag[i] == BI_CD) {
            const char *dir = nullptr;
            const char *new_pwd = nullptr;
            const char *old_pwd = nullptr;
            bool should_print = false;
            st = builtin_cd_resolve(psc.argc, psc.argv, &dir, &new_pwd,
                                    &old_pwd, &should_print);
            if (st == 0) {
                var_set("OLDPWD", old_pwd, V_EXPORT);
                var_set("PWD", new_pwd, V_EXPORT);
                ov.cwd = dir;
                if (should_print) {
                    if (cap) {
                        sb_puts(cap, new_pwd);
                        sb_putc(cap, '\n');
                    } else {
                        out_printf(&out1, "%s\n", new_pwd);
                        st = finish_builtin(0);
                    }
                }
            }
        } else {
            mode_t mask = 0;
            bool has_mask = false;
            bool symbolic = false;
            st = builtin_umask_parse(psc.argc, psc.argv, &mask, &has_mask,
                                     &symbolic);
            if (st == 0) {
                if (has_mask) {
                    ov.set_umask = true;
                    ov.umask = mask;
                } else if (cap) {
                    builtin_umask_format(mask, symbolic, cap);
                } else {
                    strbuf tmp;
                    sb_init(&tmp, &scratch);
                    builtin_umask_format(mask, symbolic, &tmp);
                    out_puts(&out1, sb_cstr(&tmp));
                    st = finish_builtin(0);
                }
            }
        }
        if (st != 0 && pop[i] == N_AND) {
            subshell_jobless = outer_jobless;
            scope_pop();
            *status_out = st;
            return true;
        }
    }

    simple_cmd sc;
    if (!guarded_prep(right, &sc)) {
        subshell_jobless = outer_jobless;
        scope_pop();
        *status_out = exitstatus;
        return true;
    }

    spawn_override saved_ov = spawn_ov;
    spawn_ov = ov;
    volatile int status = 0;
    volatile bool raised = false;
    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        status = cap ? cmdsub_pipe(&sc, cap)
                     : run_external(&sc, 0, -1, -1, nullptr, nullptr);
    } else {
        raised = true;
    }
    exc_handler = prev;
    spawn_ov = saved_ov;
    subshell_jobless = outer_jobless;
    scope_pop();
    if (raised)
        exc_raise(exc_code);
    *status_out = status;
    return true;
}

/**
 * @brief Pick the cheapest way to run a command substitution and collect its
 * output.
 *
 * `$(<file)` is read directly. A pure builtin runs in the shell, and so
 * does a function, until it does something that needs the real subshell
 * (cmdsub_forkless()). An external command is spawned. A pipeline spawns
 * its stages. Only the rest forks.
 */
static int cmdsub_collect(node *n, strbuf *sb) {
    if (n->kind == N_PIPE)
        return eval_pipe(n, 0, sb);
    if ((n->kind == N_AND || n->kind == N_SEQ) && !trap_err_set &&
        !trap_debug_set) {
        int status = 0;
        if (try_subshell_spawn(n, sb, &status))
            return status;
    }
    if (n->kind != N_SIMPLE)
        return cmdsub_fork(n, nullptr, sb);

    const redir *r = n->redirs;
    if (!n->u.simple.args && !n->u.simple.assigns && r && !r->next &&
        r->op == R_IN) {
        /* $(<file): read the file ourselves (including MVS data sets/DDs). */
        const char *path = expand_string(r->target->parts, XS_TILDE);
        char err[128] = {};
        char left[PATH_MAX] = {};
        int fd = open_input(r, path, err, sizeof err, left, sizeof left);
        if (fd < 0) {
            int errnum = errno;
            const char *why = sh_tmpfile_error(errnum, left);
            if (*left)
                sh_warn("cannot open %s: %s (temporary file created as %s may "
                        "remain linked)",
                        path, why, left);
            else if (*err)
                sh_warn("cannot open %s: %s: %s", path, why, err);
            else
                sh_warn("cannot open %s: %s", path, why);
            errno = errnum;
            return 1;
        }
        read_all(fd, sb);
        close(fd);
        return 0;
    }

    simple_cmd sc;
    if (!guarded_prep(n, &sc))
        return exitstatus;
    if (sc.argc && sc.cmd.kind == C_EXTERNAL)
        return cmdsub_pipe(&sc, sb);
    if (is_pure(&sc)) {
        output o = {.fd = OUT_MEM};
        int status = run_pure(&sc, &o);
        sb_put(sb, o.buf, o.len);
        free(o.buf);
        return status;
    }
    if (sc.argc && sc.cmd.kind == C_FUNC && forkless_ok())
        return cmdsub_forkless(&sc, sb);
    if (sc.argc && sc.cmd.kind == C_NOTFOUND) {
        if (!n->redirs)
            return simple_run(&sc, 0); /* the message goes to our stderr */
        return cmdsub_pipe(&sc, sb);
    }
    return cmdsub_fork(n, &sc, sb);
}

/**
 * @brief Run a command substitution.
 * @param n    The command, or nullptr for an empty `$()`.
 * @param lenp Receives the length of the output.
 * @return The output with trailing newlines removed, in scratch memory.
 */
UNITY_STATIC char *cmdsub_run(node *n, size_t *lenp) {
    strbuf sb;
    sb_init(&sb, &scratch);
    int status = 0;
    if (n) {
        /* Its processes are the shell's own, never part of a job that
         * happens to be half launched (a pipeline stage's arguments). */
        job *launching = job_launching;
        varscope vs;
        job_launching = nullptr;
        scope_push(&vs, true, false);
        status = cmdsub_collect(n, &sb);
        scope_pop();
        job_launching = launching;
    }
    /*
     * A NUL cannot live in a shell string.  Drop it, as ash and dash do,
     * instead of cutting the output short at the first one.
     */
    const char *nul = sb.len ? simd_memchr(sb.s, '\0', sb.len) : nullptr;
    if (nul) {
        char *to = sb.s + (size_t)(nul - sb.s);
        for (const char *from = nul; from < sb.s + sb.len; from++)
            if (*from)
                *to++ = *from;
        sb.len = (size_t)(to - sb.s);
    }
    while (sb.len && sb.s[sb.len - 1] == '\n')
        sb.len--;
    exitstatus = status;
    cmdsub_ran = true;
    cmdsub_status = status;
    *lenp = sb.len;
    return sb_cstr(&sb);
}

/* ---- compound commands ----------------------------------------------- */

/**
 * @brief After a loop body: must the loop stop?
 *
 * A `continue` for this loop is absorbed and the loop carries on.
 */
static bool loop_should_stop(void) {
    if (skip_kind == SKIP_NONE)
        return false;
    if (skip_kind == SKIP_RETURN)
        return true;
    if (--skip_count > 0)
        return true; /* aimed at an enclosing loop */
    bool is_break = skip_kind == SKIP_BREAK;
    skip_kind = SKIP_NONE;
    return is_break;
}

/**
 * @brief Run a `while` or `until` loop.
 */
static int eval_loop(node *n, unsigned flags) {
    int status = 0;
    loop_depth++;
    for (;;) {
        int test = eval_node(n->u.loop.cond, EV_TESTED);
        if (skip_kind == SKIP_RETURN) { /* `while return 4` returns 4 */
            status = test;
            break;
        }
        if (skip_kind != SKIP_NONE) {
            if (loop_should_stop())
                break;
            continue;
        }
        if ((test == 0) != (n->kind == N_WHILE))
            break;
        status = eval_node(n->u.loop.body, flags & EV_TESTED);
        if (loop_should_stop())
            break;
    }
    loop_depth--;
    return status;
}

/**
 * @brief Run one `select` pass: menu, prompt, one line of answer.
 *
 * Kept apart from eval_for() only so the `for` case stays readable.
 *
 * @param n   The loop node.
 * @param flags Evaluation flags.
 * @param words The words the menu offers.
 * @param count How many there are.
 * @return The status of the last command run in the body.
 */
static int select_loop(node *n, unsigned flags, char **words, int count) {
    int status = 0;
    for (;;) {
        for (int i = 0; i < count; i++)
            out_printf(&out2, "%d) %s\n", i + 1, words[i]);
        const char *ps3 = var_get("PS3");
        out_puts(&out2, ps3 ? ps3 : "#? ");
        out_flush(&out2);
        if (builtin_read_reply() != 0) {
            /* End of input ends the loop with status 1, as ksh88 and bash do,
             * even when the last pass through the body succeeded. */
            status = 1;
            break;
        }
        const char *reply = var_get("REPLY");
        if (!reply || !*reply) /* a blank line only prompts again */
            continue;
        char *end;
        long pick = strtol(reply, &end, 10);
        bool chosen = *end == '\0' && pick >= 1 && pick <= count;
        var_set(n->u.for_.var, chosen ? words[pick - 1] : "", 0);
        status = eval_node(n->u.for_.body, flags & EV_TESTED);
        if (loop_should_stop())
            break;
    }
    return status;
}

/**
 * @brief Run a `for` or `select` loop.
 */
static int eval_for(node *n, unsigned flags) {
    int count;
    char **words;
    shparam held = {0, nullptr, nullptr};
    if (n->u.for_.has_in) {
        words = expand_words(n->u.for_.words, &count, false);
    } else {
        /* A `set --` in the body replaces the parameters, so the words this
         * loop iterates over need a reference of their own. */
        held = shellparam;
        params_hold(&held);
        count = held.n;
        words = arena_alloc(&scratch, ((size_t)count + 1) * sizeof *words);
        memcpy(words, held.p, (size_t)count * sizeof *words);
    }
    volatile int status = 0;
    jmploc jl;
    jmploc *prev = exc_handler;
    volatile bool raised = false;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        loop_depth++;
        if (n->u.for_.menu) {
            status = select_loop(n, flags, words, count);
        } else {
            for (int i = 0; i < count; i++) {
                var_set(n->u.for_.var, words[i], 0);
                status = eval_node(n->u.for_.body, flags & EV_TESTED);
                if (loop_should_stop())
                    break;
            }
        }
        loop_depth--;
    } else {
        loop_depth--;
        raised = true;
    }
    exc_handler = prev;
    params_free(&held);
    if (raised)
        exc_raise(exc_code);
    return status;
}

/**
 * @brief Run a `case` command.
 */
static int eval_case(node *n, unsigned flags) {
    const char *subject = expand_string(n->u.case_.subject->parts, XS_TILDE);
    const char *end = subject + strlen(subject);
    int status = 0;
    bool matched = false;
    for (caseitem *it = n->u.case_.items; it; it = it->next) {
        if (!matched) {
            for (const word *w = it->patterns; w; w = w->next) {
                if (pat_match(expand_pattern(w->parts), subject, end)) {
                    matched = true;
                    break;
                }
            }
        }
        if (matched) {
            /* An empty item reached through ;& keeps the status of the
             * last command run, as POSIX 2024 words it: `case x in x)
             * false ;& y) esac` is 1. */
            if (it->body)
                status = eval_node(it->body, flags);
            if (!it->fallthrough || skip_kind != SKIP_NONE)
                break;
        }
    }
    return status;
}

/**
 * @brief Run `( list )` in a forked copy of the shell, or in this process if
 * the shell was about to exit anyway.
 */
static int eval_subshell(node *n, unsigned flags) {
    if (!(flags & EV_EXIT) || trap_after_last()) {
        if (!job_launching && !opt.errexit && subshell_in_process(n)) {
            simple_cmd sc;
            varscope vs;
            /* Expansion may assign (${x=1}), so undo it on the way out.
             * A subshell has no jobs, even run here: `( jobs )` and
             * `( echo "$(jobs)" )` list none. */
            bool outer_jobless = subshell_jobless;
            subshell_jobless = true;
            scope_push(&vs, true, false);
            bool ok = guarded_prep(n->u.body, &sc);
            if (ok && is_pure(&sc)) {
                int status = run_pure(&sc, &out1);
                subshell_jobless = outer_jobless;
                scope_pop();
                return status;
            }
            subshell_jobless = outer_jobless;
            if (ok && (sc.cmd.bi->flags & BI_CD)) {
                int status;
                builtin_cd_isolated(sc.argc, sc.argv, &status);
                status = finish_builtin(status);
                scope_pop();
                return status;
            }
            scope_pop();
            if (!ok)
                return exitstatus;
        }
        if (!n->redirs && !job_launching && !opt.errexit && !trap_err_set &&
            !trap_debug_set) {
            int status = 0;
            if (try_subshell_spawn(n->u.body, nullptr, &status))
                return status;
        }
        job *jb = jc_active() && !job_launching ? job_begin(n, true) : nullptr;
        pid_t pid = fork_shell();
        if (pid) {
            if (!jb)
                return wait_fg(pid);
            int status = job_wait_fg(jb);
            job_release(jb);
            return status;
        }
    } else {
        trap_reset_child(); /* already the last thing this shell does */
        in_subshell = true;
    }
    /* `( false; echo x ) || y`: errexit is ignored inside, too. */
    if (flags & EV_TESTED)
        opt.errexit = false;
    redirsave rs;
    if (n->redirs && !redir_push(n->redirs, &rs))
        exit_shell(1);
    child_eval(n->u.body);
}

/**
 * @brief Evaluate a command tree.
 *
 * Scratch memory used by the command is released when it finishes.  After
 * a failing command the ERR trap and `errexit` are applied, and pending
 * trap actions run.
 *
 * @param n     The command, or nullptr for an empty one.
 * @param flags EV_EXIT if nothing follows the command, EV_TESTED if its
 *              status is being tested.
 * @return The exit status, also left in `$?`.
 */
static int eval_node(node *n, unsigned flags) {
    if (!n)
        return exitstatus = 0;
#ifdef ZASH_FUZZ
    if (fuzz_step_limit())
        exc_raise(EXC_ERROR);
#endif
    if (opt.noexec && !opt.interactive)
        return exitstatus;

    arena_marker mark = arena_mark(&scratch);
    redirsave rs;
    bool redirected = false;
    bool leaf = false; /* a command whose failure triggers errexit */
    int status = 0;

    if (n->redirs && n->kind != N_SIMPLE && n->kind != N_SUBSHELL) {
        if (!redir_push(n->redirs, &rs)) {
            arena_release(&scratch, mark);
            return exitstatus = redir_fail_status();
        }
        if ((flags & EV_EXIT) && !trap_after_last() && !forkless_active())
            redir_forget_saved(); /* nothing runs after: no putting back */
        redirected = true;
        flags &= ~EV_EXIT;
    }

    switch (n->kind) {
    case N_SIMPLE: {
        simple_cmd sc;
        simple_prep(n, &sc);
        /* For eval and `.`, which run commands of their own: `eval false ||
         * true` must not trip errexit inside the eval either. */
        bool outer_tested = cmd_tested;
        cmd_tested = (flags & EV_TESTED) != 0;
        status = simple_run(&sc, flags);
        cmd_tested = outer_tested;
        leaf = true;
        break;
    }
    case N_PIPE:
        forkless_need_fork(); /* the last stage writes on descriptor 1 */
        status = eval_pipe(n, flags, nullptr);
        leaf = true;
        break;
    case N_SUBSHELL:
        status = eval_subshell(n, flags);
        leaf = true;
        break;
    case N_SEQ:
        /* Walk the right-leaning chain without recursing on it. */
        for (;;) {
            eval_node(n->u.bin.left, flags & EV_TESTED);
            status = exitstatus;
            if (skip_kind != SKIP_NONE)
                break;
            n = n->u.bin.right;
            if (n->kind != N_SEQ) {
                status = eval_node(n, flags);
                break;
            }
        }
        break;
    case N_AND:
    case N_OR:
        status = eval_node(n->u.bin.left, EV_TESTED);
        if (skip_kind == SKIP_NONE && (status == 0) == (n->kind == N_AND))
            status = eval_node(n->u.bin.right, flags);
        break;
    case N_NOT:
        status = eval_node(n->u.body, EV_TESTED);
        /*
         * `! return 1` returns 1 and `! break` leaves the loop with 0: the
         * jump happens before `!` acts.
         */
        if (skip_kind == SKIP_NONE)
            status = !status;
        break;
    case N_TIME:
        status = eval_time(n, flags);
        break;
    case N_BG:
        forkless_need_fork(); /* the job and $! are the subshell's */
        status = eval_background(n->u.body);
        break;
    case N_GROUP:
        status = eval_node(n->u.body, flags);
        break;
    case N_IF:
        if (eval_node(n->u.if_.cond, EV_TESTED) == 0 && skip_kind == SKIP_NONE)
            status = eval_node(n->u.if_.then_part, flags);
        else if (skip_kind == SKIP_NONE)
            status = eval_node(n->u.if_.else_part, flags);
        break;
    case N_WHILE:
    case N_UNTIL:
        status = eval_loop(n, flags);
        break;
    case N_FOR:
        status = eval_for(n, flags);
        break;
    case N_CASE:
        status = eval_case(n, flags);
        break;
    case N_FUNC:
        forkless_need_fork(); /* the function table is not put back */
        func_define(n->u.func.name, n->u.func.body, n->u.func.arena,
                    n->u.func.ksh, n->lineno);
        break;
    case N_COND:
        cur_lineno = n->lineno;
        if (opt.xtrace) {
            char *text = node_text(n);
            out_printf(&out2, "%s%s\n", xtrace_prefix(), text);
            out_flush(&out2);
            free(text);
        }
        status = eval_cond(n->u.cond);
        leaf = true;
        break;
    case N_ARITH:
        /* (( expr )): true when the value is not zero. */
        cur_lineno = n->lineno;
        status = expand_arith_value(n->u.arith) == 0;
        leaf = true;
        break;
    }

    if (redirected && !redir_pop(false) && status == 0)
        status = 1;
    arena_release(&scratch, mark);
    exitstatus = status;
    if (leaf && status && !(flags & EV_TESTED) && skip_kind == SKIP_NONE) {
        /* Only reached when a command has failed: the ERR trap and
         * errexit cost a successful command nothing. */
        if (trap_err_set)
            trap_run_err();
        if (opt.errexit)
            exc_raise(EXC_EXIT);
    }
    if (leaf && trap_debug_set && skip_kind == SKIP_NONE)
        trap_run_debug();
    if (trap_pending)
        trap_poll();
    return status;
}

/* ---- the read-eval loop ---------------------------------------------- */

/** @brief Most end-of-files in a row an interactive shell ignores. */
static constexpr int EOF_IGNORE_MAX = 50;

/** Commands run_input() has run, so `eval ''` can tell it ran none. */
unsigned long commands_run;

/* ---- eval's parse cache ---------------------------------------------- */

/*
 * A script that fakes arrays with `eval "bal_$acct=\$((cur + \$2))"` in a
 * loop parses the same few strings over and over: in
 * bench/realistic/settle.sh parsing them was a fifth of the run.  A string
 * that is one complete command keeps its tree here and runs it again
 * without parsing.
 *
 * The key is the text and the input line it was read at, because the
 * tree's line numbers count from that line.  The only outside thing a
 * parse reads is the alias table, so an entry is good while alias_gen is
 * what it was then.  Under `set -n` a string is parsed and not run (a
 * trap action at exit), so the cache is not used.  The tree stays in the
 * arena it was parsed into, which the entry holds a reference to; so
 * does a function the string defined, and a run in progress.
 */

/** @brief One parsed string. */
typedef struct evc_ent {
    node *n;            /**< the command, or nullptr if the slot is free */
    arena *a;           /**< holds `n` and `text` */
    const char *text;   /**< the string */
    size_t len;         /**< its length */
    unsigned hash;      /**< evc_hash() of it */
    int line;           /**< input line it was read at */
    int end_line;       /**< the string's line number when parsed */
    unsigned long gen;  /**< alias_gen when parsed */
    unsigned long used; /**< evc_clock when last used */
} evc_ent;

/** @brief Sets of the cache, chosen by hash. */
static constexpr size_t EVC_SETS = 256;
/** @brief Entries in a set; the least recently used one is replaced. */
static constexpr size_t EVC_WAYS = 4;
/** @brief Longest string kept: a long one is rarely run twice. */
static constexpr size_t EVC_MAXLEN = 1024;

/** @brief The cache, made by the first string offered to it: a script that
 * never evals keeps its static data as it was. */
static evc_ent (*evc)[EVC_WAYS];
static unsigned long evc_clock;

/** @brief A string as eval_string() offers it to the cache. */
typedef struct evc_key {
    const char *text;
    size_t len;
    unsigned hash;
    int line;
} evc_key;

/** @brief Handed from eval_string() to the run_input() it calls. */
static evc_key evc_offer;

/** @brief FNV-1a. */
static unsigned evc_hash(const char *s, size_t len) {
    unsigned h = 2166136261u;
    for (size_t i = 0; i < len; i++)
        h = (h ^ (unsigned char)s[i]) * 16777619u;
    return h;
}

/**
 * @brief The cached parse of a string read at a line, if there is a good
 *        one.
 */
static evc_ent *evc_find(const char *s, size_t len, unsigned h, int line) {
    if (!evc)
        return nullptr;
    evc_ent *set = evc[h % EVC_SETS];
    for (size_t w = 0; w < EVC_WAYS; w++) {
        evc_ent *e = &set[w];
        if (!e->n || e->hash != h || e->len != len || e->line != line ||
            !simd_memeq(e->text, s, len))
            continue;
        if (e->gen != alias_gen) { /* parsed with other aliases */
            arena_unref(e->a);
            e->n = nullptr;
            return nullptr;
        }
        e->used = ++evc_clock;
        return e;
    }
    return nullptr;
}

/**
 * @brief Keep the tree of a string eval_string() offered.
 * @param k        The string.
 * @param n        Its one command.
 * @param a        The arena that holds it. A reference is taken.
 * @param end_line The string's line number after parsing it.
 */
static void evc_store(const evc_key *k, node *n, arena *a, int end_line) {
    if (!evc)
        evc =
            memset(xmalloc(EVC_SETS * sizeof *evc), 0, EVC_SETS * sizeof *evc);
    evc_ent *set = evc[k->hash % EVC_SETS];
    evc_ent *e = &set[0];
    for (size_t w = 0; w < EVC_WAYS; w++) {
        if (!set[w].n) {
            e = &set[w];
            break;
        }
        if (set[w].used < e->used)
            e = &set[w];
    }
    if (e->n)
        arena_unref(e->a);
    a->refs++;
    *e = (evc_ent){
        .n = n,
        .a = a,
        .text = arena_strndup(a, k->text, k->len),
        .len = k->len,
        .hash = k->hash,
        .line = k->line,
        .end_line = end_line,
        .gen = alias_gen,
        .used = ++evc_clock,
    };
}

/**
 * @brief Is nothing but blanks and newlines left in a string being read?
 */
static bool src_blank(const input_src *in) {
    for (const char *p = in->p; p < in->end; p++) {
        if (*p != ' ' && *p != '\t' && *p != '\n')
            return false;
    }
    return true;
}

/**
 * @brief Run a cached string as run_input() would have run it.
 *
 * An empty string input stands in for the text, at the line the parse
 * left it at, so that `$LINENO` and a nested `eval` see what they would
 * have.
 */
static int evc_run(evc_ent *e, unsigned flags) {
    if (input_depth >= NEST_MAX || stack_low())
        sh_error("eval or . nested too deeply");
    arena *a = e->a;
    node *n = e->n;
    arena_marker mark = arena_mark(&scratch);
    jmploc jl;
    jmploc *prev = exc_handler;
    a->refs++; /* the entry may be replaced while `n` runs */
    input_push_string("", 0);
    input->lineno = e->end_line;
    input_depth++;
    if (setjmp(jl.buf)) {
        exc_handler = prev;
        arena_unref(a);
        input_depth--;
        exc_raise(exc_code);
    }
    exc_catch(&jl);
    commands_run++;
    eval_node(n, flags & RI_TESTED ? EV_TESTED : 0);
    if (job_list && !opt.interactive)
        jobs_reap();
    exc_handler = prev;
    arena_release(&scratch, mark);
    input_depth--;
    input_pop();
    arena_unref(a);
    return exitstatus;
}

/**
 * @brief Read commands from the current input and run them until it ends.
 * @param flags RI_TOP for the main loop (recover from errors at a
 *              terminal), RI_EXEC_LAST if the last command may replace
 *              the shell.
 * @return The status of the last command.
 */
UNITY_STATIC int run_input(unsigned flags) {
    if (input_depth >= NEST_MAX || stack_low())
        sh_error("eval or . nested too deeply");
    int caught = 0;
    alignas(max_align_t) char pstate[PARSER_STATE_SIZE];
    /* A string offered to the cache is parsed small: the cache keeps it. */
    arena *volatile pa = flags & RI_CACHE ? arena_new_small() : arena_new();
    arena_marker mark = arena_mark(&scratch);
    jmploc jl;
    jmploc *prev = exc_handler;
    int saved_loop = loop_depth;
    volatile int eofs_ignored = 0; /* in a row; read after longjmp */
    bool recover =
        ((flags & RI_TOP) && opt.interactive) || (flags & RI_RECOVER);
    /* eval_string()'s string, whose first command may be cached */
    input_src *offered = flags & RI_CACHE ? input : nullptr;
    evc_key key = offered ? evc_offer : (evc_key){};

    input_depth++;
    /*
     * A trap, or `fc` running its editor, runs eval_string() while the outer
     * parse is half way through a command; its parse_command() moves the
     * static arena pointer and parser_reset() drops the pending tokens.
     * Every way out of this function restores what the caller was in the
     * middle of, so no nested eval can leave it parsing a freed arena.
     */
    parser_save(pstate);
    if (!recover) {
        /*
         * An error or exit unwinding through here drops this level's
         * parse arena. Without this it leaks once per error that an
         * outer handler (command, a subshell, the prompt) catches.
         * One setjmp() per eval, `.` or script, not per command.
         */
        if (setjmp(jl.buf)) {
            caught = exc_code;
            goto cleanup;
        }
        exc_catch(&jl);
    }
    for (;;) {
        if (recover) {
            if (setjmp(jl.buf)) {
                /* An error at the prompt: tidy up and prompt again. */
                if (exc_code == EXC_EXIT) {
                    caught = EXC_EXIT;
                    goto cleanup;
                }
                arena_release(&scratch, mark);
                parser_reset();
                input_discard_line();
                skip_kind = SKIP_NONE;
                loop_depth = saved_loop;
                dot_depth = 0;
                job_launching = nullptr;
            }
            exc_catch(&jl);
            if (flags & RI_TOP)
                prompt_state = 1;
        }
        bool eof = false;
        node *n = parse_command(pa, &eof);
        if (offered) {
            /* Only a string that is one command, all of it parsed. */
            if (n && input == offered && (eof || src_blank(offered)))
                evc_store(&key, n, pa, offered->lineno);
            offered = nullptr;
        }
        if (n && (!opt.noexec || opt.interactive)) {
            input_sync();
            bool last = (flags & RI_EXEC_LAST) && (eof || input_at_end());
            commands_run++;
            eval_node(n, (last ? EV_EXIT : 0) |
                             (flags & RI_TESTED ? EV_TESTED : 0));
            if (job_list && !opt.interactive)
                jobs_reap();
        }
        arena_release(&scratch, mark);
        if (pa->refs > 1) { /* a function now owns this arena */
            arena_unref(pa);
            pa = arena_new();
        } else {
            arena_reset(pa);
        }
        /*
         * A hung-up terminal reads as end-of-file for ever, so a shell
         * that ignores it (ignoreeof, with SIGHUP ignored) would spin.
         * Ignore at most EOF_IGNORE_MAX in a row, as FreeBSD sh does.
         */
        if (!eof) {
            eofs_ignored = 0;
        } else if (recover && input->tty && eofs_ignored < EOF_IGNORE_MAX &&
                   interact_refuse_eof()) {
            eofs_ignored++;
            input->eof = false; /* ^D ignored: prompt again */
            continue;
        }
        /* break, continue and return all leave an eval or `.` file at
         * once: `eval "break; echo no"` does not echo. */
        if (eof || skip_kind != SKIP_NONE)
            break;
    }

cleanup:
    exc_handler = prev;
    arena_unref(pa);
    parser_restore(pstate);
    input_depth--;
    if (caught)
        exc_raise(caught);
    return exitstatus;
}

/**
 * @brief Run the commands in a string (`eval`, trap actions, `-c`).
 *
 * Its lines count from the line of the command running it, so $LINENO in
 * `eval` text is the line of the `eval`, and in a trap action the line the
 * signal interrupted.  The enclosing input's own count is no use: its
 * parser has read past the command's newline, and a function's body was
 * parsed long before.
 */
UNITY_STATIC int eval_string(const char *s, unsigned flags) {
    int saved = cur_lineno;
    int line = saved > 0 ? saved : input ? input->lineno : 1;
    size_t len = strlen(s);
    if (len <= EVC_MAXLEN && !opt.noexec) {
        unsigned h = evc_hash(s, len);
        evc_ent *e = evc_find(s, len, h, line);
        if (e) {
            int status = evc_run(e, flags);
            cur_lineno = saved;
            return status;
        }
        evc_offer = (evc_key){s, len, h, line};
        flags |= RI_CACHE;
    }
    input_push_string(s, len);
    input->lineno = line;
    run_input(flags);
    input_pop();
    cur_lineno = saved;
    return exitstatus;
}

/**
 * @brief eval_string() for a caller that has to clean up before an error or
 *        `exit` in the string unwinds past it.
 * @param s      The commands.
 * @param caught Receives the exception raised, or 0 if none was.
 * @return The commands' exit status (meaningless when `*caught` is set).
 *
 * The caller frees what it holds and then, if `*caught`, re-raises it with
 * exc_raise(*caught).
 */
UNITY_STATIC int eval_string_caught(const char *s, int *caught) {
    jmploc jl;
    jmploc *prev = exc_handler;
    volatile int status = 0;
    *caught = 0;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        status = eval_string(s, 0);
    } else {
        *caught = exc_code;
    }
    exc_handler = prev;
    return status;
}
