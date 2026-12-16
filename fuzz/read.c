/**
 * @file read.c
 * @brief libFuzzer target for core POSIX builtins in src/builtin.c:
 *        `read` (IFS field splitting, backslash escaping, `-r`, `-d`, `-u`,
 *        a pipe read a byte at a time, a file's read-ahead kept),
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
int break_count;
bool continuing;
bool returning;
int return_status;
bool eval_no_errexit;
bool in_cmdsub;

void input_sync(void) {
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
void forkless_before_cd(void) {
}
bool func_unset(const char *name) {
    (void)name;
    return false;
}
void hash_clear(void) {
}
void hash_print(void) {
}
void options_print(bool as_commands) {
    (void)as_commands;
}
int builtin_test(int argc, char **argv) {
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
            /* 1. builtin `read`: fuzzed data into `read -u <fd>`, from a
             *    pipe, or from a regular file three times in a row, which
             *    keeps what the first read past its line for the next. */
            int p[2] = {-1, -1};
            bool file = data[1] & 32u;
            if (file) {
                /* A deleted file, reopened read-only so it is kept. */
                static int wfd = -1;
                if (wfd < 0) {
                    char path[] = "/tmp/zash-fuzz-read.XXXXXX";
                    wfd = mkstemp(path);
                    if (wfd >= 0)
                        unlink(path);
                }
                char proc[64];
                snprintf(proc, sizeof proc, "/proc/self/fd/%d", wfd);
                if (wfd >= 0 && ftruncate(wfd, 0) == 0 &&
                    pwrite(wfd, buf, len, 0) == (ssize_t)len)
                    p[0] = open(proc, O_RDONLY);
            } else if (pipe(p) == 0) {
                (void)write_all(p[1], buf, len);
                close(p[1]);
            }
            if (p[0] >= 0) {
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
                for (int k = 0; k < (file ? 3 : 1); k++)
                    (void)b_read(argc, argv);
                read_sync(); /* as a redirection would before the close */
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
