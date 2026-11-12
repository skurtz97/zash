/*
 * main.c: options, startup and exit.
 */
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "exec.h"
#include "parser.h"

extern char **environ;

struct options opt;
const char *arg0;
int cur_lineno;

static const char *invoked_as; /* argv[0] */
static char *start_dir;        /* cwd at startup, if invoked_as is relative */
static bool startup;           /* parsing the shell's own command line */
static bool opt_command;       /* -c */
static bool opt_login;         /* -l */

/* ---- options --------------------------------------------------------- */

static const struct {
    char letter; /* '\0' if the option only has a name */
    const char *name;
    bool *value;
    bool startup_only;
} option_table[] = {
    {'a', "allexport", &opt.allexport, false},
    {'C', "noclobber", &opt.noclobber, false},
    {'e', "errexit", &opt.errexit, false},
    {'f', "noglob", &opt.noglob, false},
    {'i', "interactive", &opt.interactive, true},
    {'m', "monitor", &opt.monitor, false},
    {'n', "noexec", &opt.noexec, false},
    {'s', "stdin", &opt.stdin_cmds, true},
    {'u', "nounset", &opt.nounset, false},
    {'v', "verbose", &opt.verbose, false},
    {'x', "xtrace", &opt.xtrace, false},
    {'\0', "pipefail", &opt.pipefail, false},
};

bool option_set_letter(int letter, bool on) {
    if (startup && letter == 'c') {
        opt_command = on;
        return true;
    }
    if (startup && letter == 'l') {
        opt_login = on;
        return true;
    }
    for (size_t i = 0; i < ARRAY_LEN(option_table); i++) {
        if (option_table[i].letter == letter &&
            (startup || !option_table[i].startup_only)) {
            *option_table[i].value = on;
            return true;
        }
    }
    return false;
}

bool option_set_name(const char *name, bool on) {
    for (size_t i = 0; i < ARRAY_LEN(option_table); i++) {
        if (!strcmp(option_table[i].name, name) &&
            (startup || !option_table[i].startup_only)) {
            *option_table[i].value = on;
            return true;
        }
    }
    return false;
}

void options_print(bool as_commands) {
    for (size_t i = 0; i < ARRAY_LEN(option_table); i++) {
        bool on = *option_table[i].value;
        if (as_commands)
            out_printf(&out1, "set %co %s\n", on ? '-' : '+',
                       option_table[i].name);
        else
            out_printf(&out1, "%-12s %s\n", option_table[i].name,
                       on ? "on" : "off");
    }
}

/* The value of $-. */
const char *option_letters(void) {
    static char buf[ARRAY_LEN(option_table) + 1];
    size_t n = 0;
    for (size_t i = 0; i < ARRAY_LEN(option_table); i++) {
        if (option_table[i].letter && *option_table[i].value)
            buf[n++] = option_table[i].letter;
    }
    buf[n] = '\0';
    return buf;
}

/*
 * Process option arguments as `set` does.  Returns the index of the first
 * operand; *set_params is set when the operands (even if there are none)
 * are meant to replace the positional parameters.
 */
int parse_set_options(int argc, char **argv, bool *set_params) {
    int i = 1;
    for (; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--") || !strcmp(a, "-")) {
            i++;
            *set_params = true;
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

pid_t shell_pid(void) {
    static pid_t pid;
    if (!pid)
        pid = getpid();
    return pid;
}

/*
 * The path of this shell, for running scripts that have no "#!" line.
 * Worked out the first time it is needed.
 */
const char *shell_path(void) {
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

void exit_shell(int status) {
    static bool exiting;
    if (!exiting) {
        exiting = true;
        exitstatus = status;
        struct jmploc jl;
        if (setjmp(jl.buf) == 0) {
            exc_handler = &jl;
            trap_run_exit();
        } else if (exc_code == EXC_EXIT) {
            status = exitstatus; /* the trap called exit itself */
        }
    }
    exc_handler = nullptr;
    if (!in_subshell && var_get("ZASH_PROCSTAT"))
        out_printf(&out2, "zash: spawns=%ld forks=%ld\n", stat_spawns,
                   stat_forks);
    flush_all();
    _exit(status);
}

/* ---- startup --------------------------------------------------------- */

static int open_script(const char *path) {
    int fd = sys_open(path, O_RDONLY, 0);
    if (fd < 0)
        return -1;
    int high = sys_dupfd(fd, SYS_NFD);
    close(fd);
    return high;
}

static void source_file(const char *path) {
    int fd = open_script(path);
    if (fd < 0)
        return;
    input_push_fd(fd, false);
    run_input(0);
    input_pop();
}

static void read_profiles(void) {
    source_file("/etc/profile");
    const char *home = var_get("HOME");
    if (home) {
        char path[PATH_MAX];
        snprintf(path, sizeof path, "%s/.profile", home);
        source_file(path);
    }
}

int main(int argc, char **argv) {
    struct jmploc jl;
    const char *script = nullptr;
    const char *command = nullptr;
    bool ignored = false;

    stack_init();
    invoked_as = argv[0] ? argv[0] : "zash";
    arg0 = invoked_as[0] == '-' ? invoked_as + 1 : invoked_as;
    if (arg0[0] != '/' && strchr(arg0, '/')) {
        char buf[PATH_MAX];
        start_dir = xstrdup(getcwd(buf, sizeof buf) ? buf : ".");
    }
    if (invoked_as[0] == '-')
        opt_login = true;

    var_init(environ);
    exec_init();
    fd_open_mask = sys_init();

    if (setjmp(jl.buf))
        exit_shell(exitstatus);
    exc_handler = &jl;

    startup = true;
    int i = parse_set_options(argc, argv, &ignored);
    startup = false;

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
    shellparam = (struct shparam){argc - i, argv + i, nullptr};

    if (!command && !script) {
        opt.stdin_cmds = true;
        if (isatty(0) && isatty(2))
            opt.interactive = true;
    }
    trap_init();
    if (opt_login)
        read_profiles();
    if (opt.interactive) {
        const char *env = var_get("ENV");
        if (env && *env)
            source_file(env);
    }

    if (command) {
        input_push_string(command, strlen(command));
        run_input(RI_TOP | RI_EXEC_LAST);
    } else if (script) {
        int fd = open_script(script);
        if (fd < 0) {
            sh_warn("cannot open %s", script);
            exit_shell(127);
        }
        input_push_fd(fd, false);
        run_input(RI_TOP);
    } else {
        input_push_fd(0, true);
        run_input(RI_TOP);
    }
    exit_shell(exitstatus);
}
