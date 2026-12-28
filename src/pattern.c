/**
 * @file pattern.c
 * @brief Pattern matching (`case`, `${x#pat}`) and pathname expansion.
 *
 * Ranges are defined by byte order, so `[a-z]` is the bytes from `a` to
 * `z` in the build's character set, and the collating order of pathname
 * expansion is byte order too: in EBCDIC, where the letters are not
 * contiguous, `[a-z]` matches more than the 26 lower-case ones.
 */
#include <ctype.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "expand.h"
#include "sys.h"
#include "vector.h"

/** @brief Is `c` within the range `lo`-`hi` of a bracket expression? */
static bool in_range(unsigned char lo, unsigned char hi, unsigned char c) {
    return lo <= c && c <= hi;
}

/**
 * @brief Does `c` belong to a named class such as `alpha` in `[[:alpha:]]`?
 * @param name Class name (not NUL-terminated).
 * @param len  Its length.
 * @param c    The character.
 */
static bool in_class(const char *name, size_t len, unsigned char c) {
    if (len < 5 || len > 6)
        return false;
    static const struct {
        const char *name;
        int (*test)(int);
    } classes[] = {
        {"alpha", isalpha}, {"digit", isdigit}, {"alnum", isalnum},
        {"upper", isupper}, {"lower", islower}, {"space", isspace},
        {"blank", isblank}, {"punct", ispunct}, {"print", isprint},
        {"graph", isgraph}, {"cntrl", iscntrl}, {"xdigit", isxdigit},
    };
    for (size_t i = 0; i < ARRAY_LEN(classes); i++) {
        if (strlen(classes[i].name) == len &&
            simd_memeq(classes[i].name, name, len))
            return classes[i].test(c) != 0;
    }
    return false;
}

/**
 * @brief Match one character against a bracket expression.
 *
 * @param p    Points at the `[`.
 * @param endp Receives the position after the closing `]`.
 * @param c    The character to test.
 * @return 1 for a match, 0 for no match, -1 if this is not a well-formed
 *         bracket expression (the `[` is then an ordinary character).
 */
static int match_bracket(const char *p, const char **endp, unsigned char c) {
    const char *q = p + 1;
    bool negate = *q == '!' || *q == '^';
    if (negate)
        q++;
    bool found = false;
    for (bool first = true;; first = false) {
        unsigned char lo = (unsigned char)*q;
        if (!lo)
            return -1;
        if (lo == ']' && !first) {
            q++;
            break;
        }
        if (lo == '[' && q[1] == ':') {
            const char *close = strstr(q + 2, ":]");
            if (close) {
                found |= in_class(q + 2, (size_t)(close - q - 2), c);
                q = close + 2;
                continue;
            }
        }
        if (lo == '[' && q[1] == '=' && q[2] && q[3] == '=' && q[4] == ']') {
            found |= (unsigned char)q[2] == c;
            q += 5;
            continue;
        }
        if (lo == '[' && q[1] == '.' && q[2] && q[3] == '.' && q[4] == ']') {
            lo = (unsigned char)q[2];
            q += 5;
        } else {
            if (lo == '\\' && q[1])
                lo = (unsigned char)*++q;
            q++;
        }
        if (*q == '-' && q[1] && q[1] != ']') {
            q++;
            unsigned char hi = (unsigned char)*q;
            if (hi == '[' && q[1] == '.' && q[2] && q[3] == '.' &&
                q[4] == ']') {
                hi = (unsigned char)q[2];
                q += 5;
            } else {
                if (hi == '\\' && q[1])
                    hi = (unsigned char)*++q;
                q++;
            }
            found |= in_range(lo, hi, c);
        } else {
            found |= lo == c;
        }
    }
    *endp = q;
    return found != negate;
}

/**
 * @brief Find the closing `)` of an extended glob starting at `p` (`(`).
 * @return Pointer to the matching `)` before `pend`, or nullptr if unbalanced.
 */
static const char *find_extglob_end(const char *p, const char *pend) {
    int depth = 1;
    for (p++; p < pend; p++) {
        if (*p == '\\' && p + 1 < pend) {
            p++;
            continue;
        }
        if (*p == '[') {
            p++;
            if (p < pend && (*p == '!' || *p == '^'))
                p++;
            if (p < pend && *p == ']')
                p++;
            while (p < pend && *p != ']') {
                if (*p == '[' && p + 1 < pend &&
                    (p[1] == ':' || p[1] == '.' || p[1] == '=')) {
                    char kind = p[1];
                    const char *q = p + 2;
                    while (q + 1 < pend && !(q[0] == kind && q[1] == ']'))
                        q++;
                    if (q + 1 < pend) {
                        p = q + 1;
                        continue;
                    }
                }
                if (*p == '\\' && p + 1 < pend)
                    p++;
                p++;
            }
            if (p >= pend)
                return nullptr;
            continue;
        }
        if (*p == '(') {
            depth++;
        } else if (*p == ')' && --depth == 0) {
            return p;
        }
    }
    return nullptr;
}

static bool pat_match_range(const char *pat, const char *pend, const char *s,
                            const char *send);

/* ---- memo for extended patterns -------------------------------------- */

/*
 * An extended pattern is matched by trying every way to split the string,
 * so nested `+(...)` or `*(...)` re-asks the same question many times:
 * `+(+(a))b` against 28 a's took 33 s.  While one pat_match() of a pattern
 * with an extended group runs, the answer for each group (and each `+`
 * repetition) is kept in a hash table keyed by where it was asked: the
 * group's place in the pattern and the stretch of the string.  That makes
 * the work polynomial.  The table is made only once a match has done
 * MEMO_AFTER group steps, so the everyday match (and the many short ones
 * `${x##+(a)}` makes) never pays for it, and a pattern without an extended
 * group pays one test per call.
 */

/** @brief Which function an answer belongs to. */
enum : uint8_t { MEMO_GROUP = 1, MEMO_PLUS = 2 };

/** @brief One answer. `kind` 0 marks an empty slot. */
typedef struct memo_slot {
    uint32_t pat, pend, s, send;
    uint8_t kind;
    bool result;
} memo_slot;

/** @brief Group steps one match may take before it gets a table. */
static constexpr unsigned MEMO_AFTER = 4096;
/** @brief Slots in a new table; it doubles when half full. */
static constexpr size_t MEMO_INITIAL = 1024;
/** @brief The table stops growing here (about 20 MB, and only for a match
 *         that needs it: `+(+(a))b` against 1000 a's). */
static constexpr size_t MEMO_MOST = (size_t)1 << 20;

/** @brief The table of the pat_match() in progress, if it has one. */
static struct {
    bool armed;     /**< A match of an extended pattern is in progress. */
    unsigned steps; /**< Group steps it has taken without a table. */
    memo_slot *slot;
    size_t cap;
    size_t used;
    const char *pbase; /**< The pattern's start. */
    const char *sbase; /**< The string's start. */
} memo;

/** @brief The slot for a key: its own, or the empty one where it would go. */
static memo_slot *memo_find(uint8_t kind, const char *pat, const char *pend,
                            const char *s, const char *send) {
    uint32_t k[4] = {
        (uint32_t)(pat - memo.pbase),
        (uint32_t)(pend - memo.pbase),
        (uint32_t)(s - memo.sbase),
        (uint32_t)(send - memo.sbase),
    };
    uint64_t h = kind;
    for (int i = 0; i < 4; i++)
        h = (h ^ k[i]) * UINT64_C(0x9e3779b97f4a7c15);
    size_t mask = memo.cap - 1;
    for (size_t i = (size_t)(h >> 32) & mask;; i = (i + 1) & mask) {
        memo_slot *e = &memo.slot[i];
        if (!e->kind || (e->kind == kind && e->pat == k[0] && e->pend == k[1] &&
                         e->s == k[2] && e->send == k[3]))
            return e;
    }
}

/**
 * @brief Is there a table to use?  Makes one once the match in progress
 *        has taken MEMO_AFTER steps without.
 */
static bool memo_on(void) {
    if (memo.slot)
        return true;
    if (!memo.armed || ++memo.steps < MEMO_AFTER)
        return false;
    memo.cap = MEMO_INITIAL;
    memo.used = 0;
    memo.slot = xmalloc(memo.cap * sizeof *memo.slot);
    memset(memo.slot, 0, memo.cap * sizeof *memo.slot);
    return true;
}

/**
 * @brief Look up an answer.
 * @return 1 or 0 for a stored answer, -1 if there is none.
 */
static int memo_get(uint8_t kind, const char *pat, const char *pend,
                    const char *s, const char *send) {
    const memo_slot *e = memo_find(kind, pat, pend, s, send);
    return e->kind ? e->result : -1;
}

/** @brief Double the table, moving the answers into the new one. */
static void memo_grow(void) {
    memo_slot *old = memo.slot;
    size_t oldcap = memo.cap;
    memo.cap *= 2;
    memo.slot = xmalloc(memo.cap * sizeof *memo.slot);
    memset(memo.slot, 0, memo.cap * sizeof *memo.slot);
    for (size_t i = 0; i < oldcap; i++) {
        if (old[i].kind)
            *memo_find(old[i].kind, memo.pbase + old[i].pat,
                       memo.pbase + old[i].pend, memo.sbase + old[i].s,
                       memo.sbase + old[i].send) = old[i];
    }
    free(old);
}

/**
 * @brief Store an answer.
 *
 * A half-full table doubles until MEMO_MOST; past that it is emptied and
 * filled again, because a table that stopped storing would let the search
 * go exponential again.
 */
static void memo_put(uint8_t kind, const char *pat, const char *pend,
                     const char *s, const char *send, bool result) {
    if (memo.used * 2 >= memo.cap) {
        if (memo.cap < MEMO_MOST) {
            memo_grow();
        } else {
            memset(memo.slot, 0, memo.cap * sizeof *memo.slot);
            memo.used = 0;
        }
    }
    memo_slot *e = memo_find(kind, pat, pend, s, send);
    if (!e->kind)
        memo.used++;
    *e = (memo_slot){
        (uint32_t)(pat - memo.pbase),
        (uint32_t)(pend - memo.pbase),
        (uint32_t)(s - memo.sbase),
        (uint32_t)(send - memo.sbase),
        kind,
        result,
    };
}

/**
 * @brief Does a pattern contain an extended group (`?(`, `*(`, `+(`, `@(`,
 *        `!(`)?  A backslash-quoted character does not count.
 */
static bool has_extglob(const char *pat, size_t len) {
    if (!memchr(pat, '(', len))
        return false;
    for (size_t i = 0; i + 1 < len; i++) {
        if (pat[i] == '\\')
            i++;
        else if (pat[i + 1] == '(' &&
                 (pat[i] == '?' || pat[i] == '*' || pat[i] == '+' ||
                  pat[i] == '@' || pat[i] == '!'))
            return true;
    }
    return false;
}

/**
 * @brief Does `[s, send)` match any `|`-separated branch in `[body, bend)`?
 */
static bool match_ext_branches(const char *body, const char *bend,
                               const char *s, const char *send) {
    const char *b = body;
    int depth = 0;
    for (const char *p = body; p <= bend; p++) {
        if (p < bend) {
            if (*p == '\\' && p + 1 < bend) {
                p++;
                continue;
            }
            if (*p == '(') {
                depth++;
                continue;
            }
            if (*p == ')' && depth > 0) {
                depth--;
                continue;
            }
            if (*p != '|' || depth > 0)
                continue;
        }
        if (pat_match_range(b, p, s, send))
            return true;
        b = p + 1;
    }
    return false;
}

/**
 * @brief Match 1 or more occurrences of `[body, bend)` followed by `[rest,
 * pend)`.
 */
static bool match_ext_plus(const char *body, const char *bend, const char *rest,
                           const char *pend, const char *s, const char *send);

/** @brief match_ext_plus() without the memo. */
static bool ext_plus_scan(const char *body, const char *bend, const char *rest,
                          const char *pend, const char *s, const char *send) {
    for (const char *mid = send; mid >= s; mid--) {
        if (!match_ext_branches(body, bend, s, mid))
            continue;
        if (pat_match_range(rest, pend, mid, send))
            return true;
        if (mid > s && match_ext_plus(body, bend, rest, pend, mid, send))
            return true;
    }
    return false;
}

static bool match_ext_plus(const char *body, const char *bend, const char *rest,
                           const char *pend, const char *s, const char *send) {
    if (stack_low())
        return false;
    if (!memo_on())
        return ext_plus_scan(body, bend, rest, pend, s, send);
    /* The group's closing `)` identifies the group, so it stands for body
     * and rest in the key. */
    int known = memo_get(MEMO_PLUS, bend, pend, s, send);
    if (known >= 0)
        return known;
    bool ok = ext_plus_scan(body, bend, rest, pend, s, send);
    memo_put(MEMO_PLUS, bend, pend, s, send, ok);
    return ok;
}

/**
 * @brief Match an extended group and the rest of the pattern after it.
 * @param pat   The group's operator character (`?*+@!`), before its `(`.
 * @param close The group's `)`.
 * @param pend  End of the pattern.
 * @param s     Start of the string.
 * @param send  End of the string.
 * @return true if `[pat, pend)` matches all of `[s, send)`.
 */
static bool ext_group_scan(const char *pat, const char *close, const char *pend,
                           const char *s, const char *send) {
    char c = *pat;
    const char *body = pat + 2;
    const char *rest = close + 1;
    bool ok = false;
    if (c == '?') {
        ok = pat_match_range(rest, pend, s, send);
        for (const char *mid = s; !ok && mid <= send; mid++) {
            if (match_ext_branches(body, close, s, mid) &&
                pat_match_range(rest, pend, mid, send))
                ok = true;
        }
    } else if (c == '@') {
        for (const char *mid = s; !ok && mid <= send; mid++) {
            if (match_ext_branches(body, close, s, mid) &&
                pat_match_range(rest, pend, mid, send))
                ok = true;
        }
    } else if (c == '+') {
        ok = match_ext_plus(body, close, rest, pend, s, send);
    } else if (c == '*') {
        ok = pat_match_range(rest, pend, s, send) ||
             match_ext_plus(body, close, rest, pend, s, send);
    } else { /* '!' */
        for (const char *mid = s; !ok && mid <= send; mid++) {
            if (!match_ext_branches(body, close, s, mid) &&
                pat_match_range(rest, pend, mid, send))
                ok = true;
        }
    }
    return ok;
}

/** @brief ext_group_scan(), answered from the memo when it can be. */
static bool ext_group(const char *pat, const char *close, const char *pend,
                      const char *s, const char *send) {
    if (!memo_on())
        return ext_group_scan(pat, close, pend, s, send);
    int known = memo_get(MEMO_GROUP, pat, pend, s, send);
    if (known >= 0)
        return known;
    bool ok = ext_group_scan(pat, close, pend, s, send);
    memo_put(MEMO_GROUP, pat, pend, s, send, ok);
    return ok;
}

/**
 * @brief Match pattern `[pat, pend)` against `[s, send)`, including ksh88
 *        extended globs `?(...)`, `*(...)`, `+(...)`, `@(...)`, `!(...)`.
 */
static bool pat_match_range(const char *pat, const char *pend, const char *s,
                            const char *send) {
    if (stack_low())
        return false;
    const char *star_pat = nullptr;
    const char *star_s = nullptr;
    for (;;) {
        char c = pat < pend ? *pat : '\0';
        if ((c == '?' || c == '*' || c == '+' || c == '@' || c == '!') &&
            pat + 1 < pend && pat[1] == '(') {
            const char *close = find_extglob_end(pat + 1, pend);
            if (close) {
                if (ext_group(pat, close, pend, s, send))
                    return true;
                if (!star_pat || star_s == send)
                    return false;
                pat = star_pat;
                s = ++star_s;
                continue;
            }
        }
        if (c == '*') {
            /* Stop at a `*(` group only if it closes: an unbalanced `*(`
             * is a `*` and a literal `(`, as in sh, and stopping on it
             * would leave `pat` where it is and loop forever. */
            while (pat < pend && *pat == '*' &&
                   !(pat + 1 < pend && pat[1] == '(' &&
                     find_extglob_end(pat + 1, pend)))
                pat++;
            if (pat == pend)
                return true;
            star_pat = pat;
            star_s = s;
            continue;
        }
        if (s == send) {
            if (!c)
                return true;
        } else if (c == '?') {
            pat++;
            s++;
            continue;
        } else if (c == '[') {
            const char *end;
            int r = match_bracket(pat, &end, (unsigned char)*s);
            if (r > 0 && end <= pend) {
                pat = end;
                s++;
                continue;
            }
            if (r < 0 && *s == '[') {
                pat++;
                s++;
                continue;
            }
        } else if (c == '\\' && pat + 1 < pend) {
            if (pat[1] == *s) {
                pat += 2;
                s++;
                continue;
            }
        } else if (c && c == *s) {
            pat++;
            s++;
            continue;
        }
        /* Mismatch: let the last '*' swallow one more character. */
        if (!star_pat || star_s == send)
            return false;
        pat = star_pat;
        s = ++star_s;
    }
}

/**
 * @brief Does a pattern match a whole string?
 *
 * Supports `*`, `?`, bracket expressions, backslash quoting, and ksh88
 * extended globbing (`?(...)`, `*(...)`, `+(...)`, `@(...)`, `!(...)`).
 *
 * @param pat  The pattern, NUL-terminated.
 * @param s    Start of the string.
 * @param send One past its end.
 * @return true if all of [s, send) matches.
 */
UNITY_STATIC bool pat_match(const char *pat, const char *s, const char *send) {
    size_t plen = strlen(pat);
    if (memo.armed || !has_extglob(pat, plen) || (uintmax_t)plen > UINT32_MAX ||
        (uintmax_t)(send - s) > UINT32_MAX)
        return pat_match_range(pat, pat + plen, s, send);
    memo.armed = true;
    memo.steps = 0;
    memo.pbase = pat;
    memo.sbase = s;
    bool ok = pat_match_range(pat, pat + plen, s, send);
    free(memo.slot);
    memo.slot = nullptr;
    memo.armed = false;
    return ok;
}

/* ---- pathname expansion ---------------------------------------------- */

/**
 * @brief State of one pathname expansion.
 */
typedef struct globber {
    strbuf path;
    void (*add)(void *ctx, const char *path);
    void *ctx;
} globber;

/**
 * @brief Does a path component contain an unquoted pattern character?
 */
static bool has_meta(const char *s, size_t n) {
    for (size_t i = 0; i < n;) {
        i += simd_find_any8(s + i, n - i, '\\', '*', '?', '[', '+', '@', '!',
                            '!');
        if (i >= n)
            return false;
        if (s[i] == '\\') {
            i += (i + 1 < n) ? 2 : 1;
        } else if (s[i] == '*' || s[i] == '?' || s[i] == '[') {
            return true;
        } else if (i + 1 < n && s[i + 1] == '(') {
            return true;
        } else {
            i++;
        }
    }
    return false;
}

/**
 * @brief Expand the rest of a pattern, one path component at a time.
 *
 * `g->path` holds the directory reached so far.  A component with no
 * pattern characters is appended without reading the directory.
 *
 * @param g   Expansion state.
 * @param pat Remaining pattern.
 */
static void glob_from(globber *g, const char *pat) {
    if (stack_low()) /* one frame per component: a deep path would overflow */
        return;
    size_t saved = g->path.len;
    while (*pat == '/') {
        sb_putc(&g->path, '/');
        pat++;
    }
    if (!*pat) {
        struct stat st;
        if (lstat(sb_cstr(&g->path), &st) == 0)
            g->add(g->ctx, g->path.s);
        g->path.len = saved;
        return;
    }
    size_t clen = 0;
    while (pat[clen] && pat[clen] != '/')
        clen++;
    const char *rest = pat + clen;

    if (!has_meta(pat, clen)) {
        /* A literal component: no need to read the directory. */
        for (size_t i = 0; i < clen; i++) {
            if (pat[i] == '\\' && i + 1 < clen)
                i++;
            sb_putc(&g->path, pat[i]);
        }
        glob_from(g, rest);
        g->path.len = saved;
        return;
    }

    size_t dirlen = g->path.len;
    bool need_type = *rest != '\0' || opt.markdirs;
    bool slash_only = *rest != '\0';
    for (const char *s = rest; *s; s++) {
        if (*s != '/') {
            slash_only = false;
            break;
        }
    }
    sys_dir dir;
    if (sys_dir_open(&dir, dirlen ? sb_cstr(&g->path) : ".", need_type)) {
        char *comp = arena_strndup(&scratch, pat, clen);
        const char *name;
        sys_dir_type dtype;
        while ((name = sys_dir_next(&dir, &dtype)) != nullptr) {
            if (name[0] == '.' && comp[0] != '.' &&
                !(comp[0] == '\\' && comp[1] == '.'))
                continue;
            if (!pat_match(comp, name, name + strlen(name)))
                continue;
            g->path.len = dirlen;
            sb_puts(&g->path, name);
            /* The last component needs no lstat(); markdirs, trailing `/` and
             * deeper components use dtype to skip stat()/opendir() on files. */
            if (!*rest) {
                if (opt.markdirs) {
                    if (dtype == SYS_DT_DIR) {
                        sb_putc(&g->path, '/');
                    } else if (dtype == SYS_DT_LNK || dtype == SYS_DT_UNKNOWN) {
                        struct stat st;
                        if (stat(sb_cstr(&g->path), &st) == 0 &&
                            S_ISDIR(st.st_mode))
                            sb_putc(&g->path, '/');
                    }
                }
                g->add(g->ctx, sb_cstr(&g->path));
            } else if (dtype == SYS_DT_REG || dtype == SYS_DT_OTHER) {
                continue;
            } else if (slash_only && dtype == SYS_DT_DIR) {
                sb_puts(&g->path, rest);
                g->add(g->ctx, sb_cstr(&g->path));
            } else {
                glob_from(g, rest);
            }
        }
        sys_dir_close(&dir);
    }
    g->path.len = saved;
}

/**
 * @brief Pathname expansion.
 * @param pat Pattern. Quoted characters are backslash-escaped.
 * @param add Called with each existing path that matches, in any order.
 * @param ctx Passed through to `add`.
 */
UNITY_STATIC void glob_expand(const char *pat,
                              void (*add)(void *ctx, const char *path),
                              void *ctx) {
    globber g = {.add = add, .ctx = ctx};
    sb_init(&g.path, &scratch);
    glob_from(&g, pat);
}
