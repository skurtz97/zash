/**
 * @file zshellcheck.c
 * @brief zshellcheck: report what in a script POSIX sh or the z/OS /bin/sh
 *        would not run.
 *
 * zash runs POSIX scripts and the Korn shell constructs z/OS scripts use,
 * plus a few of its own.  A script that is to run under /bin/sh as well,
 * or under another POSIX shell, should use none of what those lack.  This
 * program parses a script with zash's own parser (built with ZASH_CHECK,
 * so that it reports what leaves no trace in the tree) and walks the tree.
 * It runs nothing.
 *
 * Two targets:
 *
 * - posix: POSIX.1-2024 sh.
 * - ibm:   the z/OS /bin/sh, which is of the ksh88 line but not all of it.
 *          What it lacks was measured on z/OS 3.1 (DESIGN.md has the list);
 *          `set -o korn` changes none of it.
 *
 * It is a separate program so that zash carries none of it.
 */
#include "parser.h"

#include "exec.h"
#include "expand.h"
#include "interact.h"
#include "sys.h"
#include "var.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---- what the shared code expects of a shell ------------------------- */

/* parser.c, input.c, alias.c and util.c are the shell's; these are the few
 * hooks into the rest of it that they reach, and none of them is used by
 * parsing alone. */
options opt;
const char *arg0;
int cur_lineno;
redirsave *redir_top;
varscope *var_scope;

void arith_unwind(void) {
}
void redir_unwind(redirsave *to) {
    (void)to;
}
void scope_unwind(varscope *to) {
    (void)to;
}
void trap_poll(void) {
}
bool interact_read(input_src *in) {
    (void)in;
    return false;
}
const char *var_get(const char *name) {
    (void)name;
    return nullptr;
}
char *path_search(const char *name, const char *path, bool executable) {
    (void)name;
    (void)path;
    (void)executable;
    return nullptr;
}
[[noreturn]] void exit_shell(int status) {
    flush_all();
    exit(status);
}
#ifndef __MVS__
/* z/OS links the platform layer (for sys_input_cvt()); elsewhere the stack
 * budget falls back to util.c's default. */
size_t sys_stack_size(void);
size_t sys_stack_size(void) {
    return 0;
}
#endif

/* ---- findings -------------------------------------------------------- */

/** @brief Which checks to run: portability targets plus ShellCheck-style lint.
 */
enum : unsigned {
    LACKS_POSIX = 1,
    LACKS_IBM = 2,
    LACKS_BOTH = 3,
    LACKS_LINT = 4,
};

/** @brief One thing to report. */
typedef struct finding {
    int line;
    unsigned seq;    /**< order found, to keep a line's findings in order */
    unsigned lacks;  /**< LACKS_POSIX, LACKS_IBM or both */
    const char *msg; /**< what it is */
    bool owned;      /**< msg is on the heap */
} finding;

static finding *found;
static size_t nfound;
static size_t capfound;
/** @brief The targets reported: LACKS_POSIX, LACKS_IBM or both. */
static unsigned targets = LACKS_BOTH;

/**
 * @brief Record a finding.
 * @param line  Line of the script.
 * @param lacks Which targets lack it.
 * @param msg   What it is (static text).
 */
static void report(int line, unsigned lacks, const char *msg) {
    if (!(lacks & targets))
        return;
    if (nfound == capfound) {
        capfound = capfound ? capfound * 2 : 64;
        found = xrealloc(found, capfound * sizeof *found);
    }
    found[nfound] = (finding){line, (unsigned)nfound, lacks, msg, false};
    nfound++;
}

/**
 * @brief Record a finding whose text names something from the script.
 * @param line   Line of the script.
 * @param lacks  Which targets lack it.
 * @param prefix Text before the name.
 * @param name   The name.
 */
static void report_named(int line, unsigned lacks, const char *prefix,
                         const char *name) {
    if (!(lacks & targets))
        return;
    size_t n = strlen(prefix) + strlen(name) + 1;
    char *msg = xmalloc(n);
    snprintf(msg, n, "%s%s", prefix, name);
    report(line, lacks, msg);
    found[nfound - 1].owned = true;
}

/** @brief Free the findings' own text and forget them. */
static void clear_findings(void) {
    for (size_t i = 0; i < nfound; i++) {
        if (found[i].owned)
            free((char *)found[i].msg);
    }
    nfound = 0;
}

/** @brief qsort() order: by line, then in the order found. */
static int finding_cmp(const void *a, const void *b) {
    const finding *x = a;
    const finding *y = b;
    if (x->line != y->line)
        return x->line < y->line ? -1 : 1;
    return x->seq < y->seq ? -1 : x->seq > y->seq;
}

/**
 * @brief Print the findings for a file, one per line, a repeat on the
 *        same line only once.
 * @param file The name to print.
 */
static void print_findings(const char *file) {
    if (!nfound)
        return;
    qsort(found, nfound, sizeof *found, finding_cmp);
    for (size_t i = 0; i < nfound; i++) {
        const finding *f = &found[i];
        bool repeat = false;
        for (size_t j = i; j > 0; j--) {
            if (found[j - 1].line != f->line)
                break;
            repeat |= !strcmp(found[j - 1].msg, f->msg);
        }
        if (repeat)
            continue;
        unsigned lacks = f->lacks & targets;
        if (lacks == LACKS_LINT) {
            out_printf(&out1, "%s:%d: %s\n", file, f->line, f->msg);
            continue;
        }
        unsigned port = lacks & LACKS_BOTH;
        const char *where = port == LACKS_BOTH    ? "POSIX sh, z/OS sh"
                            : port == LACKS_POSIX ? "POSIX sh"
                                                  : "z/OS sh";
        out_printf(&out1, "%s:%d: %s (not in %s)\n", file, f->line, f->msg,
                   where);
    }
}

/** @brief The parser's report of `$'...'` (parser.h). */
void parser_note(parse_note what, int lineno) {
    if (what == NOTE_ANSI_QUOTE)
        report(lineno, LACKS_IBM, "$'...' quoting");
}

/* ---- the script's own functions -------------------------------------- */

/* A function the script defines is not the builtin of the same name, from
 * the line that defines it on. */
typedef struct script_func {
    const char *name;
    int line;
} script_func;
static script_func *funcs;
static size_t nfuncs;

/** @brief Collect the names of the functions a tree defines. */
static void collect_funcs(const node *n) {
    if (!n)
        return;
    switch (n->kind) {
    case N_FUNC:
        funcs = xrealloc(funcs, (nfuncs + 1) * sizeof *funcs);
        funcs[nfuncs++] = (script_func){n->u.func.name, n->lineno};
        collect_funcs(n->u.func.body);
        break;
    case N_PIPE:
        for (int i = 0; i < n->u.pipe.n; i++)
            collect_funcs(n->u.pipe.cmds[i]);
        break;
    case N_AND:
    case N_OR:
    case N_SEQ:
        collect_funcs(n->u.bin.left);
        collect_funcs(n->u.bin.right);
        break;
    case N_NOT:
    case N_BG:
    case N_SUBSHELL:
    case N_GROUP:
        collect_funcs(n->u.body);
        break;
    case N_IF:
        collect_funcs(n->u.if_.cond);
        collect_funcs(n->u.if_.then_part);
        collect_funcs(n->u.if_.else_part);
        break;
    case N_WHILE:
    case N_UNTIL:
        collect_funcs(n->u.loop.cond);
        collect_funcs(n->u.loop.body);
        break;
    case N_FOR:
        collect_funcs(n->u.for_.body);
        break;
    case N_CASE:
        for (const caseitem *ci = n->u.case_.items; ci; ci = ci->next)
            collect_funcs(ci->body);
        break;
    case N_TIME:
        collect_funcs(n->u.time.body);
        break;
    default:
        break;
    }
}

/** @brief Has the script defined a function of this name by `line`? */
static bool is_func(const char *name, int line) {
    for (size_t i = 0; i < nfuncs; i++) {
        if (funcs[i].line <= line && !strcmp(funcs[i].name, name))
            return true;
    }
    return false;
}

/* ---- words ----------------------------------------------------------- */

/**
 * @brief The text of a word with no expansions in it.
 * @param w   The word.
 * @param buf Where to put it.
 * @param n   Its size.
 * @return buf, or nullptr if the word has an expansion or does not fit.
 */
static const char *word_text(const word *w, char *buf, size_t n) {
    if (!w)
        return nullptr;
    if (w->plain)
        return w->plain;
    size_t len = 0;
    for (const wpart *p = w->parts; p; p = p->next) {
        if (p->kind != P_LIT || len + p->u.lit.len >= n)
            return nullptr;
        memcpy(buf + len, p->u.lit.s, p->u.lit.len);
        len += p->u.lit.len;
    }
    buf[len] = '\0';
    return buf;
}

static int subshell_depth;
static bool status_checked;

static void walk(const node *n);
static void walk_parts(const wpart *p, int line, bool glob);

/**
 * @brief Report what an arithmetic expression uses that the targets lack.
 * @param p    The expression's parts.
 * @param line Line of the script.
 */
static void walk_arith(const wpart *p, int line) {
    for (; p; p = p->next) {
        if (p->kind != P_LIT) {
            walk_parts(p, line, false);
            continue;
        }
        const char *s = p->u.lit.s;
        size_t len = p->u.lit.len;
        for (size_t i = 0; i < len; i++) {
            char c = s[i];
            char d = i + 1 < len ? s[i + 1] : '\0';
            if (c == '*' && d == '*') {
                report(line, LACKS_BOTH, "** in arithmetic");
                i++;
            } else if ((c == '+' || c == '-') && d == c) {
                report(line, LACKS_BOTH, "++ or -- in arithmetic");
                i++;
            } else if (c == ',') {
                report(line, LACKS_BOTH, "the comma operator in arithmetic");
            } else if (c == '#' && i > 0 && s[i - 1] >= '0' &&
                       s[i - 1] <= '9') {
                report(line, LACKS_POSIX, "base#number in arithmetic");
            }
        }
    }
}

/**
 * @brief Report what a word's parts use that the targets lack.
 * @param p    The parts.
 * @param line Line of the script.
 * @param glob The word is subject to pattern matching or pathname
 *             expansion, so that `@(`, `*(` and the like are patterns.
 */
static void walk_parts(const wpart *p, int line, bool glob) {
    for (; p; p = p->next) {
        switch (p->kind) {
        case P_LIT:
            if (!glob || p->quoted)
                break;
            for (size_t i = 0; i + 1 < p->u.lit.len; i++) {
                if (p->u.lit.s[i + 1] == '(' &&
                    strchr("?*+@!", p->u.lit.s[i])) {
                    report(line, LACKS_BOTH, "extended glob pattern");
                    break;
                }
            }
            break;
        case P_PARAM: {
            const param *pm = p->u.param;
            if (!p->quoted && pm->type == PT_SPECIAL &&
                (pm->special == '@' || pm->special == '*') &&
                pm->op == PS_NORMAL)
                report(line, LACKS_LINT,
                       "ZSC107: unquoted $@ or $*; quote \"$@\" to preserve "
                       "argument boundaries");
            if (pm->type == PT_VAR &&
                ((pm->nlen == 6 && !memcmp(pm->name, "RANDOM", 6)) ||
                 (pm->nlen == 7 && !memcmp(pm->name, "SECONDS", 7))))
                report(line, LACKS_POSIX, "$RANDOM or $SECONDS");
            bool pattern = pm->op >= PS_TRIML && pm->op <= PS_TRIMRR;
            walk_parts(pm->arg, line, pattern);
            break;
        }
        case P_CMDSUB:
            subshell_depth++;
            walk(p->u.cmd);
            subshell_depth--;
            break;
        case P_ARITH:
            walk_arith(p->u.arith, line);
            break;
        }
    }
}

/** @brief walk_parts() over each word of a list. */
static void walk_words(const word *w, int line, bool glob) {
    for (; w; w = w->next)
        walk_parts(w->parts, line, glob);
}

/* ---- commands -------------------------------------------------------- */

/** @brief Builtins one target or the other lacks. */
static const struct {
    const char *name;
    unsigned lacks;
    const char *msg;
} unportable[] = {
    {"typeset", LACKS_POSIX, "typeset, a Korn shell builtin"},
    {"integer", LACKS_POSIX, "integer, a Korn shell builtin"},
    {"let", LACKS_POSIX, "let, a Korn shell builtin"},
    {"print", LACKS_POSIX, "print, a Korn shell builtin"},
    {"whence", LACKS_POSIX, "whence, a Korn shell builtin"},
    {"autoload", LACKS_POSIX, "autoload, a Korn shell builtin"},
    {"functions", LACKS_POSIX, "functions, a Korn shell builtin"},
    {"local", LACKS_BOTH, "local"},
    {"setvar", LACKS_BOTH, "setvar"},
    {"chdir", LACKS_BOTH, "chdir"},
    {"pushd", LACKS_BOTH, "pushd, a bash builtin"},
    {"popd", LACKS_BOTH, "popd, a bash builtin"},
    {"dirs", LACKS_BOTH, "dirs, a bash builtin"},
    {"bind", LACKS_BOTH, "bind"},
    {"alloc", LACKS_BOTH, "alloc, a zash builtin"},
    {"free", LACKS_BOTH, "free, a zash builtin"},
    {"tag", LACKS_BOTH, "tag, a zash builtin"},
};

/** @brief `set -o` names in POSIX.1-2024. */
static const char *const posix_opts[] = {
    "allexport", "errexit", "ignoreeof", "monitor", "noclobber",
    "noexec",    "noglob",  "nolog",     "notify",  "nounset",
    "pipefail",  "verbose", "vi",        "xtrace",
};

/** @brief `set -o` names the z/OS /bin/sh knows (its own `set -o`). */
static const char *const ibm_opts[] = {
    "allexport",   "bgnice",      "emacs",    "errexit",  "gmacs",
    "ignoreeof",   "interactive", "jdebug",   "keyword",  "korn",
    "logical",     "login",       "markdirs", "monitor",  "noclobber",
    "noexec",      "noglob",      "nolog",    "notify",   "nounset",
    "pipecurrent", "privileged",  "tdebug",   "trackall", "verbose",
    "vi",          "warnstopped", "xtrace",
};

/** @brief Is `name` one of `n` names? */
static bool in_list(const char *const *list, size_t n, const char *name) {
    for (size_t i = 0; i < n; i++) {
        if (!strcmp(list[i], name))
            return true;
    }
    return false;
}

/** @brief Report a `set -o` name that a target does not know. */
static void check_set_option(const char *name, int line) {
    unsigned lacks = 0;
    if (!in_list(posix_opts, ARRAY_LEN(posix_opts), name))
        lacks |= LACKS_POSIX;
    if (!in_list(ibm_opts, ARRAY_LEN(ibm_opts), name))
        lacks |= LACKS_IBM;
    if (lacks)
        report_named(line, lacks, "set -o ", name);
}

/**
 * @brief Is this a file test whose operand is a literal MVS name?  zash
 *        asks the catalog; the IBM shell stat()s it as a UNIX path and
 *        answers false, and POSIX leaves a leading `//` to the shell.
 */
static bool mvs_file_test(const char *op, const word *operand) {
    char buf[128];
    if (!op || !operand || op[0] != '-' || !op[1] || op[2] ||
        !strchr("efdasrw", op[1]))
        return false;
    const char *a = word_text(operand, buf, sizeof buf);
    return a && mvs_is_path(a);
}

/**
 * @brief Report the options and operands of a command that a target lacks.
 * @param name The command name.
 * @param args The words after it.
 * @param line Line of the script.
 */
static void check_args(const char *name, const word *args, int line) {
    char buf[128];
    if (!strcmp(name, "read")) {
        for (const word *w = args; w; w = w->next) {
            const char *a = word_text(w, buf, sizeof buf);
            if (!a || a[0] != '-' || !strcmp(a, "--"))
                break;
            for (const char *p = a + 1; *p; p++) {
                if (*p == 't')
                    report(line, LACKS_BOTH, "read -t");
                else if (*p == 'd')
                    report(line, LACKS_IBM, "read -d");
                else if (*p == 'u')
                    report(line, LACKS_POSIX, "read -u");
                if (*p == 't' || *p == 'd' || *p == 'u') {
                    if (!p[1] && w->next) /* the argument is the next word */
                        w = w->next;
                    break;
                }
            }
        }
    } else if (!strcmp(name, "cd")) {
        for (const word *w = args; w; w = w->next) {
            const char *a = word_text(w, buf, sizeof buf);
            if (!a || a[0] != '-' || !a[1] || !strcmp(a, "--"))
                break;
            if (strchr(a, 'e'))
                report(line, LACKS_IBM, "cd -e");
        }
    } else if (!strcmp(name, "trap")) {
        const char *a = word_text(args, buf, sizeof buf);
        if (a && !strcmp(a, "-p"))
            report(line, LACKS_IBM, "trap -p");
        for (const word *w = args ? args->next : nullptr; w; w = w->next) {
            a = word_text(w, buf, sizeof buf);
            if (a && (!strcmp(a, "ERR") || !strcmp(a, "DEBUG")))
                report(line, LACKS_POSIX, "an ERR or DEBUG trap");
        }
    } else if (!strcmp(name, "set")) {
        for (const word *w = args; w; w = w->next) {
            const char *a = word_text(w, buf, sizeof buf);
            if (!a || (a[0] != '-' && a[0] != '+') || !strcmp(a, "--"))
                break;
            if (!strchr(a, 'o'))
                continue;
            if (!w->next)
                break; /* `set -o` alone lists the options */
            w = w->next;
            const char *opt_name = word_text(w, buf, sizeof buf);
            if (opt_name)
                check_set_option(opt_name, line);
        }
    } else if (!strcmp(name, "echo")) {
        const char *a = word_text(args, buf, sizeof buf);
        if (a && a[0] == '-' && a[1] && strspn(a + 1, "neE") == strlen(a + 1))
            report(line, LACKS_BOTH, "echo with an option; printf is portable");
    } else if (!strcmp(name, "test") || !strcmp(name, "[")) {
        int n = 0;
        const word *mid = nullptr;
        for (const word *w = args; w; w = w->next) {
            const char *a = word_text(w, buf, sizeof buf);
            if (a && !strcmp(a, "=="))
                report(line, LACKS_BOTH, "== in test; = is portable");
            if (a && strcmp(a, "-a") && mvs_file_test(a, w->next))
                report(line, LACKS_BOTH, "a file test on an MVS name");
            if (++n == 2)
                mid = w;
            if (!w->next && !strcmp(name, "[") && a && !strcmp(a, "]"))
                n--;
        }
        const char *op =
            n == 3 && mid ? word_text(mid, buf, sizeof buf) : nullptr;
        if (op && (!strcmp(op, "<") || !strcmp(op, ">")))
            report(line, LACKS_IBM, "< or > in test");
    } else if (!strcmp(name, "alias")) {
        const char *a = word_text(args, buf, sizeof buf);
        if (a && a[0] == '-' && strchr(a, 't'))
            report(line, LACKS_POSIX, "alias -t");
    }
}

/** @brief Does @p w contain an unquoted parameter or command substitution? */
static bool has_unquoted_exp(const word *w) {
    for (const wpart *p = w ? w->parts : nullptr; p; p = p->next) {
        if (p->quoted)
            continue;
        if (p->kind == P_CMDSUB)
            return true;
        if (p->kind == P_PARAM) {
            /* Numeric specials ($?, $#, $$, $!) never split or glob. */
            if (p->u.param->type == PT_SPECIAL && p->u.param->op == PS_NORMAL &&
                strchr("?#$!", p->u.param->special))
                continue;
            return true;
        }
    }
    return false;
}

/** @brief Does @p w consist purely of literal text (no expansions)? */
static bool is_pure_literal(const word *w) {
    if (!w || !w->parts)
        return false;
    for (const wpart *p = w->parts; p; p = p->next) {
        if (p->kind != P_LIT)
            return false;
    }
    return true;
}

/** @brief Does @p w look like `name=...` containing a command substitution? */
static bool assigns_cmdsub(const word *w) {
    if (!w)
        return false;
    bool has_eq = false;
    bool has_sub = false;
    for (const wpart *p = w->parts; p; p = p->next) {
        if (p->kind == P_LIT && memchr(p->u.lit.s, '=', p->u.lit.len))
            has_eq = true;
        else if (p->kind == P_CMDSUB)
            has_sub = true;
    }
    return has_eq && has_sub;
}

/** @brief Does @p w contain an unquoted command substitution? */
static bool has_unquoted_cmdsub(const word *w) {
    for (const wpart *p = w ? w->parts : nullptr; p; p = p->next) {
        if (!p->quoted && p->kind == P_CMDSUB)
            return true;
    }
    return false;
}

/** @brief Is @p w the special parameter `$?` (quoted or unquoted)? */
static bool is_exit_status_word(const word *w) {
    if (!w || !w->parts || w->parts->next)
        return false;
    return w->parts->kind == P_PARAM && w->parts->u.param->type == PT_SPECIAL &&
           w->parts->u.param->special == '?' &&
           w->parts->u.param->op == PS_NORMAL;
}

/** @brief Does @p w contain `$(ls ...)`? */
static bool has_ls_cmdsub(const word *w) {
    for (const wpart *p = w ? w->parts : nullptr; p; p = p->next) {
        if (p->kind != P_CMDSUB || !p->u.cmd || p->u.cmd->kind != N_SIMPLE)
            continue;
        char buf[16];
        const char *cmd = word_text(p->u.cmd->u.simple.args, buf, sizeof buf);
        if (cmd && !strcmp(cmd, "ls"))
            return true;
    }
    return false;
}

/** @brief Is @p n a `cat single_file` command with no options? */
static bool is_useless_cat(const node *n) {
    if (!n || n->kind != N_SIMPLE || n->redirs)
        return false;
    const word *w = n->u.simple.args;
    char buf[64];
    const char *name = word_text(w, buf, sizeof buf);
    if (!name || strcmp(name, "cat") != 0)
        return false;
    const word *arg = w ? w->next : nullptr;
    if (!arg || arg->next)
        return false;
    const char *a = word_text(arg, buf, sizeof buf);
    return !a || (a[0] != '-' && a[0] != '\0');
}

/**
 * @brief Run ShellCheck-style bug and z/OS pitfall checks on a simple command.
 */
static void lint_simple(const node *n, const char *name, const word *args,
                        int line) {
    if (!(targets & LACKS_LINT))
        return;

    /* ZSC105: output redirection truncating a file read by the same command. */
    for (const redir *r = n->redirs; r; r = r->next) {
        if (r->op != R_OUT && r->op != R_CLOBBER)
            continue;
        char obuf[256];
        const char *outp = word_text(r->target, obuf, sizeof obuf);
        if (!outp || !strcmp(outp, "/dev/null"))
            continue;
        bool same = false;
        for (const redir *ri = n->redirs; ri && !same; ri = ri->next) {
            if (ri->op != R_IN)
                continue;
            char ibuf[256];
            const char *inp = word_text(ri->target, ibuf, sizeof ibuf);
            if (inp && !strcmp(inp, outp))
                same = true;
        }
        for (const word *a = args; a && !same; a = a->next) {
            char abuf[256];
            const char *ap = word_text(a, abuf, sizeof abuf);
            if (ap && !strcmp(ap, outp))
                same = true;
        }
        if (same)
            report(line, LACKS_LINT,
                   "ZSC105: redirecting output to the same file being read "
                   "truncates it before reading");
    }

    if (!name)
        return;

    bool is_test = !strcmp(name, "[") || !strcmp(name, "test");
    bool is_decl = !strcmp(name, "export") || !strcmp(name, "local") ||
                   !strcmp(name, "readonly") || !strcmp(name, "typeset");

    /* ZSC101 / ZSC106 / ZSC113 / ZSC114: [ ... ] and test pitfalls. */
    if (is_test) {
        char buf[64];
        const word *prev = nullptr;
        for (const word *a = args; a; prev = a, a = a->next) {
            if (has_unquoted_exp(a))
                report(line, LACKS_LINT,
                       "ZSC101: unquoted expansion in [ ... ]; quote \"$var\" "
                       "to prevent word splitting");
            if (is_exit_status_word(a))
                report(line, LACKS_LINT,
                       "ZSC114: check command exit status directly with "
                       "'if cmd; then' instead of testing $?");
            const char *op = word_text(a, buf, sizeof buf);
            if (op && (!strcmp(op, "-n") || !strcmp(op, "-z")) && a->next) {
                const word *v = a->next;
                if (!(!strcmp(name, "[") && !v->next) && is_pure_literal(v))
                    report(line, LACKS_LINT,
                           "ZSC106: -n/-z on a constant literal (did you "
                           "forget $ before a variable name?)");
            }
            if (op && prev && a->next &&
                (!strcmp(op, "=") || !strcmp(op, "==") || !strcmp(op, "!="))) {
                const word *rhs = a->next;
                if (!(!strcmp(name, "[") && !rhs->next) &&
                    is_pure_literal(prev) && is_pure_literal(rhs))
                    report(line, LACKS_LINT,
                           "ZSC113: comparing two constant literals (did you "
                           "forget $ before a variable name?)");
            }
        }
    }

    /* ZSC102: cd without checking exit status. */
    if (!strcmp(name, "cd") && !status_checked)
        report(line, LACKS_LINT,
               "ZSC102: cd without error check; use 'cd ... || exit' or "
               "'cd ... || return'");

    /* ZSC103: export/local/readonly/typeset masking $(...) exit status. */
    if (is_decl) {
        for (const word *a = args; a; a = a->next) {
            if (assigns_cmdsub(a)) {
                report(line, LACKS_LINT,
                       "ZSC103: declare/export and assign separately to avoid "
                       "masking command substitution exit status");
                break;
            }
        }
    }

    /* ZSC104: z/OS alloc/free inside a subshell or pipeline. */
    if (subshell_depth > 0 && (!strcmp(name, "alloc") || !strcmp(name, "free")))
        report(line, LACKS_LINT,
               "ZSC104: alloc/free inside a subshell or pipeline will not "
               "affect the parent shell's TIOT");

    /* ZSC109: unquoted $(...) in ordinary command arguments. */
    if (!is_test && !is_decl) {
        for (const word *a = args; a; a = a->next) {
            if (has_unquoted_cmdsub(a)) {
                report(line, LACKS_LINT,
                       "ZSC109: unquoted command substitution $(...); quote "
                       "\"$(...)\" to prevent word splitting");
                break;
            }
        }
    }

    /* ZSC112: read without -r mangles backslashes. */
    if (!strcmp(name, "read")) {
        bool has_r = false;
        char buf[64];
        for (const word *a = args; a; a = a->next) {
            const char *optstr = word_text(a, buf, sizeof buf);
            if (!optstr || optstr[0] != '-' || !optstr[1] ||
                !strcmp(optstr, "--"))
                break;
            if (strchr(optstr + 1, 'r')) {
                has_r = true;
                break;
            }
        }
        if (!has_r)
            report(line, LACKS_LINT,
                   "ZSC112: read without -r mangles backslashes");
    }
}

/**
 * @brief Report what a simple command uses that the targets lack.
 * @param n The command.
 */
static void walk_simple(const node *n) {
    int line = n->lineno;
    walk_words(n->u.simple.assigns, line, false);
    walk_words(n->u.simple.args, line, true);
    const word *w = n->u.simple.args;
    char buf[64];
    const char *name = word_text(w, buf, sizeof buf);
    /* `command typeset` is as unportable as `typeset`. */
    while (name && !strcmp(name, "command") && w->next) {
        const char *next = word_text(w->next, buf, sizeof buf);
        if (!next || next[0] == '-')
            break;
        w = w->next;
        name = next;
    }
    if (!name || is_func(name, line)) {
        lint_simple(n, nullptr, w ? w->next : nullptr, line);
        return;
    }
    char copy[64];
    snprintf(copy, sizeof copy, "%s", name);
    lint_simple(n, copy, w->next, line);
    for (size_t i = 0; i < ARRAY_LEN(unportable); i++) {
        if (!strcmp(unportable[i].name, copy)) {
            report(line, unportable[i].lacks, unportable[i].msg);
            return;
        }
    }
    check_args(copy, w->next, line);
}

/** @brief Report what a `[[ ]]` expression uses that the targets lack. */
static void walk_cond(const cond *c, int line) {
    if (!c)
        return;
    if (c->kind == CN_BINARY && c->op == CO_REGEX)
        report(line, LACKS_BOTH, "=~ in [[ ]]");
    if (c->kind == CN_UNARY) {
        char op[3] = {'-', c->uop, '\0'};
        if (mvs_file_test(op, c->a))
            report(line, LACKS_BOTH, "a file test on an MVS name");
    }
    bool pattern =
        c->kind == CN_BINARY && (c->op == CO_MATCH || c->op == CO_NOMATCH);
    if (pattern && is_pure_literal(c->a) && is_pure_literal(c->b))
        report(line, LACKS_LINT,
               "ZSC113: comparing two constant literals (did you forget $ "
               "before a variable name?)");
    if (c->a)
        walk_parts(c->a->parts, line, false);
    if (c->b)
        walk_parts(c->b->parts, line, pattern);
    walk_cond(c->left, line);
    walk_cond(c->right, line);
}

/** @brief Report what a command's redirections use. */
static void walk_redirs(const redir *r, int line) {
    for (; r; r = r->next) /* a here-document's text is not a pattern */
        walk_parts(r->target ? r->target->parts : nullptr, line,
                   r->op != R_HERE);
}

/** @brief Is @p n an unconditional `exit` or `return` simple command? */
static bool is_uncond_exit(const node *n) {
    if (!n || n->kind != N_SIMPLE || !n->u.simple.args)
        return false;
    char buf[16];
    const char *name = word_text(n->u.simple.args, buf, sizeof buf);
    return name && (!strcmp(name, "exit") || !strcmp(name, "return"));
}

/**
 * @brief Report what a command tree uses that the targets lack.
 * @param n The tree.
 */
static void walk(const node *n) {
    if (!n)
        return;
    if (stack_low())
        return; /* the parser stops long before this */
    int line = n->lineno;
    walk_redirs(n->redirs, line);
    switch (n->kind) {
    case N_SIMPLE:
        walk_simple(n);
        break;
    case N_PIPE:
        if (n->u.pipe.n >= 2 && is_useless_cat(n->u.pipe.cmds[0]))
            report(n->u.pipe.cmds[0]->lineno, LACKS_LINT,
                   "ZSC111: useless use of cat in pipeline; redirect input or "
                   "pass the file directly");
        subshell_depth++;
        for (int i = 0; i < n->u.pipe.n; i++)
            walk(n->u.pipe.cmds[i]);
        subshell_depth--;
        break;
    case N_AND:
    case N_OR: {
        bool prev = status_checked;
        status_checked = true;
        walk(n->u.bin.left);
        status_checked = prev;
        walk(n->u.bin.right);
        break;
    }
    case N_SEQ:
        walk(n->u.bin.left);
        if (is_uncond_exit(n->u.bin.left) && n->u.bin.right)
            report(n->u.bin.right->lineno, LACKS_LINT,
                   "ZSC108: unreachable command after exit or return");
        walk(n->u.bin.right);
        break;
    case N_NOT: {
        bool prev = status_checked;
        status_checked = true;
        walk(n->u.body);
        status_checked = prev;
        break;
    }
    case N_BG:
    case N_SUBSHELL:
        subshell_depth++;
        walk(n->u.body);
        subshell_depth--;
        break;
    case N_GROUP:
        walk(n->u.body);
        break;
    case N_IF: {
        bool prev = status_checked;
        status_checked = true;
        walk(n->u.if_.cond);
        status_checked = prev;
        walk(n->u.if_.then_part);
        walk(n->u.if_.else_part);
        break;
    }
    case N_WHILE:
    case N_UNTIL: {
        bool prev = status_checked;
        status_checked = true;
        walk(n->u.loop.cond);
        status_checked = prev;
        walk(n->u.loop.body);
        break;
    }
    case N_FOR:
        if (n->u.for_.menu)
            report(line, LACKS_POSIX, "select");
        for (const word *fw = n->u.for_.words; fw; fw = fw->next) {
            if (has_ls_cmdsub(fw)) {
                report(line, LACKS_LINT,
                       "ZSC110: iterating over ls output breaks on "
                       "spaces/globs; use a glob instead");
                break;
            }
        }
        walk_words(n->u.for_.words, line, true);
        walk(n->u.for_.body);
        break;
    case N_CASE:
        walk_parts(n->u.case_.subject->parts, line, false);
        for (const caseitem *ci = n->u.case_.items; ci; ci = ci->next) {
            if (ci->fallthrough)
                report(line, LACKS_IBM, ";& in case");
            walk_words(ci->patterns, line, true);
            walk(ci->body);
        }
        break;
    case N_FUNC:
        if (n->u.func.ksh)
            report(line, LACKS_POSIX, "function name { } definition");
        walk(n->u.func.body);
        break;
    case N_ARITH:
        report(line, LACKS_BOTH, "(( )) arithmetic command");
        walk_arith(n->u.arith->u.arith, line);
        break;
    case N_COND:
        report(line, LACKS_POSIX, "[[ ]]");
        walk_cond(n->u.cond, line);
        break;
    case N_TIME:
        if (n->u.time.body && n->u.time.body->kind != N_SIMPLE)
            report(line, LACKS_POSIX, "time on a pipeline or compound command");
        walk(n->u.time.body);
        break;
    }
}

/* ---- files ----------------------------------------------------------- */

/**
 * @brief Check one script.
 * @param path The file, or "-" for standard input.
 * @return 0 if it uses nothing the targets lack, 1 if it does, 2 if it
 *         cannot be read or does not parse.
 */
static int check_file(const char *path) {
    bool is_stdin = !strcmp(path, "-");
    int fd = is_stdin ? 0 : open(path, O_RDONLY);
    if (fd < 0) {
        out_printf(&out2, "zshellcheck: %s: %s\n", path, strerror(errno));
        out_flush(&out2);
        return 2;
    }
    const char *name = is_stdin ? "(standard input)" : path;
    arg0 = name;
    clear_findings();
    nfuncs = 0;
    subshell_depth = 0;
    status_checked = false;
    arena *pa = arena_new();
    volatile int status = 0;

    /* volatile: read after a syntax error's longjmp. */
    node **volatile vcmds = nullptr;
    volatile size_t vncmds = 0;
    jmploc jl;
    exc_catch(&jl);
    if (setjmp(jl.buf)) {
        /* A syntax error, already reported, and the input unwound.  What
         * came before it is still checked. */
        status = 2;
    } else {
        input_push_fd(fd, is_stdin);
        for (bool eof = false; !eof;) {
            node *n = parse_command(pa, &eof);
            if (n) {
                vcmds = xrealloc(vcmds, (vncmds + 1) * sizeof *vcmds);
                vcmds[vncmds++] = n;
            }
        }
        input_pop();
    }
    exc_handler = nullptr;
    node **cmds = vcmds;
    size_t ncmds = vncmds;

    for (size_t i = 0; i < ncmds; i++)
        collect_funcs(cmds[i]);
    for (size_t i = 0; i < ncmds; i++)
        walk(cmds[i]);
    print_findings(name);
    if (nfound && !status)
        status = 1;
    free(cmds);
    arena_unref(pa);
    return status;
}

/** @brief Print the usage message. */
static void usage(output *o) {
    out_puts(o, "usage: zshellcheck [-W] [-t posix|ibm|all|lint] [file...]\n");
}

/**
 * @brief Check each file named, or standard input.
 *
 * Exit status: 0 if nothing was found, 1 if something was, 2 if a file
 * could not be read or parsed, or the usage was wrong.
 */
int main(int argc, char **argv) {
    stack_init();
#ifdef __MVS__
    /* Output in the character set z/OS expects, converted and tagged as
     * zash's is; and the platform layer reads each script by its tag. */
    (void)sys_init();
#endif
    bool add_lint = false;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "--")) {
            i++;
            break;
        }
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
            usage(&out1);
            out_puts(&out1,
                     "Report what in a shell script POSIX sh (posix) or the "
                     "z/OS /bin/sh (ibm)\nwould not run, and (-W / -t lint) "
                     "common shell bugs and z/OS pitfalls.\nExit status 0: "
                     "nothing found, 1: something found, 2: error.\n");
            flush_all();
            return 0;
        }
        if (!strcmp(argv[i], "-W") || !strcmp(argv[i], "--lint")) {
            add_lint = true;
            continue;
        }
        const char *t = nullptr;
        if (!strcmp(argv[i], "-t") && i + 1 < argc)
            t = argv[++i];
        else if (!strncmp(argv[i], "-t", 2) && argv[i][2])
            t = argv[i] + 2;
        if (t && !strcmp(t, "posix")) {
            targets = LACKS_POSIX;
        } else if (t && !strcmp(t, "ibm")) {
            targets = LACKS_IBM;
        } else if (t && !strcmp(t, "all")) {
            targets = LACKS_BOTH;
        } else if (t && !strcmp(t, "lint")) {
            targets = LACKS_LINT;
        } else {
            usage(&out2);
            flush_all();
            return 2;
        }
    }
    if (add_lint)
        targets |= LACKS_LINT;
    int status = 0;
    if (i == argc) {
        status = check_file("-");
    } else {
        for (; i < argc; i++) {
            int s = check_file(argv[i]);
            if (s > status)
                status = s;
        }
    }
    flush_all();
    clear_findings();
    free(found);
    free(funcs);
    return status;
}
