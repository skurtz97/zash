/**
 * @file sys_posix.c
 * @brief Platform layer for Linux and other POSIX systems, built on
 * posix_spawn().
 */
#define _GNU_SOURCE /* posix_spawn_file_actions_addtcsetpgrp_np() */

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
#ifdef __linux__
#include <linux/capability.h>
#include <sys/auxv.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#endif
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
 * @brief Describe a signal.
 * @return strsignal()'s text. Valid until the next call.
 */
const char *sys_strsignal(int sig) {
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
        if (rc) {
            errno = rc;
            return -1;
        }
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
        if (!rc)
            rc = add_fd_actions(&fa, rq->fdmap);
        if (rc) {
            posix_spawn_file_actions_destroy(&fa);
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
    rc = posix_spawn(&pid, rq->path, need_fa ? &fa : nullptr,
                     need_attr ? &attr : nullptr, rq->argv, rq->envp);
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
    /* pipe2() is not on every POSIX platform (macOS lacks it), so the ends
     * are made close-on-exec here instead. */
    if (pipe(fd) < 0)
        return -1;
    for (int i = 0; i < 2; i++) {
        if (fd[i] < SYS_NFD) {
            int high = fcntl(fd[i], F_DUPFD_CLOEXEC, SYS_NFD);
            if (high < 0) {
                int perr = errno;
                close(fd[0]);
                close(fd[1]);
                errno = perr;
                return -1;
            }
            close(fd[i]);
            fd[i] = high;
        } else if (fcntl(fd[i], F_SETFD, FD_CLOEXEC) < 0) {
            int perr = errno;
            close(fd[0]);
            close(fd[1]);
            errno = perr;
            return -1;
        }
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

/* ---- file tags: there are none here ----------------------------------- */

tag_mode tag_redir[3];

/**
 * @brief Does this platform have file tags?  Not this one.
 */
bool sys_has_tags(void) {
    return false;
}

/**
 * @brief No file tags here: nothing to do.
 */
void sys_redir_tag(int fd, tag_stream stream, tag_mode mode, bool created) {
    (void)fd;
    (void)stream;
    (void)mode;
    (void)created;
}

/**
 * @brief No file tags here: nothing to do.
 */
void sys_tmp_tag(int fd) {
    (void)fd;
}

/**
 * @brief No conversion here: nothing to do.
 */
void sys_input_cvt(int fd) {
    (void)fd;
}

/**
 * @brief Query a file tag. Unsupported here.
 * @return -1 with errno ENOSYS.
 */
int sys_tag_get(const char *path, sys_tag *tag) {
    (void)path;
    (void)tag;
    errno = ENOSYS;
    return -1;
}

int sys_tag_get_fd(int fd, sys_tag *tag) {
    (void)fd;
    (void)tag;
    errno = ENOSYS;
    return -1;
}

/**
 * @brief Set a file tag. Unsupported here.
 * @return -1 with errno ENOSYS.
 */
int sys_tag_set(const char *path, const char *codeset, int text) {
    (void)path;
    (void)codeset;
    (void)text;
    errno = ENOSYS;
    return -1;
}

/* ---- MVS services: stand-ins ------------------------------------------ */

/**
 * @brief System facts. None of the z/OS ones exist here.
 * @return nullptr: the ZOS_* variables are not defined on this platform.
 */
const char *sys_info(sys_info_kind kind) {
    (void)kind;
    return nullptr;
}

/*
 * There is no catalog here.  So that data set completion runs end to end
 * on Linux (and under the sanitizers), the file named by
 * `ZASH_TEST_CATALOG` stands in for one: one entry per line,
 *
 *     SYS1.MACLIB            a data set (type A)
 *     SYS1.MACLIB(GETMAIN)   a member of it
 *     X SYS1                 an entry of another type (here an alias)
 *     DD:SYSIN               an allocated DD name
 *
 * The stand-ins do not hand the names over directly.  They build the
 * bytes IGGCSI00, a PDS directory and the TIOT would hold, in EBCDIC,
 * with small work areas that force the resume protocol and blocks
 * that split across directory entries, and decode them with the same
 * mvsfmt.c code the z/OS build uses.
 */

/** @brief One line of the test catalog, split up. */
typedef struct test_entry {
    char type;     /**< CSI type letter, or 'M' member, 'D' DD name */
    char name[64]; /**< data set name (for a member: its data set) */
    char member[9];
} test_entry;

/**
 * @brief Read the next entry of the test catalog.
 * @return false at end of file.
 */
static bool test_next(FILE *f, test_entry *e) {
    char line[128];
    while (fgets(line, sizeof line, f)) {
        char *nl = strchr(line, '\n');
        if (nl)
            *nl = '\0';
        const char *p = line;
        e->type = 'A';
        e->member[0] = '\0';
        if (!strncmp(p, "DD:", 3)) {
            e->type = 'D';
            p += 3;
        } else if (p[0] && p[1] == ' ') {
            e->type = p[0];
            p += 2;
        }
        size_t len = strlen(p);
        if (!len || len >= sizeof e->name)
            continue;
        memcpy(e->name, p, len + 1);
        char *paren = strchr(e->name, '(');
        if (paren && e->type == 'A') {
            *paren = '\0';
            char *close = strchr(paren + 1, ')');
            if (close)
                *close = '\0';
            snprintf(e->member, sizeof e->member, "%.8s", paren + 1);
            e->type = 'M';
        }
        return true;
    }
    return false;
}

/**
 * @brief Does a data set name match a CSI filter key?
 *
 * `%` is one character, `*` any run within a qualifier, `**` any run of
 * qualifiers. A trailing `.**` also matches no qualifier at all.
 */
static bool filter_match(const char *f, const char *s) {
    for (; *f; f++) {
        if (*f == '*') {
            bool deep = f[1] == '*';
            const char *rest = f + (deep ? 2 : 1);
            for (;; s++) {
                if (filter_match(rest, s))
                    return true;
                if (!*s || (!deep && *s == '.'))
                    return false;
            }
        }
        if (*f == '.' && f[1] == '*' && f[2] == '*' && !f[3] && !*s)
            return true; /* "A.**" matches "A" */
        if (!*s || (*f != '%' && *f != *s) || (*f == '%' && *s == '.'))
            return false;
        s++;
    }
    return !*s;
}

/** @brief Store a big-endian halfword. */
static void put16(unsigned char *p, size_t v) {
    p[0] = (unsigned char)(v >> 8);
    p[1] = (unsigned char)v;
}

/** @brief Store a big-endian fullword. */
static void put32(unsigned char *p, size_t v) {
    put16(p, v >> 16);
    put16(p + 2, v & 0xffff);
}

/** @brief Store a name, blank-padded, in EBCDIC. */
static void put_name(unsigned char *p, const char *name, size_t n) {
    size_t len = strlen(name);
    if (len > n)
        len = n;
    memset(p, ' ', n);
    memcpy(p, name, len); // NOLINT(bugprone-not-null-terminated-result):
                          // fixed-width MVS field
    mvs_to_ebcdic((char *)p, n);
}

/**
 * @brief Behave like IGGCSI00 over the test catalog.
 *
 * Fills the work area with a catalog entry and as many matching entries
 * as fit, each with a VOLSER field. If any are left, sets CSIRESUM to
 * 'Y' and CSIRESNM to the last name returned, and continues after that
 * name on the next call, as the real interface does.
 */
static int stub_iggcsi00(csi_area *a, void *ctx) {
    FILE *f = ctx;
    char filter[45];
    char resume[45];
    mvs_name(a->field, 44, filter);
    bool resuming = a->field[149] == mvs_a2e['Y'];
    mvs_name(a->field + 88, 44, resume);
    if (fseek(f, 0, SEEK_SET) != 0)
        return 12; /* as the CSI does for an I/O error */
    size_t off = 14;
    unsigned char *w = a->work;
    uint32_t len = a->worklen;
    w[off] = 0; /* catalog entry: flags 0, type '0' */
    w[off + 1] = mvs_a2e['0'];
    put_name(w + off + 2, "CATALOG.TEST.MASTER", 44);
    memset(w + off + 46, 0, 4);
    off += 50;
    a->field[149] = mvs_a2e[' '];
    unsigned nfields = ((unsigned)a->field[152] << 8) | a->field[153];
    size_t ent_extra = nfields ? 12 : 4;
    test_entry e;
    char last[64] = "";
    while (test_next(f, &e)) {
        if (e.type == 'M' || e.type == 'D' || !filter_match(filter, e.name))
            continue;
        if (resuming && strcmp(e.name, resume) <= 0)
            continue;
        if (!strcmp(e.name, last))
            continue;
        if (off + 46 + ent_extra > len) {
            a->field[149] = mvs_a2e['Y'];
            put_name(a->field + 88, last, 44);
            break;
        }
        unsigned char *p = w + off;
        p[0] = 0x80; /* CSIPMENT: a primary entry */
        p[1] = mvs_a2e[(unsigned char)e.type];
        put_name(p + 2, e.name, 44);
        put16(p + 46, ent_extra); /* CSITOTLN */
        put16(p + 48, 0);
        if (nfields) {
            put16(p + 50, 6);
            put_name(p + 52, "TEST01", 6);
        }
        off += 46 + ent_extra;
        snprintf(last, sizeof last, "%s", e.name);
    }
    put32(w + 4, 64);
    put32(w + 8, off);
    put16(w + 12, nfields + 1);
    return 0;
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
    struct __user_cap_data_struct d[_LINUX_CAPABILITY_U32S_3] = {0};
    if (syscall(SYS_capget, &h, d) != 0)
        return true;
    for (int i = 0; i < _LINUX_CAPABILITY_U32S_3; i++) {
        if ((d[i].permitted | d[i].effective) != 0)
            return true;
    }
    return false;
}
#endif

bool sys_setid(void) {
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

bool sys_drop_caps(void) {
#ifdef __linux__
    if (getuid() == 0)
        return true;
    /* Ambient capabilities (Linux 4.3) survive exec: clear them first.
     * An older kernel has none and refuses the request. */
    (void)prctl(PR_CAP_AMBIENT, PR_CAP_AMBIENT_CLEAR_ALL, 0L, 0L, 0L);
    struct __user_cap_header_struct h = {_LINUX_CAPABILITY_VERSION_3, 0};
    struct __user_cap_data_struct d[_LINUX_CAPABILITY_U32S_3] = {0};
    if (syscall(SYS_capset, &h, d) != 0)
        return false;
    return !caps_held();
#else
    return true;
#endif
}

/**
 * @brief A test hook's environment variable, or nullptr.
 *
 * The stand-ins below read a catalog file and write "data sets" in a
 * directory that the environment names.  A set-ID shell must not let
 * whoever runs it choose either, so it does not see them.
 */
static const char *test_env(const char *name) {
    return sys_setid() ? nullptr : getenv(name);
}

/**
 * @brief Open the test catalog.
 * @return The file, or nullptr if there is none.
 */
static FILE *test_catalog(void) {
    const char *path = test_env("ZASH_TEST_CATALOG");
    return path ? fopen(path, "r") : nullptr;
}

/**
 * @brief Is there a catalog to complete data set names from?
 * @return true if a test catalog is named.
 */
bool sys_has_catalog(void) {
    return test_env("ZASH_TEST_CATALOG") != nullptr;
}

/** @brief Work area size for the stand-in: 8 KB (162 entries) to test
 *         multi-page Tab paging and truncation on a 200-entry catalog. */
#define TEST_WORK 8192

/**
 * @brief List cataloged names that match a CSI filter key.
 * @return false if no catalog is available or the search failed.
 */
bool sys_catalog_list(const char *filter, mvs_name_fn *fn, void *arg,
                      bool *truncated) {
    if (truncated)
        *truncated = false;
    FILE *f = test_catalog();
    if (!f)
        return false;
    unsigned char reason[4];
    unsigned char field[CSI_FIELD_LEN];
    unsigned char *work = malloc(TEST_WORK);
    bool ok = false;
    if (work) {
        csi_area a = {reason, field, work, TEST_WORK};
        ok = csi_search(filter, &a, stub_iggcsi00, f, fn, arg, truncated);
        free(work);
    }
    fclose(f);
    return ok;
}

/**
 * @brief List the members of a partitioned data set.
 *
 * Builds directory blocks the way a PDS holds them (members in
 * collating order, user data of varying length so that entries do not
 * line up with block boundaries) and decodes them block by block.
 *
 * @return false if there is no catalog or the directory was malformed.
 */
bool sys_pds_members(const char *dsn, mvs_name_fn *fn, void *arg) {
    FILE *f = test_catalog();
    if (!f)
        return false;
    unsigned char blk[PDS_DIRBLK];
    size_t used = 2;
    bool ok = true;
    bool end = false;
    test_entry e;
    unsigned userdata = 0;
    for (bool more = true; ok && !end;) {
        more = more && test_next(f, &e);
        if (more && (e.type != 'M' || strcmp(e.name, dsn)))
            continue;
        size_t len = more ? 12 + (size_t)(userdata % 32) * 2 : 8;
        if (used + len > PDS_DIRBLK) { /* block full: decode it */
            put16(blk, used);
            ok = pds_parse_block(blk, fn, arg, &end);
            used = 2;
        }
        unsigned char *p = blk + used;
        if (more) {
            put_name(p, e.member, 8);
            memset(p + 8, 0, len - 8);
            p[11] = (unsigned char)(userdata++ % 32);
        } else {
            memset(p, 0xff, 8);
        }
        used += len;
        if (!more) {
            put16(blk, used);
            ok = ok && pds_parse_block(blk, fn, arg, &end);
            break;
        }
    }
    fclose(f);
    return ok;
}

/**
 * @brief List the DD names allocated to this address space.
 *
 * Builds TIOT entries (with a concatenation entry after each, which has
 * a blank name) and decodes them with tiot_parse().
 */
bool sys_dd_names(mvs_name_fn *fn, void *arg) {
    FILE *f = test_catalog();
    if (!f)
        return false;
    unsigned char tiot[4096];
    size_t off = 0;
    test_entry e;
    while (test_next(f, &e) && off + 2 * 20 + 1 < sizeof tiot) {
        if (e.type != 'D')
            continue;
        for (int concat = 0; concat < 2; concat++) {
            unsigned char *p = tiot + off;
            memset(p, 0, 20);
            p[0] = 20;
            put_name(p + 4, concat ? "" : e.name, 8);
            off += 20;
        }
    }
    tiot[off] = 0;
    fclose(f);
    return tiot_parse(tiot, off + 1, fn, arg);
}

/**
 * @brief Dynamic allocation (BPXWDYN). Z/OS only.
 * @return -1: not available on this platform.
 */
int sys_dynalloc(const char *request, char *msg, size_t msglen) {
    (void)request;
    snprintf(msg, msglen, "dynamic allocation needs z/OS");
    return -1;
}

/* ---- MVS data set redirection stand-in (ZASH_TEST_MVSDIR) ------------- */

typedef struct posix_mvs_out {
    int fd;
    bool append;
    char real_path[PATH_MAX];
    char mvs_path[];
} posix_mvs_out;

static bool posix_mvs_map(const char *path, char *out, size_t outsz) {
    const char *dir = test_env("ZASH_TEST_MVSDIR");
    if (!dir || !*dir || !mvs_is_path(path))
        return false;
    size_t len = strlen(path);
    const char *inner;
    size_t ilen;
    if (path[2] == '\'') {
        if (len < 5 || path[len - 1] != '\'')
            return false;
        inner = path + 3;
        ilen = len - 4;
    } else {
        inner = path + 2; /* DD:NAME */
        ilen = len - 2;
    }
    if (!ilen || memchr(inner, '/', ilen) || strstr(inner, ".."))
        return false;
    int n = snprintf(out, outsz, "%s/%.*s", dir, (int)ilen, inner);
    return n > 0 && (size_t)n < outsz;
}

bool sys_is_mvs_path(const char *path) {
    return test_env("ZASH_TEST_MVSDIR") != nullptr && mvs_is_path(path);
}

/** @brief sys_mvs_stat(): is the name the callback sees the one wanted? */
typedef struct mvs_find {
    const char *want;
    bool found;
    char type;
} mvs_find;

static void mvs_find_name(const char *name, char type, void *arg) {
    mvs_find *f = arg;
    if (!strcmp(name, f->want)) {
        f->found = true;
        f->type = type;
    }
}

/**
 * @brief What an MVS name is, for `test` and `[[ ]]`: the stand-in.
 *
 * As on z/OS, `-e` on a name without a member asks the catalog
 * (ZASH_TEST_CATALOG, through csi_search() and the stub IGGCSI00) or the
 * DD list (its `D` entries, through tiot_parse()).  A data set also
 * exists if redirection has written it under ZASH_TEST_MVSDIR, where a
 * directory stands for a PDS, `DSN(MEM)` for a member and any other file
 * for a sequential data set.  Catalog-only VSAM ('C'/'G'/'R') and GDG
 * base ('B') entries classify as MVSK_VSAM / MVSK_GDG, matching z/OS.
 */
mvs_kind sys_mvs_stat(const char *path, bool want_kind) {
    mvs_parts mp;
    if (!mvs_split(path, &mp))
        return MVSK_NONE;
    if (mp.dd && !mp.member[0]) {
        mvs_find f = {.want = mp.name};
        return sys_dd_names(mvs_find_name, &f) && f.found ? MVSK_EXISTS
                                                          : MVSK_NONE;
    }
    if (!want_kind && !mp.member[0]) {
        mvs_find f = {.want = mp.name};
        bool trunc;
        if (sys_catalog_list(mp.name, mvs_find_name, &f, &trunc) && f.found)
            return MVSK_EXISTS;
    }
    char real[PATH_MAX];
    struct stat st;
    if (!posix_mvs_map(path, real, sizeof real) || stat(real, &st) != 0) {
        if (want_kind && !mp.dd && !mp.member[0]) {
            mvs_find f = {.want = mp.name};
            bool trunc;
            if (sys_catalog_list(mp.name, mvs_find_name, &f, &trunc) &&
                f.found) {
                if (f.type == 'C' || f.type == 'G' || f.type == 'R')
                    return MVSK_VSAM;
                if (f.type == 'B')
                    return MVSK_GDG;
            }
        }
        return MVSK_NONE;
    }
    if (!want_kind)
        return MVSK_EXISTS;
    if (S_ISDIR(st.st_mode))
        return mp.member[0] ? MVSK_NONE : MVSK_PDS;
    return mp.member[0] ? MVSK_MEMBER : MVSK_SEQ;
}

int sys_dd_info(const char *ddname, char *out, size_t outsz) {
    (void)ddname;
    (void)out;
    (void)outsz;
    return -1;
}

bool sys_mvs_access(const char *path, char op) {
    mvs_parts mp;
    if (!mvs_split(path, &mp))
        return false;
    char real[PATH_MAX];
    struct stat st;
    if (!posix_mvs_map(path, real, sizeof real) || stat(real, &st) != 0)
        return false;
    if (op == 's')
        return S_ISDIR(st.st_mode) || st.st_size > 0;
    if (op == 'r')
        return access(real, R_OK) == 0;
    if (op == 'w')
        return access(real, W_OK) == 0;
    return false;
}

static int posix_mvs_tmp(const char *tmpdir) {
    char tmpl[PATH_MAX];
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
    int copy = sys_dupfd(fd, SYS_NFD);
    int errnum = errno;
    close(fd);
    errno = errnum;
    return copy;
}

int sys_mvs_open_in(const char *path, const char *tmpdir) {
    char real[PATH_MAX];
    if (!posix_mvs_map(path, real, sizeof real)) {
        errno = EINVAL;
        return -1;
    }
    FILE *f = fopen(real, "rb");
    if (!f)
        return -1;
    int fd = posix_mvs_tmp(tmpdir);
    if (fd < 0) {
        int errnum = errno;
        fclose(f);
        errno = errnum;
        return -1;
    }
    char buf[4096];
    bool ok = true;
    while (ok && !feof(f)) {
        size_t n = fread(buf, 1, sizeof buf, f);
        if (ferror(f)) {
            ok = false;
            errno = EIO;
            break;
        }
        size_t off = 0;
        while (off < n) {
            ssize_t w = write(fd, buf + off, n - off);
            if (w < 0) {
                if (errno == EINTR)
                    continue;
                ok = false;
                break;
            }
            off += (size_t)w;
        }
    }
    int errnum = errno;
    fclose(f);
    if (!ok || lseek(fd, 0, SEEK_SET) < 0) {
        close(fd);
        errno = errnum ? errnum : EIO;
        return -1;
    }
    return fd;
}

int sys_mvs_open_out(const char *path, bool append, bool noclobber,
                     const char *tmpdir, void **out) {
    *out = nullptr;
    char real[PATH_MAX];
    if (!posix_mvs_map(path, real, sizeof real)) {
        errno = EINVAL;
        return -1;
    }
    if (noclobber) {
        FILE *probe = fopen(real, "rb");
        if (probe) {
            fclose(probe);
            errno = EEXIST;
            return -1;
        }
    }
    int tfd = posix_mvs_tmp(tmpdir);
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
    posix_mvs_out *h = malloc(sizeof *h + plen + 1);
    if (!h) {
        close(wfd);
        close(tfd);
        errno = ENOMEM;
        return -1;
    }
    h->fd = tfd;
    h->append = append;
    snprintf(h->real_path, sizeof h->real_path, "%s", real);
    memcpy(h->mvs_path, path, plen + 1);
    *out = h;
    return wfd;
}

int sys_mvs_out_fd(const void *out) {
    return out ? ((const posix_mvs_out *)out)->fd : -1;
}

bool sys_mvs_close_out(void *out, bool commit) {
    if (!out)
        return true;
    posix_mvs_out *h = out;
    bool ok = true;
    if (commit) {
        if (lseek(h->fd, 0, SEEK_SET) < 0) {
            sh_warn("cannot write %s: %s", h->mvs_path, strerror(errno));
            ok = false;
        } else {
            FILE *f = fopen(h->real_path, h->append ? "ab" : "wb");
            if (!f) {
                sh_warn("cannot create %s: %s", h->mvs_path, strerror(errno));
                ok = false;
            } else {
                char buf[4096];
                for (;;) {
                    ssize_t r = read(h->fd, buf, sizeof buf);
                    if (r < 0) {
                        if (errno == EINTR)
                            continue;
                        sh_warn("cannot write %s: %s", h->mvs_path,
                                strerror(errno));
                        ok = false;
                        break;
                    }
                    if (r == 0)
                        break;
                    if (fwrite(buf, 1, (size_t)r, f) != (size_t)r) {
                        sh_warn("cannot write %s: %s", h->mvs_path,
                                strerror(errno ? errno : EIO));
                        ok = false;
                        break;
                    }
                }
                if (fclose(f) != 0 && ok) {
                    sh_warn("cannot write %s: %s", h->mvs_path,
                            strerror(errno ? errno : EIO));
                    ok = false;
                }
            }
        }
    }
    close(h->fd);
    free(h);
    return ok;
}

int sys_vsam(vsam_op op, const char *path, const char *key, vsam_emit_fn *emit,
             void *ctx, size_t *count_out, char *err, size_t errsz) {
    (void)op;
    (void)path;
    (void)key;
    (void)emit;
    (void)ctx;
    if (count_out)
        *count_out = 0;
    snprintf(err, errsz, "vsam is only supported on z/OS");
    return -1;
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
