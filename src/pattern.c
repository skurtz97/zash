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
 * @brief Skip the bracket expression that starts at `p` (`[`).
 *
 * Everything up to the closing `]` is part of the expression, so a `|`,
 * a parenthesis or a backslash inside it is a literal.  This is the one
 * grammar for finding where a bracket expression ends: the callers that
 * need it, find_extglob_end() and compile_branches(), must agree about
 * which characters separate alternatives, or they cut the pattern in two
 * different places.
 *
 * @param p    Points at the `[`.
 * @param pend The end of the text the expression has to lie within.
 * @return The position after the closing `]`, or nullptr if the expression
 *         does not end before `pend`.
 */
static const char *skip_bracket(const char *p, const char *pend) {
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
            while (pend - q > 1 && !(q[0] == kind && q[1] == ']'))
                q++;
            if (pend - q > 1) {
                /* q is the character before the class's `]`, so the class
                 * ends at q + 1 and the scan goes on at q + 2: the outer
                 * bracket expression needs its own `]` after it, as in
                 * `[[:alpha:]|x]`.  This used to stop on the class's `]`. */
                p = q + 2;
                continue;
            }
        }
        if (*p == '\\' && p + 1 < pend)
            p++;
        p++;
    }
    if (p >= pend)
        return nullptr;
    return p + 1;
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
            const char *end = skip_bracket(p, pend);
            /* No room to go on in: not a complete expression in `[p, pend)`,
             * exactly as the scan this replaced found it. */
            if (!end || end >= pend)
                return nullptr;
            p = end - 1;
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
        else if (pat[i + 1] == '(' && is_extglob_op(pat[i]))
            return true;
    }
    return false;
}

/* ---- matching by sets of positions ------------------------------------ */

/*
 * A pattern with an extended group, and every trim and replacement, is
 * matched without backtracking.  The pattern is compiled to a list of
 * nodes, and each node turns a set of positions in the string into another
 * set: from the places a match of the pattern so far can end to the places
 * it can end once this node has matched too.  `a` moves each position that
 * is before an `a` one on; `*` gives every position from the lowest up;
 * `+(p)` runs p on the positions it has not started from yet until there
 * are no new ones.
 *
 * So one run from one start finds every end, which is what `${x#p}` and
 * `${x/p}` need: asking "does p match up to here?" for each end in turn
 * costs a factor of the length more.  A run can also go backwards, from
 * ends to starts, which finds every place `${x//p}` can match at once.
 *
 * A set is a bitmap, and only the words from `lo` to `hi` of it are in use,
 * so a set of a few neighbouring positions costs the same in any string.
 */

/** @brief No position. */
static constexpr size_t NOWHERE = SIZE_MAX;

/** @brief A set of positions in a string. */
typedef struct posset {
    struct posset *next; /**< In the list of idle sets. */
    size_t lo, hi;       /**< The words in use, `[lo, hi)`. */
    uint64_t w[];
} posset;

/** @brief Take words `[lo, hi)`, not empty, into use, as zeros if new. */
static void set_cover(posset *t, size_t lo, size_t hi) {
    if (t->lo == t->hi)
        t->lo = t->hi = lo;
    while (t->lo > lo)
        t->w[--t->lo] = 0;
    while (t->hi < hi)
        t->w[t->hi++] = 0;
}

static void set_add(posset *t, size_t p) {
    set_cover(t, p / 64, p / 64 + 1);
    t->w[p / 64] |= UINT64_C(1) << (p % 64);
}

/** @brief Add every position from `from` to `to`, both included. */
static void set_fill(posset *t, size_t from, size_t to) {
    size_t a = from / 64;
    size_t b = to / 64;
    uint64_t first = UINT64_MAX << (from % 64);
    uint64_t last = UINT64_MAX >> (63 - to % 64);
    set_cover(t, a, b + 1);
    if (a == b) {
        t->w[a] |= first & last;
        return;
    }
    t->w[a] |= first;
    for (size_t i = a + 1; i < b; i++)
        t->w[i] = UINT64_MAX;
    t->w[b] |= last;
}

/** @brief Add the members of `o`. */
static void set_or(posset *t, const posset *o) {
    if (o->lo == o->hi)
        return;
    set_cover(t, o->lo, o->hi);
    for (size_t i = o->lo; i < o->hi; i++)
        t->w[i] |= o->w[i];
}

/** @brief Remove the members of `o`. */
static void set_sub(posset *t, const posset *o) {
    size_t lo = t->lo > o->lo ? t->lo : o->lo;
    size_t hi = t->hi < o->hi ? t->hi : o->hi;
    for (size_t i = lo; i < hi; i++)
        t->w[i] &= ~o->w[i];
}

/**
 * @brief Remove what `o` lacks from the members that are `p` or above, or
 *        `p` or below if `back`.
 */
static void set_keep(posset *t, const posset *o, size_t p, bool back) {
    size_t at = p / 64;
    size_t lo = !back && at > t->lo ? at : t->lo;
    size_t hi = back && at + 1 < t->hi ? at + 1 : t->hi;
    for (size_t i = lo; i < hi; i++) {
        uint64_t side = UINT64_MAX;
        if (i == at)
            side = back ? side >> (63 - p % 64) : side << (p % 64);
        uint64_t w = i >= o->lo && i < o->hi ? o->w[i] : 0;
        t->w[i] &= w | ~side;
    }
}

/** @brief The lowest member that is `p` or above, or NOWHERE. */
static size_t set_next(const posset *t, size_t p) {
    size_t i = p / 64;
    uint64_t mask = UINT64_MAX << (p % 64);
    if (i < t->lo) {
        i = t->lo;
        mask = UINT64_MAX;
    }
    for (; i < t->hi; i++) {
        uint64_t w = t->w[i] & mask;
        if (w)
            return i * 64 + (size_t)__builtin_ctzll(w);
        mask = UINT64_MAX;
    }
    return NOWHERE;
}

/** @brief The highest member that is `p` or below, or NOWHERE. */
static size_t set_prev(const posset *t, size_t p) {
    size_t i = p / 64 + 1;
    uint64_t mask = UINT64_MAX >> (63 - p % 64);
    if (i > t->hi) {
        i = t->hi;
        mask = UINT64_MAX;
    }
    while (i-- > t->lo) {
        uint64_t w = t->w[i] & mask;
        if (w)
            return i * 64 + 63 - (size_t)__builtin_clzll(w);
        mask = UINT64_MAX;
    }
    return NOWHERE;
}

/** @brief What a node of a compiled pattern matches. */
typedef enum pnode_kind : uint8_t {
    PN_CHAR,    /**< the character `ch` */
    PN_ANY,     /**< `?` */
    PN_BRACKET, /**< the bracket expression at `text` */
    PN_NEVER,   /**< nothing */
    PN_STAR,    /**< `*` */
    PN_OPT,     /**< `?(...)` */
    PN_REP0,    /**< `*(...)` */
    PN_REP1,    /**< `+(...)` */
    PN_ONE,     /**< `@(...)` */
    PN_NOT,     /**< `!(...)` */
} pnode_kind;

/** @brief One node; nodes in sequence are linked both ways. */
typedef struct pnode {
    struct pnode *prev, *next;
    const char *text;
    struct pbranch *alts; /**< The `|`-separated branches of a group. */
    posset **kept[2];     /**< PN_NOT: see not_ends(). */
    unsigned runs[2];
    pnode_kind kind;
    char ch;
} pnode;

/** @brief A sequence of nodes: a pattern, or a branch of a group. */
typedef struct pbranch {
    struct pbranch *next;
    pnode *first, *last;
} pbranch;

/** @brief A pattern being matched against a string. */
typedef struct matcher {
    const char *s;
    size_t n; /**< The string's length; positions are 0 to `n`. */
    pbranch *pat;
    posset *idle; /**< Sets to use again. */
    size_t room;  /**< Bytes not_ends() may still keep. */
} matcher;

/** @brief What not_ends() may keep in one match. */
static constexpr size_t KEEP_MOST = (size_t)16 << 20;
/** @brief Runs of one `!(...)` before not_ends() keeps the results. */
static constexpr unsigned KEEP_AFTER = 16;

/** @brief An empty set. */
static posset *set_get(matcher *m) {
    posset *t = m->idle;
    if (t)
        m->idle = t->next;
    else
        t = arena_alloc(&scratch, sizeof *t + (m->n / 64 + 1) * sizeof *t->w);
    t->lo = t->hi = 0;
    return t;
}

/** @brief Give back a set from set_get(). */
static void set_put(matcher *m, posset *t) {
    t->next = m->idle;
    m->idle = t;
}

static pbranch *compile_pattern(const char *pat, const char *pend);

/**
 * @brief Compile the `|`-separated branches in `[body, bend)`.
 *
 * A bracket expression is one literal of a branch, so it is stepped over
 * whole before `|` and parentheses are looked for: `@([|a])` has the
 * single branch `[|a]`, not the two branches `[` and `a]`.
 */
static pbranch *compile_branches(const char *body, const char *bend) {
    pbranch *head = nullptr;
    pbranch **tail = &head;
    int depth = 0;
    for (const char *p = body;; p++) {
        if (p < bend) {
            char c = *p;
            if (c == '\\' && p + 1 < bend) {
                p++;
            } else if (c == '[') {
                /* An expression that does not end within the branch is not
                 * one: its `[` is an ordinary character, as compile_node()
                 * decides too. */
                const char *end = skip_bracket(p, bend);
                if (end)
                    p = end - 1;
            } else if (c == '(') {
                depth++;
            } else if (c == ')' && depth > 0) {
                depth--;
            }
            if (c != '|' || depth > 0)
                continue;
        }
        *tail = compile_pattern(body, p);
        tail = &(*tail)->next;
        if (p >= bend)
            return head;
        body = p + 1;
    }
}

/** @brief The kind of the group that starts with the operator `op`. */
static pnode_kind group_kind(char op) {
    switch (op) {
    case '?':
        return PN_OPT;
    case '*':
        return PN_REP0;
    case '+':
        return PN_REP1;
    case '@':
        return PN_ONE;
    default:
        return PN_NOT;
    }
}

/**
 * @brief Compile the element at `p` into `e`.
 * @return The position after it.
 */
static const char *compile_node(pnode *e, const char *p, const char *pend) {
    char c = *p;
    const char *end;
    *e = (pnode){.kind = PN_CHAR, .ch = c, .text = p};
    if (is_extglob_op(c) && p + 1 < pend && p[1] == '(' &&
        (end = find_extglob_end(p + 1, pend)) != nullptr) {
        if (stack_low()) {
            e->kind = PN_NEVER;
        } else {
            e->kind = group_kind(c);
            e->alts = compile_branches(p + 2, end);
        }
        return end + 1;
    }
    if (c == '*') {
        /* An unbalanced `*(` is a `*` and a literal `(`, as in sh. */
        e->kind = PN_STAR;
    } else if (c == '?') {
        e->kind = PN_ANY;
    } else if (c == '\\' && p + 1 < pend) {
        e->ch = p[1];
        return p + 2;
    } else if (c == '[' && match_bracket(p, &end, '\0') >= 0) {
        /* The expression has to end within this branch.  It may not, for
         * one that compile_branches() could not step over, and a `[` that
         * starts nothing is an ordinary character, as in sh. */
        if (end <= pend) {
            e->kind = PN_BRACKET;
            return end;
        }
        e->kind = PN_NEVER;
    }
    return p + 1;
}

/** @brief Compile `[pat, pend)`, into scratch memory. */
static pbranch *compile_pattern(const char *pat, const char *pend) {
    pbranch *b = arena_alloc(&scratch, sizeof *b);
    *b = (pbranch){};
    while (pat < pend) {
        pnode *e = arena_alloc(&scratch, sizeof *e);
        pat = compile_node(e, pat, pend);
        if (e->kind == PN_STAR && b->last && b->last->kind == PN_STAR)
            continue;
        e->prev = b->last;
        if (b->last)
            b->last->next = e;
        else
            b->first = e;
        b->last = e;
    }
    return b;
}

/** @brief Prepare to match `pat` against the `n` bytes at `s`. */
static matcher matcher_new(const char *pat, const char *s, size_t n) {
    return (matcher){
        .s = s,
        .n = n,
        .pat = compile_pattern(pat, pat + strlen(pat)),
        .room = KEEP_MOST,
    };
}

/** @brief Does a node for one character match `c`? */
static bool node_takes(const pnode *e, char c) {
    const char *end;
    switch (e->kind) {
    case PN_CHAR:
        return e->ch == c;
    case PN_ANY:
        return true;
    case PN_BRACKET:
        return match_bracket(e->text, &end, (unsigned char)c) > 0;
    default:
        return false;
    }
}

static void run_seq(matcher *m, const pbranch *b, const posset *from,
                    posset *to, bool back);

/** @brief Add to `to` where any branch of group `e` can end. */
static void run_alts(matcher *m, const pnode *e, const posset *from, posset *to,
                     bool back) {
    for (const pbranch *b = e->alts; b; b = b->next)
        run_seq(m, b, from, to, back);
}

/**
 * @brief run_node() for `*(...)` and `+(...)`.
 *
 * Each round starts only from positions no earlier round reached, so a
 * position is started from once however many ways lead to it.
 */
static void run_repeat(matcher *m, const pnode *e, const posset *from,
                       posset *to, bool back) {
    if (e->kind == PN_REP0)
        set_or(to, from);
    posset *front = set_get(m);
    posset *got = set_get(m);
    set_or(front, from);
    for (;;) {
        run_alts(m, e, front, got, back);
        set_sub(got, to);
        if (set_next(got, 0) == NOWHERE)
            break;
        set_or(to, got);
        posset *t = front;
        front = got;
        got = t;
        got->lo = got->hi = 0;
    }
    set_put(m, got);
    set_put(m, front);
}

/**
 * @brief Where the branches of the `!(...)` group `e` can end, from `p`.
 *
 * Unlike the other groups, `!(...)` has to look at each start by itself.
 * One inside another would so be run for the same start again and again,
 * more often by a factor of the length for each level.  Once a group has
 * proved busy its results are kept, as far as KEEP_MOST allows.
 */
static void not_ends(matcher *m, pnode *e, size_t p, posset *to, bool back) {
    posset **kept = e->kept[back];
    if (kept && kept[p]) {
        const posset *k = kept[p];
        if (k->lo < k->hi) {
            set_cover(to, k->lo, k->hi);
            memcpy(to->w + k->lo, k->w, (k->hi - k->lo) * sizeof *k->w);
        }
        return;
    }
    posset *one = set_get(m);
    set_add(one, p);
    run_alts(m, e, one, to, back);
    set_put(m, one);

    if (!kept && ++e->runs[back] == KEEP_AFTER &&
        m->n < m->room / sizeof(posset *)) {
        size_t size = (m->n + 1) * sizeof(posset *);
        m->room -= size;
        kept = e->kept[back] = arena_alloc(&scratch, size);
        memset(kept, 0, size);
    }
    size_t used = (to->hi - to->lo) * sizeof *to->w;
    size_t size = sizeof(posset) + used;
    if (kept && size <= m->room) {
        m->room -= size;
        /* Only the words in use, from w[0]. */
        posset *k = kept[p] = arena_alloc(&scratch, size);
        k->lo = to->lo;
        k->hi = to->hi;
        if (used)
            memcpy(k->w, to->w + to->lo, used);
    }
}

/**
 * @brief run_node() for `!(...)`.
 *
 * From one start it can end anywhere its branches cannot.  So the ends to
 * leave out are those the branches reach from every start on their near
 * side, and the search is over when no start is left that could reach one
 * of them another way: after the first or second, for most patterns.
 */
static void run_not(matcher *m, pnode *e, const posset *from, posset *to,
                    bool back) {
    size_t p = back ? set_prev(from, m->n) : set_next(from, 0);
    if (p == NOWHERE)
        return;
    if (back)
        set_fill(to, 0, p);
    else
        set_fill(to, p, m->n);
    posset *miss = set_get(m);
    not_ends(m, e, p, miss, back);
    for (;;) {
        if (back)
            p = p ? set_prev(from, p - 1) : NOWHERE;
        else
            p = p < m->n ? set_next(from, p + 1) : NOWHERE;
        if (p == NOWHERE ||
            (back ? set_prev(miss, p) : set_next(miss, p)) == NOWHERE)
            break;
        posset *got = set_get(m);
        not_ends(m, e, p, got, back);
        set_keep(miss, got, p, back);
        set_put(m, got);
    }
    set_sub(to, miss);
    set_put(m, miss);
}

/**
 * @brief Add to `to` where node `e` can end, from the positions in `from`;
 *        or, if `back`, where it can start to end at one of them.
 */
static void run_node(matcher *m, pnode *e, const posset *from, posset *to,
                     bool back) {
    switch (e->kind) {
    case PN_CHAR:
    case PN_ANY:
    case PN_BRACKET:
        for (size_t p = set_next(from, 0); p != NOWHERE;
             p = set_next(from, p + 1)) {
            if (back) {
                if (p > 0 && node_takes(e, m->s[p - 1]))
                    set_add(to, p - 1);
            } else if (p < m->n && node_takes(e, m->s[p])) {
                set_add(to, p + 1);
            }
        }
        break;
    case PN_NEVER:
        break;
    case PN_STAR:
        if (back)
            set_fill(to, 0, set_prev(from, m->n));
        else
            set_fill(to, set_next(from, 0), m->n);
        break;
    case PN_OPT:
        set_or(to, from);
        run_alts(m, e, from, to, back);
        break;
    case PN_ONE:
        run_alts(m, e, from, to, back);
        break;
    case PN_REP0:
    case PN_REP1:
        run_repeat(m, e, from, to, back);
        break;
    case PN_NOT:
        run_not(m, e, from, to, back);
        break;
    }
}

/**
 * @brief Add to `to` where the sequence `b` can end, from the positions in
 *        `from`; or, if `back`, where it can start to end at one of them.
 */
static void run_seq(matcher *m, const pbranch *b, const posset *from,
                    posset *to, bool back) {
    if (stack_low())
        return;
    const posset *cur = from;
    posset *own = nullptr;
    for (pnode *e = back ? b->last : b->first; e && set_next(cur, 0) != NOWHERE;
         e = back ? e->prev : e->next) {
        posset *got = set_get(m);
        run_node(m, e, cur, got, back);
        if (own)
            set_put(m, own);
        cur = own = got;
    }
    set_or(to, cur);
    if (own)
        set_put(m, own);
}

/**
 * @brief pat_match() for a pattern without extended groups: the only choice
 *        to go back to is how much the last `*` takes, so it needs no
 *        memory.
 */
static bool match_plain(const char *pat, const char *s, const char *send) {
    const char *star_pat = nullptr;
    const char *star_s = nullptr;
    for (;;) {
        char c = *pat;
        if (c == '*') {
            while (*pat == '*')
                pat++;
            if (!*pat)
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
            if (r > 0) {
                pat = end;
                s++;
                continue;
            }
            if (r < 0 && *s == '[') {
                pat++;
                s++;
                continue;
            }
        } else if (c == '\\' && pat[1]) {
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
 * @brief How much of a string a simple pattern takes, up to its `*`.
 *
 * Simple is a pattern without extended groups whose only `*`, if it has
 * one, is at its end: `?`, `.[a-z]*`, a quoted word.
 * @param star Set to whether there is a `*`.
 * @return The number of characters, or SIZE_MAX if `pat` is not simple.
 */
static size_t simple_len(const char *pat, bool *star) {
    size_t plen = strlen(pat);
    *star = false;
    if (has_extglob(pat, plen))
        return SIZE_MAX;
    size_t len = 0;
    for (const char *p = pat; *p; len++) {
        const char *end;
        if (*p == '*') {
            *star = true;
            return p[strspn(p, "*")] ? SIZE_MAX : len;
        }
        if (*p == '[' && match_bracket(p, &end, '\0') >= 0)
            p = end;
        else
            p += *p == '\\' && p[1] ? 2 : 1;
    }
    return len;
}

/**
 * @brief pat_cut() for a pattern with simple_len() `len`: where it can match
 *        is known, or found by looking at `len` characters in each place.
 */
static size_t cut_simple(const char *pat, size_t len, bool star, const char *s,
                         size_t n, bool back, bool longest) {
    if (len > n)
        return SIZE_MAX;
    if (!star) {
        size_t at = back ? n - len : len;
        bool ok = back ? match_plain(pat, s + at, s + n)
                       : match_plain(pat, s, s + at);
        return ok ? at : SIZE_MAX;
    }
    if (!back) {
        if (!match_plain(pat, s, s + n))
            return SIZE_MAX;
        return longest ? n : len;
    }
    size_t last = n - len;
    for (size_t i = 0; i <= last; i++) {
        size_t at = longest ? i : last - i;
        if (match_plain(pat, s + at, s + n))
            return at;
    }
    return SIZE_MAX;
}

/** @brief The set of one position, or of all of them for NOWHERE. */
static posset *set_of(matcher *m, size_t p) {
    posset *t = set_get(m);
    if (p == NOWHERE)
        set_fill(t, 0, m->n);
    else
        set_add(t, p);
    return t;
}

/**
 * @brief The place to cut a string where a pattern matches one end of it.
 * @param pat     The pattern, NUL-terminated.
 * @param s       The string.
 * @param n       Its length.
 * @param back    Match the end of the string rather than its start.
 * @param longest The longest match rather than the shortest.
 * @return The offset of the match's inner end, or SIZE_MAX if none.
 */
UNITY_STATIC size_t pat_cut(const char *pat, const char *s, size_t n, bool back,
                            bool longest) {
    bool star;
    size_t len = simple_len(pat, &star);
    if (len != SIZE_MAX)
        return cut_simple(pat, len, star, s, n, back, longest);
    arena_marker mark = arena_mark(&scratch);
    matcher m = matcher_new(pat, s, n);
    posset *from = set_of(&m, back ? n : 0);
    posset *to = set_get(&m);
    run_seq(&m, m.pat, from, to, back);
    size_t at = back == longest ? set_next(to, 0) : set_prev(to, n);
    arena_release(&scratch, mark);
    return at;
}

/** @brief A search for each match of a pattern in a string. */
struct pat_search {
    matcher m;
    posset *starts; /**< Where a match, perhaps an empty one, can start. */
};

/**
 * @brief Start a search for `pat` in the `n` bytes at `s`.
 *
 * Both must stay as they are while it lasts.  It is in scratch memory.
 */
UNITY_STATIC pat_search *pat_search_new(const char *pat, const char *s,
                                        size_t n) {
    pat_search *f = arena_alloc(&scratch, sizeof *f);
    f->m = matcher_new(pat, s, n);
    posset *all = set_of(&f->m, NOWHERE);
    f->starts = set_get(&f->m);
    run_seq(&f->m, f->m.pat, all, f->starts, true);
    set_put(&f->m, all);
    return f;
}

/**
 * @brief Find the first match that is not empty, and the longest there.
 * @param f    The search.
 * @param from Where to look from.
 * @param at   Receives where it starts.
 * @return Its length, or 0 if there is none.
 */
UNITY_STATIC size_t pat_search_next(pat_search *f, size_t from, size_t *at) {
    matcher *m = &f->m;
    for (size_t p = set_next(f->starts, from); p < m->n;
         p = set_next(f->starts, p + 1)) {
        posset *one = set_of(m, p);
        posset *to = set_get(m);
        run_seq(m, m->pat, one, to, false);
        size_t end = set_prev(to, m->n);
        set_put(m, to);
        set_put(m, one);
        if (end != NOWHERE && end > p) {
            *at = p;
            return end - p;
        }
    }
    return 0;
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
    if (!has_extglob(pat, strlen(pat)))
        return match_plain(pat, s, send);
    arena_marker mark = arena_mark(&scratch);
    size_t n = (size_t)(send - s);
    matcher m = matcher_new(pat, s, n);
    posset *to = set_get(&m);
    run_seq(&m, m.pat, set_of(&m, 0), to, false);
    bool ok = set_prev(to, n) == n;
    arena_release(&scratch, mark);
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
