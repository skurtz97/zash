/**
 * @file zashcheck.c
 * @brief zashcheck: report what in a script POSIX sh or the z/OS /bin/sh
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

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---- what the shared code expects of a shell ------------------------- */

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
    GROW_ARRAY(found, capfound, nfound + 1, 32);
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
            repeat |= streq(found[j - 1].msg, f->msg);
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
        if (funcs[i].line <= line && streq(funcs[i].name, name))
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

static constexpr size_t FOR_VAR_MAX = 32;
static int subshell_depth;
static int walk_func_depth;
static int walk_loop_depth;
static int walk_read_depth;
static bool status_checked;
static const char *for_vars[FOR_VAR_MAX];
static size_t nfor_vars;

/**
 * @brief What the script has done so far to the tags zash puts on its pipes
 *        (docs/tagging.md, P1 to P3; sys_zos.c, pipe_tag()).
 */
typedef struct pipe_tagging {
    bool notag; /**< `set +o pipetag`: pipes untagged and unconverted */
    bool bin;   /**< `_TAG_REDIR_OUT=BIN` in the shell: deferred binary tag */
} pipe_tagging;
static pipe_tagging tagging;

static void walk(const node *n);
static void walk_parts(const wpart *p, int line, bool glob);
static void lint_cmdsub_tags(const node *n, int line);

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
            if (pm->op == PS_SUBSTR)
                report(line, LACKS_BOTH, "${x:offset:length}");
            else if (pm->op >= PS_REPL)
                report(line, LACKS_BOTH, "${x/pattern/replacement}");
            if (pm->indirect)
                report(line, LACKS_BOTH, "${!x}, an indirect expansion");
            bool pattern = pm->op >= PS_TRIML && pm->op != PS_SUBSTR;
            walk_parts(pm->arg, line, pattern);
            walk_parts(pm->arg2, line, false);
            break;
        }
        case P_CMDSUB: {
            lint_cmdsub_tags(p->u.cmd, line);
            pipe_tagging saved = tagging;
            subshell_depth++;
            walk(p->u.cmd);
            subshell_depth--;
            tagging = saved;
            break;
        }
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
        if (streq(list[i], name))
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
    if (streq(name, "read")) {
        for (const word *w = args; w; w = w->next) {
            const char *a = word_text(w, buf, sizeof buf);
            if (!a || a[0] != '-' || streq(a, "--"))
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
    } else if (streq(name, "cd")) {
        for (const word *w = args; w; w = w->next) {
            const char *a = word_text(w, buf, sizeof buf);
            if (!a || a[0] != '-' || !a[1] || streq(a, "--"))
                break;
            if (strchr(a, 'e'))
                report(line, LACKS_IBM, "cd -e");
        }
    } else if (streq(name, "printf")) {
        const char *a = word_text(args, buf, sizeof buf);
        if (a && a[0] == '-' && a[1] == 'v')
            report(line, LACKS_BOTH, "printf -v");
    } else if (streq(name, "trap")) {
        const char *a = word_text(args, buf, sizeof buf);
        if (a && streq(a, "-p"))
            report(line, LACKS_IBM, "trap -p");
        for (const word *w = args ? args->next : nullptr; w; w = w->next) {
            a = word_text(w, buf, sizeof buf);
            if (a && (streq(a, "ERR") || streq(a, "DEBUG")))
                report(line, LACKS_POSIX, "an ERR or DEBUG trap");
        }
    } else if (streq(name, "set")) {
        for (const word *w = args; w; w = w->next) {
            const char *a = word_text(w, buf, sizeof buf);
            if (!a || (a[0] != '-' && a[0] != '+') || streq(a, "--"))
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
    } else if (streq(name, "echo")) {
        const char *a = word_text(args, buf, sizeof buf);
        if (a && a[0] == '-' && a[1] && strspn(a + 1, "neE") == strlen(a + 1))
            report(line, LACKS_BOTH, "echo with an option; printf is portable");
    } else if (streq(name, "test") || streq(name, "[")) {
        int n = 0;
        const word *mid = nullptr;
        for (const word *w = args; w; w = w->next) {
            const char *a = word_text(w, buf, sizeof buf);
            if (a && streq(a, "=="))
                report(line, LACKS_BOTH, "== in test; = is portable");
            if (a && !streq(a, "-a") && mvs_file_test(a, w->next))
                report(line, LACKS_BOTH, "a file test on an MVS name");
            if (++n == 2)
                mid = w;
            if (!w->next && streq(name, "[") && a && streq(a, "]"))
                n--;
        }
        const char *op =
            n == 3 && mid ? word_text(mid, buf, sizeof buf) : nullptr;
        if (op && (streq(op, "<") || streq(op, ">")))
            report(line, LACKS_IBM, "< or > in test");
    } else if (streq(name, "alias")) {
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

/** @brief ZOAU dataset commands that expect bare MVS dataset names. */
static const char *const zoau_ds_cmds[] = {
    "dcat", "dcp", "ddiff", "decho",  "dgrep",  "dhead", "dinfo", "dls",
    "dmv",  "drm", "dtail", "dtouch", "dunzip", "dzip",  "jsub",
};

/** @brief Does @p w contain an unquoted non-numeric variable (excluding $@/$*)?
 */
static bool has_unquoted_var(const word *w) {
    for (const wpart *p = w ? w->parts : nullptr; p; p = p->next) {
        if (p->quoted || p->kind != P_PARAM)
            continue;
        if (p->u.param->type == PT_SPECIAL && p->u.param->op == PS_NORMAL &&
            strchr("@*?#$!", p->u.param->special))
            continue;
        return true;
    }
    return false;
}

/** @brief Does @p w contain any parameter, command, or arithmetic expansion? */
static bool has_any_expansion(const word *w) {
    for (const wpart *p = w ? w->parts : nullptr; p; p = p->next) {
        if (p->kind != P_LIT)
            return true;
    }
    return false;
}

/** @brief Does @p w start with a quoted tilde (`"~"` or `"~/..."`)? */
static bool has_quoted_tilde(const word *w) {
    if (!w || !w->parts)
        return false;
    const wpart *p = w->parts;
    if (!p->quoted || p->kind != P_LIT || p->u.lit.len == 0)
        return false;
    if (p->u.lit.s[0] != '~')
        return false;
    return p->u.lit.len == 1 || p->u.lit.s[1] == '/';
}

/** @brief Does @p w expand `$@` or `$*`? */
static bool has_at_or_star_param(const word *w) {
    for (const wpart *p = w ? w->parts : nullptr; p; p = p->next) {
        if (p->kind == P_PARAM && p->u.param->type == PT_SPECIAL &&
            p->u.param->op == PS_NORMAL &&
            (p->u.param->special == '@' || p->u.param->special == '*'))
            return true;
    }
    return false;
}

/** @brief Does @p w mix `"$@"` with adjacent text or expansions? */
static bool mixes_at_with_text(const word *w) {
    if (!w || !w->parts || !w->parts->next)
        return false;
    for (const wpart *p = w->parts; p; p = p->next) {
        if (p->kind == P_PARAM && p->u.param->type == PT_SPECIAL &&
            p->u.param->op == PS_NORMAL && p->u.param->special == '@')
            return true;
    }
    return false;
}

/** @brief Does @p w mix a non-empty literal with an expansion? */
static bool has_nonempty_lit_and_exp(const word *w) {
    bool lit = false;
    bool exp = false;
    for (const wpart *p = w ? w->parts : nullptr; p; p = p->next) {
        if (p->kind == P_LIT && p->u.lit.len > 0)
            lit = true;
        else if (p->kind != P_LIT)
            exp = true;
    }
    return lit && exp;
}

/** @brief Is @p s a decimal integer literal? */
static bool is_int_literal(const char *s) {
    if (!s || !*s)
        return false;
    if (*s == '+' || *s == '-')
        s++;
    if (!*s)
        return false;
    for (; *s; s++) {
        if (*s < '0' || *s > '9')
            return false;
    }
    return true;
}

/** @brief Is @p op a numeric test operator? */
static bool is_numeric_test_op(const char *op) {
    return streq(op, "-eq") || streq(op, "-ne") || streq(op, "-lt") ||
           streq(op, "-le") || streq(op, "-gt") || streq(op, "-ge");
}

/** @brief Are two AST words structurally identical? */
static bool words_equal(const word *a, const word *b) {
    if (!a || !b)
        return false;
    const wpart *pa = a->parts;
    const wpart *pb = b->parts;
    for (; pa && pb; pa = pa->next, pb = pb->next) {
        if (pa->kind != pb->kind)
            return false;
        if (pa->kind == P_LIT) {
            if (pa->u.lit.len != pb->u.lit.len ||
                memcmp(pa->u.lit.s, pb->u.lit.s, pa->u.lit.len) != 0)
                return false;
        } else if (pa->kind == P_PARAM) {
            const param *xa = pa->u.param;
            const param *xb = pb->u.param;
            if (xa->type != xb->type || xa->op != xb->op ||
                xa->colon != xb->colon)
                return false;
            if (xa->type == PT_VAR) {
                if (xa->nlen != xb->nlen ||
                    memcmp(xa->name, xb->name, xa->nlen) != 0)
                    return false;
            } else if (xa->type == PT_POS) {
                if (xa->pos != xb->pos)
                    return false;
            } else if (xa->special != xb->special) {
                return false;
            }
            if (xa->arg || xb->arg)
                return false;
        } else {
            return false;
        }
    }
    return !pa && !pb;
}

/** @brief Does @p w contain `$(target ...)`? */
static bool cmdsub_calls(const word *w, const char *target) {
    for (const wpart *p = w ? w->parts : nullptr; p; p = p->next) {
        if (p->kind != P_CMDSUB || !p->u.cmd || p->u.cmd->kind != N_SIMPLE)
            continue;
        char buf[32];
        const char *cmd = word_text(p->u.cmd->u.simple.args, buf, sizeof buf);
        if (cmd && streq(cmd, target))
            return true;
    }
    return false;
}

/** @brief Does @p w have an unquoted glob starting with `*` or `?`? */
static bool has_unanchored_glob(const word *w) {
    if (!w || !w->parts)
        return false;
    const wpart *p = w->parts;
    if (p->quoted || p->kind != P_LIT || p->u.lit.len == 0)
        return false;
    return p->u.lit.s[0] == '*' || p->u.lit.s[0] == '?';
}

/** @brief Does @p w contain any unquoted glob character (`*`, `?`, `[`)? */
static bool has_unquoted_glob(const word *w) {
    for (const wpart *p = w ? w->parts : nullptr; p; p = p->next) {
        if (p->quoted || p->kind != P_LIT)
            continue;
        for (size_t i = 0; i < p->u.lit.len; i++) {
            char c = p->u.lit.s[i];
            if (c == '*' || c == '?' || c == '[')
                return true;
        }
    }
    return false;
}

/** @brief Does @p w look like `//'DSN'` where the shell strips single quotes?
 */
static bool is_unquoted_mvs_dsn(const word *w) {
    if (!w || !w->parts || !w->parts->next)
        return false;
    const wpart *p0 = w->parts;
    const wpart *p1 = p0->next;
    if (p0->quoted || p0->kind != P_LIT || p0->u.lit.len != 2 ||
        memcmp(p0->u.lit.s, "//", 2) != 0)
        return false;
    if (!p1->quoted || p1->kind != P_LIT || p1->u.lit.len < 2)
        return false;
    if (p1->u.lit.s[0] == '\'')
        return false;
    return memchr(p1->u.lit.s, '.', p1->u.lit.len) != nullptr;
}

/** @brief Is @p n a simple command calling @p target? */
static bool node_is_cmd(const node *n, const char *target) {
    if (!n || n->kind != N_SIMPLE || !n->u.simple.args)
        return false;
    char buf[32];
    const char *name = word_text(n->u.simple.args, buf, sizeof buf);
    return name && streq(name, target);
}

/** @brief Does @p n (a `while` condition) invoke `read`? */
static bool cond_uses_read(const node *n) {
    if (!n)
        return false;
    if (n->kind == N_SIMPLE)
        return node_is_cmd(n, "read");
    if (n->kind == N_AND || n->kind == N_OR || n->kind == N_SEQ)
        return cond_uses_read(n->u.bin.left) || cond_uses_read(n->u.bin.right);
    return false;
}

/** @brief Is @p n a bare variable assignment or `read` (lost in a pipeline)? */
static bool is_pipe_var_sink(const node *n) {
    if (!n || n->kind != N_SIMPLE)
        return false;
    if (n->u.simple.assigns && !n->u.simple.args)
        return true;
    return node_is_cmd(n, "read");
}

/** @brief Does @p w contain a quoted part? */
static bool has_quoted_part(const word *w) {
    for (const wpart *p = w ? w->parts : nullptr; p; p = p->next) {
        if (p->quoted)
            return true;
    }
    return false;
}

/** @brief Does @p w consist of a single quoted expansion (e.g. `"$var"`)? */
static bool is_single_quoted_exp(const word *w) {
    if (!w || !w->parts || w->parts->next)
        return false;
    const wpart *p = w->parts;
    if (!p->quoted)
        return false;
    if (p->kind == P_CMDSUB)
        return true;
    if (p->kind == P_PARAM) {
        /* "$@" expands to multiple words, unlike "$var" or "$*". */
        return !(p->u.param->type == PT_SPECIAL &&
                 p->u.param->op == PS_NORMAL && p->u.param->special == '@');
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
    if (!name || !streq(name, "cat"))
        return false;
    const word *arg = w ? w->next : nullptr;
    if (!arg || arg->next)
        return false;
    const char *a = word_text(arg, buf, sizeof buf);
    return !a || (a[0] != '-' && a[0] != '\0');
}

/** @brief Lint `[ ... ]` and `test` expressions
 * (ZSC101/106/113/114/121/122/123/126/127). */
static void lint_test(const char *name, const word *args, int line) {
    char buf[64];
    bool bracket = streq(name, "[");
    /* ZSC126: single literal operand `[ false ]` / `[ true ]` is always true.
     */
    if (args) {
        const word *second = args->next;
        bool single = !second || (bracket && !second->next);
        if (single && is_pure_literal(args)) {
            const char *t = word_text(args, buf, sizeof buf);
            if (!bracket || !t || !streq(t, "]"))
                report(line, LACKS_LINT,
                       "ZSC126: single literal operand in [ ... ] is always "
                       "true (even [ false ])");
        }
    }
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
        if (!op)
            continue;
        if ((streq(op, "-n") || streq(op, "-z")) && a->next) {
            const word *v = a->next;
            if (!(bracket && !v->next)) {
                if (is_pure_literal(v))
                    report(line, LACKS_LINT,
                           "ZSC106: -n/-z on a constant literal (did you "
                           "forget $ before a variable name?)");
                else if (has_nonempty_lit_and_exp(v))
                    report(line, LACKS_LINT,
                           "ZSC121: -n/-z with literal text around an "
                           "expansion is always true/false");
            }
        }
        if (prev && a->next && (streq(op, "-a") || streq(op, "-o"))) {
            const word *rhs = a->next;
            if (!(bracket && !rhs->next))
                report(line, LACKS_LINT,
                       "ZSC122: avoid deprecated -a/-o in [ ... ]; use "
                       "[ ... ] && [ ... ] or ||");
        }
        bool is_str_cmp = streq(op, "=") || streq(op, "==") || streq(op, "!=");
        bool is_num_cmp = is_numeric_test_op(op);
        if (prev && a->next && (is_str_cmp || is_num_cmp)) {
            const word *rhs = a->next;
            if (!(bracket && !rhs->next)) {
                if (is_str_cmp && is_pure_literal(prev) && is_pure_literal(rhs))
                    report(line, LACKS_LINT,
                           "ZSC113: comparing two constant literals (did you "
                           "forget $ before a variable name?)");
                else if (words_equal(prev, rhs))
                    report(line, LACKS_LINT,
                           "ZSC127: comparing identical operands is always "
                           "true or false");
                if (is_num_cmp) {
                    char lbuf[64];
                    char rbuf[64];
                    const char *ls = word_text(prev, lbuf, sizeof lbuf);
                    const char *rs = word_text(rhs, rbuf, sizeof rbuf);
                    if ((ls && !is_int_literal(ls)) ||
                        (rs && !is_int_literal(rs)))
                        report(line, LACKS_LINT,
                               "ZSC123: numeric test operator used with "
                               "non-integer literal operand");
                }
            }
        }
    }
}

/** @brief Lint `rm` invocations for catastrophic path bugs (ZSC135/ZSC136). */
static void lint_rm(const word *args, int line) {
    bool recursive = false;
    bool end_opts = false;
    char buf[64];
    for (const word *a = args; a; a = a->next) {
        const char *s = word_text(a, buf, sizeof buf);
        if (!end_opts && s && s[0] == '-' && s[1]) {
            if (streq(s, "--")) {
                end_opts = true;
                continue;
            }
            if (strchr(s + 1, 'r') || strchr(s + 1, 'R') ||
                streq(s, "--recursive"))
                recursive = true;
            continue;
        }
        end_opts = true;
        if (!recursive)
            continue;
        if (s && (streq(s, "/") || streq(s, "/*"))) {
            report(line, LACKS_LINT, "ZSC136: destructive rm -rf on / or /*");
            continue;
        }
        /* "$var/" or "$var/..." without ${var:?} becomes "/" if var is empty.
         */
        if (a->parts && a->parts->kind == P_PARAM &&
            a->parts->u.param->op != PS_QUESTION && a->parts->next &&
            a->parts->next->kind == P_LIT && a->parts->next->u.lit.len > 0 &&
            a->parts->next->u.lit.s[0] == '/')
            report(line, LACKS_LINT,
                   "ZSC135: use \"${var:?}/...\" with rm -rf to avoid "
                   "deleting / if var is empty");
    }
}

/* ---- pipe tags (z/OS) ------------------------------------------------ */

/** @brief zash's builtins (src/builtin.c), the z/OS ones included. */
static const char *const zash_builtins[] = {
    ".",       ":",         "[",        "alias",    "alloc",   "autoload",
    "bg",      "bind",      "break",    "builtin",  "cd",      "chdir",
    "command", "complete",  "continue", "dirs",     "echo",    "eval",
    "exec",    "exit",      "export",   "false",    "fc",      "fg",
    "free",    "functions", "getopts",  "hash",     "integer", "jobs",
    "kill",    "let",       "local",    "popd",     "print",   "printf",
    "pushd",   "pwd",       "read",     "readonly", "return",  "set",
    "setvar",  "shift",     "steplib",  "sysinfo",  "tag",     "test",
    "times",   "trap",      "true",     "type",     "typeset", "ulimit",
    "umask",   "unalias",   "unset",    "wait",     "whence",  "withdd",
};

/** @brief Builtins whose output is text zash writes, in ISO8859-1. */
static const char *const text_writers[] = {
    "echo", "print", "printf", "pwd", "sysinfo", "type", "whence",
};

/** @brief Is @p v `BIN` in either case, as tag_value() reads it? */
static bool is_bin_value(const char *v) {
    for (size_t i = 0; i < 3; i++) {
        if (!v[i] || tolower((unsigned char)v[i]) != "bin"[i])
            return false;
    }
    return !v[3];
}

/**
 * @brief Does @p w assign `_TAG_REDIR_OUT`?
 * @param w   The word.
 * @param bin Set to whether the value is a literal `BIN`.
 */
static bool assigns_tag_out(const word *w, bool *bin) {
    static const char name[] = "_TAG_REDIR_OUT=";
    static constexpr size_t NAME_LEN = sizeof name - 1;
    char buf[64];
    const char *t = word_text(w, buf, sizeof buf);
    const wpart *p = w ? w->parts : nullptr;
    if (t ? !STR_PREFIX(t, "_TAG_REDIR_OUT=")
          : !p || p->kind != P_LIT || p->u.lit.len < NAME_LEN ||
                memcmp(p->u.lit.s, name, NAME_LEN) != 0)
        return false;
    *bin = t && is_bin_value(t + NAME_LEN);
    return true;
}

/** @brief Does a list of redirections move descriptor @p fd? */
static bool redirects_fd(const redir *r, int fd) {
    for (; r; r = r->next) {
        if (r->fd == fd)
            return true;
    }
    return false;
}

/** @brief Who is at one end of a pipe, as far as the text shows. */
typedef enum pipe_end : uint8_t {
    END_UNKNOWN,
    END_SHELL,    /**< zash reads or writes the text itself */
    END_EXTERNAL, /**< a program, which may be EBCDIC */
} pipe_end;

/**
 * @brief Who writes into (or reads from) a pipe at this pipeline stage.
 *
 * Only what is certain counts as the shell: a text-writing builtin, `read`,
 * or a `while read` loop, with that end not redirected.  A function or a
 * compound command may run either, and is unknown.
 *
 * @param n      The stage.
 * @param writer The stage writes into the pipe (else it reads from it).
 */
static pipe_end stage_end(const node *n, bool writer) {
    int fd = writer ? 1 : 0;
    if (!n || redirects_fd(n->redirs, fd))
        return END_UNKNOWN;
    if (n->kind == N_WHILE || n->kind == N_UNTIL)
        return !writer && cond_uses_read(n->u.loop.cond) ? END_SHELL
                                                         : END_UNKNOWN;
    if (n->kind != N_SIMPLE)
        return END_UNKNOWN;
    char buf[64];
    const char *name = word_text(n->u.simple.args, buf, sizeof buf);
    if (!name || is_func(name, n->lineno))
        return END_UNKNOWN;
    if (!in_list(zash_builtins, ARRAY_LEN(zash_builtins), name))
        return END_EXTERNAL;
    bool shell = writer ? in_list(text_writers, ARRAY_LEN(text_writers), name)
                        : streq(name, "read");
    return shell ? END_SHELL : END_UNKNOWN;
}

/** @brief Why pipes are not converted at this point, or nullptr. */
static const char *untagged_pipes(void) {
    if (tagging.bin)
        return "ZSC156: with _TAG_REDIR_OUT=BIN set this pipe is not "
               "converted; text between the shell and a z/OS (EBCDIC) "
               "program is garbled";
    if (tagging.notag)
        return "ZSC155: after set +o pipetag this pipe is not converted; "
               "text between the shell and a z/OS (EBCDIC) program is garbled";
    return nullptr;
}

/**
 * @brief Report a pipeline whose text depends on how its pipes are tagged
 *        (ZSC154/155/156).
 *
 * A `_TAG_REDIR_OUT=BIN` prefix on a stage does not keep binary data
 * intact between programs of the two character sets (docs/tagging.md,
 * "Limits").  With pipe tagging off or replaced by a binary tag, nothing
 * converts the text that crosses between the shell and a program.
 */
static void lint_pipe_tags(const node *n) {
    int nc = n->u.pipe.n;
    for (int i = 0; i + 1 < nc; i++) {
        const node *st = n->u.pipe.cmds[i];
        if (st->kind != N_SIMPLE || !st->u.simple.args ||
            redirects_fd(st->redirs, 1))
            continue;
        bool bin = false;
        for (const word *a = st->u.simple.assigns; a; a = a->next) {
            if (assigns_tag_out(a, &bin) && bin) {
                report(st->lineno, LACKS_LINT,
                       "ZSC154: _TAG_REDIR_OUT=BIN does not keep binary data "
                       "intact through a pipe between z/OS and ASCII "
                       "programs; keep both ends in one character set");
                break;
            }
        }
    }
    const char *why = untagged_pipes();
    for (int i = 0; why && i + 1 < nc; i++) {
        pipe_end w = stage_end(n->u.pipe.cmds[i], true);
        pipe_end r = stage_end(n->u.pipe.cmds[i + 1], false);
        if ((w == END_SHELL && r == END_EXTERNAL) ||
            (w == END_EXTERNAL && r == END_SHELL)) {
            report(n->u.pipe.cmds[i]->lineno, LACKS_LINT, why);
            break;
        }
    }
}

/** @brief Report `$(program)` read through a pipe that is not converted. */
static void lint_cmdsub_tags(const node *n, int line) {
    const char *why = untagged_pipes();
    if (!why || !n)
        return;
    if (n->kind == N_PIPE)
        n = n->u.pipe.cmds[n->u.pipe.n - 1];
    if (stage_end(n, true) == END_EXTERNAL)
        report(line, LACKS_LINT, why);
}

/**
 * @brief Follow what a simple command does to pipe tagging:
 *        `set +o pipetag`, `set -o pipetag`, and `_TAG_REDIR_OUT` set
 *        or unset in the shell (not as a prefix, which lasts for its
 *        command).
 */
static void track_pipe_tags(const node *n, const char *name, const word *args) {
    char buf[64];
    bool bin = false;
    if (!name) {
        for (const word *a = n->u.simple.assigns; a; a = a->next) {
            if (assigns_tag_out(a, &bin))
                tagging.bin = bin;
        }
    } else if (streq(name, "export") || streq(name, "readonly") ||
               streq(name, "typeset") || streq(name, "local")) {
        for (const word *a = args; a; a = a->next) {
            if (assigns_tag_out(a, &bin))
                tagging.bin = bin;
        }
    } else if (streq(name, "unset")) {
        for (const word *a = args; a; a = a->next) {
            const char *s = word_text(a, buf, sizeof buf);
            if (s && streq(s, "_TAG_REDIR_OUT"))
                tagging.bin = false;
        }
    } else if (streq(name, "set")) {
        for (const word *w = args; w; w = w->next) {
            const char *a = word_text(w, buf, sizeof buf);
            if (!a || (a[0] != '-' && a[0] != '+') || streq(a, "--"))
                break;
            if (!strchr(a, 'o') || !w->next)
                continue;
            bool off = a[0] == '+';
            w = w->next;
            const char *o = word_text(w, buf, sizeof buf);
            if (o && streq(o, "pipetag"))
                tagging.notag = off;
        }
    }
}

/**
 * @brief Run ShellCheck-style bug and z/OS pitfall checks on a simple command.
 */
static void lint_simple(const node *n, const char *name, const word *args,
                        int line) {
    if (!(targets & LACKS_LINT))
        return;

    /* ZSC118 / ZSC153: assignment hazards. */
    for (const word *as = n->u.simple.assigns; as; as = as->next) {
        if (has_at_or_star_param(as))
            report(line, LACKS_LINT,
                   "ZSC118: assigning $@ or $* to a scalar variable loses "
                   "argument boundaries");
        char abuf[256];
        const char *at = word_text(as, abuf, sizeof abuf);
        if (at && STR_PREFIX(at, "STEPLIB=") && strstr(at + 8, "//'"))
            report(line, LACKS_LINT,
                   "ZSC153: STEPLIB uses bare colon-separated dataset names, "
                   "not //'DSN'");
    }

    /* ZSC105 / ZSC129: redirection hazards. */
    bool saw_2_to_1 = false;
    bool has_out_file = false;
    bool has_in_redir = false;
    for (const redir *r = n->redirs; r; r = r->next) {
        if (r->op == R_IN || r->op == R_HERE || r->op == R_HERESTR)
            has_in_redir = true;
        if (r->op == R_DUPOUT && r->fd == 2) {
            char tbuf[16];
            const char *t = word_text(r->target, tbuf, sizeof tbuf);
            if (t && streq(t, "1"))
                saw_2_to_1 = true;
        }
        if (r->op == R_OUT || r->op == R_CLOBBER || r->op == R_APPEND) {
            char obuf[256];
            const char *outp = word_text(r->target, obuf, sizeof obuf);
            if (r->fd == 1 && saw_2_to_1)
                report(line, LACKS_LINT,
                       "ZSC129: 2>&1 before >file redirects stderr to the old "
                       "stdout; put >file before 2>&1");
            if (!outp || !streq(outp, "/dev/null"))
                has_out_file = true;
            if ((r->op == R_OUT || r->op == R_CLOBBER) && outp &&
                !streq(outp, "/dev/null")) {
                bool same = false;
                for (const redir *ri = n->redirs; ri && !same; ri = ri->next) {
                    if (ri->op != R_IN)
                        continue;
                    char ibuf[256];
                    const char *inp = word_text(ri->target, ibuf, sizeof ibuf);
                    if (inp && streq(inp, outp))
                        same = true;
                }
                for (const word *a = args; a && !same; a = a->next) {
                    char abuf[256];
                    const char *ap = word_text(a, abuf, sizeof abuf);
                    if (ap && streq(ap, outp))
                        same = true;
                }
                if (same)
                    report(line, LACKS_LINT,
                           "ZSC105: redirecting output to the same file being "
                           "read truncates it before reading");
            }
        }
    }

    track_pipe_tags(n, name, args);
    if (!name)
        return;

    bool is_test = streq(name, "[") || streq(name, "test");
    bool is_decl = streq(name, "export") || streq(name, "local") ||
                   streq(name, "readonly") || streq(name, "typeset");

    if (is_test)
        lint_test(name, args, line);

    /* ZSC102: cd without checking exit status. */
    if (streq(name, "cd") && !status_checked)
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

    /* ZSC141: local used outside a function. */
    if (streq(name, "local") && walk_func_depth == 0)
        report(line, LACKS_LINT,
               "ZSC141: 'local' is only valid inside a function");

    /* ZSC142: break/continue outside a loop. */
    if ((streq(name, "break") || streq(name, "continue")) &&
        walk_loop_depth == 0)
        report(line, LACKS_LINT,
               "ZSC142: break/continue is only valid inside a loop");

    /* ZSC143: exit/return with non-numeric or out-of-range literal status. */
    if ((streq(name, "exit") || streq(name, "return")) && args) {
        char ebuf[32];
        const char *es = word_text(args, ebuf, sizeof ebuf);
        if (es) {
            if (!is_int_literal(es)) {
                report(line, LACKS_LINT,
                       "ZSC143: exit/return status must be an integer 0..255");
            } else {
                long v = strtol(es, nullptr, 10);
                if (v < 0 || v > 255)
                    report(line, LACKS_LINT,
                           "ZSC143: exit/return status must be in 0..255");
            }
        }
    }

    /* ZSC104: z/OS alloc/free inside a subshell or pipeline. */
    if (subshell_depth > 0 && (streq(name, "alloc") || streq(name, "free")))
        report(line, LACKS_LINT,
               "ZSC104: alloc/free inside a subshell or pipeline will not "
               "affect the parent shell's TIOT");

    /* ZSC133: sudo with shell output redirection. */
    if (streq(name, "sudo") && has_out_file)
        report(line, LACKS_LINT,
               "ZSC133: sudo does not affect redirects; pipe to 'sudo tee' "
               "instead");

    /* ZSC134: ssh/ffmpeg inside a while-read loop consumes stdin. */
    if (walk_read_depth > 0 && !has_in_redir &&
        (streq(name, "ssh") || streq(name, "ffmpeg"))) {
        bool has_n = false;
        char sbuf[32];
        for (const word *a = args; a; a = a->next) {
            const char *s = word_text(a, sbuf, sizeof sbuf);
            if (s && (streq(s, "-n") || streq(s, "-nostdin"))) {
                has_n = true;
                break;
            }
        }
        if (!has_n)
            report(line, LACKS_LINT,
                   "ZSC134: ssh/ffmpeg inside a while-read loop may consume "
                   "stdin; add -n or < /dev/null");
    }

    /* ZSC116: trap with expanded (double-quoted) action string. */
    if (streq(name, "trap") && args && args->next) {
        char tbuf[16];
        const char *first = word_text(args, tbuf, sizeof tbuf);
        if (!(first && (streq(first, "-") || streq(first, "-p") ||
                        streq(first, "-l"))) &&
            has_any_expansion(args))
            report(line, LACKS_LINT,
                   "ZSC116: trap action expands now when set, not when "
                   "triggered; use single quotes");
    }

    /* ZSC120: printf format string contains an expansion. */
    if (streq(name, "printf") && args) {
        const word *fmt = args;
        char pbuf[32];
        const char *s = word_text(fmt, pbuf, sizeof pbuf);
        if (s && streq(s, "-v") && fmt->next)
            fmt = fmt->next->next;
        else if (s && streq(s, "--"))
            fmt = fmt->next;
        if (fmt && has_any_expansion(fmt))
            report(line, LACKS_LINT,
                   "ZSC120: avoid variables in printf format string; use "
                   "printf '%s' \"$var\"");
    }

    /* ZSC140: echo -n / echo -e are unportable; use printf. */
    if (streq(name, "echo") && args) {
        char ebuf[16];
        const char *optstr = word_text(args, ebuf, sizeof ebuf);
        if (optstr && optstr[0] == '-' && optstr[1] &&
            (strchr(optstr + 1, 'e') || strchr(optstr + 1, 'n')))
            report(line, LACKS_LINT,
                   "ZSC140: echo -e/-n is unportable across shells; use "
                   "printf instead");
    }

    /* ZSC135 / ZSC136: destructive rm -rf checks. */
    if (streq(name, "rm"))
        lint_rm(args, line);

    /* ZSC137: unanchored glob with rm/mv/cp/chmod/chown. */
    if (streq(name, "rm") || streq(name, "mv") || streq(name, "cp") ||
        streq(name, "chmod") || streq(name, "chown")) {
        bool saw_dd = false;
        char gbuf[16];
        for (const word *a = args; a; a = a->next) {
            const char *s = word_text(a, gbuf, sizeof gbuf);
            if (s && streq(s, "--")) {
                saw_dd = true;
                break;
            }
            if (has_unanchored_glob(a)) {
                report(line, LACKS_LINT,
                       "ZSC137: use ./* or -- so filenames starting with '-' "
                       "are not parsed as options");
                break;
            }
        }
        (void)saw_dd;
    }

    /* ZSC147: unquoted glob after find -name/-iname/-path. */
    if (streq(name, "find")) {
        char fbuf[32];
        for (const word *a = args; a && a->next; a = a->next) {
            const char *s = word_text(a, fbuf, sizeof fbuf);
            if (s &&
                (streq(s, "-name") || streq(s, "-iname") || streq(s, "-path") ||
                 streq(s, "-wholename")) &&
                has_unquoted_glob(a->next)) {
                report(line, LACKS_LINT,
                       "ZSC147: quote the pattern after find -name/-path so "
                       "the shell does not expand it");
                break;
            }
        }
    }

    /* ZSC150: sed -i is non-POSIX and unavailable on z/OS. */
    if (streq(name, "sed")) {
        char sbuf[32];
        for (const word *a = args; a; a = a->next) {
            const char *s = word_text(a, sbuf, sizeof sbuf);
            if (!s || s[0] != '-' || streq(s, "--"))
                break;
            if (STR_PREFIX(s, "-i") || streq(s, "--in-place")) {
                report(line, LACKS_LINT,
                       "ZSC150: sed -i is non-POSIX and unavailable on z/OS "
                       "(write to a temp file and mv)");
                break;
            }
        }
    }

    /* ZSC151 / ZSC152: ZOAU dataset command pitfalls. */
    if (in_list(zoau_ds_cmds, ARRAY_LEN(zoau_ds_cmds), name)) {
        bool rep_slash = false;
        bool rep_glob = false;
        char zbuf[256];
        for (const word *a = args; a; a = a->next) {
            const char *s = word_text(a, zbuf, sizeof zbuf);
            if (!rep_slash && s && STR_PREFIX(s, "//'")) {
                report(line, LACKS_LINT,
                       "ZSC151: ZOAU commands expect bare dataset names "
                       "(e.g. SYS1.PARMLIB), not //'DSN'");
                rep_slash = true;
            }
            if (!rep_glob && has_unquoted_glob(a)) {
                report(
                    line, LACKS_LINT,
                    "ZSC152: quote dataset wildcards for ZOAU commands "
                    "(e.g. 'USER.*') so the shell does not glob local files");
                rep_glob = true;
            }
        }
    }

    /* Per-argument checks: ZSC109, ZSC115, ZSC117, ZSC119, ZSC149. */
    bool reported_cmdsub = false;
    bool reported_var = false;
    bool reported_tilde = false;
    bool reported_at_mix = false;
    bool reported_mvs_quote = false;
    for (const word *a = args; a; a = a->next) {
        if (!is_test && !is_decl && !reported_cmdsub &&
            has_unquoted_cmdsub(a)) {
            report(line, LACKS_LINT,
                   "ZSC109: unquoted command substitution $(...); quote "
                   "\"$(...)\" to prevent word splitting");
            reported_cmdsub = true;
        }
        if (!is_test && !reported_var && has_unquoted_var(a)) {
            report(line, LACKS_LINT,
                   "ZSC115: unquoted variable expansion; quote \"$var\" to "
                   "prevent word splitting and globbing");
            reported_var = true;
        }
        if (!reported_tilde && has_quoted_tilde(a)) {
            report(line, LACKS_LINT,
                   "ZSC117: tilde ~ does not expand inside quotes; use "
                   "\"$HOME\" or leave ~ unquoted");
            reported_tilde = true;
        }
        if (!reported_at_mix && mixes_at_with_text(a)) {
            report(line, LACKS_LINT,
                   "ZSC119: mixing \"$@\" with adjacent text produces "
                   "unexpected word boundaries");
            reported_at_mix = true;
        }
        if (!reported_mvs_quote && is_unquoted_mvs_dsn(a)) {
            report(line, LACKS_LINT,
                   "ZSC149: shell strips single quotes in //'DSN'; quote as "
                   "\"//'DSN'\" so TSO userid is not prefixed");
            reported_mvs_quote = true;
        }
    }

    /* ZSC112: read without -r mangles backslashes. */
    if (streq(name, "read")) {
        bool has_r = false;
        char buf[64];
        for (const word *a = args; a; a = a->next) {
            const char *optstr = word_text(a, buf, sizeof buf);
            if (!optstr || optstr[0] != '-' || !optstr[1] ||
                streq(optstr, "--"))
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
    while (name && streq(name, "command") && w->next) {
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
        if (streq(unportable[i].name, copy)) {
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
    if (c->kind == CN_BINARY && c->op == CO_REGEX) {
        report(line, LACKS_BOTH, "=~ in [[ ]]");
        if (has_quoted_part(c->b))
            report(line, LACKS_LINT,
                   "ZSC124: quoted RHS of =~ in [[ ]] matches literally, not "
                   "as a regex");
    }
    if (c->kind == CN_UNARY) {
        char op[3] = {'-', c->uop, '\0'};
        if (mvs_file_test(op, c->a))
            report(line, LACKS_BOTH, "a file test on an MVS name");
        if (c->uop == 'n' || c->uop == 'z') {
            if (is_pure_literal(c->a))
                report(line, LACKS_LINT,
                       "ZSC106: -n/-z on a constant literal (did you forget $ "
                       "before a variable name?)");
            else if (has_nonempty_lit_and_exp(c->a))
                report(line, LACKS_LINT,
                       "ZSC121: -n/-z with literal text around an expansion is "
                       "always true/false");
        }
    }
    if (c->kind == CN_STRING && is_pure_literal(c->a))
        report(line, LACKS_LINT,
               "ZSC126: single literal operand in [[ ... ]] is always true "
               "(even [[ false ]])");
    bool pattern =
        c->kind == CN_BINARY && (c->op == CO_MATCH || c->op == CO_NOMATCH);
    if (pattern) {
        if (is_pure_literal(c->a) && is_pure_literal(c->b))
            report(line, LACKS_LINT,
                   "ZSC113: comparing two constant literals (did you forget $ "
                   "before a variable name?)");
        else if (words_equal(c->a, c->b))
            report(line, LACKS_LINT,
                   "ZSC127: comparing identical operands is always true or "
                   "false");
        if (has_unquoted_var(c->b))
            report(line, LACKS_LINT,
                   "ZSC125: quote the RHS of ==/!= in [[ ]] to prevent glob "
                   "matching");
    }
    if (c->kind == CN_BINARY && c->op >= CO_EQ && c->op <= CO_GE) {
        if (words_equal(c->a, c->b))
            report(line, LACKS_LINT,
                   "ZSC127: comparing identical operands is always true or "
                   "false");
        char lbuf[64];
        char rbuf[64];
        const char *ls = word_text(c->a, lbuf, sizeof lbuf);
        const char *rs = word_text(c->b, rbuf, sizeof rbuf);
        if ((ls && !is_int_literal(ls)) || (rs && !is_int_literal(rs)))
            report(line, LACKS_LINT,
                   "ZSC123: numeric test operator used with non-integer "
                   "literal operand");
    }
    if (c->a)
        walk_parts(c->a->parts, line, false);
    if (c->b)
        walk_parts(c->b->parts, line, pattern);
    walk_cond(c->left, line);
    walk_cond(c->right, line);
}

/** @brief Report what a command's redirections use. */
static void walk_redirs(const redir *r, int line) {
    for (; r; r = r->next) {
        if (r->op == R_HERESTR)
            report(line, LACKS_BOTH, "<<<, a here-string");
        /* a here-document's or here-string's text is not a pattern */
        walk_parts(r->target ? r->target->parts : nullptr, line,
                   r->op != R_HERE && r->op != R_HERESTR);
    }
}

/** @brief Is @p n an unconditional `exit` or `return` simple command? */
static bool is_uncond_exit(const node *n) {
    if (!n || n->kind != N_SIMPLE || !n->u.simple.args)
        return false;
    char buf[16];
    const char *name = word_text(n->u.simple.args, buf, sizeof buf);
    return name && (streq(name, "exit") || streq(name, "return"));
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
    case N_PIPE: {
        if (n->u.pipe.n >= 2 && is_useless_cat(n->u.pipe.cmds[0]))
            report(n->u.pipe.cmds[0]->lineno, LACKS_LINT,
                   "ZSC111: useless use of cat in pipeline; redirect input or "
                   "pass the file directly");
        for (int i = 0; i < n->u.pipe.n; i++) {
            const node *st = n->u.pipe.cmds[i];
            if (is_pipe_var_sink(st))
                report(st->lineno, LACKS_LINT,
                       "ZSC130: variable assignment or read in a pipeline "
                       "runs in a subshell and is lost in the parent");
            if (i + 1 < n->u.pipe.n) {
                const node *nx = n->u.pipe.cmds[i + 1];
                if (node_is_cmd(st, "ls") && node_is_cmd(nx, "grep"))
                    report(st->lineno, LACKS_LINT,
                           "ZSC131: avoid 'ls | grep'; use a glob or find "
                           "instead");
                if (node_is_cmd(nx, "wc") && nx->kind == N_SIMPLE &&
                    nx->u.simple.args && nx->u.simple.args->next &&
                    !nx->u.simple.args->next->next) {
                    char wbuf[16];
                    const char *wa =
                        word_text(nx->u.simple.args->next, wbuf, sizeof wbuf);
                    if (wa && streq(wa, "-l")) {
                        if (node_is_cmd(st, "grep"))
                            report(st->lineno, LACKS_LINT,
                                   "ZSC132: consider 'grep -c' instead of "
                                   "'grep | wc -l'");
                        else if (node_is_cmd(st, "ls"))
                            report(st->lineno, LACKS_LINT,
                                   "ZSC148: 'ls | wc -l' breaks on filenames "
                                   "with newlines; use a glob loop or find");
                    }
                }
            }
        }
        lint_pipe_tags(n);
        pipe_tagging saved = tagging;
        subshell_depth++;
        for (int i = 0; i < n->u.pipe.n; i++)
            walk(n->u.pipe.cmds[i]);
        subshell_depth--;
        tagging = saved;
        break;
    }
    case N_AND:
    case N_OR: {
        if (n->kind == N_OR && n->u.bin.left && n->u.bin.left->kind == N_AND) {
            const node *mid = n->u.bin.left->u.bin.right;
            if (!is_uncond_exit(mid) && !node_is_cmd(mid, "true") &&
                !node_is_cmd(mid, ":"))
                report(line, LACKS_LINT,
                       "ZSC128: A && B || C is not if-then-else; C also runs "
                       "if B fails");
        }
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
    case N_SUBSHELL: {
        pipe_tagging saved = tagging;
        subshell_depth++;
        walk(n->u.body);
        subshell_depth--;
        tagging = saved;
        break;
    }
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
        bool is_read = n->kind == N_WHILE && cond_uses_read(n->u.loop.cond);
        walk_loop_depth++;
        if (is_read)
            walk_read_depth++;
        walk(n->u.loop.body);
        if (is_read)
            walk_read_depth--;
        walk_loop_depth--;
        break;
    }
    case N_FOR: {
        if (n->u.for_.menu)
            report(line, LACKS_POSIX, "select");
        if (n->u.for_.has_in && n->u.for_.words && !n->u.for_.words->next &&
            is_single_quoted_exp(n->u.for_.words))
            report(line, LACKS_LINT,
                   "ZSC145: single quoted expansion in 'for ... in' only "
                   "iterates once");
        for (const word *fw = n->u.for_.words; fw; fw = fw->next) {
            if (cmdsub_calls(fw, "ls")) {
                report(line, LACKS_LINT,
                       "ZSC110: iterating over ls output breaks on "
                       "spaces/globs; use a glob instead");
                break;
            }
            if (cmdsub_calls(fw, "find")) {
                report(line, LACKS_LINT,
                       "ZSC138: iterating over find output breaks on "
                       "spaces/globs; use find -exec or while read");
                break;
            }
            if (cmdsub_calls(fw, "cat")) {
                report(line, LACKS_LINT,
                       "ZSC139: 'for x in $(cat ...)' splits on words, not "
                       "lines; use 'while IFS= read -r'");
                break;
            }
        }
        for (size_t fi = 0; fi < nfor_vars; fi++) {
            if (n->u.for_.var && streq(for_vars[fi], n->u.for_.var)) {
                report(line, LACKS_LINT,
                       "ZSC144: nested for loop reuses outer loop variable");
                break;
            }
        }
        walk_words(n->u.for_.words, line, true);
        bool pushed = false;
        if (n->u.for_.var && nfor_vars < ARRAY_LEN(for_vars)) {
            for_vars[nfor_vars++] = n->u.for_.var;
            pushed = true;
        }
        walk_loop_depth++;
        walk(n->u.for_.body);
        walk_loop_depth--;
        if (pushed)
            nfor_vars--;
        break;
    }
    case N_CASE: {
        walk_parts(n->u.case_.subject->parts, line, false);
        bool saw_catchall = false;
        for (const caseitem *ci = n->u.case_.items; ci; ci = ci->next) {
            if (saw_catchall)
                report(ci->body ? ci->body->lineno : line, LACKS_LINT,
                       "ZSC146: unreachable case branch after catch-all '*'");
            if (ci->fallthrough)
                report(line, LACKS_IBM, ";& in case");
            for (const word *pw = ci->patterns; pw; pw = pw->next) {
                if (pw->parts && !pw->parts->next && !pw->parts->quoted &&
                    pw->parts->kind == P_LIT && pw->parts->u.lit.len == 1 &&
                    pw->parts->u.lit.s[0] == '*')
                    saw_catchall = true;
            }
            walk_words(ci->patterns, line, true);
            walk(ci->body);
        }
        break;
    }
    case N_FUNC: {
        if (n->u.func.ksh)
            report(line, LACKS_POSIX, "function name { } definition");
        pipe_tagging saved = tagging;
        walk_func_depth++;
        walk(n->u.func.body);
        walk_func_depth--;
        tagging = saved;
        break;
    }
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

#ifndef ZASH_FUZZ
/* ---- files ----------------------------------------------------------- */

/**
 * @brief Check one script.
 * @param path The file, or "-" for standard input.
 * @return 0 if it uses nothing the targets lack, 1 if it does, 2 if it
 *         cannot be read or does not parse.
 */
[[nodiscard]] static int check_file(const char *path) {
    bool is_stdin = streq(path, "-");
    int fd = is_stdin ? 0 : open(path, O_RDONLY);
    if (fd < 0) {
        out_printf(&out2, "zashcheck: %s: %s\n", path, strerror(errno));
        out_flush(&out2);
        return 2;
    }
    const char *name = is_stdin ? "(standard input)" : path;
    arg0 = name;
    clear_findings();
    nfuncs = 0;
    subshell_depth = 0;
    walk_func_depth = 0;
    walk_loop_depth = 0;
    walk_read_depth = 0;
    status_checked = false;
    nfor_vars = 0;
    tagging = (pipe_tagging){};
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
    out_puts(o, "usage: zashcheck [-W] [-t posix|ibm|all|lint] [file...]\n");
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
        if (streq(argv[i], "--")) {
            i++;
            break;
        }
        if (streq(argv[i], "--help") || streq(argv[i], "-h")) {
            usage(&out1);
            out_puts(&out1,
                     "Report what in a shell script POSIX sh (posix) or the "
                     "z/OS /bin/sh (ibm)\nwould not run, and (-W / -t lint) "
                     "common shell bugs and z/OS pitfalls.\nExit status 0: "
                     "nothing found, 1: something found, 2: error.\n");
            flush_all();
            return 0;
        }
        if (streq(argv[i], "-W") || streq(argv[i], "--lint")) {
            add_lint = true;
            continue;
        }
        const char *t = nullptr;
        if (streq(argv[i], "-t") && i + 1 < argc)
            t = argv[++i];
        else if (STR_PREFIX(argv[i], "-t") && argv[i][2])
            t = argv[i] + 2;
        if (t && streq(t, "posix")) {
            targets = LACKS_POSIX;
        } else if (t && streq(t, "ibm")) {
            targets = LACKS_IBM;
        } else if (t && streq(t, "all")) {
            targets = LACKS_BOTH;
        } else if (t && streq(t, "lint")) {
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
#endif
