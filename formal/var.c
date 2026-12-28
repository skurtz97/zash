/**
 * @file var.c
 * @brief Proofs about src/var.c: base-N integer formatting (fmt_int_base)
 *        and field justification/padding (fit_value).
 */
#include "proof.h"

#include "../src/var.c"

arena scratch;

static char fake_heap[128];
static size_t fake_used;

void *arena_alloc(arena *a, size_t n) {
    (void)a;
    PROVE(n <= sizeof fake_heap - fake_used, "arena_alloc fits");
    void *p = fake_heap + fake_used;
    fake_used += n;
    return p;
}

void sb_reserve(strbuf *b, size_t extra) {
    if (!b->cap) {
        b->s = fake_heap + fake_used;
        b->cap = sizeof fake_heap - fake_used;
        fake_used += b->cap;
    }
    PROVE(b->len + extra < b->cap, "strbuf fits");
}

void sb_put_slow(strbuf *b, const char *s, size_t n) {
    sb_reserve(b, n);
    for (size_t i = 0; i < n; i++)
        b->s[b->len++] = s[i];
}

void sb_puts(strbuf *b, const char *s) {
    sb_put(b, s, strlen(s));
}

char *fmt_int(intmax_t v, char buf[static INT_BUFSZ]) {
    char *p = buf + INT_BUFSZ - 1;
    *p = '\0';
    uintmax_t u = v < 0 ? (uintmax_t)0 - (uintmax_t)v : (uintmax_t)v;
    do {
        *--p = (char)('0' + (u % 10u));
        u /= 10u;
    } while (u);
    if (v < 0)
        *--p = '-';
    return p;
}

static void check_base_one(intmax_t n, int base) {
    fake_used = 0;
    const char *res = fmt_int_base(n, base);
    PROVE(res != nullptr, "non-null result");
    PROVE((res[0] == '-') == (n < 0), "leading minus iff negative");
    const char *hash = strchr(res, '#');
    PROVE(hash != nullptr && hash[1] != '\0', "contains base#digits");
}

void check_fmt_int_base(void) {
    /*
     * Constant base arguments let ESBMC constant-fold the 64-bit division
     * inside fmt_int_base(), proving all 64-bit extremes (including INTMAX_MIN
     * in base 2, the 64-digit worst case) and arbitrary symbolic inputs in
     * seconds.
     */
    check_base_one(INTMAX_MIN, 2);
    check_base_one(INTMAX_MAX, 2);
    check_base_one(0, 2);
    check_base_one(INTMAX_MIN, 10);
    check_base_one(INTMAX_MAX, 36);
    check_base_one(INTMAX_MIN, 64);

    intmax_t n = nondet_intmax_t();
    check_base_one(n, 16);
    check_base_one(n, 64);

    REACH("min base 2");
    if (n == 0)
        REACH("zero");
    if (n < 0)
        REACH("negative");
    if (n > 0)
        REACH("positive");
}

void check_fit_value(void) {
    fake_used = 0;
    char val[8];
    any_string(val, sizeof val);
    var v = {};
    unsigned f = nondet_uint();
    if (f & 1u)
        v.flags |= V_LJUST;
    if (f & 2u)
        v.flags |= V_RJUST;
    if (f & 4u)
        v.flags |= V_ZFILL;
    v.width = nondet_int();
    ASSUME(v.width >= 0 && v.width <= 10);

    bool auto_w = v.width == 0;
    const char *res = fit_value(&v, val);
    PROVE(v.width >= 0 && v.width <= 10, "width stays bounded");
    PROVE(res[v.width] == '\0', "NUL terminated at width");
    PROVE(strlen(res) == (size_t)v.width, "exact formatted length");
    REACH("the end");
    if (auto_w)
        REACH("auto width");
    if ((v.flags & V_LJUST) && v.width > 0)
        REACH("ljust");
    if (!(v.flags & V_LJUST) && (v.flags & V_ZFILL) && v.width > 0)
        REACH("rjust zfill");
}
