/**
 * @file read.c
 * @brief libFuzzer target for core POSIX builtins in src/builtin.c:
 *        `read` (IFS field splitting, backslash escaping, `-r`, `-d`, `-u`),
 *        `umask` (symbolic mode parser `u=rwx,go-w,+X` and octal),
 *        `getopts` (optstring and OPTIND/OPTARG state machine), and
 *        `echo` / `out_escaped` (XSI backslash escapes) under ASan/UBSan/LSan.
 */
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../src/builtin.c"
#include "../src/expand.h"

/* Minimal stubs for symbols referenced by builtin.c / printf.c / var.c /
 * alias.c. */
options opt;
const char *arg0 = "fuzz-read";
int cur_lineno = 1;
int lineno_base;
redirsave *redir_top;
input_src *input;
pid_t last_bg_pid;
bool in_subshell;
bool pure_subshell; /* printf -v, in printf.c */
int func_depth;
int loop_depth;
int dot_depth;
skip_type skip_kind;
int skip_count;
bool cmd_tested;
local_opts *func_local_opts;
volatile sig_atomic_t trap_pending;
int trap_status = -1;
int break_count;
bool continuing;
bool returning;
int return_status;
bool eval_no_errexit;
bool in_cmdsub;
bool subshell_jobless;

void arith_unwind(void) {
}
intmax_t arith_eval(const char *s) {
    (void)s;
    return 0;
}
void input_sync(void) {
}
int jobs_stopped(void) {
    return 0;
}
void jc_sync(void) {
}
int shell_exec_try(char **argv, char **envp) {
    (void)argv;
    (void)envp;
    return 127;
}
[[noreturn]] void shell_exec(char **argv, char **envp) {
    (void)argv;
    (void)envp;
    abort();
}
void redir_unwind(redirsave *to) {
    (void)to;
}
void input_unwind(input_src *to) {
    (void)to;
}
void trap_poll(void) {
}
void forkless_need_fork(void) {
}
bool forkless_active(void) {
    return false;
}
void forkless_before_cd(void) {
}
bool parser_is_keyword(const char *s) {
    (void)s;
    return false;
}
void find_command(const char *name, cmdinfo *ci, unsigned flags) {
    (void)name;
    (void)flags;
    memset(ci, 0, sizeof *ci);
}
bool func_unset(const char *name) {
    (void)name;
    return false;
}
void hash_clear(void) {
}
void hash_print(void) {
}
int eval_string(const char *s, unsigned flags) {
    (void)s;
    (void)flags;
    return 0;
}
int run_input(unsigned flags) {
    (void)flags;
    return 0;
}
char *path_search(const char *name, const char *path, bool executable) {
    (void)name;
    (void)path;
    (void)executable;
    return nullptr;
}
int parse_set_options(int argc, char **argv, bool *set_params) {
    (void)argc;
    (void)argv;
    *set_params = false;
    return 1;
}
void options_print(bool as_commands) {
    (void)as_commands;
}
const char *option_letters(void) {
    return "";
}
pid_t shell_pid(void) {
    return 1000;
}
void hist_add(const char *line, size_t len, bool append) {
    (void)line;
    (void)len;
    (void)append;
}
int edit_bind(const char *spec) {
    (void)spec;
    return 0;
}
void edit_bind_list(void) {
}
size_t sys_stack_size(void) {
    return 0;
}
int sys_open(const char *path, int flags, mode_t mode) {
    (void)path;
    (void)flags;
    (void)mode;
    return -1;
}
int sys_dupfd(int fd, int min) {
    (void)fd;
    (void)min;
    return -1;
}
const char *sys_info(sys_info_kind kind) {
    (void)kind;
    return nullptr;
}
bool sys_setid(void) {
    return false;
}
int builtin_test(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int builtin_trap(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int builtin_kill(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int builtin_wait(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int builtin_jobs(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int builtin_fg(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int builtin_bg(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int builtin_fc(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int builtin_print(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int builtin_whence(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int builtin_typeset(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int builtin_let(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int builtin_setvar(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int builtin_ulimit(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int builtin_complete(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int builtin_steplib(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}
int builtin_withdd(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}

[[noreturn]] void exit_shell(int status) {
    (void)status;
    abort();
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size < 3 || size > 512)
        return 0;

    unsigned mode = data[0] & 3u;
    size_t len = size - 2;
    char *buf = malloc(len + 1);
    if (!buf)
        return 0;
    memcpy(buf, data + 2, len);
    buf[len] = '\0';

    out1 = (output){.fd = OUT_MEM};
    out2.fd = -1;
    stack_init();
    arena_marker smark = arena_mark(&scratch);
    varscope vs;
    scope_push(&vs, true, false);

    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        if (mode == 0) {
            /* 1. builtin `read`: pipe fuzzed data into `read -u <fd>`. */
            int p[2];
            if (pipe(p) == 0) {
                (void)write_all(p[1], buf, len);
                close(p[1]);
                static const char *const ifs_vals[] = {" \t\n", ":", " :,", ""};
                var_set("IFS", ifs_vals[data[1] & 3u], 0);
                char fdstr[16];
                snprintf(fdstr, sizeof fdstr, "%d", p[0]);
                char delim[2] = {(char)(data[1] & 16u ? ':' : '\n'), '\0'};
                char *argv[10];
                int argc = 0;
                argv[argc++] = "read";
                if (data[1] & 4u)
                    argv[argc++] = "-r";
                if (data[1] & 8u) {
                    argv[argc++] = "-d";
                    argv[argc++] = delim;
                }
                argv[argc++] = "-u";
                argv[argc++] = fdstr;
                argv[argc++] = "v1";
                argv[argc++] = "v2";
                argv[argc++] = "v3";
                argv[argc] = nullptr;
                (void)b_read(argc, argv);
                close(p[0]);
            }
        } else if (mode == 1) {
            /* 2. builtin `umask`: symbolic & octal mode parser. */
            mode_t saved = umask(0022);
            char *argv[] = {"umask", buf, nullptr};
            (void)b_umask(2, argv);
            char *argv_s[] = {"umask", "-S", nullptr};
            (void)b_umask(2, argv_s);
            umask(saved);
        } else if (mode == 2) {
            /* 3. builtin `getopts`: optstring + argv state machine. */
            var_set("OPTIND", "1", 0);
            getopts_set_pos(0);
            char *argv[12];
            int argc = 0;
            argv[argc++] = "getopts";
            char *p = buf;
            char *end = buf + len;
            char *optstr = p;
            char *nul = memchr(p, '\0', (size_t)(end - p));
            if (nul) {
                p = nul + 1;
                argv[argc++] = optstr;
                argv[argc++] = "optvar";
                while (p <= end && argc < 11) {
                    argv[argc++] = p;
                    nul = memchr(p, '\0', (size_t)(end - p));
                    if (!nul)
                        break;
                    p = nul + 1;
                }
                argv[argc] = nullptr;
                for (int step = 0; step < 8; step++) {
                    if (b_getopts(argc, argv) != 0)
                        break;
                }
            }
        } else {
            /* 4. `echo` / `out_escaped` backslash escape decoder. */
            char *argv[] = {"echo", (data[1] & 1u) ? "-n" : buf, buf, nullptr};
            (void)b_echo(3, argv);
            (void)out_escaped(&out1, buf, false);
        }
    }
    exc_handler = prev;
    scope_pop();
    free(out1.buf);
    out1 = (output){.fd = -1};
    arena_release(&scratch, smark);
    free(buf);
    return 0;
}
