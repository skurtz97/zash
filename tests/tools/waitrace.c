/**
 * @file waitrace.c
 * @brief Send a signal in the instant before a shell blocks in waitpid().
 *
 * `wait` must be interrupted by a trapped signal even if it arrives after
 * the shell has tested for one and before waitpid() blocks.  By chance that
 * happens once in hundreds of runs. With this library in `LD_PRELOAD` it
 * happens every time: it stands in for waitpid() and wait4(), and sends the
 * process SIGUSR1 just before the system call.
 *
 * It does so once, when the current directory has a file `waitrace.PID` with
 * the process's own number, which it removes.  A script makes the file with
 * a redirection of the `wait` itself, so that no earlier call sees it:
 *
 *     wait $! >waitrace.$$
 *
 * Linux only: it makes the system call itself.
 */
#define _DEFAULT_SOURCE /* syscall(), wait4() */
#include <signal.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/** @brief wait4(), after the signal if this process asked for it. */
pid_t wait4(pid_t pid, int *wstatus, int options, struct rusage *ru) {
    char name[32];
    snprintf(name, sizeof name, "waitrace.%ld", (long)getpid());
    if (unlink(name) == 0)
        kill(getpid(), SIGUSR1);
    return (pid_t)syscall(SYS_wait4, pid, wstatus, options, ru);
}

/** @brief waitpid(), the same way. */
pid_t waitpid(pid_t pid, int *wstatus, int options) {
    return wait4(pid, wstatus, options, nullptr);
}
