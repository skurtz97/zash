/**
 * @file cbmc_pattern.c
 * @brief CBMC bounded model checking harness for src/pattern.c (pat_match).
 *
 * Proves absence of out-of-bounds reads, null dereferences, and undefined
 * behaviour in shell glob and character-class matching over arbitrary
 * symbolic patterns and input strings.
 */
#include "cbmc_compat.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>

#include "../src/expand.h"
#include "../src/shell.h"

#ifdef __CPROVER__
char nondet_char(void);
size_t nondet_size_t(void);

/* CBMC 5.95's built-in library leaves memchr() unmodeled. */
void *memchr(const void *s, int c, size_t n) {
    const unsigned char *p = s;
    for (size_t i = 0; i < n; i++) {
        if (p[i] == (unsigned char)c)
            return (void *)(p + i);
    }
    return nullptr;
}
#endif

/* Minimal stubs for standalone verification of pattern.c. */
options opt;
arena scratch;
uintptr_t stack_base;
size_t stack_budget = (size_t)1 << 20;

void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    __CPROVER_assume(p != nullptr);
    return p;
}

void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    __CPROVER_assume(q != nullptr);
    return q;
}

char *arena_strndup(arena *a, const char *s, size_t n) {
    (void)a;
    (void)s;
    (void)n;
    abort();
}

void sb_reserve(strbuf *sb, size_t need) {
    (void)sb;
    (void)need;
    abort();
}

void sb_puts(strbuf *sb, const char *s) {
    (void)sb;
    (void)s;
    abort();
}

int main(void) {
    /* 1. Arbitrary 0..3-byte symbolic pattern vs. symbolic string. */
    char pat[4];
    char s[4];
    size_t plen = nondet_size_t();
    size_t slen = nondet_size_t();
    __CPROVER_assume(plen < sizeof pat);
    __CPROVER_assume(slen < sizeof s);

    for (size_t i = 0; i < plen; i++) {
        pat[i] = nondet_char();
        /* Exclude '(' here so extglob mutual recursion doesn't blow up symex;
         * extglob paths are verified directly below on symbolic subjects. */
        __CPROVER_assume(pat[i] != '\0' && pat[i] != '(');
    }
    pat[plen] = '\0';

    for (size_t i = 0; i < slen; i++) {
        s[i] = nondet_char();
        __CPROVER_assume(s[i] != '\0');
    }
    s[slen] = '\0';

    (void)pat_match(pat, s, s + slen);

    /* 2. Extended glob and POSIX character class paths on symbolic input. */
    (void)pat_match("+(a|b)", s, s + slen);
    if (slen >= 1)
        (void)pat_match("[[:alpha:]]", s, s + 1);
    return 0;
}
