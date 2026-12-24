/**
 * @file vector.c
 * @brief Equivalence proofs for the portable scalar helpers in src/vector.h.
 */
#include "proof.h"

#include "../src/vector.h"

static size_t ref_find_any4(const char *s, size_t n, unsigned char c0,
                            unsigned char c1, unsigned char c2,
                            unsigned char c3) {
    size_t i = 0;
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        if (c == c0 || c == c1 || c == c2 || c == c3)
            return i;
        i++;
    }
    return n;
}

static size_t ref_find_set16(const char *s, size_t n,
                             const unsigned char set[static 16], bool stop0) {
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (stop0 && !c)
            return i;
        for (size_t j = 0; j < 16; j++) {
            if (set[j] == c)
                return i;
        }
    }
    return n;
}

void check_vec_find(void) {
    char s[6];
    for (size_t i = 0; i < sizeof s; i++)
        s[i] = nondet_char();
    size_t n = nondet_size_t();
    ASSUME(n <= sizeof s);
    unsigned char c0 = (unsigned char)nondet_char();
    unsigned char c1 = (unsigned char)nondet_char();
    unsigned char c2 = (unsigned char)nondet_char();
    unsigned char c3 = (unsigned char)nondet_char();
    size_t got = simd_find_any4(s, n, c0, c1, c2, c3);
    PROVE(got == ref_find_any4(s, n, c0, c1, c2, c3), "find_any4 matches");
    PROVE(simd_has_any4(s, n, c0, c1, c2, c3) == (got < n),
          "has_any4 agrees with find_any4");
    if (got < n)
        REACH("found");
    else
        REACH("not found");
}

void check_vec_find_set16(void) {
    char s[5];
    unsigned char set[16];
    for (size_t i = 0; i < sizeof s; i++)
        s[i] = nondet_char();
    for (size_t i = 0; i < sizeof set; i++)
        set[i] = (unsigned char)nondet_char();
    size_t n = nondet_size_t();
    ASSUME(n <= sizeof s);
    size_t g1 = simd_find_set16(s, n, set);
    size_t g2 = simd_find_set16_or_0(s, n, set);
    PROVE(g1 == ref_find_set16(s, n, set, false), "find_set16 matches");
    PROVE(g2 == ref_find_set16(s, n, set, true), "find_set16_or_0 matches");
    if (g2 < g1)
        REACH("stopped on NUL");
    else
        REACH("same stop");
}

void check_vec_has_pair(void) {
    unsigned char buf[6];
    for (size_t i = 0; i < sizeof buf; i++)
        buf[i] = (unsigned char)nondet_char();
    size_t n = nondet_size_t();
    ASSUME(n <= sizeof buf);
    unsigned char a = (unsigned char)nondet_char();
    unsigned char b = (unsigned char)nondet_char();
    bool fa = false, fb = false;
    simd_has_pair(buf, n, a, b, &fa, &fb);
    bool ra = false, rb = false;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] == a)
            ra = true;
        if (buf[i] == b)
            rb = true;
    }
    PROVE(fa == ra && fb == rb, "has_pair matches");
    if (fa && fb)
        REACH("both found");
    else
        REACH("not both");
}

void check_vec_memeq_case(void) {
    char a[6];
    char b[6];
    char out[6];
    for (size_t i = 0; i < sizeof a; i++) {
        a[i] = nondet_char();
        b[i] = nondet_char();
    }
    size_t n = nondet_size_t();
    ASSUME(n <= sizeof a);
    bool eq = simd_memeq(a, b, n);
    bool req = true;
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i])
            req = false;
    }
    PROVE(eq == req, "memeq matches");

    simd_ascii_upper(out, a, n);
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)a[i];
        unsigned char w = (c >= 'a' && c <= 'z') ? (unsigned char)(c - 32) : c;
        PROVE((unsigned char)out[i] == w, "ascii_upper matches");
    }
    simd_ascii_lower(out, a, n);
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)a[i];
        unsigned char w = (c >= 'A' && c <= 'Z') ? (unsigned char)(c + 32) : c;
        PROVE((unsigned char)out[i] == w, "ascii_lower matches");
    }
    if (eq)
        REACH("equal");
    else
        REACH("different");
}

void check_vec_memmem(void) {
    unsigned char h[6];
    unsigned char nd[3];
    for (size_t i = 0; i < sizeof h; i++)
        h[i] = (unsigned char)nondet_char();
    for (size_t i = 0; i < sizeof nd; i++)
        nd[i] = (unsigned char)nondet_char();
    size_t hlen = nondet_size_t();
    size_t nlen = nondet_size_t();
    ASSUME(hlen <= sizeof h && nlen <= sizeof nd);
    const unsigned char *got = simd_memmem(h, hlen, nd, nlen);
    const unsigned char *want = nullptr;
    if (!nlen) {
        want = h;
    } else if (hlen >= nlen) {
        for (size_t i = 0; i + nlen <= hlen; i++) {
            bool ok = true;
            for (size_t j = 0; j < nlen; j++) {
                if (h[i + j] != nd[j]) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                want = h + i;
                break;
            }
        }
    }
    PROVE(got == want, "memmem matches reference");
    if (got && nlen > 1)
        REACH("multi-byte match");
    else
        REACH("other");
}
