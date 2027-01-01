/**
 * @file stubs.c
 * @brief Default stand-ins for the shell symbols a libFuzzer harness does
 *        not link.
 *
 * Each harness links a few modules of the shell; the rest of what those
 * modules call is stubbed.  The stubs most harnesses need are here, once,
 * and are weak: a harness that links the real definition gets that, and a
 * harness that needs a stub to behave differently defines its own, which
 * replaces the one here.  Stubs only one harness needs stay in it.
 */
#define _GNU_SOURCE /* RTLD_NEXT */
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <regex.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#include "../src/ast.h"
#include "../src/exec.h"
#include "../src/expand.h"
#include "../src/interact.h"
#include "../src/mvsfmt.h"
#include "../src/parser.h"
#include "../src/shell.h"
#include "../src/sys.h"
#include "../src/var.h"

#define WEAK __attribute__((weak))

/*
 * glibc's regcomp() copies what a repetition applies to, so memory doubles
 * with each `+` in `a++++`, and bounds multiply in `((a{99}){99}){99}`.  That
 * is glibc's to fix: refuse such an expression as it does when memory runs
 * out, and fuzz what the shell does with the rest.
 */
int regcomp(regex_t *restrict rx, const char *restrict re, int flags) {
    unsigned repeats = 0;
    unsigned bounds = 0;
    for (const char *p = re; *p; p++) {
        repeats += *p == '+' || *p == '*' || *p == '?';
        bounds += *p == '{';
    }
    if (repeats > 8 || bounds > 1)
        return REG_ESPACE;
    static int (*real)(regex_t *restrict, const char *restrict, int);
    if (!real)
        real = (typeof(real))dlsym(RTLD_NEXT, "regcomp");
    return real(rx, re, flags);
}

WEAK bool cmd_tested;
WEAK bool in_subshell;
WEAK bool pure_subshell;
WEAK bool subshell_jobless;
WEAK bool trap_debug_set;
WEAK bool trap_err_set;
WEAK input_src *input;
WEAK int cur_lineno = 1;
WEAK int func_lineno_base;
WEAK int dot_depth;
WEAK int func_depth;
WEAK int loop_depth;
WEAK int skip_count;
WEAK int trap_status = -1;
WEAK job *job_launching;
WEAK job *job_list;
WEAK local_opts *func_local_opts;
WEAK options opt;
WEAK pid_t last_bg_pid;
WEAK redirsave *redir_top;
WEAK skip_type skip_kind;
WEAK unsigned fd_open_mask = 7u;
WEAK varscope *var_scope;
WEAK volatile sig_atomic_t trap_pending;
WEAK const char *arg0 = "fuzz";
WEAK unsigned long commands_run;
WEAK long stat_forks;
WEAK long stat_spawns;

WEAK intmax_t arith_eval(const char *) {
    return 0;
}

WEAK intmax_t arith_eval_kept(const char *, uint64_t *) {
    return 0;
}

WEAK void arith_unwind(void) {
}

WEAK char *cmdsub_run(node *, size_t *len) {
    *len = 3;
    return arena_strndup(&scratch, "sub", 3);
}

WEAK bool describe_in_shell(const char *, bool, bool, unsigned, cmdinfo *ci) {
    memset(ci, 0, sizeof *ci);
    return false;
}

WEAK void describe_line(const char *, const char *, const char *, bool) {
}

WEAK int eval_string(const char *, unsigned) {
    return 0;
}

WEAK int eval_string_caught(const char *, int *caught) {
    *caught = 0;
    return 0;
}

[[noreturn]] WEAK void exit_shell(int) {
    abort();
}

WEAK void find_command(const char *, cmdinfo *ci, unsigned, struct cmdent **) {
    memset(ci, 0, sizeof *ci);
}

WEAK bool forkless_active(void) {
    return false;
}

WEAK void forkless_need_fork(void) {
}

WEAK void hist_add(const char *, size_t, bool) {
}

WEAK char *hist_edit_line(const char *, size_t) {
    return nullptr;
}

WEAK int hist_expand(const char *, size_t, strbuf *) {
    return 0;
}

WEAK void hist_save(void) {
}

WEAK void input_unwind(input_src *) {
}

WEAK bool interact_read(input_src *) {
    return false;
}

WEAK void jc_sync(void) {
}

WEAK void jobs_reap(void) {
}

WEAK int jobs_stopped(void) {
    return 0;
}

WEAK const char *option_letters(void) {
    return "";
}

WEAK bool parser_is_keyword(const char *) {
    return false;
}

WEAK char *path_search(const char *, const char *, bool) {
    return nullptr;
}

WEAK void redir_unwind(redirsave *) {
}

WEAK int run_input(unsigned) {
    return 0;
}

WEAK void scope_push(varscope *, bool, bool) {
}

WEAK void scope_pop(void) {
}

WEAK void scope_unwind(varscope *) {
}

WEAK pid_t shell_pid(void) {
    return 1000;
}

WEAK bool sys_catalog_list(const char *, mvs_name_fn *, void *,
                           bool *truncated) {
    if (truncated)
        *truncated = false;
    return false;
}

WEAK int sys_dd_info(const char *, char *, size_t) {
    return -1;
}

WEAK bool sys_dd_names(mvs_name_fn *, void *) {
    return false;
}

WEAK int sys_dupfd(int, int) {
    return -1;
}

WEAK bool sys_has_catalog(void) {
    return false;
}

WEAK const char *sys_info(sys_info_kind) {
    return nullptr;
}

WEAK bool sys_rmon(mvs_rmon *) {
    errno = ENOSYS;
    return false;
}

WEAK void sys_input_cvt(int) {
}

WEAK bool sys_is_mvs_path(const char *) {
    return false;
}

WEAK bool sys_mvs_access(const char *, char) {
    return false;
}

WEAK bool sys_mvs_close_out(void *, bool) {
    return true;
}

WEAK int sys_mvs_open_in(const char *, const char *, char *err, size_t errsz,
                         char *left, size_t leftsz) {
    if (err && errsz)
        err[0] = '\0';
    if (left && leftsz)
        left[0] = '\0';
    errno = ENOENT;
    return -1;
}

WEAK mvs_kind sys_mvs_stat(const char *, bool) {
    return MVSK_NONE;
}

WEAK int sys_open(const char *, int, mode_t) {
    return -1;
}

WEAK void sys_close_range(int, int) {
}

WEAK void sys_sigaction_set(const sys_sigact *, size_t) {
}

WEAK bool sys_pds_members(const char *, mvs_name_fn *, void *) {
    return false;
}

WEAK bool sys_setid(void) {
    return false;
}

WEAK bool sys_spawn_has_chdir(void) {
    return false;
}

WEAK bool sys_spawn_has_umask(void) {
    return false;
}

WEAK bool sys_dir_open(sys_dir *d, const char *path, bool want_type) {
    DIR *dir = opendir(path);
    if (!dir) {
        *d = (sys_dir){};
        return false;
    }
    *d = (sys_dir){.handle = dir, .want_type = want_type};
    return true;
}

WEAK const char *sys_dir_next(sys_dir *d, sys_dir_type *type_out) {
    const struct dirent *de = readdir(d->handle);
    if (!de)
        return nullptr;
    if (type_out)
        *type_out = SYS_DT_UNKNOWN;
    return de->d_name;
}

WEAK void sys_dir_close(sys_dir *d) {
    if (d->handle) {
        closedir(d->handle);
        d->handle = nullptr;
    }
}

WEAK size_t sys_stack_size(void) {
    return 0;
}

WEAK int sys_tag_set(const char *, const char *, int) {
    return -1;
}

WEAK void sys_tmp_tag(int) {
}

/* The z/OS code (ZASH_LINT_MVS) without any z/OS behind it. */
WEAK tag_mode tag_redir[3];

WEAK tag_mode tag_value(const char *) {
    return TAG_UNSET;
}

WEAK void sys_redir_tag(int, const char *, tag_stream, tag_mode, bool) {
}
WEAK void sys_fifo_tag(const char *) {
}
WEAK void sys_pipe_writer(int, int, const char *) {
}
WEAK void sys_dsn_codeset(const char *) {
}
WEAK void sys_dsn_stdin(int) {
}

WEAK int sys_dsn_ccsid(void) {
    return 0;
}

WEAK bool sys_autocvt_on(void) {
    return false;
}

WEAK bool mvs_outs_finish(mvs_outs *, bool) {
    return true;
}

WEAK int builtin_alloc(int, char **) {
    return 1;
}

WEAK int builtin_free(int, char **) {
    return 1;
}

WEAK int builtin_steplib(int, char **) {
    return 1;
}

WEAK int builtin_sysinfo(int, char **) {
    return 1;
}

WEAK int builtin_tag(int, char **) {
    return 1;
}

WEAK int builtin_withdd(int, char **) {
    return 1;
}

WEAK bool trap_can_run(void) {
    return false;
}

WEAK bool trap_wait_begin(trap_wait *) {
    return false; /* no traps: just block in sys_wait() */
}

WEAK void trap_wait_end(const trap_wait *) {
}

WEAK void trap_poll(void) {
}

WEAK const char *var_get(const char *) {
    return nullptr;
}

/* Harnesses used to define stubs such as sys_open() next to the code that
 * calls them, so the optimizer dropped paths those stubs made dead (`.`
 * opening its file) together with what those paths call.  Defined here, out
 * of sight, the paths stay; these satisfy them. */
WEAK void input_push_fd(int, bool) {
}

WEAK void input_pop(void) {
}

WEAK int read_ahead_fd = -1;

WEAK void read_sync(void) {
}

WEAK void read_sync_file(int) {
}

WEAK const char *expand_quietly(const char *raw, bool) {
    return raw;
}

/* builtin.c's table names every builtin; these are the ones in modules
 * the harnesses that include builtin.c do not link. */
WEAK int builtin_bg(int, char **) {
    return 0;
}

WEAK int builtin_complete(int, char **) {
    return 0;
}

WEAK int builtin_fc(int, char **) {
    return 0;
}

WEAK int builtin_fg(int, char **) {
    return 0;
}

WEAK int builtin_jobs(int, char **) {
    return 0;
}

WEAK int builtin_kill(int, char **) {
    return 0;
}

WEAK int builtin_trap(int, char **) {
    return 0;
}

WEAK int builtin_wait(int, char **) {
    return 0;
}

WEAK int edit_bind(const char *) {
    return 0;
}

WEAK int parse_set_options(int, char **, bool *set_params) {
    *set_params = false;
    return 1;
}

WEAK void edit_bind_list(void) {
}

WEAK bool sys_random_bytes(void *, size_t) {
    return false;
}

WEAK pid_t sys_wait(pid_t, int *, int, struct rusage *) {
    errno = ECHILD;
    return -1;
}

WEAK bool sys_wait_rusage_exact(void) {
    return false;
}

WEAK int sys_prlimit(pid_t, int, const struct rlimit *, struct rlimit *) {
    errno = ENOSYS;
    return -1;
}

WEAK void jobs_time_begin(time_scope *) {
}

WEAK void jobs_time_end(time_scope *) {
}

WEAK int sys_open_dir(const char *) {
    errno = ENOSYS;
    return -1;
}

WEAK int sys_openat_safe(int, const char *, int, mode_t, unsigned) {
    errno = ENOSYS;
    return -1;
}

WEAK int sys_open_nofollow(const char *, int, mode_t) {
    errno = ENOSYS;
    return -1;
}

WEAK bool sys_is_extlink(const char *) {
    return false;
}

WEAK ssize_t sys_read_extlink(const char *, char *, size_t) {
    errno = ENOSYS;
    return -1;
}

WEAK bool sys_proc_info(pid_t, mvs_proc_info *) {
    errno = ENOSYS;
    return false;
}

WEAK ssize_t sys_mvs_sym_subst(const char *, char *, size_t) {
    errno = ENOSYS;
    return -1;
}

WEAK bool sys_csrsi(mvs_csrsi *) {
    errno = ENOSYS;
    return false;
}

WEAK int builtin_invoke(const builtin *bi, int argc, char **argv) {
    return bi && bi->fn ? bi->fn(argc, argv) : 1;
}

WEAK const builtin *cmd_builtin_get(const char *) {
    return nullptr;
}

WEAK const builtin *cmd_builtin_set(const char *, const builtin *) {
    return nullptr;
}

WEAK int dynbuiltin_load(const char *, int, char **) {
    return 1;
}

WEAK int dynbuiltin_unload(int, char **) {
    return 1;
}

WEAK void dynbuiltin_list(void) {
}

WEAK void dynbuiltin_each(void (*)(const char *, void *), void *) {
}
