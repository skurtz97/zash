/**
 * @file builtin.c
 * @brief The builtin commands of POSIX `sh`, and the builtin table.
 *
 * A builtin writes to #out1 and #out2 and never to a file descriptor, so
 * that its output can be captured or piped without a process.  It reports
 * problems with sh_warn() and returns a status. Only the special builtins
 * raise errors.
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/times.h>
#include <unistd.h>

#include "exec.h"
#include "var.h"
#include "sys.h"
#include "parser.h"
#include "interact.h"
#include "vector.h"

/* ---- trivial ones ---------------------------------------------------- */

/**
 * @brief The `:` and `true` builtins.
 *
 * `:` stays a special builtin. Neither writes anything at all, which is
 * the strongest form of output-only, so `( : )` needs no process of its
 * own. That is the shape of `while ... ; do ( : ); done`, the subshell row
 * that cost 4.7 ms a turn on z/OS against ksh88's zero.
 */
static int b_true([[maybe_unused]] int argc, [[maybe_unused]] char **argv) {
    return 0;
}

/**
 * @brief The `false` builtin.
 */
static int b_false([[maybe_unused]] int argc, [[maybe_unused]] char **argv) {
    return 1;
}

/**
 * @brief The `echo` builtin.
 *
 * XSI behaviour: backslash escapes are interpreted and `-n` suppresses
 * the newline.  Use `printf` or `print -r` for exact output.
 */
static int b_echo(int argc, char **argv) {
    int i = 1;
    bool newline = true;
    if (i < argc && streq(argv[i], "-n")) {
        newline = false;
        i++;
    }
    for (int first = i; i < argc; i++) {
        if (i > first)
            out_putc(&out1, ' ');
        if (!out_escaped(&out1, argv[i], true))
            return 0; /* \c: stop, no newline */
    }
    if (newline)
        out_putc(&out1, '\n');
    return 0;
}

/* ---- control flow ---------------------------------------------------- */

/**
 * @brief Parse the optional count of `break`, `continue`, `shift` and friends.
 * @param argc Argument count.
 * @param argv Arguments.
 * @param dflt Value when no count is given.
 * @return The count. A bad or negative one raises an error.
 */
static long count_arg(int argc, char **argv, long dflt) {
    int i = 1;
    if (i < argc && streq(argv[i], "--"))
        i++;
    if (i >= argc)
        return dflt;
    /* POSIX: an unsigned decimal integer, so not "+1" or " 1" either. */
    long n;
    const char *a = argv[i];
    if (!is_digit(*a) || a[strspn(a, "0123456789")] || !parse_long(a, &n))
        sh_error("%s: %s: bad number", argv[0], a);
    return n;
}

/**
 * @brief The `exit` builtin: `exit [n]`.
 *
 * An interactive shell with stopped jobs refuses once.
 */
static int b_exit(int argc, char **argv) {
    /* Leaving would orphan stopped jobs: say so once, then let it happen. */
    static bool warned;
    if (opt.interactive && !in_subshell && !warned && jobs_stopped()) {
        warned = true;
        sh_warn("there are stopped jobs");
        return 1;
    }
    /* In a trap action, a bare `exit` uses the status from before it. */
    int dflt = trap_status >= 0 ? trap_status : exitstatus;
    exitstatus = (int)(count_arg(argc, argv, dflt) & 0xff);
    exc_raise(EXC_EXIT);
}

/**
 * @brief The `return` builtin: `return [n]`, valid in a function or `.` file.
 */
static int b_return(int argc, char **argv) {
    int status = (int)(count_arg(argc, argv, exitstatus) & 0xff);
    if (!func_depth && !dot_depth) {
        exitstatus = status;
        exc_raise(EXC_EXIT);
    }
    skip_kind = SKIP_RETURN;
    return status;
}

/**
 * @brief Common part of `break` and `continue`: start leaving `n` loop levels.
 */
static int loop_skip(int argc, char **argv, skip_type kind) {
    long n = count_arg(argc, argv, 1);
    if (n < 1)
        sh_error("%s: %s: bad number", argv[0], argv[1]);
    if (loop_depth) {
        skip_kind = kind;
        skip_count = n > loop_depth ? loop_depth : (int)n;
    }
    return 0;
}

/**
 * @brief The `break` builtin.
 */
static int b_break(int argc, char **argv) {
    return loop_skip(argc, argv, SKIP_BREAK);
}

/**
 * @brief The `continue` builtin.
 */
static int b_continue(int argc, char **argv) {
    return loop_skip(argc, argv, SKIP_CONTINUE);
}

/**
 * @brief The `eval` builtin: join the arguments with spaces and run the result.
 */
static int b_eval(int argc, char **argv) {
    int i = 1;
    if (i < argc && streq(argv[i], "--"))
        i++;
    if (i >= argc)
        return 0;
    strbuf sb;
    sb_init(&sb, &scratch);
    for (int first = i; i < argc; i++) {
        if (i > first)
            sb_putc(&sb, ' ');
        sb_puts(&sb, argv[i]);
    }
    /*
     * $? in the string is the status before eval, or that of a command
     * substitution in its arguments (`eval 'echo $?' $(false)` prints 1),
     * as in bash.  A string with no command in it returns 0.
     */
    unsigned long before = commands_run;
    int status = eval_string(sb_cstr(&sb), cmd_tested ? RI_TESTED : 0);
    return commands_run == before ? 0 : status;
}

/**
 * @brief The `.` builtin: run a file in the current shell.
 *
 * A name without a slash is looked up in PATH (it need not be
 * executable).
 */
static int b_dot(int argc, char **argv) {
    int i = 1;
    if (i < argc && streq(argv[i], "--"))
        i++;
    if (i >= argc)
        sh_error(".: file name required");
    const char *file = argv[i];
    if (!simd_strchr(file, '/')) {
        const char *path = var_get("PATH");
        file = path_search(file, path ? path : "", false);
    }
    int fd = file ? sys_open(file, O_RDONLY, 0) : -1;
    if (fd < 0)
        sh_error(".: %s: not found", argv[i]);
    int high = sys_dupfd(fd, SYS_NFD);
    close(fd);
    if (high < 0)
        sh_error(".: %s: %s", argv[i], strerror(errno));

    input_push_fd(high, false);
    dot_depth++;
    int saved_base = func_lineno_base;
    func_lineno_base = 0; /* the file's own lines, even inside a function */
    shparam saved_param = shellparam;
    bool has_args = argc > i + 1;
    if (has_args) {
        shellparam = (shparam){0, nullptr, nullptr};
        params_set(argv + i + 1, argc - i - 1);
    }
    jmploc jl;
    jmploc *prev = exc_handler;
    bool raised = false;
    exitstatus = 0;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        run_input(cmd_tested ? RI_TESTED : 0);
    } else {
        raised = true;
    }
    exc_handler = prev;
    if (has_args) {
        params_free(&shellparam);
        shellparam = saved_param;
    }
    dot_depth--;
    func_lineno_base = saved_base;
    input_pop();
    if (raised)
        exc_raise(exc_code);
    if (skip_kind == SKIP_RETURN)
        skip_kind = SKIP_NONE;
    return exitstatus;
}

/**
 * @brief The `exec` builtin.
 *
 * With a command, replaces the shell.  With only redirections, makes them
 * permanent.
 */
UNITY_STATIC int builtin_exec(int argc, char **argv) {
    int i = 1;
    if (i < argc && streq(argv[i], "--"))
        i++;
    if (i >= argc)
        return 0; /* redirections only: the caller makes them permanent
                     (exec_keeps_redirs()) */
    if (opt.interactive && !in_subshell)
        return shell_exec_try(argv + i, var_environ());
    shell_exec(argv + i, var_environ());
}

/* ---- variables ------------------------------------------------------- */

/**
 * @brief Common part of `export` and `readonly`.
 * @param argc Argument count.
 * @param argv Arguments.
 * @param flag V_EXPORT or V_READONLY.
 */
static int export_or_readonly(int argc, char **argv, unsigned flag) {
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (streq(argv[i], "--")) {
            i++;
            break;
        }
        if (streq(argv[i], "-p"))
            continue;
        sh_error("%s: %s: bad option", argv[0], argv[i]);
    }
    if (i >= argc) {
        var_print_all(flag, flag == V_EXPORT ? "export " : "readonly ");
        return 0;
    }
    for (; i < argc; i++) {
        const char *arg = argv[i];
        size_t nlen = name_len(arg);
        if (!nlen || (arg[nlen] && arg[nlen] != '='))
            sh_error("%s: %s: bad variable name", argv[0], arg);
        if (arg[nlen])
            var_set_n(arg, nlen, arg + nlen + 1, flag);
        else
            var_set_flags(arg, flag);
    }
    return 0;
}

/**
 * @brief The `export` builtin.
 */
static int b_export(int argc, char **argv) {
    return export_or_readonly(argc, argv, V_EXPORT);
}

/**
 * @brief The `readonly` builtin.
 */
static int b_readonly(int argc, char **argv) {
    return export_or_readonly(argc, argv, V_READONLY);
}

/**
 * @brief The `unset` builtin: `unset [-fv] name...`.
 */
static int b_unset(int argc, char **argv) {
    int i = 1;
    bool functions = false;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (streq(argv[i], "-f")) {
            functions = true;
        } else if (streq(argv[i], "-v")) {
            functions = false;
        } else if (streq(argv[i], "--")) {
            i++;
            break;
        } else {
            sh_error("unset: %s: bad option", argv[i]);
        }
    }
    if (functions)
        forkless_need_fork(); /* the function table is not put back */
    int status = 0;
    for (; i < argc; i++) {
        if (!is_name(argv[i])) {
            sh_warn("unset: %s: bad variable name", argv[i]);
            status = 1;
            continue;
        }
        if (functions)
            func_unset(argv[i]);
        else if (!var_unset(argv[i]))
            status = 1;
    }
    return status;
}

/**
 * @brief The `local` builtin: make variables local to the current function.
 */
static int b_local(int argc, char **argv) {
    if (!func_depth) {
        sh_warn("local: not in a function");
        return 1;
    }
    int first = argc > 1 && streq(argv[1], "--") ? 2 : 1;
    for (int i = first; i < argc; i++) {
        const char *arg = argv[i];
        if (streq(arg, "-")) {
            /* `local -`: the options are put back when the function
             * returns (dash, FreeBSD sh, bash). */
            if (func_local_opts && !func_local_opts->set) {
                func_local_opts->saved = opt;
                func_local_opts->set = true;
            }
            continue;
        }
        size_t nlen = name_len(arg);
        if (!nlen || (arg[nlen] && arg[nlen] != '=')) {
            sh_warn("local: %s: bad variable name", arg);
            return 1;
        }
        var_make_local(arena_strndup(&scratch, arg, nlen));
        if (arg[nlen])
            var_set_n(arg, nlen, arg + nlen + 1, 0);
    }
    return 0;
}

/** getopts: position inside the current argument (see b_getopts()). */
static size_t getopts_off;

/**
 * @brief The `set` builtin: options, positional parameters, or a listing of
 * every variable.
 */
static int b_set(int argc, char **argv) {
    if (argc == 1) {
        var_print_all(0, "");
        return 0;
    }
    bool set_params = false;
    int i = parse_set_options(argc, argv, &set_params);
    if (set_params) {
        params_set(argv + i, argc - i);
        getopts_off = 0; /* a new argument list: no half-read option word */
    }
    jc_sync(); /* "set -m" and "set +m" take effect at once */
    return 0;
}

/**
 * @brief The `shift` builtin.
 */
static int b_shift(int argc, char **argv) {
    int ops = argc - 1 - (argc > 1 && streq(argv[1], "--"));
    if (ops > 1)
        sh_error("shift: too many arguments");
    long n = count_arg(argc, argv, 1);
    if (n > shellparam.n)
        sh_error("shift: cannot shift %ld", n);
    shellparam.p += n;
    shellparam.n -= (int)n;
    if (n)
        getopts_off = 0; /* the option word moved */
    return 0;
}

/*
 * `read`'s read-ahead.
 *
 * The shell must not consume input beyond the line `read` returns, since
 * the next command may read the same file.  But ksh93 keeps what it read
 * past the line for the next `read`, and so does zash: a loop reading a
 * file then costs a read() per block, not four system calls a line.
 *
 * What is kept belongs to one descriptor, read_ahead_fd, whose file offset
 * is then that many bytes past the line returned last.  Whatever else
 * could see the offset first gives the bytes back with read_sync():
 *
 *  - another process: fork(), spawn() and exec(), and the shell's exit;
 *  - a redirection that moves or closes the descriptor (redir.c);
 *  - the shell reading its own input from a descriptor, which may share
 *    the file (`sh <script` whose script reads stdin, `. /dev/fd/3`);
 *  - `read` from another descriptor, which may share it too (`4<&3`);
 *  - a redirection opening the same file to write (read_sync_file()).
 *
 * Only a regular file open for reading alone is kept: nothing can write
 * through it, so nothing is written at the wrong offset.  A process that
 * dies of a signal leaves the offset where the block ended, as ksh93's
 * does.
 */
int read_ahead_fd = -1;
static struct {
    dev_t dev; /**< the file read_ahead_fd is open on */
    ino_t ino;
    unsigned grow; /**< the next block is 512 << grow bytes */
    ssize_t pos;   /**< the next byte to return */
    ssize_t have;  /**< bytes in buf */
    char buf[8192];
} ahead;

/**
 * @brief Give back `read`'s read-ahead: put the offset of read_ahead_fd back
 * after the last line `read` returned, and keep nothing.
 */
void read_sync(void) {
    if (read_ahead_fd < 0)
        return;
    if (ahead.pos < ahead.have)
        (void)lseek(read_ahead_fd, -(off_t)(ahead.have - ahead.pos), SEEK_CUR);
    read_ahead_fd = -1;
    ahead.pos = ahead.have = 0;
}

/**
 * @brief read_sync() if a descriptor just opened to write is open on the file
 * `read` keeps read-ahead of.
 *
 * `: >file` in a loop reading the file then ends the loop, as it does
 * when nothing is kept, instead of the loop going on through the block.
 */
UNITY_STATIC void read_sync_file(int fd) {
    struct stat st;
    if (read_ahead_fd >= 0 && fstat(fd, &st) == 0 && st.st_ino == ahead.ino &&
        st.st_dev == ahead.dev)
        read_sync();
}

/**
 * @brief The `read` builtin: `read [-r] [-t seconds] [name...]`.
 *
 * A regular file is read in blocks and what is past the line kept (see
 * read_sync()); another seekable file in blocks with the excess given
 * back with lseek().  A pipe or terminal is read a byte at a time.
 *
 * @return 0, 1 at end of input, over 128 if `-t` timed out or a trapped
 *         signal arrived.
 */
static int b_read(int argc, char **argv) {
    static char *default_vars[] = {"REPLY", nullptr};
    bool raw = false;
    bool save_hist = false; /* -s: append the line to history */
    char delim = '\n';      /* -d: record terminator ("" -> NUL) */
    int fd = 0;             /* -u: the descriptor to read from */
    double timeout = -1;    /* seconds; negative: wait for ever */
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (streq(argv[i], "--")) {
            i++;
            break;
        }
        for (const char *p = argv[i] + 1; *p; p++) {
            if (*p == 'r') {
                raw = true;
            } else if (*p == 's') {
                save_hist = true;
            } else if (*p == 'd') {
                const char *d = p[1]           ? p + 1
                                : i + 1 < argc ? argv[++i]
                                               : nullptr;
                if (!d) {
                    sh_warn("read: -d: delimiter expected");
                    return 2;
                }
                delim = d[0];
                break;
            } else if (*p == 't') {
                const char *num = p[1] ? p + 1 : i + 1 < argc ? argv[++i] : "";
                char *end;
                timeout = strtod(num, &end);
                if (end == num || *end || !(timeout >= 0)) {
                    sh_warn("read: -t: bad timeout");
                    return 2;
                }
                if (timeout > 1e9) /* clamping keeps the deadline finite */
                    timeout = 1e9;
                break;
            } else if (*p == 'u') {
                const char *num = p[1] ? p + 1 : i + 1 < argc ? argv[++i] : "";
                long n;
                if (!parse_long(num, &n) || n < 0 || n > INT_MAX) {
                    sh_warn("read: -u: bad file descriptor");
                    return 2;
                }
                fd = (int)n;
                if (fcntl(fd, F_GETFD) < 0) {
                    sh_warn("read: -u: %d: bad file descriptor", fd);
                    return 2;
                }
                break;
            } else {
                sh_warn("read: -%c: bad option", *p);
                return 2;
            }
        }
    }
    /* A descriptor with read-ahead kept is a regular file, never a
     * terminal. */
    bool kept = fd == read_ahead_fd;
    struct timeval deadline = {};
    if (timeout < 0 && !kept && isatty(fd)) {
        const char *tm = var_get("TMOUT");
        long t;
        if (tm && parse_long(tm, &t) && t > 0)
            timeout = (double)t;
    }
    if (timeout >= 0) {
        gettimeofday(&deadline, nullptr);
        deadline.tv_sec += (time_t)timeout;
        deadline.tv_usec +=
            (suseconds_t)((timeout - (double)(time_t)timeout) * 1e6);
        if (deadline.tv_usec >= 1000000) {
            deadline.tv_sec++;
            deadline.tv_usec -= 1000000;
        }
    }
    char **vars = i < argc ? argv + i : default_vars;
    const char *prompt = nullptr;
    if (i < argc) {
        const char *q = strchr(vars[0], '?');
        if (q) {
            vars[0] = arena_strndup(&scratch, vars[0], (size_t)(q - vars[0]));
            prompt = q + 1;
        }
    }
    for (char **v = vars; *v; v++) {
        if (!is_name(*v)) {
            sh_warn("read: %s: bad variable name", *v);
            return 2;
        }
    }
    if (prompt && (opt.interactive || isatty(fd))) {
        out_puts(&out2, prompt);
        out_flush(&out2);
    }

    /*
     * Read one line.  What is read past it is kept (a regular file only
     * read) or given back (any other seekable file).  From a pipe or a
     * terminal it cannot be given back, so bytes are read one at a time.
     */
    input_sync();
    if (!kept)
        read_sync(); /* another descriptor's, perhaps of this same file */
    strbuf line;
    /* 1 where the byte was backslash-escaped.  Made only once a byte is
     * escaped: `read -r`, and most lines, never need it. */
    strbuf esc;
    bool escaped = false;
    sb_init(&line, &scratch);
    sb_init(&esc, &scratch);
    bool seekable = kept;
    /*
     * A descriptor that cannot block is read without waiting for poll().
     * z/OS never reports /dev/null as readable, so `read -t 1 v </dev/null`
     * waited out the second and returned 128+SIGALRM instead of end of
     * input. A terminal still waits, because only it can make poll() block.
     */
    bool always_ready = kept;
    if (!kept) {
        struct stat st;
        bool known = fstat(fd, &st) == 0;
        if (known && S_ISREG(st.st_mode)) {
            seekable = true;
            int fl = fcntl(fd, F_GETFL);
            if (fl != -1 && (fl & O_ACCMODE) == O_RDONLY) {
                read_ahead_fd = fd;
                ahead.dev = st.st_dev;
                ahead.ino = st.st_ino;
                ahead.grow = 0;
            }
        } else {
            seekable = lseek(fd, 0, SEEK_CUR) != (off_t)-1;
        }
        always_ready =
            timeout >= 0 && known &&
            (S_ISREG(st.st_mode) || (S_ISCHR(st.st_mode) && !isatty(fd)));
    }
    /* Read into ahead.buf, which is free unless this descriptor's. */
    bool keep = fd == read_ahead_fd;
    bool eof = false;
    bool backslash = false;
    ssize_t have = ahead.have;
    ssize_t pos = ahead.pos;
    size_t want = seekable ? 512 : 1;
    bool timed_out = false;
    for (;;) {
        if (pos == have) {
            if (timeout >= 0) {
                /* -t: give up (status > 128) if no input arrives in time. */
                struct timeval now;
                gettimeofday(&now, nullptr);
                long ms = (long)(deadline.tv_sec - now.tv_sec) * 1000 +
                          (long)(deadline.tv_usec - now.tv_usec) / 1000;
                struct pollfd pfd = {.fd = fd, .events = POLLIN};
                int ready = 1;
                if (!always_ready)
                    ready =
                        poll(&pfd, 1,
                             ms > 0 ? (ms < INT_MAX ? (int)ms : INT_MAX) : 0);
                if (ready == 0) { /* what came so far is assigned */
                    timed_out = true;
                    break;
                }
                if (ready < 0 && errno == EINTR) {
                    if (trap_pending) {
                        ahead.pos = ahead.have = 0; /* all of it was used */
                        return 128 + (int)trap_pending;
                    }
                    continue;
                }
            }
            /* What is kept is read in blocks that grow while nothing gives
             * them back: a loop that runs a program a line gives back
             * most of a block each time. */
            if (keep) {
                want = (size_t)512 << ahead.grow;
                if (ahead.grow < 4) /* 512 bytes, 1K, 2K, 4K, then 8K */
                    ahead.grow++;
            }
            have = read(fd, ahead.buf, want);
            if (have < 0 && errno == EINTR) {
                have = pos = 0;
                if (trap_pending) {
                    ahead.pos = ahead.have = 0;
                    return 128 + (int)trap_pending;
                }
                continue;
            }
            if (have < 0) { /* `read x <&-`: an error, not end of input */
                sh_warn("read: %s", strerror(errno));
                read_ahead_fd = -1;
                ahead.pos = ahead.have = 0;
                return 2;
            }
            if (have == 0) {
                eof = true;
                have = pos = 0;
                break;
            }
            pos = 0;
        }
        if (!backslash && have - pos > 1) {
            /* Copy the run of ordinary bytes up to the next one that
             * needs a look: the delimiter, a backslash, a NUL.  (A pipe
             * is read a byte at a time, which this would only slow.) */
            unsigned char stop = (unsigned char)delim;
            size_t run = simd_find_any4(ahead.buf + pos, (size_t)(have - pos),
                                        stop, '\0', raw ? stop : '\\', stop);
            if (run) {
                sb_put(&line, ahead.buf + pos, run);
                if (escaped) {
                    sb_reserve(&esc, run);
                    memset(esc.s + esc.len, 0, run);
                    esc.len += run;
                }
                pos += (ssize_t)run;
                continue;
            }
        }
        char c = ahead.buf[pos++];
        if (backslash) {
            backslash = false;
            if (delim == '\n' && c == '\n')
                continue;
            if (c) {
                if (!escaped) {
                    sb_reserve(&esc, line.len);
                    memset(esc.s, 0, line.len);
                    esc.len = line.len;
                    escaped = true;
                }
                sb_putc(&line, c);
                sb_putc(&esc, 1);
            }
        } else if (c == '\\' && !raw) {
            backslash = true;
        } else if (c == delim) {
            break;
        } else if (c) {
            sb_putc(&line, c);
            if (escaped)
                sb_putc(&esc, 0);
        }
    }
    if (keep) {
        ahead.pos = pos;
        ahead.have = have;
    } else if (seekable && pos < have) {
        lseek(fd, -(off_t)(have - pos), SEEK_CUR);
    }
    if (save_hist && opt.interactive && (!eof || line.len > 0))
        hist_add(sb_cstr(&line), line.len, false);

    /* Split into the variables; the last one takes the rest of the line. */
    char *s = sb_cstr(&line);
    const char *e = escaped ? sb_cstr(&esc) : nullptr;
    size_t n = line.len;
    size_t p = 0;
/**
 * @brief Splitting class of byte k of the line being split by `read` (an
 * escaped byte is never a separator).
 */
#define IFS_AT(k) (e && e[k] ? IFS_NONE : ifs_class[(unsigned char)s[k]])
    while (p < n && IFS_AT(p) == IFS_SPACE)
        p++;
    for (char **v = vars; *v; v++) {
        size_t start = p;
        size_t end;
        if (!v[1]) {
            end = n;
            while (end > start && IFS_AT(end - 1) == IFS_SPACE)
                end--;
            /* POSIX: what is left is one field and the delimiter after
             * it, the delimiter goes: "b," gives "b", but "b,c," stays. */
            if (end > start && IFS_AT(end - 1) == IFS_HARD) {
                size_t q = end - 1;
                while (q > start && IFS_AT(q - 1) == IFS_SPACE)
                    q--;
                size_t k = start;
                while (k < q && IFS_AT(k) == IFS_NONE)
                    k++;
                if (k == q)
                    end = q;
            }
            p = n;
        } else {
            while (p < n && IFS_AT(p) == IFS_NONE)
                p++;
            end = p;
            while (p < n && IFS_AT(p) == IFS_SPACE)
                p++;
            if (p < n && IFS_AT(p) == IFS_HARD) {
                p++;
                while (p < n && IFS_AT(p) == IFS_SPACE)
                    p++;
            }
        }
        /* s[end] is a delimiter already passed, or the end of the line. */
        s[end] = '\0';
        var_set(*v, s + start, 0);
    }
#undef IFS_AT
    if (timed_out)
        return 128 + SIGALRM;
    return eof ? 1 : 0;
}

/**
 * @brief Read one line into REPLY, for `select`.
 *
 * `select` reads its answer exactly as a script would with `read REPLY`,
 * so that is what it does: the backslash rules, the end-of-input status
 * and the variable are the builtin's.
 *
 * @return The status `read` returns: 0, or 1 at end of input.
 */
UNITY_STATIC int builtin_read_reply(void) {
    char *argv[] = {"read", "REPLY", nullptr};
    return b_read(2, argv);
}

/* ---- getopts --------------------------------------------------------- */

/**
 * @brief `getopts` itself is assigning OPTIND, so the hook must not reset.
 */
static bool getopts_setting;

/**
 * @brief OPTIND hook: an assignment by the script restarts the scan.
 */
UNITY_STATIC void getopts_reset([[maybe_unused]] const char *value) {
    if (!getopts_setting)
        getopts_off = 0;
}

/** @brief The position inside the current argument (cmdsub_forkless()). */
UNITY_STATIC size_t getopts_pos(void) {
    return getopts_off;
}

/** @brief Put back a position from getopts_pos(). */
UNITY_STATIC void getopts_set_pos(size_t pos) {
    getopts_off = pos;
}

/**
 * @brief Assign OPTIND from inside `getopts` without triggering a reset.
 */
static void set_optind(long ind) {
    getopts_setting = true;
    var_set_long("OPTIND", ind);
    getopts_setting = false;
}

/**
 * @brief The `getopts` builtin: `getopts optstring name [arg...]`.
 */
static int b_getopts(int argc, char **argv) {
    if (argc < 3 || !is_name(argv[2])) {
        sh_warn("getopts: usage: getopts optstring name [arg ...]");
        return 2;
    }
    const char *optstring = argv[1];
    const char *name = argv[2];
    char **args = argc > 3 ? argv + 3 : shellparam.p;
    int nargs = argc > 3 ? argc - 3 : shellparam.n;
    bool silent = optstring[0] == ':';

    long ind = 1;
    const char *v = var_get("OPTIND");
    if (v && (!parse_long(v, &ind) || ind < 1))
        ind = 1;

    const char *arg = ind <= nargs ? args[ind - 1] : nullptr;
    if (getopts_off && (!arg || getopts_off >= strlen(arg)))
        getopts_off = 0; /* the arguments changed under us: start afresh */
    if (getopts_off == 0) {
        bool is_option = arg && arg[0] == '-' && arg[1];
        if (is_option && streq(arg, "--")) {
            ind++;
            is_option = false;
        }
        if (!is_option) {
            var_set(name, "?", 0);
            set_optind(ind);
            return 1;
        }
        getopts_off = 1;
    }

    char c = arg[getopts_off++];
    char opt_name[2] = {c, '\0'};
    const char *result = opt_name;
    const char *optval = nullptr;
    const char *spec = c == ':' ? nullptr : simd_strchr(optstring, c);
    bool took_arg = false;

    if (!spec) {
        result = "?";
        if (silent)
            optval = opt_name;
        else
            sh_warn("getopts: illegal option -- %c", c);
    } else if (spec[1] == ':') {
        took_arg = true;
        if (arg[getopts_off]) {
            optval = arg + getopts_off;
            ind++;
        } else if (ind < nargs) {
            optval = args[ind];
            ind += 2;
        } else {
            ind++;
            if (silent) {
                result = ":";
                optval = opt_name;
            } else {
                result = "?";
                sh_warn("getopts: option requires an argument -- %c", c);
            }
        }
    }
    if (took_arg) {
        getopts_off = 0;
    } else if (!arg[getopts_off]) {
        ind++;
        getopts_off = 0;
    }

    /* Copy before assigning: the strings may live in a variable. */
    const char *res = arena_strndup(&scratch, result, strlen(result));
    if (optval)
        var_set("OPTARG", arena_strndup(&scratch, optval, strlen(optval)), 0);
    else
        var_unset("OPTARG");
    var_set(name, res, 0);
    size_t off = getopts_off;
    set_optind(ind);
    getopts_off = off;
    return 0;
}

/* ---- directories ----------------------------------------------------- */

static char *curdir; /**< logical working directory, found on first use */

/**
 * @brief May this path stand for the working directory?
 *
 * POSIX: only an absolute path naming the current directory, with no `.`
 * or `..` component.
 */
static bool pwd_valid(const char *pwd) {
    if (!pwd || pwd[0] != '/')
        return false;
    for (const char *p = pwd; *p;) {
        while (*p == '/')
            p++;
        size_t n = simd_strcspn(p, "/");
        if ((n == 1 && p[0] == '.') || (n == 2 && p[0] == '.' && p[1] == '.'))
            return false;
        p += n;
    }
    struct stat a;
    struct stat b;
    return stat(pwd, &a) == 0 && stat(".", &b) == 0 && a.st_dev == b.st_dev &&
           a.st_ino == b.st_ino;
}

/**
 * @brief The logical working directory: `$PWD` if it is correct, else getcwd().
 */
static const char *get_curdir(void) {
    if (curdir)
        return curdir;
    const char *pwd = var_get("PWD");
    if (pwd_valid(pwd)) {
        curdir = xstrdup(pwd);
    } else {
        char buf[PATH_MAX];
        curdir = xstrdup(getcwd(buf, sizeof buf) ? buf : ".");
    }
    return curdir;
}

/**
 * @brief Set `PWD` at startup.
 *
 * POSIX: an inherited `PWD` is kept only if pwd_valid() accepts it;
 * otherwise the shell sets it from getcwd(), and exports it even when the
 * parent had none.  If getcwd() fails too, a wrong `PWD` is removed
 * rather than kept.
 */
UNITY_STATIC void pwd_init(void) {
    const char *pwd = var_get("PWD");
    if (pwd_valid(pwd)) {
        curdir = xstrdup(pwd);
        return;
    }
    char buf[PATH_MAX];
    if (getcwd(buf, sizeof buf)) {
        curdir = xstrdup(buf);
        var_set("PWD", buf, V_EXPORT);
    } else if (pwd) {
        var_unset("PWD");
    }
}

/**
 * @brief Is this path a directory?
 */
static bool is_directory(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

/**
 * @brief Remove `.`, `..` and repeated slashes from an absolute path, textually
 * (the logical view `cd -L` uses).
 * @return The cleaned path in scratch memory, or nullptr if a component
 *         before `..` is not an existing directory.
 */
static char *normalize_path(const char *path) {
    strbuf sb;
    sb_init(&sb, &scratch);
    for (const char *p = path; *p;) {
        while (*p == '/')
            p++;
        size_t len = simd_strcspn(p, "/");
        if (len == 2 && p[0] == '.' && p[1] == '.') {
            if (sb.len && !is_directory(sb_cstr(&sb)))
                return nullptr;
            while (sb.len && sb.s[sb.len - 1] != '/')
                sb.len--;
            if (sb.len)
                sb.len--;
        } else if (len && !(len == 1 && p[0] == '.')) {
            sb_putc(&sb, '/');
            sb_put(&sb, p, len);
        }
        p += len;
    }
    if (!sb.len)
        sb_putc(&sb, '/');
    return sb_cstr(&sb);
}

/**
 * @brief Join a directory and a relative path.
 */
static char *join_path(const char *dir, const char *name) {
    strbuf sb;
    sb_init(&sb, &scratch);
    sb_puts(&sb, dir);
    if (sb.len && sb.s[sb.len - 1] != '/')
        sb_putc(&sb, '/');
    sb_puts(&sb, name);
    return sb_cstr(&sb);
}

/**
 * @brief Find a relative directory through CDPATH.
 * @param dest  The directory asked for.
 * @param print Set if the result came from a non-empty CDPATH entry, in
 *              which case `cd` prints where it went.
 * @return The path to use, or nullptr if CDPATH has no match.
 */
static const char *cdpath_search(const char *dest, bool *print) {
    const char *cdpath = var_get("CDPATH");
    if (!cdpath || dest[0] == '/' || dest[0] == '.')
        return dest;
    for (const char *p = cdpath;;) {
        size_t len = simd_strcspn(p, ":");
        if (len) {
            char *dir = arena_strndup(&scratch, p, len);
            char *full = join_path(dir, dest);
            if (is_directory(full)) {
                *print = true;
                return full;
            }
        } else if (is_directory(dest)) {
            return dest;
        }
        if (!p[len])
            return dest;
        p += len + 1;
    }
}

/** pushd and popd: the next b_cd() prints the stack's job, not the
 *  directory it found through CDPATH.  b_cd() clears it on entry. */
static bool cd_quiet;

/** @brief Parsed target for `cd`, shared by b_cd() and builtin_cd_resolve(). */
typedef struct cd_plan {
    const char *old;
    const char *dest;
    const char *target;
    int fail;
    bool physical;
    bool err_on_pwd;
    bool print;
    bool quiet;
} cd_plan;

/**
 * @brief Parse `cd` options and compute the logical/physical destination.
 * @return 0 on success, or a non-zero exit status (with diagnostic printed).
 */
static int cd_prepare(int argc, char **argv, cd_plan *p) {
    *p = (cd_plan){.quiet = cd_quiet};
    cd_quiet = false;
    opt_state st = {.idx = 1};
    int c;
    while ((c = next_opt(argc, argv, &st, "PLe", "cd")) != 0) {
        if (c < 0)
            return 2;
        if (c == 'P')
            p->physical = true;
        else if (c == 'L')
            p->physical = false;
        else
            p->err_on_pwd = true;
    }
    int i = st.idx;
    /* POSIX.1-2024: with -e, 1 means "changed, but PWD is unknown", so a
     * failure to change is more than 1. */
    p->fail = p->err_on_pwd ? 2 : 1;
    if (i < argc && !argv[i][0]) {
        sh_warn("cd: empty directory name"); /* POSIX.1-2024 */
        return p->fail;
    }
    p->old = arena_strndup(&scratch, get_curdir(), strlen(get_curdir()));
    if (i < argc - 1) {
        /* ksh88: `cd old new` replaces first occurrence of `old` in PWD. */
        const char *sub_old = argv[i];
        const char *sub_new = argv[i + 1];
        const char *at = simd_strstr(p->old, sub_old);
        if (!at) {
            sh_warn("cd: bad substitution");
            return p->fail;
        }
        strbuf sb;
        sb_init(&sb, &scratch);
        sb_put(&sb, p->old, (size_t)(at - p->old));
        sb_puts(&sb, sub_new);
        sb_puts(&sb, at + strlen(sub_old));
        p->dest = sb_cstr(&sb);
        p->print = true;
    } else {
        p->dest = i < argc ? argv[i] : var_get("HOME");
        if (!p->dest) {
            sh_warn("cd: HOME not set");
            return p->fail;
        }
        if (streq(p->dest, "-")) {
            p->dest = var_get("OLDPWD");
            if (!p->dest) {
                sh_warn("cd: OLDPWD not set");
                return p->fail;
            }
            p->print = true;
        } else {
            p->dest = cdpath_search(p->dest, &p->print);
        }
    }

    p->target =
        p->physical || p->dest[0] == '/' ? p->dest : join_path(p->old, p->dest);
    if (!p->physical) {
        p->target = normalize_path(p->target);
        if (!p->target) {
            sh_warn("cd: %s: %s", p->dest, strerror(ENOENT));
            return p->fail;
        }
    }
    return 0;
}

/**
 * @brief The `cd` and `chdir` builtins: `cd [-L | -P] [dir | -]`.
 *
 * Keeps PWD and OLDPWD up to date.
 */
static int b_cd(int argc, char **argv) {
    cd_plan p;
    int rc = cd_prepare(argc, argv, &p);
    if (rc)
        return rc;

    const char *target = p.target;
    char buf[PATH_MAX];
    bool need_cwd = p.physical;
    forkless_before_cd();
    if (chdir(target) < 0) {
        if (chdir(p.dest) < 0) {
            sh_warn("cd: %s: %s", p.dest, strerror(errno));
            return p.fail;
        }
        /* The logical path did not exist: record where we really are. */
        need_cwd = true;
    }
    if (need_cwd) {
        if (getcwd(buf, sizeof buf)) {
            target = buf;
        } else if (p.physical && p.err_on_pwd) {
            sh_warn("cd: cannot determine current directory: %s",
                    strerror(errno));
            return 1;
        }
    }
    var_set("OLDPWD", p.old, V_EXPORT);
    var_set("PWD", target, V_EXPORT);
    free(curdir);
    curdir = xstrdup(target);
    if (p.print && !p.quiet)
        out_printf(&out1, "%s\n", target);
    return 0;
}

/**
 * @brief Can the current process search (enter) `path` as a directory?
 */
static bool dir_reachable(const char *path) {
    struct stat st;
    if (stat(path, &st) < 0)
        return false;
    if (!S_ISDIR(st.st_mode)) {
        errno = ENOTDIR;
        return false;
    }
    return access(path, X_OK) == 0;
}

/**
 * @brief Resolve `cd` without changing the parent shell's working directory.
 *
 * Used by forkless `(cd dir && cmd)` to validate the target and supply the
 * child's `SPAWN_SETCWD` path and `PWD`/`OLDPWD` values.
 *
 * @param argc      Argument count.
 * @param argv      Arguments.
 * @param dir_out   Receives the directory path to pass to sys_spawn().
 * @param pwd_out   Receives the new `PWD` value.
 * @param old_out   Receives the new `OLDPWD` value.
 * @param print_out Receives whether `cd` should print the resolved directory.
 * @return 0 on success, or the `cd` failure status.
 */
UNITY_STATIC int builtin_cd_resolve(int argc, char **argv, const char **dir_out,
                                    const char **pwd_out, const char **old_out,
                                    bool *print_out) {
    cd_plan p;
    int rc = cd_prepare(argc, argv, &p);
    if (rc)
        return rc;

    const char *target = p.target;
    bool need_cwd = p.physical;
    if (!dir_reachable(target)) {
        if (!p.physical && !streq(target, p.dest) && dir_reachable(p.dest)) {
            target = p.dest;
            need_cwd = true;
        } else {
            sh_warn("cd: %s: %s", p.dest, strerror(errno));
            return p.fail;
        }
    }
    if (need_cwd) {
        char buf[PATH_MAX];
        if (realpath(target, buf)) {
            target = arena_strndup(&scratch, buf, strlen(buf));
        } else if (p.physical && p.err_on_pwd) {
            sh_warn("cd: cannot determine current directory: %s",
                    strerror(errno));
            return 1;
        }
    }
    *dir_out = target;
    *pwd_out = target;
    *old_out = p.old;
    *print_out = p.print && !p.quiet;
    return 0;
}

/**
 * @brief Remember the working directory, physical and logical, so that
 *        cwd_restore() can put the shell back after a `cd`.
 */
UNITY_STATIC void cwd_save(cwdsave *c) {
    /* Above the descriptors a script can name: `3<file` must not take it. */
    int fd = sys_open(".", O_RDONLY, 0);
    c->fd = fd >= 0 ? sys_dupfd(fd, SYS_NFD) : -1;
    if (fd >= 0)
        close(fd);
    c->have_path = getcwd(c->path, sizeof c->path) != nullptr;
    c->curdir = xstrdup(get_curdir());
}

/** @brief Go back to the directory cwd_save() recorded, and free it. */
UNITY_STATIC void cwd_restore(cwdsave *c) {
    bool restored = c->fd >= 0 && fchdir(c->fd) == 0;
    if (c->fd >= 0)
        close(c->fd);
    if (!restored)
        restored = chdir(c->curdir) == 0;
    if (!restored && c->have_path)
        (void)chdir(c->path);
    free(curdir);
    curdir = c->curdir;
    c->curdir = nullptr;
    c->fd = -1;
}

/**
 * @brief Run `cd` in this process and put the shell back where it was.
 *
 * A subshell only needs the directory change to be invisible to its parent.
 * Saving the open directory, `PWD`, `OLDPWD` and the logical directory cache
 * lets `( cd dir )` skip the fork that z/OS makes expensive.
 *
 * @param argc  Argument count.
 * @param argv  Arguments.
 * @param status  Where the `cd` status goes.
 */
UNITY_STATIC void builtin_cd_isolated(int argc, char **argv, int *status) {
    cwdsave c;
    cwd_save(&c);
    bool had_pwd = var_get("PWD") != nullptr;
    bool had_oldpwd = var_get("OLDPWD") != nullptr;
    char *pwd = had_pwd ? xstrdup(var_get("PWD")) : nullptr;
    char *oldpwd = had_oldpwd ? xstrdup(var_get("OLDPWD")) : nullptr;
    jmploc jl;
    jmploc *prev = exc_handler;
    int result;

    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        result = b_cd(argc, argv);
    } else {
        /* b_cd raised; the directory may still have moved. */
        result = exitstatus ? exitstatus : 2;
    }
    exc_handler = prev;

    cwd_restore(&c);
    if (had_pwd)
        var_set("PWD", pwd, V_EXPORT);
    else
        var_unset("PWD");
    if (had_oldpwd)
        var_set("OLDPWD", oldpwd, V_EXPORT);
    else
        var_unset("OLDPWD");
    free(pwd);
    free(oldpwd);
    *status = result;
}

/* ---- directory stack: pushd, popd, dirs ------------------------------- */

/*
 * bash's directory stack.  Entry 0 is always the working directory, so it
 * is not stored; dstack[0] is entry 1, the one `popd` returns to.  Every
 * package zopen generates sources its dependencies through a `.depsenv`
 * that uses pushd and popd whenever `type echo` reads as bash's and `[[ ]]`
 * works, which is true of zash, so without these a zash that sources one
 * re-sources the same `.env` until it runs out of CPU.
 */
static char **dstack;
static size_t dstack_n, dstack_cap;

/** @brief Entry i of the whole stack, 0 being the working directory. */
static const char *dstack_get(size_t i) {
    return i ? dstack[i - 1] : get_curdir();
}

/** @brief Put a copy of dir at dstack[at], moving the rest down. */
static void dstack_insert(size_t at, const char *dir) {
    GROW_ARRAY(dstack, dstack_cap, dstack_n + 1, 8);
    memmove(dstack + at + 1, dstack + at, (dstack_n - at) * sizeof *dstack);
    dstack[at] = xstrdup(dir);
    dstack_n++;
}

/** @brief Drop dstack[at]. */
static void dstack_remove(size_t at) {
    free(dstack[at]);
    memmove(dstack + at, dstack + at + 1, (dstack_n - at - 1) * sizeof *dstack);
    dstack_n--;
}

/**
 * @brief Read `+N` or `-N` as an index into the whole stack.
 * @param arg  The argument.
 * @param idx  Receives the index, counted from the top (`+N`, the left of
 *             `dirs`) or from the bottom (`-N`).
 * @return 1 if it is an index in range, 0 if it is not an index at all,
 *         -1 if it is one but out of range (after a message).
 */
static int dstack_index(const char *cmd, const char *arg, size_t *idx) {
    if ((arg[0] != '+' && arg[0] != '-') || !arg[1])
        return 0;
    size_t n = 0;
    bool overflow = false;
    for (const char *p = arg + 1; *p; p++) {
        if (*p < '0' || *p > '9')
            return 0;
        if (n > dstack_n)
            overflow = true;
        else
            n = n * 10 + (size_t)(*p - '0');
    }
    if (overflow || n > dstack_n) {
        sh_warn("%s: %s: directory stack index out of range", cmd, arg);
        return -1;
    }
    *idx = arg[0] == '+' ? n : dstack_n - n;
    return 1;
}

/** @brief cd to dir as `cd -- dir` would, printing nothing of its own. */
static int dstack_cd(const char *dir) {
    char *argv[] = {"cd", "--", (char *)dir, nullptr};
    cd_quiet = true;
    return b_cd(3, argv);
}

/** @brief Write one entry, `~` for $HOME unless long is set. */
static void dstack_put(const char *dir, bool long_form) {
    const char *home = var_get("HOME");
    size_t hl = home ? strlen(home) : 0;
    if (!long_form && hl > 1 && !simd_strncmp(dir, home, hl) &&
        (dir[hl] == '/' || !dir[hl]))
        out_printf(&out1, "~%s", dir + hl);
    else
        out_printf(&out1, "%s", dir);
}

/** @brief The whole stack on one line, as pushd, popd and dirs print it. */
static void dstack_print(void) {
    for (size_t i = 0; i <= dstack_n; i++) {
        if (i)
            out_printf(&out1, " ");
        dstack_put(dstack_get(i), false);
    }
    out_printf(&out1, "\n");
}

/**
 * @brief The `pushd` builtin: `pushd [-n] [dir | +N | -N]`.
 *
 * With dir, cd there and put the old directory on the stack (`-n`: only
 * add dir below the top, without moving).  With no operand, swap the top
 * two.  `+N` and `-N` rotate the stack until that entry is on top.  Prints
 * the stack, as bash does.
 */
static int b_pushd(int argc, char **argv) {
    int status = 1;
    char *old = nullptr;  /* the directory left */
    char **rot = nullptr; /* the stack, rotated */
    size_t total = dstack_n + 1;
    bool no_cd = false;
    bool end_opts = false;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        size_t idx;
        if (streq(argv[i], "--")) {
            end_opts = true;
            i++;
            break;
        }
        if (streq(argv[i], "-n")) {
            no_cd = true;
            continue;
        }
        int r = dstack_index("pushd", argv[i], &idx);
        if (r < 0)
            return 1;
        if (r > 0)
            break;
        sh_warn("pushd: %s: bad option", argv[i]);
        return 2;
    }
    if (argc - i > 1) {
        sh_warn("pushd: too many arguments");
        return 2;
    }
    if (i == argc) {
        if (!dstack_n) {
            sh_warn("pushd: no other directory");
            return 1;
        }
        if (no_cd)
            goto done;
        old = xstrdup(get_curdir());
        if (dstack_cd(dstack[0]) != 0)
            goto cleanup;
        SWAP(dstack[0], old);
        goto done;
    }
    size_t k = 0;
    int r = end_opts ? 0 : dstack_index("pushd", argv[i], &k);
    if (r < 0)
        return 1;
    if (r > 0) {
        if (k == 0)
            goto done;
        /* Rotate: entry k comes to the top, the ones above it go under. */
        rot = xmalloc(total * sizeof *rot);
        for (size_t j = 0; j < total; j++)
            rot[j] = xstrdup(dstack_get((k + j) % total));
        if (!no_cd && dstack_cd(rot[0]) != 0)
            goto cleanup;
        for (size_t j = 1; j < total; j++)
            SWAP(dstack[j - 1], rot[j]);
        goto done;
    }
    if (no_cd) {
        dstack_insert(0, argv[i]);
    } else {
        old = xstrdup(get_curdir());
        if (dstack_cd(argv[i]) != 0)
            goto cleanup;
        dstack_insert(0, old);
    }

done:
    dstack_print();
    status = 0;

cleanup:
    for (size_t j = 0; rot && j < total; j++)
        free(rot[j]);
    free(rot);
    free(old);
    return status;
}

/**
 * @brief The `popd` builtin: `popd [-n] [+N | -N]`.
 *
 * Removes the top entry and cd's to the next (`-n`: removes the next
 * without moving).  `+N` and `-N` remove that entry; removing entry 0
 * moves, as plain popd does.  Prints the stack.
 */
static int b_popd(int argc, char **argv) {
    bool no_cd = false;
    bool end_opts = false;
    size_t idx = 0;
    bool have_idx = false;
    for (int i = 1; i < argc; i++) {
        if (!end_opts && streq(argv[i], "--")) {
            end_opts = true;
            continue;
        }
        if (!end_opts && streq(argv[i], "-n")) {
            no_cd = true;
            continue;
        }
        if (have_idx) {
            sh_warn("popd: too many arguments");
            return 2;
        }
        int r = dstack_index("popd", argv[i], &idx);
        if (r < 0)
            return 1;
        if (r == 0) {
            sh_warn("popd: %s: bad argument", argv[i]);
            return 2;
        }
        have_idx = true;
    }
    if (!dstack_n) {
        sh_warn("popd: directory stack empty");
        return 1;
    }
    if (idx == 0) {
        if (!no_cd && dstack_cd(dstack[0]) != 0)
            return 1;
        dstack_remove(0);
    } else {
        dstack_remove(idx - 1);
    }
    dstack_print();
    return 0;
}

/**
 * @brief The `dirs` builtin: `dirs [-clpv] [+N | -N]`.
 *
 * Prints the stack, `~` for $HOME: on one line, or one entry a line
 * (`-p`), numbered (`-v`), unabbreviated (`-l`).  `-c` empties it.
 */
static int b_dirs(int argc, char **argv) {
    bool clear = false, long_form = false, lines = false, numbered = false;
    bool end_opts = false;
    bool have_idx = false;
    size_t idx = 0;
    for (int i = 1; i < argc; i++) {
        if (!end_opts && streq(argv[i], "--")) {
            end_opts = true;
            continue;
        }
        int r = dstack_index("dirs", argv[i], &idx);
        if (r < 0)
            return 1;
        if (r > 0) {
            have_idx = true;
            continue;
        }
        if (end_opts || argv[i][0] != '-' || !argv[i][1]) {
            sh_warn("dirs: %s: bad argument", argv[i]);
            return 2;
        }
        for (const char *p = argv[i] + 1; *p; p++) {
            if (*p == 'c') {
                clear = true;
            } else if (*p == 'l') {
                long_form = true;
            } else if (*p == 'p') {
                lines = true;
            } else if (*p == 'v') {
                lines = numbered = true;
            } else {
                sh_warn("dirs: -%c: bad option", *p);
                return 2;
            }
        }
    }
    if (clear) {
        forkless_need_fork();
        while (dstack_n)
            dstack_remove(dstack_n - 1);
        return 0;
    }
    if (have_idx) {
        dstack_put(dstack_get(idx), long_form);
        out_printf(&out1, "\n");
        return 0;
    }
    for (size_t i = 0; i <= dstack_n; i++) {
        if (numbered)
            out_printf(&out1, "%2zu  ", i);
        else if (i && !lines)
            out_printf(&out1, " ");
        dstack_put(dstack_get(i), long_form);
        if (lines)
            out_printf(&out1, "\n");
    }
    if (!lines)
        out_printf(&out1, "\n");
    return 0;
}

/**
 * @brief The `pwd` builtin: `pwd [-L | -P]`.
 */
static int b_pwd(int argc, char **argv) {
    bool physical = false;
    opt_state st = {.idx = 1};
    int c;
    while ((c = next_opt(argc, argv, &st, "PL", "pwd")) != 0) {
        if (c < 0)
            return 2;
        physical = (c == 'P');
    }
    if (st.idx < argc) { /* pwd takes no operands */
        sh_warn("pwd: too many arguments");
        return 2;
    }
    char buf[PATH_MAX];
    if (physical) {
        if (!getcwd(buf, sizeof buf)) {
            sh_warn("pwd: %s", strerror(errno));
            return 1;
        }
        out_printf(&out1, "%s\n", buf);
    } else {
        out_printf(&out1, "%s\n", get_curdir());
    }
    return 0;
}

/* ---- commands -------------------------------------------------------- */

/**
 * @brief Print one line of `type` / `command -v` / `whence` output.
 * @param name    The name asked about.
 * @param what    The verbose description: "a shell builtin", a path, ...
 * @param terse   What the terse form prints: the name, or a path.
 * @param verbose Which form.
 */
UNITY_STATIC void describe_line(const char *name, const char *what,
                                const char *terse, bool verbose) {
    if (verbose) {
        if (SYS_MVS && what == terse) {
            char target[1024];
            if (sys_read_extlink(what, target, sizeof target) > 0) {
                out_printf(&out1, "%s is %s (extlink -> %s)\n", name, what,
                           target);
                return;
            }
        }
        out_printf(&out1, "%s is %s\n", name, what);
    } else {
        out_printf(&out1, "%s\n", terse);
    }
}

/**
 * @brief Say what a name is to the shell itself: an alias, a keyword, a
 *        function or a builtin.
 * @param name    The name.
 * @param verbose The `type` form instead of the `command -v` form.
 * @param all     Report each that applies (`whence -a`), not just the first.
 * @param flags   Search flags for find_command() (e.g., FC_DEFPATH).
 * @param ci      Receives find_command()'s answer.  Always set when the
 *                result is false.
 * @return true if anything was reported.
 */
UNITY_STATIC bool describe_in_shell(const char *name, bool verbose, bool all,
                                    unsigned flags, cmdinfo *ci) {
    bool found = false;
    const alias *al = alias_count ? alias_find(name) : nullptr;
    if (al) {
        if (verbose) {
            out_printf(&out1, "%s is an alias for ", name);
            out_shown_listing(&out1, al->value);
        } else {
            out_printf(&out1, "alias %s=", name);
            out_quote_listing(&out1, al->value);
        }
        out_putc(&out1, '\n');
        if (!all)
            return true;
        found = true;
    }
    if (parser_is_keyword(name)) {
        describe_line(name, "a shell keyword", name, verbose);
        if (!all)
            return true;
        found = true;
    }
    find_command(name, ci, flags, nullptr);
    const char *what = nullptr;
    if (ci->kind == C_BUILTIN)
        what = ci->bi->flags & BI_SPECIAL ? "a special shell builtin"
                                          : "a shell builtin";
    else if (ci->kind == C_FUNC)
        what = "a shell function";
    if (what) {
        describe_line(name, what, name, verbose);
        found = true;
    }
    return found;
}

/**
 * @brief Say what a command name refers to.
 * @param name    The name.
 * @param verbose The `type` / `command -V` form instead of the terse
 *                `command -v` form.
 * @param flags   Search flags for find_command() (e.g., FC_DEFPATH).
 * @return 0 if found, 127 if not.
 */
UNITY_STATIC int describe_command(const char *name, bool verbose,
                                  unsigned flags) {
    cmdinfo ci;
    if (describe_in_shell(name, verbose, false, flags, &ci))
        return 0;
    if (ci.kind == C_EXTERNAL &&
        (access(ci.path, X_OK) == 0 || (SYS_MVS && sys_is_extlink(ci.path)))) {
        /* POSIX: as an absolute pathname, even when a PATH entry or the
         * name itself was relative (`PATH=. command -v ls`). */
        const char *path = ci.path;
        const char *pwd = var_get("PWD");
        if (path[0] != '/' && pwd && pwd[0] == '/') {
            while (path[0] == '.' && path[1] == '/')
                path += 2;
            strbuf sb;
            sb_init(&sb, &scratch);
            sb_puts(&sb, pwd);
            if (pwd[1])
                sb_putc(&sb, '/');
            sb_puts(&sb, path);
            path = sb_cstr(&sb);
        }
        describe_line(name, path, path, verbose);
        return 0;
    }
    if (verbose)
        sh_warn("%s: not found", name);
    return 127;
}

/**
 * @brief The `command` builtin when it is only asked to describe (`-v`, `-V`).
 *
 * Running a command through `command` is handled in simple_prep(), which
 * strips the prefix before the command is looked up.
 */
UNITY_STATIC int builtin_command(int argc, char **argv) {
    bool verbose = false;
    bool describe = false;
    bool defpath = false;
    opt_state st = {.idx = 1};
    int c;
    while ((c = next_opt(argc, argv, &st, "vVp", "command")) != 0) {
        if (c < 0)
            return 2;
        if (c == 'v') {
            describe = true;
            verbose = false;
        } else if (c == 'V') {
            describe = verbose = true;
        } else {
            defpath = true;
        }
    }
    int status = 0;
    unsigned flags = defpath ? FC_DEFPATH : 0;
    for (int i = st.idx; describe && i < argc; i++)
        status |= describe_command(argv[i], verbose, flags);
    return status;
}

/**
 * @brief The `type` builtin.
 */
static int b_type(int argc, char **argv) {
    int i = 1;
    if (i < argc && streq(argv[i], "--"))
        i++;
    int status = 0;
    for (; i < argc; i++)
        status |= describe_command(argv[i], true, 0);
    return status;
}

/**
 * @brief The `bind` builtin: `bind [-l] ['keys'=action ...]`.
 *
 * The notation is the BSD shells' (`bind '^[[A'=up-history`). The
 * defaults stay bash's.  Macros (`-m`) are not supported.
 */
static int b_bind(int argc, char **argv) {
    bool list = false;
    int status = 0;
    for (int i = 1; i < argc; i++) {
        if (streq(argv[i], "-l")) {
            list = true;
            continue;
        }
        if (streq(argv[i], "-m")) {
            sh_warn("bind: -m: macros are not supported");
            return 1;
        }
        if (edit_bind(argv[i]) < 0)
            status = 1;
    }
    if (list)
        edit_bind_list();
    return status;
}

/**
 * @brief The `hash` builtin: `hash [-r] [name...]`.
 */
static int b_hash(int argc, char **argv) {
    if (argc == 1) {
        hash_print();
        return 0;
    }
    int status = 0;
    for (int i = 1; i < argc; i++) {
        if (streq(argv[i], "-r")) {
            hash_clear();
            continue;
        }
        cmdinfo ci;
        find_command(argv[i], &ci, FC_NOFUNC, nullptr);
        if (ci.kind == C_NOTFOUND) {
            sh_warn("hash: %s: not found", argv[i]);
            status = 1;
        }
    }
    return status;
}

/* ---- process attributes ---------------------------------------------- */

/**
 * @brief Format a file mode mask (symbolic `u=rwx,g=rx,o=rx` or octal) into
 *        `sb`, with a trailing newline.
 */
UNITY_STATIC void builtin_umask_format(mode_t mask, bool symbolic, strbuf *sb) {
    if (symbolic) {
        static const char who[] = "ugo";
        for (int i = 0; i < 3; i++) {
            unsigned bits = (~mask >> (6 - 3 * i)) & 7u;
            if (i)
                sb_putc(sb, ',');
            sb_putc(sb, who[i]);
            sb_putc(sb, '=');
            if (bits & 4u)
                sb_putc(sb, 'r');
            if (bits & 2u)
                sb_putc(sb, 'w');
            if (bits & 1u)
                sb_putc(sb, 'x');
        }
        sb_putc(sb, '\n');
    } else {
        char buf[8];
        int n = snprintf(buf, sizeof buf, "%04o\n", (unsigned)mask);
        if (n > 0)
            sb_put(sb, buf, (size_t)n);
    }
}

/**
 * @brief Apply a symbolic mode such as `g-w,o=` to a mask.
 * @param s     The mode text.
 * @param maskp The current mask. Updated.
 * @return false if the text is not a valid mode.
 */
static bool parse_symbolic_umask(const char *s, mode_t *maskp) {
    mode_t perms = ~*maskp & 0777;
    while (*s) {
        mode_t who = 0;
        for (; *s == 'u' || *s == 'g' || *s == 'o' || *s == 'a'; s++) {
            who |= *s == 'u'   ? 0700u
                   : *s == 'g' ? 0070u
                   : *s == 'o' ? 0007u
                               : 0777u;
        }
        if (!who)
            who = 0777;
        bool saw_op = false;
        while (*s == '+' || *s == '-' || *s == '=') {
            saw_op = true;
            char op = *s++;
            mode_t bits = 0;
            for (; *s; s++) {
                if (*s == 'r') {
                    bits |= 0444u;
                } else if (*s == 'w') {
                    bits |= 0222u;
                } else if (*s == 'x') {
                    bits |= 0111u;
                } else if (*s == 'X') {
                    if (perms & 0111u)
                        bits |= 0111u;
                } else if (*s == 'u' || *s == 'g' || *s == 'o') {
                    unsigned src = *s == 'u'   ? (perms >> 6) & 7u
                                   : *s == 'g' ? (perms >> 3) & 7u
                                               : perms & 7u;
                    bits |= (src << 6) | (src << 3) | src;
                } else {
                    break;
                }
            }
            bits &= who;
            if (op == '+')
                perms |= bits;
            else if (op == '-')
                perms &= ~bits;
            else
                perms = (perms & ~who) | bits;
        }
        if (!saw_op)
            return false;
        if (*s == ',')
            s++;
        else if (*s)
            return false;
    }
    *maskp = ~perms & 0777;
    return true;
}

/**
 * @brief Parse `umask [-S] [mask]` without changing the process mask.
 *
 * For an octal mask operand no umask() syscall is issued; for a query or a
 * symbolic mask the current mask is read once and restored immediately.
 *
 * @param argc         Argument count.
 * @param argv         Arguments.
 * @param mask_out     Receives the parsed (or current) mask.
 * @param has_mask     Receives true if a new mask operand was given.
 * @param symbolic_out Receives true if `-S` was specified.
 * @return 0 on success, or 1 on an invalid mask.
 */
UNITY_STATIC int builtin_umask_parse(int argc, char **argv, mode_t *mask_out,
                                     bool *has_mask, bool *symbolic_out) {
    int i = 1;
    bool symbolic = false;
    if (i < argc && streq(argv[i], "-S")) {
        symbolic = true;
        i++;
    }
    if (i < argc && streq(argv[i], "--"))
        i++;
    *symbolic_out = symbolic;
    if (i >= argc) {
        mode_t cur = umask(0);
        umask(cur);
        *mask_out = cur;
        *has_mask = false;
        return 0;
    }
    const char *arg = argv[i];
    mode_t mask;
    if (arg[0] >= '0' && arg[0] <= '7') {
        char *end;
        unsigned long v = strtoul(arg, &end, 8);
        if (*end || v > 0777) {
            sh_warn("umask: %s: bad mask", arg);
            return 1;
        }
        mask = (mode_t)v;
    } else {
        mask = umask(0);
        umask(mask);
        if (!parse_symbolic_umask(arg, &mask)) {
            sh_warn("umask: %s: bad mask", arg);
            return 1;
        }
    }
    *mask_out = mask;
    *has_mask = true;
    return 0;
}

/**
 * @brief The `umask` builtin: `umask [-S] [mask]`.
 */
static int b_umask(int argc, char **argv) {
    mode_t mask = 0;
    bool has_mask = false;
    bool symbolic = false;
    int rc = builtin_umask_parse(argc, argv, &mask, &has_mask, &symbolic);
    if (rc)
        return rc;
    if (!has_mask) {
        strbuf sb;
        sb_init(&sb, &scratch);
        builtin_umask_format(mask, symbolic, &sb);
        out_puts(&out1, sb_cstr(&sb));
        return 0;
    }
    umask(mask);
    return 0;
}

/**
 * @brief The `times` builtin: CPU time used by the shell and by its children.
 */
static int b_times([[maybe_unused]] int argc, [[maybe_unused]] char **argv) {
    struct tms t;
    long hz = sysconf(_SC_CLK_TCK);
    times(&t);
    const clock_t v[4] = {t.tms_utime, t.tms_stime, t.tms_cutime, t.tms_cstime};
    for (int i = 0; i < 4; i++) {
        double secs = (double)v[i] / (double)hz;
        out_printf(&out1, "%dm%.2fs%c", (int)(secs / 60),
                   secs - 60 * (int)(secs / 60), i % 2 ? '\n' : ' ');
    }
    return 0;
}

/* ---- the table ------------------------------------------------------- */

/**
 * @brief The `builtin` builtin: run a builtin directly, or load/unload/list
 *        dynamically loadable `.so` builtin plugins.
 *
 *     builtin [-l]                         list active builtins
 *     builtin -f module.so [name...]       load plugin builtins
 *     builtin -d name...                   unload dynamic builtins
 *     builtin [--] name [arg...]           run builtin `name`
 */
static int b_builtin(int argc, char **argv) {
    const char *load_path = nullptr;
    bool unload = false;
    bool list = false;
    opt_state st = {.idx = 1};
    int c;
    while ((c = next_opt(argc, argv, &st, "f:dl", "builtin")) != 0) {
        if (c < 0)
            return 2;
        if (c == 'f')
            load_path = st.arg;
        else if (c == 'd')
            unload = true;
        else if (c == 'l')
            list = true;
    }
    int i = st.idx;
    if ((load_path != nullptr) + unload + list > 1) {
        sh_warn("usage: builtin [-l | -f module [name...] | -d name... |"
                " name [arg...]]");
        return 2;
    }
    if (load_path)
        return dynbuiltin_load(load_path, argc - i, argv + i);
    if (unload)
        return dynbuiltin_unload(argc - i, argv + i);
    if (list) {
        if (i < argc) {
            sh_warn("usage: builtin -l");
            return 2;
        }
        dynbuiltin_list();
        return 0;
    }
    if (i >= argc)
        return 0;
    const builtin *bi = cmd_builtin_get(argv[i]);
    if (bi)
        return builtin_invoke(bi, argc - i, argv + i);
    sh_warn("builtin: %s: not a shell builtin", argv[i]);
    return 1;
}

const builtin builtins[] = {
#if SYS_MVS
    /* builtin_zos.c.  `free` in particular must not hide procps on Linux. */
    {"alloc", builtin_alloc, 0},
    {"free", builtin_free, BI_FORK},
    {"steplib", builtin_steplib, BI_FORK},
    {"sysinfo", builtin_sysinfo, BI_PURE | BI_WRITER},
    {"tag", builtin_tag, 0},
    {"withdd", builtin_withdd, BI_FORK},
#endif
    {".", b_dot, BI_SPECIAL},
    {":", b_true, BI_SPECIAL | BI_PURE | BI_WRITER},
    {"[", builtin_test, BI_PURE},
    {"alias", builtin_alias, BI_FORK},
    {"autoload", builtin_typeset, BI_FORK},
    {"bg", builtin_bg, BI_FORK},
    {"bind", b_bind, BI_FORK},
    {"break", b_break, BI_SPECIAL},
    {"builtin", b_builtin, BI_FORK},
    {"cd", b_cd, BI_CD},
    {"chdir", b_cd, BI_CD},
    {"command", builtin_command, 0},
    {"complete", builtin_complete, BI_FORK},
    {"continue", b_continue, BI_SPECIAL},
    {"dirs", b_dirs, 0},
    {"echo", b_echo, BI_PURE | BI_WRITER},
    {"eval", b_eval, BI_SPECIAL},
    {"exec", builtin_exec, BI_SPECIAL | BI_FORK},
    {"exit", b_exit, BI_SPECIAL},
    {"export", b_export, BI_SPECIAL},
    {"false", b_false, BI_PURE | BI_WRITER},
    {"fc", builtin_fc, BI_FORK},
    {"fg", builtin_fg, BI_FORK},
    {"functions", builtin_typeset, 0},
    {"getopts", b_getopts, 0},
    {"hash", b_hash, BI_FORK},
    {"integer", builtin_typeset, 0},
    {"jobs", builtin_jobs, BI_PURE},
    {"kill", builtin_kill, BI_FORK},
    {"let", builtin_let, 0},
    {"local", b_local, 0},
    {"popd", b_popd, BI_FORK},
    {"print", builtin_print, BI_PURE | BI_WRITER},
    {"printf", builtin_printf, BI_PURE | BI_WRITER},
    {"pushd", b_pushd, BI_FORK},
    {"pwd", b_pwd, BI_PURE | BI_WRITER},
    {"read", b_read, 0},
    {"readonly", b_readonly, BI_SPECIAL},
    {"return", b_return, BI_SPECIAL},
    {"set", b_set, BI_SPECIAL},
    {"setvar", builtin_setvar, 0},
    {"shift", b_shift, BI_SPECIAL},
    {"test", builtin_test, BI_PURE},
    {"times", b_times, BI_SPECIAL},
    {"trap", builtin_trap, BI_SPECIAL | BI_FORK},
    {"true", b_true, BI_PURE | BI_WRITER},
    {"type", b_type, BI_PURE | BI_WRITER},
    {"typeset", builtin_typeset, 0},
    {"ulimit", builtin_ulimit, BI_FORK},
    {"umask", b_umask, BI_FORK | BI_UMASK},
    {"unalias", builtin_unalias, BI_FORK},
    {"unset", b_unset, BI_SPECIAL},
    {"wait", builtin_wait, BI_FORK},
    {"whence", builtin_whence, BI_PURE | BI_WRITER},
};

/**
 * @brief Number of entries in #builtins.
 */
const size_t nbuiltins = ARRAY_LEN(builtins);
