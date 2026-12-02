/**
 * @file spawn.c
 * @brief Wall and CPU cost of starting a program N times.
 *
 * `bench/le-init.sh` cannot use a shell loop for this: on z/OS the shell
 * is a 31-bit LE program, so its own child would pay a different LE
 * price than a 64-bit start, and the difference would be lost.  Here
 * only one child exists at a time, so its cost is the interval between
 * two clock readings, and the CPU it was charged is the difference in
 * `times()` child time.
 *
 *   spawn prog n [NAME=VALUE ...]
 *
 * prints two numbers, milliseconds per start: wall, then child CPU.  A
 * child that does not exit 0 stops the run: the timing would be of a
 * failure, not of a start.  Any NAME=VALUE after the count is set in the
 * child only, before the exec -- `_CEE_RUNOPTS` is read by the child's
 * LE, and setting it here instead would change this process too.
 *
 * The child's environment is built by hand and handed to `execve`,
 * because this process is itself an LE program: `putenv` changes the C
 * library's `environ`, and LE keeps its own copy, so a `putenv` here is
 * silently not passed on.  (`_CEE_RUNOPTS` exported from a non-LE shell
 * does reach a child; that is why the mistake is invisible from a shell.)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/times.h>

extern char **environ;

static double ms_between(struct timespec a, struct timespec b) {
    return (double)(b.tv_sec - a.tv_sec) * 1000.0 +
           (double)(b.tv_nsec - a.tv_nsec) / 1000000.0;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: spawn prog n [NAME=VALUE ...]\n");
        return 2;
    }
    long n = strtol(argv[2], nullptr, 10);
    if (n <= 0) {
        fprintf(stderr, "spawn: n must be positive\n");
        return 2;
    }

    /* environ, plus one slot per NAME=VALUE, plus the nullptr. */
    int nenv = 0;
    while (environ[nenv] != nullptr)
        nenv++;
    char **envp = calloc((size_t)nenv + (size_t)(argc - 3) + 1u, sizeof *envp);
    if (envp == nullptr) {
        fprintf(stderr, "spawn: out of memory\n");
        return 1;
    }
    for (int i = 0; i < nenv; i++)
        envp[i] = environ[i];
    int ne = nenv;
    for (int k = 3; k < argc; k++) {
        char *eq = strchr(argv[k], '=');
        size_t len = eq == nullptr ? 0 : (size_t)(eq - argv[k]) + 1u;
        int done = 0;
        for (int i = 0; eq != nullptr && i < nenv; i++) {
            if (strncmp(envp[i], argv[k], len) == 0) {
                envp[i] = argv[k];
                done = 1;
                break;
            }
        }
        if (!done)
            envp[ne++] = argv[k];
    }

    struct timespec t0, t1;
    struct tms tm;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (long i = 0; i < n; i++) {
        pid_t pid = fork();
        if (pid < 0) {
            perror("fork");
            return 1;
        }
        if (pid == 0) {
            char *cargv[2] = {argv[1], nullptr};
            execve(argv[1], cargv, envp);
            perror(argv[1]);
            _exit(127);
        }
        int status;
        if (waitpid(pid, &status, 0) < 0) {
            perror("waitpid");
            return 1;
        }
        if (!WIFEXITED(status)) {
            fprintf(stderr, "spawn: %s did not exit (status %d)\n", argv[1],
                    status);
            return 1;
        }
        if (WEXITSTATUS(status) != 0) {
            fprintf(stderr, "spawn: %s exited %d\n", argv[1],
                    WEXITSTATUS(status));
            return 1;
        }
    }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    if (times(&tm) == (clock_t)-1) {
        perror("times");
        return 1;
    }

    double wall = ms_between(t0, t1) / (double)n;
    double cpu = (double)(tm.tms_cutime + tm.tms_cstime) * 1000.0 /
                 (double)sysconf(_SC_CLK_TCK) / (double)n;
    printf("%.2f %.2f\n", wall, cpu);
    return 0;
}
