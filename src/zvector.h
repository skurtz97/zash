/**
 * @file zvector.h
 * @brief IBM z/Architecture (z15+) SIMD backend for `vector.h`.
 *
 * Uses `<vecintrin.h>` Vector String Instructions (`VLBB`, `LCBB`, `VFAEB`,
 * `VFENEB`, `VCEQB`, and z15 `VSTRS`).  Also overrides standard `<string.h>`
 * search/compare calls on z/OS to eliminate `CELQLIB` DLL calls (`BASR R7,R6`)
 * and millicoded `SRST`/`CLST` loops.
 *
 * Included only via `vector.h` when `defined(__MVS__) && defined(__VEC__)`.
 */
#ifndef ZASH_ZVECTOR_H
#define ZASH_ZVECTOR_H

#include <vecintrin.h>

#define ZASH_HAS_ZVEC 1

/* For the loops over strings of unknown length: few of them fill one vector,
 * and four copies of the loop at every call only take instruction cache. */
#define ZASH_NO_UNROLL _Pragma("clang loop unroll(disable)")

#define ZASH_HAS_X86_V2 0
#define ZASH_HAS_X86_V3 0

#if defined(__ARCH__) && __ARCH__ >= 13
#define ZASH_HAS_ZVEC_Z15 1 /* z15 (arch13): VEF2, VSTRS */
#else
#define ZASH_HAS_ZVEC_Z15 0
#endif
#if defined(__ARCH__) && __ARCH__ >= 14
#define ZASH_HAS_ZVEC_Z16 1 /* z16 (arch14) */
#else
#define ZASH_HAS_ZVEC_Z16 0
#endif
#if defined(__ARCH__) && __ARCH__ >= 15
#define ZASH_HAS_ZVEC_Z17 1 /* z17 (arch15): VEF3, VEVAL */
#else
#define ZASH_HAS_ZVEC_Z17 0
#endif

#if ZASH_HAS_ZVEC_Z17
#define ZASH_SIMD_BACKEND "zos-z17"
#elif ZASH_HAS_ZVEC_Z16
#define ZASH_SIMD_BACKEND "zos-z16"
#elif ZASH_HAS_ZVEC_Z15
#define ZASH_SIMD_BACKEND "zos-z15"
#else
#define ZASH_SIMD_BACKEND "zos-zvec"
#endif

/**
 * @brief Return the index of the first byte in `s[0..n-1]` equal to any of
 *        `c0..c3`, or `n` if none match.
 */
static inline size_t simd_find_any4(const char *s, size_t n, unsigned char c0,
                                    unsigned char c1, unsigned char c2,
                                    unsigned char c3) {
    size_t i = 0;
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
    for (; i < n; i++) {
        if ((memchr)(set, (unsigned char)s[i], 16))
            return i;
    }
    return n;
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
    for (; i < n; i++) {
        if (buf[i] == a)
            fa = true;
        if (buf[i] == b)
            fb = true;
    }
    *found_a = fa;
    *found_b = fb;
}

/**
 * @brief Copy `n` bytes, 1 or more, that do not overlap.
 *
 * Up to 16, the usual word, in one load and one store of that length; a
 * memcpy() of unknown length is a loop of MVC and an EXRL.
 */
static inline void simd_copy(char *d, const char *s, size_t n) {
    if (n <= 16)
        vec_store_len(vec_load_len((const unsigned char *)s, (unsigned)n - 1),
                      (unsigned char *)d, (unsigned)n - 1);
    else
        memcpy(d, s, n);
}

/**
 * @brief Return the length of NUL-terminated string `s` using `VLBB` + `VFAEB`.
 */
static inline size_t simd_strlen(const char *s) {
    /* A literal's length is known: this macro hides that from the compiler. */
    if (__builtin_constant_p(__builtin_strlen(s)))
        return __builtin_strlen(s);
    const vector unsigned char zero = vec_splats((unsigned char)0);
    const unsigned char *p = (const unsigned char *)s;
    ZASH_NO_UNROLL
    for (;;) {
        size_t avail = (size_t)__lcbb(p, 4096);
        vector unsigned char chunk = vec_load_bndry(p, 4096);
        vector unsigned char res = vec_find_any_eq_idx(chunk, zero);
        unsigned idx = vec_extract(res, 7);
        if (idx < avail)
            return (size_t)(p - (const unsigned char *)s) + idx;
        p += avail;
    }
}

/**
 * @brief Locate the first occurrence of `(unsigned char)c` in `s`.
 */
static inline const char *simd_strchr(const char *s, int c) {
    unsigned char uc = (unsigned char)c;
    const vector unsigned char needles = vec_splats(uc);
    const unsigned char *p = (const unsigned char *)s;
    ZASH_NO_UNROLL
    for (;;) {
        size_t avail = (size_t)__lcbb(p, 4096);
        vector unsigned char chunk = vec_load_bndry(p, 4096);
        vector unsigned char res = vec_find_any_eq_or_0_idx(chunk, needles);
        unsigned idx = vec_extract(res, 7);
        if (idx < avail) {
            if (p[idx] == uc)
                return (const char *)(p + idx);
            return nullptr;
        }
        p += avail;
    }
}

/**
 * @brief Return the length of the initial segment of `s` containing no byte
 *        from `reject`.
 */
static inline size_t simd_strcspn(const char *s, const char *reject) {
    unsigned char r0 = (unsigned char)reject[0];
    if (!r0)
        return simd_strlen(s);
    unsigned char set[16];
    size_t rlen = 0;
    while (rlen < 16 && reject[rlen]) {
        set[rlen] = (unsigned char)reject[rlen];
        rlen++;
    }
    if (rlen == 16 && reject[16])
        return (strcspn)(s, reject);
    for (size_t k = rlen; k < 16; k++)
        set[k] = r0;
    const vector unsigned char needles = vec_xl(0, set);
    const unsigned char *p = (const unsigned char *)s;
    ZASH_NO_UNROLL
    for (;;) {
        size_t avail = (size_t)__lcbb(p, 4096);
        vector unsigned char chunk = vec_load_bndry(p, 4096);
        vector unsigned char res = vec_find_any_eq_or_0_idx(chunk, needles);
        unsigned idx = vec_extract(res, 7);
        if (idx < avail)
            return (size_t)(p - (const unsigned char *)s) + idx;
        p += avail;
    }
}

/**
 * @brief Return the length of the initial segment of `s` consisting entirely
 *        of bytes from `accept`.
 */
static inline size_t simd_strspn(const char *s, const char *accept) {
    unsigned char a0 = (unsigned char)accept[0];
    if (!a0)
        return 0;
    unsigned char set[16];
    size_t alen = 0;
    while (alen < 16 && accept[alen]) {
        set[alen] = (unsigned char)accept[alen];
        alen++;
    }
    if (alen == 16 && accept[16])
        return (strspn)(s, accept);
    for (size_t k = alen; k < 16; k++)
        set[k] = a0;
    const vector unsigned char needles = vec_xl(0, set);
    const vector unsigned char zero = vec_splats((unsigned char)0);
    const unsigned char *p = (const unsigned char *)s;
    ZASH_NO_UNROLL
    for (;;) {
        size_t avail = (size_t)__lcbb(p, 4096);
        vector unsigned char chunk = vec_load_bndry(p, 4096);
        vector unsigned char mask =
            (vector unsigned char)vec_find_any_eq(chunk, needles);
        vector unsigned char res = vec_find_any_eq_idx(mask, zero);
        unsigned idx = vec_extract(res, 7);
        if (idx < avail)
            return (size_t)(p - (const unsigned char *)s) + idx;
        p += avail;
    }
}

/**
 * @brief Locate the first occurrence of `(unsigned char)c` in `s[0..n-1]`.
 */
static inline const void *simd_memchr(const void *s, int c, size_t n) {
    unsigned char uc = (unsigned char)c;
    const vector unsigned char needles = vec_splats(uc);
    const unsigned char *p = (const unsigned char *)s;
    size_t rem = n;
    while (rem) {
        size_t avail = (size_t)__lcbb(p, 4096);
        if (avail > rem)
            avail = rem;
        vector unsigned char chunk = vec_load_bndry(p, 4096);
        vector unsigned char res = vec_find_any_eq_idx(chunk, needles);
        unsigned idx = vec_extract(res, 7);
        if (idx < avail)
            return p + idx;
        p += avail;
        rem -= avail;
    }
    return nullptr;
}

/**
 * @brief Bounded binary-safe substring search using z15 `VSTRS`.
 */
static inline const void *simd_memmem(const void *haystack, size_t hlen,
                                      const void *needle, size_t nlen) {
    const unsigned char *h = (const unsigned char *)haystack;
    const unsigned char *nd = (const unsigned char *)needle;
    if (!nlen)
        return haystack;
    if (nlen == 1)
        return simd_memchr(haystack, nd[0], hlen);
    if (hlen < nlen)
        return nullptr;
#if ZASH_HAS_ZVEC_Z15
    size_t vlen = nlen > 16 ? 16 : nlen;
    const vector unsigned char nvec =
        vec_load_len(nd, (unsigned int)(vlen - 1));
    vector unsigned char len_vec = vec_splats((unsigned char)0);
    len_vec = vec_insert((unsigned char)vlen, len_vec, 7);
    size_t i = 0;
    while (i + 16 <= hlen) {
        vector unsigned char chunk = vec_xl(0, h + i);
        int cc = 0;
        vector unsigned char res =
            vec_search_string_cc(chunk, nvec, len_vec, &cc);
        unsigned idx = vec_extract(res, 7);
        if (cc == 2) {
            if (i + idx + nlen <= hlen &&
                (nlen <= 16 || memcmp(h + i + idx, nd, nlen) == 0))
                return h + i + idx;
            i += idx + 1;
        } else if (cc == 3) {
            i += idx ? idx : 1;
        } else {
            i += 16;
        }
    }
    while (i + nlen <= hlen) {
        const unsigned char *q = simd_memchr(h + i, nd[0], hlen - i - nlen + 1);
        if (!q)
            return nullptr;
        if (memcmp(q, nd, nlen) == 0)
            return q;
        i = (size_t)(q - h) + 1;
    }
    return nullptr;
#else
    for (size_t i = 0; i + nlen <= hlen;) {
        const unsigned char *q = simd_memchr(h + i, nd[0], hlen - i - nlen + 1);
        if (!q)
            return nullptr;
        if (memcmp(q, nd, nlen) == 0)
            return q;
        i = (size_t)(q - h) + 1;
    }
    return nullptr;
#endif
}

/**
 * @brief Compare at most `n` bytes of `a` and `b` using `VLBB` + `VFENEB`.
 */
static inline int simd_strncmp(const char *a, const char *b, size_t n) {
    const unsigned char *pa = (const unsigned char *)a;
    const unsigned char *pb = (const unsigned char *)b;
    size_t rem = n;
    while (rem) {
        size_t ca = (size_t)__lcbb(pa, 4096);
        size_t cb = (size_t)__lcbb(pb, 4096);
        size_t avail = ca < cb ? ca : cb;
        if (avail > rem)
            avail = rem;
        vector unsigned char va = vec_load_bndry(pa, 4096);
        vector unsigned char vb = vec_load_bndry(pb, 4096);
        vector unsigned char res = vec_cmpne_or_0_idx(va, vb);
        unsigned idx = vec_extract(res, 7);
        if (idx < avail)
            return (int)pa[idx] - (int)pb[idx];
        pa += avail;
        pb += avail;
        rem -= avail;
    }
    return 0;
}

/**
 * @brief Locate the first occurrence of `needle` in `haystack`, using z15
 *        `VSTRS` (`vec_search_string_until_zero_cc`).
 */
static inline const char *simd_strstr(const char *haystack,
                                      const char *needle) {
    if (!needle[0])
        return haystack;
    if (!needle[1])
        return simd_strchr(haystack, (unsigned char)needle[0]);
#if ZASH_HAS_ZVEC_Z15
    size_t nlen = simd_strlen(needle);
    size_t vlen = nlen > 16 ? 16 : nlen;
    const vector unsigned char nvec =
        vec_load_len((const unsigned char *)needle, (unsigned int)(vlen - 1));
    vector unsigned char len_vec = vec_splats((unsigned char)0);
    len_vec = vec_insert((unsigned char)vlen, len_vec, 7);
    const unsigned char *p = (const unsigned char *)haystack;
    ZASH_NO_UNROLL
    for (;;) {
        size_t avail = (size_t)__lcbb(p, 4096);
        if (avail < 16) {
            for (size_t k = 0; k < avail; k++) {
                if (!p[k])
                    return nullptr;
                if (p[k] == (unsigned char)needle[0] &&
                    simd_strncmp((const char *)(p + k), needle, nlen) == 0)
                    return (const char *)(p + k);
            }
            p += avail;
            continue;
        }
        vector unsigned char chunk = vec_xl(0, p);
        int cc = 0;
        vector unsigned char res =
            vec_search_string_until_zero_cc(chunk, nvec, len_vec, &cc);
        unsigned idx = vec_extract(res, 7);
        if (cc == 2) {
            if (nlen <= 16 ||
                simd_strncmp((const char *)(p + idx), needle, nlen) == 0)
                return (const char *)(p + idx);
            p += idx + 1;
        } else if (cc == 3) {
            p += idx ? idx : 1;
        } else if (cc == 1) {
            return nullptr;
        } else {
            p += 16;
        }
    }
#else
    return (strstr)(haystack, needle);
#endif
}

/**
 * @brief Compare NUL-terminated strings `a` and `b` using `VLBB` + `VFENEB`.
 */
static inline int simd_strcmp(const char *a, const char *b) {
    const unsigned char *pa = (const unsigned char *)a;
    const unsigned char *pb = (const unsigned char *)b;
    if (*pa != *pb) /* most strings compared differ here */
        return (int)*pa - (int)*pb;
    ZASH_NO_UNROLL
    for (;;) {
        size_t ca = (size_t)__lcbb(pa, 4096);
        size_t cb = (size_t)__lcbb(pb, 4096);
        size_t avail = ca < cb ? ca : cb;
        vector unsigned char va = vec_load_bndry(pa, 4096);
        vector unsigned char vb = vec_load_bndry(pb, 4096);
        vector unsigned char res = vec_cmpne_or_0_idx(va, vb);
        unsigned idx = vec_extract(res, 7);
        if (idx < avail)
            return (int)pa[idx] - (int)pb[idx];
        pa += avail;
        pb += avail;
    }
}

/**
 * @brief Locate the last occurrence of `(unsigned char)c` in `s`.
 */
static inline const char *simd_strrchr(const char *s, int c) {
    unsigned char uc = (unsigned char)c;
    const char *last = nullptr;
    for (const char *p = s;;) {
        const char *hit = simd_strchr(p, c);
        if (!hit)
            return last;
        last = hit;
        if (!uc)
            return last;
        p = hit + 1;
    }
}

#if !defined(ZASH_ZVEC_NO_OVERRIDE)
/* Route standard C string searches and comparisons through inline z/Arch
 * vector helpers on z/OS (-mzvector), eliminating SRST, CLST, and CELQLIB
 * DLL transitions while preserving C23 const-ness. */
#define strlen(s) simd_strlen(s)
#define strcmp(a, b) simd_strcmp((a), (b))
#define strncmp(a, b, n) simd_strncmp((a), (b), (n))
#define strcspn(s, r) simd_strcspn((s), (r))
#define strspn(s, a) simd_strspn((s), (a))
#define strchr(s, c)                                                           \
    _Generic((s),                                                              \
        const char *: simd_strchr((s), (c)),                                   \
        default: (char *)simd_strchr((s), (c)))
#define strrchr(s, c)                                                          \
    _Generic((s),                                                              \
        const char *: simd_strrchr((s), (c)),                                  \
        default: (char *)simd_strrchr((s), (c)))
#define strpbrk(s, a)                                                          \
    _Generic((s),                                                              \
        const char *: simd_strpbrk((s), (a)),                                  \
        default: (char *)simd_strpbrk((s), (a)))
#define strstr(h, n)                                                           \
    _Generic((h),                                                              \
        const char *: simd_strstr((h), (n)),                                   \
        default: (char *)simd_strstr((h), (n)))
#define memchr(s, c, n)                                                        \
    _Generic((s),                                                              \
        const void *: simd_memchr((s), (c), (n)),                              \
        const char *: simd_memchr((s), (c), (n)),                              \
        const unsigned char *: simd_memchr((s), (c), (n)),                     \
        default: (void *)simd_memchr((s), (c), (n)))
#endif

#endif
