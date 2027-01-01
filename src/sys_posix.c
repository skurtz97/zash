/**
 * @file sys_posix.c
 * @brief Platform layer for Linux and other POSIX systems, built on
 * posix_spawn().
 */
#define _GNU_SOURCE /* posix_spawn_file_actions_addtcsetpgrp_np() */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <spawn.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#ifdef __linux__
#include <linux/capability.h>
#if __has_include(<linux/openat2.h>)
#include <linux/openat2.h>
#define HAVE_OPENAT2 1
#endif
#include <sys/auxv.h>
#include <sys/prctl.h>
#if __has_include(<sys/random.h>)
#include <sys/random.h>
#define HAVE_GETRANDOM 1
#endif
#include <sys/syscall.h>
#endif
#ifndef HAVE_OPENAT2
#define HAVE_OPENAT2 0
#endif
#ifndef HAVE_GETRANDOM
#define HAVE_GETRANDOM 0
#endif
#include <unistd.h>

#include "sys.h"

/*
 * glibc 2.35 added a file action that hands the terminal to the child's
 * process group, and glibc 2.29 added addchdir_np.  Without them the
 * caller falls back (see sys_spawn_gives_tty() and sys_spawn_has_chdir()).
 */
#if defined(__GLIBC__) && defined(__GLIBC_PREREQ)
#if __GLIBC_PREREQ(2, 35)
#define HAVE_SPAWN_TCSETPGRP 1
#endif
#if __GLIBC_PREREQ(2, 29)
#define HAVE_SPAWN_CHDIR 1
#endif
#if __GLIBC_PREREQ(2, 34)
#define HAVE_CLOSE_RANGE 1
#endif
#endif
#ifndef HAVE_SPAWN_TCSETPGRP
#define HAVE_SPAWN_TCSETPGRP 0
#endif
#ifndef HAVE_SPAWN_CHDIR
#define HAVE_SPAWN_CHDIR 0
#endif
#ifndef HAVE_CLOSE_RANGE
#define HAVE_CLOSE_RANGE 0
#endif

/**
 * @brief Can sys_spawn() itself make the child's group the terminal's
 *        foreground group?
 *
 * When it cannot, the shell does so from the parent just after the spawn
 * and then sends SIGCONT, in case the child touched the terminal first
 * and was stopped.
 */
UNITY_STATIC bool sys_spawn_gives_tty(void) {
    return HAVE_SPAWN_TCSETPGRP;
}

/**
 * @brief Can sys_spawn() start the child in another working directory?
 */
UNITY_STATIC bool sys_spawn_has_chdir(void) {
    return HAVE_SPAWN_CHDIR;
}

/**
 * @brief Can sys_spawn() start the child with another file creation mask?
 */
UNITY_STATIC bool sys_spawn_has_umask(void) {
    return false;
}

/**
 * @brief Describe a signal.
 * @return strsignal()'s text. Valid until the next call.
 */
UNITY_STATIC const char *sys_strsignal(int sig) {
    return strsignal(sig);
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
UNITY_STATIC pid_t sys_spawn(const spawn_req *rq) {
    posix_spawn_file_actions_t fa;
    posix_spawnattr_t attr;
    bool need_fa = false;
    bool have_fa = false;
    bool have_attr = false;
    pid_t pid = -1;
    int rc = 0;

    if (rq->set_umask) {
        errno = ENOSYS;
        return -1;
    }
    if (rq->cwd) {
#if HAVE_SPAWN_CHDIR
        need_fa = true;
#else
        errno = ENOSYS;
        return -1;
#endif
    }
    for (int i = 0; i < SYS_NFD && !need_fa; i++)
        need_fa = rq->fdmap[i] != i;
#if HAVE_SPAWN_TCSETPGRP
    if (rq->tty_fd >= 0)
        need_fa = true;
#endif

    if (need_fa) {
        rc = posix_spawn_file_actions_init(&fa);
        if (rc)
            goto cleanup;
        have_fa = true;
#if HAVE_SPAWN_TCSETPGRP
        /*
         * Runs in the child after it has joined its process group and
         * while every signal is still blocked, so the child owns the
         * terminal before its first instruction and cannot be stopped by
         * SIGTTOU for asking.
         */
        if (rq->tty_fd >= 0)
            rc = posix_spawn_file_actions_addtcsetpgrp_np(&fa, rq->tty_fd);
#endif
#if HAVE_SPAWN_CHDIR
        if (!rc && rq->cwd)
            rc = posix_spawn_file_actions_addchdir_np(&fa, rq->cwd);
#endif
        if (!rc)
            rc = add_fd_actions(&fa, rq->fdmap);
        if (rc)
            goto cleanup;
    }
    if (rq->sigdfl || rq->sigmask || rq->pgroup >= 0) {
        short flags = 0;
        rc = posix_spawnattr_init(&attr);
        if (rc)
            goto cleanup;
        have_attr = true;
        if (rq->sigdfl) {
            posix_spawnattr_setsigdefault(&attr, rq->sigdfl);
            flags |= POSIX_SPAWN_SETSIGDEF;
        }
        if (rq->sigmask) {
            posix_spawnattr_setsigmask(&attr, rq->sigmask);
            flags |= POSIX_SPAWN_SETSIGMASK;
        }
        if (rq->pgroup >= 0) {
            posix_spawnattr_setpgroup(&attr, rq->pgroup);
            flags |= POSIX_SPAWN_SETPGROUP;
        }
        posix_spawnattr_setflags(&attr, flags);
    }
    rc = posix_spawn(&pid, rq->path, have_fa ? &fa : nullptr,
                     have_attr ? &attr : nullptr, rq->argv, rq->envp);

cleanup:
    if (have_attr)
        posix_spawnattr_destroy(&attr);
    if (have_fa)
        posix_spawn_file_actions_destroy(&fa);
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
UNITY_STATIC int sys_pipe(int fd[2]) {
    /* pipe2() is not on every POSIX platform (macOS lacks it), so the ends
     * are made close-on-exec here instead. */
    if (pipe(fd) < 0)
        return -1;
    for (int i = 0; i < 2; i++) {
        if (fd[i] < SYS_NFD) {
            int high = fcntl(fd[i], F_DUPFD_CLOEXEC, SYS_NFD);
            if (high < 0)
                goto fail;
            close(fd[i]);
            fd[i] = high;
        } else if (fcntl(fd[i], F_SETFD, FD_CLOEXEC) < 0) {
            goto fail;
        }
    }
    return 0;

fail:
    (void)close_err(fd[0]);
    return close_err(fd[1]);
}

/**
 * @brief Duplicate a descriptor to the lowest free number >= `min`,
 * close-on-exec.
 */
UNITY_STATIC int sys_dupfd(int fd, int min) {
    return fcntl(fd, F_DUPFD_CLOEXEC, min);
}

/**
 * @brief open() with close-on-exec.
 */
UNITY_STATIC int sys_open(const char *path, int flags, mode_t mode) {
    return open(path, flags | O_CLOEXEC, mode);
}

/**
 * @brief Open a directory descriptor for `*at()` calls.
 *
 * Uses `O_PATH` when available so searchable, non-readable directories (`0311`)
 * can still be pinned as a `dirfd`.
 */
int sys_open_dir(const char *dir) {
#ifdef O_PATH
    return open(dir, O_PATH | O_DIRECTORY | O_CLOEXEC);
#else
    return open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
#endif
}

/**
 * @brief Open `rel` relative to `dirfd` with `openat2(2)` (`RESOLVE_*`) when
 *        available, falling back to `openat()` with `O_NOFOLLOW`.
 */
int sys_openat_safe(int dirfd, const char *rel, int flags, mode_t mode,
                    unsigned resolve) {
#if HAVE_OPENAT2 && defined(SYS_openat2)
    uint64_t r = 0;
    if (resolve & SYS_RESOLVE_NO_SYMLINKS)
        r |= RESOLVE_NO_SYMLINKS;
    if (resolve & SYS_RESOLVE_BENEATH)
        r |= RESOLVE_BENEATH;
    struct open_how how = {
        .flags = (uint64_t)(unsigned)(flags | O_CLOEXEC),
        .mode = (flags & O_CREAT) ? (uint64_t)(mode & 07777) : 0,
        .resolve = r,
    };
    long fd = syscall(SYS_openat2, dirfd, rel, &how, sizeof how);
    if (fd >= 0 || (errno != ENOSYS && errno != EPERM))
        return (int)fd;
#endif
    int f = flags | O_CLOEXEC;
#ifdef O_NOFOLLOW
    if (resolve & SYS_RESOLVE_NO_SYMLINKS)
        f |= O_NOFOLLOW;
#endif
    return openat(dirfd, rel, f, mode);
}

/**
 * @brief Open `path` atomically refusing a symlink at the final component.
 */
UNITY_STATIC int sys_open_nofollow(const char *path, int flags, mode_t mode) {
#ifdef O_NOFOLLOW
    return sys_openat_safe(AT_FDCWD, path, flags | O_NOFOLLOW, mode, 0);
#else
    return open(path, flags | O_CLOEXEC, mode);
#endif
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

/* ---- privileges ------------------------------------------------------- */

#ifdef __linux__
/**
 * @brief Does the shell hold any capability, permitted or effective?
 *
 * Asked through the system call (glibc has no wrapper, and libcap is not
 * worth a dependency).  If it cannot be asked, the answer is yes: the
 * caller then treats the shell as privileged.
 */
static bool caps_held(void) {
    struct __user_cap_header_struct h = {_LINUX_CAPABILITY_VERSION_3, 0};
    struct __user_cap_data_struct d[_LINUX_CAPABILITY_U32S_3] = {};
    if (syscall(SYS_capget, &h, d) != 0)
        return true;
    for (int i = 0; i < _LINUX_CAPABILITY_U32S_3; i++) {
        if ((d[i].permitted | d[i].effective) != 0)
            return true;
    }
    return false;
}
#endif

/** @brief True if the shell started set-ID or with Linux file capabilities. */
UNITY_STATIC bool sys_setid(void) {
    static int setid = -1;
    if (setid < 0) {
        setid = 0;
        if (getuid() != geteuid() || getgid() != getegid())
            setid = 1;
#ifdef __linux__
        /* Root holds every capability anyway; only a capability its user
         * does not have is a privilege to give up.  AT_SECURE is set for
         * every exec that gained some, so the system call is skipped for
         * the usual shell. */
        else if (getuid() != 0 && getauxval(AT_SECURE) != 0 && caps_held())
            setid = 1;
#endif
    }
    return setid == 1;
}

/** @brief Drop Linux effective/permitted/inheritable capabilities if non-root.
 */
UNITY_STATIC bool sys_drop_caps(void) {
#ifdef __linux__
    if (getuid() == 0)
        return true;
    /* Ambient capabilities (Linux 4.3) survive exec: clear them first.
     * An older kernel has none and refuses the request. */
    (void)prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0L, 0L, 0L);
    struct __user_cap_header_struct h = {_LINUX_CAPABILITY_VERSION_3, 0};
    struct __user_cap_data_struct d[_LINUX_CAPABILITY_U32S_3] = {};
    if (syscall(SYS_capset, &h, d) != 0)
        return false;
    return !caps_held();
#else
    return true;
#endif
}

/**
 * @brief How much stack the shell may count on: RLIMIT_STACK.
 * @return The size in bytes, or 0 if it is unlimited or unknown.
 */
size_t sys_stack_size(void) {
    struct rlimit rl;
    if (getrlimit(RLIMIT_STACK, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY &&
        rl.rlim_cur > 0)
        return (size_t)rl.rlim_cur;
    return 0;
}

/**
 * @brief Open a directory stream.
 */
UNITY_STATIC bool sys_dir_open(sys_dir *d, const char *path, bool want_type) {
    DIR *dir = opendir(path);
    if (!dir) {
        *d = (sys_dir){};
        return false;
    }
    *d = (sys_dir){.handle = dir, .want_type = want_type};
    return true;
}

/**
 * @brief Read the next directory entry and report its type from `d_type`
 *        when available.
 */
UNITY_STATIC const char *sys_dir_next(sys_dir *d, sys_dir_type *type_out) {
    const struct dirent *de = readdir(d->handle);
    if (!de)
        return nullptr;
    if (type_out) {
#ifdef DT_DIR
        if (!d->want_type) {
            *type_out = SYS_DT_UNKNOWN;
        } else {
            switch (de->d_type) {
            case DT_DIR:
                *type_out = SYS_DT_DIR;
                break;
            case DT_REG:
                *type_out = SYS_DT_REG;
                break;
            case DT_LNK:
                *type_out = SYS_DT_LNK;
                break;
            case DT_UNKNOWN:
                *type_out = SYS_DT_UNKNOWN;
                break;
            default:
                *type_out = SYS_DT_OTHER;
                break;
            }
        }
#else
        *type_out = SYS_DT_UNKNOWN;
#endif
    }
    return de->d_name;
}

/**
 * @brief Close a directory stream opened by sys_dir_open().
 */
UNITY_STATIC void sys_dir_close(sys_dir *d) {
    if (d->handle) {
        closedir(d->handle);
        d->handle = nullptr;
    }
}

/**
 * @brief Close every open descriptor in `[lo..hi]`, or `[lo..OPEN_MAX)` when
 *        `hi < 0`, using close_range() when available.
 */
UNITY_STATIC void sys_close_range(int lo, int hi) {
    if (lo < 0 || (hi >= 0 && hi < lo))
        return;
#if HAVE_CLOSE_RANGE
    if (close_range((unsigned)lo, hi < 0 ? ~0u : (unsigned)hi, 0) == 0)
        return;
#endif
    int max_fd = hi;
    if (max_fd < 0) {
        long lim = sysconf(_SC_OPEN_MAX);
        max_fd = lim > 0 && lim <= 4096 ? (int)(lim - 1) : 1023;
    }
    for (int fd = lo; fd <= max_fd; fd++)
        close(fd);
}

/**
 * @brief Install signal actions for one or more sets of signals.
 */
UNITY_STATIC void sys_sigaction_set(const sys_sigact *acts, size_t n) {
    for (size_t i = 0; i < n; i++) {
        struct sigaction sa = {.sa_handler = acts[i].handler};
        sigemptyset(&sa.sa_mask);
        for (int sig = 1; sig <= 64; sig++) {
            if (sigismember(&acts[i].signals, sig) == 1)
                sigaction(sig, &sa, nullptr);
        }
    }
}

/**
 * @brief Fill `buf` with `len` random bytes via `getrandom(2)` when available.
 */
bool sys_random_bytes([[maybe_unused]] void *buf, [[maybe_unused]] size_t len) {
#if HAVE_GETRANDOM
    unsigned char *p = buf;
    size_t off = 0;
    while (off < len) {
        ssize_t n = getrandom(p + off, len - off, 0);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        if (n == 0)
            return false;
        off += (size_t)n;
    }
    return true;
#else
    return false;
#endif
}

/**
 * @brief Wait for a child process, using `wait4()` when `ru` is requested and
 *        `waitpid()` otherwise.
 */
UNITY_STATIC pid_t sys_wait(pid_t pid, int *wstatus, int options,
                            struct rusage *ru) {
    if (ru)
        return wait4(pid, wstatus, options, ru);
    return waitpid(pid, wstatus, options);
}

/**
 * @brief Report whether `wait4()` returns microsecond-accurate rusage
 *        including waited-for grandchildren.
 */
UNITY_STATIC bool sys_wait_rusage_exact(void) {
#ifdef __linux__
    return true;
#else
    return false;
#endif
}

/**
 * @brief Get and/or set resource limits for `pid` (0 = calling process).
 */
UNITY_STATIC int sys_prlimit(pid_t pid, int resource,
                             const struct rlimit *new_lim,
                             struct rlimit *old_lim) {
#ifdef __linux__
    return prlimit(pid, resource, new_lim, old_lim);
#else
    if (pid != 0 && pid != getpid()) {
        errno = ENOSYS;
        return -1;
    }
    if (old_lim && getrlimit(resource, old_lim) < 0)
        return -1;
    if (new_lim && setrlimit(resource, new_lim) < 0)
        return -1;
    return 0;
#endif
}
