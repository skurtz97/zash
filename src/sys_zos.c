/**
 * @file sys_zos.c
 * @brief Platform layer for z/OS UNIX, built on spawn().
 *
 * spawn() is the reason this shell exists: unlike fork() it does not copy
 * the address space, and with `_BPX_SHAREAS=YES` in the child's
 * environment the child runs in the shell's own address space.  The fd
 * map the rest of the shell builds is exactly spawn()'s fd_map argument.
 *
 * **This file has not been compiled on z/OS yet.**  It is written from the
 * z/OS C/C++ Runtime Library Reference.  Lines marked VERIFY need checking
 * on a real system.
 */
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <unistd.h>

#include "sys.h"

/**
 * @brief Create a process running a program, with z/OS spawn().
 * @param rq What to run and how to set it up.
 * @return The child's pid, or -1 with errno set.
 */
pid_t sys_spawn(const spawn_req *rq) {
    int fd_map[SYS_NFD];
    int fd_count = 1; /* 0 would mean "inherit everything" */
    struct inheritance inh = {0};

    for (int i = 0; i < SYS_NFD; i++) {
        int src = rq->fdmap[i];
        /* spawn() rejects a map entry naming a descriptor that is closed. */
        if (src == i && !(rq->open_mask & (1u << i)))
            src = FD_CLOSED;
        if (src == FD_CLOSED) {
            fd_map[i] = SPAWN_FDCLOSED;
        } else {
            fd_map[i] = src;
            fd_count = i + 1;
        }
    }
    if (rq->sigdfl) {
        inh.flags |= SPAWN_SETSIGDEF;
        inh.sigdefault = *rq->sigdfl;
    }
    /* VERIFY: job control through the inheritance structure. */
    if (rq->pgroup >= 0) {
        inh.flags |= SPAWN_SETGROUP;
        inh.pgroup = rq->pgroup == 0 ? SPAWN_NEWPGROUP : rq->pgroup;
    }
    if (rq->tty_fd >= 0) {
        inh.flags |= SPAWN_SETTCPGRP;
        inh.ctlttyfd = rq->tty_fd;
    }
    /*
     * VERIFY: in an ASCII-mode build (-fzos-le-char-mode=ascii), that the
     * runtime converts path, argv and envp, and that _BPX_SHAREAS,
     * _BPX_SPAWN_SCRIPT and STEPLIB are honoured from `envp`.
     */
    return spawn(rq->path, fd_count, fd_map, &inh, (const char **)rq->argv,
                 (const char **)rq->envp);
}

/**
 * @brief Can sys_spawn() hand the terminal to the child's process group?
 * (VERIFY: SPAWN_SETTCPGRP is assumed to work as documented.)
 */
bool sys_spawn_gives_tty(void) {
    return true;
}

/* VERIFY: whether pipe2(), O_CLOEXEC and F_DUPFD_CLOEXEC exist on the
 * target release; the fallbacks below cost one extra fcntl() each. */

/**
 * @brief Mark a descriptor close-on-exec.
 */
static int set_cloexec(int fd) {
    return fcntl(fd, F_SETFD, FD_CLOEXEC);
}

int sys_dupfd(int fd, int min);

/**
 * @brief Create a pipe with both ends above descriptor 9; see sys_posix.c.
 */
int sys_pipe(int fd[2]) {
    if (pipe(fd) < 0)
        return -1;
    for (int i = 0; i < 2; i++) {
        if (fd[i] >= SYS_NFD) {
            set_cloexec(fd[i]);
            continue;
        }
        int high = sys_dupfd(fd[i], SYS_NFD);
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
#ifdef F_DUPFD_CLOEXEC
    return fcntl(fd, F_DUPFD_CLOEXEC, min);
#else
    int copy = fcntl(fd, F_DUPFD, min);
    if (copy >= 0)
        set_cloexec(copy);
    return copy;
#endif
}

/**
 * @brief open(), close-on-exec where the system has O_CLOEXEC.
 */
int sys_open(const char *path, int flags, mode_t mode) {
#ifdef O_CLOEXEC
    return open(path, flags | O_CLOEXEC, mode);
#else
    /*
     * Not close-on-exec, which is harmless here: spawn() passes on only
     * the descriptors in fd_map, and the shell closes redirection
     * descriptors itself before any exec().
     */
    return open(path, flags, mode);
#endif
}

/**
 * @brief Platform start-up.
 * @return Mask of descriptors 0..9 that are open at startup.
 */
unsigned sys_init(void) {
    unsigned mask = 0;
    for (int i = 0; i < SYS_NFD; i++) {
        if (fcntl(i, F_GETFD) != -1)
            mask |= 1u << i;
    }
    return mask;
}
