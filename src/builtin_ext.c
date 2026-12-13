/**
 * @file builtin_ext.c
 * @brief Builtins that are extensions to POSIX `sh`.
 *
 * From the Korn shell (and so familiar to users of the z/OS `/bin/sh`):
 * `print`, `whence`, `typeset`, `integer` and `let`.  From FreeBSD `sh`:
 * `setvar` and `ulimit`.
 *
 * Each of these is only a row in the builtin table. A script that does
 * not call them is unaffected by their existence.
 */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include "exec.h"
#include "var.h"
#include "expand.h"
#include "interact.h"
#include "sys.h"

/* ---- print ----------------------------------------------------------- */

/**
 * @brief The `print` builtin: `print [-nrR] [-u[fd]] [--] [arg ...]`.
 *
 * Writes its arguments separated by spaces and followed by a newline.
 * Backslash escapes are interpreted as by `echo` unless `-r` (or `-R`)
 * is given. `-n` suppresses the newline. `-u` selects a descriptor other
 * than standard output.  The co-process (`-p`) and history (`-s`) forms
 * of the Korn shell are not provided.
 *
 * @return 0, 1 on a write error, 2 for a bad option or descriptor.
 */
int builtin_print(int argc, char **argv) {
    bool newline = true;
    bool raw = false;
    bool to_hist = false;
    long fd = 1;
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; i++) {
        const char *a = argv[i];
        if (!a[1] || !strcmp(a, "--")) {
            i++;
            break;
        }
        bool stop = false;
        for (const char *p = a + 1; *p; p++) {
            if (*p == 'n') {
                newline = false;
            } else if (*p == 'r') {
                raw = true;
            } else if (*p == 'R') {
                raw = stop = true;
            } else if (*p == 's') {
                to_hist = true;
            } else if (*p == 'u') {
                const char *num = p[1] ? p + 1 : i + 1 < argc ? argv[++i] : "";
                if (!parse_long(num, &fd) || fd < 0 || fd >= SYS_NFD) {
                    sh_warn("print: -u: bad file descriptor");
                    return 2;
                }
                break;
            } else {
                sh_warn("print: -%c: bad option", *p);
                return 2;
            }
        }
        if (stop) { /* after -R only -n is still an option */
            i++;
            while (i < argc && !strcmp(argv[i], "-n")) {
                newline = false;
                i++;
            }
            break;
        }
    }

    char buf[256];
    output other = {buf, 0, sizeof buf, (int)fd, 0};
    output mem = {.fd = OUT_MEM};
    output *o = to_hist ? &mem : fd == 1 ? &out1 : fd == 2 ? &out2 : &other;
    if (o == &other && fcntl((int)fd, F_GETFD) == -1) {
        sh_warn("print: -u: bad file descriptor");
        return 2;
    }
    for (int first = i; i < argc; i++) {
        if (i > first)
            out_putc(o, ' ');
        if (raw) {
            out_puts(o, argv[i]);
        } else if (!out_escaped(o, argv[i], true)) {
            newline = false; /* \c */
            break;
        }
    }
    if (to_hist) {
        if (opt.interactive && mem.len > 0) {
            out_write(&mem, "", 1);
            size_t len = mem.len - 1;
            while (len > 0 && mem.buf[len - 1] == '\n')
                len--;
            mem.buf[len] = '\0';
            hist_add(mem.buf, len, false);
        }
        free(mem.buf);
        return 0;
    }
    if (newline)
        out_putc(o, '\n');
    if (o != &out1) {
        out_flush(o);
        if (o->err && o->err != EPIPE) {
            sh_warn("print: write error: %s", strerror(o->err));
            o->err = 0;
            return 1;
        }
        o->err = 0;
    }
    return 0;
}

/* ---- whence ---------------------------------------------------------- */

/**
 * @brief The `whence` builtin: `whence [-pv] name ...`.
 *
 * Without options it prints what `command -v` prints. `-v` gives the
 * descriptive form that `type` gives. `-p` searches PATH only, ignoring
 * aliases, functions and builtins.
 *
 * @return 0 if every name was found, otherwise non-zero.
 */
int builtin_whence(int argc, char **argv) {
    bool verbose = false;
    bool path_only = false;
    bool all = false;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        for (const char *p = argv[i] + 1; *p; p++) {
            if (*p == 'v') {
                verbose = true;
            } else if (*p == 'p') {
                path_only = true;
            } else if (*p == 'a') {
                all = true;
            } else {
                sh_warn("whence: -%c: bad option", *p);
                return 2;
            }
        }
    }
    int status = 0;
    for (; i < argc; i++) {
        if (all) {
            bool found = false;
            if (!path_only) {
                cmdinfo ci;
                find_command(argv[i], &ci, 0);
                if (ci.kind == C_BUILTIN || ci.kind == C_FUNC) {
                    describe_command(argv[i], verbose, 0);
                    found = true;
                }
            }
            const char *path = var_get("PATH");
            if (strchr(argv[i], '/')) {
                struct stat st;
                if (stat(argv[i], &st) == 0 && S_ISREG(st.st_mode) &&
                    access(argv[i], X_OK) == 0) {
                    if (verbose)
                        out_printf(&out1, "%s is %s\n", argv[i], argv[i]);
                    else
                        out_printf(&out1, "%s\n", argv[i]);
                    found = true;
                }
            } else if (path) {
                for (const char *p = path;;) {
                    size_t dlen = strcspn(p, ":");
                    strbuf sb;
                    sb_init(&sb, &scratch);
                    if (dlen) {
                        sb_put(&sb, p, dlen);
                        if (p[dlen - 1] != '/')
                            sb_putc(&sb, '/');
                    }
                    sb_puts(&sb, argv[i]);
                    const char *cand = sb_cstr(&sb);
                    struct stat st;
                    if (stat(cand, &st) == 0 && S_ISREG(st.st_mode) &&
                        access(cand, X_OK) == 0) {
                        if (verbose)
                            out_printf(&out1, "%s is %s\n", argv[i], cand);
                        else
                            out_printf(&out1, "%s\n", cand);
                        found = true;
                    }
                    if (!p[dlen])
                        break;
                    p += dlen + 1;
                }
            }
            if (!found) {
                if (verbose)
                    sh_warn("%s: not found", argv[i]);
                status = 1;
            }
            continue;
        }
        if (!path_only) {
            status |= describe_command(argv[i], verbose, 0);
            continue;
        }
        const char *path = var_get("PATH");
        const char *full = nullptr;
        if (strchr(argv[i], '/')) {
            struct stat st;
            if (stat(argv[i], &st) == 0 && S_ISREG(st.st_mode) &&
                access(argv[i], X_OK) == 0)
                full = argv[i];
        } else {
            full = path_search(argv[i], path ? path : "", true);
        }
        if (full)
            out_printf(&out1, "%s\n", full);
        else
            status = 1;
    }
    return status;
}

/* ---- setvar ---------------------------------------------------------- */

/**
 * @brief The `setvar` builtin (FreeBSD): `setvar name value`.
 *
 * Assigns to the variable whose name is the first argument.  This is the
 * safe replacement for `eval "$1=\$2"`: the name is checked, the value is
 * never parsed as shell text, and no parsing happens at all.
 *
 * @return 0, 2 for wrong usage or a bad name.
 */
int builtin_setvar(int argc, char **argv) {
    if (argc != 3) {
        sh_warn("setvar: usage: setvar name value");
        return 2;
    }
    if (!is_name(argv[1])) {
        sh_warn("setvar: %s: bad variable name", argv[1]);
        return 2;
    }
    var_set(argv[1], argv[2], 0);
    return 0;
}

/* ---- typeset --------------------------------------------------------- */

/**
 * @brief The `typeset` builtin: `typeset [-irx] [+ix] [name[=value] ...]`.
 *
 * Gives variables attributes: `-x` exported, `-r` read-only, `-i`
 * integer (every value assigned is evaluated as an arithmetic
 * expression).  `+x` and `+i` remove an attribute.  Inside a function the
 * named variables become local to it, as with `local`.  With no names,
 * the variables that have the given attributes are listed.
 *
 * `integer` is `typeset -i`.
 *
 * @return 0, 1 for a bad name, 2 for a bad option.
 */
int builtin_typeset(int argc, char **argv) {
    unsigned on = !strcmp(argv[0], "integer") ? V_INTEGER : 0;
    unsigned off = 0;
    int width = -1;
    int base = -1;
    bool fn_mode =
        !strcmp(argv[0], "autoload") || !strcmp(argv[0], "functions");
    bool fn_names_only = false;
    bool fn_autoload = !strcmp(argv[0], "autoload");
    bool fn_trace = false;
    bool fn_clear_trace = false;
    int i = 1;
    for (; i < argc && (argv[i][0] == '-' || argv[i][0] == '+') && argv[i][1];
         i++) {
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        bool plus = argv[i][0] == '+';
        for (const char *p = argv[i] + 1; *p; p++) {
            if (*p == 'f') {
                fn_mode = true;
                if (plus)
                    fn_names_only = true;
                continue;
            }
            if (fn_mode) {
                if (*p == 'u' && !plus) {
                    fn_autoload = true;
                    continue;
                }
                if (*p == 't') {
                    if (plus)
                        fn_clear_trace = true;
                    else
                        fn_trace = true;
                    continue;
                }
                sh_warn("%s: %c%c: bad option", argv[0], argv[i][0], *p);
                return 2;
            }
            unsigned f = *p == 'x'   ? V_EXPORT
                         : *p == 'i' ? V_INTEGER
                         : *p == 'r' ? V_READONLY
                         : *p == 'u' ? V_UPPER
                         : *p == 'l' ? V_LOWER
                         : *p == 'L' ? V_LJUST
                         : *p == 'R' ? V_RJUST
                         : *p == 'Z' ? V_ZFILL
                         : *p == 't' ? V_TAG
                                     : 0;
            if (!f || (plus && (f & V_READONLY))) {
                sh_warn("%s: %c%c: bad option", argv[0], argv[i][0], *p);
                return 2;
            }
            if (plus)
                off |= f;
            else
                on |= f;
            if (!plus && f == V_INTEGER) {
                const char *n = p + 1;
                if (*n && isdigit((unsigned char)*n)) {
                    long b;
                    if (!parse_long(n, &b) || b < 2 || b > 64) {
                        sh_warn("%s: -i: %s: bad base", argv[0], n);
                        return 2;
                    }
                    base = (int)b;
                    break;
                }
                if (!*n && i + 1 < argc &&
                    isdigit((unsigned char)*argv[i + 1])) {
                    long b;
                    if (!parse_long(argv[i + 1], &b) || b < 2 || b > 64) {
                        sh_warn("%s: -i: %s: bad base", argv[0], argv[i + 1]);
                        return 2;
                    }
                    base = (int)b;
                    i++;
                    break;
                }
            }
            if (!plus && (f & (V_LJUST | V_RJUST | V_ZFILL))) {
                const char *n = p + 1; /* -L5, -L 5, or omitted (0 = auto) */
                if (*n && isdigit((unsigned char)*n)) {
                    long w;
                    if (!parse_long(n, &w) || w < 0 || w > 1000000) {
                        sh_warn("%s: -%c: %s: bad field width", argv[0], *p, n);
                        return 2;
                    }
                    width = (int)w;
                    break;
                }
                if (!*n && i + 1 < argc &&
                    isdigit((unsigned char)*argv[i + 1])) {
                    long w;
                    if (!parse_long(argv[i + 1], &w) || w < 0 || w > 1000000) {
                        sh_warn("%s: -%c: %s: bad field width", argv[0], *p,
                                argv[i + 1]);
                        return 2;
                    }
                    width = (int)w;
                    i++;
                    break;
                }
                if (width < 0)
                    width = 0;
            }
        }
    }
    if (fn_mode) {
        if (fn_autoload || fn_trace || fn_clear_trace) {
            forkless_need_fork(); /* the function table is not put back */
            int status = 0;
            for (; i < argc; i++) {
                if (!is_name(argv[i])) {
                    sh_warn("%s: %s: bad function name", argv[0], argv[i]);
                    return 1;
                }
                if (!func_set_attr(argv[i], fn_autoload, fn_trace,
                                   fn_clear_trace))
                    status = 1;
            }
            return status;
        }
        if (i >= argc)
            return func_print(nullptr, fn_names_only);
        int status = 0;
        for (; i < argc; i++)
            status |= func_print(argv[i], fn_names_only);
        return status;
    }
    if ((on & V_INTEGER) && (on & (V_LJUST | V_RJUST | V_ZFILL))) {
        sh_warn("%s: -i cannot be combined with -L, -R or -Z", argv[0]);
        return 2;
    }
    if (i >= argc) {
        var_print_all(on, on & V_EXPORT     ? "export "
                          : on & V_READONLY ? "readonly "
                          : on & V_INTEGER  ? "integer "
                          : on & V_UPPER    ? "uppercase "
                          : on & V_LOWER    ? "lowercase "
                          : on & V_LJUST    ? "left justified "
                          : on & V_RJUST    ? "right justified "
                          : on & V_ZFILL    ? "zerofill "
                          : on & V_TAG      ? "tagged "
                                            : "");
        return 0;
    }
    for (; i < argc; i++) {
        const char *arg = argv[i];
        size_t nlen = name_len(arg);
        if (!nlen || (arg[nlen] && arg[nlen] != '=')) {
            sh_warn("%s: %s: bad variable name", argv[0], arg);
            return 1;
        }
        const char *name = arena_strndup(&scratch, arg, nlen);
        if (func_depth)
            var_make_local(name);
        /* Attributes first, so that -i applies to this very value; but
         * read-only last, or the value could not be assigned. */
        if (on & ~V_READONLY)
            var_set_flags(name, on & ~V_READONLY);
        if (on & (V_LJUST | V_RJUST | V_ZFILL))
            var_set_width(name, width >= 0 ? width : 0);
        if ((on & V_INTEGER) && base >= 0)
            var_set_base(name, base);
        if (off) {
            var_clear_flags(name, off);
            if (off & V_INTEGER)
                var_set_base(name, 0);
        }
        if (arg[nlen])
            var_set_n(arg, nlen, arg + nlen + 1, 0);
        if (on & V_READONLY)
            var_set_flags(name, V_READONLY);
    }
    return 0;
}

/* ---- let ------------------------------------------------------------- */

/**
 * @brief The `let` builtin: `let expression ...`.
 *
 * Evaluates each argument as an arithmetic expression.
 *
 * @return 0 if the last expression is non-zero, 1 if it is zero, 2 if
 *         there are no arguments.
 */
int builtin_let(int argc, char **argv) {
    if (argc < 2) {
        sh_warn("let: expression expected");
        return 2;
    }
    intmax_t v = 0;
    for (int i = 1; i < argc; i++)
        v = arith_eval(argv[i]);
    return v == 0;
}

/* ---- ulimit ---------------------------------------------------------- */

/** @brief One resource `ulimit` knows about. */
typedef struct limit {
    char opt;         /**< Option letter. */
    int resource;     /**< RLIMIT_* value. */
    const char *name; /**< Description for `ulimit -a`. */
    const char *unit; /**< Unit name for `ulimit -a`, or nullptr. */
    unsigned scale;   /**< Bytes (or items) per unit shown to the user. */
} limit;

static const limit limits[] = {
#ifdef RLIMIT_CORE
    {'c', RLIMIT_CORE, "core file size", "512-blocks", 512},
#endif
#ifdef RLIMIT_DATA
    {'d', RLIMIT_DATA, "data seg size", "kbytes", 1024},
#endif
    {'f', RLIMIT_FSIZE, "file size", "512-blocks", 512},
#ifdef RLIMIT_MEMLOCK
    {'l', RLIMIT_MEMLOCK, "locked memory", "kbytes", 1024},
#endif
#ifdef RLIMIT_RSS
    {'m', RLIMIT_RSS, "max memory size", "kbytes", 1024},
#endif
#ifdef RLIMIT_NOFILE
    {'n', RLIMIT_NOFILE, "open files", nullptr, 1},
#endif
#ifdef RLIMIT_STACK
    {'s', RLIMIT_STACK, "stack size", "kbytes", 1024},
#endif
#ifdef RLIMIT_CPU
    {'t', RLIMIT_CPU, "cpu time", "seconds", 1},
#endif
#ifdef RLIMIT_NPROC
    {'u', RLIMIT_NPROC, "max user processes", nullptr, 1},
#endif
#ifdef RLIMIT_AS
    {'v', RLIMIT_AS, "virtual memory", "kbytes", 1024},
#endif
#ifdef RLIMIT_MEMLIMIT /* z/OS: storage above the 2 GB bar (MEMLIMIT) */
    {'M', RLIMIT_MEMLIMIT, "memory above the bar", "mbytes", 1048576},
#endif
};

/**
 * @brief Print one limit value, or "unlimited".
 * @param l    The resource.
 * @param hard Whether to show the hard limit rather than the soft one.
 */
static void limit_print(const limit *l, bool hard) {
    struct rlimit rl;
    if (getrlimit(l->resource, &rl) < 0) {
        out_puts(&out1, "unknown\n");
        return;
    }
    rlim_t v = hard ? rl.rlim_max : rl.rlim_cur;
    if (v == RLIM_INFINITY)
        out_puts(&out1, "unlimited\n");
    else
        out_printf(&out1, "%llu\n", (unsigned long long)(v / l->scale));
}

/**
 * @brief The `ulimit` builtin: `ulimit [-HSa] [-cdflmnstuv] [limit]`.
 *
 * Shows or sets a resource limit of the shell (inherited by the commands
 * it runs).  The default resource is the file size limit, `-f`.  `limit`
 * is a number in the resource's unit or the word `unlimited`.  Setting
 * changes both the hard and the soft limit unless `-H` or `-S` chooses
 * one. A query reports the soft limit unless `-H` is given.
 *
 * @return 0, 1 if the limit could not be set, 2 for wrong usage.
 */
int builtin_ulimit(int argc, char **argv) {
    bool hard = false;
    bool soft = false;
    bool all = false;
    const limit *l = nullptr;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        for (const char *p = argv[i] + 1; *p; p++) {
            if (*p == 'H') {
                hard = true;
            } else if (*p == 'S') {
                soft = true;
            } else if (*p == 'a') {
                all = true;
            } else {
                const limit *found = nullptr;
                for (size_t k = 0; k < ARRAY_LEN(limits); k++) {
                    if (limits[k].opt == *p)
                        found = &limits[k];
                }
                if (!found) {
                    sh_warn("ulimit: -%c: bad option", *p);
                    return 2;
                }
                l = found;
            }
        }
    }
    if (all) {
        for (size_t k = 0; k < ARRAY_LEN(limits); k++) {
            const limit *e = &limits[k];
            if (e->unit)
                out_printf(&out1, "%-20s (%s, -%c) ", e->name, e->unit, e->opt);
            else
                out_printf(&out1, "%-20s (-%c) ", e->name, e->opt);
            limit_print(e, hard && !soft);
        }
        return 0;
    }
    if (!l) {
        for (size_t k = 0; k < ARRAY_LEN(limits); k++) {
            if (limits[k].opt == 'f')
                l = &limits[k];
        }
    }
    if (!l) {
        /* Built without RLIMIT_FSIZE: there is no default resource. */
        sh_warn("ulimit: -f: not supported here");
        return 1;
    }
    if (i >= argc) {
        limit_print(l, hard && !soft);
        return 0;
    }
    struct rlimit rl;
    if (getrlimit(l->resource, &rl) < 0) {
        sh_warn("ulimit: %s", strerror(errno));
        return 1;
    }
    rlim_t v;
    if (!strcmp(argv[i], "unlimited")) {
        v = RLIM_INFINITY;
    } else {
        char *end;
        errno = 0;
        unsigned long long n = strtoull(argv[i], &end, 10);
        if (errno || *end || end == argv[i] || argv[i][0] == '-') {
            sh_warn("ulimit: %s: bad limit", argv[i]);
            return 2;
        }
        /* n * scale may not wrap, and may not quietly mean "unlimited". */
        if (n > RLIM_INFINITY / l->scale || n * l->scale == RLIM_INFINITY) {
            sh_warn("ulimit: %s: limit out of range", argv[i]);
            return 1;
        }
        v = (rlim_t)n * (rlim_t)l->scale;
    }
    if (hard || !soft)
        rl.rlim_max = v;
    if (soft || !hard)
        rl.rlim_cur = v;
    if (setrlimit(l->resource, &rl) < 0) {
        sh_warn("ulimit: %s", strerror(errno));
        return 1;
    }
    return 0;
}

/* ---- z/OS builtins: tag, alloc, free ---------------------------------- */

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
int builtin_tag(int argc, char **argv) {
    char mode = 'p';
    bool quiet = false;
    int fd_arg = -1;
    const char *codeset = nullptr;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        for (const char *p = argv[i] + 1; *p; p++) {
            if (strchr("ptmbr", *p)) {
                mode = *p;
            } else if (*p == 'q') {
                quiet = true;
            } else if (*p == 'c') {
                codeset = p[1] ? p + 1 : (i + 1 < argc ? argv[++i] : nullptr);
                if (!codeset) {
                    sh_warn("tag: -c: code set required");
                    return 2;
                }
                break;
            } else if (*p == 'u') {
                const char *s =
                    p[1] ? p + 1 : (i + 1 < argc ? argv[++i] : nullptr);
                long v = -1;
                if (!s || !parse_long(s, &v) || v < 0 || v > INT_MAX) {
                    sh_warn("tag: -u: bad file descriptor");
                    return 2;
                }
                fd_arg = (int)v;
                break;
            } else {
                sh_warn("tag: -%c: bad option", *p);
                return 2;
            }
        }
    }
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

static void dd_probe_cb(const char *name, char type, void *arg) {
    (void)type;
    dd_probe *p = arg;
    if (!strcmp(name, p->want))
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
 * @param verb  "alloc" or "free".
 * @param argc  Argument count.
 * @param argv  Arguments. argv[1..] are the request's keywords.
 * @return 0, or 1 if BPXWDYN failed (its message is printed).
 */
static int dynalloc(const char *verb, const char *extra_dd, int argc,
                    char **argv) {
    if (argc < 1) {
        sh_warn("usage: %s keyword...  (BPXWDYN syntax, e.g. %s)", verb,
                verb[0] == 'a' ? "alloc dd(in) da('sys1.maclib') shr"
                               : "free dd(in)");
        return 2;
    }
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
int builtin_alloc(int argc, char **argv) {
    if (argc >= 2 && (!strcmp(argv[1], "-q") || !strcmp(argv[1], "-p"))) {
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
    if (argc >= 2 && !strcmp(argv[1], "-v")) {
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
    forkless_need_fork();
    return dynalloc("alloc", nullptr, argc - 1, argv + 1);
}

/**
 * @brief The `free` builtin: release a dynamic allocation (z/OS only).
 */
int builtin_free(int argc, char **argv) {
    return dynalloc("free", nullptr, argc - 1, argv + 1);
}

/** @brief Shell-quote argv[0..argc-1] into @p sb for eval_string(). */
static void quote_argv(strbuf *sb, int argc, char **argv) {
    for (int i = 0; i < argc; i++) {
        if (i > 0)
            sb_putc(sb, ' ');
        sb_putc(sb, '\'');
        for (const char *p = argv[i]; *p; p++) {
            if (*p == '\'')
                sb_puts(sb, "'\\''");
            else
                sb_putc(sb, *p);
        }
        sb_putc(sb, '\'');
    }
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
int builtin_withdd(int argc, char **argv) {
    static constexpr int WITHDD_MAX = 16;
    int sep = 0;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--")) {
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
        if (!strcmp(val, "dummy") || !strcmp(val, "DUMMY")) {
            snprintf(req, sizeof req, "alloc dd(%s) dummy", dds[nalloc]);
        } else if (!strncmp(val, "path:", 5)) {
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

    strbuf cmd;
    arena_marker mark = arena_mark(&scratch);
    sb_init(&cmd, &scratch);
    quote_argv(&cmd, argc - (sep + 1), argv + sep + 1);
    const char *cmd_str = sb_cstr(&cmd);

    jmploc jl;
    jmploc *volatile prev = exc_handler;
    volatile int rc = 0;
    volatile int caught = 0;
    exc_catch(&jl);
    if ((caught = setjmp(jl.buf)) == 0)
        rc = eval_string(cmd_str, 0);
    exc_handler = prev;
    arena_release(&scratch, mark);
    free_dd_list(dds, nalloc);
    if (caught)
        exc_raise(caught);
    return rc;
}

/** @brief Check every colon-separated dataset in a STEPLIB string. */
static int check_steplib_str(const char *val) {
    if (!val || !*val || !strcmp(val, "NONE") || !strcmp(val, "none"))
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
int builtin_steplib(int argc, char **argv) {
    if (argc == 1) {
        const char *cur = var_get("STEPLIB");
        out_printf(&out1, "%s\n", cur ? cur : "(unset)");
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "-c"))
        return check_steplib_str(var_get("STEPLIB"));
    if (argc >= 4 && !strcmp(argv[2], "--")) {
        const char *val = argv[1];
        (void)check_steplib_str(val);
        varscope vs;
        scope_push(&vs, false, false);
        var_save(var_find("STEPLIB", 7, true), var_scope);
        var_set_n("STEPLIB", 7, val, V_EXPORT);

        strbuf cmd;
        arena_marker mark = arena_mark(&scratch);
        sb_init(&cmd, &scratch);
        quote_argv(&cmd, argc - 3, argv + 3);
        const char *cmd_str = sb_cstr(&cmd);

        jmploc jl;
        jmploc *volatile prev = exc_handler;
        volatile int rc = 0;
        volatile int caught = 0;
        exc_catch(&jl);
        if ((caught = setjmp(jl.buf)) == 0)
            rc = eval_string(cmd_str, 0);
        exc_handler = prev;
        arena_release(&scratch, mark);
        scope_pop();
        if (caught)
            exc_raise(caught);
        return rc;
    }
    sh_warn("usage: steplib [-c | VALUE -- command [args...]]");
    return 2;
}

static void vsam_print_rec(const char *rec, size_t len, void *ctx) {
    (void)ctx;
    out_write(&out1, rec, len);
    if (len == 0 || rec[len - 1] != '\n')
        out_putc(&out1, '\n');
}

/**
 * @brief The `vsam` builtin: lightweight keyed lookup, prefix scan, and
 *        record count on VSAM clusters (KSDS/ESDS/RRDS).
 *
 *   vsam get   DSN KEY        exact keyed lookup (__KEY_EQ)
 *   vsam scan  DSN [PREFIX]   prefix or full scan (__KEY_GE)
 *   vsam count DSN            count records in cluster
 */
int builtin_vsam(int argc, char **argv) {
    if (argc < 3) {
        sh_warn("usage: vsam get DSN KEY | scan DSN [PREFIX] | count DSN");
        return 2;
    }
    vsam_op op;
    const char *key = nullptr;
    if (!strcmp(argv[1], "get")) {
        if (argc != 4) {
            sh_warn("usage: vsam get DSN KEY");
            return 2;
        }
        op = VSAM_GET;
        key = argv[3];
    } else if (!strcmp(argv[1], "scan")) {
        if (argc > 4) {
            sh_warn("usage: vsam scan DSN [PREFIX]");
            return 2;
        }
        op = VSAM_SCAN;
        key = argc == 4 ? argv[3] : nullptr;
    } else if (!strcmp(argv[1], "count")) {
        if (argc != 3) {
            sh_warn("usage: vsam count DSN");
            return 2;
        }
        op = VSAM_COUNT;
    } else {
        sh_warn("vsam: %s: unknown subcommand (expected get, scan, or count)",
                argv[1]);
        return 2;
    }
    char path[64];
    const char *raw = argv[2];
    if (mvs_is_path(raw)) {
        snprintf(path, sizeof path, "%s", raw);
    } else {
        int n = snprintf(path, sizeof path, "//'%s'", raw);
        if (n <= 0 || (size_t)n >= sizeof path) {
            sh_warn("vsam: %s: data set name too long", raw);
            return 2;
        }
    }
    size_t count = 0;
    char err[160] = "";
    int rc = sys_vsam(op, path, key, vsam_print_rec, nullptr, &count, err,
                      sizeof err);
    if (rc < 0) {
        sh_warn("vsam: %s", err);
        return 2;
    }
    if (op == VSAM_COUNT)
        out_printf(&out1, "%zu\n", count);
    return rc;
}
