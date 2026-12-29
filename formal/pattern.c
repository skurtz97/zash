/**
 * @file pattern.c
 * @brief Proofs about src/pattern.c: bracket expressions, extended-glob
 *        balancing, and metacharacter scanning on arbitrary input.
 */
#include "proof.h"

#define __builtin_frame_address(x) ((void *)0)

#include "../src/pattern.c"

options opt;
arena scratch;
uintptr_t stack_base = 0;
size_t stack_budget = 1024;

void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    ASSUME(p != nullptr);
    return p;
}

void check_in_class(void) {
    char name[8];
    any_string(name, sizeof name);
    size_t len = strlen(name);
    unsigned char c = (unsigned char)nondet_char();
    if (in_class(name, len, c))
        REACH("in class");
    else
        REACH("not in class");
}

void check_match_bracket(void) {
    char p[7];
    any_string(p, sizeof p);
    p[0] = '[';
    /* Named classes `[[:...:]]` are proved separately in check_in_class(). */
    for (size_t i = 1; i + 1 < sizeof p; i++)
        ASSUME(!(p[i] == '[' && p[i + 1] == ':'));
    size_t len = strlen(p);
    unsigned char c = (unsigned char)nondet_char();
    const char *end = nullptr;
    int r = match_bracket(p, &end, c);
    PROVE(r == -1 || r == 0 || r == 1, "valid return code");
    if (r != -1) {
        PROVE(SAME_OBJECT(end, p) && end > p + 1 && end <= p + len,
              "end pointer stays in the pattern");
        PROVE(end[-1] == ']', "ends right after closing bracket");
    }
    if (r == 1)
        REACH("matched");
    else if (r == 0)
        REACH("not matched");
    else
        REACH("malformed");
}

void check_find_extglob_end(void) {
    char p[6];
    for (size_t i = 0; i < sizeof p; i++)
        p[i] = nondet_char();
    size_t len = nondet_size_t();
    ASSUME(len >= 1 && len <= sizeof p);
    p[0] = '(';
    const char *end = find_extglob_end(p, p + len);
    if (end) {
        PROVE(SAME_OBJECT(end, p) && end > p && end < p + len,
              "closing paren lies inside the pattern");
        PROVE(*end == ')', "points at closing paren");
        REACH("balanced");
    } else {
        REACH("unbalanced");
    }
}

void check_has_meta(void) {
    char s[10];
    for (size_t i = 0; i < sizeof s; i++)
        s[i] = nondet_char();
    size_t n = nondet_size_t();
    ASSUME(n <= sizeof s);
    if (has_meta(s, n))
        REACH("meta");
    else
        REACH("literal");
}

/** @brief A set of the positions 0 to 127, with storage for its words. */
typedef union small_set {
    posset t;
    unsigned char room[sizeof(posset) + 2 * sizeof(uint64_t)];
} small_set;

/** @brief Is `p` a member? */
static bool has(const posset *t, size_t p) {
    return p / 64 >= t->lo && p / 64 < t->hi && (t->w[p / 64] >> p % 64 & 1);
}

/** @brief Make `t` any set, with any words of it in use. */
static void any_set(posset *t) {
    t->lo = nondet_size_t();
    t->hi = nondet_size_t();
    ASSUME(t->lo <= t->hi && t->hi <= 2);
}

void check_posset_add(void) {
    small_set a;
    small_set b;
    any_set(&a.t);
    any_set(&b.t);
    size_t from = nondet_size_t();
    size_t to = nondet_size_t();
    size_t q = nondet_size_t(); /* any position, to look at */
    ASSUME(from <= to && to < 128 && q < 128);
    bool in_a = has(&a.t, q);
    bool in_b = has(&b.t, q);
    if (nondet_bool()) {
        set_fill(&a.t, from, to);
        PROVE(has(&a.t, q) == (in_a || (q >= from && q <= to)),
              "fill adds the range and nothing else");
        REACH("fill");
    } else if (nondet_bool()) {
        set_add(&a.t, from);
        PROVE(has(&a.t, q) == (in_a || q == from), "add adds one");
        REACH("add");
    } else {
        set_or(&a.t, &b.t);
        PROVE(has(&a.t, q) == (in_a || in_b), "or is the union");
        REACH("or");
    }
    PROVE(a.t.lo <= a.t.hi && a.t.hi <= 2, "words in use stay in the set");
}

void check_posset_remove(void) {
    small_set a;
    small_set b;
    any_set(&a.t);
    any_set(&b.t);
    size_t p = nondet_size_t();
    size_t q = nondet_size_t();
    ASSUME(p < 128 && q < 128);
    bool in_a = has(&a.t, q);
    bool in_b = has(&b.t, q);
    if (nondet_bool()) {
        set_sub(&a.t, &b.t);
        PROVE(has(&a.t, q) == (in_a && !in_b), "sub is the difference");
        REACH("sub");
    } else {
        bool back = nondet_bool();
        set_keep(&a.t, &b.t, p, back);
        bool side = back ? q <= p : q >= p;
        PROVE(has(&a.t, q) == (in_a && (in_b || !side)),
              "keep looks at one side of p only");
        REACH("keep");
    }
}

void check_posset_scan(void) {
    small_set a;
    any_set(&a.t);
    size_t p = nondet_size_t();
    size_t q = nondet_size_t();
    ASSUME(p <= 128 && q < 128); /* p may be one past the last position */
    size_t up = set_next(&a.t, p);
    PROVE(up == NOWHERE || (up >= p && has(&a.t, up)), "next is a member");
    PROVE(!(has(&a.t, q) && q >= p) || up <= q, "next is the lowest");
    size_t down = set_prev(&a.t, p);
    PROVE(down == NOWHERE || (down <= p && has(&a.t, down)),
          "prev is a member");
    PROVE(!(has(&a.t, q) && q <= p) || (down != NOWHERE && down >= q),
          "prev is the highest");
    if (up == NOWHERE)
        REACH("no next");
    else if (down == NOWHERE)
        REACH("no prev");
    else
        REACH("both");
}

void check_has_extglob(void) {
    char p[8];
    for (size_t i = 0; i < sizeof p; i++)
        p[i] = nondet_char();
    size_t len = nondet_size_t();
    ASSUME(len <= sizeof p);

    bool h = has_extglob(p, len);

    bool ref = false;
    bool saw_esc = false;
    for (size_t i = 0; i + 1 < len; i++) {
        if (p[i] == '\\') {
            if (p[i + 1] == '(')
                saw_esc = true;
            i++;
        } else if (p[i + 1] == '(' &&
                   (p[i] == '?' || p[i] == '*' || p[i] == '+' || p[i] == '@' ||
                    p[i] == '!')) {
            ref = true;
            break;
        }
    }
    PROVE(h == ref, "has_extglob matches spec");
    if (h)
        REACH("extglob");
    else if (saw_esc)
        REACH("escaped");
    else
        REACH("plain");
}
