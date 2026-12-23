/**
 * @file main.c
 * @brief Options, startup and exit.
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "exec.h"
#include "var.h"
#include "interact.h"
#include "parser.h"

#ifdef __MVS__
/* Language Environment's heap pools for the shell's many small, short-lived
 * allocations.  HEAPPOOLS64 is OFF by default; ON took 5-14% off the CPU of
 * interpreter-bound benchmarks on z16 (docs/notes/le-runopts-ab-2026-12-22.md).
 * LE's suggested cell sizes and a larger LIBHEAP64 gained nothing more, and
 * start-up did not change.  _CEE_RUNOPTS still overrides it (zos-heapcheck). */
#pragma runopts(HEAPPOOLS64(ON))
#endif

#ifndef environ /* z/OS <stdlib.h> defines it as a macro */
extern char **environ;
#endif

options opt;
const char *arg0;
int cur_lineno;
int func_lineno_base;

static const char *invoked_as; /**< argv[0] */
static char *start_dir;        /**< cwd at startup, if invoked_as is relative */
static bool startup;           /**< parsing the shell's own command line */
static bool opt_command;       /**< -c */
static bool opt_login;         /**< -l */

/* ---- options --------------------------------------------------------- */

/**
 * @brief The options: letter, long name and where the value lives.
 */
static const struct {
    char letter; /**< '\0' if the option only has a name */
    const char *name;
    bool *value;
    bool startup_only;
} option_table[] = {
#define OPTION_ROW(field, letter, name, startup_only)                          \
    {letter, name, &opt.field, startup_only},
    SHELL_OPTIONS(OPTION_ROW)
#undef OPTION_ROW
};

static bool monitor_given;    /**< -m or +m appeared on the command line */
static bool histexpand_given; /**< -H or +H appeared on the command line */

/**
 * @brief Give up the privileges a set-ID shell was started with.
 *
 * A shell runs whatever it is given, so a set-user-ID or set-group-ID copy
 * would hand its owner's identity to everyone who runs it.  Unless -p
 * (privileged) is on, the shell takes its real IDs instead, as bash, dash
 * and mksh do; `set +p` does the same later.  setregid() and setreuid()
 * with both IDs given also replace the saved set-IDs, so the privileges
 * cannot be taken back, and on z/OS they change the MVS identity of the
 * address space with them.  The group goes first: once the user ID is
 * dropped, the group may no longer be changeable.  On Linux, capabilities
 * the shell's file gave it (`setcap`) are given up too: they are the same
 * kind of privilege without a change of ID.  If anything is left
 * afterwards, the shell stops rather than run with privileges nobody
 * asked for.
 */
static void drop_privileges(void) {
    gid_t gid = getgid();
    uid_t uid = getuid();
    errno = 0;
    if (setregid(gid, gid) < 0 || setreuid(uid, uid) < 0 || getegid() != gid ||
        geteuid() != uid || !sys_drop_caps()) {
        sh_warn("cannot give up set-ID privileges: %s",
                strerror(errno ? errno : EPERM));
        exit_shell(2);
    }
}

/**
 * @brief Apply the side effects of changing one option.
 * @param value The option's storage.
 * @param on    Its new value.
 */
static void option_changed(const bool *value, bool on) {
    /* The editing modes exclude each other. */
    if (value == &opt.emacs && on) {
        opt.vi = false;
        opt.gmacs = false;
    } else if (value == &opt.vi && on) {
        opt.emacs = false;
        opt.gmacs = false;
    } else if (value == &opt.gmacs && on) {
        opt.emacs = false;
        opt.vi = false;
    } else if (value == &opt.monitor && startup) {
        monitor_given = true;
    } else if (value == &opt.histexpand && startup) {
        histexpand_given = true;
    } else if (value == &opt.privileged && !on && !startup && sys_setid()) {
        drop_privileges();
    }
}

/**
 * @brief Set or clear an option by its letter.
 * @return false if there is no such option.
 */
static bool option_set_letter(int letter, bool on) {
    if (startup && letter == 'c') {
        opt_command = on;
        return true;
    }
    if (startup && letter == 'l') {
        opt_login = on;
        return true;
    }
    /* z/OS BPX1SPN invokes `$SHELL -S script` under _BPX_SPAWN_SCRIPT=YES. */
    if (startup && letter == 'S' && on)
        return true;
    for (size_t i = 0; i < ARRAY_LEN(option_table); i++) {
        if (option_table[i].letter == letter &&
            (startup || !option_table[i].startup_only)) {
            *option_table[i].value = on;
            option_changed(option_table[i].value, on);
            return true;
        }
    }
    return false;
}

/**
 * @brief Set or clear an option by its `-o` name.
 * @return false if there is no such option.
 */
static bool option_set_name(const char *name, bool on) {
    for (size_t i = 0; i < ARRAY_LEN(option_table); i++) {
        if (streq(option_table[i].name, name) &&
            (startup || !option_table[i].startup_only)) {
            *option_table[i].value = on;
            option_changed(option_table[i].value, on);
            return true;
        }
    }
    return false;
}

/**
 * @brief Is a shell option on?  (`[[ -o name ]]`.)
 * @param name The option's long name.
 * @return 1 if it is on, 0 if off, -1 if there is no such option.
 */
UNITY_STATIC int option_is_set(const char *name) {
    for (size_t i = 0; i < ARRAY_LEN(option_table); i++) {
        if (streq(option_table[i].name, name))
            return *option_table[i].value;
    }
    return -1;
}

/**
 * @brief Print every option (`set -o`), or as commands that restore them
 * (`set +o`).
 */
static void options_print(bool as_commands) {
    for (size_t i = 0; i < ARRAY_LEN(option_table); i++) {
        if (as_commands && option_table[i].startup_only)
            continue;
        bool on = *option_table[i].value;
        if (as_commands)
            out_printf(&out1, "set %co %s\n", on ? '-' : '+',
                       option_table[i].name);
        else
            out_printf(&out1, "%-12s %s\n", option_table[i].name,
                       on ? "on" : "off");
    }
}

/**
 * @brief The value of `$-`.
 */
UNITY_STATIC const char *option_letters(void) {
    static char buf[ARRAY_LEN(option_table) + 1];
    size_t n = 0;
    for (size_t i = 0; i < ARRAY_LEN(option_table); i++) {
        if (option_table[i].letter && *option_table[i].value)
            buf[n++] = option_table[i].letter;
    }
    buf[n] = '\0';
    return buf;
}

/**
 * @brief Process option arguments as `set` does.
 * @param argc       Argument count.
 * @param argv       Arguments. Argv[0] is skipped.
 * @param set_params Set when the operands (even if there are none) are
 *                   meant to replace the positional parameters.
 * @return Index of the first operand.
 */
UNITY_STATIC int parse_set_options(int argc, char **argv, bool *set_params) {
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (streq(a, "--")) {
            i++;
            *set_params = true;
            break;
        }
        if (streq(a, "-")) {
            if (!startup) {
                opt.xtrace = false;
                opt.verbose = false;
            }
            i++;
            break;
        }
        if ((a[0] != '-' && a[0] != '+') || !a[1])
            break;
        bool on = a[0] == '-';
        for (const char *p = a + 1; *p; p++) {
            if (*p == 'o') {
                if (i + 1 >= argc) {
                    options_print(!on);
                    continue;
                }
                if (!option_set_name(argv[++i], on))
                    sh_error("%s: bad option name", argv[i]);
            } else if (!option_set_letter(*p, on)) {
                sh_error("%c%c: bad option", a[0], *p);
            }
        }
    }
    if (i < argc)
        *set_params = true;
    return i;
}

/* ---- identity -------------------------------------------------------- */

/**
 * @brief `$$`: process ID of the original shell, also in subshells.
 */
UNITY_STATIC pid_t shell_pid(void) {
    static pid_t pid;
    if (!pid)
        pid = getpid();
    return pid;
}

/**
 * @brief The path of this shell, for running scripts that have no `#!` line.
 *
 * Worked out the first time it is needed.
 */
UNITY_STATIC const char *shell_path(void) {
    static const char *path;
    if (path)
        return path;
    const char *name = invoked_as;
    if (name[0] == '-')
        name++;
    if (name[0] == '/') {
        path = name;
    } else if (strchr(name, '/')) {
        size_t len = strlen(start_dir) + strlen(name) + 2;
        char *full = xmalloc(len);
        snprintf(full, len, "%s/%s", start_dir, name);
        path = full;
    } else {
        const char *search = var_get("PATH");
        char *found = search ? path_search(name, search, true) : nullptr;
        path = found ? xstrdup(found) : "/bin/sh";
    }
    return path;
}

/* ---- exit ------------------------------------------------------------ */

/**
 * @brief Leave the shell: run the EXIT trap, save history, hand back the
 * terminal, flush output.
 * @param status Exit status (the EXIT trap may change it by calling exit).
 */
void exit_shell(int status) {
    static bool exiting;
    volatile int code = status; /* survives the longjmp below */
    if (!exiting) {
        exiting = true;
        exitstatus = status;
        jmploc jl;
        if (setjmp(jl.buf) == 0) {
            exc_catch(&jl);
            trap_run_exit();
        } else if (exc_code == EXC_EXIT) {
            code = exitstatus; /* the trap called exit itself */
        }
    }
    exc_handler = nullptr;
    if (!in_subshell) {
        interact_exit();
        jc_exit();
    }
    if (!in_subshell && var_get("ZASH_PROCSTAT"))
        out_printf(&out2, "zash: spawns=%ld forks=%ld\n", stat_spawns,
                   stat_forks);
    flush_all();
    read_sync(); /* the next process to read the file starts after the line */
    _exit(code);
}

/* ---- startup --------------------------------------------------------- */

/**
 * @brief Open a script on a descriptor above the ones scripts can name.
 *
 * A script can name only descriptors 0 to SYS_NFD - 1 (10 of them) directly,
 * so the script's own descriptor is moved above that range.
 */
static int open_script(const char *path) {
    int fd = sys_open(path, O_RDONLY, 0);
    if (fd < 0)
        return -1;
    /* open() accepts a directory; z/OS then reads it as empty, so say so. */
    struct stat st;
    if (fstat(fd, &st) == 0 && S_ISDIR(st.st_mode)) {
        errno = EISDIR;
        return close_err(fd);
    }
    int high = sys_dupfd(fd, SYS_NFD);
    if (high < 0)
        return close_err(fd);
    close(fd);
    return high;
}

/**
 * @brief Run the commands in a file, if it exists (profile and ENV files).
 *
 * A failure in a startup file is reported and the shell carries on: these
 * files are only read by an interactive shell, and an interactive shell
 * does not exit for a command that fails (a `.kshrc` full of another
 * shell's builtins must not lock the user out).  `exit` in the file still
 * exits. Parsing errors do not produce a prompt line, because there is
 * no interactive input here.
 *
 * @return true if the file could be opened and sourced.
 */
static bool source_file(const char *path) {
    int fd = open_script(path);
    if (fd < 0)
        return false;
    input_push_fd(fd, false);
    run_input(RI_RECOVER);
    input_pop();
    return true;
}

/**
 * @brief Source `HOME`/`dot_name` if `HOME` is set and the file exists.
 */
static void source_home_rc(const char *dot_name) {
    const char *home = var_get("HOME");
    if (home && *home) {
        char path[PATH_MAX];
        int n = snprintf(path, sizeof path, "%s/%s", home, dot_name);
        if (n > 0 && (size_t)n < sizeof path) /* truncated: another file */
            (void)source_file(path);
    }
}

/**
 * @brief Source `<dir>/../etc/zashrc` relative to `exe`, if present.
 * @return true if the file existed and was sourced.
 */
static bool source_bindir_zashrc(const char *exe) {
    const char *slash = strrchr(exe, '/');
    if (!slash || slash == exe)
        return false;
    ptrdiff_t dlen = slash - exe;
    if (dlen > INT_MAX)
        return false;
    char path[PATH_MAX];
    int n = snprintf(path, sizeof path, "%.*s/../etc/zashrc", (int)dlen, exe);
    if (n <= 0 || (size_t)n >= sizeof path)
        return false;
    return source_file(path);
}

/**
 * @brief Fall back to `<prefix>/etc/zashrc` beside the shell binary.
 *
 * Relocatable installs (zopen, z/OS RPM) keep `etc/zashrc` under their own
 * prefix instead of `/etc/zashrc`. Try `shell_path()` directly and then its
 * symlink target (zopen links `usr/local/bin/zash` into the active package).
 */
static void source_prefix_zashrc(void) {
    const char *sp = shell_path();
    if (source_bindir_zashrc(sp))
        return;
    char resolved[PATH_MAX];
    if (realpath(sp, resolved) && !streq(resolved, sp))
        (void)source_bindir_zashrc(resolved);
}

/**
 * @brief Source `sys_file` and then `HOME`/`dot_name` if present.
 */
static void read_rc_pair(const char *sys_file, const char *dot_name) {
    (void)source_file(sys_file);
    source_home_rc(dot_name);
}

/**
 * @brief Print the command-line synopsis.
 *
 * The option letters come from option_table, so the synopsis cannot fall
 * out of step with what the shell accepts.
 *
 * @param o     Where to write it.
 * @param full  Also list the `-o` option names (for `--help`).
 * @param brief Only the first synopsis line (for `--usage`).
 */
static void usage_print(output *o, bool full, bool brief) {
    /* Every table letter but s, plus l; sorted.  c and s get their own
       synopsis lines. */
    char letters[ARRAY_LEN(option_table) + 2];
    size_t n = 0;
    for (size_t i = 0; i < ARRAY_LEN(option_table); i++) {
        if (option_table[i].letter && option_table[i].letter != 's')
            letters[n++] = option_table[i].letter;
    }
    letters[n++] = 'l';
    for (size_t i = 1; i < n; i++) { /* insertion sort, ~15 letters */
        char c = letters[i];
        size_t j = i;
        for (; j > 0 && letters[j - 1] > c; j--)
            letters[j] = letters[j - 1];
        letters[j] = c;
    }
    letters[n] = '\0';

    const char *name = arg0 ? arg0 : "zash";
    out_printf(o, "usage: %s [-+%s] [-+o option]... [script [arg...]]\n", name,
               letters);
    if (brief)
        return;
    out_printf(o,
               "       %s [-+%s] [-+o option]... -c command [name [arg...]]\n",
               name, letters);
    out_printf(o, "       %s [-+%s] [-+o option]... -s [arg...]\n", name,
               letters);
    if (!full)
        return;
    out_puts(o, "options:");
    size_t col = 8;
    for (size_t i = 0; i < ARRAY_LEN(option_table); i++) {
        size_t len = strlen(option_table[i].name);
        if (col + 1 + len > 72) {
            out_puts(o, "\n       ");
            col = 7;
        }
        out_putc(o, ' ');
        out_puts(o, option_table[i].name);
        col += 1 + len;
    }
    out_putc(o, '\n');
    out_puts(o, "long options: --help --usage --version\n");
}

/**
 * @brief Start the shell.
 *
 * Order: stack guard, variables, command table, options, signals, job
 * control, profiles and ENV, then commands from `-c`, a script, or stdin.
 */
int main(int argc, char **argv) {
    jmploc jl;
    const char *volatile script = nullptr;
    const char *volatile command = nullptr;
    volatile bool in_args = false; /* read after longjmp: must be volatile */
    bool ignored = false;

    stack_init();
    /* Never released, so that `scratch` always has a chunk: empty, it would
     * take one from the spare list and put it back for every command. */
    (void)arena_alloc(&scratch, 1);
    /* Decide once, before anything can change the IDs. */
    (void)sys_setid();
    /* A parent may leave SIGCHLD ignored, and then waitpid fails with ECHILD
     * for every child: reset it before anything is spawned. */
    trap_sig_default(SIGCHLD);
    invoked_as = argv[0] ? argv[0] : "zash";
    arg0 = invoked_as[0] == '-' ? invoked_as + 1 : invoked_as;
    if (arg0[0] != '/' && strchr(arg0, '/')) {
        char buf[PATH_MAX];
        start_dir = xstrdup(getcwd(buf, sizeof buf) ? buf : ".");
    }
    if (invoked_as[0] == '-')
        opt_login = true;

    var_init(environ);
    pwd_init();
    exec_init();
    fd_open_mask = sys_init();

    if (setjmp(jl.buf)) {
        if (in_args) /* the error was in the command line */
            usage_print(&out2, false, false);
        exit_shell(exitstatus);
    }
    exc_catch(&jl);

    /* Only as the first argument, so that it cannot be an operand. */
    if (argc > 1) {
        if (streq(argv[1], "--help")) {
            usage_print(&out1, true, false);
            exit_shell(0);
        }
        if (streq(argv[1], "--usage")) {
            usage_print(&out1, false, true);
            exit_shell(0);
        }
        if (streq(argv[1], "--version")) {
            out_printf(&out1, "zash %s\n", ZASH_VERSION);
            exit_shell(0);
        }
    }

    in_args = true;
    startup = true;
    int i = parse_set_options(argc, argv, &ignored);
    startup = false;
    if (sys_setid() && !opt.privileged)
        drop_privileges();

    if (opt_command) {
        if (i >= argc)
            sh_error("-c requires an argument");
        command = argv[i++];
        if (i < argc)
            arg0 = argv[i++];
    } else if (i < argc && !opt.stdin_cmds) {
        script = argv[i++];
        arg0 = script;
    }
    in_args = false;
    shellparam = (shparam){argc - i, argv + i, nullptr};

    if (!command && !script) {
        opt.stdin_cmds = true;
        if (isatty(0) && isatty(2))
            opt.interactive = true;
    }
    trap_init();
    if (opt.interactive && !monitor_given)
        opt.monitor = true; /* job control is the interactive default */
    jc_sync();
    if (opt.interactive) {
        if (!histexpand_given)
            opt.histexpand = true; /* as in bash; set +H turns it off */
        interact_init();
    }
    /*
     * A login shell reads the profiles, but not when it was started set-ID,
     * even after giving the privileges up (POSIX, and as bash): a set-ID
     * shell must not run a file the invoking user chose, and the same rule
     * covers ENV below.
     */
    if (opt_login && !sys_setid())
        read_rc_pair("/etc/profile", ".profile");
    /*
     * POSIX: ENV is parameter-expanded, and is not used when the real
     * and effective user or group IDs differ (a set-ID shell must not
     * run a file the invoking user chose).  When ENV is unset, fall back
     * to /etc/zashrc (or <prefix>/etc/zashrc beside the binary) and
     * ~/.zashrc; ENV='' disables all of them.
     */
    if (opt.interactive && !sys_setid()) {
        const char *env = var_get("ENV");
        if (!env) {
            if (!source_file("/etc/zashrc"))
                source_prefix_zashrc();
            source_home_rc(".zashrc");
        } else if (*env) {
            arena_marker mark = arena_mark(&scratch);
            const char *path = expand_quietly(env, false);
            if (*path)
                (void)source_file(path);
            arena_release(&scratch, mark);
        }
    }
    /*
     * History is loaded only now, so that a HISTFILE or HISTSIZE set in
     * a profile or the ENV file takes effect.  Loading it earlier would
     * read nothing, and saving at exit would then overwrite the file with
     * this session alone.
     */
    if (opt.interactive)
        hist_init();

    if (command) {
        input_push_string(command, strlen(command));
        run_input(RI_TOP | RI_EXEC_LAST);
    } else if (script) {
        int fd = open_script(script);
        if (fd < 0) {
            int perr = errno;
            sh_warn("cannot open %s: %s", script, strerror(perr));
            exit_shell(perr == ENOENT || perr == ENOTDIR ? 127 : 126);
        }
        input_push_fd(fd, false);
        run_input(RI_TOP);
    } else {
        input_push_fd(0, true);
        /* `sh -i <file`: interactive all the same, so it prompts. */
        if (opt.interactive)
            input->tty = true;
        run_input(RI_TOP);
    }
    exit_shell(exitstatus);
}
