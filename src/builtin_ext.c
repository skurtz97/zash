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
#include "parser.h"
#include "sys.h"

/* ---- print ----------------------------------------------------------- */

/**
 * @brief The `print` builtin: `print [-nrR] [-u[fd]] [--] [arg ...]`.
 *
 * Writes its arguments separated by spaces and followed by a newline.
 * Backslash escapes are interpreted as by `echo` unless `-r` (or `-R`)
 * is given. `-n` suppresses the newline. `-u` selects a descriptor other
 * than standard output, and `-s` records the arguments on the history
 * as one command instead of writing them.  The co-process (`-p`) form
 * of the Korn shell is not provided.
 *
 * @return 0, 1 on a write error, 2 for a bad option or descriptor.
 */
UNITY_STATIC int builtin_print(int argc, char **argv) {
    bool newline = true;
    bool raw = false;
    bool to_hist = false;
    long fd = 1;
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; i++) {
        const char *a = argv[i];
        if (!a[1] || streq(a, "--")) {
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
            while (i < argc && streq(argv[i], "-n")) {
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
 * @brief Print every runnable `name` along PATH, in order (`whence -a`).
 * @return true if there was at least one.
 */
static bool whence_path_all(const char *name, bool verbose) {
    const char *path = var_get("PATH");
    bool found = false;
    for (const char *p = path; p;) {
        size_t dlen = strcspn(p, ":");
        strbuf sb;
        sb_init(&sb, &scratch);
        if (dlen) {
            sb_put(&sb, p, dlen);
            if (p[dlen - 1] != '/')
                sb_putc(&sb, '/');
        }
        sb_puts(&sb, name);
        const char *cand = sb_cstr(&sb);
        if (is_exec_file(cand)) {
            describe_line(name, cand, cand, verbose);
            found = true;
        }
        p = p[dlen] ? p + dlen + 1 : nullptr;
    }
    return found;
}

/**
 * @brief The `whence` builtin: `whence [-apv] name ...`.
 *
 * Without options it prints what `command -v` prints. `-v` gives the
 * descriptive form that `type` gives. `-p` searches PATH only, ignoring
 * aliases, keywords, functions and builtins. `-a` reports every match:
 * each of those that applies, then each runnable file along PATH.
 *
 * @return 0 if every name was found, otherwise non-zero.
 */
UNITY_STATIC int builtin_whence(int argc, char **argv) {
    bool verbose = false;
    bool path_only = false;
    bool all = false;
    opt_state st = {.idx = 1};
    int c;
    while ((c = next_opt(argc, argv, &st, "vpa", "whence")) != 0) {
        if (c < 0)
            return 2;
        if (c == 'v')
            verbose = true;
        else if (c == 'p')
            path_only = true;
        else
            all = true;
    }
    int status = 0;
    for (int i = st.idx; i < argc; i++) {
        const char *name = argv[i];
        if (!all && !path_only) {
            status |= describe_command(name, verbose, 0);
            continue;
        }
        bool found = false;
        if (!path_only) {
            cmdinfo ci;
            found = describe_in_shell(name, verbose, true, 0, &ci);
        }
        if (strchr(name, '/')) {
            if (is_exec_file(name)) {
                describe_line(name, name, name, verbose);
                found = true;
            }
        } else if (all) {
            found |= whence_path_all(name, verbose);
        } else {
            const char *path = var_get("PATH");
            const char *full = path_search(name, path ? path : "", true);
            if (full) {
                describe_line(name, full, full, verbose);
                found = true;
            }
        }
        if (!found) {
            if (verbose)
                sh_warn("%s: not found", name);
            status = 1;
        }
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
UNITY_STATIC int builtin_setvar(int argc, char **argv) {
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
UNITY_STATIC int builtin_typeset(int argc, char **argv) {
    unsigned on = streq(argv[0], "integer") ? V_INTEGER : 0;
    unsigned off = 0;
    int width = -1;
    int base = -1;
    bool fn_mode = streq(argv[0], "autoload") || streq(argv[0], "functions");
    bool fn_names_only = false;
    bool fn_autoload = streq(argv[0], "autoload");
    bool fn_trace = false;
    bool fn_clear_trace = false;
    int i = 1;
    for (; i < argc && (argv[i][0] == '-' || argv[i][0] == '+') && argv[i][1];
         i++) {
        if (streq(argv[i], "--")) {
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
UNITY_STATIC int builtin_let(int argc, char **argv) {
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
 * @param pid  Target process ID, or 0 for the current shell.
 * @param hard Whether to show the hard limit rather than the soft one.
 * @param all  True when printing as part of `ulimit -a`.
 * @return true on success, false if an error was reported.
 */
static bool limit_print(const limit *l, pid_t pid, bool hard, bool all) {
    struct rlimit rl = {};
    if (sys_prlimit(pid, l->resource, nullptr, &rl) < 0) {
        if (!all || errno == ESRCH || errno == EPERM || errno == ENOSYS) {
            sh_warn("ulimit: %s", strerror(errno));
            return false;
        }
        out_puts(&out1, "unknown\n");
        return true;
    }
    rlim_t v = hard ? rl.rlim_max : rl.rlim_cur;
    if (v == RLIM_INFINITY)
        out_puts(&out1, "unlimited\n");
    else
        out_printf(&out1, "%llu\n", (unsigned long long)(v / l->scale));
    return true;
}

/**
 * @brief The `ulimit` builtin:
 *        `ulimit [-HSa] [-P pid] [-cdflmnstuvM] [limit]`.
 *
 * Shows or sets a resource limit of the shell (inherited by the commands
 * it runs), or of another process when `-P pid` is given.  The default
 * resource is the file size limit, `-f`.  `limit` is a number in the
 * resource's unit or the word `unlimited`.  Setting changes both the hard
 * and the soft limit unless `-H` or `-S` chooses one. A query reports the
 * soft limit unless `-H` is given.
 *
 * @return 0, 1 if the limit could not be queried or set, 2 for wrong usage.
 */
UNITY_STATIC int builtin_ulimit(int argc, char **argv) {
    bool hard = false;
    bool soft = false;
    bool all = false;
    pid_t target_pid = 0;
    const limit *l = nullptr;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (streq(argv[i], "--")) {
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
            } else if (*p == 'P') {
                const char *arg = p[1] ? p + 1 : nullptr;
                if (!arg) {
                    if (i + 1 >= argc) {
                        sh_warn("ulimit: -P: option requires an argument");
                        return 2;
                    }
                    arg = argv[++i];
                }
                long pv = 0;
                if (!parse_long(arg, &pv) || pv < 0 || (long)(pid_t)pv != pv) {
                    sh_warn("ulimit: %s: bad pid", arg);
                    return 2;
                }
                target_pid = (pid_t)pv;
                break;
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
        if (target_pid != 0) {
            struct rlimit probe = {};
            if (sys_prlimit(target_pid, limits[0].resource, nullptr, &probe) <
                    0 &&
                (errno == ESRCH || errno == EPERM || errno == ENOSYS)) {
                sh_warn("ulimit: %s", strerror(errno));
                return 1;
            }
        }
        for (size_t k = 0; k < ARRAY_LEN(limits); k++) {
            const limit *e = &limits[k];
            if (e->unit)
                out_printf(&out1, "%-20s (%s, -%c) ", e->name, e->unit, e->opt);
            else
                out_printf(&out1, "%-20s (-%c) ", e->name, e->opt);
            if (!limit_print(e, target_pid, hard && !soft, true))
                return 1;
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
    if (i >= argc)
        return limit_print(l, target_pid, hard && !soft, false) ? 0 : 1;
    rlim_t v;
    if (streq(argv[i], "unlimited")) {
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
    struct rlimit rl = {};
    if (hard != soft &&
        sys_prlimit(target_pid, l->resource, nullptr, &rl) < 0) {
        sh_warn("ulimit: %s", strerror(errno));
        return 1;
    }
    if (hard || !soft)
        rl.rlim_max = v;
    if (soft || !hard)
        rl.rlim_cur = v;
    if (sys_prlimit(target_pid, l->resource, &rl, nullptr) < 0) {
        sh_warn("ulimit: %s", strerror(errno));
        return 1;
    }
    return 0;
}
