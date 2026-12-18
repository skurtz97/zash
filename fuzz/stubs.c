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
#include <errno.h>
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

WEAK intmax_t arith_eval(const char *s) {
    (void)s;
    return 0;
}

WEAK void arith_unwind(void) {
}

WEAK char *cmdsub_run(node *n, size_t *len) {
    (void)n;
    *len = 3;
    return arena_strndup(&scratch, "sub", 3);
}

WEAK bool describe_in_shell(const char *name, bool verbose, bool all,
                            unsigned flags, cmdinfo *ci) {
    (void)name;
    (void)verbose;
    (void)all;
    (void)flags;
    memset(ci, 0, sizeof *ci);
    return false;
}

WEAK void describe_line(const char *name, const char *what, const char *terse,
                        bool verbose) {
    (void)name;
    (void)what;
    (void)terse;
    (void)verbose;
}

WEAK int eval_string(const char *s, unsigned flags) {
    (void)s;
    (void)flags;
    return 0;
}

WEAK int eval_string_caught(const char *s, int *caught) {
    (void)s;
    *caught = 0;
    return 0;
}

[[noreturn]] WEAK void exit_shell(int status) {
    (void)status;
    abort();
}

WEAK void find_command(const char *name, cmdinfo *ci, unsigned flags) {
    (void)name;
    (void)flags;
    memset(ci, 0, sizeof *ci);
}

WEAK bool forkless_active(void) {
    return false;
}

WEAK void forkless_need_fork(void) {
}

WEAK void hist_add(const char *line, size_t len, bool append) {
    (void)line;
    (void)len;
    (void)append;
}

WEAK char *hist_edit_line(const char *line, size_t len) {
    (void)line;
    (void)len;
    return nullptr;
}

WEAK int hist_expand(const char *line, size_t len, strbuf *out) {
    (void)line;
    (void)len;
    (void)out;
    return 0;
}

WEAK void hist_save(void) {
}

WEAK void input_unwind(input_src *to) {
    (void)to;
}

WEAK bool interact_read(input_src *in) {
    (void)in;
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

WEAK bool parser_is_keyword(const char *s) {
    (void)s;
    return false;
}

WEAK char *path_search(const char *name, const char *path, bool executable) {
    (void)name;
    (void)path;
    (void)executable;
    return nullptr;
}

WEAK void redir_unwind(redirsave *to) {
    (void)to;
}

WEAK int run_input(unsigned flags) {
    (void)flags;
    return 0;
}

WEAK void scope_push(varscope *s, bool capture, bool is_func) {
    (void)s;
    (void)capture;
    (void)is_func;
}

WEAK void scope_pop(void) {}

WEAK void scope_unwind(varscope *to) {
    (void)to;
}

WEAK pid_t shell_pid(void) {
    return 1000;
}

WEAK bool sys_catalog_list(const char *filter, mvs_name_fn *fn, void *arg,
                           bool *truncated) {
    (void)filter;
    (void)fn;
    (void)arg;
    if (truncated)
        *truncated = false;
    return false;
}

WEAK int sys_dd_info(const char *ddname, char *out, size_t outsz) {
    (void)ddname;
    (void)out;
    (void)outsz;
    return -1;
}

WEAK bool sys_dd_names(mvs_name_fn *fn, void *arg) {
    (void)fn;
    (void)arg;
    return false;
}

WEAK int sys_dupfd(int fd, int min) {
    (void)fd;
    (void)min;
    return -1;
}

WEAK bool sys_has_catalog(void) {
    return false;
}

WEAK const char *sys_info(sys_info_kind kind) {
    (void)kind;
    return nullptr;
}

WEAK void sys_input_cvt(int fd) {
    (void)fd;
}

WEAK bool sys_is_mvs_path(const char *path) {
    (void)path;
    return false;
}

WEAK bool sys_mvs_access(const char *path, char op) {
    (void)path;
    (void)op;
    return false;
}

WEAK bool sys_mvs_close_out(void *out, bool commit) {
    (void)out;
    (void)commit;
    return true;
}

WEAK int sys_mvs_open_in(const char *path, const char *tmpdir) {
    (void)path;
    (void)tmpdir;
    errno = ENOENT;
    return -1;
}

WEAK mvs_kind sys_mvs_stat(const char *path, bool want_kind) {
    (void)path;
    (void)want_kind;
    return MVSK_NONE;
}

WEAK int sys_open(const char *path, int flags, mode_t mode) {
    (void)path;
    (void)flags;
    (void)mode;
    return -1;
}

WEAK bool sys_pds_members(const char *dsn, mvs_name_fn *fn, void *arg) {
    (void)dsn;
    (void)fn;
    (void)arg;
    return false;
}

WEAK bool sys_setid(void) {
    return false;
}

WEAK size_t sys_stack_size(void) {
    return 0;
}

WEAK int sys_tag_set(const char *path, const char *codeset, int text) {
    (void)path;
    (void)codeset;
    (void)text;
    return -1;
}

WEAK void sys_tmp_tag(int fd) {
    (void)fd;
}

WEAK bool trap_can_run(void) {
    return false;
}

WEAK void trap_poll(void) {
}

WEAK const char *var_get(const char *name) {
    (void)name;
    return nullptr;
}

/* Harnesses used to define stubs such as sys_open() next to the code that
 * calls them, so the optimizer dropped paths those stubs made dead (`.`
 * opening its file) together with what those paths call.  Defined here, out
 * of sight, the paths stay; these satisfy them. */
WEAK void input_push_fd(int fd, bool is_stdin) {
    (void)fd;
    (void)is_stdin;
}

WEAK void input_pop(void) {
}

WEAK int read_ahead_fd = -1;

WEAK void read_sync(void) {
}

WEAK void read_sync_file(int fd) {
    (void)fd;
}

WEAK const char *expand_quietly(const char *raw, bool escapes) {
    (void)escapes;
    return raw;
}

/* builtin.c's table names every builtin; these are the ones in modules
 * the harnesses that include builtin.c do not link. */
WEAK int builtin_bg(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}

WEAK int builtin_complete(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}

WEAK int builtin_fc(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}

WEAK int builtin_fg(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}

WEAK int builtin_jobs(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}

WEAK int builtin_kill(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}

WEAK int builtin_trap(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}

WEAK int builtin_wait(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}

WEAK int edit_bind(const char *spec) {
    (void)spec;
    return 0;
}

WEAK int parse_set_options(int argc, char **argv, bool *set_params) {
    (void)argc;
    (void)argv;
    *set_params = false;
    return 1;
}

WEAK void edit_bind_list(void) {
}
