/**
 * @file unlinkfail.c
 * @brief Make unlink() fail for the temporary files zash creates.
 *
 * A temporary file zash stages text in has no name while it is used, so that
 * nothing else can open it and nothing is left behind.  unlink() can fail, and
 * zash used to go on to use the file with its name still in the directory.
 * With this library in `LD_PRELOAD` it stands in for unlink():
 *
 *   UNLINKFAIL_ERRNO    EINTR, EIO, EPERM or a number; EIO by default
 *   UNLINKFAIL_PREFIX   the first characters of the name to fail (zash)
 *   UNLINKFAIL_COUNT    how many matching calls to fail in the one-shot mode,
 *                       1 by default
 *   UNLINKFAIL_STICKY   non-empty: fail every matching call, as a file
 *                       system that refuses the name outright does
 *
 * One-shot mode fails a call and then lets the next call for the same name
 * through, which is what a shell that retries EINTR sees.  Sticky mode never
 * lets go.  The difference is the point of the test: a transient failure is
 * recoverable, a persistent one leaves the name there.
 *
 * Linux only: it makes the system call itself, through unlinkat(), which
 * every architecture Linux supports has.
 */
#define _DEFAULT_SOURCE /* syscall() */
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

/** @brief The name whose unlink() was failed last, if its retry is due. */
static char armed_path[4096];
/** @brief The next unlink() of #armed_path goes through. */
static bool armed;
/** @brief How many matching unlink() calls have been failed so far. */
static int failed_count;

/** @brief unlink(), through unlinkat() so that every architecture has it. */
static int real_unlink(const char *path) {
    return (int)syscall(SYS_unlinkat, AT_FDCWD, path, 0);
}

/** @brief The errno UNLINKFAIL_ERRNO names. */
static int wanted_errno(void) {
    const char *s = getenv("UNLINKFAIL_ERRNO");
    if (!s || !*s)
        return EIO;
    if (strcmp(s, "EPERM") == 0)
        return EPERM;
    if (strcmp(s, "EIO") == 0)
        return EIO;
    if (strcmp(s, "EINTR") == 0)
        return EINTR;
    long v = strtol(s, nullptr, 10);
    return v > 0 && v < 1000 ? (int)v : EIO;
}

/** @brief How many calls UNLINKFAIL_COUNT asks to fail in the one-shot mode. */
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

/**
 * @brief A deliberate corruption of the failure pattern, for the negative
 *        test that proves the verdict rejects it.
 *
 * UNLINKFAIL_MUTATE=drop lets the last failure through, so one of the four
 * runs has no diagnostic; UNLINKFAIL_MUTATE=blank writes a stray newline to
 * stderr with each failure, so one diagnostic is two lines.  Both must make
 * tests/linux/unlink-fail.sh fail.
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

/** @brief Is `path` one of the shell's own temporary files? */
static bool is_shell_tmpfile(const char *path) {
    const char *prefix = getenv("UNLINKFAIL_PREFIX");
    if (!prefix || !*prefix)
        prefix = "zash";
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    return strncmp(base, prefix, strlen(prefix)) == 0;
}

/** @brief unlink(), failing the shell's temporary files as configured. */
int unlink(const char *path) {
    if (armed && strcmp(path, armed_path) == 0) {
        armed = false;
        return real_unlink(path);
    }
    bool sticky = wanted_sticky();
    if ((sticky || failed_count < wanted_count()) && is_shell_tmpfile(path)) {
        int mutate = wanted_mutate();
        if (mutate == 1 && failed_count == wanted_count() - 1)
            return real_unlink(path); /* the dropped diagnostic */
        if (!sticky) {
            failed_count++;
            snprintf(armed_path, sizeof armed_path, "%s", path);
            armed = true;
        }
        if (mutate == 2 && write(2, "\n", 1) < 0) {
            /* the extra blank line: nothing else to do */
        }
        errno = wanted_errno();
        return -1;
    }
    return real_unlink(path);
}
