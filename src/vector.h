/**
 * @file vector.h
 * @brief Generic SIMD string-scanning dispatch header.
 *
 * Selects the platform-specific vector backend at compile time:
 *   - IBM z/Architecture (`__MVS__ && __VEC__`): `zvector.h` (z15/z16/z17)
 *   - x86-64 (`__x86_64__ && __SSE4_2__`):       `x64vector.h` (v2/v3)
 *   - Fallback (generic / sanitizers / ESBMC):   portable scalar C below
 */
#ifndef ZASH_VECTOR_H
#define ZASH_VECTOR_H

#include <stddef.h>
#include <string.h>

#if defined(__MVS__) && defined(__VEC__)
#include "zvector.h"
#elif defined(__x86_64__) && defined(__SSE4_2__)
#include "x64vector.h"
#else

#define ZASH_HAS_ZVEC 0
#define ZASH_HAS_ZVEC_Z15 0
#define ZASH_HAS_ZVEC_Z16 0
#define ZASH_HAS_ZVEC_Z17 0
#define ZASH_HAS_X86_V2 0
#define ZASH_HAS_X86_V3 0
#define ZASH_SIMD_BACKEND "scalar"

/**
 * @brief Return the index of the first byte in `s[0..n-1]` equal to any of
 *        `c0..c3`, or `n` if none match.
 */
static inline size_t simd_find_any4(const char *s, size_t n, unsigned char c0,
                                    unsigned char c1, unsigned char c2,
                                    unsigned char c3) {
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == c0 || c == c1 || c == c2 || c == c3)
            return i;
    }
    return n;
}

/**
 * @brief Return the index of the first byte in `s[0..n-1]` equal to any of
 *        `c0..c7`, or `n` if none match.
 */
static inline size_t simd_find_any8(const char *s, size_t n, unsigned char c0,
                                    unsigned char c1, unsigned char c2,
                                    unsigned char c3, unsigned char c4,
                                    unsigned char c5, unsigned char c6,
                                    unsigned char c7) {
    for (size_t i = 0; i < n; i++) {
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
 */
static inline size_t simd_find_set16(const char *s, size_t n,
                                     const unsigned char set[static 16]) {
    for (size_t i = 0; i < n; i++) {
        if (memchr(set, (unsigned char)s[i], 16))
            return i;
    }
    return n;
}

/**
 * @brief Return the index of the first byte in `s[0..n-1]` that is NUL or
 *        occurs in the 16-byte table `set`, or `n` if none does.
 */
static inline size_t simd_find_set16_or_0(const char *s, size_t n,
                                          const unsigned char set[static 16]) {
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!c || memchr(set, c, 16))
            return i;
    }
    return n;
}

/**
 * @brief Copy `n` bytes from `src` to `dst`, uppercasing ASCII `a..z`.
 *        Safe when `dst == src`.
 */
static inline void simd_ascii_upper(char *dst, const char *src, size_t n) {
    static_assert('a' - 'A' == 0x20 && 'z' - 'a' == 25 && 'Z' - 'A' == 25);
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)src[i];
        if ((unsigned char)(c - (unsigned char)'a') <= 25)
            c ^= 0x20;
        dst[i] = (char)c;
    }
}

/**
 * @brief Copy `n` bytes from `src` to `dst`, lowercasing ASCII `A..Z`.
 *        Safe when `dst == src`.
 */
static inline void simd_ascii_lower(char *dst, const char *src, size_t n) {
    static_assert('a' - 'A' == 0x20 && 'z' - 'a' == 25 && 'Z' - 'A' == 25);
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)src[i];
        if ((unsigned char)(c - (unsigned char)'A') <= 25)
            c ^= 0x20;
        dst[i] = (char)c;
    }
}

/**
 * @brief Report whether bytes `a` and/or `b` occur anywhere in `buf[0..n-1]`.
 */
static inline void simd_has_pair(const unsigned char *buf, size_t n,
                                 unsigned char a, unsigned char b,
                                 bool *found_a, bool *found_b) {
    bool fa = false;
    bool fb = false;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] == a)
            fa = true;
        if (buf[i] == b)
            fb = true;
    }
    *found_a = fa;
    *found_b = fb;
}

/** @brief Portable fallback for `strlen`. */
static inline size_t simd_strlen(const char *s) {
    return strlen(s);
}

/** @brief Portable fallback for `strchr`. */
static inline const char *simd_strchr(const char *s, int c) {
    return strchr(s, c);
}

/** @brief Portable fallback for `strrchr`. */
static inline const char *simd_strrchr(const char *s, int c) {
    return strrchr(s, c);
}

/** @brief Portable fallback for `strcspn`. */
static inline size_t simd_strcspn(const char *s, const char *reject) {
    return strcspn(s, reject);
}

/** @brief Portable fallback for `strspn`. */
static inline size_t simd_strspn(const char *s, const char *accept) {
    return strspn(s, accept);
}

/** @brief Portable fallback for `memchr`. */
static inline const void *simd_memchr(const void *s, int c, size_t n) {
    return memchr(s, c, n);
}

/** @brief Portable fallback for bounded `memmem`. */
static inline const void *simd_memmem(const void *haystack, size_t hlen,
                                      const void *needle, size_t nlen) {
    const unsigned char *h = (const unsigned char *)haystack;
    const unsigned char *nd = (const unsigned char *)needle;
    if (!nlen)
        return haystack;
    if (nlen == 1)
        return memchr(haystack, nd[0], hlen);
    if (hlen < nlen)
        return nullptr;
    for (size_t i = 0; i + nlen <= hlen;) {
        const unsigned char *q = memchr(h + i, nd[0], hlen - i - nlen + 1);
        if (!q)
            return nullptr;
        if (memcmp(q, nd, nlen) == 0)
            return q;
        i = (size_t)(q - h) + 1;
    }
    return nullptr;
}

/** @brief Portable fallback for `strstr`. */
static inline const char *simd_strstr(const char *haystack,
                                      const char *needle) {
    return strstr(haystack, needle);
}

/** @brief Portable fallback for `strcmp`. */
static inline int simd_strcmp(const char *a, const char *b) {
    return strcmp(a, b);
}

/** @brief Portable fallback for `strncmp`. */
static inline int simd_strncmp(const char *a, const char *b, size_t n) {
    return strncmp(a, b, n);
}

#endif

#if !ZASH_HAS_ZVEC
/** @brief Copy `n` bytes, 1 or more, that do not overlap. */
static inline void simd_copy(char *d, const char *s, size_t n) {
    /* The analyzer takes sb_put() here for a builder without a buffer, whose
     * `cap` of 0 no `n` is under. */
    memcpy(d, s, n); // NOLINT(clang-analyzer-core.NonNullParamChecker): above
}

/** @brief Set `n` bytes, 1 or more, to `c`. */
static inline void simd_fill(char *d, char c, size_t n) {
    memset(d, c, n);
}

/** @brief Return true if the `n` bytes at `a` and `b` are equal. */
static inline bool simd_memeq(const void *a, const void *b, size_t n) {
    return !n || memcmp(a, b, n) == 0;
}
#endif

/**
 * @brief Return true if `s[0..n-1]` contains any of `c0..c3`.
 */
static inline bool simd_has_any4(const char *s, size_t n, unsigned char c0,
                                 unsigned char c1, unsigned char c2,
                                 unsigned char c3) {
    return simd_find_any4(s, n, c0, c1, c2, c3) < n;
}

/**
 * @brief Locate the first byte in `s` that appears in `accept`, or `nullptr`.
 */
static inline const char *simd_strpbrk(const char *s, const char *accept) {
    size_t n = simd_strcspn(s, accept);
    return s[n] ? s + n : nullptr;
}

#endif
