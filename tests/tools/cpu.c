/**
 * @file cpu.c
 * @brief CPU time one command costs, in microseconds, for bench/run.sh.
 *
 *   cpu out prog [arg ...]
 *
 * runs prog with its standard output in the file out, waits for it, and
 * prints the CPU time it and the descendants it waited for were charged:
 * user plus system, in microseconds.  The exit status is prog's (128 plus
 * the signal number if a signal ended it), so the caller can still tell a
 * shell that lacks a feature from one that ran.
 *
 * A shell's `times` builtin is not fine enough for this.  It reports
 * times(), which counts in clock ticks of 1/100 s on z/OS and Linux both,
 * and most benchmarks cost under a tenth of a second on z/OS: a row that
 * read 0.03 was three ticks, give or take one.  getrusage() returns the
 * same CPU time to the microsecond on both systems.
 *
 * Only the sum is printed, because on z/OS the split is not measured.
 * There, getrusage() takes the address space's total CPU and reports a
 * fixed three quarters of it as user and one quarter as system, whatever
 * the program did: a pure arithmetic loop and a loop of 5,000
 * redirections split exactly alike (z/OS 3.1, 2026-12-06).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <unistd.h>

static long long usec(struct timeval t) {
    return (long long)t.tv_sec * 1000000 + t.tv_usec;
}

static long long total(const struct rusage *r) {
    return usec(r->ru_utime) + usec(r->ru_stime);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: cpu out prog [arg ...]\n");
        return 2;
    }
    struct rusage before, after;
    if (getrusage(RUSAGE_CHILDREN, &before) < 0) {
        perror("cpu: getrusage");
        return 2;
    }
    fflush(stdout);
    pid_t pid = fork();
    if (pid < 0) {
        perror("cpu: fork");
        return 2;
    }
    if (pid == 0) {
        int fd = open(argv[1], O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (fd < 0 || dup2(fd, 1) < 0) {
            perror(argv[1]);
            _exit(126);
        }
        if (fd != 1)
            close(fd);
        execvp(argv[2], argv + 2);
        perror(argv[2]);
        _exit(127);
    }
    int st;
    while (waitpid(pid, &st, 0) < 0) {
        if (errno != EINTR) {
            perror("cpu: waitpid");
            return 2;
        }
    }
    if (getrusage(RUSAGE_CHILDREN, &after) < 0) {
        perror("cpu: getrusage");
        return 2;
    }
    printf("%lld\n", total(&after) - total(&before));
    if (WIFEXITED(st))
        return WEXITSTATUS(st);
    return WIFSIGNALED(st) ? 128 + WTERMSIG(st) : 1;
}
