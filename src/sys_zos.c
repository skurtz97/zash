/*
 * sys_zos.c: platform layer for z/OS UNIX, built on spawn().
 *
 * spawn() is the reason this shell exists: unlike fork() it does not copy
 * the address space, and with _BPX_SHAREAS=YES in the child's environment
 * the child runs in the shell's own address space.  The fd map the rest of
 * the shell builds is exactly spawn()'s fd_map argument.
 *
 * THIS FILE HAS NOT BEEN COMPILED ON z/OS YET.  It is written from the
 * z/OS C/C++ Runtime Library Reference.  Lines marked VERIFY need checking
 * on a real system.
 */
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <unistd.h>

#include "sys.h"

pid_t sys_spawn(const struct spawn_req *rq) {
    int fd_map[SYS_NFD];
    int fd_count = 1; /* 0 would mean "inherit everything" */
    struct inheritance inh = {};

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
    /*
     * VERIFY: in an ASCII-mode build (-fzos-le-char-mode=ascii), that the
     * runtime converts path, argv and envp, and that _BPX_SHAREAS,
     * _BPX_SPAWN_SCRIPT and STEPLIB are honoured from `envp`.
     */
    return spawn(rq->path, fd_count, fd_map, &inh, (const char **)rq->argv,
                 (const char **)rq->envp);
}

/* VERIFY: whether pipe2(), O_CLOEXEC and F_DUPFD_CLOEXEC exist on the
 * target release; the fallbacks below cost one extra fcntl() each. */

static int set_cloexec(int fd) {
    return fcntl(fd, F_SETFD, FD_CLOEXEC);
}

int sys_dupfd(int fd, int min);

/* Both ends are moved above the script's descriptors; see sys_posix.c. */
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

unsigned sys_init(void) {
    unsigned mask = 0;
    for (int i = 0; i < SYS_NFD; i++) {
        if (fcntl(i, F_GETFD) != -1)
            mask |= 1u << i;
    }
    return mask;
}
