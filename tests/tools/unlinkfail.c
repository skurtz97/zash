/**
 * @file unlinkfail.c
 * @brief Deterministically fail or race unlinkat() for zash staging files.
 *
 * A temporary staging file has no name while it is used, so nothing else can
 * open it and nothing is left behind.  The shell creates it relative to a
 * pinned directory descriptor and calls unlinkat(), then verifies that the
 * open descriptor reports st_nlink == 0.  With this library in LD_PRELOAD it
 * stands in for unlinkat() for relative basenames with the configured prefix:
 *
 *   UNLINKFAIL_SCENARIO  fail (default), rename, hardlink, enoent-linked,
 *                        or enoent-after
 *   UNLINKFAIL_ERRNO     EACCES, EIO, EPERM, ENOENT or a number; EIO default
 *   UNLINKFAIL_PREFIX    the first characters of the basename to intercept
 *                        (zash)
 *   UNLINKFAIL_COUNT     how many matching failure calls happen before
 *                        non-sticky mode lets calls through, 1 by default
 *   UNLINKFAIL_STICKY    non-empty: fail every matching failure call
 *   UNLINKFAIL_MUTATE    drop or blank, deliberate test verdict corruptions
 *   UNLINKFAIL_DUP_EAGAIN non-empty: fail fcntl(F_DUPFD*) with EAGAIN on an
 *                        unlinked regular staging descriptor, covering a
 *                        failure after creation with no created pathname left
 *
 * The rename, hardlink and enoent-linked scenarios leave the original inode
 * linked under a `.moved` name while returning success or ENOENT, proving that
 * unlinkat()'s return value alone is not accepted.  The enoent-after scenario
 * removes the link and then reports ENOENT, proving that the final descriptor
 * link count, not errno, is authoritative.
 *
 * Linux only: it makes the system call itself through SYS_unlinkat, which
 * every architecture Linux supports has.
 */
#define _GNU_SOURCE /* syscall(), openat(), renameat(), linkat() */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

/** @brief How a matching unlinkat() call is made to fail or race. */
typedef enum unlink_scenario : uint8_t {
    SCENARIO_FAIL,
    SCENARIO_RENAME,
    SCENARIO_HARDLINK,
    SCENARIO_ENOENT_LINKED,
    SCENARIO_ENOENT_AFTER,
} unlink_scenario;

/** @brief How many matching failure calls have been failed so far. */
static int failed_count;

/** @brief unlinkat() at the syscall boundary, bypassing this interposer. */
static int real_unlinkat(int dirfd, const char *path, int flags) {
    return (int)syscall(SYS_unlinkat, dirfd, path, flags);
}

/** @brief The errno UNLINKFAIL_ERRNO names. */
static int wanted_errno(void) {
    const char *s = getenv("UNLINKFAIL_ERRNO");
    if (!s || !*s)
        return EIO;
    if (strcmp(s, "EACCES") == 0)
        return EACCES;
    if (strcmp(s, "EPERM") == 0)
        return EPERM;
    if (strcmp(s, "EIO") == 0)
        return EIO;
    if (strcmp(s, "ENOENT") == 0)
        return ENOENT;
    long v = strtol(s, nullptr, 10);
    return v > 0 && v < 1000 ? (int)v : EIO;
}

/** @brief How many calls UNLINKFAIL_COUNT asks to fail in non-sticky mode. */
static int wanted_count(void) {
    const char *s = getenv("UNLINKFAIL_COUNT");
    if (!s || !*s)
        return 1;
    long v = strtol(s, nullptr, 10);
    return v > 0 && v < 1000 ? (int)v : 1;
}

/** @brief Whether UNLINKFAIL_STICKY asks for a failure on every call. */
static bool wanted_sticky(void) {
    const char *s = getenv("UNLINKFAIL_STICKY");
    return s && *s;
}

/** @brief The scenario UNLINKFAIL_SCENARIO names. */
static unlink_scenario wanted_scenario(void) {
    const char *s = getenv("UNLINKFAIL_SCENARIO");
    if (!s || !*s || strcmp(s, "fail") == 0)
        return SCENARIO_FAIL;
    if (strcmp(s, "rename") == 0)
        return SCENARIO_RENAME;
    if (strcmp(s, "hardlink") == 0)
        return SCENARIO_HARDLINK;
    if (strcmp(s, "enoent-linked") == 0)
        return SCENARIO_ENOENT_LINKED;
    if (strcmp(s, "enoent-after") == 0)
        return SCENARIO_ENOENT_AFTER;
    return SCENARIO_FAIL;
}

/**
 * @brief A deliberate corruption of the failure pattern, for the negative
 *        test that proves the verdict rejects it.
 *
 * UNLINKFAIL_MUTATE=drop lets the last planned failure through, so one of the
 * four runs has no diagnostic; UNLINKFAIL_MUTATE=blank writes a stray newline
 * to stderr with each failure, so one diagnostic is two lines.  Both must make
 * tests/linux/unlink-fail.sh fail.
 *
 * @return 0 for none, 1 for drop, or 2 for blank.
 */
static int wanted_mutate(void) {
    const char *s = getenv("UNLINKFAIL_MUTATE");
    if (!s || !*s)
        return 0;
    if (strcmp(s, "drop") == 0)
        return 1;
    if (strcmp(s, "blank") == 0)
        return 2;
    return 0;
}

/**
 * @brief Is `path` a relative basename of one of the shell's staging files?
 */
static bool is_shell_tmpfile(const char *path) {
    const char *prefix = getenv("UNLINKFAIL_PREFIX");
    if (!prefix || !*prefix)
        prefix = "zash";
    if (!path || !*path || path[0] == '/' || strchr(path, '/'))
        return false;
    return strncmp(path, prefix, strlen(prefix)) == 0;
}

/** @brief Build the deterministic moved name for `path`. */
static bool moved_name(const char *path, char moved[PATH_MAX], size_t sz) {
    int n = snprintf(moved, sz, "%s.moved", path);
    if (n < 0 || (size_t)n >= sz) {
        errno = ENAMETOOLONG;
        return false;
    }
    return true;
}

/**
 * @brief Rename the original aside and unlink a replacement at its name.
 *
 * The open original stays linked, so the shell must detect st_nlink != 0 and
 * fail closed even though unlinkat() succeeded on the replacement.
 */
static int scenario_rename(int dirfd, const char *path, int flags) {
    char moved[PATH_MAX];
    if (!moved_name(path, moved, sizeof moved))
        return -1;
    if (renameat(dirfd, path, dirfd, moved) != 0)
        return -1;
    int fd = openat(dirfd, path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0)
        return -1;
    close(fd);
    return real_unlinkat(dirfd, path, flags);
}

/**
 * @brief Add a hard link before the real unlink, leaving the inode linked.
 */
static int scenario_hardlink(int dirfd, const char *path, int flags) {
    char moved[PATH_MAX];
    if (!moved_name(path, moved, sizeof moved))
        return -1;
    if (linkat(dirfd, path, dirfd, moved, 0) != 0)
        return -1;
    return real_unlinkat(dirfd, path, flags);
}

/** @brief Rename the original aside and report ENOENT while it is linked. */
static int scenario_enoent_linked(int dirfd, const char *path) {
    char moved[PATH_MAX];
    if (!moved_name(path, moved, sizeof moved))
        return -1;
    if (renameat(dirfd, path, dirfd, moved) != 0)
        return -1;
    errno = ENOENT;
    return -1;
}

/** @brief Remove the real link, then report ENOENT. */
static int scenario_enoent_after(int dirfd, const char *path, int flags) {
    int rc = real_unlinkat(dirfd, path, flags);
    if (rc != 0)
        return rc;
    errno = ENOENT;
    return -1;
}

/** @brief unlinkat(), racing or failing the shell's staging files. */
int unlinkat(int dirfd, const char *path, int flags) {
    if (!is_shell_tmpfile(path))
        return real_unlinkat(dirfd, path, flags);
    switch (wanted_scenario()) {
    case SCENARIO_RENAME:
        return scenario_rename(dirfd, path, flags);
    case SCENARIO_HARDLINK:
        return scenario_hardlink(dirfd, path, flags);
    case SCENARIO_ENOENT_LINKED:
        return scenario_enoent_linked(dirfd, path);
    case SCENARIO_ENOENT_AFTER:
        return scenario_enoent_after(dirfd, path, flags);
    case SCENARIO_FAIL:
        break;
    }
    bool sticky = wanted_sticky();
    if (!sticky && failed_count >= wanted_count())
        return real_unlinkat(dirfd, path, flags);
    int mutate = wanted_mutate();
    if (mutate == 1 && failed_count == wanted_count() - 1)
        return real_unlinkat(dirfd, path, flags);
    if (!sticky)
        failed_count++;
    if (mutate == 2 && write(2, "\n", 1) < 0) {
        /* the extra blank line: nothing else to do */
    }
    errno = wanted_errno();
    return -1;
}

/** @brief Whether UNLINKFAIL_DUP_EAGAIN asks to fail a staging fd duplicate. */
static bool wanted_dup_eagain(void) {
    const char *s = getenv("UNLINKFAIL_DUP_EAGAIN");
    return s && *s;
}

/**
 * @brief Interpose fcntl() to fail sys_dupfd() after an already-unlinked
 *        staging file has been created.
 *
 * Only F_DUPFD and F_DUPFD_CLOEXEC on an unlinked regular file are failed,
 * and only when UNLINKFAIL_DUP_EAGAIN is set.  That is the post-creation
 * EAGAIN path where sh_tmpfile_unlinked() succeeded and left `left` empty;
 * the diagnostic must use strerror(EAGAIN), not the link-count wording.
 */
int fcntl(int fd, int cmd, ...) {
    va_list ap;
    long arg = 0;
    bool dup = false;
    switch (cmd) {
    case F_DUPFD:
    case F_DUPFD_CLOEXEC:
        va_start(ap, cmd);
        arg = va_arg(ap, int);
        va_end(ap);
        dup = true;
        break;
    case F_GETFD:
    case F_GETFL:
    case F_GETOWN:
    case F_GETSIG:
    case F_GETLEASE:
    case F_GETPIPE_SZ:
    case F_GET_SEALS:
        break;
    case F_SETFD:
    case F_SETFL:
    case F_SETOWN:
    case F_SETSIG:
    case F_SETLEASE:
    case F_NOTIFY:
    case F_SETPIPE_SZ:
    case F_ADD_SEALS:
        va_start(ap, cmd);
        arg = va_arg(ap, int);
        va_end(ap);
        break;
    default:
        va_start(ap, cmd);
        arg = (long)(intptr_t)va_arg(ap, void *);
        va_end(ap);
        break;
    }
    if (dup && wanted_dup_eagain()) {
        struct stat st;
        if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_nlink == 0) {
            errno = EAGAIN;
            return -1;
        }
    }
    return (int)syscall(SYS_fcntl, fd, cmd, arg);
}
