/**
 * @file trap.c
 * @brief Signals, and the `trap` and `kill` builtins.
 *
 * Handlers only record that a signal arrived.  Trap actions run from
 * trap_poll(), which the evaluator calls between commands.
 */
#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "exec.h"
#include "sys.h"

/**
 * @brief Highest signal number the shell handles.
 */
static constexpr int MAXSIG = 64;

/**
 * @brief Signal names and numbers.
 */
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

/** @brief Pseudo-signal number of the Korn shell ERR trap. */
static constexpr int TRAP_ERR = MAXSIG + 1;
/** @brief Pseudo-signal number of the Korn shell DEBUG trap. */
static constexpr int TRAP_DEBUG = MAXSIG + 2;
static constexpr int TRAP_MAX = TRAP_DEBUG;

/**
 * @brief Trap actions.  Index 0 is the EXIT trap, TRAP_ERR is ERR, and
 * TRAP_DEBUG is DEBUG. nullptr means default, an empty string means ignore.
 */
static char *trap_action[TRAP_MAX + 1];

/**
 * @brief In a subshell: the traps of the shell that started it, kept for
 * printing only.
 *
 * POSIX wants `$(trap)` to print the invoking shell's traps even though
 * the subshell's own traps have been reset.
 */
static char *parent_action[TRAP_MAX + 1];
/**
 * @brief parent_action is what `trap` should print (no trap has been set in
 * this subshell yet).
 */
static bool show_parent;

bool trap_err_set;
bool trap_debug_set;
static bool jobctl; /**< job control is on: the tty stop signals are ignored */
static volatile sig_atomic_t got_signal[MAXSIG + 1];
volatile sig_atomic_t trap_pending; /* number of the latest signal, or 0 */

static bool entry_checked[MAXSIG + 1];
static bool entry_ignored[MAXSIG + 1];
static sigset_t shell_ignored; /**< ignored for the shell's own sake */
static bool have_shell_ignored;

/**
 * @brief The signal handler: just record the signal.
 */
static void on_signal(int sig) {
    got_signal[sig] = 1;
    trap_pending = sig;
}

/**
 * @brief Install a handler (or SIG_IGN / SIG_DFL) for a signal.
 */
static void set_handler(int sig, void (*handler)(int)) {
    struct sigaction sa = {.sa_handler = handler};
    sigemptyset(&sa.sa_mask);
    sigaction(sig, &sa, nullptr);
}

/**
 * @brief Put a signal back to SIG_DFL.
 *
 * For the two places that must not inherit or keep a handler: a parent's
 * ignored SIGCHLD (waitpid then fails with ECHILD for every child) and a
 * pipeline child that must die on SIGPIPE.
 *
 * @param sig The signal.
 */
UNITY_STATIC void trap_sig_default(int sig) {
    set_handler(sig, SIG_DFL);
}

/**
 * @brief What a signal does in this shell when no trap is set for it.
 */
static void (*default_handler(int sig))(int) {
    if (jobctl && (sig == SIGTSTP || sig == SIGTTIN || sig == SIGTTOU))
        return SIG_IGN;
    if (opt.interactive) {
        if (sig == SIGINT)
            return on_signal;
        if (sig == SIGQUIT || sig == SIGTERM)
            return SIG_IGN;
    }
    return SIG_DFL;
}

/**
 * @brief Set up signals at startup: an interactive shell survives `^C`, `^\`
 * and a stray SIGTERM.
 */
UNITY_STATIC void trap_init(void) {
    sigemptyset(&shell_ignored);
    if (!opt.interactive)
        return;
    sigaddset(&shell_ignored, SIGQUIT);
    sigaddset(&shell_ignored, SIGTERM);
    have_shell_ignored = true;

    sys_sigact acts[2] = {};
    sigemptyset(&acts[0].signals);
    sigaddset(&acts[0].signals, SIGINT);
    acts[0].handler = on_signal;
    acts[1].signals = shell_ignored;
    acts[1].handler = SIG_IGN;
    sys_sigaction_set(acts, 2);
}

/**
 * @brief Ignore, or stop ignoring, the terminal stop signals.
 *
 * A shell doing job control must not be stopped by `^Z` (SIGTSTP) or by
 * touching the terminal while a job owns it (SIGTTIN, SIGTTOU).  The
 * signals are remembered in the set that children get reset to default.
 *
 * @param on true when job control is being switched on.
 */
UNITY_STATIC void trap_jobctl(bool on) {
    static const int sigs[] = {SIGTSTP, SIGTTIN, SIGTTOU};
    jobctl = on;
    sys_sigact act = {.handler = on ? SIG_IGN : SIG_DFL};
    sigemptyset(&act.signals);
    bool any = false;
    for (size_t i = 0; i < ARRAY_LEN(sigs); i++) {
        if (trap_action[sigs[i]])
            continue; /* the user's trap stays in charge */
        sigaddset(&act.signals, sigs[i]);
        any = true;
        if (on)
            sigaddset(&shell_ignored, sigs[i]);
        else
            sigdelset(&shell_ignored, sigs[i]);
    }
    if (any)
        sys_sigaction_set(&act, 1);
    if (on)
        have_shell_ignored = true;
}

/**
 * @brief Record a signal as if the shell had received it.
 *
 * Under job control `^C` is delivered to the foreground job only. The
 * shell calls this when it sees that the job died of SIGINT so that the
 * rest of the command line is abandoned in the usual way.
 *
 * @param sig Signal number.
 */
UNITY_STATIC void trap_note(int sig) {
    on_signal(sig);
}

/**
 * @brief Signals a spawned child must have reset to their default action.
 * @return The set, or nullptr if there are none.
 */
UNITY_STATIC const sigset_t *trap_spawn_defaults(void) {
    return have_shell_ignored ? &shell_ignored : nullptr;
}

/**
 * @brief Was this signal ignored when a non-interactive shell started?
 *
 * POSIX: such a signal stays ignored and cannot be trapped.
 */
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

/**
 * @brief In the child of `cmd &` without job control: ignore SIGINT and
 * SIGQUIT.
 *
 * That is the shell's doing, not something it found on entry, so the
 * child may still trap or reset them (`{ trap - INT; ...; } &`).  Whether
 * they were ignored on entry is settled first, while the answer is still
 * the one the shell started with: until the shell sets a trap for a
 * signal its disposition is what it inherited.
 */
UNITY_STATIC void trap_async_ignore(void) {
    static const int sigs[] = {SIGINT, SIGQUIT};
    sys_sigact act = {.handler = SIG_IGN};
    sigemptyset(&act.signals);
    for (size_t i = 0; i < ARRAY_LEN(sigs); i++) {
        (void)ignored_on_entry(sigs[i]);
        sigaddset(&act.signals, sigs[i]);
    }
    sys_sigaction_set(&act, 1);
}

/**
 * @brief Record a trap action and report what handler to install, if any.
 * @param sig         Signal number, 0 for EXIT, TRAP_ERR for ERR.
 * @param action      Command text. "" to ignore. nullptr for the default.
 * @param handler_out Receives the signal handler to install when true.
 * @return true if a real signal's disposition needs updating.
 */
static bool record_trap(int sig, const char *action,
                        void (**handler_out)(int)) {
    if (sig && sig <= MAXSIG && ignored_on_entry(sig))
        return false;
    free(trap_action[sig]);
    trap_action[sig] = action ? xstrdup(action) : nullptr;
    show_parent = false;
    if (sig == TRAP_ERR)
        trap_err_set = action && *action;
    if (sig == TRAP_DEBUG)
        trap_debug_set = action && *action;
    if (!sig || sig > MAXSIG)
        return false;
    if (!action)
        *handler_out = default_handler(sig);
    else if (!*action)
        *handler_out = SIG_IGN;
    else
        *handler_out = on_signal;
    return true;
}

/**
 * @brief Set, clear or ignore the trap for a signal (or EXIT, or ERR).
 * @param sig    Signal number, 0 for EXIT, TRAP_ERR for ERR.
 * @param action Command text. "" to ignore. nullptr for the default.
 */
static void set_trap(int sig, const char *action) {
    void (*handler)(int) = nullptr;
    if (record_trap(sig, action, &handler))
        set_handler(sig, handler);
}

/**
 * @brief `$?` from before the trap action now running, or -1 outside one.
 *
 * POSIX: `exit` with no operand in a trap action exits with the status
 * the shell had before the trap, not that of the action's last command.
 */
int trap_status = -1;

/**
 * @brief Run a trap action, with trap_status set for `exit` inside it.
 *
 * A trap can run while a break, continue or return is on its way out
 * (`return $(kill -USR1 $$)`); the action runs in full and the shell then
 * carries on leaving.  A break, continue or return in the action itself
 * replaces that one, as in dash.
 *
 * @param action The text, which the caller keeps alive.
 * @return true if the action started a break, continue or return: its
 *         status is then the shell's, and the caller keeps it.
 */
static bool trap_eval(char *action) {
    int outer = trap_status;
    skip_type kind = skip_kind;
    int count = skip_count;
    jmploc jl;
    jmploc *prev = exc_handler;
    trap_status = exitstatus;
    skip_kind = SKIP_NONE;
    if (setjmp(jl.buf)) {
        exc_handler = prev;
        trap_status = outer;
        exc_raise(exc_code);
    }
    exc_catch(&jl);
    eval_string(action, 0);
    exc_handler = prev;
    trap_status = outer;
    if (skip_kind != SKIP_NONE)
        return true;
    skip_kind = kind;
    skip_count = count;
    return false;
}

/** trap_poll() is running an action: another must wait for it. */
static bool trap_running;

/**
 * @brief Could a pending trap run now?  Not while an action runs, nor in
 *        a command substitution run without a fork (see trap_poll()).
 */
UNITY_STATIC bool trap_can_run(void) {
    return !trap_running && !forkless_active();
}

/**
 * @brief SIGCHLD's handler for trap_wait_begin(): it only ends sigsuspend().
 */
static void on_child(int) {
}

/**
 * @brief Hold back the trapped signals while `wait` looks for its child.
 *
 * A signal that arrives after trap_pending is tested and before waitpid()
 * blocks does not interrupt it: the handler has already returned.  So the
 * signals are blocked while the caller polls the child and trap_pending,
 * and it then sleeps in sigsuspend() with `w->asleep`, which unblocks them
 * and sleeps in one step.  SIGCHLD wakes it when the child changes state.
 *
 * @param w Receives what trap_wait_end() needs.
 * @return true if the caller must do that and call trap_wait_end(). false,
 *         with nothing changed, if it can just block in waitpid(): no signal
 *         has a handler, no trap can run now, or SIGCHLD is ignored (by
 *         `trap '' CHLD`), which a handler here would undo.
 */
UNITY_STATIC bool trap_wait_begin(trap_wait *w) {
    const char *chld = trap_action[SIGCHLD];
    if (!trap_can_run() || (chld && !*chld))
        return false;
    sigset_t block;
    sigemptyset(&block);
    bool any = false;
    for (int sig = 1; sig <= MAXSIG; sig++) {
        const char *action = trap_action[sig];
        if (action ? *action != '\0' : sig == SIGINT && opt.interactive) {
            sigaddset(&block, sig);
            any = true;
        }
    }
    if (!any)
        return false;
    sigaddset(&block, SIGCHLD);
    if (sigprocmask(SIG_BLOCK, &block, &w->old) < 0)
        return false;
    w->asleep = w->old;
    sigdelset(&w->asleep, SIGCHLD);
    w->chld = !chld;
    if (w->chld)
        set_handler(SIGCHLD, on_child);
    return true;
}

/**
 * @brief Undo trap_wait_begin().
 * @param w What it filled in.
 */
UNITY_STATIC void trap_wait_end(const trap_wait *w) {
    if (w->chld)
        set_handler(SIGCHLD, SIG_DFL);
    sigprocmask(SIG_SETMASK, &w->old, nullptr);
}

/**
 * @brief Run the actions of any signals that have arrived.
 *
 * An interactive shell with no INT trap abandons the current command line
 * here by raising EXC_ERROR.
 */
void trap_poll(void) {
    /* Not inside a command substitution run without a fork: the action
     * would run as part of the subshell, its output captured and its
     * assignments undone.  The signal stays pending until it is over. */
    if (trap_running || forkless_active())
        return;
    trap_running = true;
    while (trap_pending) {
        trap_pending = 0;
        for (int sig = 1; sig <= MAXSIG; sig++) {
            if (!got_signal[sig])
                continue;
            got_signal[sig] = 0;
            const char *action = trap_action[sig];
            if (action && *action) {
                /* Run a copy: the action may replace its own trap.  An error
                 * in the action raises after the state is back, so the next
                 * poll runs the remaining signals instead of skipping them. */
                int saved = exitstatus;
                volatile bool skipped = false;
                arena_marker mark = arena_mark(&scratch);
                jmploc jl;
                jmploc *prev = exc_handler;
                if (setjmp(jl.buf) == 0) {
                    exc_catch(&jl);
                    skipped = trap_eval(
                        arena_strndup(&scratch, action, strlen(action)));
                } else {
                    exc_handler = prev;
                    trap_running = false;
                    for (int s = 1; s <= MAXSIG; s++)
                        if (got_signal[s]) {
                            trap_pending = (sig_atomic_t)s;
                            break;
                        }
                    exc_raise(exc_code); /* exitstatus is the shell's now */
                }
                exc_handler = prev;
                arena_release(&scratch, mark);
                if (!skipped)
                    exitstatus = saved;
            } else if (sig == SIGINT && opt.interactive) {
                trap_running = false;
                out_putc(&out2, '\n');
                out_flush(&out2);
                exitstatus = 128 + SIGINT;
                exc_raise(EXC_ERROR);
            }
        }
    }
    trap_running = false;
}

/**
 * @brief Reset signals in a new subshell: traps are forgotten, ignored signals
 * stay ignored, and signals the shell ignored for itself go back to
 * default.
 */
UNITY_STATIC void trap_reset_child(void) {
    sys_sigact dfl = {.handler = SIG_DFL};
    sigemptyset(&dfl.signals);
    bool any = false;
    for (int sig = 0; sig <= TRAP_MAX; sig++) {
        if (!show_parent) {
            free(parent_action[sig]);
            parent_action[sig] = nullptr;
        }
        if (!trap_action[sig] || !*trap_action[sig])
            continue;
        if (!show_parent)
            parent_action[sig] = trap_action[sig];
        else
            free(trap_action[sig]);
        trap_action[sig] = nullptr;
        if (sig && sig <= MAXSIG) {
            sigaddset(&dfl.signals, sig);
            any = true;
        }
    }
    show_parent = true;
    trap_err_set = false;
    trap_debug_set = false;
    if (have_shell_ignored) {
        if (!trap_action[SIGINT]) {
            sigaddset(&dfl.signals, SIGINT);
            any = true;
        }
        for (int sig = 1; sig <= MAXSIG; sig++) {
            if (sigismember(&shell_ignored, sig) == 1 && !trap_action[sig]) {
                sigaddset(&dfl.signals, sig);
                any = true;
            }
        }
        sigemptyset(&shell_ignored);
        have_shell_ignored = false;
        jobctl = false;
    }
    if (any)
        sys_sigaction_set(&dfl, 1);
}

/**
 * @brief Give up the signals the shell ignored for itself, before `exec`.
 *
 * A trapped signal's handler is reset by the kernel when the image is
 * replaced, so only SIG_IGN needs undoing here.  The trap text is left
 * alone: a failed `exec` leaves the shell running, and its EXIT trap still
 * has to run.  Nothing else calls this after a failure, so the shell_ignored
 * bookkeeping is simply cleared.
 */
UNITY_STATIC void trap_reset_exec(void) {
    if (!have_shell_ignored)
        return;
    sys_sigact dfl = {.handler = SIG_DFL};
    sigemptyset(&dfl.signals);
    bool any = false;
    if (!trap_action[SIGINT]) {
        sigaddset(&dfl.signals, SIGINT);
        any = true;
    }
    for (int sig = 1; sig <= MAXSIG; sig++) {
        if (sigismember(&shell_ignored, sig) == 1 && !trap_action[sig]) {
            sigaddset(&dfl.signals, sig);
            any = true;
        }
    }
    if (any)
        sys_sigaction_set(&dfl, 1);
    sigemptyset(&shell_ignored);
    have_shell_ignored = false;
}

/**
 * @brief Run a non-signal hook trap (ERR or DEBUG) without recursion.
 */
static void trap_run_hook(int sig, bool *running) {
    const char *action = trap_action[sig];
    if (*running || !action || !*action)
        return;
    *running = true;
    int saved = exitstatus;
    arena_marker mark = arena_mark(&scratch);
    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        trap_eval(arena_strndup(&scratch, action, strlen(action)));
    } else {
        exc_handler = prev;
        arena_release(&scratch, mark);
        *running = false;
        exc_raise(exc_code);
    }
    exc_handler = prev;
    arena_release(&scratch, mark);
    exitstatus = saved;
    *running = false;
}

/**
 * @brief Run the ERR trap after a command has failed.
 *
 * The action sees the failing status in `$?`, and that status is still
 * the command's status afterwards.  A failure inside the action does not
 * run the trap again.
 */
UNITY_STATIC void trap_run_err(void) {
    static bool running;
    trap_run_hook(TRAP_ERR, &running);
}

/**
 * @brief Run the DEBUG trap after each command.
 *
 * The action sees `$?` and does not change it; commands inside the action
 * do not trigger DEBUG recursively.
 */
UNITY_STATIC void trap_run_debug(void) {
    static bool running;
    trap_run_hook(TRAP_DEBUG, &running);
}

/**
 * @brief Save EXIT and ERR traps when entering a ksh `function f { }`.
 *
 * Inside a ksh-style function, EXIT and ERR traps are local and start
 * unset (the caller's traps are restored on return).
 */
UNITY_STATIC void trap_push_func(char **saved_exit, char **saved_err) {
    *saved_exit = trap_action[0];
    *saved_err = trap_action[TRAP_ERR];
    trap_action[0] = nullptr;
    trap_action[TRAP_ERR] = nullptr;
    trap_err_set = false;
}

/**
 * @brief Run any function-local EXIT trap and restore the caller's EXIT/ERR
 *        traps when leaving a ksh `function f { }`.
 */
UNITY_STATIC void trap_pop_func(char *saved_exit, char *saved_err,
                                bool run_exit) {
    char *fn_exit = trap_action[0];
    trap_action[0] = saved_exit;
    free(trap_action[TRAP_ERR]);
    trap_action[TRAP_ERR] = saved_err;
    trap_err_set = saved_err && *saved_err;
    if (fn_exit) {
        if (run_exit && *fn_exit) {
            int saved = exitstatus;
            jmploc jl;
            jmploc *prev = exc_handler;
            if (setjmp(jl.buf) == 0) {
                exc_catch(&jl);
                trap_eval(fn_exit);
            } else {
                exc_handler = prev;
                free(fn_exit);
                exc_raise(exc_code);
            }
            exc_handler = prev;
            exitstatus = saved;
        }
        free(fn_exit);
    }
}

/**
 * @brief Is an EXIT trap set?
 */
static bool trap_has_exit(void) {
    return trap_action[0] && *trap_action[0];
}

/**
 * @brief Must something run after the last command?
 *
 * The EXIT trap, ERR trap and DEBUG trap all run after the command that
 * ends the shell, so when any is set the last command may not replace the
 * shell: the process would be gone before the trap could run.
 *
 * @return true if EXIT, ERR or DEBUG is set.
 */
UNITY_STATIC bool trap_after_last(void) {
    return trap_has_exit() || trap_err_set || trap_debug_set;
}

/**
 * @brief Run the EXIT trap, once.
 */
UNITY_STATIC void trap_run_exit(void) {
    char *action = trap_action[0];
    if (!action)
        return;
    trap_action[0] = nullptr;
    if (*action)
        trap_eval(action);
    free(action);
}

/* ---- signal names ---------------------------------------------------- */

/**
 * @brief Name of a signal, without "SIG".
 * @return The name, or nullptr if the number has none.
 */
static const char *signal_name(int sig) {
    if (sig == 0)
        return "EXIT";
    if (sig == TRAP_ERR)
        return "ERR";
    if (sig == TRAP_DEBUG)
        return "DEBUG";
    for (size_t i = 0; i < ARRAY_LEN(signames); i++) {
        if (signames[i].sig == sig)
            return signames[i].name;
    }
    return nullptr;
}

/**
 * @brief Parse a signal number or name (with or without "SIG").
 * @return The number. 0 for EXIT. -1 if unknown.
 */
static int signal_number(const char *s) {
    long n;
    if (isdigit((unsigned char)*s))
        return parse_long(s, &n) && n >= 0 && n <= MAXSIG ? (int)n : -1;
    if (!strcasecmp(s, "EXIT"))
        return 0;
    if (!strcasecmp(s, "ERR"))
        return TRAP_ERR;
    if (!strcasecmp(s, "DEBUG"))
        return TRAP_DEBUG;
    if (!strncasecmp(s, "SIG", 3))
        s += 3;
    for (size_t i = 0; i < ARRAY_LEN(signames); i++) {
        if (!strcasecmp(signames[i].name, s))
            return signames[i].sig;
    }
    return -1;
}

/**
 * @brief Print a signal's name, or its number if it has no name.
 */
static void print_signal(int sig) {
    const char *name = signal_name(sig);
    if (name)
        out_puts(&out1, name);
    else
        out_printf(&out1, "%d", sig);
}

/* ---- builtins -------------------------------------------------------- */

/**
 * @brief The `trap` builtin: `trap [-p]`, `trap action signal...`,
 * `trap - signal...`.
 */
/**
 * @brief Print one signal's trap in the form that would set it.
 * @param sig Signal number, 0 for EXIT, TRAP_ERR for ERR.
 */
static void print_trap(int sig) {
    const char *shown = trap_action[sig];
    if (!shown && show_parent)
        shown = parent_action[sig];
    if (!shown)
        return;
    out_puts(&out1, "trap -- ");
    out_quote_listing(&out1, shown);
    out_putc(&out1, ' ');
    print_signal(sig);
    out_putc(&out1, '\n');
}

UNITY_STATIC int builtin_trap(int argc, char **argv) {
    bool print = false;
    int i = 1;
    if (i < argc && streq(argv[i], "-p")) {
        print = true; /* "trap -p" prints, like "trap" alone */
        i++;
    }
    if (i < argc && streq(argv[i], "--")) {
        i++;
    } else if (i < argc && argv[i][0] == '-' && argv[i][1]) {
        /* `trap -y`: an option error, which ends a script (special
         * builtin).  An action that starts with - follows --. */
        sh_error("trap: %s: bad option", argv[i]);
    }
    if (i >= argc) {
        for (int sig = 0; sig <= TRAP_MAX; sig++)
            print_trap(sig);
        return 0;
    }
    if (print) {
        int status = 0;
        for (; i < argc; i++) {
            int sig = signal_number(argv[i]);
            if (sig < 0) {
                sh_warn("trap: %s: bad signal", argv[i]);
                status = 1;
                continue;
            }
            print_trap(sig);
        }
        return status;
    }
    const char *action = nullptr;
    if (streq(argv[i], "-"))
        i++;
    else if (argv[i][strspn(argv[i], "0123456789")] || !argv[i][0])
        /* Only an unsigned decimal integer means "reset": `trap '0 ' USR1`
         * sets the action "0 ". */
        action = argv[i++];

    int status = 0;
    if (argc - i <= 1) {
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
    sys_sigact buckets[3] = {
        {.handler = SIG_DFL},
        {.handler = SIG_IGN},
        {.handler = on_signal},
    };
    bool used[3] = {};
    for (int k = 0; k < 3; k++)
        sigemptyset(&buckets[k].signals);
    for (; i < argc; i++) {
        int sig = signal_number(argv[i]);
        if (sig < 0) {
            sh_warn("trap: %s: bad signal", argv[i]);
            status = 1;
            continue;
        }
        void (*handler)(int) = nullptr;
        if (!record_trap(sig, action, &handler))
            continue;
        int b = handler == SIG_DFL ? 0 : handler == SIG_IGN ? 1 : 2;
        sigaddset(&buckets[b].signals, sig);
        used[b] = true;
    }
    sys_sigact acts[3];
    size_t nacts = 0;
    for (int k = 0; k < 3; k++) {
        if (used[k])
            acts[nacts++] = buckets[k];
    }
    if (nacts)
        sys_sigaction_set(acts, nacts);
    return status;
}

/**
 * @brief The `kill` builtin: `kill [-s sig | -sig] pid|%job...`, `kill -l [n]`.
 */
UNITY_STATIC int builtin_kill(int argc, char **argv) {
    int sig = SIGTERM;
    int i = 1;
    if (i < argc && streq(argv[i], "-l")) {
        if (i + 1 < argc) {
            long n;
            if (parse_long(argv[i + 1], &n)) {
                int s = (int)(n > 128 ? n - 128 : n);
                if (s < 0 || s > MAXSIG)
                    return 2;
                print_signal(s);
                out_putc(&out1, '\n');
                return 0;
            }
            /* ksh: kill -l NAME prints the signal number. */
            int s = signal_number(argv[i + 1]);
            if (s < 0 || s > MAXSIG)
                return 2;
            out_printf(&out1, "%d\n", s);
            return 0;
        }
        for (size_t k = 0; k < ARRAY_LEN(signames); k++)
            out_printf(&out1, "%s%s", k ? " " : "", signames[k].name);
        out_putc(&out1, '\n');
        return 0;
    }
    if (i < argc && streq(argv[i], "-s")) {
        sig = i + 1 < argc ? signal_number(argv[i + 1]) : -1;
        i += 2;
        if (i < argc && streq(argv[i], "--"))
            i++;
    } else if (i < argc && streq(argv[i], "--")) {
        i++;
    } else if (i < argc && argv[i][0] == '-' && argv[i][1]) {
        sig = signal_number(argv[i] + 1);
        i++;
        if (i < argc && streq(argv[i], "--"))
            i++;
    }
    if (sig < 0 || sig > MAXSIG) {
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
        if (argv[i][0] == '%') {
            if (job_signal(argv[i], sig) < 0) {
                sh_warn("kill: %s: %s", argv[i],
                        errno == ESRCH ? "no such job" : strerror(errno));
                status = 1;
            }
        } else if (!parse_long(argv[i], &pid)) {
            sh_warn("kill: %s: bad process id", argv[i]);
            status = 1;
        } else if (kill((pid_t)pid, sig) < 0) {
            sh_warn("kill: %s: %s", argv[i], strerror(errno));
            status = 1;
        }
    }
    return status;
}
