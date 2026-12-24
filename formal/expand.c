/**
 * @file expand.c
 * @brief Proofs about src/expand.c: literal substring search, fast literal
 *        trimming, and ${x:off:len} substring bounds.
 */
#include "proof.h"

/* ESBMC's VFS provides stdio.h, while host glibc pwd.h pulls in a conflicting
 * FILE typedef. expand.c only references struct passwd inside unused
 * expand_tilde(). */
#define _PWD_H 1
struct passwd {
    char *pw_dir;
};
struct passwd *getpwnam(const char *);

#include "../src/expand.c"

void sh_error(const char *fmt, ...) {
    (void)fmt;
    ASSUME(0);
}

void check_find_first_last(void) {
    char s[7];
    char lit[5];
    size_t n = nondet_size_t();
    size_t ll = nondet_size_t();
    ASSUME(n <= 6 && ll <= 4);
    for (size_t i = 0; i < n; i++)
        s[i] = nondet_char();
    for (size_t i = 0; i < ll; i++)
        lit[i] = nondet_char();

    size_t first = find_first(s, n, lit, ll);
    size_t last = find_last(s, n, lit, ll);

    if (ll == 0) {
        PROVE(first == 0 && last == n, "empty needle matches edges");
        REACH("empty needle");
    } else if (first <= n) {
        PROVE(first + ll <= n, "first match fits inside haystack");
        PROVE(last <= n && last >= first && last + ll <= n,
              "last match fits and follows first");
        for (size_t k = 0; k < ll; k++) {
            PROVE(s[first + k] == lit[k], "first match equals needle");
            PROVE(s[last + k] == lit[k], "last match equals needle");
        }
        REACH("found");
    } else {
        PROVE(first == n + 1 && last == n + 1, "absent returns n + 1");
        REACH("absent");
    }
}

void check_trim_literal(void) {
    char val[7];
    char pat[6];
    any_string(val, sizeof val);
    any_string(pat, sizeof pat);
    size_t n = strlen(val);

    static const param_op ops[] = {PS_TRIML, PS_TRIMLL, PS_TRIMR, PS_TRIMRR};
    unsigned oi = nondet_uint();
    ASSUME(oi < ARRAY_LEN(ops));

    size_t out_len = 0;
    bool done = false;
    const char *r = trim_literal(val, n, pat, ops[oi], &out_len, &done);
    if (done) {
        PROVE(SAME_OBJECT(r, val) && r >= val && r <= val + n,
              "returned pointer stays within val");
        PROVE(out_len <= n - (size_t)(r - val),
              "returned length fits within val");
        REACH("handled");
    } else {
        REACH("deferred");
    }
}

void check_substr_bounds(void) {
    size_t n = nondet_size_t();
    ASSUME(n <= 16);
    bool allow_neg_len = nondet_bool();
    bool has_len = nondet_bool();
    intmax_t off = nondet_intmax_t();
    intmax_t l = nondet_intmax_t();

    size_t from = 999;
    size_t count = 999;
    substr_range(n, off, has_len, l, allow_neg_len, "x", &from, &count);
    PROVE(from <= n && count <= n - from, "slice lies within value");
    if (count > 0)
        REACH("non-empty slice");
    else
        REACH("empty slice");
}
