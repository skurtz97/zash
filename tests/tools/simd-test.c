/**
 * @file simd-test.c
 * @brief Exhaustive unit test for src/vector.h (runs both scalar and z15+
 *        hardware SIMD paths across alignments 0..15, lengths 0..96, and
 *        4 KB page boundaries).
 */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#define ZASH_ZVEC_NO_OVERRIDE
#include "vector.h"

/** @brief Verify NUL-terminated helpers against libc across alignments. */
static void test_cstr_helpers(void) {
    char buf[160] = {};
    for (size_t align = 0; align < 16; align++) {
        for (size_t len = 0; len <= 96; len++) {
            char *p = buf + align;
            memset(p, 'a', len);
            p[len] = '\0';

            assert(simd_strlen(p) == len);
            assert(simd_strchr(p, 'z') == nullptr);
            assert(simd_strchr(p, '\0') == p + len);
            assert(simd_strrchr(p, 'z') == nullptr);
            assert(simd_strrchr(p, '\0') == p + len);
            assert(simd_memchr(p, 'z', len) == nullptr);
            assert(simd_strcmp(p, p) == 0);
            assert(simd_strncmp(p, p, len + 5) == 0);
            assert(simd_strcspn(p, "xyz") == len);
            assert(simd_strcspn(p, "") == len);
            assert(simd_strspn(p, "ab") == len);
            assert(simd_strspn(p, "") == 0);
            assert(simd_strpbrk(p, "xyz") == nullptr);
            assert(simd_strstr(p, "") == p);
            assert(simd_strstr(p, "xyz") == nullptr);
            assert(simd_memmem(p, len, "xyz", 3) == nullptr);

            for (size_t pos = 0; pos < len; pos++) {
                p[pos] = 'z';
                assert(simd_strchr(p, 'z') == p + pos);
                assert(simd_strrchr(p, 'z') == p + pos);
                assert(simd_memchr(p, 'z', len) == p + pos);
                assert(simd_strcspn(p, "xyz") == pos);
                assert(simd_strspn(p, "ab") == pos);
                assert(simd_strpbrk(p, "xyz") == p + pos);
                if (pos > 0) {
                    p[0] = 'z';
                    assert(simd_strrchr(p, 'z') == p + pos);
                    p[0] = 'a';
                }
                p[pos] = 'a';
            }

            /* strcmp / strncmp mismatch at every position. */
            if (len > 0) {
                char qbuf[160] = {};
                char *q = qbuf + ((align + 3) & 15);
                memcpy(q, p, len + 1);
                for (size_t pos = 0; pos < len; pos++) {
                    q[pos] = 'b';
                    assert(simd_strcmp(p, q) < 0);
                    assert(simd_strcmp(q, p) > 0);
                    assert(simd_strncmp(p, q, pos) == 0);
                    assert(simd_strncmp(p, q, pos + 1) < 0);
                    q[pos] = 'a';
                }
            }

            /* Substring search: 2-byte, 5-byte, and 20-byte needles. */
            static const char *const needles[] = {
                "xy",
                "hello",
                "0123456789abcdefXYZ!",
            };
            for (size_t ni = 0; ni < sizeof needles / sizeof needles[0]; ni++) {
                const char *nd = needles[ni];
                size_t nlen = strlen(nd);
                if (len < nlen)
                    continue;
                for (size_t pos = 0; pos + nlen <= len; pos++) {
                    memcpy(p + pos, nd, nlen);
                    assert(simd_strstr(p, nd) == p + pos);
                    assert(simd_memmem(p, len, nd, nlen) == p + pos);
                    memset(p + pos, 'a', nlen);
                }
            }
        }
    }
}

/** Needles for simd_find_set16(), NUL among them. */
static const unsigned char any16[16] = "qrstuvwxyz*?[(";

/** Needles for simd_find_set16_or_0(), no NUL inside. */
static const unsigned char nonul16[16] = {
    '\n', ' ',  '\t', ';', '&', '|', '<', '>',
    '(',  ')',  '\\', '\'', '"', '$', '`', '}',
};

/** @brief A byte just past the end, or a NUL needle, must not be found. */
static void test_find_bounds(void) {
    char buf[80];
    for (size_t align = 0; align < 16; align++) {
        for (size_t len = 0; len <= 48; len++) {
            char *p = buf + align;
            memset(buf, '*', sizeof buf);
            memset(p, 'a', len);
            assert(simd_find_any4(p, len, '*', '\0', '?', '[') == len);
            assert(simd_find_any8(p, len, '*', '\0', '?', '[', '(', '+', '@',
                                  '!') == len);
            assert(simd_find_set16(p, len, any16) == len);
            assert(simd_find_set16_or_0(p, len, nonul16) == len);
            for (size_t pos = 0; pos < len; pos++) {
                p[pos] = pos & 1 ? '*' : '\0';
                assert(simd_find_any4(p, len, '*', '\0', '?', '[') == pos);
                assert(simd_find_any8(p, len, '*', '\0', '?', '[', '(', '+',
                                      '@', '!') == pos);
                assert(simd_find_set16(p, len, any16) == pos);
                p[pos] = pos & 1 ? '\n' : '\0';
                assert(simd_find_set16_or_0(p, len, nonul16) == pos);
                p[pos] = 'a';
            }
        }
    }
}

/** @brief Check simd_memeq, simd_ascii_upper, and simd_ascii_lower. */
static void test_extra_helpers(void) {
    char a[96] = {};
    char b[96] = {};
    char out[96] = {};
    for (size_t align = 0; align < 16; align++) {
        for (size_t len = 0; len <= 64; len++) {
            char *pa = a + align;
            char *pb = b + ((align + 5) & 15);
            char *po = out + ((align + 9) & 15);
            for (size_t i = 0; i < len; i++) {
                pa[i] = (char)((i * 37 + align) & 0xff);
                pb[i] = pa[i];
            }
            assert(simd_memeq(pa, pb, len));
            for (size_t pos = 0; pos < len; pos++) {
                pb[pos] ^= 1;
                assert(!simd_memeq(pa, pb, len));
                pb[pos] ^= 1;
            }

            /* Out-of-place upper / lower. */
            simd_ascii_upper(po, pa, len);
            for (size_t i = 0; i < len; i++) {
                unsigned char c = (unsigned char)pa[i];
                unsigned char w = (c >= 'a' && c <= 'z') ? (unsigned char)(c - 32) : c;
                assert((unsigned char)po[i] == w);
            }
            simd_ascii_lower(po, pa, len);
            for (size_t i = 0; i < len; i++) {
                unsigned char c = (unsigned char)pa[i];
                unsigned char w = (c >= 'A' && c <= 'Z') ? (unsigned char)(c + 32) : c;
                assert((unsigned char)po[i] == w);
            }

            /* In-place upper / lower. */
            simd_ascii_upper(pb, pb, len);
            for (size_t i = 0; i < len; i++) {
                unsigned char c = (unsigned char)pa[i];
                unsigned char w = (c >= 'a' && c <= 'z') ? (unsigned char)(c - 32) : c;
                assert((unsigned char)pb[i] == w);
            }
            memcpy(pb, pa, len);
            simd_ascii_lower(pb, pb, len);
            for (size_t i = 0; i < len; i++) {
                unsigned char c = (unsigned char)pa[i];
                unsigned char w = (c >= 'A' && c <= 'Z') ? (unsigned char)(c + 32) : c;
                assert((unsigned char)pb[i] == w);
            }
        }
    }
}

/** @brief Verify VLBB helpers never fault at a 4 KB page boundary. */
static void test_page_boundary(void) {
#ifdef MAP_ANONYMOUS
    long ps = sysconf(_SC_PAGESIZE);
    if (ps <= 0)
        return;
    size_t pgsz = (size_t)ps;
    char *mem = mmap(nullptr, pgsz * 2, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (mem == MAP_FAILED)
        return;
    if (mprotect(mem + pgsz, pgsz, PROT_NONE) != 0) {
        (void)munmap(mem, pgsz * 2);
        return;
    }
#else
    static char room[3 * 4096];
    char *page = room + (4096 - (uintptr_t)room % 4096) % 4096;
    size_t pgsz = 4096;
    char *mem = page;
    memset(mem + pgsz, 'q', pgsz); /* poison past 4 KB boundary */
#endif
    /* The bounded searches, on bytes that end where the page does. */
    for (size_t len = 0; len <= 48; len++) {
        const char *p = mem + pgsz - len;
        memset(mem + pgsz - 48, 'b', 48);
        assert(simd_find_any4(p, len, 'q', '\0', 'r', 's') == len);
        assert(simd_find_any8(p, len, 'q', '\0', 'r', 's', 't', 'u', 'v',
                              'w') == len);
        assert(simd_find_set16(p, len, any16) == len);
        assert(simd_find_set16_or_0(p, len, nonul16) == len);
        assert(simd_memeq(p, p, len));
        char casebuf[48];
        simd_ascii_upper(casebuf, p, len);
        simd_ascii_lower(casebuf, p, len);
        if (len) {
            mem[pgsz - 1] = '\0';
            assert(simd_find_any4(p, len, 'q', '\0', 'r', 's') == len - 1);
            assert(simd_find_set16(p, len, any16) == len - 1);
            assert(simd_find_set16_or_0(p, len, nonul16) == len - 1);
        }
    }
    for (size_t len = 0; len <= 48; len++) {
        char *p = mem + pgsz - (len + 1);
        memset(p, 'b', len);
        p[len] = '\0';
        assert(simd_strlen(p) == len);
        assert(simd_strchr(p, 'q') == nullptr);
        assert(simd_strchr(p, '\0') == p + len);
        assert(simd_strrchr(p, 'q') == nullptr);
        assert(simd_memchr(p, 'q', len) == nullptr);
        assert(simd_strcmp(p, p) == 0);
        assert(simd_strncmp(p, p, len + 16) == 0);
        assert(simd_strcspn(p, "qrs") == len);
        assert(simd_strpbrk(p, "qrs") == nullptr);
        assert(simd_strstr(p, "qrs") == nullptr);
        assert(simd_memmem(p, len, "qrs", 3) == nullptr);
        if (len >= 3) {
            p[len - 3] = 'q';
            p[len - 2] = 'r';
            p[len - 1] = 's';
            assert(simd_strchr(p, 'q') == p + len - 3);
            assert(simd_strrchr(p, 'q') == p + len - 3);
            assert(simd_memchr(p, 'q', len) == p + len - 3);
            assert(simd_strcspn(p, "qrs") == len - 3);
            assert(simd_strstr(p, "qrs") == p + len - 3);
            assert(simd_memmem(p, len, "qrs", 3) == p + len - 3);
        }
    }
#ifdef MAP_ANONYMOUS
    (void)munmap(mem, pgsz * 2);
#endif
}

#if ZASH_HAS_ZVEC_Z15
/** @brief Check one number both ways against the C library. */
static void check_decimal(intmax_t v) {
    char want[32] = {};
    char buf[24] = {};
    intmax_t got = -1;
    (void)snprintf(want, sizeof want, "%jd", v);
    char *p = simd_write_decimal(v, buf);
    assert(p >= buf && strcmp(p, want) == 0);
    if (v >= 0)
        assert(simd_read_decimal(want, &got) && got == v);
    else
        assert(!simd_read_decimal(want, &got) && got == -1);
}

/**
 * @brief The number conversions: every length and the values around it, what
 *        is not a number, and strings that end with the page.
 */
static void test_decimal(void) {
    for (intmax_t v = -20000; v <= 20000; v++)
        check_decimal(v);
    intmax_t p10 = 1;
    for (unsigned i = 0; i < ZV_DIGITS; i++) {
        p10 *= 10;
        for (intmax_t d = 1; d <= 3; d++) {
            check_decimal(p10 - d);
            check_decimal(d - p10);
            check_decimal(p10 / (d + 1));
        }
    }

    /* every byte that is no digit, at every place of every length */
    for (size_t len = 1; len <= ZV_DIGITS + 2; len++) {
        char s[ZV_DIGITS + 3] = {};
        intmax_t v = -1;
        memset(s, '7', len);
        assert(simd_read_decimal(s, &v) == (len <= ZV_DIGITS));
        for (size_t pos = 0; pos < len; pos++) {
            for (unsigned c = 1; c < 256; c++) {
                if (c >= '0' && c <= '9')
                    continue;
                s[pos] = (char)c;
                v = -1;
                assert(!simd_read_decimal(s, &v) && v == -1);
            }
            s[pos] = '7';
        }
    }
    intmax_t none = -1;
    assert(!simd_read_decimal("", &none));

    /* 000...0 is a number too, and so is one with zeros before it */
    assert(simd_read_decimal("000000000000000", &none) && none == 0);
    assert(simd_read_decimal("000000000000042", &none) && none == 42);

    /* a string that ends with the page is read or left to the caller, and
     * what follows the page is never part of it */
    static char room[3 * 4096];
    char *page = room + (4096 - (uintptr_t)room % 4096) % 4096;
    for (size_t len = 1; len <= ZV_DIGITS; len++) {
        for (size_t start = 4096 - 20; start < 4096; start++) {
            memset(page, '9', 2 * 4096);
            memset(page + start, '1', len);
            page[start + len] = '\0';
            intmax_t want = 0;
            for (size_t i = 0; i < len; i++)
                want = want * 10 + 1;
            intmax_t v = -1;
            bool ok = simd_read_decimal(page + start, &v);
            assert(ok == (start + len < 4096));
            assert(v == (ok ? want : -1));
        }
    }
}
#endif

int main(void) {
    unsigned char buf[128] = {};
    const unsigned char c4[4] = {'*', '?', '[', '('};
    const unsigned char c8[8] = {'\\', '*', '?', '[', '+', '@', '!', '!'};

    for (size_t align = 0; align < 16; align++) {
        for (size_t len = 0; len <= 96; len++) {
            char *p = (char *)(buf + align);
            memset(p, 'a', len);

            assert(simd_find_any4(p, len, c4[0], c4[1], c4[2], c4[3]) == len);
            assert(!simd_has_any4(p, len, c4[0], c4[1], c4[2], c4[3]));
            assert(simd_find_any8(p, len, c8[0], c8[1], c8[2], c8[3], c8[4],
                                  c8[5], c8[6], c8[7]) == len);

            bool fa = true;
            bool fb = true;
            simd_has_pair(buf + align, len, 0x15, 0x0a, &fa, &fb);
            assert(!fa && !fb);

            for (size_t pos = 0; pos < len; pos++) {
                p[pos] = (char)c4[pos & 3];
                assert(simd_find_any4(p, len, c4[0], c4[1], c4[2], c4[3]) ==
                       pos);
                assert(simd_has_any4(p, len, c4[0], c4[1], c4[2], c4[3]));
                p[pos] = 'a';

                p[pos] = (char)c8[pos & 7];
                assert(simd_find_any8(p, len, c8[0], c8[1], c8[2], c8[3], c8[4],
                                      c8[5], c8[6], c8[7]) == pos);
                p[pos] = 'a';

                buf[align + pos] = 0x15;
                simd_has_pair(buf + align, len, 0x15, 0x0a, &fa, &fb);
                assert(fa && !fb);

                buf[align + pos] = 0x0a;
                simd_has_pair(buf + align, len, 0x15, 0x0a, &fa, &fb);
                assert(!fa && fb);

                if (pos + 1 < len) {
                    buf[align + pos + 1] = 0x15;
                    simd_has_pair(buf + align, len, 0x15, 0x0a, &fa, &fb);
                    assert(fa && fb);
                    buf[align + pos + 1] = 'a';
                }
                buf[align + pos] = 'a';
            }
        }
    }
    test_cstr_helpers();
    test_find_bounds();
    test_extra_helpers();
    test_page_boundary();
#if ZASH_HAS_ZVEC_Z15
    test_decimal();
#endif
    printf("simd-test: PASS (backend=%s ZVEC=%d Z15=%d Z16=%d Z17=%d X86V2=%d "
           "X86V3=%d)\n",
           ZASH_SIMD_BACKEND, ZASH_HAS_ZVEC, ZASH_HAS_ZVEC_Z15,
           ZASH_HAS_ZVEC_Z16, ZASH_HAS_ZVEC_Z17, ZASH_HAS_X86_V2,
           ZASH_HAS_X86_V3);
    return 0;
}
