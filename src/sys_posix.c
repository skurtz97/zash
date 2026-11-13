/**
 * @file sys_posix.c
 * @brief Platform layer for Linux and other POSIX systems, built on
 * posix_spawn().
 */
#define _GNU_SOURCE /* pipe2() */

#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <unistd.h>

#include "sys.h"

/*
 * glibc 2.35 added a file action that hands the terminal to the child's
 * process group.  Without it the parent does the hand-over after the
 * fact (see sys_spawn_gives_tty()).
 */
#if defined(__GLIBC__) && defined(__GLIBC_PREREQ)
#if __GLIBC_PREREQ(2, 35)
#define HAVE_SPAWN_TCSETPGRP 1
#endif
#endif
#ifndef HAVE_SPAWN_TCSETPGRP
#define HAVE_SPAWN_TCSETPGRP 0
#endif

/**
 * @brief Can sys_spawn() itself make the child's group the terminal's
 *        foreground group?
 *
 * When it cannot, the shell does so from the parent just after the spawn
 * and then sends SIGCONT, in case the child touched the terminal first
 * and was stopped.
 */
bool sys_spawn_gives_tty(void) {
    return HAVE_SPAWN_TCSETPGRP;
}

/**
 * @brief Translate an fd map into posix_spawn file actions.
 *
 * The map is "parallel" (every entry names a descriptor as it is in the
 * parent) but file actions run one after another in the child, so a
 * source that an earlier action overwrites is first copied to a scratch
 * descriptor.
 *
 * @param fa  File actions to add to.
 * @param map Child descriptor i is to be the parent's map[i].
 * @return 0, or an errno value.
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

/**
 * @brief Create a process running a program.
 * @param rq What to run and how its descriptors, signals and process
 *           group are to be set up.
 * @return The child's pid, or -1 with errno set.
 */
pid_t sys_spawn(const spawn_req *rq) {
    posix_spawn_file_actions_t fa;
    posix_spawnattr_t attr;
    bool need_fa = false;
    pid_t pid;
    int rc;

    for (int i = 0; i < SYS_NFD && !need_fa; i++)
        need_fa = rq->fdmap[i] != i;
#if HAVE_SPAWN_TCSETPGRP
    if (rq->tty_fd >= 0)
        need_fa = true;
#endif

    if (need_fa) {
        rc = posix_spawn_file_actions_init(&fa);
#if HAVE_SPAWN_TCSETPGRP
        /*
         * Runs in the child after it has joined its process group and
         * while every signal is still blocked, so the child owns the
         * terminal before its first instruction and cannot be stopped by
         * SIGTTOU for asking.
         */
        if (!rc && rq->tty_fd >= 0)
            rc = posix_spawn_file_actions_addtcsetpgrp_np(&fa, rq->tty_fd);
#endif
        if (!rc)
            rc = add_fd_actions(&fa, rq->fdmap);
        if (rc) {
            errno = rc;
            return -1;
        }
    }
    bool need_attr = rq->sigdfl || rq->pgroup >= 0;
    if (need_attr) {
        short flags = 0;
        posix_spawnattr_init(&attr);
        if (rq->sigdfl) {
            posix_spawnattr_setsigdefault(&attr, rq->sigdfl);
            flags |= POSIX_SPAWN_SETSIGDEF;
        }
        if (rq->pgroup >= 0) {
            posix_spawnattr_setpgroup(&attr, rq->pgroup);
            flags |= POSIX_SPAWN_SETPGROUP;
        }
        posix_spawnattr_setflags(&attr, flags);
    }
    rc = posix_spawn(&pid, rq->path, need_fa ? &fa : NULL,
                     need_attr ? &attr : NULL, rq->argv, rq->envp);
    if (need_fa)
        posix_spawn_file_actions_destroy(&fa);
    if (need_attr)
        posix_spawnattr_destroy(&attr);
    if (rc) {
        errno = rc;
        return -1;
    }
    return pid;
}

/**
 * @brief Create a pipe with both ends close-on-exec and above descriptor 9.
 *
 * A pipe the shell holds must never be mistaken for, or collide with, a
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

/**
 * @brief Duplicate a descriptor to the lowest free number >= `min`,
 * close-on-exec.
 */
int sys_dupfd(int fd, int min) {
    return fcntl(fd, F_DUPFD_CLOEXEC, min);
}

/**
 * @brief open() with close-on-exec.
 */
int sys_open(const char *path, int flags, mode_t mode) {
    return open(path, flags | O_CLOEXEC, mode);
}

/**
 * @brief Platform start-up.
 * @return Mask of descriptors 0..9 that are open (posix_spawn inherits by
 *         default, so here the mask is never consulted).
 */
unsigned sys_init(void) {
    /* posix_spawn inherits by default, so the mask is never consulted. */
    return (1u << SYS_NFD) - 1;
}
