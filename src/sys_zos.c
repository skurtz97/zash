/**
 * @file sys_zos.c
 * @brief Platform layer for z/OS UNIX, built on spawn().
 *
 * spawn() is the reason this shell exists: unlike fork() it does not copy
 * the address space, and with `_BPX_SHAREAS=YES` in the child's
 * environment the child runs in the shell's own address space.  The fd
 * map the rest of the shell builds is exactly spawn()'s fd_map argument.
 *
 * This file is compiled and run on z/OS: `make zos-ascii` (the default on
 * z/OS) builds it there, and the tests under `tests/zos` exercise it on
 * the machine.
 */
#include <_Ccsid.h>
#include <_Nascii.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <spawn.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ps.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>

#include "charset.h"
#include "sys.h"
#include "zvec.h"

/* IGGCSI00 and BPXWDY2 are AMODE 31 OS-linkage modules.  Under -m64 they are
 * LOADed and invoked through the AMODE 64 -> 31 thunk ZASHOS31 (src/zos_os31.S)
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
const char *sys_strsignal(int sig) {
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
    for (size_t i = 0; i < sizeof table / sizeof table[0]; i++) {
        if (table[i].sig == sig)
            return table[i].text;
    }
    static char other[sizeof "Signal -2147483648"];
    snprintf(other, sizeof other, "Signal %d", sig);
    return other;
}

/**
 * @brief Create a process running a program, with z/OS spawn().
 * @param rq What to run and how to set it up.
 * @return The child's pid, or -1 with errno set.
 */
pid_t sys_spawn(const spawn_req *rq) {
    int fd_map[SYS_NFD + 16];
    int dups[SYS_NFD];
    int ndups = 0;
    const int map_max = (int)(sizeof fd_map / sizeof fd_map[0]);
    int fd_count = 1; /* 0 would mean "inherit everything" */
    struct inheritance inh = {0};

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
            if (src < 0) {
                int saved;
                saved = errno;
                while (ndups)
                    close(dups[--ndups]);
                errno = saved;
                return -1;
            }
            dups[ndups++] = src;
        }
        fd_map[i] = src;
        fd_count = i + 1;
    }
    if (rq->sigdfl) {
        inh.flags |= SPAWN_SETSIGDEF;
        inh.sigdefault = *rq->sigdfl;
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
    /*
     * In an ASCII-mode build (-fzos-le-char-mode=ascii), the LE runtime
     * converts path, argv and envp and honours _BPX_SHAREAS,
     * _BPX_SPAWN_SCRIPT and STEPLIB from `envp` (verified on z/OS 3.1).
     */
    pid_t pid = spawn(rq->path, fd_count, fd_map, &inh, (const char **)rq->argv,
                      (const char **)rq->envp);
    int saved;
    saved = errno;
    while (ndups)
        close(dups[--ndups]);
    errno = saved;
    return pid;
}

/**
 * @brief Can sys_spawn() hand the terminal to the child's process group?
 */
bool sys_spawn_gives_tty(void) {
    return true;
}

/* ---- helpers ---------------------------------------------------------- */

/** @brief CCSID of this program's own text: 819 if built ASCII, else 1047. */
static constexpr int PROGRAM_CCSID = 819;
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
 * @brief Does this platform have file tags?  Yes.
 */
bool sys_has_tags(void) {
    return true;
}

/**
 * @brief Set a deferred tag: the CCSID is filled in by the system from
 *        the program that does the first write.
 * @param fd   An untagged file or pipe.
 * @param text Whether to set the text flag.
 */
static void tag_deferred(int fd, bool text) {
    struct file_tag t;
    memset(&t, 0, sizeof t);
    t.ft_ccsid = 0;
    t.ft_txtflag = text;
    t.ft_deferred = 1;
    fcntl(fd, F_SETTAG, &t);
}

/**
 * @brief Tag a descriptor with a definite CCSID, as text.
 */
static void tag_text(int fd, int ccsid) {
    struct file_tag t;
    memset(&t, 0, sizeof t);
    t.ft_ccsid = (unsigned short)ccsid;
    t.ft_txtflag = 1;
    fcntl(fd, F_SETTAG, &t);
}

/**
 * @brief Convert this process's I/O on `fd` between its own CCSID and
 *        IBM-1047.
 *
 * Automatic conversion for a descriptor is decided when it is opened, from
 * the tag then in force.  A pipe, a here-document file the shell tags
 * after creating it, and a standard stream inherited untagged all miss
 * that, so an ASCII zash would write ASCII bytes where EBCDIC readers
 * (and EBCDIC writers on the same file) expect IBM-1047.  The first z/OS
 * run of the suite showed exactly that: `echo x | wc -l` counted 0 lines.
 *
 * pccsid 0 means "the CCSID of the program doing the I/O", so the setting
 * is harmless if it is shared with a child through the open file: an
 * EBCDIC child converts 1047 to 1047 (verified on z/OS 3.1).
 */
static void cvt_1047(int fd) {
    struct f_cnvrt cv;
    memset(&cv, 0, sizeof cv);
    cv.cvtcmd = SETCVTON;
    cv.pccsid = 0;
    cv.fccsid = 1047;
    fcntl(fd, F_CONTROL_CVT, &cv);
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
 *   untagged file.
 * - **Input, BIN:** conversion is switched off for the descriptor.
 * - **Output or error, TXT or BIN:** an untagged, empty target gets a
 *   deferred tag: text flag on or off, CCSID that of the program that
 *   first writes to it.  A file that is already tagged is left alone.
 *
 * With the variable unset an EBCDIC build does nothing, exactly like
 * `/bin/sh`.  An ASCII build tags new output as deferred text, because
 * otherwise everything an ASCII shell or tool writes through `>` would
 * be untagged ISO8859-1 that EBCDIC tools misread.  (An EBCDIC tool
 * writing through the same redirection tags the file IBM-1047: the tag
 * follows the writer.)
 *
 * The settings live on the open file, so they hold for a spawned child
 * as well as for a builtin (verified on z/OS 3.1 with `_BPXK_AUTOCVT=OFF`
 * writers and EBCDIC children).
 *
 * @param fd      The descriptor just opened.
 * @param stream  Which standard stream it will become.
 * @param mode    Value of that stream's `_TAG_REDIR_*` variable.
 * @param created The redirection creates or truncates (`>`, `>|`, `>>`).
 */
void sys_redir_tag(int fd, tag_stream stream, tag_mode mode, bool created) {
    struct stat st;
    if (stream == TAG_IN) {
        if (mode == TAG_UNSET || fstat(fd, &st) < 0)
            return;
        struct f_cnvrt cv;
        memset(&cv, 0, sizeof cv);
        if (mode == TAG_BIN) {
            cv.cvtcmd = SETCVTOFF;
        } else {
            if (st.st_tag.ft_ccsid == 0 || st.st_tag.ft_ccsid == CCSID_BINARY)
                return;
            cv.cvtcmd = SETCVTON;
            cv.fccsid = (short)st.st_tag.ft_ccsid;
        }
        fcntl(fd, F_CONTROL_CVT, &cv);
        return;
    }
    if (mode == TAG_UNSET) {
        /*
         * No _TAG_REDIR_* setting: the file holds IBM-1047 text, as under
         * /bin/sh.  A deferred tag would go to whichever program writes
         * first, and a later writer in the other character set (zash and an
         * EBCDIC tool in one `{ ...; } >f`) would then put unconverted
         * bytes into it.  Untagged data already in the file is taken to be
         * EBCDIC too.
         */
        if (fstat(fd, &st) < 0 || st.st_tag.ft_ccsid != 0 ||
            (!S_ISREG(st.st_mode) && !S_ISFIFO(st.st_mode)))
            return;
        if (S_ISFIFO(st.st_mode) || st.st_size == 0)
            tag_text(fd, 1047);
        cvt_1047(fd);
        return;
    }
    if (!created || fstat(fd, &st) < 0 || st.st_tag.ft_ccsid != 0)
        return;
    if (S_ISREG(st.st_mode) ? st.st_size != 0 : !S_ISFIFO(st.st_mode))
        return; /* existing untagged data, or a device: leave it alone */
    tag_deferred(fd, mode == TAG_TXT);
}

/**
 * @brief Tag a pipe the shell has just created.
 *
 * - `_TAG_REDIR_OUT` set: the pipe gets a deferred tag in that mode, so
 *   the output of each command writing to a pipeline is tagged with the
 *   writer's CCSID (documented `/bin/sh` behaviour).
 * - Otherwise, in an ASCII build with `set -o pipetag` (the default
 *   there): the pipe is tagged IBM-1047 text.  ASCII programs, zash
 *   included, then have their writes converted to EBCDIC and their reads
 *   converted back, and EBCDIC programs see EBCDIC.  Without this an
 *   EBCDIC reader would get the ASCII bytes of an ASCII writer.
 *   `set +o pipetag` turns it off, for pipelines that carry binary data
 *   from an EBCDIC program to an ASCII one.
 * - EBCDIC build, variable unset: nothing, as `/bin/sh`.
 *
 * @param fd Both ends of the pipe.
 */
static void pipe_tag(int fd[2]) {
    if (tag_redir[TAG_OUT] != TAG_UNSET)
        tag_deferred(fd[1], tag_redir[TAG_OUT] == TAG_TXT);
    else if (opt.pipetag) {
        tag_text(fd[1], 1047);
        cvt_1047(fd[0]); /* $( ) and `read` get EBCDIC writers' text */
        cvt_1047(fd[1]); /* builtins write ASCII */
    }
}

/**
 * @brief Tag a temporary file that will carry a here-document.
 *
 * The file is tagged IBM-1047 text, and the shell's own writes and reads
 * are converted, so the text is EBCDIC on disk and any reader gets its
 * own character set.
 */
void sys_tmp_tag(int fd) {
    tag_text(fd, 1047);
    cvt_1047(fd);
}

/**
 * @brief Guess the character set of untagged text from its first block.
 *
 * A newline is 0x15 in EBCDIC and 0x0A in ASCII, and neither code is
 * common in the other character set's text.
 *
 * @return 1047, 819, or 0 if there is no telling.
 */
static int sniff_ccsid(int fd) {
    unsigned char buf[512];
    ssize_t n = pread(fd, buf, sizeof buf, 0);
    if (n <= 0)
        return 0;
    bool nl_e = false;
    bool nl_a = false;
    zvec_has_pair(buf, (size_t)n, 0x15, 0x0a, &nl_e, &nl_a);
    if (nl_e && !nl_a)
        return 1047;
    if (nl_a && !nl_e)
        return 819;
    return 0;
}

/**
 * @brief Make a script (or `.` file, profile, `ENV` file) readable
 *        whatever character set it is in.
 *
 * - Tagged as text in a CCSID other than the program's: conversion is
 *   switched on for the descriptor.
 * - Untagged regular file: the first block is examined. If it is plainly
 *   in the other character set (an IBM-1047 script under an ASCII build,
 *   or an ISO8859-1 script under an EBCDIC build) it is converted.
 * - Otherwise the bytes are read as they are.
 *
 * One fstat() per script, plus one pread() for an untagged one.  Both
 * conversions are single-byte, so file offsets are unchanged and the
 * shell's lseek() on a shared stdin stays correct (verified on z/OS 3.1).
 */
void sys_input_cvt(int fd) {
    struct stat st;
    if (fstat(fd, &st) < 0)
        return;
    int ccsid = st.st_tag.ft_ccsid;
    if (ccsid == CCSID_BINARY || (ccsid && !st.st_tag.ft_txtflag))
        return;
    if (!ccsid && S_ISREG(st.st_mode))
        ccsid = sniff_ccsid(fd);
    if (!ccsid || ccsid == PROGRAM_CCSID)
        return;
    struct f_cnvrt cv;
    memset(&cv, 0, sizeof cv);
    cv.cvtcmd = SETCVTON;
    cv.pccsid = PROGRAM_CCSID;
    cv.fccsid = (short)ccsid;
    fcntl(fd, F_CONTROL_CVT, &cv);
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
int sys_tag_get(const char *path, sys_tag *tag) {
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
int sys_tag_get_fd(int fd, sys_tag *tag) {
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
    attrib_t attr;
    struct stat st;
    memset(&attr, 0, sizeof attr);
    attr.att_filetagchg = 1;
    if (stat(path, &st) < 0)
        return -1;
    attr.att_filetag = st.st_tag;
    if (!codeset) {
        attr.att_filetag.ft_ccsid = 0;
        attr.att_filetag.ft_txtflag = 0;
    } else if (!strcmp(codeset, "BINARY")) {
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
                return -1;
            }
        }
        attr.att_filetag.ft_ccsid = (unsigned short)n;
    }
    if (text >= 0 && codeset && strcmp(codeset, "BINARY"))
        attr.att_filetag.ft_txtflag = text != 0;
    return __chattr((char *)path, &attr, sizeof attr);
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
    struct timespec now = {0};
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
const char *sys_info(sys_info_kind kind) {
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
    uint32_t parm[3];                  /**< +0   3-word OS parameter list */
    alignas(4) unsigned char save[72]; /**< +12  72-byte OS save area */
    unsigned char reason[4];           /**< +84  4-byte CSI reason area */
    uint64_t regs[16];                 /**< +88  caller's R14..R13 */
    uint32_t ep;                       /**< +216 cached EPA from LOAD */
    int32_t rc;                        /**< +220 return code or NOLOAD (16) */
    char name[8];                      /**< +224 module name in IBM-1047 */
} os31_blk;

static_assert(alignof(os31_blk) == 8, "os31_blk: STMG stores doublewords");
static_assert(offsetof(os31_blk, save) == 12, "os31_blk save offset");
static_assert(offsetof(os31_blk, reason) == 84, "os31_blk reason offset");
static_assert(offsetof(os31_blk, regs) == 88, "os31_blk regs offset");
static_assert(offsetof(os31_blk, ep) == 216, "os31_blk ep offset");
static_assert(offsetof(os31_blk, rc) == 220, "os31_blk rc offset");
static_assert(offsetof(os31_blk, name) == 224, "os31_blk name offset");
static_assert(sizeof(os31_blk) == 232, "os31_blk size");

extern int ZASHOS31(os31_blk *blk);
#ifdef __MVS__
#pragma linkage(ZASHOS31, OS)
#endif

/**
 * @brief Parameter and work block passed to ZASHOBT (below 2 GB) for
 *        OBTAIN (SVC 27, CAMLST SEARCH, EADSCB=OK).
 */
typedef struct obt_blk {
    uint32_t camlst[4];                /**< +0   CAMLST SEARCH */
    alignas(4) unsigned char save[72]; /**< +16  72-byte OS save area */
    uint64_t regs[16];                 /**< +88  caller's R14..R13 */
    int32_t rc;                        /**< +216 R15 from SVC 27 */
    char dsn[44];                      /**< +220 blank-padded IBM-1047 DSN */
    char vol[6];                       /**< +264 blank-padded IBM-1047 VOL */
    unsigned char pad[2];              /**< +270 alignment padding */
    alignas(8) unsigned char work[140]; /**< +272 140-byte OBTAIN work area */
} obt_blk;

static_assert(offsetof(obt_blk, save) == 16, "obt_blk save offset");
static_assert(offsetof(obt_blk, regs) == 88, "obt_blk regs offset");
static_assert(offsetof(obt_blk, rc) == 216, "obt_blk rc offset");
static_assert(offsetof(obt_blk, work) == 272, "obt_blk work offset");

extern int ZASHOBT(obt_blk *blk);
#ifdef __MVS__
#pragma linkage(ZASHOBT, OS)
#endif

/** @brief CAMLST SEARCH with EADSCB=OK (verified via HLASM CAMLST macro). */
static constexpr uint32_t CAMLST_SEARCH_EA = 0xC1000800u;

/** @brief VL bit on the last 31-bit address in an OS parameter list. */
static constexpr uint32_t OS_VL_BIT = 0x80000000u;

/* ---- the catalog ------------------------------------------------------- */

/*
 * IGGCSI00 is AMODE 31 and takes a standard OS parameter list of three
 * addresses: reason area, selection criteria, work area, with the VL bit
 * on the last.  Under -m64, fetch() cannot load AMODE 31 MVS modules, so
 * ZASHOS31 (src/zos_os31.s) switches to AMODE 31, LOADs IGGCSI00 once,
 * invokes it, and returns to AMODE 64.  The entry point is cached in
 * csi_ep so no 31-bit storage is held between searches.
 */

/** @brief Size of the CSI return work area.
 *
 * With CSINUMEN = 0 (name-only search), each returned entry is 50 bytes,
 * so a single 8 KB work area holds up to 162 data set names in one CAS
 * call -- well below 32 KB/64 KB, with no resume loops and no large GETMAIN.
 */
constexpr unsigned CSI_WORK = 8192; /**< work area for one IGGCSI00 search */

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

static void os31_trap(int sig) {
    (void)sig;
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
    enum { NSIG_OS31 = sizeof sigs / sizeof sigs[0] };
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
bool sys_has_catalog(void) {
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

bool sys_catalog_list(const char *filter, mvs_name_fn *fn, void *arg,
                      bool *truncated) {
    if (truncated)
        *truncated = false;
    if (csi_dead || csi_in_flight)
        return false;
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) == 0) {
        if (csi_has_called) {
            long ms = (long)(now.tv_sec - csi_last_ts.tv_sec) * 1000L +
                      (now.tv_nsec - csi_last_ts.tv_nsec) / 1000000L;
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
    memset(&r->blk, 0, sizeof r->blk);
    memcpy(r->blk.name, iggcsi00_name, 8);
    csi_area a = {r->blk.reason, r->field, r->work, CSI_WORK};
    csi_call_ctx cx = {.req = r, .abended = false};
    csi_in_flight = true;
    bool ok = csi_search(filter, &a, csi_call, &cx, fn, arg, truncated);
    csi_in_flight = false;
    bool no_ep = r->blk.ep == 0;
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
bool sys_pds_members(const char *dsn, mvs_name_fn *fn, void *arg) {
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
bool sys_dd_names(mvs_name_fn *fn, void *arg) {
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
int sys_dynalloc(const char *request, char *msg, size_t msglen) {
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
    memset(b, 0, sizeof *b);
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

/* ---- MVS data set and DD redirection ---------------------------------- */

/** @brief State for a staged MVS output redirection, committed on close. */
typedef struct mvs_out_handle {
    int fd;      /**< seekable fd to the unlinked staging file */
    bool append; /**< true for >>, false for > / >| */
    char path[]; /**< MVS path ("//'DSN'" or "//DD:NAME") */
} mvs_out_handle;

static bool write_all_fd(int fd, const char *buf, size_t n) {
    while (n) {
        ssize_t w = write(fd, buf, n);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        buf += w;
        n -= (size_t)w;
    }
    return true;
}

/** @brief Create an unlinked, tagged staging file above descriptor 9. */
static int mvs_tmp_fd(const char *tmpdir) {
    char tmpl[1024];
    int n = snprintf(tmpl, sizeof tmpl, "%s/zashmvsXXXXXX",
                     tmpdir && *tmpdir ? tmpdir : "/tmp");
    if (n < 0 || (size_t)n >= sizeof tmpl) {
        errno = ENAMETOOLONG;
        return -1;
    }
    int fd = mkstemp(tmpl);
    if (fd < 0)
        return -1;
    unlink(tmpl);
    sys_tmp_tag(fd);
    int copy = sys_dupfd(fd, SYS_NFD);
    int saved = errno;
    close(fd);
    errno = saved;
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

bool sys_is_mvs_path(const char *path) {
    return mvs_is_path(path);
}

/** @brief sys_mvs_stat(): is the name the callback sees the one wanted? */
typedef struct mvs_find {
    const char *want;
    bool found;
    char type; /**< CSI entry type ('A', 'B', 'C', 'G', 'H', 'R', 'X') */
} mvs_find;

static void mvs_find_name(const char *name, char type, void *arg) {
    mvs_find *f = arg;
    if (!strcmp(name, f->want)) {
        f->found = true;
        f->type = type;
    }
}

/** @brief Classify a CSI entry type when fopen() cannot open it directly. */
static mvs_kind mvs_kind_from_csi(char type) {
    switch (type) {
    case 'C':
    case 'G':
    case 'R':
        return MVSK_VSAM;
    case 'B':
        return MVSK_GDG;
    default:
        return MVSK_NONE;
    }
}

/**
 * @brief Look up a single cataloged DSN's CSI entry type and first VOLSER
 *        without opening or recalling the data set.
 */
static bool csi_lookup_volser(const char *dsn, char *type_out,
                              char vol_out[7]) {
    *type_out = 0;
    vol_out[0] = '\0';
    if (csi_dead || csi_in_flight || !csi_filter_ok(dsn))
        return false;
    static constexpr unsigned char iggcsi00_name[8] = {
        0xC9, 0xC7, 0xC7, 0xC3, 0xE2, 0xC9, 0xF0, 0xF0, /* "IGGCSI00" */
    };
    csi_req *r = __malloc31(sizeof *r);
    if (!r)
        return false;
    memset(&r->blk, 0, sizeof r->blk);
    memcpy(r->blk.name, iggcsi00_name, 8);
    csi_build_volser(r->field, dsn);
    memset(r->blk.reason, 0, 4);
    /* Store CSIUSRLN (big-endian) and zero CSIUSDLN. */
    r->work[0] = (unsigned char)(CSI_WORK >> 24);
    r->work[1] = (unsigned char)(CSI_WORK >> 16);
    r->work[2] = (unsigned char)(CSI_WORK >> 8);
    r->work[3] = (unsigned char)CSI_WORK;
    memset(r->work + 8, 0, 4);
    csi_area a = {r->blk.reason, r->field, r->work, CSI_WORK};
    csi_call_ctx cx = {.req = r, .abended = false};
    csi_in_flight = true;
    int rc = csi_call(&a, &cx);
    csi_in_flight = false;
    bool found = false;
    if (!cx.abended && r->blk.ep != 0 && rc <= 4)
        found = csi_parse_volser(r->work, CSI_WORK, dsn, type_out, vol_out);
    bool no_ep = r->blk.ep == 0;
    free(r);
    if (cx.abended || no_ep) {
        csi_ep = 0;
        csi_dead = true;
        return false;
    }
    return found;
}

/**
 * @brief Classify a non-VSAM DASD data set by reading its Format-1/8 DSCB
 *        with OBTAIN (SVC 27): zero allocation, zero ENQ, zero RACF READ.
 */
static mvs_kind obtain_dsorg(const char *dsn, const char *vol) {
    size_t dlen = strlen(dsn);
    size_t vlen = strlen(vol);
    if (dlen == 0 || dlen > 44 || vlen == 0 || vlen > 6)
        return MVSK_NONE;
    obt_blk *b = __malloc31(sizeof *b);
    if (!b)
        return MVSK_NONE;
    memset(b, 0, sizeof *b);
    memset(b->dsn, 0x40, sizeof b->dsn);
    memcpy(b->dsn, dsn, dlen);
    mvs_to_ebcdic(b->dsn, dlen);
    memset(b->vol, 0x40, sizeof b->vol);
    memcpy(b->vol, vol, vlen);
    mvs_to_ebcdic(b->vol, vlen);
    b->camlst[0] = CAMLST_SEARCH_EA;
    b->camlst[1] = (uint32_t)(uintptr_t)b->dsn;
    b->camlst[2] = (uint32_t)(uintptr_t)b->vol;
    b->camlst[3] = (uint32_t)(uintptr_t)b->work;
    int rc = ZASHOBT(b);
    mvs_kind kind = MVSK_NONE;
    if (rc == 0) {
        /* OBTAIN CAMLST SEARCH returns the 96-byte data portion of Format-1/8
         * DSCB (bytes 44..139).  DS1DSORG (offset 82) is at work[38..39]. */
        unsigned char dsorg0 = b->work[38];
        unsigned char dsorg1 = b->work[39];
        if (dsorg0 & 0x02u) /* DS1DSGPO */
            kind = MVSK_PDS;
        else if (dsorg1 & 0x08u) /* DS1ORGAM / DS1ACBM */
            kind = MVSK_VSAM;
        else if ((dsorg0 & 0x40u) || (dsorg0 & 0xFEu) == 0) /* DS1DSGPS */
            kind = MVSK_SEQ;
        else
            kind = MVSK_EXISTS;
    }
    free(b);
    return kind;
}

/**
 * @brief What an MVS name is, for `test` and `[[ ]]`.
 *
 * Without want_kind, `-e` on a data set or DD named without a member asks
 * the catalog (one exact IGGCSI00 search) or the TIOT: no allocation, no
 * ENQ, no RACF READ, and no HSM recall.  With want_kind on a bare DSN, we
 * query CSI for entry type + VOLSER and use OBTAIN (SVC 27) on the VTOC
 * DSCB so `-f` and `-d` also avoid allocation, ENQ, RACF READ, and HSM
 * recall (migrated `MIGRAT`/`ARCIVE` volumes return MVSK_EXISTS without
 * recalling).  Members, DDs, and non-DASD fall back to `fopen()` + `fldata()`.
 */
mvs_kind sys_mvs_stat(const char *path, bool want_kind) {
    mvs_parts mp;
    if (!mvs_split(path, &mp))
        return MVSK_NONE;
    if (!want_kind && !mp.member[0]) {
        mvs_find f = {.want = mp.name};
        bool ok = mp.dd ? sys_dd_names(mvs_find_name, &f)
                        : csi_run(mp.name, mvs_find_name, &f, nullptr);
        return ok && f.found ? MVSK_EXISTS : MVSK_NONE;
    }
    if (!mp.dd && !mp.member[0]) {
        char type = 0;
        char vol[7];
        if (csi_lookup_volser(mp.name, &type, vol)) {
            mvs_kind ck = mvs_kind_from_csi(type);
            if (ck != MVSK_NONE)
                return ck;
            /* HSM-migrated: never recall just for [ -f ] / [ -d ]. */
            if (!strncmp(vol, "MIGRAT", 6) || !strncmp(vol, "ARCIVE", 6))
                return MVSK_EXISTS;
            if (vol[0]) {
                mvs_kind ok = obtain_dsorg(mp.name, vol);
                if (ok != MVSK_NONE)
                    return ok;
            }
        }
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        /* Empty VSAM clusters, VSAM LDS, and GDG bases cannot be opened "rb". */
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
int sys_dd_info(const char *ddname, char *out, size_t outsz) {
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
bool sys_mvs_access(const char *path, char op) {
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

/** @brief Maximum record buffer for VSAM record-mode I/O (64 KB). */
static constexpr size_t VSAM_REC_MAX = 65536;

/**
 * @brief Stream a record-mode VSAM file into a seekable staging descriptor,
 *        translating each record from IBM-1047 and appending '\n'.
 */
static int mvs_read_records(FILE *f, size_t maxrec, const char *tmpdir) {
    int fd = -1;
    int errnum = 0;
    size_t cap = maxrec && maxrec <= VSAM_REC_MAX ? maxrec : VSAM_REC_MAX;
    char *rec = malloc(cap + 1);
    if (!rec) {
        errnum = ENOMEM;
        goto quit;
    }
    fd = mvs_tmp_fd(tmpdir);
    if (fd < 0) {
        errnum = errno;
        goto quit;
    }
    for (;;) {
        size_t n = fread(rec, 1, cap, f);
        if (n > 0) {
            mvs_from_ebcdic(rec, n);
            if (rec[n - 1] != '\n')
                rec[n++] = '\n';
            if (!write_all_fd(fd, rec, n)) {
                errnum = errno;
                goto fail_fd;
            }
        }
        if (ferror(f)) {
            int e = errno;
            errnum = e ? e : EIO;
            goto fail_fd;
        }
        if (feof(f) || n == 0)
            break;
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
static bool mvs_stream_info(FILE *f, bool *is_vsam, size_t *maxrec) {
    fldata_t fd;
    char fn[FILENAME_MAX];
    if (fldata(f, fn, &fd) == 0) {
        if (is_vsam)
            *is_vsam = fd.__dsorgVSAM != 0;
        if (maxrec)
            *maxrec = (size_t)fd.__maxreclen;
        return !fd.__dsorgHFS;
    }
    if (is_vsam)
        *is_vsam = false;
    if (maxrec)
        *maxrec = 0;
    bool raw = fileno(f) < 0;
    if (raw)
        errno = 0;
    return raw;
}

/**
 * @brief Materialize an MVS data set or DD into a readable POSIX descriptor.
 *
 * Small inputs (<= 512 bytes) go through a pipe with no temp file; larger
 * ones spill to an unlinked, IBM-1047-tagged staging file.  VSAM clusters
 * are read in record mode (`rb,type=record`) so each record becomes one
 * newline-terminated line.  The data set is closed before returning so its
 * SHR ENQ is never held across a command.
 */
int sys_mvs_open_in(const char *path, const char *tmpdir) {
    FILE *f = fopen(path, "r");
    if (!f) {
        /* Fallback for VSAM clusters that only open in record mode. */
        f = fopen(path, "rb,type=record");
        if (!f)
            return -1;
        size_t maxrec = 0;
        (void)mvs_stream_info(f, nullptr, &maxrec);
        return mvs_read_records(f, maxrec, tmpdir);
    }
    bool is_vsam = false;
    size_t maxrec = 0;
    bool raw_ebcdic = mvs_stream_info(f, &is_vsam, &maxrec);
    if (raw_ebcdic && is_vsam) {
        fclose(f);
        f = fopen(path, "rb,type=record");
        if (!f)
            return -1;
        return mvs_read_records(f, maxrec, tmpdir);
    }
    char buf[8192];
    size_t n = fread(buf, 1, sizeof buf, f);
    if (ferror(f)) {
        int e = errno;
        int errnum = e ? e : EIO;
        fclose(f);
        errno = errnum;
        return -1;
    }
    if (raw_ebcdic)
        mvs_from_ebcdic(buf, n);
    if (feof(f) && n <= 512) {
        fclose(f);
        int p[2];
        if (sys_pipe(p) < 0)
            return -1;
        bool ok = write_all_fd(p[1], buf, n);
        int errnum = errno;
        close(p[1]);
        if (ok)
            return p[0];
        close(p[0]);
        errno = errnum;
        return -1;
    }
    int fd = mvs_tmp_fd(tmpdir);
    if (fd < 0) {
        int errnum = errno;
        fclose(f);
        errno = errnum;
        return -1;
    }
    bool ok = write_all_fd(fd, buf, n);
    while (ok && !feof(f)) {
        n = fread(buf, 1, sizeof buf, f);
        if (ferror(f)) {
            ok = false;
            if (!errno)
                errno = EIO;
            break;
        }
        if (n) {
            if (raw_ebcdic)
                mvs_from_ebcdic(buf, n);
            if (!write_all_fd(fd, buf, n))
                ok = false;
        }
    }
    int errnum = errno;
    fclose(f);
    if (!ok || lseek(fd, 0, SEEK_SET) < 0) {
        if (!errnum) {
            int e = errno;
            errnum = e ? e : EIO;
        }
        close(fd);
        errno = errnum;
        return -1;
    }
    return fd;
}

/**
 * @brief Open a staging descriptor for writing to an MVS data set or DD.
 *
 * The command writes to a normal POSIX descriptor; sys_mvs_close_out()
 * streams the staged bytes to `fopen(path, ...)` once the command finishes.
 */
int sys_mvs_open_out(const char *path, bool append, bool noclobber,
                     const char *tmpdir, void **out) {
    *out = nullptr;
    if (!mvs_path_plausible(path)) {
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
    int tfd = mvs_tmp_fd(tmpdir);
    if (tfd < 0)
        return -1;
    int wfd = sys_dupfd(tfd, SYS_NFD);
    if (wfd < 0) {
        int errnum = errno;
        close(tfd);
        errno = errnum;
        return -1;
    }
    size_t plen = strlen(path);
    mvs_out_handle *h = malloc(sizeof *h + plen + 1);
    if (!h) {
        close(wfd);
        close(tfd);
        errno = ENOMEM;
        return -1;
    }
    h->fd = tfd;
    h->append = append;
    memcpy(h->path, path, plen + 1);
    *out = h;
    return wfd;
}

/**
 * @brief Staging descriptor owned by an MVS output handle.
 */
int sys_mvs_out_fd(const void *out) {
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
                mvs_to_ebcdic(line, len);
                if (fwrite(line, 1, len, f) != len) {
                    int e = errno;
                    char detail[64];
                    mvs_amrc_detail(detail, sizeof detail);
                    sh_warn("cannot write %s: %s%s", path,
                            strerror(e ? e : EIO), detail);
                    ok = false;
                    goto quit;
                }
                len = 0;
            }
        }
    }
    if (ok && len > 0) {
        mvs_to_ebcdic(line, len);
        if (fwrite(line, 1, len, f) != len) {
            int e = errno;
            char detail[64];
            mvs_amrc_detail(detail, sizeof detail);
            sh_warn("cannot write %s: %s%s", path, strerror(e ? e : EIO),
                    detail);
            ok = false;
        }
    }
quit:
    free(line);
    return ok;
}

/**
 * @brief Commit (or discard) a staged MVS output redirection.
 */
bool sys_mvs_close_out(void *out, bool commit) {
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
        bool raw_ebcdic = mvs_stream_info(f, nullptr, nullptr);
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
                mvs_to_ebcdic(buf, (size_t)r);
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

/**
 * @brief Keyed lookup, prefix scan, or record count on a VSAM cluster using
 *        native C RTL record I/O (`rb,type=record`) and `flocate()`.
 * @return 0 on match/success, 1 if no matching record was found, -1 on error.
 */
int sys_vsam(vsam_op op, const char *path, const char *key, vsam_emit_fn *emit,
             void *ctx, size_t *count_out, char *err, size_t errsz) {
    int rc = -1;
    FILE *f = nullptr;
    char *rec = nullptr;
    char *kbuf = nullptr;
    if (count_out)
        *count_out = 0;

    f = fopen(path, "rb,type=record");
    if (!f) {
        int e = errno;
        char detail[64];
        mvs_amrc_detail(detail, sizeof detail);
        snprintf(err, errsz, "cannot open %s: %s%s", path,
                 strerror(e ? e : EIO), detail);
        goto quit;
    }
    fldata_t fd;
    char fn[FILENAME_MAX];
    size_t cap = VSAM_REC_MAX;
    if (fldata(f, fn, &fd) == 0) {
        if (!fd.__dsorgVSAM) {
            snprintf(err, errsz, "%s: not a VSAM data set", path);
            goto quit;
        }
        if (fd.__maxreclen > 0 && fd.__maxreclen <= VSAM_REC_MAX)
            cap = (size_t)fd.__maxreclen;
    }
    rec = malloc(cap);
    if (!rec) {
        snprintf(err, errsz, "out of memory");
        goto quit;
    }

    size_t klen = key ? strlen(key) : 0;
    if (klen > 0) {
        kbuf = malloc(klen);
        if (!kbuf) {
            snprintf(err, errsz, "out of memory");
            goto quit;
        }
        memcpy(kbuf, key, klen);
        mvs_to_ebcdic(kbuf, klen);
    }

    if (op == VSAM_GET) {
        if (flocate(f, kbuf, klen, __KEY_EQ) != 0) {
            rc = 1;
            goto quit;
        }
        size_t n = fread(rec, 1, cap, f);
        if (n == 0) {
            rc = 1;
            goto quit;
        }
        mvs_from_ebcdic(rec, n);
        if (emit)
            emit(rec, n, ctx);
        if (count_out)
            *count_out = 1;
        rc = 0;
        goto quit;
    }

    if (op == VSAM_SCAN && klen > 0) {
        if (flocate(f, kbuf, klen, __KEY_GE) != 0) {
            rc = 1;
            goto quit;
        }
    }

    size_t count = 0;
    for (;;) {
        size_t n = fread(rec, 1, cap, f);
        if (n == 0)
            break;
        if (op == VSAM_SCAN) {
            if (klen > 0 && (n < klen || memcmp(rec, kbuf, klen) != 0))
                break;
            mvs_from_ebcdic(rec, n);
            if (emit)
                emit(rec, n, ctx);
        }
        count++;
    }
    if (count_out)
        *count_out = count;
    rc = (op == VSAM_COUNT || count > 0) ? 0 : 1;

quit:
    free(kbuf);
    free(rec);
    if (f)
        fclose(f);
    return rc;
}

/* z/OS 3.1 does not expose O_CLOEXEC or F_DUPFD_CLOEXEC under our feature
 * macros, so the fcntl(FD_CLOEXEC) fallbacks below are the active path. */

/**
 * @brief Mark a descriptor close-on-exec.
 */
static int set_cloexec(int fd) {
    return fcntl(fd, F_SETFD, FD_CLOEXEC);
}

int sys_dupfd(int fd, int min);

/**
 * @brief Create a pipe with both ends above descriptor 9. See sys_posix.c.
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
            int errnum;
            errnum = errno;
            close(fd[0]);
            close(fd[1]);
            errno = errnum;
            return -1;
        }
        close(fd[i]);
        fd[i] = high;
    }
    pipe_tag(fd);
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
    int fd = open(path, flags, mode);
    if (fd >= 0)
        (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    return fd;
#endif
}

/* ---- privileges ------------------------------------------------------- */

bool sys_setid(void) {
    static int setid = -1;
    if (setid < 0) {
        setid = 0;
        if (getuid() != geteuid() || getgid() != getegid())
            setid = 1;
    }
    return setid == 1;
}

bool sys_drop_caps(void) {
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
     * tools write after.
     */
    for (int fd = 1; fd <= 2; fd++) {
        struct stat st;
        if (isatty(fd) || fstat(fd, &st) < 0 || st.st_tag.ft_ccsid != 0)
            continue;
        if (!S_ISREG(st.st_mode) && !S_ISFIFO(st.st_mode))
            continue;
        if (S_ISFIFO(st.st_mode) || st.st_size == 0)
            tag_text(fd, 1047);
        cvt_1047(fd);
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
constexpr size_t zos_stack64_default = (size_t)128 << 20;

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
        ceiling = zos_stack64_default;
    return size && size < ceiling ? size : ceiling;
}
