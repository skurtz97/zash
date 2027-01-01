/**
 * @file mvs_sim.c
 * @brief z/OS services for a Linux test build: no file tags, a catalog read
 *        from a file, and "data sets" kept in a directory.
 *
 * `./build.sh mvs-paths-linux-asan` builds the shell with its z/OS code switched
 * on (ZASH_LINT_MVS) and links this in place of those parts of sys_zos.c,
 * so that code runs under ASan and UBSan before it runs on z/OS.  The shell
 * that is installed on Linux has neither the z/OS code nor this file.
 */
#define _GNU_SOURCE

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../../src/sys.h"

/* ---- file tags and conversion: there are none ------------------------- */

tag_mode tag_redir[3];

void sys_redir_tag(int, const char *, tag_stream, tag_mode, bool) {
}
void sys_fifo_tag(const char *) {
}
void sys_pipe_writer(int, int, const char *) {
}
void sys_tmp_tag(int) {
}
void sys_input_cvt(int) {
}
void sys_dsn_codeset(const char *) {
}
void sys_dsn_stdin(int) {
}

int sys_dsn_ccsid(void) {
    return 0;
}

bool sys_autocvt_on(void) {
    return false;
}

static int no_tags(void) {
    errno = ENOSYS;
    return -1;
}

int sys_tag_get(const char *, sys_tag *) {
    return no_tags();
}

int sys_tag_get_fd(int, sys_tag *) {
    return no_tags();
}

int sys_tag_set(const char *, const char *, int) {
    return no_tags();
}

/* ---- system facts and dynamic allocation ------------------------------ */

const char *sys_info(sys_info_kind kind) {
    if (!getenv("ZASH_TEST_SYSINFO"))
        return nullptr;
    switch (kind) {
    case SI_SYSNAME:
        return "TESTSYS";
    case SI_SYSPLEX:
        return "TESTPLX";
    case SI_SYSCLONE:
        return "T1";
    case SI_LPARNAME:
        return "LPAR1";
    case SI_RELEASE:
        return "03.01.00";
    case SI_ASID:
        return "0042";
    case SI_JOBNAME:
        return "ZASHTST";
    case SI_JOBID:
        return "STC01234";
    case SI_SMFID:
        return "TST1";
    case SI_IPLVOL:
        return "RES001";
    case SI_BPXPRM:
        return "00";
    default:
        return nullptr;
    }
}

static void sim_put16(unsigned char *p, uint16_t v) {
    p[0] = (unsigned char)(v >> 8);
    p[1] = (unsigned char)v;
}

static void sim_put32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

bool sys_rmon(mvs_rmon *out) {
    unsigned char buf[MVS_RMON_LEN] = {};
    /* IBM-1047 "RMON" eyecatcher and 128-byte length. */
    buf[0] = 0xD9u;
    buf[1] = 0xD4u;
    buf[2] = 0xD6u;
    buf[3] = 0xD5u;
    sim_put32(buf + 4, (uint32_t)MVS_RMON_LEN);
    sim_put32(buf + 8, 123456u);  /* syscalls */
    sim_put32(buf + 12, 4321u);   /* cputime (43.21s) */
    sim_put32(buf + 16, 1u);      /* ovr_proc */
    sim_put32(buf + 20, 0u);      /* ovr_uid */
    sim_put32(buf + 24, 2u);      /* ovr_pruid */
    sim_put16(buf + 28, 900u);    /* max_proc */
    sim_put16(buf + 30, 200u);    /* max_uid */
    sim_put16(buf + 32, 64u);     /* max_pruid */
    sim_put16(buf + 34, 42u);     /* num_proc */
    sim_put16(buf + 36, 7u);      /* num_uid */
    sim_put32(buf + 56, 500u);    /* max_ipc_msgnids */
    sim_put32(buf + 60, 500u);    /* max_ipc_semnids */
    sim_put32(buf + 64, 500u);    /* max_ipc_shmnids */
    sim_put32(buf + 68, 262144u); /* max_ipc_shmspgs */
    sim_put32(buf + 72, 3u);      /* num_ipc_msgnids */
    sim_put32(buf + 76, 4u);      /* num_ipc_semnids */
    sim_put32(buf + 80, 5u);      /* num_ipc_shmnids */
    sim_put32(buf + 84, 128u);    /* num_ipc_shmspgs */
    sim_put32(buf + 92, 40960u);  /* max_mmap_area */
    sim_put32(buf + 96, 512u);    /* num_mmap_pages */
    sim_put32(buf + 100, 131072u); /* max_shr_pages */
    sim_put32(buf + 104, 64u);     /* num_shr_pages */
    sim_put32(buf + 108, 0u);      /* ovr_shr_pages */
    sim_put32(buf + 112, 64u);     /* max_shrlib_rgn */
    sim_put32(buf + 116, 16u);     /* cur_shrlib_rgn */
    sim_put32(buf + 120, 0u);      /* ovr_shrlib_rgn */
    sim_put32(buf + 124, 1000u);   /* max_queued_sigs */
    sim_put32(buf + 128, 0u);      /* ovr_queued_sigs */
    return mvs_rmon_decode(buf, sizeof buf, out);
}

static void sim_put24(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v >> 16);
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)v;
}

static void sim_put64(unsigned char *p, uint64_t v) {
    sim_put32(p, (uint32_t)(v >> 32));
    sim_put32(p + 4, (uint32_t)v);
}

static void sim_put_ebc(unsigned char *p, const char *s, size_t n) {
    size_t len = strlen(s);
    for (size_t i = 0; i < n; i++)
        p[i] = i < len ? mvs_a2e[(unsigned char)s[i]] : 0x40u;
}

bool sys_proc_info(pid_t pid, mvs_proc_info *out) {
    if (!out || pid < 0) {
        errno = EINVAL;
        return false;
    }
    if (pid == 999999999) {
        errno = ESRCH;
        return false;
    }
    pid_t target = pid == 0 ? getpid() : pid;
    static const char cmd[] = "/bin/zash -i";
    static constexpr size_t cmdlen = sizeof cmd - 1;
    static constexpr size_t offc = MVS_PGTHB_LEN;
    static constexpr size_t offf = offc + MVS_PGTHC_LEN;
    static constexpr size_t offg = offf + 6 + cmdlen;
    static constexpr size_t used = offg + MVS_PGTHG_LEN;
    unsigned char buf[used] = {};

    /* PGTHB ("gthb") */
    buf[0] = 0x87u;
    buf[1] = 0xA3u;
    buf[2] = 0x88u;
    buf[3] = 0x82u;
    sim_put32(buf + 20, (uint32_t)used);
    sim_put24(buf + 25, (uint32_t)offc);
    sim_put24(buf + 37, (uint32_t)offf);
    sim_put24(buf + 41, (uint32_t)offg);

    /* PGTHC ("gthc") */
    unsigned char *c = buf + offc;
    c[0] = 0x87u;
    c[1] = 0xA3u;
    c[2] = 0x88u;
    c[3] = 0x83u;
    c[5] = 0x80u; /* PGTHCF2MEMLIMITMULT */
    c[6] = 0x80u; /* PGTHCF3MEMUSAGEMULT */
    sim_put32(c + 8, (uint32_t)target);
    sim_put32(c + 12, (uint32_t)getppid());
    sim_put32(c + 16, (uint32_t)getpgrp());
    sim_put32(c + 20, (uint32_t)getpgrp());
    sim_put32(c + 28, (uint32_t)geteuid());
    sim_put32(c + 32, (uint32_t)getuid());
    sim_put32(c + 40, (uint32_t)getegid());
    sim_put32(c + 44, (uint32_t)getgid());
    sim_put32(c + 56, 4200u);   /* syscalls */
    sim_put32(c + 60, 12u);     /* usertime */
    sim_put32(c + 64, 65u);     /* systime */
    sim_put16(c + 76, 1u);      /* threads */
    sim_put16(c + 78, 0x0042u); /* asid */
    sim_put_ebc(c + 80, "ZASHTST", 8);
    sim_put_ebc(c + 88, "SKURTZ", 8);
    sim_put24(c + 96, 2u);
    c[99] = 0xC7u; /* 'G' in IBM-1047 */
    sim_put24(c + 100, 42u);
    c[103] = 0xD4u; /* 'M' in IBM-1047 */
    sim_put64(c + 104, 123456ULL);
    sim_put64(c + 112, 654321ULL);

    /* PGTHF ("gthf") */
    unsigned char *f = buf + offf;
    f[0] = 0x87u;
    f[1] = 0xA3u;
    f[2] = 0x88u;
    f[3] = 0x86u;
    sim_put16(f + 4, (uint16_t)cmdlen);
    sim_put_ebc(f + 6, cmd, cmdlen);

    /* PGTHG ("gthg") */
    unsigned char *g = buf + offg;
    g[0] = 0x87u;
    g[1] = 0xA3u;
    g[2] = 0x88u;
    g[3] = 0x87u;
    sim_put32(g + 8, 5u); /* PGTHGCOUNT */

    return mvs_pgth_decode(buf, sizeof buf, out);
}

static bool sim_sym_eq(const char *a, size_t alen, const char *b) {
    if (strlen(b) != alen)
        return false;
    for (size_t i = 0; i < alen; i++) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (ca >= 'a' && ca <= 'z')
            ca = (unsigned char)(ca - 'a' + 'A');
        if (ca != cb)
            return false;
    }
    return true;
}

ssize_t sys_mvs_sym_subst(const char *pattern, char *out, size_t outsz) {
    static const struct {
        const char *name;
        const char *val;
    } syms[] = {
        {"SYSNAME", "TESTSYS"},
        {"SYSPLEX", "TESTPLX"},
        {"SYSCLONE", "T1"},
        {"LPARNAME", "LPAR1"},
    };
    if (!pattern || !out || outsz == 0) {
        errno = EINVAL;
        return -1;
    }
    size_t pos = 0;
    const char *p = pattern;
    while (*p) {
        if (*p == '&') {
            if (p[1] == '&') {
                if (pos + 1 >= outsz) {
                    errno = ENOBUFS;
                    return -1;
                }
                out[pos++] = '&';
                p += 2;
                continue;
            }
            const char *s = p + 1;
            while ((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') ||
                   (*s >= '0' && *s <= '9') || *s == '@' || *s == '#' ||
                   *s == '$')
                s++;
            size_t nlen = (size_t)(s - (p + 1));
            const char *val = nullptr;
            for (size_t i = 0; i < sizeof syms / sizeof syms[0]; i++) {
                if (sim_sym_eq(p + 1, nlen, syms[i].name)) {
                    val = syms[i].val;
                    break;
                }
            }
            if (val) {
                size_t vlen = strlen(val);
                if (pos + vlen >= outsz) {
                    errno = ENOBUFS;
                    return -1;
                }
                memcpy(out + pos, val, vlen);
                pos += vlen;
                p = *s == '.' ? s + 1 : s;
                continue;
            }
        }
        if (pos + 1 >= outsz) {
            errno = ENOBUFS;
            return -1;
        }
        out[pos++] = *p++;
    }
    out[pos] = '\0';
    return (ssize_t)pos;
}

bool sys_csrsi(mvs_csrsi *out) {
    unsigned char buf[MVS_CSRSI_V1V2_LEN] = {};
    /* SI00: LPAR variety, SI11V1 + SI22V1 + SI22V2 valid. */
    buf[0] = 2u;
    buf[1] = 0xE0u;

    /* SI11V1 (+64) */
    unsigned char *s11 = buf + MVS_CSRSI_SI00_LEN;
    sim_put_ebc(s11 + 32, "IBM", 16);
    sim_put_ebc(s11 + 48, "3932", 4);
    sim_put16(s11 + 52, 68u);
    sim_put_ebc(s11 + 64, "704", 16);
    sim_put_ebc(s11 + 80, "0000000000012345", 16);
    sim_put_ebc(s11 + 96, "02", 4);
    sim_put_ebc(s11 + 100, "A01", 16);
    sim_put32(s11 + 148, 2200u);

    /* SI22V1 (+4160) */
    unsigned char *s22v1 = buf + MVS_CSRSI_SI00_LEN + MVS_CSRSI_SEC_LEN;
    sim_put32(s22v1 + 32, 3294u);
    sim_put16(s22v1 + 36, 12u);
    sim_put16(s22v1 + 38, 10u);
    sim_put16(s22v1 + 40, 2u);
    sim_put16(s22v1 + 42, 0u);

    /* SI22V2 (+8256) */
    unsigned char *s22v2 = buf + MVS_CSRSI_SI00_LEN + 2 * MVS_CSRSI_SEC_LEN;
    sim_put16(s22v2 + 32, 3u);
    s22v2[35] = 0x40u; /* shared, uncapped */
    sim_put16(s22v2 + 36, 6u);
    sim_put16(s22v2 + 38, 4u);
    sim_put16(s22v2 + 40, 2u);
    sim_put16(s22v2 + 42, 0u);
    sim_put_ebc(s22v2 + 44, "LPAR1", 8);
    sim_put32(s22v2 + 60, 1000u);
    sim_put16(s22v2 + 80, 0u);
    sim_put16(s22v2 + 82, 4u);

    return mvs_csrsi_decode(buf, sizeof buf, out);
}

/**
 * @brief Look up `path` in `ZASH_TEST_EXTLINK` (`path=TARGET`).
 * @return Pointer to TARGET inside the environment value, or nullptr.
 */
static const char *sim_extlink_target(const char *path) {
    const char *spec = getenv("ZASH_TEST_EXTLINK");
    if (!spec || !path)
        return nullptr;
    const char *eq = strchr(spec, '=');
    if (!eq || eq == spec || !eq[1])
        return nullptr;
    size_t plen = (size_t)(eq - spec);
    if (strlen(path) != plen || memcmp(path, spec, plen) != 0)
        return nullptr;
    return eq + 1;
}

bool sys_is_extlink(const char *path) {
    return sim_extlink_target(path) != nullptr;
}

ssize_t sys_read_extlink(const char *path, char *buf, size_t bufsz) {
    const char *target = sim_extlink_target(path);
    if (!target || !buf || bufsz < 2) {
        errno = EINVAL;
        return -1;
    }
    size_t len = strlen(target);
    if (len >= bufsz)
        len = bufsz - 1;
    memcpy(buf, target, len);
    buf[len] = '\0';
    return (ssize_t)len;
}

int sys_dd_info(const char *, char *, size_t) {
    return -1;
}

int sys_dynalloc(const char *, char *msg, size_t msglen) {
    snprintf(msg, msglen, "dynamic allocation needs z/OS");
    return -1;
}

/* ---- the catalog ------------------------------------------------------ */

/*
 * So that data set completion runs end to end, the file named by
 * `ZASH_TEST_CATALOG` stands in for the catalog: one entry per line, *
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
    mvs_put32(w + 4, 64);
    mvs_put32(w + 8, (uint32_t)off);
    put16(w + 12, nfields + 1);
    return 0;
}

/**
 * @brief A test hook's environment variable, or nullptr.
 *
 * The code below reads a catalog file and writes "data sets" in a directory
 * that the environment names.  A set-ID shell must not let whoever runs it
 * choose either, so it does not see them.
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
static constexpr size_t TEST_WORK = 8192;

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

/* ---- data sets: files under ZASH_TEST_MVSDIR -------------------------- */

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
            if (sys_catalog_list(mp.name, mvs_find_name, &f, &trunc) && f.found)
                return mvs_kind_from_csi(f.type);
        }
        return MVSK_NONE;
    }
    if (!want_kind)
        return MVSK_EXISTS;
    if (S_ISDIR(st.st_mode))
        return mp.member[0] ? MVSK_NONE : MVSK_PDS;
    return mp.member[0] ? MVSK_MEMBER : MVSK_SEQ;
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

static int posix_mvs_tmp(const char *tmpdir, char *left, size_t leftsz) {
    int fd = sh_tmpfile_unlinked(tmpdir, "zashmvs", left, leftsz);
    int copy = -1;
    if (fd < 0)
        goto cleanup;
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

int sys_mvs_open_in(const char *path, const char *tmpdir, char *err,
                    size_t errsz, char *left, size_t leftsz) {
    if (err && errsz)
        err[0] = '\0';
    if (left && leftsz)
        left[0] = '\0';
    char real[PATH_MAX];
    if (!posix_mvs_map(path, real, sizeof real)) {
        errno = EINVAL;
        return -1;
    }
    FILE *f = fopen(real, "rb");
    if (!f)
        return -1;
    bool ok = false;
    int ret = -1;
    char buf[4096];
    int fd = posix_mvs_tmp(tmpdir, left, leftsz);
    if (fd < 0)
        goto cleanup;
    ok = true;
    while (ok && !feof(f)) {
        size_t n = fread(buf, 1, sizeof buf, f);
        if (ferror(f)) {
            ok = false;
            errno = EIO;
            break;
        }
        if (!write_all(fd, buf, n)) {
            ok = false;
            break;
        }
    }
    if (ok && lseek(fd, 0, SEEK_SET) < 0)
        ok = false;

cleanup:;
    int errnum = errno;
    ret = ok ? fd : -1;
    fclose(f);
    if (ret < 0) {
        if (fd >= 0) {
            errno = errnum;
            (void)close_err(fd);
        }
        errno = errnum ? errnum : EIO;
    }
    return ret;
}

int sys_mvs_open_out(const char *path, bool append, bool noclobber,
                     const char *tmpdir, void **out, char *left,
                     size_t leftsz) {
    *out = nullptr;
    if (left && leftsz)
        left[0] = '\0';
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
    int tfd = posix_mvs_tmp(tmpdir, left, leftsz);
    if (tfd < 0)
        return -1;
    int wfd = sys_dupfd(tfd, SYS_NFD);
    if (wfd < 0)
        goto fail;
    size_t plen = strlen(path);
    posix_mvs_out *h = malloc(sizeof *h + plen + 1);
    if (!h) {
        errno = ENOMEM;
        goto fail;
    }
    h->fd = tfd;
    h->append = append;
    snprintf(h->real_path, sizeof h->real_path, "%s", real);
    memcpy(h->mvs_path, path, plen + 1);
    *out = h;
    return wfd;

fail:
    if (wfd >= 0)
        (void)close_err(wfd);
    return close_err(tfd);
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
