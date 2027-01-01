/**
 * @file builtin_zos.c
 * @brief The builtins that only z/OS has: `tag`, `alloc`, `free`, `withdd`
 *        and `steplib`.
 *
 * Linked into the z/OS build and into the Linux build that runs against
 * simulated MVS services (tests/tools/mvs_sim.c), and into no other.
 */
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "exec.h"
#include "expand.h"
#include "sys.h"
#include "var.h"

/**
 * @brief Decode the value of a `_TAG_REDIR_*` variable.
 *
 * In either case, as /bin/sh takes it: zopen's set-up exports `txt`.
 */
MVS_STATIC tag_mode tag_value(const char *v) {
    if (v && !strcasecmp(v, "TXT"))
        return TAG_TXT;
    if (v && !strcasecmp(v, "BIN"))
        return TAG_BIN;
    return TAG_UNSET;
}

/** @brief Format one sys_tag in `chtag -p` style. */
static void tag_fmt(const sys_tag *t, const char *label) {
    char kind = t->ccsid == 0       ? '-'
                : t->ccsid == 65535 ? 'b'
                : t->text           ? 't'
                                    : 'm';
    const char *cs = t->ccsid == 0       ? "untagged"
                     : t->ccsid == 65535 ? "binary"
                     : t->codeset[0]     ? t->codeset
                                         : "?";
    if (!t->codeset[0] && t->ccsid && t->ccsid != 65535)
        out_printf(&out1, "%c %-14d T=%s  %s\n", kind, t->ccsid,
                   t->text ? "on " : "off", label);
    else
        out_printf(&out1, "%c %-14s T=%s  %s\n", kind, cs,
                   t->text ? "on " : "off", label);
}

/** @brief Case-insensitive string equality (ASCII and EBCDIC safe). */
static bool eq_ci(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return false;
        a++;
        b++;
    }
    return *a == *b;
}

/** @brief Test whether `t` satisfies a `tag -q` predicate. */
static bool tag_matches(const sys_tag *t, char mode, const char *codeset) {
    if (mode == 'r')
        return t->ccsid == 0;
    if (mode == 'b')
        return t->ccsid == 65535;
    if (mode == 't' && (t->ccsid == 0 || t->ccsid == 65535 || !t->text))
        return false;
    if (mode == 'm' && (t->ccsid == 0 || t->ccsid == 65535 || t->text))
        return false;
    if (codeset) {
        long num = 0;
        if (parse_long(codeset, &num) && num >= 0)
            return t->ccsid == num;
        return t->codeset[0] && eq_ci(t->codeset, codeset);
    }
    return mode != 'p' || t->ccsid != 0;
}

/**
 * @brief Print one file's tag in `chtag -p` style.
 *
 * Four fields: `t` (text), `b` (binary), `m` (mixed: a CCSID without the
 * text flag) or `-` (untagged). The code set, `binary` or `untagged`;
 * `T=on` or `T=off`. The file name.
 *
 * @return 0, or 1 if the file cannot be examined.
 */
static int tag_print(const char *path) {
    sys_tag t;
    if (sys_tag_get(path, &t) < 0) {
        sh_warn("tag: %s: %s", path, strerror(errno));
        return 1;
    }
    tag_fmt(&t, path);
    return 0;
}

/**
 * @brief The `tag` builtin: show or change file tags without spawning
 *        `chtag` (z/OS only).
 *
 *     tag [-p] file...                  show, as chtag -p
 *     tag -t -c codeset file...         tag as text in codeset
 *     tag -m -c codeset file...         tag mixed (codeset, text flag off)
 *     tag -b file...                    tag as binary
 *     tag -r file...                    remove the tag
 *
 * @return 0, 1 if any file failed, 2 for wrong usage.
 */
MVS_STATIC int builtin_tag(int argc, char **argv) {
    char mode = 'p';
    bool quiet = false;
    int fd_arg = -1;
    const char *codeset = nullptr;
    opt_state st = {.idx = 1};
    int c;
    while ((c = next_opt(argc, argv, &st, "ptmbrqc:u:", "tag")) != 0) {
        if (c < 0)
            return 2;
        if (c == 'q') {
            quiet = true;
        } else if (c == 'c') {
            codeset = st.arg;
        } else if (c == 'u') {
            long v = -1;
            if (!parse_long(st.arg, &v) || v < 0 || v > INT_MAX) {
                sh_warn("tag: -u: bad file descriptor");
                return 2;
            }
            fd_arg = (int)v;
        } else {
            mode = (char)c;
        }
    }
    int i = st.idx;
    if (fd_arg >= 0) {
        if (i < argc || (!quiet && mode != 'p')) {
            sh_warn("usage: tag [-q [-t|-m|-b|-r] [-c codeset]] -u fd");
            return 2;
        }
        sys_tag t;
        if (sys_tag_get_fd(fd_arg, &t) < 0) {
            if (!quiet)
                sh_warn("tag: -u %d: %s", fd_arg, strerror(errno));
            return 1;
        }
        if (quiet)
            return tag_matches(&t, mode, codeset) ? 0 : 1;
        char lbl[32];
        snprintf(lbl, sizeof lbl, "fd %d", fd_arg);
        tag_fmt(&t, lbl);
        return 0;
    }
    if (i == argc || (!quiet && (mode == 't' || mode == 'm') && !codeset)) {
        sh_warn("usage: tag [-q] [-p | -t -c codeset | -m -c codeset | -b | -r]"
                " [-u fd | file...]");
        return 2;
    }
    int status = 0;
    for (; i < argc; i++) {
        if (quiet) {
            sys_tag t;
            if (sys_tag_get(argv[i], &t) < 0 || !tag_matches(&t, mode, codeset))
                return 1;
            continue;
        }
        if (mode == 'p') {
            status |= tag_print(argv[i]);
            continue;
        }
        int rc = mode == 'r'   ? sys_tag_set(argv[i], nullptr, 0)
                 : mode == 'b' ? sys_tag_set(argv[i], "BINARY", 0)
                               : sys_tag_set(argv[i], codeset, mode == 't');
        if (rc < 0) {
            sh_warn("tag: %s: %s", argv[i],
                    errno == EINVAL ? "unknown code set" : strerror(errno));
            status = 1;
        }
    }
    return status;
}

/** @brief Callback state for picking an unused ZASHxxxx DD name. */
typedef struct dd_probe {
    const char *want;
    bool used;
} dd_probe;

/** @brief TIOT callback recording whether `p->want` is already allocated. */
static void dd_probe_cb(const char *name, [[maybe_unused]] char type,
                        void *arg) {
    dd_probe *p = arg;
    if (streq(name, p->want))
        p->used = true;
}

/** @brief Pick an unused ZASH0001..ZASH9999 DD name from the TIOT. */
static int pick_ddname(char out[9]) {
    static unsigned next_dd = 1;
    for (unsigned tries = 0; tries < 9999; tries++) {
        unsigned n = ((next_dd - 1 + tries) % 9999) + 1;
        snprintf(out, 9, "ZASH%04u", n);
        dd_probe p = {.want = out};
        (void)sys_dd_names(dd_probe_cb, &p);
        if (!p.used) {
            next_dd = (n % 9999) + 1;
            return 0;
        }
    }
    return -1;
}

/**
 * @brief Run one BPXWDYN request built from a keyword and the arguments.
 * @param verb  "alloc" or "free", which is also the builtin's name.
 * @param extra_dd A DD name to put first, as `dd(name)`, or nullptr.
 * @param argc  Argument count.
 * @param argv  Arguments. argv[1..] are the request's keywords.
 * @return 0, or 1 if BPXWDYN failed (its message is printed).
 */
static int dynalloc(const char *verb, const char *extra_dd, int argc,
                    char **argv) {
    strbuf sb;
    arena_marker mark = arena_mark(&scratch);
    sb_init(&sb, &scratch);
    sb_puts(&sb, verb);
    if (extra_dd) {
        sb_puts(&sb, " dd(");
        sb_puts(&sb, extra_dd);
        sb_putc(&sb, ')');
    }
    for (int i = 0; i < argc; i++) {
        sb_putc(&sb, ' ');
        sb_puts(&sb, argv[i]);
    }
    char msg[128];
    int rc = sys_dynalloc(sb_cstr(&sb), msg, sizeof msg);
    arena_release(&scratch, mark);
    if (rc) {
        sh_warn("%s: %s", verb, msg);
        return 1;
    }
    return 0;
}

/**
 * @brief The `alloc` builtin: dynamic allocation through BPXWDYN, so a
 *        DD exists in the shell's address space (z/OS only).
 *
 * `alloc dd(sysut1) da('my.data') shr msg(2)`,
 * `alloc -v VAR da('my.data') shr` (auto-assigns an unused DD name into VAR),
 * `alloc -q DDNAME` (quiet check whether DDNAME is allocated), or
 * `alloc -p DDNAME` (print the backing data set or UNIX path).
 */
MVS_STATIC int builtin_alloc(int argc, char **argv) {
    if (argc >= 2 && (streq(argv[1], "-q") || streq(argv[1], "-p"))) {
        bool print = argv[1][1] == 'p';
        if (argc != 3) {
            sh_warn("usage: alloc %s ddname", argv[1]);
            return 2;
        }
        if (!print) {
            char path[20];
            int n = snprintf(path, sizeof path, "//DD:%s", argv[2]);
            if (n <= 0 || (size_t)n >= sizeof path)
                return 1;
            return sys_mvs_stat(path, false) != MVSK_NONE ? 0 : 1;
        }
        char backing[1024];
        if (sys_dd_info(argv[2], backing, sizeof backing) < 0)
            return 1;
        out_printf(&out1, "%s\n", backing);
        return 0;
    }
    if (argc >= 2 && streq(argv[1], "-v")) {
        if (argc < 4 || !is_name(argv[2])) {
            sh_warn("usage: alloc -v var keyword...");
            return 2;
        }
        forkless_need_fork();
        char ddname[9];
        if (pick_ddname(ddname) < 0) {
            sh_warn("alloc: no free DD name");
            return 1;
        }
        int rc = dynalloc("alloc", ddname, argc - 3, argv + 3);
        if (rc == 0)
            var_set(argv[2], ddname, 0);
        return rc;
    }
    if (argc < 2) {
        sh_warn("usage: alloc keyword...  (BPXWDYN syntax, e.g. alloc dd(in) "
                "da('sys1.maclib') shr)");
        return 2;
    }
    forkless_need_fork();
    return dynalloc("alloc", nullptr, argc - 1, argv + 1);
}

/**
 * @brief The `free` builtin: `alloc`'s counterpart (z/OS only).
 *
 * `free DDNAME...` frees each DD, so the name `alloc -v VAR` chose can be
 * given back as it is: `free "$VAR"`.  Arguments in BPXWDYN's keyword
 * syntax, `free 'dd(in)'`, are one request.  A parenthesis tells the two
 * apart: what to free is always given in one, and a DD name has none.
 * @return 0, 1 if a DD could not be freed, or 2 for no arguments.
 */
MVS_STATIC int builtin_free(int argc, char **argv) {
    if (argc < 2) {
        sh_warn("usage: free ddname... | keyword...  (BPXWDYN syntax, e.g. "
                "free dd(in))");
        return 2;
    }
    for (int i = 1; i < argc; i++) {
        if (strchr(argv[i], '('))
            return dynalloc("free", nullptr, argc - 1, argv + 1);
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        if (dynalloc("free", argv[i], 0, nullptr))
            status = 1;
    }
    return status;
}

/**
 * @brief Run argv[0..argc-1] as a command, quoted word by word, catching
 *        what it raises. See eval_string_caught().
 */
static int eval_argv_caught(int argc, char **argv, int *caught) {
    output cmd = {.fd = OUT_MEM};
    for (int i = 0; i < argc; i++) {
        if (i > 0)
            out_putc(&cmd, ' ');
        out_quote(&cmd, argv[i]);
    }
    out_write(&cmd, "", 1);
    int status = eval_string_caught(cmd.buf, caught);
    free(cmd.buf);
    return status;
}

/** @brief Free an array of allocated DD names in reverse order. */
static void free_dd_list(char (*dds)[9], int count) {
    for (int i = count - 1; i >= 0; i--) {
        char req[32];
        char msg[128];
        snprintf(req, sizeof req, "free dd(%s)", dds[i]);
        (void)sys_dynalloc(req, msg, sizeof msg);
    }
}

/**
 * @brief The `withdd` builtin: scoped DD allocation block.
 *
 * Allocates one or more DDs in the current TIOT, runs the command after `--`
 * (which may be a shell function, builtin, or external program such as ZOAU
 * `mvscmd`), and guarantees every DD is freed on return, error, or interrupt.
 *
 * Usage:
 *   withdd DD=DSN[:shr|old|mod|new] [DD=dummy | DD=path:/p ...] -- cmd [args]
 */
MVS_STATIC int builtin_withdd(int argc, char **argv) {
    static constexpr int WITHDD_MAX = 16;
    int sep = 0;
    for (int i = 1; i < argc; i++) {
        if (streq(argv[i], "--")) {
            sep = i;
            break;
        }
    }
    if (sep <= 1 || sep + 1 >= argc) {
        sh_warn("usage: withdd DD=DSN[:disp] ... -- command [args...]");
        return 2;
    }
    if (sep - 1 > WITHDD_MAX) {
        sh_warn("withdd: at most %d DDs per block", WITHDD_MAX);
        return 2;
    }

    forkless_need_fork();
    char dds[WITHDD_MAX][9];
    volatile int nalloc = 0;

    for (int i = 1; i < sep; i++) {
        const char *spec = argv[i];
        const char *eq = strchr(spec, '=');
        if (!eq || eq == spec || (size_t)(eq - spec) > 8) {
            sh_warn("withdd: invalid DD spec '%s'", spec);
            free_dd_list(dds, nalloc);
            return 2;
        }
        size_t ddlen = (size_t)(eq - spec);
        memcpy(dds[nalloc], spec, ddlen);
        dds[nalloc][ddlen] = '\0';
        const char *val = eq + 1;
        if (!*val) {
            sh_warn("withdd: empty target for DD '%s'", dds[nalloc]);
            free_dd_list(dds, nalloc);
            return 2;
        }

        char req[256];
        if (streq(val, "dummy") || streq(val, "DUMMY")) {
            snprintf(req, sizeof req, "alloc dd(%s) dummy", dds[nalloc]);
        } else if (STR_PREFIX(val, "path:")) {
            snprintf(req, sizeof req, "alloc dd(%s) path('%s')", dds[nalloc],
                     val + 5);
        } else {
            const char *colon = strrchr(val, ':');
            const char *disp = "shr";
            size_t dsnlen = strlen(val);
            if (colon && colon[1]) {
                disp = colon + 1;
                dsnlen = (size_t)(colon - val);
            }
            if (dsnlen == 0 || dsnlen > 54) {
                sh_warn("withdd: invalid dataset in '%s'", spec);
                free_dd_list(dds, nalloc);
                return 2;
            }
            snprintf(req, sizeof req, "alloc dd(%s) da('%.*s') %s", dds[nalloc],
                     (int)dsnlen, val, disp);
        }

        char msg[128];
        if (sys_dynalloc(req, msg, sizeof msg) != 0) {
            sh_warn("withdd: %s: %s", dds[nalloc], msg);
            free_dd_list(dds, nalloc);
            return 1;
        }
        nalloc++;
    }

    int caught = 0;
    int rc = eval_argv_caught(argc - (sep + 1), argv + sep + 1, &caught);
    free_dd_list(dds, nalloc);
    if (caught)
        exc_raise(caught);
    return rc;
}

/** @brief Check every colon-separated dataset in a STEPLIB string. */
static int check_steplib_str(const char *val) {
    if (!val || !*val || streq(val, "NONE") || streq(val, "none"))
        return 0;
    if (!sys_has_catalog())
        return 0;
    int bad = 0;
    for (const char *p = val; *p;) {
        size_t len = strcspn(p, ":");
        if (len > 0) {
            char path[80];
            if (len > 44) {
                sh_warn("steplib: invalid dataset name '%.*s'", (int)len, p);
                bad = 1;
            } else {
                snprintf(path, sizeof path, "//'%.*s'", (int)len, p);
                if (sys_mvs_stat(path, false) == MVSK_NONE) {
                    sh_warn("steplib: dataset not cataloged: %.*s", (int)len,
                            p);
                    bad = 1;
                }
            }
        }
        p += len;
        if (*p == ':')
            p++;
    }
    return bad;
}

/**
 * @brief The `steplib` builtin: inspect, validate, or scope `STEPLIB`.
 *
 * Usage:
 *   steplib                      print current STEPLIB
 *   steplib -c                   verify datasets in $STEPLIB are cataloged
 *   steplib VALUE -- cmd [args]  run cmd with scoped STEPLIB=VALUE
 */
MVS_STATIC int builtin_steplib(int argc, char **argv) {
    if (argc == 1) {
        const char *cur = var_get("STEPLIB");
        out_printf(&out1, "%s\n", cur ? cur : "(unset)");
        return 0;
    }
    if (argc == 2 && streq(argv[1], "-c"))
        return check_steplib_str(var_get("STEPLIB"));
    if (argc >= 4 && streq(argv[2], "--")) {
        const char *val = argv[1];
        (void)check_steplib_str(val);
        varscope vs;
        scope_push(&vs, false, false);
        var_save(var_find("STEPLIB", 7, true), var_scope);
        var_set_n("STEPLIB", 7, val, V_EXPORT);

        int caught = 0;
        int rc = eval_argv_caught(argc - 3, argv + 3, &caught);
        scope_pop();
        if (caught)
            exc_raise(caught);
        return rc;
    }
    sh_warn("usage: steplib [-c | VALUE -- command [args...]]");
    return 2;
}

/* ---- sysinfo ---------------------------------------------------------- */

/** @brief One system-identity row shown by `sysinfo`. */
typedef struct sysinfo_item {
    const char *key;
    const char *label;
    sys_info_kind kind;
} sysinfo_item;

static const sysinfo_item sysinfo_items[] = {
    {"SYSNAME", "sysname", SI_SYSNAME},
    {"SYSPLEX", "sysplex", SI_SYSPLEX},
    {"SYSCLONE", "sysclone", SI_SYSCLONE},
    {"LPARNAME", "lpar", SI_LPARNAME},
    {"RELEASE", "release", SI_RELEASE},
    {"SMFID", "smfid", SI_SMFID},
    {"IPLVOL", "iplvol", SI_IPLVOL},
    {"BPXPRM", "bpxprm", SI_BPXPRM},
    {"JOBNAME", "jobname", SI_JOBNAME},
    {"JOBID", "jobid", SI_JOBID},
    {"ASID", "asid", SI_ASID},
};

/** @brief Print the system-identity section of `sysinfo`. */
static void sysinfo_print_sys(bool parseable) {
    for (size_t i = 0; i < ARRAY_LEN(sysinfo_items); i++) {
        const char *val = sys_info(sysinfo_items[i].kind);
        if (!val || !*val)
            continue;
        if (parseable)
            out_printf(&out1, "%s=%s\n", sysinfo_items[i].key, val);
        else
            out_printf(&out1, "%-14s %s\n", sysinfo_items[i].label, val);
    }
}

/** @brief Print one row of the human-readable OMVS resource table. */
static void sysinfo_rmon_row(const char *name, bool has_cur, uint32_t cur,
                             bool has_max, uint32_t max, uint32_t ovr) {
    out_printf(&out1, "%-16s ", name);
    if (has_cur)
        out_printf(&out1, "%10u ", cur);
    else
        out_printf(&out1, "%10s ", "-");
    if (has_max)
        out_printf(&out1, "%10u ", max);
    else
        out_printf(&out1, "%10s ", "-");
    out_printf(&out1, "%10u\n", ovr);
}

/** @brief Print the BPX4RMG resource-monitor section of `sysinfo`. */
static void sysinfo_print_rmon(const mvs_rmon *rm, bool parseable) {
    if (parseable) {
        out_printf(&out1, "RMON_SYSCALLS=%u\n", rm->syscalls);
        out_printf(&out1, "RMON_CPUTIME_CS=%u\n", rm->cputime);
        out_printf(&out1, "RMON_NUMPROC=%u\n", (unsigned)rm->num_proc);
        out_printf(&out1, "RMON_MAXPROC=%u\n", (unsigned)rm->max_proc);
        out_printf(&out1, "RMON_OVRPROC=%u\n", rm->ovr_proc);
        out_printf(&out1, "RMON_NUMUID=%u\n", (unsigned)rm->num_uid);
        out_printf(&out1, "RMON_MAXUID=%u\n", (unsigned)rm->max_uid);
        out_printf(&out1, "RMON_OVRUID=%u\n", rm->ovr_uid);
        out_printf(&out1, "RMON_MAXPRUID=%u\n", (unsigned)rm->max_pruid);
        out_printf(&out1, "RMON_OVRPRUID=%u\n", rm->ovr_pruid);
        out_printf(&out1, "RMON_NUMIPCMSGNIDS=%u\n", rm->num_ipc_msgnids);
        out_printf(&out1, "RMON_MAXIPCMSGNIDS=%u\n", rm->max_ipc_msgnids);
        out_printf(&out1, "RMON_OVRIPCMSGNIDS=%u\n", rm->ovr_ipc_msgnids);
        out_printf(&out1, "RMON_NUMIPCSEMNIDS=%u\n", rm->num_ipc_semnids);
        out_printf(&out1, "RMON_MAXIPCSEMNIDS=%u\n", rm->max_ipc_semnids);
        out_printf(&out1, "RMON_OVRIPCSEMNIDS=%u\n", rm->ovr_ipc_semnids);
        out_printf(&out1, "RMON_NUMIPCSHMNIDS=%u\n", rm->num_ipc_shmnids);
        out_printf(&out1, "RMON_MAXIPCSHMNIDS=%u\n", rm->max_ipc_shmnids);
        out_printf(&out1, "RMON_OVRIPCSHMNIDS=%u\n", rm->ovr_ipc_shmnids);
        out_printf(&out1, "RMON_NUMIPCSHMSPGS=%u\n", rm->num_ipc_shmspgs);
        out_printf(&out1, "RMON_MAXIPCSHMSPGS=%u\n", rm->max_ipc_shmspgs);
        out_printf(&out1, "RMON_OVRIPCSHMSPGS=%u\n", rm->ovr_ipc_shmspgs);
        out_printf(&out1, "RMON_NUMMMAPPAGES=%u\n", rm->num_mmap_pages);
        out_printf(&out1, "RMON_MAXMMAPAREA=%u\n", rm->max_mmap_area);
        out_printf(&out1, "RMON_OVRMMAPAREA=%u\n", rm->ovr_mmap_area);
        out_printf(&out1, "RMON_NUMSHRPAGES=%u\n", rm->num_shr_pages);
        out_printf(&out1, "RMON_MAXSHRPAGES=%u\n", rm->max_shr_pages);
        out_printf(&out1, "RMON_OVRSHRPAGES=%u\n", rm->ovr_shr_pages);
        out_printf(&out1, "RMON_CURSHRLIBRGN=%u\n", rm->cur_shrlib_rgn);
        out_printf(&out1, "RMON_MAXSHRLIBRGN=%u\n", rm->max_shrlib_rgn);
        out_printf(&out1, "RMON_OVRSHRLIBRGN=%u\n", rm->ovr_shrlib_rgn);
        out_printf(&out1, "RMON_MAXQUEUEDSIGS=%u\n", rm->max_queued_sigs);
        out_printf(&out1, "RMON_OVRQUEUEDSIGS=%u\n", rm->ovr_queued_sigs);
        return;
    }
    out_printf(&out1, "OMVS syscalls: %u  kernel CPU: %u.%02us\n", rm->syscalls,
               rm->cputime / 100u, rm->cputime % 100u);
    out_printf(&out1, "%-16s %10s %10s %10s\n", "RESOURCE", "CURRENT", "MAX",
               "OVERRUNS");
    sysinfo_rmon_row("processes", true, rm->num_proc, true, rm->max_proc,
                     rm->ovr_proc);
    sysinfo_rmon_row("uids", true, rm->num_uid, true, rm->max_uid, rm->ovr_uid);
    sysinfo_rmon_row("procs/uid", false, 0, true, rm->max_pruid, rm->ovr_pruid);
    sysinfo_rmon_row("ipc_msg_ids", true, rm->num_ipc_msgnids, true,
                     rm->max_ipc_msgnids, rm->ovr_ipc_msgnids);
    sysinfo_rmon_row("ipc_sem_ids", true, rm->num_ipc_semnids, true,
                     rm->max_ipc_semnids, rm->ovr_ipc_semnids);
    sysinfo_rmon_row("ipc_shm_ids", true, rm->num_ipc_shmnids, true,
                     rm->max_ipc_shmnids, rm->ovr_ipc_shmnids);
    sysinfo_rmon_row("ipc_shm_pages", true, rm->num_ipc_shmspgs, true,
                     rm->max_ipc_shmspgs, rm->ovr_ipc_shmspgs);
    sysinfo_rmon_row("mmap_pages", true, rm->num_mmap_pages, true,
                     rm->max_mmap_area, rm->ovr_mmap_area);
    sysinfo_rmon_row("shared_pages", true, rm->num_shr_pages, true,
                     rm->max_shr_pages, rm->ovr_shr_pages);
    sysinfo_rmon_row("shrlib_mb", true, rm->cur_shrlib_rgn, true,
                     rm->max_shrlib_rgn, rm->ovr_shrlib_rgn);
    sysinfo_rmon_row("queued_sigs", false, 0, true, rm->max_queued_sigs,
                     rm->ovr_queued_sigs);
}

/** @brief Print the BPX4GTH process section of `sysinfo -P pid`. */
static void sysinfo_print_proc(const mvs_proc_info *p, bool parseable) {
    char lim_unit = p->memlimit_mult ? p->memlimit_mult : 'B';
    char use_unit = p->memusage_mult ? p->memusage_mult : 'B';
    if (parseable) {
        out_printf(&out1, "PROC_PID=%u\n", p->pid);
        out_printf(&out1, "PROC_PPID=%u\n", p->ppid);
        out_printf(&out1, "PROC_PGID=%u\n", p->pgid);
        out_printf(&out1, "PROC_SID=%u\n", p->sid);
        out_printf(&out1, "PROC_EUID=%u\n", p->euid);
        out_printf(&out1, "PROC_RUID=%u\n", p->ruid);
        out_printf(&out1, "PROC_EGID=%u\n", p->egid);
        out_printf(&out1, "PROC_RGID=%u\n", p->rgid);
        out_printf(&out1, "PROC_ASID=%04X\n", (unsigned)p->asid);
        out_printf(&out1, "PROC_JOBNAME=%s\n", p->jobname);
        out_printf(&out1, "PROC_LOGIN=%s\n", p->loginname);
        out_printf(&out1, "PROC_THREADS=%u\n", (unsigned)p->threads);
        out_printf(&out1, "PROC_SYSCALLS=%u\n", p->syscalls);
        out_printf(&out1, "PROC_USER_US=%llu\n",
                   (unsigned long long)p->user_us);
        out_printf(&out1, "PROC_SYS_US=%llu\n", (unsigned long long)p->sys_us);
        out_printf(&out1, "PROC_MEMLIMIT=%u%c\n", p->memlimit_val, lim_unit);
        out_printf(&out1, "PROC_MEMUSAGE=%u%c\n", p->memusage_val, use_unit);
        if (p->has_files)
            out_printf(&out1, "PROC_OPEN_FDS=%u\n", p->open_files);
        if (p->cmd[0])
            out_printf(&out1, "PROC_CMD=%s\n", p->cmd);
        return;
    }
    out_printf(&out1, "%-14s %u  ppid %u  pgid %u  sid %u\n", "pid", p->pid,
               p->ppid, p->pgid, p->sid);
    out_printf(&out1, "%-14s %u/%u (real %u/%u)\n", "uid/gid", p->euid, p->egid,
               p->ruid, p->rgid);
    out_printf(&out1, "%-14s %s  asid %04X  login %s\n", "job/asid", p->jobname,
               (unsigned)p->asid, p->loginname);
    out_printf(&out1, "%-14s %u  syscalls %u\n", "threads",
               (unsigned)p->threads, p->syscalls);
    out_printf(&out1, "%-14s user %llu.%06llus  sys %llu.%06llus\n", "cpu",
               p->user_us / 1000000ULL, p->user_us % 1000000ULL,
               p->sys_us / 1000000ULL, p->sys_us % 1000000ULL);
    out_printf(&out1, "%-14s usage %u%c  limit %u%c\n", "memory",
               p->memusage_val, use_unit, p->memlimit_val, lim_unit);
    if (p->has_files)
        out_printf(&out1, "%-14s %u\n", "fds", p->open_files);
    if (p->cmd[0])
        out_printf(&out1, "%-14s %s\n", "command", p->cmd);
}

/** @brief Print the CSRSI CPC/LPAR hardware section of `sysinfo -c`. */
static void sysinfo_print_csrsi(const mvs_csrsi *cs, bool parseable) {
    const char *var = cs->cpc_variety == 1   ? "MACHINE"
                      : cs->cpc_variety == 2 ? "LPAR"
                                             : "VM";
    if (parseable) {
        out_printf(&out1, "CPC_VARIETY=%s\n", var);
        if (cs->has_cpc) {
            out_printf(&out1, "CPC_MANUFACTURER=%s\n", cs->manufacturer);
            out_printf(&out1, "CPC_TYPE=%s\n", cs->type);
            out_printf(&out1, "CPC_MODEL=%s\n", cs->model);
            out_printf(&out1, "CPC_CAP_ID=%s\n", cs->model_cap_id);
            out_printf(&out1, "CPC_SEQUENCE=%s\n", cs->sequence);
            out_printf(&out1, "CPC_PLANT=%s\n", cs->plant);
            out_printf(&out1, "CPC_MAX_PU=%u\n", (unsigned)cs->max_pu);
            out_printf(&out1, "CPC_CAP_RATING=%u\n", cs->cap_rating);
        }
        if (cs->has_v1_cpus) {
            out_printf(&out1, "CPC_CPU_CAPABILITY=%u\n", cs->cpu_capability);
            out_printf(&out1, "CPC_CPUS_TOTAL=%u\n",
                       (unsigned)cs->cpc_total_cpus);
            out_printf(&out1, "CPC_CPUS_CONFIGURED=%u\n",
                       (unsigned)cs->cpc_cfg_cpus);
            out_printf(&out1, "CPC_CPUS_STANDBY=%u\n",
                       (unsigned)cs->cpc_stby_cpus);
            out_printf(&out1, "CPC_CPUS_RESERVED=%u\n",
                       (unsigned)cs->cpc_rsv_cpus);
        }
        if (cs->has_lpar) {
            out_printf(&out1, "LPAR_NUMBER=%u\n", (unsigned)cs->lpar_num);
            out_printf(&out1, "LPAR_NAME=%s\n", cs->lpar_name);
            out_printf(&out1, "LPAR_CPUS_TOTAL=%u\n",
                       (unsigned)cs->lpar_total_cpus);
            out_printf(&out1, "LPAR_CPUS_CONFIGURED=%u\n",
                       (unsigned)cs->lpar_cfg_cpus);
            out_printf(&out1, "LPAR_CPUS_STANDBY=%u\n",
                       (unsigned)cs->lpar_stby_cpus);
            out_printf(&out1, "LPAR_CPUS_RESERVED=%u\n",
                       (unsigned)cs->lpar_rsv_cpus);
            out_printf(&out1, "LPAR_CPUS_DEDICATED=%u\n",
                       (unsigned)cs->lpar_ded_cpus);
            out_printf(&out1, "LPAR_CPUS_SHARED=%u\n",
                       (unsigned)cs->lpar_shr_cpus);
            out_printf(&out1, "LPAR_CAF=%u\n", cs->lpar_caf);
            out_printf(&out1, "LPAR_CAPPED=%u\n",
                       (cs->lpar_flags & 0x20u) ? 1u : 0u);
        }
        return;
    }
    if (cs->has_cpc) {
        out_printf(&out1, "%-14s %s %s-%s (cap %s, rating %u, maxpu %u)\n",
                   "cpc", cs->manufacturer, cs->type, cs->model,
                   cs->model_cap_id, cs->cap_rating, (unsigned)cs->max_pu);
        out_printf(&out1, "%-14s %s  plant %s  variety %s\n", "sequence",
                   cs->sequence, cs->plant, var);
    } else {
        out_printf(&out1, "%-14s %s\n", "variety", var);
    }
    if (cs->has_v1_cpus)
        out_printf(&out1, "%-14s %u total (%u cfg, %u stby, %u rsv)  cap %u\n",
                   "cpc cpus", (unsigned)cs->cpc_total_cpus,
                   (unsigned)cs->cpc_cfg_cpus, (unsigned)cs->cpc_stby_cpus,
                   (unsigned)cs->cpc_rsv_cpus, cs->cpu_capability);
    if (cs->has_lpar) {
        out_printf(&out1, "%-14s %s (#%u, caf %u%s)\n", "lpar", cs->lpar_name,
                   (unsigned)cs->lpar_num, cs->lpar_caf,
                   (cs->lpar_flags & 0x20u) ? ", capped" : "");
        out_printf(&out1,
                   "%-14s %u total (%u cfg, %u stby, %u rsv; %u ded, %u shr)\n",
                   "lpar cpus", (unsigned)cs->lpar_total_cpus,
                   (unsigned)cs->lpar_cfg_cpus, (unsigned)cs->lpar_stby_cpus,
                   (unsigned)cs->lpar_rsv_cpus, (unsigned)cs->lpar_ded_cpus,
                   (unsigned)cs->lpar_shr_cpus);
    }
}

/**
 * @brief The `sysinfo` builtin: show z/OS system identity, OMVS kernel
 *        resource metrics via `BPX4RMG`, per-process metrics via `BPX4GTH`,
 *        CPC/LPAR hardware info via `CSRSI`, and MVS system symbol
 *        substitution via `ASASYMBF` (z/OS only).
 *
 * Usage:
 *   sysinfo [-cprs] [-P pid] [-S template]
 *     -c           CPC and LPAR hardware info (CSRSI)
 *     -p           machine-parseable KEY=VALUE lines
 *     -r           OMVS resource monitor (BPX4RMG)
 *     -s           system identity ($ZOS_*)
 *     -P pid       process metrics via BPX4GTH (0 = current shell)
 *     -S template  substitute MVS system symbols via ASASYMBF
 *
 * @return 0 on success, 1 on service error, 2 for wrong usage.
 */
MVS_STATIC int builtin_sysinfo(int argc, char **argv) {
    bool parseable = false;
    bool want_csrsi = false;
    bool want_rmon = false;
    bool want_sys = false;
    bool want_proc = false;
    pid_t target_pid = 0;
    const char *sym_tmpl = nullptr;
    opt_state st = {.idx = 1};
    int c;
    while ((c = next_opt(argc, argv, &st, "cprsP:S:", "sysinfo")) != 0) {
        if (c < 0)
            return 2;
        if (c == 'c') {
            want_csrsi = true;
        } else if (c == 'p') {
            parseable = true;
        } else if (c == 'r') {
            want_rmon = true;
        } else if (c == 's') {
            want_sys = true;
        } else if (c == 'P') {
            char *end = nullptr;
            errno = 0;
            long v = strtol(st.arg, &end, 10);
            if (errno || !st.arg[0] || !end || *end != '\0' || v < 0 ||
                v > INT_MAX) {
                sh_warn("sysinfo: %s: invalid pid", st.arg);
                return 2;
            }
            target_pid = (pid_t)v;
            want_proc = true;
        } else if (c == 'S') {
            sym_tmpl = st.arg;
        }
    }
    if (st.idx < argc) {
        sh_warn("usage: sysinfo [-cprs] [-P pid] [-S template]");
        return 2;
    }
    if (!want_csrsi && !want_rmon && !want_sys && !want_proc && !sym_tmpl) {
        want_sys = true;
        want_rmon = true;
    }
    mvs_csrsi cs = {};
    if (want_csrsi && !sys_csrsi(&cs)) {
        sh_warn("sysinfo: csrsi: %s", strerror(errno));
        return 1;
    }
    mvs_rmon rm = {};
    if (want_rmon && !sys_rmon(&rm)) {
        sh_warn("sysinfo: resource monitor: %s", strerror(errno));
        return 1;
    }
    mvs_proc_info pi = {};
    if (want_proc && !sys_proc_info(target_pid, &pi)) {
        sh_warn("sysinfo: pid %ld: %s", (long)target_pid, strerror(errno));
        return 1;
    }
    char sym_out[4096] = {};
    if (sym_tmpl && sys_mvs_sym_subst(sym_tmpl, sym_out, sizeof sym_out) < 0) {
        sh_warn("sysinfo: symbol substitution: %s", strerror(errno));
        return 1;
    }
    bool printed = false;
    if (want_sys) {
        sysinfo_print_sys(parseable);
        printed = true;
    }
    if (want_csrsi) {
        if (printed && !parseable)
            out_puts(&out1, "\n");
        sysinfo_print_csrsi(&cs, parseable);
        printed = true;
    }
    if (want_rmon) {
        if (printed && !parseable)
            out_puts(&out1, "\n");
        sysinfo_print_rmon(&rm, parseable);
        printed = true;
    }
    if (want_proc) {
        if (printed && !parseable)
            out_puts(&out1, "\n");
        sysinfo_print_proc(&pi, parseable);
        printed = true;
    }
    if (sym_tmpl) {
        if (printed && !parseable)
            out_puts(&out1, "\n");
        if (parseable)
            out_printf(&out1, "SYMBOL=%s\n", sym_out);
        else
            out_printf(&out1, "%s\n", sym_out);
    }
    return 0;
}
