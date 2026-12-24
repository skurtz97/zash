/**
 * @file x64vector.h
 * @brief x86-64 SIMD backend (v2 SSE4.2 and v3 AVX2) for `vector.h`.
 *
 * Accelerates multi-byte shell scanning (`simd_find_any4`, `simd_find_any8`,
 * `simd_find_set16`, `simd_has_pair`) using AVX2 32-byte vectors when
 * `__AVX2__` (`-march=x86-64-v3`) is enabled and SSE4.2 `PCMPESTRI`
 * (`_mm_cmpestri`) 16-byte vectors when `__SSE4_2__` (`-march=x86-64-v2`) is
 * enabled.  Standard C string primitives delegate to glibc's IFUNC-dispatched
 * AVX2/AVX-512 implementations rather than overriding `<string.h>`.
 *
 * Included only via `vector.h` when `defined(__x86_64__) &&
 * defined(__SSE4_2__)`.
 */
#ifndef ZASH_X64VECTOR_H
#define ZASH_X64VECTOR_H

#include <immintrin.h>

#define ZASH_HAS_ZVEC 0
#define ZASH_HAS_ZVEC_Z15 0
#define ZASH_HAS_ZVEC_Z16 0
#define ZASH_HAS_ZVEC_Z17 0
#define ZASH_HAS_X86_V2 1

#if defined(__AVX2__)
#define ZASH_HAS_X86_V3 1
#define ZASH_SIMD_BACKEND "x86-64-v3"
#else
#define ZASH_HAS_X86_V3 0
#define ZASH_SIMD_BACKEND "x86-64-v2"
#endif

/**
 * @brief Return the index of the first byte in `s[0..n-1]` equal to any of
 *        `c0..c3`, or `n` if none match.
 */
static inline size_t simd_find_any4(const char *s, size_t n, unsigned char c0,
                                    unsigned char c1, unsigned char c2,
                                    unsigned char c3) {
    size_t i = 0;
#if ZASH_HAS_X86_V3
    if (n >= 32) {
        const __m256i v0 = _mm256_set1_epi8((char)c0);
        const __m256i v1 = _mm256_set1_epi8((char)c1);
        const __m256i v2 = _mm256_set1_epi8((char)c2);
        const __m256i v3 = _mm256_set1_epi8((char)c3);
        for (; i + 32 <= n; i += 32) {
            __m256i chunk = _mm256_loadu_si256((const __m256i *)(s + i));
            __m256i m01 = _mm256_or_si256(_mm256_cmpeq_epi8(chunk, v0),
                                          _mm256_cmpeq_epi8(chunk, v1));
            __m256i m23 = _mm256_or_si256(_mm256_cmpeq_epi8(chunk, v2),
                                          _mm256_cmpeq_epi8(chunk, v3));
            unsigned mask =
                (unsigned)_mm256_movemask_epi8(_mm256_or_si256(m01, m23));
            if (mask)
                return i + (size_t)__builtin_ctz(mask);
        }
    }
#endif
    if (i + 16 <= n) {
        const __m128i needles =
            _mm_setr_epi8((char)c0, (char)c1, (char)c2, (char)c3, 0, 0, 0, 0, 0,
                          0, 0, 0, 0, 0, 0, 0);
        for (; i + 16 <= n; i += 16) {
            __m128i chunk = _mm_loadu_si128((const __m128i *)(s + i));
            int idx = _mm_cmpestri(needles, 4, chunk, 16,
                                   _SIDD_UBYTE_OPS | _SIDD_CMP_EQUAL_ANY |
                                       _SIDD_LEAST_SIGNIFICANT);
            if (idx < 16)
                return i + (size_t)idx;
        }
    }
    for (; i < n; i++) {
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
    size_t i = 0;
    if (n >= 16) {
        const __m128i needles =
            _mm_setr_epi8((char)c0, (char)c1, (char)c2, (char)c3, (char)c4,
                          (char)c5, (char)c6, (char)c7, 0, 0, 0, 0, 0, 0, 0, 0);
        for (; i + 16 <= n; i += 16) {
            __m128i chunk = _mm_loadu_si128((const __m128i *)(s + i));
            int idx = _mm_cmpestri(needles, 8, chunk, 16,
                                   _SIDD_UBYTE_OPS | _SIDD_CMP_EQUAL_ANY |
                                       _SIDD_LEAST_SIGNIFICANT);
            if (idx < 16)
                return i + (size_t)idx;
        }
    }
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
 */
static inline size_t simd_find_set16(const char *s, size_t n,
                                     const unsigned char set[static 16]) {
    size_t i = 0;
    if (n >= 16) {
        const __m128i needles = _mm_loadu_si128((const __m128i *)set);
        for (; i + 16 <= n; i += 16) {
            __m128i chunk = _mm_loadu_si128((const __m128i *)(s + i));
            int idx = _mm_cmpestri(needles, 16, chunk, 16,
                                   _SIDD_UBYTE_OPS | _SIDD_CMP_EQUAL_ANY |
                                       _SIDD_LEAST_SIGNIFICANT);
            if (idx < 16)
                return i + (size_t)idx;
        }
    }
    for (; i < n; i++) {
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
    size_t i = 0;
    if (n >= 16) {
        const __m128i needles = _mm_loadu_si128((const __m128i *)set);
        const __m128i zero = _mm_setzero_si128();
        for (; i + 16 <= n; i += 16) {
            __m128i chunk = _mm_loadu_si128((const __m128i *)(s + i));
            int idx = _mm_cmpestri(needles, 16, chunk, 16,
                                   _SIDD_UBYTE_OPS | _SIDD_CMP_EQUAL_ANY |
                                       _SIDD_LEAST_SIGNIFICANT);
            unsigned zmask =
                (unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(chunk, zero));
            if (zmask) {
                int zidx = __builtin_ctz(zmask);
                if (zidx < idx)
                    idx = zidx;
            }
            if (idx < 16)
                return i + (size_t)idx;
        }
    }
    for (; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!c || memchr(set, c, 16))
            return i;
    }
    return n;
}

/**
 * @brief Convert ASCII letters in `src[0..n-1]` to `dst[0..n-1]`, flipping
 *        bit 0x20 for bytes in `[base, base + 25]`.  Safe when `dst == src`.
 */
static inline void x64_ascii_case(char *dst, const char *src, size_t n,
                                  unsigned char base) {
    static_assert('a' - 'A' == 0x20 && 'z' - 'a' == 25 && 'Z' - 'A' == 25);
    size_t i = 0;
    if (n >= 16) {
        const __m128i bias = _mm_set1_epi8((char)(base ^ 0x80));
        const __m128i limit = _mm_set1_epi8((char)(-128 + 26));
        const __m128i bit = _mm_set1_epi8(0x20);
        for (; i + 16 <= n; i += 16) {
            __m128i c = _mm_loadu_si128((const __m128i *)(src + i));
            __m128i m = _mm_cmpgt_epi8(limit, _mm_sub_epi8(c, bias));
            _mm_storeu_si128((__m128i *)(dst + i),
                             _mm_xor_si128(c, _mm_and_si128(m, bit)));
        }
    }
    for (; i < n; i++) {
        unsigned char c = (unsigned char)src[i];
        if ((unsigned char)(c - base) <= 25)
            c ^= 0x20;
        dst[i] = (char)c;
    }
}

/**
 * @brief Copy `n` bytes from `src` to `dst`, uppercasing ASCII `a..z`.
 *        Safe when `dst == src`.
 */
static inline void simd_ascii_upper(char *dst, const char *src, size_t n) {
    x64_ascii_case(dst, src, n, (unsigned char)'a');
}

/**
 * @brief Copy `n` bytes from `src` to `dst`, lowercasing ASCII `A..Z`.
 *        Safe when `dst == src`.
 */
static inline void simd_ascii_lower(char *dst, const char *src, size_t n) {
    x64_ascii_case(dst, src, n, (unsigned char)'A');
}

/**
 * @brief Report whether bytes `a` and/or `b` occur anywhere in `buf[0..n-1]`.
 */
static inline void simd_has_pair(const unsigned char *buf, size_t n,
                                 unsigned char a, unsigned char b,
                                 bool *found_a, bool *found_b) {
    bool fa = false;
    bool fb = false;
    size_t i = 0;
#if ZASH_HAS_X86_V3
    if (n >= 32) {
        const __m256i va = _mm256_set1_epi8((char)a);
        const __m256i vb = _mm256_set1_epi8((char)b);
        __m256i acc_a = _mm256_setzero_si256();
        __m256i acc_b = _mm256_setzero_si256();
        for (; i + 32 <= n; i += 32) {
            __m256i chunk = _mm256_loadu_si256((const __m256i *)(buf + i));
            acc_a = _mm256_or_si256(acc_a, _mm256_cmpeq_epi8(chunk, va));
            acc_b = _mm256_or_si256(acc_b, _mm256_cmpeq_epi8(chunk, vb));
        }
        fa = _mm256_movemask_epi8(acc_a) != 0;
        fb = _mm256_movemask_epi8(acc_b) != 0;
    }
#endif
    if (i + 16 <= n) {
        const __m128i va = _mm_set1_epi8((char)a);
        const __m128i vb = _mm_set1_epi8((char)b);
        __m128i acc_a = _mm_setzero_si128();
        __m128i acc_b = _mm_setzero_si128();
        for (; i + 16 <= n; i += 16) {
            __m128i chunk = _mm_loadu_si128((const __m128i *)(buf + i));
            acc_a = _mm_or_si128(acc_a, _mm_cmpeq_epi8(chunk, va));
            acc_b = _mm_or_si128(acc_b, _mm_cmpeq_epi8(chunk, vb));
        }
        if (_mm_movemask_epi8(acc_a) != 0)
            fa = true;
        if (_mm_movemask_epi8(acc_b) != 0)
            fb = true;
    }
    for (; i < n; i++) {
        if (buf[i] == a)
            fa = true;
        if (buf[i] == b)
            fb = true;
    }
    *found_a = fa;
    *found_b = fb;
}

/** @brief Delegate `strlen` to glibc's IFUNC-dispatched SIMD implementation. */
static inline size_t simd_strlen(const char *s) {
    return strlen(s);
}

/** @brief Delegate `strchr` to glibc's IFUNC-dispatched SIMD implementation. */
static inline const char *simd_strchr(const char *s, int c) {
    return strchr(s, c);
}

/** @brief Delegate `strrchr` to glibc's IFUNC-dispatched SIMD implementation.
 */
static inline const char *simd_strrchr(const char *s, int c) {
    return strrchr(s, c);
}

/** @brief Delegate `strcspn` to glibc's IFUNC-dispatched SIMD implementation.
 */
static inline size_t simd_strcspn(const char *s, const char *reject) {
    return strcspn(s, reject);
}

/** @brief Delegate `strspn` to glibc's IFUNC-dispatched SIMD implementation. */
static inline size_t simd_strspn(const char *s, const char *accept) {
    return strspn(s, accept);
}

/** @brief Delegate `memchr` to glibc's IFUNC-dispatched SIMD implementation. */
static inline const void *simd_memchr(const void *s, int c, size_t n) {
    return memchr(s, c, n);
}

/** @brief Bounded substring search using glibc's SIMD `memchr` + `memcmp`. */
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

/** @brief Delegate `strstr` to glibc's IFUNC-dispatched SIMD implementation. */
static inline const char *simd_strstr(const char *haystack,
                                      const char *needle) {
    return strstr(haystack, needle);
}

/** @brief Delegate `strcmp` to glibc's IFUNC-dispatched SIMD implementation. */
static inline int simd_strcmp(const char *a, const char *b) {
    return strcmp(a, b);
}

/** @brief Delegate `strncmp` to glibc's IFUNC-dispatched SIMD implementation.
 */
static inline int simd_strncmp(const char *a, const char *b, size_t n) {
    return strncmp(a, b, n);
}

#endif
