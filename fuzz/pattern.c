/**
 * @file pattern.c
 * @brief libFuzzer target for glob and extglob matching (src/pattern.c).
 *
 * Splits the input on the first NUL byte (or at the midpoint) into a
 * pattern and a subject string, and runs pat_match(), pat_cut() and the
 * search of `${x//p}` under ASan/UBSan.  On a short string each answer is
 * checked against asking pat_match() about every place to cut.
 */
#include <stdlib.h>
#include <string.h>

#include "../src/expand.h"
#include "../src/shell.h"

/** @brief Compare the four cuts with what pat_match() says of each place. */
static void check_cuts(const char *pat, const char *s, size_t n) {
    for (int back = 0; back < 2; back++) {
        size_t low = SIZE_MAX;
        size_t high = SIZE_MAX;
        for (size_t i = 0; i <= n; i++) {
            if (back ? pat_match(pat, s + i, s + n)
                     : pat_match(pat, s, s + i)) {
                if (low == SIZE_MAX)
                    low = i;
                high = i;
            }
        }
        if (pat_cut(pat, s, n, back, back) != low ||
            pat_cut(pat, s, n, back, !back) != high)
            abort();
    }
}

/** @brief Compare one step of a search with what pat_match() says. */
static void check_found(const char *pat, const char *s, size_t n, size_t from,
                        size_t at, size_t len) {
    size_t end = len ? at : n - 1;
    for (size_t i = from; i <= end; i++) {
        size_t want = 0;
        for (size_t j = i + 1; j <= n; j++) {
            if (pat_match(pat, s + i, s + j))
                want = j - i;
        }
        if (want != (len && i == at ? len : 0))
            abort();
    }
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    static bool ready;
    if (!ready) {
        /* Without it stack_low() is always true, and nothing matches. */
        stack_init();
        ready = true;
    }
    if (size < 2 || size > 256)
        return 0;
    const unsigned char *sep = memchr(data, '\0', size);
    size_t plen = sep ? (size_t)(sep - data) : size / 2;
    size_t slen = sep ? size - plen - 1 : size - plen;
    const unsigned char *sptr = sep ? sep + 1 : data + plen;

    char *pat = malloc(plen + 1);
    char *str = malloc(slen + 1);
    if (!pat || !str)
        goto cleanup;
    if (plen)
        memcpy(pat, data, plen);
    pat[plen] = '\0';
    if (slen)
        memcpy(str, sptr, slen);
    str[slen] = '\0';

    (void)pat_match(pat, str, str + slen);
    bool check = slen <= 32;
    if (check)
        check_cuts(pat, str, slen);
    else
        (void)pat_cut(pat, str, slen, true, true);
    pat_search *find = pat_search_new(pat, str, slen);
    size_t i = 0;
    while (i < slen) {
        size_t at = 0;
        size_t len = pat_search_next(find, i, &at);
        if (check)
            check_found(pat, str, slen, i, at, len);
        if (!len)
            break;
        i = at + len;
    }
    arena_reset(&scratch);

cleanup:
    free(str);
    free(pat);
    return 0;
}
