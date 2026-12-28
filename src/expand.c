/**
 * @file expand.c
 * @brief Word expansion.
 *
 * A word's parts are expanded in one pass.  In field mode each output
 * byte is recorded as quoted or unquoted in a parallel mask, which is all
 * that field splitting and pathname expansion need to know. The text
 * itself never carries quoting marks, so it is safe in any character set.
 */
#include "expand.h"

#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "exec.h"
#include "mvsfmt.h"
#include "shell.h"
#include "sys.h"
#include "var.h"
#include "vector.h"

/**
 * @brief What an expansion is producing.
 */
typedef enum xmode : uint8_t {
    X_FIELDS,  /**< command arguments: split and glob */
    X_SINGLE,  /**< one string, quotes removed */
    X_PATTERN, /**< one string, quoted characters backslash-escaped */
} xmode;

/**
 * @brief What ended the previous field, which decides whether a following IFS
 * delimiter creates an empty field.
 */
typedef enum sepstate : uint8_t { SEP_NONE, SEP_SPACE, SEP_HARD } sepstate;

/**
 * @brief State of one expansion.
 */
typedef struct expansion {
    xmode mode;
    strbuf text;
    strbuf mask;   /**< X_FIELDS: 1 where the byte is unquoted */
    bool have;     /**< a field is in progress (it may be empty) */
    bool glob;     /**< ... and contains an unquoted * ? or [ */
    sepstate sep;  /**< what ended the previous field */
    int arg_depth; /**< inside the word of an unquoted ${x-word} */
    char **argv;
    int argc;
    int cap;
} expansion;

static void expand_parts(expansion *x, wpart *p);

static const char empty_string[] = "";

/** @brief Make room in the vector of fields. */
static NOINLINE void field_grow(expansion *x) {
    int cap = x->cap ? x->cap * 2 : 16;
    size_t size = (size_t)cap * sizeof *x->argv;
    x->argv = x->cap ? arena_grow(&scratch, x->argv,
                                  (size_t)x->cap * sizeof *x->argv, size)
                     : arena_alloc(&scratch, size);
    x->cap = cap;
}

/**
 * @brief Append a finished field to the argument vector.
 * @param x Expansion state.
 * @param s The field (scratch memory), or nullptr to terminate the vector.
 */
static inline void field_add(expansion *x, const char *s) {
    if (x->argc + 1 >= x->cap)
        field_grow(x);
    x->argv[x->argc++] = (char *)s;
}

/**
 * @brief glob_expand() callback: add one matching path as a field.
 */
static void glob_add(void *ctx, const char *path) {
    field_add(ctx, arena_strndup(&scratch, path, strlen(path)));
}

/* The characters special in a pattern, so that a quoted one must be
 * escaped: thirteen, padded to the 16 bytes simd_find_set16() compares.
 * is_pattern_char() and emit_quoted()'s scan both read this one table. */
static const unsigned char pattern_chars[16] = {
    '*', '?', '[', ']', '\\', '!', '^', '-',
    '+', '@', '(', ')', '|',  '*', '*', '*',
};

/**
 * @brief Is `c` special in a pattern, so that a quoted one must be escaped?
 */
static bool is_pattern_char(char c) {
    return c && memchr(pattern_chars, (unsigned char)c, sizeof pattern_chars);
}

/** @brief State for MVS dataset/member/DD globbing callbacks. */
typedef struct mvs_glob_ctx {
    expansion *x;
    const char *pat; /**< uppercased pattern for pat_match() */
    const char *dsn; /**< PDS name for member matches, or nullptr */
    bool dd;         /**< true for //DD:* matches */
    size_t count;    /**< matches emitted so far (capped at MVS_GLOB_MAX) */
} mvs_glob_ctx;

static constexpr size_t MVS_GLOB_MAX = 256;

/** @brief Catalog callback collecting MVS dataset matches up to MVS_GLOB_MAX.
 */
static void mvs_glob_cb(const char *name, [[maybe_unused]] char type,
                        void *arg) {
    mvs_glob_ctx *c = arg;
    if (c->count >= MVS_GLOB_MAX)
        return;
    size_t nlen = strlen(name);
    if (!pat_match(c->pat, name, name + nlen))
        return;
    char out[MVS_DSN_MAX + 16];
    int n = c->dd    ? snprintf(out, sizeof out, "//DD:%s", name)
            : c->dsn ? snprintf(out, sizeof out, "//'%s(%s)'", c->dsn, name)
                     : snprintf(out, sizeof out, "//'%s'", name);
    if (n > 0 && (size_t)n < sizeof out) {
        field_add(c->x, arena_strndup(&scratch, out, (size_t)n));
        c->count++;
    }
}

/** @brief Copy `src[0..len)` uppercased into `dst`, keeping `\` escapes. */
static void upper_pat(const char *src, size_t len, char *dst, size_t dstsz) {
    size_t k = 0;
    for (size_t i = 0; i < len && k + 1 < dstsz; i++) {
        if (src[i] == '\\' && i + 1 < len && k + 2 < dstsz) {
            dst[k++] = '\\';
            dst[k++] = (char)toupper((unsigned char)src[++i]);
        } else {
            dst[k++] = (char)toupper((unsigned char)src[i]);
        }
    }
    dst[k] = '\0';
}

/**
 * @brief Expand an MVS glob (`//'HLQ.*'`, `//'PDS(MEM*)'`, `//DD:SYS*`).
 * @return true if `s` was handled as an MVS glob (even if 0 matches).
 */
static bool mvs_glob(expansion *x, const char *s, const char *pat) {
    if (s[0] != '/' || s[1] != '/' || !mvs_is_path(s))
        return false;
    if (!sys_has_catalog() && !sys_is_mvs_path(s))
        return false;
    char up[128];
    if (s[2] != '\'') {
        /* //DD:<pattern> */
        if (strchr(s + 5, '('))
            return true;
        upper_pat(pat + 5, strlen(pat + 5), up, sizeof up);
        mvs_glob_ctx ctx = {.x = x, .pat = up, .dd = true};
        (void)sys_dd_names(mvs_glob_cb, &ctx);
        return true;
    }
    size_t plen = strlen(pat);
    if (plen < 4 || pat[plen - 1] != '\'')
        return true;
    const char *inner = pat + 3;
    size_t ilen = plen - 4;
    /* Find the '(' delimiter for PDS member globbing (may be \-escaped). */
    const char *lp = nullptr;
    size_t lp_skip = 1;
    for (size_t i = 0; i < ilen; i++) {
        if (inner[i] == '\\' && i + 1 < ilen) {
            if (inner[i + 1] == '(') {
                lp = inner + i;
                lp_skip = 2;
                break;
            }
            i++;
            continue;
        }
        if (inner[i] == '(' && (i == 0 || !is_extglob_op(inner[i - 1]))) {
            lp = inner + i;
            lp_skip = 1;
            break;
        }
    }
    if (lp) {
        size_t rp_skip = 0;
        if (ilen >= 2 && inner[ilen - 2] == '\\' && inner[ilen - 1] == ')')
            rp_skip = 2;
        else if (ilen >= 1 && inner[ilen - 1] == ')')
            rp_skip = 1;
        else
            return true;
        char dsn[MVS_DSN_MAX + 1];
        size_t dlen = 0;
        for (const char *p = inner; p < lp && dlen < MVS_DSN_MAX; p++) {
            if (*p == '\\' && p + 1 < lp)
                p++;
            dsn[dlen++] = (char)toupper((unsigned char)*p);
        }
        dsn[dlen] = '\0';
        if (!mvs_dsn_ok(dsn))
            return true;
        const char *mstart = lp + lp_skip;
        const char *mend = inner + ilen - rp_skip;
        if (mend < mstart)
            return true;
        upper_pat(mstart, (size_t)(mend - mstart), up, sizeof up);
        mvs_glob_ctx ctx = {.x = x, .pat = up, .dsn = dsn};
        (void)sys_pds_members(dsn, mvs_glob_cb, &ctx);
        return true;
    }
    /* Dataset glob: build a safe CSI filter prefix, then pat_match. */
    upper_pat(inner, ilen, up, sizeof up);
    char filter[MVS_DSN_MAX + 1];
    size_t flen = 0;
    for (size_t i = 0; up[i] && flen < MVS_DSN_MAX; i++) {
        if (up[i] == '\\' && up[i + 1]) {
            filter[flen++] = up[++i];
            continue;
        }
        if (strchr("*?[]()!+@", up[i]))
            break;
        filter[flen++] = up[i];
    }
    if (flen == 0)
        return true;
    if (filter[flen - 1] == '.') {
        if (flen + 2 > MVS_DSN_MAX)
            return true;
        filter[flen++] = '*';
        filter[flen++] = '*';
    } else if (flen + 1 <= MVS_DSN_MAX) {
        filter[flen++] = '*';
    }
    filter[flen] = '\0';
    if (!csi_filter_ok(filter))
        return true;
    mvs_glob_ctx ctx = {.x = x, .pat = up};
    bool trunc = false;
    (void)sys_catalog_list(filter, mvs_glob_cb, &ctx, &trunc);
    return true;
}

/**
 * @brief Pathname-expand a finished field, or keep it if nothing matches.
 *
 * Quoted bytes are backslash-escaped first so that only unquoted pattern
 * characters are active.  Matches are sorted.
 *
 * @param x Expansion state.
 * @param s The field's text.
 */
static void glob_field(expansion *x, const char *s) {
    strbuf pat;
    sb_init(&pat, &scratch);
    for (size_t i = 0; i < x->text.len; i++) {
        if (!x->mask.s[i] && is_pattern_char(s[i]))
            sb_putc(&pat, '\\');
        sb_putc(&pat, s[i]);
    }
    int before = x->argc;
    const char *pstr = sb_cstr(&pat);
    if (!SYS_MVS || !mvs_glob(x, s, pstr))
        glob_expand(pstr, glob_add, x);
    if (x->argc == before)
        field_add(x, s);
    else
        qsort(x->argv + before, (size_t)(x->argc - before), sizeof *x->argv,
              sh_cmp_str);
}

/**
 * @brief Is the field really a pattern?
 *
 * An unquoted `[` only starts a bracket expression if an unquoted `]`
 * follows, so the test command `[` and words like `a[1` are spared a
 * pointless directory scan.
 */
static bool worth_globbing(const expansion *x) {
    const char *s = x->text.s;
    const char *m = x->mask.s;
    size_t n = x->text.len;
    bool open = false;
    for (size_t i = 0; i < n; i++) {
        i += simd_find_any8(s + i, n - i, '*', '?', '[', ']', '+', '@', '!',
                            '!');
        if (i >= n)
            break;
        if (!m[i])
            continue;
        if (s[i] == '*' || s[i] == '?' || (open && s[i] == ']'))
            return true;
        if ((s[i] == '+' || s[i] == '@' || s[i] == '!') && i + 1 < n &&
            m[i + 1] && s[i + 1] == '(')
            return true;
        open |= s[i] == '[';
    }
    return false;
}

/**
 * @brief Finish the field in progress: glob it if it is a pattern, add it to
 * the result, and start a new one.
 */
static void field_end(expansion *x) {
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

/**
 * @brief Append bytes to the field in progress, recording whether they are
 * quoted.
 * @param x        Expansion state.
 * @param s        Bytes.
 * @param n        How many.
 * @param unquoted Whether they take part in splitting and globbing.
 */
static void put_field_bytes(expansion *x, const char *s, size_t n,
                            bool unquoted) {
    sb_put(&x->text, s, n);
    sb_reserve(&x->mask, n);
    if (n)
        simd_fill(x->mask.s + x->mask.len, unquoted, n);
    x->mask.len += n;
    x->have = true;
    x->sep = SEP_NONE;
    if (unquoted && !x->glob && simd_has_any4(s, n, '*', '?', '[', '('))
        x->glob = true;
}

/**
 * @brief Emit text that came from inside quotes: never split or globbed.
 *
 * In pattern mode its pattern characters are escaped so that they match
 * themselves.
 */
static void emit_quoted(expansion *x, const char *s, size_t n) {
    switch (x->mode) {
    case X_FIELDS:
        put_field_bytes(x, s, n, false);
        break;
    case X_SINGLE:
        sb_put(&x->text, s, n);
        break;
    case X_PATTERN:
        for (size_t i = 0; i < n;) {
            size_t span = simd_find_set16(s + i, n - i, pattern_chars);
            if (span > 0) {
                sb_put(&x->text, s + i, span);
                i += span;
            }
            if (i < n) {
                if (is_pattern_char(s[i]))
                    sb_putc(&x->text, '\\');
                sb_putc(&x->text, s[i++]);
            }
        }
        break;
    }
}

/**
 * @brief Emit the unquoted result of an expansion.
 *
 * In field mode it is split at IFS characters as it goes: white-space
 * delimiters merge, and other delimiters each end a field.
 */
static void emit_split(expansion *x, const char *s, size_t n) {
    if (x->mode != X_FIELDS) {
        sb_put(&x->text, s, n);
        return;
    }
    size_t i = 0;
    while (i < n) {
        unsigned char cls = ifs_class[(unsigned char)s[i]];
        if (cls == IFS_NONE) {
            size_t j;
            if (ifs_default) {
                j = i + 1 +
                    simd_find_any4(s + i + 1, n - (i + 1), ' ', '\t', '\n',
                                   '\n');
            } else {
                j = i + 1;
                while (j < n && ifs_class[(unsigned char)s[j]] == IFS_NONE)
                    j++;
            }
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

/**
 * @brief Emit unquoted text that was written literally in the script.
 *
 * Literal text is not field-split, except inside the word of an unquoted
 * `${x-word}`.
 */
static void emit_lit(expansion *x, const char *s, size_t n) {
    if (x->mode != X_FIELDS)
        sb_put(&x->text, s, n);
    else if (x->arg_depth)
        emit_split(x, s, n);
    else
        put_field_bytes(x, s, n, true);
}

/**
 * @brief Emit text as quoted or unquoted.
 */
static void emit(expansion *x, const char *s, size_t n, bool quoted) {
    if (quoted)
        emit_quoted(x, s, n);
    else
        emit_split(x, s, n);
}

/* ---- tilde ----------------------------------------------------------- */

/**
 * @brief Expand a tilde-prefix.
 *
 * @param x      Expansion state.
 * @param s      Text starting with `~`.
 * @param n      Length of `s`.
 * @param assign In an assignment, where `:` also ends the prefix.
 * @param last   No more parts follow, so the prefix may run to the end.
 * @return How many bytes of `s` were replaced, or 0 if there is nothing to
 *         expand (unknown user, or the prefix is cut short by a quote).
 */
static size_t expand_tilde(expansion *x, const char *s, size_t n, bool assign,
                           bool last) {
    size_t e = 1;
    while (e < n && s[e] != '/' && !(assign && s[e] == ':'))
        e++;
    if (e == n && !last)
        return 0;
    const char *home;
    if (e == 1) {
        home = var_get("HOME");
    } else if (e == 2 && s[1] == '+') {
        home = var_get("PWD");
    } else if (e == 2 && s[1] == '-') {
        home = var_get("OLDPWD");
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

/**
 * @brief Emit an unquoted literal of an assignment value, expanding `~` after
 * the `=` and after each `:` (as in `PATH=~/bin:~/sbin`).
 * @param x        Expansion state.
 * @param s        The literal.
 * @param n        Its length.
 * @param at_start It directly follows the `=`.
 * @param last     It is the last part of the word.
 */
static void emit_assign_lit(expansion *x, const char *s, size_t n,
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

static const char *trim(const char *val, const char *pat, param_op op,
                        size_t *lenp);

/**
 * @brief Join the positional parameters into one string.
 * @param sep Separator, or NUL for none.
 * @return The joined string, in scratch memory.
 */
static const char *join_params(char sep) {
    strbuf sb;
    sb_init(&sb, &scratch);
    for (int i = 0; i < shellparam.n; i++) {
        if (i && sep)
            sb_putc(&sb, sep);
        sb_puts(&sb, shellparam.p[i]);
    }
    return sb_cstr(&sb);
}

/**
 * @brief Join the positional parameters after trimming each one.
 * @param sep Separator, or NUL for none.
 * @param pat Pattern for trim().
 * @param op  Which trim.
 * @return The joined string, in scratch memory.
 */
static const char *join_params_trimmed(char sep, const char *pat, param_op op) {
    strbuf sb;
    sb_init(&sb, &scratch);
    for (int i = 0; i < shellparam.n; i++) {
        if (i && sep)
            sb_putc(&sb, sep);
        size_t len;
        const char *s = trim(shellparam.p[i], pat, op, &len);
        sb_put(&sb, s, len);
    }
    return sb_cstr(&sb);
}

/**
 * @brief Expand `$@` or `$*` with no operator.
 *
 * `"$@"` gives one field per parameter, even an empty one. `"$*"` gives
 * one field joined with the first character of IFS. Unquoted, both are
 * split.
 * @param x      Expansion state.
 * @param which  `@` or `*`.
 * @param quoted Whether the expansion is inside double quotes.
 * @param pat    Pattern for `${@#pat}`, or nullptr for plain `$@`.
 * @param op     Which trim, when `pat` is not nullptr.
 */
static void expand_all_params(expansion *x, char which, bool quoted,
                              const char *pat, param_op op) {
    int n = shellparam.n;
    char **p = shellparam.p;
    if (x->mode != X_FIELDS) {
        const char *s =
            pat ? join_params_trimmed(which == '*' ? ifs_first : ' ', pat, op)
                : join_params(which == '*' ? ifs_first : ' ');
        emit(x, s, strlen(s), quoted);
        return;
    }
    if (quoted && which == '*') {
        const char *s = pat ? join_params_trimmed(ifs_first, pat, op)
                            : join_params(ifs_first);
        emit_quoted(x, s, strlen(s));
        return;
    }
    for (int i = 0; i < n; i++) {
        const char *s = p[i];
        size_t len = strlen(s);
        if (pat)
            s = trim(s, pat, op, &len);
        if (quoted) { /* "$@": one field per parameter, even if empty */
            emit_quoted(x, s, len);
            if (i < n - 1)
                field_end(x);
        } else {
            /* Each parameter is split on its own (POSIX 2.6.5), so the
             * next one starts afresh: a leading `+` in "+d" with IFS=+
             * still makes an empty field. */
            emit_split(x, s, len);
            if (i < n - 1) {
                if (x->have)
                    field_end(x);
                x->sep = SEP_NONE;
            }
        }
    }
}

/**
 * @brief Value of a special parameter (`$?`, `$$`, `$#`, `$!`, `$-`).
 * @param c   The parameter character.
 * @param buf Work space for numbers, INT_BUFSZ bytes.
 * @return The value, or nullptr if it is unset (`$!` before any `&`).
 */
static const char *special_value(char c, char *buf) {
    switch (c) {
    case '?':
        return fmt_int(exitstatus, buf);
    case '$':
        return fmt_int(shell_pid(), buf);
    case '#':
        return fmt_int(shellparam.n, buf);
    case '!':
        if (!last_bg_pid)
            return nullptr;
        return fmt_int(last_bg_pid, buf);
    case '-':
        return option_letters();
    default:
        return nullptr;
    }
}

/**
 * @brief Current value of a parameter of any kind.
 * @param pm  The parameter.
 * @param buf As for special_value(); not used, and may be nullptr, for a
 *            variable or a positional parameter.
 * @return The value, or nullptr if the parameter is unset.
 */
static const char *param_value(param *pm, char *buf) {
    switch (pm->type) {
    case PT_VAR:
        if (!pm->var)
            pm->var = var_find(pm->name, pm->nlen, false);
        return pm->var ? var_value_of(pm->var) : nullptr;
    case PT_POS:
        if (pm->pos == 0)
            return arg0;
        if (pm->pos < 1 || pm->pos > shellparam.n)
            return nullptr;
        return shellparam.p[pm->pos - 1];
    case PT_SPECIAL:
        return special_value(pm->special, buf);
    }
    return nullptr;
}

/**
 * @brief Remove the prefix or suffix of a value that matches a pattern
 * (`${x#p}`, `${x##p}`, `${x%p}`, `${x%%p}`).
 * @param val  The value.
 * @param pat  The pattern.
 * @param op   Which of the four operators.
 * @param lenp Receives the length of the result.
 * @return Start of the result within `val`.
 */
/**
 * @brief Where a literal first occurs in a string.
 * @return Its offset, or `n + 1` if it does not occur.
 */
static size_t find_first(const char *s, size_t n, const char *lit, size_t ll) {
    if (!ll)
        return 0;
    const char *q = simd_memmem(s, n, lit, ll);
    return q ? (size_t)(q - s) : n + 1;
}

/**
 * @brief Where a literal last occurs in a string.
 * @return Its offset, or `n + 1` if it does not occur.
 */
static size_t find_last(const char *s, size_t n, const char *lit, size_t ll) {
    if (!ll)
        return n;
    if (ll > n)
        return n + 1;
    for (size_t i = n - ll + 1; i-- > 0;) {
        if (s[i] == lit[0] && simd_memeq(s + i, lit, ll))
            return i;
    }
    return n + 1;
}

/**
 * @brief trim() for a pattern that is `*` and a literal, or a literal and `*`.
 *
 * Those are most trims in practice (`${f##*.}`, `${f%.*}`, `${v%%:*}`).
 * Each comes down to finding the literal once, where trim() matches the
 * whole pattern at every place the string could be cut, which costs the
 * square of the length.  A literal here has no character that is special
 * in a pattern; a pattern with one (a quoted character included, which
 * the pattern carries as `\c`) is left to trim().
 *
 * @param val  The value.
 * @param n    Its length.
 * @param pat  The pattern.
 * @param op   Which trim.
 * @param lenp Receives the length of the result.
 * @param done Set to whether this applied.
 * @return The start of the result.
 */
static const char *trim_literal(const char *val, size_t n, const char *pat,
                                param_op op, size_t *lenp, bool *done) {
    size_t pl = strlen(pat);
    *done = false;
    if (!pl)
        return val;
    bool star_first = pat[0] == '*';
    if (!star_first && pat[pl - 1] != '*')
        return val;
    const char *lit = star_first ? pat + 1 : pat;
    size_t ll = pl - 1;
    if (simd_find_any8(lit, ll, '*', '?', '[', '\\', '(', '(', '(', '(') < ll)
        return val;
    *done = true;
    *lenp = n;
    bool front = op == PS_TRIML || op == PS_TRIMLL;
    bool longest = op == PS_TRIMLL || op == PS_TRIMRR;
    if (star_first == front) {
        /* `#*lit` and `##*lit` cut after an occurrence of the literal,
         * `%lit*` and `%%lit*` before one: the shortest cut is at the
         * occurrence nearest that end, the longest at the farthest. */
        size_t at = front == longest ? find_last(val, n, lit, ll)
                                     : find_first(val, n, lit, ll);
        if (at > n)
            return val;
        if (front) {
            *lenp = n - (at + ll);
            return val + at + ll;
        }
        *lenp = at;
        return val;
    }
    /* `#lit*` and `%*lit`: the literal must be at that end.  The shortest
     * cut is the literal, the longest everything. */
    if (ll > n || !simd_memeq(front ? val : val + n - ll, lit, ll))
        return val;
    size_t cut = longest ? n : ll;
    *lenp = n - cut;
    return front ? val + cut : val;
}

static const char *trim(const char *val, const char *pat, param_op op,
                        size_t *lenp) {
    size_t n = strlen(val);
    const char *end = val + n;
    bool done;
    const char *fast = trim_literal(val, n, pat, op, lenp, &done);
    if (done)
        return fast;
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

static void expand_word(expansion *x, wpart *p);

/**
 * @brief A parameter's value, safe to keep while `word` is expanded.
 *
 * The word can assign to the parameter, `${x%$((x=5))}`, and that frees or
 * overwrites the text `val` points to.  Literal text cannot.
 */
static const char *keep_value(const char *val, const wpart *word) {
    if (!word || (word->kind == P_LIT && !word->next))
        return val;
    return arena_strndup(&scratch, val, strlen(val));
}

/**
 * @brief Expand the word of `${x-word}` and friends.
 *
 * When the expansion is unquoted, literal text in the word is subject to
 * field splitting, which `arg_depth` tells emit_lit().
 */
static void expand_arg(expansion *x, const param *pm, bool quoted) {
    if (!quoted)
        x->arg_depth++;
    expand_word(x, pm->arg); /* POSIX: `${v-~}` expands the tilde */
    if (!quoted)
        x->arg_depth--;
}

/* The rarer parameter expansions, out of line at the end of the file. */
static void expand_indirect(expansion *x, param *pm, bool quoted);
static void expand_param_more(expansion *x, param *pm, bool quoted);

/**
 * @brief Expand one parameter expansion, with its operator.
 * @param x      Expansion state.
 * @param pm     The parameter.
 * @param quoted Whether it is inside double quotes.
 */
static void expand_param(expansion *x, param *pm, bool quoted) {
    char buf[INT_BUFSZ];
    const char *val;
    bool all =
        pm->type == PT_SPECIAL && (pm->special == '@' || pm->special == '*');

    if (all) {
        if (pm->op == PS_NORMAL) {
            expand_all_params(x, pm->special, quoted, nullptr, PS_NORMAL);
            return;
        }
        val = shellparam.n ? join_params(pm->special == '*' ? ifs_first : ' ')
                           : nullptr;
    } else {
        val = param_value(pm, buf);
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
            var_set_n(pm->name, pm->nlen, expand_string(pm->arg, XS_TILDE), 0);
            val = var_get_n(pm->name, pm->nlen);
        }
        break;
    case PS_QUESTION:
        if (missing) {
            const char *msg = pm->arg ? expand_string(pm->arg, XS_TILDE) : "";
            sh_error("%s: %s", pm->name,
                     *msg        ? msg
                     : pm->colon ? "parameter null or not set"
                                 : "parameter not set");
        }
        break;
    default:
        break;
    }

    if (all && !missing && pm->op != PS_LENGTH && pm->op < PS_TRIML) {
        /* "${@-word}" with parameters set is just "$@". */
        expand_all_params(x, pm->special, quoted, nullptr, PS_NORMAL);
        return;
    }

    if (all && pm->op == PS_LENGTH) {
        /* "${#@}" and "${#*}" count the parameters, as ksh has it. */
        const char *n = fmt_int(shellparam.n, buf);
        emit(x, n, strlen(n), quoted);
        return;
    }

    if (all && pm->op >= PS_TRIML) {
        /* "${@#pat}" trims each parameter; "$@" / "$*" rules follow. */
        expand_all_params(x, pm->special, quoted, expand_pattern(pm->arg),
                          pm->op);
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
        val = fmt_int((intmax_t)strlen(val), buf);
        len = strlen(val);
        break;
    case PS_TRIML:
    case PS_TRIMLL:
    case PS_TRIMR:
    case PS_TRIMRR:
        val = keep_value(val, pm->arg);
        val = trim(val, expand_pattern(pm->arg), pm->op, &len);
        break;
    default:
        len = strlen(val);
        break;
    }
    emit(x, val, len, quoted);
}

/* ---- parts ----------------------------------------------------------- */

/**
 * @brief The value of `$((...))` or `((...))`: expand the text, evaluate it.
 */
UNITY_STATIC intmax_t expand_arith_value(wpart *p) {
    wpart *t = p->u.arith;
    /* Text with nothing to expand in it is evaluated where it is. */
    if (t && t->kind == P_LIT && !t->next)
        return arith_eval_kept(t->u.lit.s, &p->u.arith_key);
    return arith_eval(expand_string(t, 0));
}

/**
 * @brief Expand `$((...))`: emit the number.
 */
static void expand_arith(expansion *x, wpart *p) {
    char buf[INT_BUFSZ];
    const char *s = fmt_int(expand_arith_value(p), buf);
    emit(x, s, (size_t)(buf + INT_BUFSZ - 1 - s), p->quoted);
}

/** @brief Expand one part of a word into the current field or string. */
static void expand_part(expansion *x, wpart *p) {
    switch (p->kind) {
    case P_LIT:
        if (p->quoted)
            emit_quoted(x, p->u.lit.s, p->u.lit.len);
        else
            emit_lit(x, p->u.lit.s, p->u.lit.len);
        break;
    case P_PARAM:
        /* The rarer operators are dispatched here, not in
         * expand_param(), which stays small enough to be inlined. */
        if (__builtin_expect(p->u.param->rare, 0)) {
            if (p->u.param->indirect)
                expand_indirect(x, p->u.param, p->quoted);
            else
                expand_param_more(x, p->u.param, p->quoted);
        } else {
            expand_param(x, p->u.param, p->quoted);
        }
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

/**
 * @brief Expand a list of word parts into the current field or string.
 */
static void expand_parts(expansion *x, wpart *p) {
    for (; p; p = p->next)
        expand_part(x, p);
}

/**
 * @brief Expand a word, handling a leading tilde-prefix.
 */
static void expand_word(expansion *x, wpart *p) {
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

/**
 * @brief Is this word, as written, the name of a declaration utility?
 *
 * POSIX expands an argument of `export`, `readonly` (and here `local` and
 * `typeset`) that looks like an assignment as an assignment: no field
 * splitting or pathname expansion, and a tilde after `=` or `:`.  It is
 * decided by the word as written, as the parser saw it, not by what it
 * expands to.
 */
static bool is_decl_name(const word *w) {
    static const char *const names[] = {
        "export",
        "readonly",
        "local",
        "typeset",
    };
    if (!w->plain)
        return false;
    for (size_t i = 0; i < ARRAY_LEN(names); i++) {
        if (streq(w->plain, names[i]))
            return true;
    }
    return false;
}

/**
 * @brief The field a word makes when it is nothing but `$x`, `"$x"`, `$1` or
 *        `"$1"`, copied straight from the value.
 *
 * Unquoted, only a value of up to 32 bytes that neither splits nor could be
 * a pattern, as numbers and most names are.
 *
 * @return The field, or nullptr: the word takes the ordinary way.
 */
static char *simple_field(const wpart *p) {
    if (!p || p->kind != P_PARAM || p->next)
        return nullptr;
    param *pm = p->u.param;
    if (pm->op != PS_NORMAL || pm->rare || pm->type == PT_SPECIAL)
        return nullptr;
    const char *val = param_value(pm, nullptr);
    if (!val)
        return nullptr;
    if (p->quoted)
        return arena_strndup(&scratch, val, strlen(val));
    size_t n = 0;
    while (n < 32 && plain_byte[(unsigned char)val[n]])
        n++;
    return n && !val[n] ? arena_strndup(&scratch, val, n) : nullptr;
}

/** @brief Is this a declaration utility's command, or `command export ...`? */
static NOINLINE bool is_declaration(const word *name) {
    while (name && name->plain && streq(name->plain, "command"))
        name = name->next;
    return name && is_decl_name(name);
}

/**
 * @brief Expand command words into an argument vector.
 *
 * This is the full treatment: parameter, command and arithmetic
 * expansion, field splitting, pathname expansion and quote removal.  A
 * word marked `plain` by the parser needs none of it and is used as is.
 *
 * @param list    The words.
 * @param argc    Receives the number of fields.
 * @param command The words of a simple command, whose name may be a
 *                declaration utility (is_decl_name()); not a `for` list.
 * @return A nullptr-terminated vector in scratch memory.
 */
UNITY_STATIC char **expand_words(const word *list, int *argc, bool command) {
    if (!list) { /* a command that only assigns or redirects */
        static char *none[1];
        *argc = 0;
        return none;
    }
    expansion x = {.mode = X_FIELDS};
    sb_init(&x.text, &scratch);
    sb_init(&x.mask, &scratch);
    for (const word *w = list; w; w = w->next) {
        if (w->assign_len && command && is_declaration(list)) {
            field_add(&x, expand_assign(w));
            continue;
        }
        if (w->plain) {
            field_add(&x, w->plain);
            continue;
        }
        char *field = simple_field(w->parts);
        if (field) {
            field_add(&x, field);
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

/**
 * @brief Expand word parts to a single string: no splitting, no globbing.
 * @param parts The parts.
 * @param flags XS_TILDE to expand a leading `~`.
 * @return The string, in scratch memory.
 */
UNITY_STATIC char *expand_string(wpart *parts, unsigned flags) {
    expansion x = {.mode = X_SINGLE};
    sb_init(&x.text, &scratch);
    if (flags & XS_TILDE)
        expand_word(&x, parts);
    else
        expand_parts(&x, parts);
    return sb_cstr(&x.text);
}

/**
 * @brief Expand word parts to a pattern for pat_match(): characters that were
 * quoted are backslash-escaped so that they match literally.
 */
UNITY_STATIC char *expand_pattern(wpart *parts) {
    expansion x = {.mode = X_PATTERN};
    sb_init(&x.text, &scratch);
    /* `${v#~}` and `case $d in ~/x)`: a tilde-prefix is expanded, and
     * matches literally. */
    expand_word(&x, parts);
    return sb_cstr(&x.text);
}

/**
 * @brief Expand an assignment word, to its value or to `name=value`.
 */
static char *assign_expand(const word *w, bool with_name) {
    expansion x = {.mode = X_SINGLE};
    sb_init(&x.text, &scratch);
    wpart *p = w->parts;
    size_t skip = w->assign_len + 1;
    if (with_name)
        sb_put(&x.text, p->u.lit.s, skip);
    emit_assign_lit(&x, p->u.lit.s + skip, p->u.lit.len - skip, true, !p->next);
    for (p = p->next; p; p = p->next) {
        if (p->kind == P_LIT && !p->quoted) {
            emit_assign_lit(&x, p->u.lit.s, p->u.lit.len, false, !p->next);
        } else {
            expand_part(&x, p);
        }
    }
    return sb_cstr(&x.text);
}

/**
 * @brief Expand an assignment word to `name=value`.
 */
UNITY_STATIC char *expand_assign(const word *w) {
    return assign_expand(w, true);
}

/**
 * @brief Expand the value alone of an assignment word.
 */
UNITY_STATIC char *expand_assign_value(const word *w) {
    return assign_expand(w, false);
}

/* ---- the rarer parameter expansions ---------------------------------- */

/**
 * @brief An operator applied to each value it reaches: a trim or a
 *        replacement.
 */
typedef struct xform {
    param_op op;
    const char *pat;
    const char *rep; /**< the replacement; "" deletes the match */
} xform;

/**
 * @brief Length of the longest match of a pattern that starts at `val + i`.
 * @param empty_ok Whether an empty match counts.
 * @return The length, or SIZE_MAX if nothing there matches.
 */
static size_t longest_at(const char *pat, const char *val, size_t i, size_t n,
                         bool empty_ok) {
    size_t lo = i + (empty_ok ? 0 : 1);
    for (size_t j = n + 1; j-- > lo;) {
        if (pat_match(pat, val + i, val + j))
            return j - i;
    }
    return SIZE_MAX;
}

/**
 * @brief `${x/p/r}`, `${x//p/r}`, `${x/#p/r}` and `${x/%p/r}`.
 *
 * As in bash and ksh93 the longest match is replaced, leftmost first, and
 * `//` goes on after each match. A pattern without wildcards is searched
 * for as a string.
 * @param lenp Receives the length of the result.
 * @return The result: `val` itself when nothing matched, else in scratch
 *         memory.
 */
static const char *replace(const char *val, const xform *t, size_t *lenp) {
    const char *pat = t->pat;
    size_t n = strlen(val);
    size_t pl = strlen(pat);
    *lenp = n;
    if (!pl && (t->op == PS_REPL || t->op == PS_REPLALL))
        return val;
    bool lit =
        simd_find_any8(pat, pl, '*', '?', '[', '\\', '(', '(', '(', '(') == pl;
    strbuf sb;
    sb_init(&sb, &scratch);
    if (t->op == PS_REPLL) {
        size_t m = lit ? (pl <= n && simd_memeq(val, pat, pl) ? pl : SIZE_MAX)
                       : longest_at(pat, val, 0, n, true);
        if (m == SIZE_MAX)
            return val;
        sb_puts(&sb, t->rep);
        sb_put(&sb, val + m, n - m);
    } else if (t->op == PS_REPLR) {
        size_t at = SIZE_MAX;
        if (lit) {
            if (pl <= n && simd_memeq(val + n - pl, pat, pl))
                at = n - pl;
        } else {
            for (size_t i = 0; i <= n && at == SIZE_MAX; i++) {
                if (pat_match(pat, val + i, val + n))
                    at = i;
            }
        }
        if (at == SIZE_MAX)
            return val;
        sb_put(&sb, val, at);
        sb_puts(&sb, t->rep);
    } else {
        if (n == 0) {
            if (!lit && pat_match(pat, val, val)) {
                *lenp = strlen(t->rep);
                return t->rep;
            }
            return val;
        }
        /* A pattern that starts with an ordinary character can only match
         * where that character is. */
        bool lead = pat[0] && !strchr("*?[\\@!+", pat[0]);
        size_t done = 0;
        size_t i = 0;
        while (i < n) {
            size_t m;
            if (lit) {
                size_t at = find_first(val + i, n - i, pat, pl);
                if (at > n - i)
                    break;
                i += at;
                m = pl;
            } else {
                if (lead) {
                    const char *q = simd_memchr(val + i, pat[0], n - i);
                    if (!q)
                        break;
                    i = (size_t)(q - val);
                }
                m = longest_at(pat, val, i, n, false);
                if (m == SIZE_MAX) {
                    i++;
                    continue;
                }
            }
            sb_put(&sb, val + done, i - done);
            sb_puts(&sb, t->rep);
            i += m;
            done = i;
            if (t->op != PS_REPLALL)
                break;
        }
        if (!done)
            return val;
        sb_put(&sb, val + done, n - done);
    }
    *lenp = sb.len;
    return sb_cstr(&sb);
}

/**
 * @brief Where `${x:off:len}` starts and how much it takes, from `n` items
 *        (bytes of a value, or `$0` and the positional parameters).
 *
 * A negative offset counts from the end; one outside the value gives
 * nothing. A negative length is where to stop, counted from the end.
 */
/** @brief Compute `${x:off:len}` slice `[from, from + count)` within `n`. */
static void substr_range(size_t n, intmax_t off, bool has_len, intmax_t l,
                         bool allow_neg_len, const char *name, size_t *from,
                         size_t *count) {
    intmax_t len = (intmax_t)n;
    if (off < 0)
        off += len;
    *from = 0;
    *count = 0;
    if (off < 0 || off > len)
        return;
    intmax_t end = len;
    if (has_len) {
        if (l < 0) {
            if (!allow_neg_len)
                sh_error("%s: substring expression < 0", name);
            end = len + l;
            if (end < off)
                sh_error("%s: substring expression < 0", name);
        } else if (l < len - off) {
            end = off + l;
        }
    }
    *from = (size_t)off;
    *count = (size_t)(end - off);
}

static void substr_bounds(const param *pm, size_t n, bool allow_neg_len,
                          size_t *from, size_t *count) {
    intmax_t off = arith_eval(expand_string(pm->arg, 0));
    intmax_t l = pm->arg2 ? arith_eval(expand_string(pm->arg2, 0)) : 0;
    substr_range(n, off, pm->arg2 != nullptr, l, allow_neg_len, pm->name, from,
                 count);
}

/** @brief The operator of a trim or replacement, with its words expanded. */
static xform xform_of(const param *pm) {
    xform t = {pm->op, expand_pattern(pm->arg), ""};
    if (pm->op >= PS_REPL && pm->arg2)
        t.rep = expand_string(pm->arg2, XS_TILDE);
    return t;
}

/**
 * @brief Join a list of values into one string.
 * @param p   The values.
 * @param n   How many.
 * @param sep Separator, or NUL for none.
 * @param t   Operator for each value, or nullptr.
 * @return The joined string, in scratch memory.
 */
static const char *join_list(char **p, int n, char sep, const xform *t) {
    strbuf sb;
    sb_init(&sb, &scratch);
    for (int i = 0; i < n; i++) {
        if (i && sep)
            sb_putc(&sb, sep);
        size_t len = strlen(p[i]);
        const char *s = t ? replace(p[i], t, &len) : p[i];
        sb_put(&sb, s, len);
    }
    return sb_cstr(&sb);
}

/**
 * @brief `$@` or `$*` over a list of values, each through an operator:
 *        expand_all_params() for `${@:o:n}` and `${@/p/r}`, kept apart
 *        so that the common `$@` is compiled as it was.
 */
static void expand_list(expansion *x, char which, bool quoted, char **p, int n,
                        const xform *t) {
    if (x->mode != X_FIELDS || (quoted && which == '*')) {
        const char *s = join_list(p, n, which == '*' ? ifs_first : ' ', t);
        if (x->mode != X_FIELDS)
            emit(x, s, strlen(s), quoted);
        else
            emit_quoted(x, s, strlen(s));
        return;
    }
    for (int i = 0; i < n; i++) {
        size_t len = strlen(p[i]);
        const char *s = t ? replace(p[i], t, &len) : p[i];
        if (quoted) {
            emit_quoted(x, s, len);
            if (i < n - 1)
                field_end(x);
        } else {
            emit_split(x, s, len);
            if (i < n - 1) {
                if (x->have)
                    field_end(x);
                x->sep = SEP_NONE;
            }
        }
    }
}

/**
 * @brief `${!x}`: expand the parameter that the value of `x` names, with
 *        the operator of `${!x...}`.
 *
 * The name may be a variable, a positional parameter or a special one;
 * a temporary record for it is expanded like any other, so `${!x:-w}`,
 * `${!x=w}` and `${!x:1:2}` need nothing of their own. It goes through
 * expand_parts(), already recursive, so that expand_param() is not and
 * stays inlined there.
 */
static NOINLINE void expand_indirect(expansion *x, param *pm, bool quoted) {
    char buf[INT_BUFSZ];
    param to = *pm;
    to.indirect = false;
    to.var = nullptr;
    to.rare = to.op >= PS_SUBSTR;
    const char *ref = param_value(pm, buf);
    if (!ref) {
        if (opt.nounset)
            sh_error("%s: parameter not set", pm->name);
        ref = "";
    }
    size_t n = strlen(ref);
    to.name = arena_strndup(&scratch, ref, n);
    to.nlen = n;
    if (is_name(ref)) {
        to.type = PT_VAR;
    } else if (n && strspn(ref, "0123456789") == n) {
        errno = 0;
        long v = strtol(ref, nullptr, 10);
        to.type = PT_POS;
        to.pos = errno == 0 && v <= INT_MAX ? (int)v : INT_MAX;
    } else if (n == 1 && strchr("@*#?-$!", ref[0])) {
        to.type = PT_SPECIAL;
        to.special = ref[0];
    } else if (!n) {
        /* x unset or empty names nothing: a parameter that is never set,
         * so that ${!x:-w} still gives w. */
        to.name = pm->name;
        to.nlen = pm->nlen;
        to.type = PT_POS;
        to.pos = INT_MAX;
    } else {
        sh_error("%s: bad substitution", ref);
    }
    wpart one = {.kind = P_PARAM, .quoted = quoted, .u.param = &to};
    expand_parts(x, &one);
}

/**
 * @brief `${x:off:len}` and the `${x/p/r}` forms, kept out of line so that
 *        the common expansions pay nothing for them.
 */
static NOINLINE void expand_param_more(expansion *x, param *pm, bool quoted) {
    char buf[INT_BUFSZ];
    if (pm->type == PT_SPECIAL && (pm->special == '@' || pm->special == '*')) {
        if (pm->op != PS_SUBSTR) {
            /* "${@/p/r}" replaces in each parameter; "$@" rules follow. */
            xform t = xform_of(pm);
            expand_list(x, pm->special, quoted, shellparam.p, shellparam.n, &t);
            return;
        }
        /* ${@:o:n} slices the list $0 $1 ... as bash and ksh93 do. */
        int n = shellparam.n + 1;
        char **list = arena_alloc(&scratch, (size_t)n * sizeof *list);
        list[0] = (char *)arg0;
        if (shellparam.n)
            memcpy(list + 1, shellparam.p, (size_t)shellparam.n * sizeof *list);
        size_t from;
        size_t count;
        substr_bounds(pm, (size_t)n, false, &from, &count);
        expand_list(x, pm->special, quoted, list + from, (int)count, nullptr);
        return;
    }
    const char *val = param_value(pm, buf);
    if (!val) {
        if (opt.nounset)
            sh_error("%s: parameter not set", pm->name);
        val = "";
    }
    /* Either word can assign to the parameter, and an offset is an
     * expression even when it is literal text: see keep_value(). */
    val = arena_strndup(&scratch, val, strlen(val));
    size_t len;
    if (pm->op == PS_SUBSTR) {
        size_t from;
        substr_bounds(pm, strlen(val), true, &from, &len);
        val += from;
    } else {
        xform t = xform_of(pm);
        val = replace(val, &t, &len);
    }
    emit(x, val, len, quoted);
}
