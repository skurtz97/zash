/**
 * @file jobs.c
 * @brief libFuzzer target for `%job` spec parsing (`job_find`) and the `jobs`
 *        builtin (`builtin_jobs`, formatting `-l`/`-p`/`-r`/`-s`) in
 *        src/jobs.c under ASan/UBSan/LSan.
 */
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#include "../src/jobs.c"
#include "../src/expand.h"
#include "../src/parser.h"
#include "../src/var.h"

/* Minimal stubs for symbols referenced by jobs.c / util.c. */
options opt;
const char *arg0 = "fuzz-jobs";
int cur_lineno = 1;
varscope *var_scope;
redirsave *redir_top;
input_src *input;
bool in_subshell;
bool pure_subshell;
bool subshell_jobless;
volatile sig_atomic_t trap_pending;

void arith_unwind(void) {
}
void redir_unwind(redirsave *to) {
    (void)to;
}
void scope_unwind(varscope *to) {
    (void)to;
}
void input_unwind(input_src *to) {
    (void)to;
}
void trap_poll(void) {
}
void trap_jobctl(bool on) {
    (void)on;
}
void trap_note(int sig) {
    (void)sig;
}
bool trap_can_run(void) {
    return false;
}
char *node_text(const node *n) {
    (void)n;
    return xstrdup("cmd");
}
bool sys_spawn_gives_tty(void) {
    return false;
}
int sys_dupfd(int fd, int min) {
    (void)fd;
    (void)min;
    return -1;
}
const char *sys_strsignal(int sig) {
    (void)sig;
    return "Signal";
}
size_t sys_stack_size(void) {
    return 0;
}
[[noreturn]] void exit_shell(int status) {
    (void)status;
    abort();
}

/** @brief Allocate one heap job for fuzzing (builtin_jobs may free done jobs).
 */
static job *make_job(int id, pid_t pgid, proc p, const char *text, job *next) {
    job *j = xmalloc(sizeof *j);
    proc *pp = xmalloc(sizeof *pp);
    *pp = p;
    *j = (job){
        .next = next,
        .id = id,
        .pgid = pgid,
        .procs = pp,
        .nprocs = 1,
        .text = xstrdup(text),
    };
    return j;
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size < 2 || size > 512)
        return 0;

    unsigned mode = data[0] % 2u;
    size_t len = size - 1;
    char *buf = malloc(len + 1);
    if (!buf)
        return 0;
    memcpy(buf, data + 1, len);
    buf[len] = '\0';

    /* Seed three representative jobs (running, stopped, done). */
    job *j3 = make_job(3, 1003, (proc){.pid = 1003, .status = 0, .done = true},
                       "make check", nullptr);
    job *j2 =
        make_job(2, 1002, (proc){.pid = 1002, .sig = SIGSTOP, .stopped = true},
                 "vi notes.txt", j3);
    job *j1 = make_job(1, 1001, (proc){.pid = 1001}, "sleep 60 | cat", j2);
    job_list = j1;

    out1 = (output){.fd = OUT_MEM};
    out2.fd = -1;
    stack_init();
    arena_marker smark = arena_mark(&scratch);

    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        if (mode == 0) {
            /* 1. Direct %job spec parsing. */
            (void)job_find(buf);
        } else {
            /* 2. `jobs` builtin with fuzzed flags and specs. */
            char *argv[12];
            int argc = 0;
            argv[argc++] = "jobs";
            char *p = buf;
            char *end = buf + len;
            while (p <= end && argc < 11) {
                argv[argc++] = p;
                char *nul = memchr(p, '\0', (size_t)(end - p));
                if (!nul)
                    break;
                p = nul + 1;
            }
            argv[argc] = nullptr;
            (void)builtin_jobs(argc, argv);
        }
    }
    exc_handler = prev;

    jobs_forget();
    free(out1.buf);
    out1 = (output){.fd = -1};
    arena_release(&scratch, smark);
    free(buf);
    return 0;
}
