/*
 * trap.c: signals, the `trap` and `kill` builtins.
 *
 * Handlers only record that a signal arrived.  Trap actions run from
 * trap_poll(), which the evaluator calls between commands.
 */
#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "exec.h"

constexpr int MAXSIG = 64;

static const struct {
    const char *name;
    int sig;
} signames[] = {
    {"HUP", SIGHUP},       {"INT", SIGINT},   {"QUIT", SIGQUIT},
    {"ILL", SIGILL},       {"ABRT", SIGABRT}, {"FPE", SIGFPE},
    {"KILL", SIGKILL},     {"SEGV", SIGSEGV}, {"PIPE", SIGPIPE},
    {"ALRM", SIGALRM},     {"TERM", SIGTERM}, {"USR1", SIGUSR1},
    {"USR2", SIGUSR2},     {"CHLD", SIGCHLD}, {"CONT", SIGCONT},
    {"STOP", SIGSTOP},     {"TSTP", SIGTSTP}, {"TTIN", SIGTTIN},
    {"TTOU", SIGTTOU},
#ifdef SIGBUS
    {"BUS", SIGBUS},
#endif
#ifdef SIGTRAP
    {"TRAP", SIGTRAP},
#endif
#ifdef SIGURG
    {"URG", SIGURG},
#endif
#ifdef SIGXCPU
    {"XCPU", SIGXCPU},
#endif
#ifdef SIGXFSZ
    {"XFSZ", SIGXFSZ},
#endif
#ifdef SIGVTALRM
    {"VTALRM", SIGVTALRM},
#endif
#ifdef SIGPROF
    {"PROF", SIGPROF},
#endif
#ifdef SIGWINCH
    {"WINCH", SIGWINCH},
#endif
};

/* Index 0 is the EXIT trap.  nullptr: default; "": ignore. */
static char *trap_action[MAXSIG + 1];
static volatile sig_atomic_t got_signal[MAXSIG + 1];
volatile sig_atomic_t trap_pending; /* number of the latest signal, or 0 */

static bool entry_checked[MAXSIG + 1];
static bool entry_ignored[MAXSIG + 1];
static sigset_t shell_ignored; /* ignored for the shell's own sake */
static bool have_shell_ignored;

static void on_signal(int sig) {
    got_signal[sig] = 1;
    trap_pending = sig;
}

static void set_handler(int sig, void (*handler)(int)) {
    struct sigaction sa = {.sa_handler = handler};
    sigemptyset(&sa.sa_mask);
    sigaction(sig, &sa, nullptr);
}

/* What a signal does in this shell when no trap is set for it. */
static void (*default_handler(int sig))(int) {
    if (opt.interactive) {
        if (sig == SIGINT)
            return on_signal;
        if (sig == SIGQUIT || sig == SIGTERM)
            return SIG_IGN;
    }
    return SIG_DFL;
}

/* An interactive shell survives ^C, ^\ and a stray SIGTERM. */
void trap_init(void) {
    if (!opt.interactive)
        return;
    set_handler(SIGINT, on_signal);
    set_handler(SIGQUIT, SIG_IGN);
    set_handler(SIGTERM, SIG_IGN);
    sigemptyset(&shell_ignored);
    sigaddset(&shell_ignored, SIGQUIT);
    sigaddset(&shell_ignored, SIGTERM);
    have_shell_ignored = true;
}

/* Signals a spawned child must have reset to their default action. */
const sigset_t *trap_spawn_defaults(void) {
    return have_shell_ignored ? &shell_ignored : nullptr;
}

/* POSIX: a signal ignored on entry to a non-interactive shell stays so. */
static bool ignored_on_entry(int sig) {
    if (opt.interactive)
        return false;
    if (!entry_checked[sig]) {
        struct sigaction sa;
        entry_checked[sig] = true;
        entry_ignored[sig] =
            sigaction(sig, nullptr, &sa) == 0 && sa.sa_handler == SIG_IGN;
    }
    return entry_ignored[sig];
}

static void set_trap(int sig, const char *action) {
    if (sig && ignored_on_entry(sig))
        return;
    free(trap_action[sig]);
    trap_action[sig] = action ? xstrdup(action) : nullptr;
    if (!sig)
        return;
    if (!action)
        set_handler(sig, default_handler(sig));
    else if (!*action)
        set_handler(sig, SIG_IGN);
    else
        set_handler(sig, on_signal);
}

/* Run the actions of any signals that have arrived. */
void trap_poll(void) {
    static bool running;
    if (running)
        return;
    running = true;
    while (trap_pending) {
        trap_pending = 0;
        for (int sig = 1; sig <= MAXSIG; sig++) {
            if (!got_signal[sig])
                continue;
            got_signal[sig] = 0;
            const char *action = trap_action[sig];
            if (action && *action) {
                /* Run a copy: the action may replace its own trap. */
                int saved = exitstatus;
                struct arena_mark mark = arena_mark(&scratch);
                eval_string(arena_strndup(&scratch, action, strlen(action)), 0);
                arena_release(&scratch, mark);
                exitstatus = saved;
            } else if (sig == SIGINT && opt.interactive) {
                running = false;
                out_putc(&out2, '\n');
                out_flush(&out2);
                exitstatus = 128 + SIGINT;
                exc_raise(EXC_ERROR);
            }
        }
    }
    running = false;
}

/* In a subshell, traps are forgotten; ignored signals stay ignored. */
void trap_reset_child(void) {
    for (int sig = 0; sig <= MAXSIG; sig++) {
        if (!trap_action[sig] || !*trap_action[sig])
            continue;
        free(trap_action[sig]);
        trap_action[sig] = nullptr;
        if (sig)
            set_handler(sig, SIG_DFL);
    }
    if (have_shell_ignored) {
        set_handler(SIGINT, SIG_DFL);
        set_handler(SIGQUIT, SIG_DFL);
        set_handler(SIGTERM, SIG_DFL);
        have_shell_ignored = false;
    }
}

bool trap_has_exit(void) {
    return trap_action[0] && *trap_action[0];
}

void trap_run_exit(void) {
    char *action = trap_action[0];
    if (!action)
        return;
    trap_action[0] = nullptr;
    if (*action)
        eval_string(action, 0);
    free(action);
}

/* ---- signal names ---------------------------------------------------- */

static const char *signal_name(int sig) {
    if (sig == 0)
        return "EXIT";
    for (size_t i = 0; i < ARRAY_LEN(signames); i++) {
        if (signames[i].sig == sig)
            return signames[i].name;
    }
    return nullptr;
}

/* A signal number or name (with or without "SIG"); -1 if unknown. */
static int signal_number(const char *s) {
    long n;
    if (isdigit((unsigned char)*s))
        return parse_long(s, &n) && n >= 0 && n <= MAXSIG ? (int)n : -1;
    if (!strcasecmp(s, "EXIT"))
        return 0;
    if (!strncasecmp(s, "SIG", 3))
        s += 3;
    for (size_t i = 0; i < ARRAY_LEN(signames); i++) {
        if (!strcasecmp(signames[i].name, s))
            return signames[i].sig;
    }
    return -1;
}

static void print_signal(int sig) {
    const char *name = signal_name(sig);
    if (name)
        out_puts(&out1, name);
    else
        out_printf(&out1, "%d", sig);
}

/* ---- builtins -------------------------------------------------------- */

int builtin_trap(int argc, char **argv) {
    int i = 1;
    if (i < argc && !strcmp(argv[i], "--"))
        i++;
    if (i >= argc) {
        for (int sig = 0; sig <= MAXSIG; sig++) {
            if (!trap_action[sig])
                continue;
            out_puts(&out1, "trap -- ");
            out_quote(&out1, trap_action[sig]);
            out_putc(&out1, ' ');
            print_signal(sig);
            out_putc(&out1, '\n');
        }
        return 0;
    }
    const char *action = nullptr;
    if (!strcmp(argv[i], "-"))
        i++;
    else if (!isdigit((unsigned char)argv[i][0]))
        action = argv[i++];

    int status = 0;
    for (; i < argc; i++) {
        int sig = signal_number(argv[i]);
        if (sig < 0) {
            sh_warn("trap: %s: bad signal", argv[i]);
            status = 1;
            continue;
        }
        set_trap(sig, action);
    }
    return status;
}

int builtin_kill(int argc, char **argv) {
    int sig = SIGTERM;
    int i = 1;
    if (i < argc && !strcmp(argv[i], "-l")) {
        if (i + 1 < argc) {
            long n;
            if (!parse_long(argv[i + 1], &n))
                return 2;
            print_signal((int)(n > 128 ? n - 128 : n));
            out_putc(&out1, '\n');
            return 0;
        }
        for (size_t k = 0; k < ARRAY_LEN(signames); k++)
            out_printf(&out1, "%s%s", k ? " " : "", signames[k].name);
        out_putc(&out1, '\n');
        return 0;
    }
    if (i < argc && !strcmp(argv[i], "-s")) {
        sig = i + 1 < argc ? signal_number(argv[i + 1]) : -1;
        i += 2;
    } else if (i < argc && !strcmp(argv[i], "--")) {
        i++;
    } else if (i < argc && argv[i][0] == '-' && argv[i][1]) {
        sig = signal_number(argv[i] + 1);
        i++;
    }
    if (sig < 0) {
        sh_warn("kill: bad signal");
        return 2;
    }
    if (i >= argc) {
        sh_warn("kill: usage: kill [-s signal | -signal] pid ...");
        return 2;
    }
    int status = 0;
    for (; i < argc; i++) {
        long pid;
        if (!parse_long(argv[i], &pid)) {
            sh_warn("kill: %s: bad process id", argv[i]);
            status = 1;
        } else if (kill((pid_t)pid, sig) < 0) {
            sh_warn("kill: %s: %s", argv[i], strerror(errno));
            status = 1;
        }
    }
    return status;
}
