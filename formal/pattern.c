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

void check_memo(void) {
    char pbuf[2];
    char sbuf[2];
    memo.armed = true;
    memo.steps = MEMO_AFTER;
    memo.cap = 2;
    memo.used = 0;
    memo.pbase = pbuf;
    memo.sbase = sbuf;
    memo.slot = xmalloc(memo.cap * sizeof *memo.slot);
    memset(memo.slot, 0, memo.cap * sizeof *memo.slot);

    uint8_t k1 = nondet_bool() ? MEMO_GROUP : MEMO_PLUS;
    uint8_t k2 = nondet_bool() ? MEMO_GROUP : MEMO_PLUS;
    uint8_t k3 = MEMO_PLUS;
    size_t p1 = nondet_size_t();
    size_t pe1 = nondet_size_t();
    size_t s1 = nondet_size_t();
    size_t se1 = nondet_size_t();
    size_t p2 = nondet_size_t();
    size_t pe2 = nondet_size_t();
    size_t s2 = nondet_size_t();
    size_t se2 = nondet_size_t();
    size_t p3 = 0;
    size_t pe3 = 1;
    size_t s3 = 0;
    size_t se3 = 1;
    ASSUME(p1 <= pe1 && pe1 < sizeof pbuf);
    ASSUME(s1 <= se1 && se1 < sizeof sbuf);
    ASSUME(p2 <= pe2 && pe2 < sizeof pbuf);
    ASSUME(s2 <= se2 && se2 < sizeof sbuf);
    bool r1 = nondet_bool();
    bool r2 = nondet_bool();

    memo_put(k1, pbuf + p1, pbuf + pe1, sbuf + s1, sbuf + se1, r1);
    PROVE(memo_get(k1, pbuf + p1, pbuf + pe1, sbuf + s1, sbuf + se1) == (int)r1,
          "first entry found");

    memo_put(k2, pbuf + p2, pbuf + pe2, sbuf + s2, sbuf + se2, r2);
    PROVE(memo_get(k2, pbuf + p2, pbuf + pe2, sbuf + s2, sbuf + se2) == (int)r2,
          "second entry found");

    bool same12 =
        (k1 == k2 && p1 == p2 && pe1 == pe2 && s1 == s2 && se1 == se2);
    if (!same12) {
        PROVE(memo.cap == 4 && memo.used == 2, "memo_grow doubled capacity");
        PROVE(memo_get(k1, pbuf + p1, pbuf + pe1, sbuf + s1, sbuf + se1) ==
                  (int)r1,
              "first entry survives memo_grow");
        REACH("grown");
    } else {
        PROVE(memo.used == 1, "overwrite keeps used count");
        REACH("overwrite");
    }

    bool same13 =
        (k1 == k3 && p1 == p3 && pe1 == pe3 && s1 == s3 && se1 == se3);
    bool same23 =
        (k2 == k3 && p2 == p3 && pe2 == pe3 && s2 == s3 && se2 == se3);
    if (!same13 && !same23) {
        PROVE(memo_get(k3, pbuf + p3, pbuf + pe3, sbuf + s3, sbuf + se3) == -1,
              "absent key misses");
        REACH("miss");
    }

    free(memo.slot);
    memo.slot = nullptr;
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
