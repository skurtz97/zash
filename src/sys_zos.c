/**
 * @file sys_zos.c
 * @brief Platform layer for z/OS UNIX, built on __spawn2().
 *
 * __spawn2() is the reason this shell exists: unlike fork() it does not copy
 * the address space, and with `_BPX_SHAREAS=YES` in the child's
 * environment the child runs in the shell's own address space.  The fd
 * map the rest of the shell builds is exactly __spawn2()'s fd_map argument,
 * and struct __inheritance lets the child start in another directory, with
 * another umask, or under a per-command MVS job name without forking or
 * mutating the parent's environment.
 *
 * This file is compiled and run on z/OS: `./build.sh zash` builds it there,
 * and the tests under `tests/zos` exercise it on the machine.
 */
#ifdef __MVS__
#define _XPLATFORM_SOURCE /* pipe2(), O_CLOEXEC, O_NOFOLLOW, O_PATH,           \
                           * O_DIRECTORY, openat2(), getrandom(), wait4(),     \
                           * prlimit() */
#endif
#include <_Ccsid.h>
#include <_Nascii.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <iconv.h>
#include <limits.h>
#include <setjmp.h>
#include <spawn.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ps.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>

#include "charset.h"
#include "mvsfmt.h"
#include "sys.h"
#include "vector.h"

/* IGGCSI00 and BPXWDY2 are AMODE 31 OS-linkage modules.  Under -m64 they are
 * LOADed and invoked through the AMODE 64 -> 31 thunk ZASHOS31 (src/zos_os31.s)
 * with all control blocks and work areas allocated below 2 GB via __malloc31.
 */

/**
 * @brief Describe a signal.
 *
 * The z/OS C library has no strsignal(), so the common signals are
 * described here in glibc's words, which is what dash prints and what the
 * tests expect.
 *
 * @return Static text. For an unlisted signal, a buffer overwritten by the
 *         next such call.
 */
UNITY_STATIC const char *sys_strsignal(int sig) {
    static const struct {
        int sig;
        const char *text;
    } table[] = {
        {SIGHUP, "Hangup"},
        {SIGINT, "Interrupt"},
        {SIGQUIT, "Quit"},
        {SIGILL, "Illegal instruction"},
        {SIGTRAP, "Trace/breakpoint trap"},
        {SIGABRT, "Aborted"},
        {SIGBUS, "Bus error"},
        {SIGFPE, "Floating point exception"},
        {SIGKILL, "Killed"},
        {SIGUSR1, "User defined signal 1"},
        {SIGSEGV, "Segmentation fault"},
        {SIGUSR2, "User defined signal 2"},
        {SIGPIPE, "Broken pipe"},
        {SIGALRM, "Alarm clock"},
        {SIGTERM, "Terminated"},
        {SIGCHLD, "Child exited"},
        {SIGCONT, "Continued"},
        {SIGSTOP, "Stopped (signal)"},
        {SIGTSTP, "Stopped"},
        {SIGTTIN, "Stopped (tty input)"},
        {SIGTTOU, "Stopped (tty output)"},
        {SIGURG, "Urgent I/O condition"},
        {SIGXCPU, "CPU time limit exceeded"},
        {SIGXFSZ, "File size limit exceeded"},
        {SIGVTALRM, "Virtual timer expired"},
        {SIGPROF, "Profiling timer expired"},
        {SIGPOLL, "I/O possible"},
        {SIGSYS, "Bad system call"},
    };
    for (size_t i = 0; i < ARRAY_LEN(table); i++) {
        if (table[i].sig == sig)
            return table[i].text;
    }
    static char other[sizeof "Signal -2147483648"];
    snprintf(other, sizeof other, "Signal %d", sig);
    return other;
}

/**
 * @brief Create a process running a program, with z/OS __spawn2().
 * @param rq What to run and how to set it up.
 * @return The child's pid, or -1 with errno set.
 */
UNITY_STATIC pid_t sys_spawn(const spawn_req *rq) {
    int fd_map[SYS_NFD + 16];
    int dups[SYS_NFD];
    int ndups = 0;
    pid_t pid = -1;
    const int map_max = (int)ARRAY_LEN(fd_map);
    int fd_count = 1; /* 0 would mean "inherit everything" */
    struct __inheritance inh = {};

    for (int i = 0; i < SYS_NFD; i++) {
        int src = rq->fdmap[i];
        /* spawn() rejects a map entry naming a descriptor that is closed. */
        if (src == i && !(rq->open_mask & (1u << i)))
            src = FD_CLOSED;
        if (src == FD_CLOSED) {
            fd_map[i] = SPAWN_FDCLOSED;
            continue;
        }
        if (src != i) {
            /*
             * The shell keeps its pipe ends close-on-exec (sys_pipe()).  A
             * mapping onto the child's 0..2 has to clear that flag: the child
             * is the one that execs the command, and close-on-exec would take
             * its standard output with it -- ps and a #!/bin/sh shim both
             * failed this way.  dup2() clears the flag, but spawn()'s map
             * gives the child the parent's descriptor as it is, so pass a
             * plain duplicate, which F_DUPFD makes without the flag.
             */
            src = fcntl(src, F_DUPFD, SYS_NFD);
            if (src < 0)
                goto cleanup;
            dups[ndups++] = src;
        }
        fd_map[i] = src;
        fd_count = i + 1;
    }
    if (rq->sigdfl) {
        inh.flags |= SPAWN_SETSIGDEF;
        inh.sigdefault = *rq->sigdfl;
    }
    if (rq->sigmask) {
        inh.flags |= SPAWN_SETSIGMASK;
        inh.sigmask = *rq->sigmask;
    }
    /* Job control through the inheritance structure (verified on z/OS 3.1). */
    if (rq->pgroup >= 0) {
        inh.flags |= SPAWN_SETGROUP;
        inh.pgroup = rq->pgroup == 0 ? SPAWN_NEWPGROUP : rq->pgroup;
    }
    /*
     * spawn() sets the terminal's foreground process group in the child,
     * after it has closed every descriptor from fd_count up (zos-c-runtime-
     * library, "fd_count ... The files from fd_count through OPEN_MAX are
     * closed in the child process").  A terminal descriptor living above the
     * script's, as ours does, is therefore EBADF by the time spawn() uses it,
     * and spawn() fails the command with EDC5113I.  Carrying it in the map
     * keeps it open in the child for exactly that call.
     *
     * shortcut: SYS_NFD+16 covers a script's own descriptors (0..SYS_NFD-1)
     * and the shell's. Widen the map if the shell ever holds more.
     */
    if (rq->tty_fd >= 0 && rq->tty_fd < map_max) {
        while (fd_count <= rq->tty_fd)
            fd_map[fd_count++] = SPAWN_FDCLOSED;
        fd_map[rq->tty_fd] = rq->tty_fd;
        inh.flags |= SPAWN_SETTCPGRP;
        inh.ctlttyfd = rq->tty_fd;
    }
    if (rq->cwd) {
        size_t cwd_len = strlen(rq->cwd);
        if (cwd_len == 0 || cwd_len > (size_t)INT_MAX) {
            errno = EINVAL;
            goto cleanup;
        }
        /* cwdlen excludes the trailing NUL; including it fails with EINVAL. */
        inh.flags |= SPAWN_SETCWD;
        inh.cwdptr = (char *)rq->cwd;
        inh.cwdlen = (int)cwd_len;
    }
    if (rq->set_umask) {
        inh.flags |= SPAWN_SETUMASK;
        inh.umask = (int)(rq->umask & 0777u);
    }
    if (rq->jobname && rq->jobname[0]) {
        size_t jlen = strlen(rq->jobname);
        if (jlen > 8)
            jlen = 8;
        inh.flags |= SPAWN_SETJOBNAME;
        memcpy(inh.jobname, rq->jobname, jlen);
    }
    /*
     * In an ASCII-mode build (-fzos-le-char-mode=ascii), the LE runtime
     * (____spawn2_a) converts path, argv, envp, cwdptr and jobname and
     * honours _BPX_SHAREAS, _BPX_SPAWN_SCRIPT and STEPLIB from `envp`
     * (verified on z/OS 3.1).
     */
    pid = __spawn2(rq->path, fd_count, fd_map, &inh, (const char **)rq->argv,
                   (const char **)rq->envp);

cleanup:;
    int errnum = errno;
    while (ndups)
        close(dups[--ndups]);
    errno = errnum;
    return pid;
}

/**
 * @brief Can sys_spawn() hand the terminal to the child's process group?
 */
UNITY_STATIC bool sys_spawn_gives_tty(void) {
    return true;
}

/**
 * @brief Can sys_spawn() start the child in another working directory?
 */
UNITY_STATIC bool sys_spawn_has_chdir(void) {
    return true;
}

/**
 * @brief Can sys_spawn() start the child with another file creation mask?
 */
UNITY_STATIC bool sys_spawn_has_umask(void) {
    return true;
}

/** @brief Batch buffer for __opendir2() when reading entry attributes. */
static constexpr size_t ZOS_DIR_BUFSIZE = 32768;

/**
 * @brief Open a directory stream, using __opendir2() when entry types are
 *        needed and plain opendir() when only names are needed.
 *
 * Benchmarked on z/OS 3.1 (/bin, 318 entries): __opendir2(32K)+__readdir2()
 * takes 0.17 ms/scan against 2.22 ms/scan for opendir()+readdir()+lstat()
 * (13.1x faster), while plain opendir()+readdir() takes 0.05 ms/scan against
 * 0.17 ms/scan for __readdir2(d, nullptr).
 */
UNITY_STATIC bool sys_dir_open(sys_dir *d, const char *path, bool want_type) {
    DIR *dir = want_type ? __opendir2(path, ZOS_DIR_BUFSIZE) : opendir(path);
    if (!dir) {
        *d = (sys_dir){};
        return false;
    }
    *d = (sys_dir){.handle = dir, .want_type = want_type};
    return true;
}

/**
 * @brief Read the next directory entry and, when opened with `want_type`,
 *        classify its file type from __readdir2() (`BPX4RD2`) without lstat().
 */
UNITY_STATIC const char *sys_dir_next(sys_dir *d, sys_dir_type *type_out) {
    DIR *dir = d->handle;
    if (!d->want_type) {
        const struct dirent *de = readdir(dir);
        if (!de)
            return nullptr;
        if (type_out)
            *type_out = SYS_DT_UNKNOWN;
        return de->d_name;
    }
    struct stat st = {};
    const struct dirent *de = __readdir2(dir, &st);
    if (!de)
        return nullptr;
    if (type_out) {
        if ((st.st_mode & S_IFMT) == 0)
            *type_out = SYS_DT_UNKNOWN;
        else if (S_ISDIR(st.st_mode))
            *type_out = SYS_DT_DIR;
        else if (S_ISREG(st.st_mode))
            *type_out = SYS_DT_REG;
        else if (S_ISEXTL(st.st_mode, st.st_genvalue))
            *type_out = SYS_DT_EXTL;
        else if (S_ISLNK(st.st_mode))
            *type_out = SYS_DT_LNK;
        else
            *type_out = SYS_DT_OTHER;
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

/* ---- helpers ---------------------------------------------------------- */

/** @brief ISO8859-1: zash's own text. */
static constexpr int CCSID_LATIN1 = 819;
/** @brief IBM-1047: the text of z/OS's own programs. */
static constexpr int CCSID_EBCDIC = 1047;
static constexpr int CCSID_UTF8 = 1208;
/** @brief CCSID that marks a file as binary. */
static constexpr int CCSID_BINARY = 65535;

/**
 * @brief Follow a 31-bit pointer stored in 31-bit storage.
 * @param addr Address of the fullword.
 * @return The address it holds, with the AMODE bit removed.
 */
static const unsigned char *ptr31(uintptr_t addr) {
    uint32_t v;
    memcpy(&v, (const void *)addr, sizeof v);
    return (const unsigned char *)(uintptr_t)(v & 0x7fffffffu);
}

/* ---- file tags and automatic conversion ------------------------------- */

tag_mode tag_redir[3];

/**
 * @brief Set a deferred tag: the CCSID is filled in by the system from
 *        the program that does the first write.
 * @param fd   An untagged file or pipe.
 * @param text Whether to set the text flag.
 */
static void tag_deferred(int fd, bool text) {
    struct file_tag t = {};
    t.ft_txtflag = text;
    t.ft_deferred = 1;
    fcntl(fd, F_SETTAG, &t);
}

/**
 * @brief Tag a descriptor with a definite CCSID, as text.
 */
static void tag_text(int fd, int ccsid) {
    struct file_tag t = {};
    t.ft_ccsid = (unsigned short)ccsid;
    t.ft_txtflag = 1;
    fcntl(fd, F_SETTAG, &t);
}

/**
 * @brief Switch conversion on for a descriptor.
 *
 * Automatic conversion is decided when a descriptor is opened, from the
 * tag then in force and the program's `_BPXK_AUTOCVT`.  A pipe, a file the
 * shell tags after creating it, and a standard stream inherited untagged
 * all miss that.  The setting made here is on the open file, so a child
 * that shares it converts too, even with `_BPXK_AUTOCVT=OFF`.
 *
 * SETCVTON knows only IBM-1047 and ISO8859-1 and refuses any other pair;
 * SETCVTALL converts whatever Unicode services can, and must come before
 * the first read or write (C Runtime Library Reference, fcntl()).
 *
 * @param fd     The descriptor.
 * @param pccsid Program CCSID.  0: that of whichever program does the I/O,
 *               so the setting is right for an EBCDIC child as well.
 * @param fccsid File CCSID.  0: the tag's, once it has one.
 */
static void cvt_on(int fd, int pccsid, int fccsid) {
    struct f_cnvrt cv = {};
    bool pair = !fccsid || fccsid == CCSID_LATIN1 || fccsid == CCSID_EBCDIC;
    cv.cvtcmd = pair ? SETCVTON : SETCVTALL;
    cv.pccsid = (short)pccsid;
    cv.fccsid = (short)fccsid;
    fcntl(fd, F_CONTROL_CVT, &cv);
}

/** @brief Switch conversion off for a descriptor: its bytes as they are. */
static void cvt_off(int fd) {
    struct f_cnvrt cv = {};
    cv.cvtcmd = SETCVTOFF;
    fcntl(fd, F_CONTROL_CVT, &cv);
}

/**
 * @brief Is the tag still waiting for the first writer?
 *
 * A deferred tag reads as CCSID 0, like no tag at all, but with the text
 * flag on.  (The deferred flag itself goes when conversion is switched on.)
 */
static bool tag_pending(const struct stat *st) {
    return st->st_tag.ft_ccsid == 0 &&
           (st->st_tag.ft_deferred || st->st_tag.ft_txtflag);
}

/**
 * @brief Look at the start of an untagged file.
 *
 * @param script It holds commands, so it is text whatever else is in it:
 *               where the characters do not settle it, the newlines do.
 * @return CCSID_EBCDIC, CCSID_LATIN1, or 0 if there is no telling.
 */
static int sniff_ccsid(int fd, bool script) {
    unsigned char buf[1024];
    ssize_t n = pread(fd, buf, sizeof buf, 0);
    if (n <= 0)
        return 0;
    switch (mvs_guess_charset(buf, (size_t)n)) {
    case CHARSET_ASCII:
        return CCSID_LATIN1;
    case CHARSET_EBCDIC:
        return CCSID_EBCDIC;
    case CHARSET_UNKNOWN:
        break;
    }
    if (!script)
        return 0;
    bool nl_e = false;
    bool nl_a = false;
    simd_has_pair(buf, (size_t)n, 0x15, 0x0a, &nl_e, &nl_a);
    if (nl_e == nl_a)
        return 0;
    return nl_e ? CCSID_EBCDIC : CCSID_LATIN1;
}

/** @brief Conversion for a file just opened for input.  See sys_redir_tag(). */
static void input_tag(int fd, tag_mode mode) {
    struct stat st;
    if (fstat(fd, &st) < 0)
        return;
    int ccsid = st.st_tag.ft_ccsid;
    switch (mode) {
    case TAG_BIN:
        cvt_off(fd);
        return;
    case TAG_TXT:
        if (ccsid && ccsid != CCSID_BINARY && ccsid != CCSID_UTF8)
            cvt_on(fd, 0, ccsid);
        return;
    case TAG_UNSET:
        if (!ccsid && S_ISREG(st.st_mode) && !tag_pending(&st))
            ccsid = sniff_ccsid(fd, false);
        else if (!st.st_tag.ft_txtflag || ccsid == CCSID_UTF8)
            return;
        if (ccsid)
            cvt_on(fd, 0, ccsid);
        return;
    }
}

/** @brief Tag an open file ISO8859-1 text, at once. */
static void tag_latin1([[maybe_unused]] int fd, [[maybe_unused]] bool pending) {
#ifdef __MVS__
#if (__CHARSET_LIB == 1)
    attrib_t attr = {};
    attr.att_filetagchg = 1;
    attr.att_filetag.ft_ccsid = CCSID_LATIN1;
    attr.att_filetag.ft_txtflag = 1;
    attr.att_filetag.ft_deferred = pending;
    (void)__fchattr(fd, &attr, sizeof attr);
#endif
#endif
}

/**
 * @brief Have the first writer tag a new or empty file, and ISO8859-1 stand
 *        if nobody writes.
 *
 * A deferred tag alone is lost if the file is closed empty, and what a
 * zopen program wrote to it later was ASCII without a tag.  The order
 * matters: set after the deferred tag, ISO8859-1 gives way to it at the
 * first write; set before, it stays, and an EBCDIC program's output is
 * converted to it.  The deferred flag on the file's own tag says that
 * nobody has written, which tag_settle() needs to know.  (All measured on
 * z/OS 3.1.)
 */
static void tag_first_writer(int fd, bool regular) {
    tag_deferred(fd, true);
    cvt_on(fd, 0, 0);
    if (regular)
        tag_latin1(fd, true);
}

/**
 * @brief Open a file a second time that nobody has written to.
 *
 * As in `cmd >f 2>>f`.  A deferred tag belongs to the open file, not to the
 * file: each of the two would tag `f` at its own first write, whatever the
 * other had put there, and an EBCDIC and an ASCII program left both in one
 * file.  So where the other descriptor is the shell's, both lose the
 * deferred tag and the file is ISO8859-1.  Where another process has it,
 * the first writer still decides, which is right for programs of one
 * character set.
 *
 * @param fd The new descriptor.
 * @param st What fstat() says of it.
 */
static void tag_settle(int fd, const struct stat *st) {
    static constexpr int SEARCH = 256; /* more than the shell ever holds */
    static const struct file_tag latin1 = {.ft_ccsid = CCSID_LATIN1,
                                           .ft_txtflag = 1};
    bool shared = false;
    for (int i = 0; i < SEARCH; i++) {
        struct stat o;
        if (i == fd || fstat(i, &o) < 0 || o.st_ino != st->st_ino ||
            o.st_dev != st->st_dev)
            continue;
        struct file_tag t = latin1;
        fcntl(i, F_SETTAG, &t);
        cvt_on(i, 0, CCSID_LATIN1);
        shared = true;
    }
    if (!shared) {
        tag_first_writer(fd, true);
        return;
    }
    tag_latin1(fd, false);
    cvt_on(fd, 0, CCSID_LATIN1);
}
/**
 * @brief Apply tagging or conversion control to a file a redirection has
 *        just opened.
 *
 * This is what the `_TAG_REDIR_IN`, `_TAG_REDIR_OUT` and `_TAG_REDIR_ERR`
 * variables of the z/OS shell do (z/OS UNIX Command Reference, `sh`,
 * "Shell variables for automatic conversion"):
 *
 * - **Input, TXT:** the file is treated as text in its tagged CCSID
 *   (conversion is switched on for the descriptor).  No effect on an
 *   untagged file, or on UTF-8, whose bytes zash passes through.
 * - **Input, BIN:** conversion is switched off for the descriptor.
 * - **Output or error, TXT or BIN:** an untagged, empty target gets a
 *   deferred tag: text flag on or off, CCSID that of the program that
 *   first writes to it.  A file that is already tagged is left alone.
 *
 * With the variable unset:
 *
 * - **Input:** text is converted by its tag, untagged text by what it plainly
 *   is.  UTF-8 and binary data are not touched.
 * - **Output or error:** a new or empty target gets the deferred text tag,
 *   so zash and other ASCII programs leave ISO8859-1 and an EBCDIC program
 *   leaves IBM-1047, its bytes as it wrote them.  Conversion is on, so a
 *   second program in the other character set adds to the same text.
 *   A text file that is tagged keeps its tag, and what is written is
 *   converted to it; what is added to untagged text is converted to what
 *   that plainly is.  UTF-8 and binary files are not touched.
 *
 * The settings live on the open file, so they hold for a spawned child
 * as well as for a builtin (verified on z/OS 3.1 with `_BPXK_AUTOCVT=OFF`
 * writers and EBCDIC children).
 *
 * @param fd      The descriptor just opened.
 * @param path    The name it was opened by, or nullptr.
 * @param stream  Which standard stream it will become.
 * @param mode    Value of that stream's `_TAG_REDIR_*` variable.
 * @param created The redirection creates or truncates (`>`, `>|`, `>>`).
 */
MVS_STATIC void sys_redir_tag(int fd, const char *path, tag_stream stream,
                              tag_mode mode, bool created) {
    struct stat st;
    if (stream == TAG_IN) {
        input_tag(fd, mode);
        return;
    }
    if (fstat(fd, &st) < 0 || (!S_ISREG(st.st_mode) && !S_ISFIFO(st.st_mode)))
        return; /* a device: leave it alone */
    int ccsid = st.st_tag.ft_ccsid;
    bool data = S_ISREG(st.st_mode) && st.st_size != 0;
    if (mode != TAG_UNSET) {
        if (!ccsid && created && !data)
            tag_deferred(fd, mode == TAG_TXT);
        return;
    }
    if (ccsid && st.st_tag.ft_deferred && S_ISREG(st.st_mode) && !data) {
        tag_settle(fd, &st);
    } else if (ccsid) {
        if (st.st_tag.ft_txtflag && ccsid != CCSID_UTF8)
            cvt_on(fd, 0, ccsid);
    } else if (!data) {
        tag_first_writer(fd, S_ISREG(st.st_mode));
    } else {
        /* `fd` may not be readable.  Confirm the reopened descriptor refers
         * to the same inode before sniffing so a concurrent rename cannot
         * feed us another file's bytes. */
        int rd = path ? sys_open(path, O_RDONLY, 0) : -1;
        struct stat rst;
        if (rd >= 0 && fstat(rd, &rst) == 0 && rst.st_dev == st.st_dev &&
            rst.st_ino == st.st_ino)
            ccsid = sniff_ccsid(rd, false);
        else
            ccsid = CCSID_EBCDIC;
        if (rd >= 0)
            close(rd);
        if (ccsid)
            cvt_on(fd, 0, ccsid);
    }
}

/**
 * @brief Pin the parent directory of `path` for dirfd-relative `*at()` calls.
 *
 * Bare filenames (no `/`) and `"/"` itself use `AT_FDCWD` with zero extra
 * syscalls.  Otherwise the parent directory is opened with sys_open_dir()
 * (`O_PATH | O_DIRECTORY | O_CLOEXEC`) and `*base_out` points to the final
 * component inside `path`.
 */
static int open_parent_dir(const char *path, int *dirfd_out,
                           const char **base_out) {
    size_t len = strlen(path);
    while (len > 1 && path[len - 1] == '/')
        len--;
    const char *slash = nullptr;
    for (size_t i = len; i > 0; i--) {
        if (path[i - 1] == '/') {
            slash = path + (i - 1);
            break;
        }
    }
    if (!slash || (slash == path && path[1] == '\0')) {
        *dirfd_out = AT_FDCWD;
        *base_out = path;
        return 0;
    }
    char pbuf[PATH_MAX];
    const char *parent;
    if (slash == path) {
        parent = "/";
    } else {
        size_t plen = (size_t)(slash - path);
        if (plen >= sizeof pbuf) {
            errno = ENAMETOOLONG;
            return -1;
        }
        memcpy(pbuf, path, plen);
        pbuf[plen] = '\0';
        parent = pbuf;
    }
    int dfd = sys_open_dir(parent);
    if (dfd < 0)
        return -1;
    *dirfd_out = dfd;
    *base_out = slash + 1;
    return 0;
}

/**
 * @brief Tag a FIFO as ISO8859-1 text, as a pipe is, if it has no tag.
 *
 * Before it is opened, because that waits for the other end: a reader that
 * reaches its read() before the writer has tagged the FIFO gets the first
 * bytes unconverted (one time in 30, measured on z/OS 3.1).  One that
 * belongs to somebody else cannot be tagged, and is used as it is.
 *
 * Costs a single stat()/fstatat() for each non-FIFO redirection; when an
 * untagged FIFO is found, tags it relative to its pinned parent dirfd via
 * `__chattrat()` (`BPX4CRA`).
 */
MVS_STATIC void sys_fifo_tag(const char *path) {
    struct stat st;
    if (!opt.pipetag || STR_PREFIX(path, "/dev/"))
        return;
    int dirfd = AT_FDCWD;
    const char *base = path;
    if (!strchr(path, '/')) {
        if (fstatat(AT_FDCWD, path, &st, 0) < 0 || !S_ISFIFO(st.st_mode) ||
            st.st_tag.ft_ccsid)
            return;
    } else {
        if (stat(path, &st) < 0 || !S_ISFIFO(st.st_mode) || st.st_tag.ft_ccsid)
            return;
        if (open_parent_dir(path, &dirfd, &base) < 0)
            return;
        if (fstatat(dirfd, base, &st, 0) < 0 || !S_ISFIFO(st.st_mode) ||
            st.st_tag.ft_ccsid)
            goto cleanup;
    }
#ifdef __MVS__
#if (__CHARSET_LIB == 1)
    attrib_t attr = {};
    attr.att_filetagchg = 1;
    attr.att_filetag.ft_ccsid = CCSID_LATIN1;
    attr.att_filetag.ft_txtflag = 1;
    (void)__chattrat(dirfd, (char *)base, &attr, sizeof attr, 0);
#endif
#endif

cleanup:
    if (dirfd != AT_FDCWD)
        close(dirfd);
}

/**
 * @brief Is automatic conversion on for this process?
 *
 * sys_init() switches it on where neither the system nor `_BPXK_AUTOCVT`
 * has.
 */
MVS_STATIC bool sys_autocvt_on(void) {
    return __ae_autoconvert_state(_CVTSTATE_QUERY) == _CVTSTATE_ON;
}

/** @brief Tag a pipe as text in `ccsid`, and convert at both ends. */
static void pipe_text(int rd, int wr, int ccsid) {
    tag_text(wr, ccsid);
    cvt_on(wr, 0, ccsid);
    cvt_on(rd, 0, ccsid);
}

/**
 * @brief Tag a pipe the shell has just created.
 *
 * - `_TAG_REDIR_OUT` set: the pipe gets a deferred tag in that mode
 *   (documented `/bin/sh` behaviour).
 * - Otherwise, with `set -o pipetag` (the default): ISO8859-1 text, with
 *   conversion on at both ends, so that every program reads and writes its
 *   own character set whatever its `_BPXK_AUTOCVT`.  See
 *   sys_pipe_writer() for the exception.
 *
 * Not a deferred tag: a reader already waiting when the first write comes
 * settles the CCSID in the writer's place (measured on z/OS 3.1), so what
 * the pipe carried would depend on which program was quicker.
 *
 * @param fd Both ends of the pipe.
 */
static void pipe_tag(int fd[2]) {
    if (tag_redir[TAG_OUT] != TAG_UNSET)
        tag_deferred(fd[1], tag_redir[TAG_OUT] == TAG_TXT);
    else if (opt.pipetag)
        pipe_text(fd[0], fd[1], CCSID_LATIN1);
}

/**
 * @brief A program is about to be started with a new pipe as its output.
 *
 * One of z/OS's own writes IBM-1047.  Its pipe is tagged so, and the bytes
 * then go in as they are: text is converted for an ASCII reader all the
 * same, and binary data is not for one that turns conversion off
 * (`/bin/cat x.gz | gzip -d`).  Called before either end has been used.
 *
 * @param rd   Read end.
 * @param wr   Write end.
 * @param path The program's path.
 */
MVS_STATIC void sys_pipe_writer(int rd, int wr, const char *path) {
    static const char *const dirs[] = {"/bin/", "/usr/bin/", "/usr/sbin/"};
    if (tag_redir[TAG_OUT] != TAG_UNSET || !opt.pipetag || !path)
        return;
    for (size_t i = 0; i < ARRAY_LEN(dirs); i++) {
        if (!strncmp(path, dirs[i], strlen(dirs[i]))) {
            pipe_text(rd, wr, CCSID_EBCDIC);
            return;
        }
    }
}

/**
 * @brief Tag a temporary file the shell is about to write.
 *
 * It carries a here-document, a staged MVS data set or a command line to
 * edit.  zash writes it, so it is ISO8859-1, and conversion is on for the
 * EBCDIC programs that share the descriptor.
 */
MVS_STATIC void sys_tmp_tag(int fd) {
    tag_text(fd, CCSID_LATIN1);
    cvt_on(fd, 0, CCSID_LATIN1);
}

/**
 * @brief Make a script (or `.` file, profile, `ENV` file) readable
 *        whatever character set it is in.
 *
 * - Tagged as text in another CCSID: conversion is switched on for the
 *   descriptor.  UTF-8 is the exception.  ASCII characters are the same in
 *   it, and the rest reach the commands as the bytes they are, where a
 *   conversion to ISO8859-1 would lose characters.
 * - Untagged regular file: the first block is examined, and converted if it
 *   is IBM-1047.
 * - Otherwise the bytes are read as they are.
 *
 * One fstat() per script, plus one pread() for an untagged one.  Between
 * single-byte character sets file offsets are unchanged.
 */
void sys_input_cvt(int fd) {
    struct stat st;
    if (fstat(fd, &st) < 0)
        return;
    int ccsid = st.st_tag.ft_ccsid;
    if (ccsid == CCSID_BINARY || (ccsid && !st.st_tag.ft_txtflag))
        return;
    if (!ccsid && S_ISREG(st.st_mode))
        ccsid = sniff_ccsid(fd, true);
    if (ccsid == CCSID_UTF8)
        cvt_off(fd); /* _BPXK_AUTOCVT=ALL switched it on at the open */
    else if (ccsid && ccsid != CCSID_LATIN1)
        cvt_on(fd, CCSID_LATIN1, ccsid);
}

/** @brief Populate `tag` from `st->st_tag`. */
static void tag_from_stat(const struct stat *st, sys_tag *tag) {
    tag->ccsid = st->st_tag.ft_ccsid;
    tag->text = st->st_tag.ft_txtflag;
    tag->codeset[0] = '\0';
    if (tag->ccsid && tag->ccsid != CCSID_BINARY) {
        char name[_CSNAME_LEN_MAX + 1] = "";
        if (__toCSName((__ccsid_t)tag->ccsid, name) == 0)
            snprintf(tag->codeset, sizeof tag->codeset, "%s", name);
    }
}

/**
 * @brief Read a file's tag.
 * @param path The file.
 * @param tag  Receives the CCSID, text flag and code set name.
 * @return 0, or -1 with errno set.
 */
MVS_STATIC int sys_tag_get(const char *path, sys_tag *tag) {
    struct stat st;
    if (stat(path, &st) < 0)
        return -1;
    tag_from_stat(&st, tag);
    return 0;
}

/**
 * @brief Read an open file descriptor's tag.
 * @param fd  The descriptor.
 * @param tag Receives the CCSID, text flag and code set name.
 * @return 0, or -1 with errno set.
 */
MVS_STATIC int sys_tag_get_fd(int fd, sys_tag *tag) {
    struct stat st;
    if (fstat(fd, &st) < 0)
        return -1;
    tag_from_stat(&st, tag);
    return 0;
}

/**
 * @brief Change a file's tag.
 * @param path    The file.
 * @param codeset A code set name or CCSID number. nullptr removes the tag;
 *                "BINARY" tags the file as binary.
 * @param text    1 text, 0 not text, -1 keep the current flag.
 * @return 0, or -1 with errno set (EINVAL for an unknown code set).
 */
int sys_tag_set(const char *path, const char *codeset, int text) {
    int rc = -1;
    int dirfd = AT_FDCWD;
    const char *base = path;
    if (open_parent_dir(path, &dirfd, &base) < 0)
        return -1;
    attrib_t attr = {};
    struct stat st;
    attr.att_filetagchg = 1;
    if (fstatat(dirfd, base, &st, 0) < 0)
        goto cleanup;
    attr.att_filetag = st.st_tag;
    if (!codeset) {
        attr.att_filetag.ft_ccsid = 0;
        attr.att_filetag.ft_txtflag = 0;
    } else if (streq(codeset, "BINARY")) {
        attr.att_filetag.ft_ccsid = CCSID_BINARY;
        attr.att_filetag.ft_txtflag = 0;
    } else if (*codeset) {
        char *end;
        long n = strtol(codeset, &end, 10);
        if (*end || n <= 0 || n > 65535) {
            char name[_CSNAME_LEN_MAX + 1];
            snprintf(name, sizeof name, "%s", codeset);
            n = __toCcsid(name);
            if (n <= 0) {
                errno = EINVAL;
                goto cleanup;
            }
        }
        attr.att_filetag.ft_ccsid = (unsigned short)n;
    }
    if (text >= 0 && codeset && !streq(codeset, "BINARY"))
        attr.att_filetag.ft_txtflag = text != 0;
    rc = __chattrat(dirfd, (char *)base, &attr, sizeof attr, 0);

cleanup:
    if (dirfd != AT_FDCWD) {
        int saved = errno;
        close(dirfd);
        errno = saved;
    }
    return rc;
}

/* ---- system facts ------------------------------------------------------ */

/* ---- cached BPXPRMxx OMVS system settings ------------------------------ */

/** @brief Refresh interval for __get_system_settings() (10 minutes). */
static constexpr time_t OPTN_TTL_SEC = 600;

typedef struct optn_cache {
    bool valid;
    struct timespec fetched_at;
    unsigned int maxprocsys;
    unsigned int maxprocuser;
    unsigned int maxfileproc;
    int maxthreads;
    unsigned int maxassize;
    bool autocvt;
    bool sysplex;
    char bpxprm[9];
} optn_cache;

static optn_cache optn_state;

/**
 * @brief Return cached BPXPRMxx system settings, refreshing every 10 minutes
 *        so dynamic `SETOMVS` operator updates are picked up automatically
 *        without querying OMVS on every variable expansion.
 */
static const optn_cache *optn_get(void) {
    struct timespec now = {};
    bool has_clock = clock_gettime(CLOCK_MONOTONIC, &now) == 0;
    if (optn_state.valid && has_clock &&
        now.tv_sec >= optn_state.fetched_at.tv_sec &&
        (now.tv_sec - optn_state.fetched_at.tv_sec) < OPTN_TTL_SEC)
        return &optn_state;
    struct _Optn *o = __get_system_settings();
    if (!o)
        return optn_state.valid ? &optn_state : nullptr;
    optn_state.maxprocsys = o->_OptnMaxProcSys;
    optn_state.maxprocuser = o->_OptnChildMax;
    optn_state.maxfileproc = o->_OptnMaxFileProc;
    optn_state.maxthreads = o->_OptnMAXThreads;
    optn_state.maxassize = o->_OptnMaxASSize;
    optn_state.autocvt = o->OptnI._OptnAutoCvt != 0;
    optn_state.sysplex = o->OptnI._OptnSysPlex != 0;
    mvs_name((const unsigned char *)&o->OptnPM, 8, optn_state.bpxprm);
    free(o);
    optn_state.fetched_at = now;
    optn_state.valid = true;
    return &optn_state;
}

/**
 * @brief Facts about the system, read from MVS control blocks and cached
 *        BPXPRMxx OMVS settings.
 *
 * | Kind       | Source                                              |
 * |------------|-----------------------------------------------------|
 * | SI_SYSNAME | CVTSNAME (CVT + X'154')                             |
 * | SI_SYSPLEX | ECVTSPLX (ECVT + 8. ECVT from CVT + X'8C')          |
 * | SI_RELEASE | __osname(): version "." release                     |
 * | SI_ASID    | ASCBASID (ASCB + X'24'. ASCB from PSAAOLD, X'224')  |
 * | SI_JOBNAME | ASCBJBNI (+X'AC') or, if zero, ASCBJBNS (+X'B0')    |
 *
 * These fields are part of the programming interface and have been at
 * these offsets for decades (verified on z/OS 3.1).
 *
 * @param kind Which fact.
 * @return A string in static storage (overwritten by the next call).
 */
MVS_STATIC const char *sys_info(sys_info_kind kind) {
    static char buf[32];
    const unsigned char *cvt = ptr31(0x10);
    const unsigned char *ascb = ptr31(0x224);
    /* Both are always there under TSO and batch, but a bad address here
     * would be an S0C4 in the most visible place a shell has. */
    if (!cvt || !ascb)
        return "";
    switch (kind) {
    case SI_SYSNAME:
        mvs_name(cvt + 0x154, 8, buf);
        break;
    case SI_SYSPLEX:
    case SI_SYSCLONE:
    case SI_LPARNAME: {
        const unsigned char *ecvt = ptr31((uintptr_t)(cvt + 0x8c));
        if (!ecvt)
            return "";
        if (kind == SI_SYSPLEX)
            mvs_name(ecvt + 8, 8, buf);
        else if (kind == SI_SYSCLONE)
            mvs_name(ecvt + 0x108, 2, buf); /* ECVTCLON (MVS Data Areas v1) */
        else
            mvs_name(ecvt + 0x158, 8, buf); /* ECVTLPNM (MVS Data Areas v1) */
        break;
    }
    case SI_RELEASE: {
        struct utsname u;
        if (__osname(&u) < 0)
            return "";
        snprintf(buf, sizeof buf, "%.8s.%.8s", u.version, u.release);
        break;
    }
    case SI_ASID:
        snprintf(buf, sizeof buf, "%04X",
                 (unsigned)(ascb[0x24] << 8 | ascb[0x25]));
        break;
    case SI_JOBNAME: {
        const unsigned char *name = ptr31((uintptr_t)(ascb + 0xac));
        if (!name)
            name = ptr31((uintptr_t)(ascb + 0xb0));
        if (!name)
            return "";
        mvs_name(name, 8, buf);
        break;
    }
    case SI_JOBID: {
        const unsigned char *assb = ptr31((uintptr_t)(ascb + 0x150));
        const unsigned char *jsab =
            assb ? ptr31((uintptr_t)(assb + 0xa8)) : nullptr;
        if (!jsab)
            return "";
        mvs_name(jsab + 0x14, 8, buf); /* JSABJBID (MVS Data Areas v3) */
        break;
    }
    case SI_SMFID: {
        const unsigned char *smca = ptr31((uintptr_t)(cvt + 0xc4));
        if (!smca)
            return "";
        mvs_name(smca + 0x10, 4, buf); /* SMCASID (MVS Data Areas v4) */
        break;
    }
    case SI_IPLVOL: {
        const unsigned char *ucb = ptr31((uintptr_t)(cvt + 0x30));
        if (!ucb)
            return "";
        mvs_name(ucb + 0x1c, 6, buf); /* UCBVOLI in SYSRES UCB common seg */
        break;
    }
    case SI_MAXPROCSYS:
    case SI_MAXPROCUSER:
    case SI_MAXFILEPROC:
    case SI_MAXTHREADS:
    case SI_MAXASSIZE:
    case SI_AUTOCVT:
    case SI_OMVS_SYSPLEX:
    case SI_BPXPRM: {
        const optn_cache *oc = optn_get();
        if (!oc)
            return "";
        switch (kind) {
        case SI_MAXPROCSYS:
            snprintf(buf, sizeof buf, "%u", oc->maxprocsys);
            break;
        case SI_MAXPROCUSER:
            snprintf(buf, sizeof buf, "%u", oc->maxprocuser);
            break;
        case SI_MAXFILEPROC:
            snprintf(buf, sizeof buf, "%u", oc->maxfileproc);
            break;
        case SI_MAXTHREADS:
            snprintf(buf, sizeof buf, "%d", oc->maxthreads);
            break;
        case SI_MAXASSIZE:
            snprintf(buf, sizeof buf, "%u", oc->maxassize);
            break;
        case SI_AUTOCVT:
            return oc->autocvt ? "ON" : "OFF";
        case SI_OMVS_SYSPLEX:
            return oc->sysplex ? "YES" : "NO";
        case SI_BPXPRM:
            return oc->bpxprm;
        default:
            return "";
        }
        break;
    }
    }
    return buf;
}

/* ---- AMODE 31 OS-linkage thunk (zos_os31.s) ---------------------------- */

/**
 * @brief Parameter and save block passed to ZASHOS31 (below 2 GB).
 *
 * Offsets match the equates in src/zos_os31.s.  Asserted below so a drift
 * between C and HLASM fails to compile rather than abending on z/OS.
 */
typedef struct os31_blk {
    uint32_t parm[8];                  /**< +0   8-word OS parameter list */
    alignas(4) unsigned char save[72]; /**< +32  72-byte OS save area */
    unsigned char reason[4];           /**< +104 4-byte CSI reason area */
    uint32_t ep;                       /**< +108 cached EPA from LOAD */
    int32_t rc;                        /**< +112 return code or NOLOAD (16) */
    char name[8];                      /**< +116 module name in IBM-1047 */
} os31_blk;

static_assert(alignof(os31_blk) == 4, "os31_blk: fullwords");
static_assert(offsetof(os31_blk, save) == 32, "os31_blk save offset");
static_assert(offsetof(os31_blk, reason) == 104, "os31_blk reason offset");
static_assert(offsetof(os31_blk, ep) == 108, "os31_blk ep offset");
static_assert(offsetof(os31_blk, rc) == 112, "os31_blk rc offset");
static_assert(offsetof(os31_blk, name) == 116, "os31_blk name offset");
static_assert(sizeof(os31_blk) == 124, "os31_blk size");

/* An XPLINK function like any other: no `#pragma linkage(..., OS)`. */
extern int ZASHOS31(os31_blk *blk);

/** @brief VL bit on the last 31-bit address in an OS parameter list. */
static constexpr uint32_t OS_VL_BIT = 0x80000000u;

/* ---- AMODE 64 BPX4* callable-service trampoline (zos_bpx4.s) ----------- */

/** @brief Caller-provided 144-byte F4SA save area for AMODE 64 OS linkage. */
typedef struct bpx4_f4sa {
    alignas(8) unsigned char bytes[144];
} bpx4_f4sa;

static_assert(alignof(bpx4_f4sa) == 8, "F4SA must be doubleword aligned");
static_assert(sizeof(bpx4_f4sa) == 144, "F4SA must be 144 bytes");

/* An XPLINK function like any other: no `#pragma linkage(..., OS)`. */
extern int ZASHBPX4(unsigned offset, void *const *plist, void *save144);

/** @brief USS CSR table byte offset for BPX4RMG (`resource`, bpxb100_v3r2). */
static constexpr unsigned BPX4_RMG_OFFSET = 8;
static constexpr unsigned BPX4_RDX_OFFSET = 940;
static constexpr unsigned BPX4_GTH_OFFSET = 1056;

/** @brief Invoke a native AMODE 64 BPX4* callable service via ZASHBPX4. */
static int bpx4_call(unsigned offset, void *const *plist) {
    bpx4_f4sa save = {};
    return ZASHBPX4(offset, plist, save.bytes);
}

/**
 * @brief Copy an ASCII C string to `dst` as IBM-1047 EBCDIC (not
 * NUL-terminated).
 * @return Byte length copied, or 0 with `errno` set if empty or too long.
 */
static size_t bpx4_to_ebcdic(const char *src, char *dst, size_t dstsz) {
    if (!src || !*src) {
        errno = ENOENT;
        return 0;
    }
    size_t len = strlen(src);
    if (len > dstsz) {
        errno = ENAMETOOLONG;
        return 0;
    }
    memcpy(dst, src, len);
    mvs_to_ebcdic(dst, len);
    return len;
}

/**
 * @brief Is `path` a z/OS external symbolic link (e.g., `ln -e IEFBR14`)?
 */
MVS_STATIC bool sys_is_extlink(const char *path) {
    struct stat st;
    return lstat(path, &st) == 0 && S_ISEXTL(st.st_mode, st.st_genvalue);
}

/**
 * @brief Read a z/OS external symbolic link's target via BPX4RDX
 * (`read_extlink`).
 *
 * Calls BPX4RDX directly through ZASHBPX4 and converts the returned EBCDIC
 * target string to ISO8859-1 ASCII, NUL-terminating `buf`.
 *
 * @param path  ASCII pathname of the external symbolic link.
 * @param buf   Destination buffer for the NUL-terminated ASCII target.
 * @param bufsz Size of `buf` in bytes (must be >= 2).
 * @return Byte length of the target (excluding NUL) on success, or -1 with
 *         `errno` set on failure.
 */
MVS_STATIC ssize_t sys_read_extlink(const char *path, char *buf, size_t bufsz) {
    if (!buf || bufsz < 2) {
        errno = EINVAL;
        return -1;
    }
    char ebc_path[PATH_MAX];
    size_t plen = bpx4_to_ebcdic(path, ebc_path, sizeof ebc_path);
    if (plen == 0)
        return -1;
    int32_t path_len = (int32_t)plen;
    size_t cap = bufsz - 1;
    if (cap > (size_t)INT32_MAX)
        cap = (size_t)INT32_MAX;
    int32_t out_len = (int32_t)cap;
    char *out_ptr = buf;
    int32_t retval = -1;
    int32_t retcode = 0;
    int32_t rsncode = 0;
    void *const plist[7] = {&path_len, ebc_path, &out_len, &out_ptr,
                            &retval,   &retcode, &rsncode};
    if (bpx4_call(BPX4_RDX_OFFSET, plist) < 0) {
        errno = ENOSYS;
        return -1;
    }
    if (retval < 0) {
        errno = retcode > 0 ? retcode : EIO;
        return -1;
    }
    size_t n = (size_t)retval;
    if (n >= bufsz)
        n = bufsz - 1;
    mvs_from_ebcdic(buf, n);
    buf[n] = '\0';
    return (ssize_t)n;
}

/**
 * @brief Query system-wide OMVS resource metrics via BPX4RMG (`resource`).
 *
 * Calls BPX4RMG directly through ZASHBPX4 (no LE C wrapper exists) and decodes
 * the returned big-endian BPXYRMON control block with mvs_rmon_decode().
 *
 * @param out Receives the decoded metrics on success.
 * @return true on success, false with `errno` set on failure.
 */
MVS_STATIC bool sys_rmon(mvs_rmon *out) {
    if (!out) {
        errno = EINVAL;
        return false;
    }
    int32_t rmon_len = (int32_t)MVS_RMON_LEN;
    unsigned char buf[MVS_RMON_LEN] = {};
    int32_t retval = -1;
    int32_t retcode = 0;
    int32_t rsncode = 0;
    void *const plist[5] = {&rmon_len, buf, &retval, &retcode, &rsncode};
    if (bpx4_call(BPX4_RMG_OFFSET, plist) < 0) {
        errno = ENOSYS;
        return false;
    }
    if (retval != 0) {
        errno = retcode > 0 ? retcode : EIO;
        return false;
    }
    if (!mvs_rmon_decode(buf, sizeof buf, out)) {
        errno = EIO;
        return false;
    }
    return true;
}

/**
 * @brief Query process, command, and FD metrics via BPX4GTH (`__getthent`).
 *
 * Calls BPX4GTH directly through ZASHBPX4 (bypassing the 31-bit-era
 * `w_getpsent()`) and decodes the returned big-endian BPXYPGTH control blocks
 * with mvs_pgth_decode().
 *
 * @param pid Target PID, or 0 for the current process.
 * @param out Receives the decoded process information on success.
 * @return true on success, false with `errno` set on failure.
 */
MVS_STATIC bool sys_proc_info(pid_t pid, mvs_proc_info *out) {
    if (!out || pid < 0) {
        errno = EINVAL;
        return false;
    }
    pid_t target = pid == 0 ? getpid() : pid;
    unsigned char in[MVS_PGTHA_LEN] = {};
    mvs_put32(in + 0, (uint32_t)target);
    in[12] = 1u;    /* PGTH#CURRENT */
    in[13] = 3u;    /* PGTH#LAST (skip thread entries) */
    in[24] = 0x98u; /* PGTHAPROCESS | PGTHACOMMAND | PGTHAFILEDATA */
    in[25] = 0u;

    unsigned char outbuf[4096] = {};
    int32_t in_len = (int32_t)sizeof in;
    unsigned char *in_ptr = in;
    int32_t out_len = (int32_t)sizeof outbuf;
    unsigned char *out_ptr = outbuf;
    int32_t retval = -1;
    int32_t retcode = 0;
    int32_t rsncode = 0;
    void *const plist[7] = {&in_len, &in_ptr,  &out_len, &out_ptr,
                            &retval, &retcode, &rsncode};
    if (bpx4_call(BPX4_GTH_OFFSET, plist) < 0) {
        errno = ENOSYS;
        return false;
    }
    if (retval != 0 && retcode == EINVAL && (in[24] & 0x08u)) {
        /* Target process may have too many open FDs for 4 KB; retry without
         * PGTHAFILEDATA so process and command metrics still succeed. */
        in[24] = 0x90u;
        retval = -1;
        retcode = 0;
        rsncode = 0;
        if (bpx4_call(BPX4_GTH_OFFSET, plist) < 0) {
            errno = ENOSYS;
            return false;
        }
    }
    if (retval != 0) {
        errno = retcode > 0 ? retcode : ESRCH;
        return false;
    }
    if (!mvs_pgth_decode(outbuf, sizeof outbuf, out)) {
        errno = EIO;
        return false;
    }
    return true;
}

/* ---- the catalog ------------------------------------------------------- */

/*
 * IGGCSI00 is AMODE 31 and takes a standard OS parameter list of three
 * addresses: reason area, selection criteria, work area, with the VL bit
 * on the last.  Under -m64, fetch() cannot load AMODE 31 MVS modules, so
 * ZASHOS31 (src/zos_os31.s) switches to AMODE 31, LOADs IGGCSI00 once,
 * invokes it, and returns to AMODE 64.  The entry point is cached in
 * csi_ep so no 31-bit storage is held between searches.
 */

/**
 * @brief Size of the work area for one IGGCSI00 search.
 *
 * With CSINUMEN = 0 (name-only search), each returned entry is 50 bytes,
 * so a single 8 KB work area holds up to 162 data set names in one CAS
 * call -- well below 32 KB/64 KB, with no resume loops and no large GETMAIN.
 */
static constexpr unsigned CSI_WORK = 8192;

/** @brief Minimum interval (ms) between live IGGCSI00 calls to protect CAS. */
static constexpr long CSI_COOLDOWN_MS = 150;

/** @brief One search's 31-bit storage: taken per search, freed before return.
 */
typedef struct csi_req {
    os31_blk blk;
    unsigned char field[CSI_FIELD_LEN];
    alignas(8) unsigned char work[CSI_WORK];
} csi_req;

static_assert(alignof(csi_req) == 8, "csi_req: doubleword alignment");

static uint32_t csi_ep;             /**< cached EPA from LOAD, 0 until loaded */
static bool csi_dead;               /**< LOAD failed or a call abended */
static bool csi_in_flight;          /**< one search at a time */
static struct timespec csi_last_ts; /**< monotonic timestamp of last CAS call */
static bool csi_has_called;         /**< csi_last_ts is valid */

/** @brief Returned by csi_call() after an abend: > 4, so the search stops. */
static constexpr int CSI_ABENDED = 20;

static sigjmp_buf os31_jb;

/** @brief Signal handler recovering from an ABEND during an AMODE 31 call. */
static void os31_trap([[maybe_unused]] int sig) {
    siglongjmp(os31_jb, 1);
}

/**
 * @brief Invoke ZASHOS31(b) while guarding against AMODE 31 abends/program
 *        checks.
 *
 * A program check or abend inside an AMODE 31 OS-linkage module arrives as a
 * signal.  The handlers are installed only for the length of the call and
 * restored before returning; `*abended` reports whether a signal fired.
 */
static int os31_call_guarded(os31_blk *b, bool *abended) {
    static const int sigs[] = {SIGABND, SIGSEGV, SIGILL, SIGFPE, SIGBUS};
    static constexpr int NSIG_OS31 = (int)ARRAY_LEN(sigs);
    struct sigaction sa = {.sa_handler = os31_trap}, old[NSIG_OS31];
    sigemptyset(&sa.sa_mask);
    for (int i = 0; i < NSIG_OS31; i++)
        sigaction(sigs[i], &sa, &old[i]);
    volatile int rc = -1;
    bool trapped = false;
    if (sigsetjmp(os31_jb, 1) == 0) {
        rc = ZASHOS31(b);
    } else {
        trapped = true;
        rc = -1;
    }
    for (int i = 0; i < NSIG_OS31; i++)
        sigaction(sigs[i], &old[i], nullptr);
    if (abended)
        *abended = trapped;
    return rc;
}

typedef struct csi_call_ctx {
    csi_req *req;
    bool called; /**< IGGCSI00 was called, so blk.ep says whether it loaded */
    bool abended;
} csi_call_ctx;

/**
 * @brief One IGGCSI00 call (a csi_call_fn).
 *
 * A program check or abend inside IGGCSI00 comes back as a signal.  It is
 * caught only for the length of the call, and the call then reports
 * failure; the caller frees the block and retires the catalog.
 */
static int csi_call(csi_area *a, void *ctx) {
    csi_call_ctx *cx = ctx;
    cx->called = true;
    os31_blk *b = &cx->req->blk;
    b->parm[0] = (uint32_t)(uintptr_t)a->reason;
    b->parm[1] = (uint32_t)(uintptr_t)a->field;
    b->parm[2] = (uint32_t)(uintptr_t)a->work | OS_VL_BIT;
    b->ep = csi_ep;
    bool abended = false;
    int rc = os31_call_guarded(b, &abended);
    if (abended) {
        cx->abended = true;
        return CSI_ABENDED;
    }
    if (b->ep)
        csi_ep = b->ep;
    return rc;
}

/**
 * @brief Is there a catalog to complete data set names from?  Always.
 */
MVS_STATIC bool sys_has_catalog(void) {
    return true;
}

/**
 * @brief List cataloged names that match a CSI filter key.
 *
 * The module is LOADed once by ZASHOS31 and its EPA cached in csi_ep.
 * All 31-bit work storage is allocated per search and freed before return.
 *
 * Searches are at least CSI_COOLDOWN_MS apart.  One that comes sooner
 * waits out the rest rather than failing: a fast typist narrowing a
 * truncated prefix gets the answer a fraction of a second later instead
 * of a bell that looks like "no match".
 *
 * @return false if the catalog could not be searched.
 */
static bool csi_run(const char *filter, mvs_name_fn *fn, void *arg,
                    bool *truncated);

MVS_STATIC bool sys_catalog_list(const char *filter, mvs_name_fn *fn, void *arg,
                                 bool *truncated) {
    if (truncated)
        *truncated = false;
    if (csi_dead || csi_in_flight)
        return false;
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
        if (csi_has_called) {
            long ms = timespec_diff_ms(now, csi_last_ts);
            if (ms >= 0 && ms < CSI_COOLDOWN_MS) {
                long wait = CSI_COOLDOWN_MS - ms;
                struct timespec ts = {0, wait * 1000000L};
                nanosleep(&ts, nullptr); /* EINTR: search a little early */
                clock_gettime(CLOCK_MONOTONIC, &now);
            }
        }
        csi_last_ts = now;
        csi_has_called = true;
    }
    return csi_run(filter, fn, arg, truncated);
}

/**
 * @brief One IGGCSI00 search, with no pacing: sys_catalog_list() paces
 *        completion's generic searches, sys_mvs_stat() looks up one name.
 */
static bool csi_run(const char *filter, mvs_name_fn *fn, void *arg,
                    bool *truncated) {
    if (csi_dead || csi_in_flight)
        return false;
    /* IGGCSI00 is AMODE 31, so all areas must live below 2 GB. */
    csi_req *r = __malloc31(sizeof *r);
    if (!r)
        return false; /* not sticky: storage may come back */
    static constexpr unsigned char iggcsi00_name[8] = {
        0xC9, 0xC7, 0xC7, 0xC3, 0xE2, 0xC9, 0xF0, 0xF0, /* "IGGCSI00" */
    };
    r->blk = (os31_blk){};
    memcpy(r->blk.name, iggcsi00_name, 8);
    csi_area a = {r->blk.reason, r->field, r->work, CSI_WORK};
    csi_call_ctx cx = {.req = r};
    csi_in_flight = true;
    bool ok = csi_search(filter, &a, csi_call, &cx, fn, arg, truncated);
    csi_in_flight = false;
    /* A filter csi_search() refused was never searched: no LOAD failed. */
    bool no_ep = cx.called && r->blk.ep == 0;
    free(r);
    if (cx.abended || no_ep) {
        csi_ep = 0;
        csi_dead = true;
        ok = false;
    }
    return ok;
}

/**
 * @brief List the members of a partitioned data set.
 *
 * The directory is read as 256-byte blocks through the C library and
 * decoded with pds_parse_block().  Verified on z/OS 3.1 for both PDS and
 * PDSE (`DSNTYPE(LIBRARY)`), where `fopen(..., "rb,recfm=u,blksize=256")`
 * delivers simulated 256-byte PDS directory blocks.
 *
 * @param dsn Data set name, without quotes.
 * @param fn  Called for each member name.
 * @param arg Passed to `fn`.
 * @return false if the directory could not be read or was malformed.
 */
MVS_STATIC bool sys_pds_members(const char *dsn, mvs_name_fn *fn, void *arg) {
    char path[64];
    if (strlen(dsn) > MVS_DSN_MAX)
        return false;
    snprintf(path, sizeof path, "//'%s'", dsn);
    FILE *f = fopen(path, "rb,recfm=u,blksize=256");
    if (!f)
        return false;
    unsigned char blk[PDS_DIRBLK];
    bool end = false;
    bool ok = true;
    while (ok && !end && fread(blk, 1, sizeof blk, f) == sizeof blk)
        ok = pds_parse_block(blk, fn, arg, &end);
    fclose(f);
    return ok && end;
}

/** @brief Most bytes of TIOT entries read (the TIOT is at most 64 KB). */
static constexpr size_t TIOT_MAX = 65536;

/**
 * @brief List the DD names allocated to this address space.
 *
 * TCB from PSATOLD (X'21C'), TIOT from TCBTIO (TCB + X'0C'), entries
 * from TIOT + 24, decoded by tiot_parse() (verified on z/OS 3.1).
 */
MVS_STATIC bool sys_dd_names(mvs_name_fn *fn, void *arg) {
    const unsigned char *tcb = ptr31(0x21c);
    const unsigned char *tiot = tcb ? ptr31((uintptr_t)(tcb + 0xc)) : nullptr;
    if (!tiot)
        return false;
    return tiot_parse(tiot + 24, TIOT_MAX, fn, arg);
}

/* ---- dynamic allocation ------------------------------------------------ */

static uint32_t bpx_ep; /**< cached EPA for BPXWDY2, 0 until LOADed */
static bool bpx_dead;   /**< LOAD failed */

/**
 * @brief Issue a BPXWDYN request, such as `alloc dd(in) da(x.y) shr`.
 *
 * BPXWDY2 is the AMODE 31 entry point that takes one NUL-terminated string
 * (with the VL bit set on its parameter word).  Invoked through ZASHOS31 so
 * it works from a 64-bit XPLINK build.  DD names allocated this way belong
 * to the address space, so a command spawned with `_BPX_SHAREAS=YES` can
 * open them as `//DD:NAME`.
 *
 * @param request The request text.
 * @param msg     Receives an explanation on failure.
 * @param msglen  Size of `msg`.
 * @return BPXWDYN's return code (0 is success), or -1 if it could not be
 *         called.
 */
MVS_STATIC int sys_dynalloc(const char *request, char *msg, size_t msglen) {
    static constexpr unsigned char bpxwdy2_name[8] = {
        0xC2, 0xD7, 0xE7, 0xE6, 0xC4, 0xE8, 0xF2, 0x40, /* "BPXWDY2 " */
    };
    int rc = -1;
    unsigned char *buf = nullptr;

    if (bpx_dead) {
        snprintf(msg, msglen, "cannot load BPXWDYN");
        goto quit;
    }
    size_t len = strlen(request);
    /* BPXWDY2 is AMODE 31: both the control block and text must be < 2 GB. */
    buf = __malloc31(sizeof(os31_blk) + len + 1);
    if (!buf) {
        snprintf(msg, msglen, "out of storage");
        goto quit;
    }
    os31_blk *b = (os31_blk *)buf;
    char *text = (char *)(buf + sizeof(os31_blk));
    *b = (os31_blk){};
    memcpy(b->name, bpxwdy2_name, 8);
    memcpy(text, request, len + 1);
    mvs_to_ebcdic(text, len);
    b->ep = bpx_ep;
    b->parm[0] = (uint32_t)(uintptr_t)text | OS_VL_BIT;

    bool abended = false;
    int call_rc = os31_call_guarded(b, &abended);
    if (abended || !b->ep) {
        bpx_ep = 0;
        bpx_dead = true;
        snprintf(msg, msglen,
                 abended ? "BPXWDYN abended" : "cannot load BPXWDYN");
        goto quit;
    }
    bpx_ep = b->ep;
    rc = call_rc;
    if (rc != 0)
        snprintf(msg, msglen, "BPXWDYN return code %d (X'%08X')", rc,
                 (unsigned)rc);

quit:
    free(buf);
    return rc;
}

/* ---- MVS system symbol substitution (ASASYMBF) ------------------------ */

static uint32_t sym_ep; /**< cached ASASYMBF entry point */
static bool sym_dead;   /**< LOAD failed */

/**
 * @brief Below-the-bar control block and work area for ASASYMBF.
 *
 * ASASYMBF expects a 32-byte SYMBFP parameter area (which fits directly in
 * `blk.parm[0..7]`) and a 1024-byte doubleword-aligned work area.
 */
typedef struct sym_req {
    os31_blk blk;
    uint32_t target_len;
    int32_t sym_rc;
    alignas(8) unsigned char work[1024];
} sym_req;

static_assert(alignof(sym_req) == 8, "sym_req: doubleword alignment");
static_assert(offsetof(sym_req, work) % 8 == 0,
              "ASASYMBF work area must be doubleword aligned");

/**
 * @brief Substitute static and dynamic MVS system symbols via `ASASYMBF`.
 *
 * Invokes the AMODE 31 `ASASYMBF` service through `ZASHOS31` using the default
 * system symbol table (`SYMBFPSYMBOLTABLE@ = 0`) and current timestamp
 * (`SYMBFPTIMESTAMP@ = 0`).  Input and output are converted between ISO8859-1
 * and IBM-1047.
 *
 * @param pattern NUL-terminated input template containing `&SYMBOL.` tokens.
 * @param out     Output buffer receiving the NUL-terminated expanded string.
 * @param outsz   Capacity of `out` in bytes (including NUL terminator).
 * @return Length of expanded string (excluding NUL), or -1 with `errno` set.
 */
MVS_STATIC ssize_t sys_mvs_sym_subst(const char *pattern, char *out,
                                     size_t outsz) {
    static constexpr unsigned char asasymbf_name[8] = {
        0xC1, 0xE2, 0xC1, 0xE2, 0xE8, 0xD4, 0xC2, 0xC6, /* "ASASYMBF" */
    };
    static constexpr size_t SYM_PAT_MAX = 4096;
    static constexpr size_t SYM_OUT_MAX = 65535;
    ssize_t rc = -1;
    unsigned char *buf = nullptr;

    if (!pattern || !out || outsz == 0) {
        errno = EINVAL;
        goto cleanup;
    }
    size_t patlen = strlen(pattern);
    if (patlen == 0) {
        out[0] = '\0';
        rc = 0;
        goto cleanup;
    }
    if (patlen > SYM_PAT_MAX) {
        errno = EINVAL;
        goto cleanup;
    }
    if (sym_dead) {
        errno = ENOSYS;
        goto cleanup;
    }

    size_t out_cap = outsz - 1;
    if (out_cap > SYM_OUT_MAX)
        out_cap = SYM_OUT_MAX;

    buf = __malloc31(sizeof(sym_req) + patlen + out_cap);
    if (!buf) {
        errno = ENOMEM;
        goto cleanup;
    }
    sym_req *req = (sym_req *)buf;
    char *pat_ebc = (char *)(buf + sizeof(sym_req));
    char *tgt_ebc = pat_ebc + patlen;

    req->blk = (os31_blk){};
    memcpy(req->blk.name, asasymbf_name, 8);
    req->blk.ep = sym_ep;
    req->target_len = (uint32_t)out_cap;
    req->sym_rc = -1;

    memcpy(pat_ebc, pattern, patlen);
    mvs_to_ebcdic(pat_ebc, patlen);

    /* SYMBFP parameter area (SYS1.MACLIB(ASASYMBP)); no VL bit. */
    req->blk.parm[0] = (uint32_t)(uintptr_t)pat_ebc;
    req->blk.parm[1] = (uint32_t)patlen;
    req->blk.parm[2] = (uint32_t)(uintptr_t)tgt_ebc;
    req->blk.parm[3] = (uint32_t)(uintptr_t)&req->target_len;
    req->blk.parm[4] = 0u; /* default system symbol table */
    req->blk.parm[5] = 0u; /* current system timestamp */
    req->blk.parm[6] = (uint32_t)(uintptr_t)&req->sym_rc;
    req->blk.parm[7] = (uint32_t)(uintptr_t)req->work;

    bool abended = false;
    (void)os31_call_guarded(&req->blk, &abended);
    if (abended || !req->blk.ep) {
        sym_ep = 0;
        sym_dead = true;
        errno = ENOSYS;
        goto cleanup;
    }
    sym_ep = req->blk.ep;

    if (req->sym_rc == 8) {
        errno = ENOBUFS;
        goto cleanup;
    }
    if (req->sym_rc != 0 && req->sym_rc != 4 && req->sym_rc != 12 &&
        req->sym_rc != 16) {
        errno = EIO;
        goto cleanup;
    }

    size_t got = req->target_len;
    if (got > out_cap)
        got = out_cap;
    memcpy(out, tgt_ebc, got);
    mvs_from_ebcdic(out, got);
    out[got] = '\0';
    rc = (ssize_t)got;

cleanup:
    free(buf);
    return rc;
}

/* ---- CPC / LPAR hardware information (CSRSI) -------------------------- */

static uint32_t csrsi_ep; /**< cached CSRSI entry point */
static bool csrsi_dead;   /**< LOAD failed */

/**
 * @brief Below-the-bar control block and `SIV1V2` output buffer for CSRSI.
 */
typedef struct csrsi_req {
    os31_blk blk;
    int32_t request;
    int32_t infolen;
    int32_t csrsi_rc;
    alignas(8) unsigned char info[MVS_CSRSI_V1V2_LEN];
} csrsi_req;

static_assert(alignof(csrsi_req) == 8, "csrsi_req: doubleword alignment");

/**
 * @brief Query CPC and LPAR hardware information via AMODE 31 `CSRSI`.
 *
 * Requests `CSRSI_REQUEST_V1CPC_MACHINE | CSRSI_REQUEST_V2CPC_LPAR` (3)
 * into a below-the-bar `SIV1V2` buffer (`MVS_CSRSI_V1V2_LEN` bytes) and
 * decodes it with `mvs_csrsi_decode()`.
 *
 * @param out Receives the decoded hardware metrics on success.
 * @return true on success, false with `errno` set on failure.
 */
MVS_STATIC bool sys_csrsi(mvs_csrsi *out) {
    static constexpr unsigned char csrsi_name[8] = {
        0xC3, 0xE2, 0xD9, 0xE2, 0xC9, 0x40, 0x40, 0x40, /* "CSRSI   " */
    };
    static constexpr int32_t CSRSI_REQ_V1V2 =
        3; /* V1CPC_MACHINE | V2CPC_LPAR */
    bool ok = false;
    csrsi_req *req = nullptr;

    if (!out) {
        errno = EINVAL;
        goto cleanup;
    }
    if (csrsi_dead) {
        errno = ENOSYS;
        goto cleanup;
    }
    req = __malloc31(sizeof(csrsi_req));
    if (!req) {
        errno = ENOMEM;
        goto cleanup;
    }

    req->blk = (os31_blk){};
    memcpy(req->blk.name, csrsi_name, 8);
    req->blk.ep = csrsi_ep;
    req->request = CSRSI_REQ_V1V2;
    req->infolen = (int32_t)MVS_CSRSI_V1V2_LEN;
    req->csrsi_rc = -1;
    memset(req->info, 0, sizeof req->info);

    req->blk.parm[0] = (uint32_t)(uintptr_t)&req->request;
    req->blk.parm[1] = (uint32_t)(uintptr_t)&req->infolen;
    req->blk.parm[2] = (uint32_t)(uintptr_t)req->info;
    req->blk.parm[3] = (uint32_t)(uintptr_t)&req->csrsi_rc | OS_VL_BIT;

    bool abended = false;
    (void)os31_call_guarded(&req->blk, &abended);
    if (abended || !req->blk.ep) {
        csrsi_ep = 0;
        csrsi_dead = true;
        errno = ENOSYS;
        goto cleanup;
    }
    csrsi_ep = req->blk.ep;

    if (req->csrsi_rc != 0) {
        errno = (req->csrsi_rc == 4 || req->csrsi_rc == 8) ? ENOSYS : EIO;
        goto cleanup;
    }
    if (!mvs_csrsi_decode(req->info, sizeof req->info, out)) {
        errno = EIO;
        goto cleanup;
    }
    ok = true;

cleanup:
    free(req);
    return ok;
}

/* ---- the code set of data sets ---------------------------------------- */

/**
 * @brief `ZASH_DSN_CODESET`: what the text in data sets is encoded in.
 *
 * A data set has no file tag, so this cannot be found out.  Unset means
 * IBM-1047, through the tables in mvsfmt.c.
 */
static struct {
    char name[_CSNAME_LEN_MAX + 1]; /**< as given; "" when unset */
    int ccsid;                      /**< 0 until loaded, -1 if unusable */
    unsigned char from[256];        /**< to ISO8859-1 */
    unsigned char to[256];          /**< from ISO8859-1 */
} dsn_code;

/**
 * @brief The variable has changed.  The tables are built at the next use.
 */
MVS_STATIC void sys_dsn_codeset(const char *value) {
    dsn_code.ccsid = 0;
    int n =
        snprintf(dsn_code.name, sizeof dsn_code.name, "%s", value ? value : "");
    if (n >= (int)sizeof dsn_code.name)
        dsn_code.ccsid = -1;
}

/** @brief Fill a table by converting each byte by itself. */
static bool dsn_table(unsigned char tbl[256], const char *to, const char *from,
                      unsigned char sub) {
    iconv_t cd = iconv_open(to, from);
    if (cd == (iconv_t)-1)
        return false;
    for (unsigned i = 0; i < 256; i++) {
        char in = (char)i;
        char out[8];
        char *ip = &in;
        char *op = out;
        size_t il = 1;
        size_t ol = sizeof out;
        bool ok = iconv(cd, &ip, &il, &op, &ol) != (size_t)-1 && op - out == 1;
        tbl[i] = ok ? (unsigned char)out[0] : sub;
        (void)iconv(cd, nullptr, nullptr, nullptr, nullptr);
    }
    iconv_close(cd);
    return true;
}

/**
 * @brief The CCSID of data set text.
 * @return 0 if `ZASH_DSN_CODESET` is unset, -1 (with a message) if it does
 *         not name a single-byte EBCDIC code set.
 */
MVS_STATIC int sys_dsn_ccsid(void) {
    if (!dsn_code.name[0] || dsn_code.ccsid > 0)
        return dsn_code.ccsid;
    char name[_CSNAME_LEN_MAX + 1];
    memcpy(name, dsn_code.name, sizeof name);
    char *end;
    long n = strtol(name, &end, 10);
    if (*end)
        n = __toCcsid(name);
    bool ok = dsn_code.ccsid == 0 && n > 0 && n < CCSID_BINARY &&
              __toCSName((__ccsid_t)n, name) == 0 &&
              dsn_table(dsn_code.from, "ISO8859-1", name, 0x1a) &&
              dsn_table(dsn_code.to, name, "ISO8859-1", 0x3f) &&
              dsn_code.to['A'] == 0xc1 && dsn_code.to['0'] == 0xf0;
    if (!ok) {
        sh_warn("ZASH_DSN_CODESET: %s: not a single-byte EBCDIC code set",
                dsn_code.name);
        return -1;
    }
    /* The C library ends a record at X'15' whatever the code set. */
    dsn_code.to['\n'] = 0x15;
    dsn_code.from[0x15] = '\n';
    dsn_code.ccsid = (int)n;
    return dsn_code.ccsid;
}

/**
 * @brief Have a pipe or here-document read in the code set of data sets.
 *
 * It was set up with SETCVTON, which knows only IBM-1047 and ISO8859-1 and
 * so does nothing for a program running with another CCSID.
 *
 * @param fd The standard input of a program about to be started.
 */
MVS_STATIC void sys_dsn_stdin(int fd) {
    struct stat st;
    if (dsn_code.ccsid <= 0 || fstat(fd, &st) < 0)
        return;
    int ccsid = st.st_tag.ft_ccsid;
    if (!ccsid || ccsid == CCSID_BINARY || !st.st_tag.ft_txtflag)
        return;
    struct f_cnvrt cv = {};
    cv.cvtcmd = SETCVTALL;
    cv.pccsid = (short)dsn_code.ccsid;
    cv.fccsid = (short)ccsid;
    fcntl(fd, F_CONTROL_CVT, &cv);
}
/** @brief Convert data set text to the program's character set, in place. */
static void dsn_decode(char *s, size_t n) {
    if (dsn_code.ccsid <= 0) {
        mvs_from_ebcdic(s, n);
        return;
    }
    for (size_t i = 0; i < n; i++)
        s[i] = (char)dsn_code.from[(unsigned char)s[i]];
}

/** @brief Convert the program's text to that of data sets, in place. */
static void dsn_encode(char *s, size_t n) {
    if (dsn_code.ccsid <= 0) {
        mvs_to_ebcdic(s, n);
        return;
    }
    for (size_t i = 0; i < n; i++)
        s[i] = (char)dsn_code.to[(unsigned char)s[i]];
}
/* ---- MVS data set and DD redirection ---------------------------------- */

/** @brief State for a staged MVS output redirection, committed on close. */
typedef struct mvs_out_handle {
    int fd;      /**< seekable fd to the unlinked staging file */
    bool append; /**< true for >>, false for > / >| */
    char path[]; /**< MVS path ("//'DSN'" or "//DD:NAME") */
} mvs_out_handle;

/**
 * @brief Create an unlinked, tagged staging file above descriptor 9.
 *
 * On failure, `left` receives the created pathname when it may remain linked.
 * Mode 0600 restricts ordinary pathname opens by other users; it does not
 * protect against an attacker that already opened the created name.
 */
static int mvs_tmp_fd(const char *tmpdir, char *left, size_t leftsz) {
    int fd = sh_tmpfile_unlinked(tmpdir, "zashmvs", left, leftsz);
    int copy = -1;
    if (fd < 0)
        goto cleanup;
    sys_tmp_tag(fd);
    copy = sys_dupfd(fd, SYS_NFD);

cleanup:
    if (fd >= 0) {
        if (copy < 0)
            (void)close_err(fd);
        else
            close(fd);
    }
    return copy;
}

/** @brief Basic syntax check before staging an MVS output path. */
static bool mvs_path_plausible(const char *path) {
    size_t len = strlen(path);
    if (path[2] == '\'')
        return len >= 5 && path[len - 1] == '\'';
    /* //DD:NAME or //DD:NAME(MEM) */
    const char *dd = path + 5;
    size_t dlen = strcspn(dd, "(");
    return dlen >= 1 && dlen <= 8;
}

/** @brief True if `path` uses MVS dataset (`//'`) or DD (`//DD:`) syntax. */
MVS_STATIC bool sys_is_mvs_path(const char *path) {
    return mvs_is_path(path);
}

/**
 * @brief What an MVS name is, for `test` and `[[ ]]`.
 *
 * Without want_kind, `-e` on a data set or DD named without a member asks
 * the catalog (one exact IGGCSI00 search) or the TIOT: no allocation, no
 * ENQ, no RACF READ, and no HSM recall, as `stat()` needs no read access
 * to a UNIX file.  Anything else is opened ("rb") and fldata() says what
 * it is: about 3 ms on z/OS 3.1, 1 ms for a name the catalog lacks.
 * That needs READ access and recalls a migrated data set.
 *
 * Empty VSAM clusters, VSAM Linear Data Sets (LDS), and GDG bases cannot be
 * opened with `fopen(..., "rb")`; when `fopen` fails on a bare DSN we fall
 * back to CSI so `[ -f ]` recognizes VSAM clusters/LDS and `[ -d ]`
 * recognizes GDG bases.
 *
 * @param path      A path sys_is_mvs_path() accepts.
 * @param want_kind Tell a sequential data set, a PDS, VSAM, GDG, and a
 *                  member apart.
 * @return The kind, MVSK_EXISTS when only existence was asked for (or
 *         fldata() failed), or MVSK_NONE.
 */
MVS_STATIC mvs_kind sys_mvs_stat(const char *path, bool want_kind) {
    mvs_parts mp;
    if (!mvs_split(path, &mp))
        return MVSK_NONE;
    if (!want_kind && !mp.member[0]) {
        mvs_find f = {.want = mp.name};
        bool ok = mp.dd ? sys_dd_names(mvs_find_name, &f)
                        : csi_run(mp.name, mvs_find_name, &f, nullptr);
        return ok && f.found ? MVSK_EXISTS : MVSK_NONE;
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        /* Empty VSAM clusters, VSAM LDS and GDG bases cannot be opened
         * "rb". */
        if (!mp.dd && !mp.member[0]) {
            mvs_find f = {.want = mp.name};
            if (csi_run(mp.name, mvs_find_name, &f, nullptr) && f.found)
                return mvs_kind_from_csi(f.type);
        }
        return MVSK_NONE;
    }
    fldata_t fd;
    char fn[FILENAME_MAX];
    int rc = fldata(fp, fn, &fd);
    mvs_kind kind = MVSK_EXISTS;
    if (rc == 0) {
        if (fd.__dsorgPDSmem) {
            kind = MVSK_MEMBER;
        } else if (fd.__dsorgPDSdir || fd.__dsorgPO) {
            kind = MVSK_PDS;
        } else if (fd.__dsorgVSAM) {
            kind = MVSK_VSAM;
        } else if (fd.__dsorgPS || fd.__dsorgConcat) {
            kind = MVSK_SEQ;
        } else if (fd.__dsorgHFS) {
            /* //DD:NAME allocated to a z/OS UNIX PATH(...) file or dir. */
            struct stat st;
            int fno = fileno(fp);
            if (fno >= 0 && fstat(fno, &st) == 0) {
                if (S_ISDIR(st.st_mode))
                    kind = MVSK_PDS;
                else if (S_ISREG(st.st_mode))
                    kind = MVSK_SEQ;
            }
        }
    }
    fclose(fp);
    return kind;
}

/**
 * @brief Return the backing data set or UNIX path for an allocated DD.
 * @param ddname DD name (1..8 chars, case-insensitive).
 * @param out    Receives the backing name.
 * @param outsz  Size of `out`.
 * @return 0 on success, -1 if the DD is not allocated or cannot be queried.
 */
MVS_STATIC int sys_dd_info(const char *ddname, char *out, size_t outsz) {
    char path[20];
    int n = snprintf(path, sizeof path, "//DD:%s", ddname);
    if (n <= 0 || (size_t)n >= sizeof path)
        return -1;
    mvs_parts mp;
    if (!mvs_split(path, &mp) || !mp.dd || mp.member[0])
        return -1;
    FILE *fp = fopen(path, "rb");
    if (!fp)
        return -1;
    fldata_t fd;
    char fn[FILENAME_MAX];
    int rc = fldata(fp, fn, &fd);
    int wn = -1;
    if (rc == 0) {
        const char *name = (fd.__dsname && fd.__dsname[0]) ? fd.__dsname : fn;
        if (name[0])
            wn = snprintf(out, outsz, "%s", name);
    }
    fclose(fp);
    return wn > 0 && (size_t)wn < outsz ? 0 : -1;
}

/**
 * @brief Evaluate `-s`, `-r`, or `-w` on an MVS path.
 */
MVS_STATIC bool sys_mvs_access(const char *path, char op) {
    mvs_parts mp;
    if (!mvs_split(path, &mp))
        return false;
    const char *mode = op == 'w' ? "rb+" : "rb";
    FILE *fp = fopen(path, mode);
    if (!fp && op == 'w')
        fp = fopen(path, "rb+,type=record"); /* VSAM KSDS/AIX/PATH update */
    if (!fp)
        return false;
    bool ok = true;
    if (op == 's') {
        fldata_t fd;
        char fn[FILENAME_MAX];
        int rc = fldata(fp, fn, &fd);
        if (rc == 0 && fd.__dsorgHFS) {
            struct stat st;
            int fno = fileno(fp);
            ok = fno >= 0 && fstat(fno, &st) == 0 && st.st_size > 0;
        } else if (rc == 0 && (fd.__dsorgPDSdir || fd.__dsorgPO) &&
                   !fd.__dsorgPDSmem) {
            ok = true;
        } else {
            ok = fgetc(fp) != EOF;
        }
    }
    fclose(fp);
    return ok;
}

/** @brief Largest record the shell reads from a record-mode VSAM file. */
static constexpr size_t VSAM_REC_MAX = 65536;

/**
 * @brief Stream a record-mode VSAM file into a seekable staging descriptor,
 *        translating each record from IBM-1047 and appending one '\n'.
 *
 * fread() on a record stream returns one record's length when size is 1 and
 * count is the maximum expected length, and advances to the next record.  It
 * returns the full count when the record is at least that long, so a buffer
 * of #VSAM_REC_MAX + 1 bytes distinguishes a record the shell can hold from
 * one that is actually oversized; the declared `__maxreclen` is not used to
 * reject a cluster whose records fit.
 *
 * A zero-length record read with _EDC_ZERO_RECLEN=Y returns zero with neither
 * ferror() nor feof() set; without that variable LE ignores empty records.
 * EOF is reached only by reading past the last data.  The framing newline is
 * always appended, so a record whose decoded payload ends in '\n' gets the
 * payload newline plus the record separator.
 *
 * @param f      The file, opened `rb,type=record`.
 * @param tmpdir Where the staging file goes.
 * @param err    Receives the reason a record could not be read, for the
 *               caller's one diagnostic, or stays empty.  Nothing is
 *               printed here: the caller knows where its message goes, and
 *               `2>/dev/null` has to silence it.
 * @param errsz  Capacity of `err`.
 * @return A readable descriptor, or -1 with errno set: EFBIG for a record
 *         longer than #VSAM_REC_MAX, ENOTSUP when the final stream is not a
 *         record-mode VSAM data set.
 */
static int mvs_read_records(FILE *f, const char *tmpdir, char *err,
                            size_t errsz, char *left, size_t leftsz) {
    int fd = -1;
    int errnum = 0;
    char *rec = nullptr;
    fldata_t fi;
    char fn[FILENAME_MAX];
    if (fldata(f, fn, &fi) != 0 || fi.__dsorgVSAM == 0 || fi.__dsorgHFS != 0) {
        if (err && errsz)
            snprintf(err, errsz, "stream is not a record-mode VSAM data set");
        errnum = ENOTSUP;
        goto quit;
    }
    size_t read_cap = 0;
    if (ckd_add(&read_cap, VSAM_REC_MAX, (size_t)1)) {
        errnum = ENOMEM;
        goto quit;
    }
    rec = malloc(read_cap);
    if (!rec) {
        errnum = ENOMEM;
        goto quit;
    }
    fd = mvs_tmp_fd(tmpdir, left, leftsz);
    if (fd < 0) {
        errnum = errno;
        goto quit;
    }
    for (;;) {
        errno = 0;
        size_t n = fread(rec, 1, read_cap, f);
        int read_errno = errno;
        bool read_error = ferror(f) != 0;
        bool read_eof = feof(f) != 0;
        if (read_error) {
            errnum = read_errno ? read_errno : EIO;
            goto fail_fd;
        }
        if (n == read_cap) {
            if (err && errsz)
                snprintf(err, errsz, "record exceeds %zu bytes", VSAM_REC_MAX);
            errnum = EFBIG;
            goto fail_fd;
        }
        if (read_eof)
            break;
        dsn_decode(rec, n);
        rec[n] = '\n';
        if (!write_all(fd, rec, n + 1)) {
            errnum = errno;
            goto fail_fd;
        }
    }
    if (lseek(fd, 0, SEEK_SET) < 0) {
        errnum = errno;
        goto fail_fd;
    }
    goto quit;

fail_fd:
    close(fd);
    fd = -1;
quit:
    free(rec);
    fclose(f);
    if (fd < 0)
        errno = errnum ? errnum : EIO;
    return fd;
}

/**
 * @brief Return true when `f` delivers/expects raw IBM-1047 bytes (all MVS
 *        data sets, including VSAM where fileno(f) can be 0 rather than -1),
 *        and false for a //DD:NAME allocated to a z/OS UNIX PATH(...) where
 *        LE already performs ASCII conversion.
 */
static bool mvs_stream_info(FILE *f, bool *is_vsam) {
    fldata_t fd;
    char fn[FILENAME_MAX];
    if (fldata(f, fn, &fd) == 0) {
        if (is_vsam)
            *is_vsam = fd.__dsorgVSAM != 0;
        return !fd.__dsorgHFS;
    }
    if (is_vsam)
        *is_vsam = false;
    bool raw = fileno(f) < 0;
    if (raw)
        errno = 0;
    return raw;
}

/**
 * @brief Materialize an MVS data set or DD into a readable POSIX descriptor.
 *
 * Small inputs (<= 512 bytes) go through a pipe with no temp file; larger
 * ones spill to an unlinked, tagged staging file.  VSAM clusters
 * are read in record mode (`rb,type=record`) so each record becomes one
 * newline-terminated line.  The data set is closed before returning so its
 * SHR ENQ is never held across a command.
 */
MVS_STATIC int sys_mvs_open_in(const char *path, const char *tmpdir, char *err,
                               size_t errsz, char *left, size_t leftsz) {
    if (err && errsz)
        err[0] = '\0';
    if (left && leftsz)
        left[0] = '\0';
    if (sys_dsn_ccsid() < 0) {
        errno = EINVAL;
        return -1;
    }
    FILE *f = fopen(path, "r");
    if (!f) {
        int text_errno = errno;
        /* strerror() may return storage another call overwrites. */
        char text_msg[128] = {};
        if (text_errno)
            snprintf(text_msg, sizeof text_msg, "%s", strerror(text_errno));
        /* Fallback for VSAM clusters that only open in record mode. */
        errno = 0;
        f = fopen(path, "rb,type=record");
        if (!f) {
            int rec_errno = errno;
            errno = rec_errno ? rec_errno : (text_errno ? text_errno : EIO);
            return -1;
        }
        int fd = mvs_read_records(f, tmpdir, err, errsz, left, leftsz);
        if (fd < 0) {
            int rec_errno = errno;
            if (rec_errno == ENOTSUP && text_msg[0] && err && errsz) {
                char detail[128] = {};
                snprintf(detail, sizeof detail, "%s", err);
                snprintf(err, errsz, "text open failed: %s; %s", text_msg,
                         detail);
            }
            errno = rec_errno;
        }
        return fd;
    }
    bool is_vsam = false;
    bool raw_ebcdic = mvs_stream_info(f, &is_vsam);
    if (raw_ebcdic && is_vsam) {
        fclose(f);
        errno = 0;
        f = fopen(path, "rb,type=record");
        if (!f) {
            int rec_errno = errno;
            errno = rec_errno ? rec_errno : EIO;
            return -1;
        }
        return mvs_read_records(f, tmpdir, err, errsz, left, leftsz);
    }
    bool ok = false;
    int fd = -1;  /* what the command reads */
    int out = -1; /* the pipe's other end */
    int ret = -1;
    char buf[8192];
    size_t n = fread(buf, 1, sizeof buf, f);
    if (ferror(f))
        goto cleanup;
    if (raw_ebcdic)
        dsn_decode(buf, n);
    if (feof(f) && n <= 512) {
        int p[2];
        if (sys_pipe(p) < 0)
            goto cleanup;
        fd = p[0];
        out = p[1];
        ok = write_all(out, buf, n);
        goto cleanup;
    }
    fd = mvs_tmp_fd(tmpdir, left, leftsz);
    if (fd < 0)
        goto cleanup;
    ok = write_all(fd, buf, n);
    while (ok && !feof(f)) {
        n = fread(buf, 1, sizeof buf, f);
        if (ferror(f)) {
            ok = false;
            break;
        }
        if (n) {
            if (raw_ebcdic)
                dsn_decode(buf, n);
            if (!write_all(fd, buf, n))
                ok = false;
        }
    }
    if (ok && lseek(fd, 0, SEEK_SET) < 0)
        ok = false;

cleanup:;
    int errnum = errno;
    ret = ok ? fd : -1;
    fclose(f);
    if (ret >= 0) {
        if (out >= 0)
            close(out);
    } else {
        if (out >= 0) {
            errno = errnum;
            (void)close_err(out);
        }
        if (fd >= 0) {
            errno = errnum;
            (void)close_err(fd);
        }
        errno = errnum ? errnum : EIO;
    }
    return ret;
}

/**
 * @brief Open a staging descriptor for writing to an MVS data set or DD.
 *
 * The command writes to a normal POSIX descriptor; sys_mvs_close_out()
 * streams the staged bytes to `fopen(path, ...)` once the command finishes.
 */
MVS_STATIC int sys_mvs_open_out(const char *path, bool append, bool noclobber,
                                const char *tmpdir, void **out, char *left,
                                size_t leftsz) {
    *out = nullptr;
    if (left && leftsz)
        left[0] = '\0';
    if (sys_dsn_ccsid() < 0 || !mvs_path_plausible(path)) {
        errno = EINVAL;
        return -1;
    }
    if (noclobber) {
        FILE *probe = fopen(path, "r");
        if (probe) {
            fclose(probe);
            errno = EEXIST;
            return -1;
        }
    }
    int wfd = -1;
    int tfd = mvs_tmp_fd(tmpdir, left, leftsz);
    if (tfd < 0)
        return -1;
    wfd = sys_dupfd(tfd, SYS_NFD);
    if (wfd < 0)
        goto fail;
    size_t plen = strlen(path);
    mvs_out_handle *h = malloc(sizeof *h + plen + 1);
    if (!h) {
        errno = ENOMEM;
        goto fail;
    }
    h->fd = tfd;
    h->append = append;
    memcpy(h->path, path, plen + 1);
    *out = h;
    return wfd;

fail:
    if (wfd >= 0)
        (void)close_err(wfd);
    return close_err(tfd);
}

/**
 * @brief Staging descriptor owned by an MVS output handle.
 */
MVS_STATIC int sys_mvs_out_fd(const void *out) {
    return out ? ((const mvs_out_handle *)out)->fd : -1;
}

/**
 * @brief Format z/OS `__amrc` SVC 99 / VSAM RPL / MVS I/O diagnostic suffix
 *        for actionable error messages (empty string if no MVS error is set).
 */
static void mvs_amrc_detail(char *buf, size_t sz) {
    buf[0] = '\0';
    const __amrc_type *am = __amrc;
    if (!am || am->__last_op == __IO_INIT)
        return;
    unsigned op = am->__last_op;
    if (op == __SVC99_ALLOC || op == __SVC99_ALLOC_NEW ||
        op == __SVC99_UNALLOC) {
        if (am->__code.__alloc.__svc99_error || am->__code.__alloc.__svc99_info)
            snprintf(buf, sz, " (SVC99 error=0x%04X info=0x%04X)",
                     am->__code.__alloc.__svc99_error,
                     am->__code.__alloc.__svc99_info);
    } else if (op >= __VSAM_OPEN_FAIL) {
        snprintf(buf, sz, " (VSAM op=%u rc=%u fdbk=%u)", op,
                 am->__code.__feedback.__rc, am->__code.__feedback.__fdbk);
    } else if (am->__code.__error != 0) {
        snprintf(buf, sz, " (MVS op=%u code=0x%08X)", op,
                 (unsigned)am->__code.__error);
    }
}

/** @brief Convert one record to EBCDIC and write it to `f`, warning on error.
 */
static bool mvs_write_one_record(FILE *f, char *line, size_t len,
                                 const char *path) {
    dsn_encode(line, len);
    if (fwrite(line, 1, len, f) != len) {
        int e = errno;
        char detail[64];
        mvs_amrc_detail(detail, sizeof detail);
        sh_warn("cannot write %s: %s%s", path, strerror(e ? e : EIO), detail);
        return false;
    }
    return true;
}

/**
 * @brief Write newline-delimited lines from `src_fd` as individual VSAM
 *        records (IBM-1047, without trailing '\n').
 */
static bool mvs_write_records(int src_fd, FILE *f, const char *path) {
    bool ok = true;
    size_t cap = 4096;
    size_t len = 0;
    char *line = malloc(cap);
    if (!line) {
        sh_warn("cannot write %s: out of memory", path);
        return false;
    }
    char buf[8192];
    for (;;) {
        ssize_t r = read(src_fd, buf, sizeof buf);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            sh_warn("cannot write %s: %s", path, strerror(errno));
            ok = false;
            break;
        }
        if (r == 0)
            break;
        size_t pos = 0;
        size_t avail = (size_t)r;
        while (pos < avail) {
            char *nl = memchr(buf + pos, '\n', avail - pos);
            size_t chunk = nl ? (size_t)(nl - (buf + pos)) : (avail - pos);
            if (len + chunk > cap) {
                size_t ncap = len + chunk;
                if (ncap > VSAM_REC_MAX) {
                    sh_warn("cannot write %s: record exceeds %zu bytes", path,
                            VSAM_REC_MAX);
                    ok = false;
                    goto quit;
                }
                char *tmp = realloc(line, ncap);
                if (!tmp) {
                    sh_warn("cannot write %s: out of memory", path);
                    ok = false;
                    goto quit;
                }
                line = tmp;
                cap = ncap;
            }
            if (chunk > 0) {
                memcpy(line + len, buf + pos, chunk);
                len += chunk;
            }
            pos += chunk + (nl ? 1 : 0);
            if (nl && len > 0) {
                if (!mvs_write_one_record(f, line, len, path)) {
                    ok = false;
                    goto quit;
                }
                len = 0;
            }
        }
    }
    if (ok && len > 0)
        ok = mvs_write_one_record(f, line, len, path);
quit:
    free(line);
    return ok;
}

/**
 * @brief Commit (or discard) a staged MVS output redirection.
 */
MVS_STATIC bool sys_mvs_close_out(void *out, bool commit) {
    if (!out)
        return true;
    mvs_out_handle *h = out;
    bool ok = true;
    FILE *f = nullptr;
    if (!commit)
        goto quit;
    if (lseek(h->fd, 0, SEEK_SET) < 0) {
        sh_warn("cannot write %s: %s", h->path, strerror(errno));
        ok = false;
        goto quit;
    }
    bool record_mode = false;
    f = h->append ? fopen(h->path, "a") : fopen(h->path, "w,recfm=*");
    if (!f && !h->append)
        f = fopen(h->path, "w");
    if (!f) {
        /* VSAM KSDS/AIX disallow stream write; fall back to record mode. */
        f = fopen(h->path, h->append ? "ab+,type=record" : "wb,type=record");
        record_mode = f != nullptr;
    }
    if (!f) {
        int e = errno;
        char detail[64];
        mvs_amrc_detail(detail, sizeof detail);
        sh_warn("cannot create %s: %s%s", h->path, strerror(e ? e : EIO),
                detail);
        ok = false;
        goto quit;
    }
    if (record_mode) {
        ok = mvs_write_records(h->fd, f, h->path);
    } else {
        bool raw_ebcdic = mvs_stream_info(f, nullptr);
        char buf[8192];
        for (;;) {
            ssize_t r = read(h->fd, buf, sizeof buf);
            if (r < 0) {
                if (errno == EINTR)
                    continue;
                sh_warn("cannot write %s: %s", h->path, strerror(errno));
                ok = false;
                break;
            }
            if (r == 0)
                break;
            if (raw_ebcdic)
                dsn_encode(buf, (size_t)r);
            if (fwrite(buf, 1, (size_t)r, f) != (size_t)r) {
                int e = errno;
                sh_warn("cannot write %s: %s", h->path, strerror(e ? e : EIO));
                ok = false;
                break;
            }
        }
    }
    if (fclose(f) != 0 && ok) {
        int e = errno;
        sh_warn("cannot write %s: %s", h->path, strerror(e ? e : EIO));
        ok = false;
    }
quit:
    close(h->fd);
    free(h);
    return ok;
}

/* z/OS has pipe2(), O_CLOEXEC, and dup3() (BPX4FCT F_DUPFD3 = 17, exact target
 * newfd + O_CLOEXEC) under _XPLATFORM_SOURCE, but still has no F_DUPFD_CLOEXEC
 * (lowest free >= min + FD_CLOEXEC; verified on z/OS 3.1), so sys_dupfd()
 * keeps F_DUPFD + F_SETFD. */

UNITY_STATIC int sys_dupfd(int fd, int min);

/**
 * @brief Create a pipe with both ends above descriptor 9. See sys_posix.c.
 */
UNITY_STATIC int sys_pipe(int fd[2]) {
    if (pipe2(fd, O_CLOEXEC) < 0)
        return -1;
    for (int i = 0; i < 2; i++) {
        if (fd[i] >= SYS_NFD)
            continue;
        int high = sys_dupfd(fd[i], SYS_NFD);
        if (high < 0)
            goto fail;
        close(fd[i]);
        fd[i] = high;
    }
    pipe_tag(fd);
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
#ifdef F_DUPFD_CLOEXEC
    return fcntl(fd, F_DUPFD_CLOEXEC, min);
#else
    int copy = fcntl(fd, F_DUPFD, min);
    if (copy >= 0)
        (void)fcntl(copy, F_SETFD, FD_CLOEXEC);
    return copy;
#endif
}

/**
 * @brief open() with close-on-exec.
 */
UNITY_STATIC int sys_open(const char *path, int flags, mode_t mode) {
    return open(path, flags | O_CLOEXEC, mode);
}

/**
 * @brief Open a directory descriptor for `*at()` calls (`O_PATH |
 * O_DIRECTORY`).
 *
 * `O_PATH` succeeds even on searchable, non-readable directories (e.g. `0311`),
 * and works with `openat2()`, `fstatat()`, and `__chattrat()` on z/OS 3.1.
 */
int sys_open_dir(const char *dir) {
    return open(dir, O_PATH | O_DIRECTORY | O_CLOEXEC);
}

/**
 * @brief Open `rel` relative to `dirfd` with `openat2()` (`BPX4OAT`) and
 *        `RESOLVE_*` constraints plus `O_CLOEXEC`.
 */
int sys_openat_safe(int dirfd, const char *rel, int flags, mode_t mode,
                    unsigned resolve) {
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
    return (int)openat2(dirfd, rel, &how, sizeof how);
}

/**
 * @brief Open `path` atomically refusing a symlink at the final component via
 *        `openat2()` (`BPX4OAT`) with `O_NOFOLLOW | O_CLOEXEC`.
 */
UNITY_STATIC int sys_open_nofollow(const char *path, int flags, mode_t mode) {
    struct open_how how = {
        .flags = (uint64_t)(unsigned)(flags | O_CLOEXEC | O_NOFOLLOW),
        .mode = (flags & O_CREAT) ? (uint64_t)(mode & 07777) : 0,
        .resolve = 0,
    };
    return (int)openat2(AT_FDCWD, path, &how, sizeof how);
}

/**
 * @brief Close every open descriptor in `[lo..hi]`, or `[lo..OPEN_MAX)` when
 *        `hi < 0`, in a single BPX4FCT F_CLOSFD syscall.
 */
UNITY_STATIC void sys_close_range(int lo, int hi) {
    if (lo < 0 || (hi >= 0 && hi < lo))
        return;
    (void)fcntl(lo, F_CLOSFD, hi);
}

/**
 * @brief Install signal actions for one or more sets of signals via
 *        `__sigactionset()` (`BPX4SA2`).
 *
 * Uses `__SSET_IGINVALID` so uncatchable signals (e.g. `SIGKILL`/`SIGSTOP`)
 * in a batch are ignored without aborting the remaining signals.
 */
UNITY_STATIC void sys_sigaction_set(const sys_sigact *acts, size_t n) {
    if (n == 0)
        return;
    __sigactionset_t sa[4];
    size_t count = 0;
    for (size_t i = 0; i < n; i++) {
        sa[count] = (__sigactionset_t){
            .__sa_signals = acts[i].signals,
            .__sa_handler = acts[i].handler,
        };
        sigemptyset(&sa[count].__sa_mask);
        count++;
        if (count == ARRAY_LEN(sa)) {
            size_t zero = 0;
            (void)__sigactionset(count, sa, &zero, nullptr,
                                 (int)__SSET_IGINVALID);
            count = 0;
        }
    }
    if (count) {
        size_t zero = 0;
        (void)__sigactionset(count, sa, &zero, nullptr, (int)__SSET_IGINVALID);
    }
}

/**
 * @brief Fill `buf` with `len` random bytes via `getrandom()` (`BPX4GRD`).
 *
 * Zero file descriptors and non-blocking on z/OS UNIX (~1.0 us for 8 bytes vs
 * ~10.6 us opening `/dev/urandom`).
 */
bool sys_random_bytes(void *buf, size_t len) {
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
}

/**
 * @brief Wait for a child process, using `wait4()` (`BPX4WTE`) when `ru` is
 *        requested and `waitpid()` otherwise.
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
 *
 * Empirically verified on z/OS 3.1 (`cbt`): `BPX4WTE` (`wait4()`) quantizes
 * per-child CPU to 10 ms ticks and omits waited-for grandchildren's CPU,
 * whereas `getrusage(RUSAGE_CHILDREN)` keeps microsecond precision and
 * includes grandchildren.
 */
UNITY_STATIC bool sys_wait_rusage_exact(void) {
    return false;
}

/**
 * @brief Get and/or set resource limits for `pid` (0 = calling process)
 *        via `prlimit()` (`BPX4PRL`).
 */
UNITY_STATIC int sys_prlimit(pid_t pid, int resource,
                             const struct rlimit *new_lim,
                             struct rlimit *old_lim) {
    return prlimit(pid, resource, new_lim, old_lim);
}

/* ---- privileges ------------------------------------------------------- */

UNITY_STATIC bool sys_setid(void) {
    static int setid = -1;
    if (setid < 0) {
        setid = 0;
        if (getuid() != geteuid() || getgid() != getegid())
            setid = 1;
    }
    return setid == 1;
}

/** @brief No-op on z/OS (Linux file capabilities do not exist). */
UNITY_STATIC bool sys_drop_caps(void) {
    return true;
}

/**
 * @brief Platform start-up.
 * @return Mask of descriptors 0..9 that are open at startup.
 */
unsigned sys_init(void) {
    unsigned mask = 0;
    /*
     * LE prints "CEE5208S The signal SIGxxx was received." on stderr when a
     * process dies of a signal with the default action -- noise in a script's
     * output, and /bin/sh does not do it.  IBM's zoslib sets this too.  The
     * runtime reads it lazily, so this covers this shell and the children it
     * forks; "0": a value the user set wins.
     */
    (void)setenv("_EDC_SIG_DFLT", "1", 0);
    /*
     * zash is an ASCII build and converts to and from tagged files and
     * pipes itself; it must not depend on the user having set
     * _BPXK_AUTOCVT.
     */
    if (__ae_autoconvert_state(_CVTSTATE_QUERY) == _CVTSTATE_OFF)
        __ae_autoconvert_state(_CVTSTATE_ON);
    opt.pipetag = true;
    /*
     * An untagged standard output or error that is not a terminal is
     * EBCDIC text by z/OS convention (and the EBCDIC tools the shell
     * runs will write EBCDIC into it).  Convert to it, and tag it if
     * nothing has been written yet, so that LE's AUTOTAG does not tag
     * it ISO8859-1 on the shell's first write and mislabel what the
     * tools write after.  One whose tag is waiting for its first writer was
     * set up by the shell that started this one, and is left to it.
     */
    for (int fd = 1; fd <= 2; fd++) {
        struct stat st;
        if (isatty(fd) || fstat(fd, &st) < 0 || st.st_tag.ft_ccsid != 0 ||
            tag_pending(&st))
            continue;
        if (!S_ISREG(st.st_mode) && !S_ISFIFO(st.st_mode))
            continue;
        if (S_ISFIFO(st.st_mode) || st.st_size == 0)
            tag_text(fd, CCSID_EBCDIC);
        cvt_on(fd, 0, CCSID_EBCDIC);
    }
    for (int i = 0; i < SYS_NFD; i++) {
        if (fcntl(i, F_GETFD) != -1)
            mask |= 1u << i;
    }
    return mask;
}

/* ---- stack size ------------------------------------------------------ */

/**
 * @brief IBM's default STACK64 maximum: the 64-bit stack's ceiling unless
 *        the installation or `_CEE_RUNOPTS` says otherwise.
 */
static constexpr size_t ZOS_STACK64_DEFAULT = (size_t)128 << 20;

/**
 * @brief Parse an LE size: digits with an optional K, M or G.
 * @return The size in bytes, or 0 if `p` does not hold one.
 */
static size_t le_size(const char *p, const char *end) {
    size_t n = 0;
    const char *q = p;
    for (; q < end && *q >= '0' && *q <= '9'; q++) {
        if (n > SIZE_MAX / 10 - 10)
            return 0;
        n = n * 10 + (size_t)(*q - '0');
    }
    if (q == p)
        return 0;
    int shift = 0;
    if (q < end) {
        switch (toupper((unsigned char)*q)) {
        case 'K':
            shift = 10;
            break;
        case 'M':
            shift = 20;
            break;
        case 'G':
            shift = 30;
            break;
        default:
            return 0;
        }
        q++;
    }
    if (q != end || n > SIZE_MAX >> shift)
        return 0;
    return n << shift;
}

/**
 * @brief The STACK64 maximum that `_CEE_RUNOPTS` sets, if it sets one.
 *
 * `STACK64(init,incr,max)`: the last one given wins, as in LE, and an
 * empty or unreadable maximum leaves the default.  `THREADSTACK64` is
 * another option and is not mistaken for it.
 *
 * @return The maximum in bytes, or 0 if the variable does not set one.
 */
static size_t runopts_stack64(void) {
    static const char name[] = "STACK64(";
    const char *ro = getenv("_CEE_RUNOPTS");
    size_t found = 0;
    for (const char *p = ro; p && *p; p++) {
        if (p != ro && (isalnum((unsigned char)p[-1]) || p[-1] == '_'))
            continue;
        size_t i = 0;
        while (name[i] && toupper((unsigned char)p[i]) == name[i])
            i++;
        if (name[i])
            continue;
        const char *arg = p + i;
        const char *close = strchr(arg, ')');
        if (!close)
            break;
        const char *c1 = memchr(arg, ',', (size_t)(close - arg));
        const char *c2 =
            c1 ? memchr(c1 + 1, ',', (size_t)(close - c1 - 1)) : nullptr;
        if (c2) {
            size_t max = le_size(c2 + 1, close);
            if (max)
                found = max;
        }
        p = close;
    }
    return found;
}

/**
 * @brief How much stack the shell may count on.
 *
 * The 64-bit stack is LE's, above the bar.  RLIMIT_STACK is honoured when
 * it is set; when it is unlimited (the usual case) the bound is what RACF
 * allows above the bar, MEMLIMIT.  Either way the stack cannot grow past
 * LE's STACK64 maximum, IBM's 128M unless `_CEE_RUNOPTS` sets another.
 *
 * @return The size in bytes, or 0 if nothing bounds it.
 */
size_t sys_stack_size(void) {
    size_t size = 0;
    struct rlimit rl;
    if (getrlimit(RLIMIT_STACK, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY &&
        rl.rlim_cur > 0)
        size = (size_t)rl.rlim_cur;
    else if (getrlimit(RLIMIT_MEMLIMIT, &rl) == 0 &&
             rl.rlim_cur != RLIM_INFINITY && rl.rlim_cur > 0)
        size = (size_t)rl.rlim_cur;
    size_t ceiling = runopts_stack64();
    if (!ceiling)
        ceiling = ZOS_STACK64_DEFAULT;
    return size && size < ceiling ? size : ceiling;
}
