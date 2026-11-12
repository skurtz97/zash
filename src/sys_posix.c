/*
 * sys_posix.c: platform layer for Linux and other POSIX systems, built on
 * posix_spawn().
 */
#define _GNU_SOURCE /* pipe2() */

#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <unistd.h>

#include "sys.h"

/*
 * Translate an fd map into file actions.  The map is "parallel" (every
 * entry names a descriptor as it is in the parent) but file actions run
 * one after another in the child, so a source that an earlier action
 * overwrites is first copied to a scratch descriptor.
 */
static int add_fd_actions(posix_spawn_file_actions_t *fa, const int *map) {
    int scratch_fd[SYS_NFD];
    int next_scratch = SYS_NFD;
    int rc = 0;

    for (int i = 0; i < SYS_NFD; i++) {
        int src = map[i];
        scratch_fd[i] = -1;
        bool clobbered = src >= 0 && src < i && map[src] != src;
        if (!clobbered)
            continue;
        for (int j = 0; j < SYS_NFD; j++) { /* pick one no entry uses */
            if (map[j] == next_scratch) {
                next_scratch++;
                j = -1;
            }
        }
        scratch_fd[i] = next_scratch++;
        rc = posix_spawn_file_actions_adddup2(fa, src, scratch_fd[i]);
        if (rc)
            return rc;
    }
    for (int i = 0; i < SYS_NFD; i++) {
        int src = map[i];
        if (src == i)
            continue;
        if (src == FD_CLOSED) {
            rc = posix_spawn_file_actions_addclose(fa, i);
        } else if (scratch_fd[i] >= 0) {
            rc = posix_spawn_file_actions_adddup2(fa, scratch_fd[i], i);
            if (!rc)
                rc = posix_spawn_file_actions_addclose(fa, scratch_fd[i]);
        } else {
            rc = posix_spawn_file_actions_adddup2(fa, src, i);
        }
        if (rc)
            return rc;
    }
    return 0;
}

pid_t sys_spawn(const struct spawn_req *rq) {
    posix_spawn_file_actions_t fa;
    posix_spawnattr_t attr;
    bool need_fa = false;
    pid_t pid;
    int rc;

    for (int i = 0; i < SYS_NFD && !need_fa; i++)
        need_fa = rq->fdmap[i] != i;

    if (need_fa) {
        rc = posix_spawn_file_actions_init(&fa);
        if (!rc)
            rc = add_fd_actions(&fa, rq->fdmap);
        if (rc) {
            errno = rc;
            return -1;
        }
    }
    if (rq->sigdfl) {
        posix_spawnattr_init(&attr);
        posix_spawnattr_setsigdefault(&attr, rq->sigdfl);
        posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF);
    }
    rc = posix_spawn(&pid, rq->path, need_fa ? &fa : nullptr,
                     rq->sigdfl ? &attr : nullptr, rq->argv, rq->envp);
    if (need_fa)
        posix_spawn_file_actions_destroy(&fa);
    if (rq->sigdfl)
        posix_spawnattr_destroy(&attr);
    if (rc) {
        errno = rc;
        return -1;
    }
    return pid;
}

/*
 * Both ends are moved above the script's descriptors (0..SYS_NFD-1): a
 * pipe the shell holds must never be mistaken for, or collide with, a
 * descriptor the script names in a redirection.
 */
int sys_pipe(int fd[2]) {
    if (pipe2(fd, O_CLOEXEC) < 0)
        return -1;
    for (int i = 0; i < 2; i++) {
        if (fd[i] >= SYS_NFD)
            continue;
        int high = fcntl(fd[i], F_DUPFD_CLOEXEC, SYS_NFD);
        if (high < 0) {
            int err = errno;
            close(fd[0]);
            close(fd[1]);
            errno = err;
            return -1;
        }
        close(fd[i]);
        fd[i] = high;
    }
    return 0;
}

int sys_dupfd(int fd, int min) {
    return fcntl(fd, F_DUPFD_CLOEXEC, min);
}

int sys_open(const char *path, int flags, mode_t mode) {
    return open(path, flags | O_CLOEXEC, mode);
}

unsigned sys_init(void) {
    /* posix_spawn inherits by default, so the mask is never consulted. */
    return (1u << SYS_NFD) - 1;
}
