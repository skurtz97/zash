/**
 * @file pattern.c
 * @brief libFuzzer target for glob and extglob matching (src/pattern.c).
 *
 * Splits the input on the first NUL byte (or at the midpoint) into a
 * pattern and a subject string, and runs pat_match() under ASan/UBSan.
 */
#include <stdlib.h>
#include <string.h>

#include "../src/expand.h"
#include "../src/shell.h"

/* Minimal stubs for symbols referenced by glob_from() (not called here). */
options opt;
arena scratch;
uintptr_t stack_base;
size_t stack_budget;

void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p)
        abort();
    return p;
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

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size < 2 || size > 256)
        return 0;
    const unsigned char *sep = memchr(data, '\0', size);
    size_t plen = sep ? (size_t)(sep - data) : size / 2;
    size_t slen = sep ? size - plen - 1 : size - plen;
    const unsigned char *sptr = sep ? sep + 1 : data + plen;

    char *pat = malloc(plen + 1);
    char *str = malloc(slen + 1);
    if (!pat || !str) {
        free(pat);
        free(str);
        return 0;
    }
    if (plen)
        memcpy(pat, data, plen);
    pat[plen] = '\0';
    if (slen)
        memcpy(str, sptr, slen);
    str[slen] = '\0';

    (void)pat_match(pat, str, str + slen);
    free(str);
    free(pat);
    return 0;
}
