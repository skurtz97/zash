/*
 * expand.c: word expansion.
 *
 * A word's parts are expanded in one pass.  In field mode each output byte
 * is recorded as quoted or unquoted in a parallel mask, which is all that
 * field splitting and pathname expansion need to know; the text itself
 * never carries quoting marks, so it is safe in any character set.
 */
#include "expand.h"

#include <inttypes.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "exec.h"
#include "var.h"

enum xmode : unsigned char {
    X_FIELDS, /* command arguments: split and glob */
    X_SINGLE, /* one string, quotes removed */
    X_PATTERN /* one string, quoted characters backslash-escaped */
};

enum sepstate : unsigned char { SEP_NONE, SEP_SPACE, SEP_HARD };

struct expand {
    enum xmode mode;
    struct strbuf text;
    struct strbuf mask; /* X_FIELDS: 1 where the byte is unquoted */
    bool have;          /* a field is in progress (it may be empty) */
    bool glob;          /* ... and contains an unquoted * ? or [ */
    enum sepstate sep;  /* what ended the previous field */
    int arg_depth;      /* inside the word of an unquoted ${x-word} */
    char **argv;
    int argc;
    int cap;
};

static void expand_parts(struct expand *x, const struct wpart *p);

static const char empty_string[] = "";

static void field_add(struct expand *x, const char *s) {
    if (x->argc + 1 >= x->cap) {
        int cap = x->cap ? x->cap * 2 : 16;
        x->argv =
            arena_grow(&scratch, x->argv, (size_t)x->cap * sizeof *x->argv,
                       (size_t)cap * sizeof *x->argv);
        x->cap = cap;
    }
    x->argv[x->argc++] = (char *)s;
}

static void glob_add(void *ctx, const char *path) {
    field_add(ctx, arena_strndup(&scratch, path, strlen(path)));
}

static int cmp_str(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

static bool is_pattern_char(char c) {
    return c == '*' || c == '?' || c == '[' || c == ']' || c == '\\' ||
           c == '!' || c == '^' || c == '-';
}

/* Pathname-expand a finished field, or keep it if nothing matches. */
static void glob_field(struct expand *x, const char *s) {
    struct strbuf pat;
    sb_init(&pat, &scratch);
    for (size_t i = 0; i < x->text.len; i++) {
        if (!x->mask.s[i] && is_pattern_char(s[i]))
            sb_putc(&pat, '\\');
        sb_putc(&pat, s[i]);
    }
    int before = x->argc;
    glob_expand(sb_cstr(&pat), glob_add, x);
    if (x->argc == before)
        field_add(x, s);
    else
        qsort(x->argv + before, (size_t)(x->argc - before), sizeof *x->argv,
              cmp_str);
}

/*
 * Is the field really a pattern?  An unquoted "[" only starts a bracket
 * expression if an unquoted "]" follows, so the test command "[" and
 * words like "a[1" are spared a pointless directory scan.
 */
static bool worth_globbing(const struct expand *x) {
    const char *s = x->text.s;
    const char *m = x->mask.s;
    bool open = false;
    for (size_t i = 0; i < x->text.len; i++) {
        if (!m[i])
            continue;
        if (s[i] == '*' || s[i] == '?' || (open && s[i] == ']'))
            return true;
        open |= s[i] == '[';
    }
    return false;
}

static void field_end(struct expand *x) {
    const char *s = sb_cstr(&x->text);
    if (x->glob && !opt.noglob && worth_globbing(x))
        glob_field(x, s);
    else
        field_add(x, s);
    sb_init(&x->text, &scratch);
    sb_init(&x->mask, &scratch);
    x->have = false;
    x->glob = false;
}

static void put_field_bytes(struct expand *x, const char *s, size_t n,
                            bool unquoted) {
    sb_put(&x->text, s, n);
    sb_reserve(&x->mask, n);
    memset(x->mask.s + x->mask.len, unquoted, n);
    x->mask.len += n;
    x->have = true;
    x->sep = SEP_NONE;
    if (unquoted && !x->glob) {
        for (size_t i = 0; i < n; i++) {
            if (s[i] == '*' || s[i] == '?' || s[i] == '[') {
                x->glob = true;
                break;
            }
        }
    }
}

static void emit_quoted(struct expand *x, const char *s, size_t n) {
    switch (x->mode) {
    case X_FIELDS:
        put_field_bytes(x, s, n, false);
        break;
    case X_SINGLE:
        sb_put(&x->text, s, n);
        break;
    case X_PATTERN:
        for (size_t i = 0; i < n; i++) {
            if (is_pattern_char(s[i]))
                sb_putc(&x->text, '\\');
            sb_putc(&x->text, s[i]);
        }
        break;
    }
}

/*
 * Emit the unquoted result of an expansion: in field mode it is split at
 * IFS characters as it goes.
 */
static void emit_split(struct expand *x, const char *s, size_t n) {
    if (x->mode != X_FIELDS) {
        sb_put(&x->text, s, n);
        return;
    }
    size_t i = 0;
    while (i < n) {
        unsigned char cls = ifs_class[(unsigned char)s[i]];
        if (cls == IFS_NONE) {
            size_t j = i + 1;
            while (j < n && ifs_class[(unsigned char)s[j]] == IFS_NONE)
                j++;
            put_field_bytes(x, s + i, j - i, true);
            i = j;
            continue;
        }
        if (x->have) {
            field_end(x);
            x->sep = cls == IFS_SPACE ? SEP_SPACE : SEP_HARD;
        } else if (cls == IFS_HARD) {
            /* A second delimiter in a row makes an empty field, unless
             * the first was only white space. */
            if (x->sep != SEP_SPACE)
                field_add(x, empty_string);
            x->sep = SEP_HARD;
        }
        i++;
    }
}

/* Emit unquoted text that was written literally in the script. */
static void emit_lit(struct expand *x, const char *s, size_t n) {
    if (x->mode != X_FIELDS)
        sb_put(&x->text, s, n);
    else if (x->arg_depth)
        emit_split(x, s, n);
    else
        put_field_bytes(x, s, n, true);
}

static void emit(struct expand *x, const char *s, size_t n, bool quoted) {
    if (quoted)
        emit_quoted(x, s, n);
    else
        emit_split(x, s, n);
}

/* ---- tilde ----------------------------------------------------------- */

/*
 * Expand the tilde-prefix at s[0] == '~'.  Returns how many bytes of `s`
 * it replaced, or 0 if there is nothing to expand.  `last` says no more
 * parts follow, so a prefix may run to the end of `s`.
 */
static size_t expand_tilde(struct expand *x, const char *s, size_t n,
                           bool assign, bool last) {
    size_t e = 1;
    while (e < n && s[e] != '/' && !(assign && s[e] == ':'))
        e++;
    if (e == n && !last)
        return 0;
    const char *home;
    if (e == 1) {
        home = var_get("HOME");
    } else {
        const struct passwd *pw =
            getpwnam(arena_strndup(&scratch, s + 1, e - 1));
        home = pw ? pw->pw_dir : nullptr;
    }
    if (!home)
        return 0;
    emit_quoted(x, home, strlen(home));
    return e;
}

/* Unquoted literal in an assignment value: ~ after the = and each : */
static void emit_assign_lit(struct expand *x, const char *s, size_t n,
                            bool at_start, bool last) {
    size_t i = 0;
    bool may_start = at_start;
    while (i < n) {
        if (may_start && s[i] == '~') {
            size_t used = expand_tilde(x, s + i, n - i, true, last);
            if (used) {
                i += used;
                may_start = false;
                continue;
            }
        }
        size_t j = i;
        while (j < n && s[j] != ':')
            j++;
        if (j < n)
            j++; /* include the colon */
        sb_put(&x->text, s + i, j - i);
        may_start = j > i && s[j - 1] == ':';
        i = j;
    }
}

/* ---- parameters ------------------------------------------------------ */

static const char *join_params(char sep) {
    struct strbuf sb;
    sb_init(&sb, &scratch);
    for (int i = 0; i < shellparam.n; i++) {
        if (i && sep)
            sb_putc(&sb, sep);
        sb_puts(&sb, shellparam.p[i]);
    }
    return sb_cstr(&sb);
}

/* $@ and $* with no operator. */
static void expand_all_params(struct expand *x, char which, bool quoted) {
    int n = shellparam.n;
    char **p = shellparam.p;
    if (x->mode != X_FIELDS) {
        const char *s = join_params(which == '*' ? ifs_first : ' ');
        emit(x, s, strlen(s), quoted);
        return;
    }
    if (quoted && which == '*') {
        const char *s = join_params(ifs_first);
        emit_quoted(x, s, strlen(s));
        return;
    }
    for (int i = 0; i < n; i++) {
        if (quoted) { /* "$@": one field per parameter, even if empty */
            emit_quoted(x, p[i], strlen(p[i]));
            if (i < n - 1)
                field_end(x);
        } else {
            emit_split(x, p[i], strlen(p[i]));
            if (i < n - 1 && x->have) {
                field_end(x);
                x->sep = SEP_SPACE;
            }
        }
    }
}

static const char *special_value(char c, char *buf, size_t size) {
    switch (c) {
    case '?':
        return fmt_int(exitstatus, buf);
    case '$':
        snprintf(buf, size, "%ld", (long)shell_pid());
        return buf;
    case '#':
        return fmt_int(shellparam.n, buf);
    case '!':
        if (!last_bg_pid)
            return nullptr;
        snprintf(buf, size, "%ld", (long)last_bg_pid);
        return buf;
    case '-':
        return option_letters();
    default:
        return nullptr;
    }
}

static const char *param_value(const struct param *pm, char *buf, size_t size) {
    switch (pm->type) {
    case PT_VAR:
        return var_get_n(pm->name, pm->nlen);
    case PT_POS:
        if (pm->pos == 0)
            return arg0;
        return pm->pos <= shellparam.n ? shellparam.p[pm->pos - 1] : nullptr;
    case PT_SPECIAL:
        return special_value(pm->special, buf, size);
    }
    return nullptr;
}

/* Remove the prefix or suffix of `val` that matches `pat`. */
static const char *trim(const char *val, const char *pat, enum param_op op,
                        size_t *lenp) {
    size_t n = strlen(val);
    const char *end = val + n;
    *lenp = n;
    switch (op) {
    case PS_TRIML:
        for (size_t i = 0; i <= n; i++) {
            if (pat_match(pat, val, val + i)) {
                *lenp = n - i;
                return val + i;
            }
        }
        break;
    case PS_TRIMLL:
        for (size_t i = n + 1; i-- > 0;) {
            if (pat_match(pat, val, val + i)) {
                *lenp = n - i;
                return val + i;
            }
        }
        break;
    case PS_TRIMR:
        for (size_t i = n + 1; i-- > 0;) {
            if (pat_match(pat, val + i, end)) {
                *lenp = i;
                return val;
            }
        }
        break;
    case PS_TRIMRR:
        for (size_t i = 0; i <= n; i++) {
            if (pat_match(pat, val + i, end)) {
                *lenp = i;
                return val;
            }
        }
        break;
    default:
        break;
    }
    return val;
}

static void expand_arg(struct expand *x, const struct param *pm, bool quoted) {
    if (!quoted)
        x->arg_depth++;
    expand_parts(x, pm->arg);
    if (!quoted)
        x->arg_depth--;
}

static void expand_param(struct expand *x, const struct param *pm,
                         bool quoted) {
    char buf[32];
    const char *val;
    bool all =
        pm->type == PT_SPECIAL && (pm->special == '@' || pm->special == '*');

    if (all) {
        if (pm->op == PS_NORMAL) {
            expand_all_params(x, pm->special, quoted);
            return;
        }
        val = shellparam.n ? join_params(pm->special == '*' ? ifs_first : ' ')
                           : nullptr;
    } else {
        val = param_value(pm, buf, sizeof buf);
    }
    bool missing = !val || (pm->colon && !*val);

    switch (pm->op) {
    case PS_MINUS:
        if (missing) {
            expand_arg(x, pm, quoted);
            if (quoted)
                emit_quoted(x, "", 0); /* "${x-}" is still a field */
            return;
        }
        break;
    case PS_PLUS:
        if (!missing)
            expand_arg(x, pm, quoted);
        if (quoted)
            emit_quoted(x, "", 0);
        return;
    case PS_EQUAL:
        if (missing) {
            if (pm->type != PT_VAR)
                sh_error("%s: cannot assign in this way", pm->name);
            var_set_n(pm->name, pm->nlen, expand_string(pm->arg, 0), 0);
            val = var_get_n(pm->name, pm->nlen);
        }
        break;
    case PS_QUESTION:
        if (missing) {
            const char *msg = pm->arg ? expand_string(pm->arg, 0) : "";
            sh_error("%s: %s", pm->name, *msg ? msg : "parameter not set");
        }
        break;
    default:
        break;
    }

    if (all && !missing && pm->op != PS_LENGTH && pm->op < PS_TRIML) {
        /* "${@-word}" with parameters set is just "$@". */
        expand_all_params(x, pm->special, quoted);
        return;
    }

    if (!val) {
        if (opt.nounset && !all)
            sh_error("%s: parameter not set", pm->name);
        val = "";
        if (pm->op == PS_NORMAL || pm->op == PS_MINUS) {
            if (quoted)
                emit_quoted(x, val, 0);
            return;
        }
    }

    size_t len;
    switch (pm->op) {
    case PS_LENGTH:
        snprintf(buf, sizeof buf, "%zu", strlen(val));
        val = buf;
        len = strlen(buf);
        break;
    case PS_TRIML:
    case PS_TRIMLL:
    case PS_TRIMR:
    case PS_TRIMRR:
        val = trim(val, expand_pattern(pm->arg), pm->op, &len);
        break;
    default:
        len = strlen(val);
        break;
    }
    emit(x, val, len, quoted);
}

/* ---- parts ----------------------------------------------------------- */

static void expand_arith(struct expand *x, const struct wpart *p) {
    char buf[INT_BUFSZ];
    const char *s = fmt_int(arith_eval(expand_string(p->u.arith, 0)), buf);
    emit(x, s, (size_t)(buf + INT_BUFSZ - 1 - s), p->quoted);
}

static void expand_parts(struct expand *x, const struct wpart *p) {
    for (; p; p = p->next) {
        switch (p->kind) {
        case P_LIT:
            if (p->quoted)
                emit_quoted(x, p->u.lit.s, p->u.lit.len);
            else
                emit_lit(x, p->u.lit.s, p->u.lit.len);
            break;
        case P_PARAM:
            expand_param(x, p->u.param, p->quoted);
            break;
        case P_CMDSUB: {
            size_t len;
            const char *s = cmdsub_run(p->u.cmd, &len);
            emit(x, s, len, p->quoted);
            break;
        }
        case P_ARITH:
            expand_arith(x, p);
            break;
        }
    }
}

/* Expand a word, handling a leading tilde-prefix. */
static void expand_word(struct expand *x, const struct wpart *p) {
    if (p && p->kind == P_LIT && !p->quoted && p->u.lit.s[0] == '~') {
        size_t used =
            expand_tilde(x, p->u.lit.s, p->u.lit.len, false, !p->next);
        if (used) {
            emit_lit(x, p->u.lit.s + used, p->u.lit.len - used);
            p = p->next;
        }
    }
    expand_parts(x, p);
}

/* ---- entry points ---------------------------------------------------- */

char **expand_words(const struct word *list, int *argc) {
    struct expand x = {.mode = X_FIELDS};
    sb_init(&x.text, &scratch);
    sb_init(&x.mask, &scratch);
    for (const struct word *w = list; w; w = w->next) {
        if (w->plain) {
            field_add(&x, w->plain);
            continue;
        }
        expand_word(&x, w->parts);
        if (x.have)
            field_end(&x);
        x.sep = SEP_NONE;
    }
    field_add(&x, nullptr);
    *argc = x.argc - 1;
    return x.argv;
}

char *expand_string(const struct wpart *parts, unsigned flags) {
    struct expand x = {.mode = X_SINGLE};
    sb_init(&x.text, &scratch);
    if (flags & XS_TILDE)
        expand_word(&x, parts);
    else
        expand_parts(&x, parts);
    return sb_cstr(&x.text);
}

char *expand_pattern(const struct wpart *parts) {
    struct expand x = {.mode = X_PATTERN};
    sb_init(&x.text, &scratch);
    expand_parts(&x, parts);
    return sb_cstr(&x.text);
}

/* Expand an assignment word to "name=value". */
char *expand_assign(const struct word *w) {
    struct expand x = {.mode = X_SINGLE};
    sb_init(&x.text, &scratch);
    const struct wpart *p = w->parts;
    size_t skip = w->assign_len + 1;
    sb_put(&x.text, p->u.lit.s, skip);
    emit_assign_lit(&x, p->u.lit.s + skip, p->u.lit.len - skip, true, !p->next);
    for (p = p->next; p; p = p->next) {
        if (p->kind == P_LIT && !p->quoted) {
            emit_assign_lit(&x, p->u.lit.s, p->u.lit.len, false, !p->next);
        } else {
            struct wpart one = *p;
            one.next = nullptr;
            expand_parts(&x, &one);
        }
    }
    return sb_cstr(&x.text);
}
