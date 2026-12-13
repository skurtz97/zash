/**
 * @file zvec.h
 * @brief IBM z/Architecture (z13-z15+) SIMD string-scanning helpers.
 *
 * Uses `<vecintrin.h>` Vector String Instructions (`VFAEB` / `VCEQB`) when
 * compiled with `-mzvector` (`__VEC__`) on z/OS, and falls back to identical
 * portable C loops everywhere else (Linux, ASan, UBSan, CBMC, fuzzers).
 *
 * All vector loads stay strictly within `[s, s + n)` (`i + 16 <= n`), so no
 * load can ever cross a 4 KB page boundary or trigger an S0C4 / ASan fault.
 */
#ifndef ZASH_ZVEC_H
#define ZASH_ZVEC_H

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#if defined(__MVS__) && defined(__VEC__)
#include <vecintrin.h>
#define ZASH_HAS_ZVEC 1
#else
#define ZASH_HAS_ZVEC 0
#endif

/**
 * @brief Return the index of the first byte in `s[0..n-1]` equal to any of
 *        `c0..c3`, or `n` if none match.
 */
static inline size_t zvec_find_any4(const char *s, size_t n, unsigned char c0,
                                    unsigned char c1, unsigned char c2,
                                    unsigned char c3) {
    size_t i = 0;
#if ZASH_HAS_ZVEC
    if (n >= 16) {
        const vector unsigned char needles = {
            c0, c1, c2, c3, c0, c1, c2, c3, c0, c1, c2, c3, c0, c1, c2, c3,
        };
        for (; i + 16 <= n; i += 16) {
            vector unsigned char chunk =
                vec_xl(0, (const unsigned char *)(s + i));
            vector unsigned char res = vec_find_any_eq_idx(chunk, needles);
            unsigned idx = vec_extract(res, 7);
            if (idx < 16)
                return i + idx;
        }
    }
#endif
    for (; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == c0 || c == c1 || c == c2 || c == c3)
            return i;
    }
    return n;
}

/**
 * @brief Return true if `s[0..n-1]` contains any of `c0..c3`.
 */
static inline bool zvec_has_any4(const char *s, size_t n, unsigned char c0,
                                 unsigned char c1, unsigned char c2,
                                 unsigned char c3) {
    return zvec_find_any4(s, n, c0, c1, c2, c3) < n;
}

/**
 * @brief Return the index of the first byte in `s[0..n-1]` equal to any of
 *        `c0..c7`, or `n` if none match.
 */
static inline size_t zvec_find_any8(const char *s, size_t n, unsigned char c0,
                                    unsigned char c1, unsigned char c2,
                                    unsigned char c3, unsigned char c4,
                                    unsigned char c5, unsigned char c6,
                                    unsigned char c7) {
    size_t i = 0;
#if ZASH_HAS_ZVEC
    if (n >= 16) {
        const vector unsigned char needles = {
            c0, c1, c2, c3, c4, c5, c6, c7, c0, c1, c2, c3, c4, c5, c6, c7,
        };
        for (; i + 16 <= n; i += 16) {
            vector unsigned char chunk =
                vec_xl(0, (const unsigned char *)(s + i));
            vector unsigned char res = vec_find_any_eq_idx(chunk, needles);
            unsigned idx = vec_extract(res, 7);
            if (idx < 16)
                return i + idx;
        }
    }
#endif
    for (; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == c0 || c == c1 || c == c2 || c == c3 || c == c4 || c == c5 ||
            c == c6 || c == c7)
            return i;
    }
    return n;
}

/**
 * @brief Return the index of the first byte in `s[0..n-1]` that occurs in the
 *        16-byte table `set`, or `n` if none does.
 *
 * For sets of more than eight bytes; pad a shorter set by repeating one of
 * its members, never with NUL unless NUL is meant to match.
 */
static inline size_t zvec_find_set16(const char *s, size_t n,
                                     const unsigned char set[static 16]) {
    size_t i = 0;
#if ZASH_HAS_ZVEC
    if (n >= 16) {
        const vector unsigned char needles = vec_xl(0, set);
        for (; i + 16 <= n; i += 16) {
            vector unsigned char chunk =
                vec_xl(0, (const unsigned char *)(s + i));
            vector unsigned char res = vec_find_any_eq_idx(chunk, needles);
            unsigned idx = vec_extract(res, 7);
            if (idx < 16)
                return i + idx;
        }
    }
#endif
    for (; i < n; i++) {
        if (memchr(set, (unsigned char)s[i], 16))
            return i;
    }
    return n;
}

/**
 * @brief Report whether bytes `a` and/or `b` occur anywhere in `buf[0..n-1]`.
 *        Branchless 16-byte vector accumulation on z13-z15+.
 */
static inline void zvec_has_pair(const unsigned char *buf, size_t n,
                                 unsigned char a, unsigned char b,
                                 bool *found_a, bool *found_b) {
    bool fa = false;
    bool fb = false;
    size_t i = 0;
#if ZASH_HAS_ZVEC
    if (n >= 16) {
        const vector unsigned char va = vec_splats(a);
        const vector unsigned char vb = vec_splats(b);
        vector unsigned char acc_a = vec_splats((unsigned char)0);
        vector unsigned char acc_b = vec_splats((unsigned char)0);
        for (; i + 16 <= n; i += 16) {
            vector unsigned char chunk = vec_xl(0, buf + i);
            acc_a = vec_or(acc_a, (vector unsigned char)vec_cmpeq(chunk, va));
            acc_b = vec_or(acc_b, (vector unsigned char)vec_cmpeq(chunk, vb));
        }
        const vector unsigned char zero = vec_splats((unsigned char)0);
        fa = vec_any_ne(acc_a, zero) != 0;
        fb = vec_any_ne(acc_b, zero) != 0;
    }
#endif
    for (; i < n; i++) {
        if (buf[i] == a)
            fa = true;
        if (buf[i] == b)
            fb = true;
    }
    *found_a = fa;
    *found_b = fb;
}

#endif
