/**
 * @file cpu.c
 * @brief CPU time one command costs, in microseconds, for bench/run.sh.
 *
 *   cpu timefile prog [arg ...]
 *
 * runs prog, waits for it, and writes to timefile the CPU time it and the
 * descendants it waited for were charged: user plus system, in
 * microseconds.  prog keeps cpu's standard input and output, so the caller
 * captures its output exactly as it would capture the shell's own: through
 * a pipe.  On z/OS that matters, because a shell writing to a file
 * chooses the file's character set itself (zash tags it IBM-1047, the oksh
 * port writes untagged ASCII), and two right answers would then compare
 * unequal.  The exit status is prog's (128 plus the signal number if a
 * signal ended it), so the caller can still tell a shell that lacks a
 * feature from one that ran.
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
        fprintf(stderr, "usage: cpu timefile prog [arg ...]\n");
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
    FILE *f = fopen(argv[1], "w");
    if (!f || fprintf(f, "%lld\n", total(&after) - total(&before)) < 0 ||
        fclose(f) != 0) {
        perror(argv[1]);
        return 2;
    }
    if (WIFEXITED(st))
        return WEXITSTATUS(st);
    return WIFSIGNALED(st) ? 128 + WTERMSIG(st) : 1;
}
