/**
 * @file sys_zos.c
 * @brief Proof about src/sys_zos.c: a size in LE's STACK64 option.
 */
#include "proof.h"

#include "../src/sys_zos.c"

/** @brief What `n` bytes of `s` say, by the book; 0 if it does not fit. */
static size_t exact_size(const char *s, size_t n) {
    size_t v = 0;
    size_t i = 0;
    for (; i < n && s[i] >= '0' && s[i] <= '9'; i++) {
        /* SIZE_MAX is 18446744073709551615. */
        if (v > SIZE_MAX / 10 || (v == SIZE_MAX / 10 && s[i] > '5'))
            return 0;
        v = v * 10 + (size_t)(s[i] - '0');
    }
    if (i == 0)
        return 0;
    if (i == n)
        return v;
    int unit = 0;
    if (s[i] == 'K' || s[i] == 'k')
        unit = 10;
    else if (s[i] == 'M' || s[i] == 'm')
        unit = 20;
    else if (s[i] == 'G' || s[i] == 'g')
        unit = 30;
    if (!unit || i + 1 != n || v << unit >> unit != v)
        return 0;
    return v << unit;
}

void check_le_size(void) {
    char s[24];
    any_string(s, sizeof s);
    size_t n = nondet_size_t();
    ASSUME(n < sizeof s);
    size_t size = le_size(s, s + n);
    /* It may give up a little early, but it never makes a size up. */
    PROVE(size == 0 || size == exact_size(s, n), "the size is right or 0");
    REACH("the end");
    if (size > (size_t)1 << 60)
        REACH("a huge size");
}
