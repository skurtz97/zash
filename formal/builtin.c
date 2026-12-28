/**
 * @file builtin.c
 * @brief Proofs about src/builtin.c: symbolic umask parsing and
 *        format/parse round-tripping across all 512 permission masks.
 */
#include "proof.h"

/* ESBMC's <stdlib.h> omits realpath(). */
char *realpath(const char *, char *);

#include "../src/builtin.c"

static char fmt_buf[32];

void sb_reserve(strbuf *b, size_t extra) {
    if (!b->cap) {
        b->s = fmt_buf;
        b->cap = sizeof fmt_buf;
    }
    PROVE(b->len + extra < b->cap, "strbuf fits in fixed buffer");
}

void sb_put_slow(strbuf *b, const char *s, size_t n) {
    sb_reserve(b, n);
    for (size_t i = 0; i < n; i++)
        b->s[b->len++] = s[i];
}

static bool has_ch(const char *s, size_t n, char c) {
    for (size_t i = 0; i < n && s[i]; i++) {
        if (s[i] == c)
            return true;
    }
    return false;
}

void check_umask_symbolic(void) {
    char s[5];
    any_string(s, sizeof s);
    mode_t mask = (mode_t)(nondet_uint() & 0777u);
    bool ok = parse_symbolic_umask(s, &mask);
    PROVE((mask & ~(mode_t)0777u) == 0, "mask stays within 9 permission bits");
    if (ok) {
        REACH("valid");
        if (has_ch(s, sizeof s, ','))
            REACH("comma clause");
        if (has_ch(s, sizeof s, 'X'))
            REACH("capital X");
        if (has_ch(s, sizeof s, '=') &&
            (has_ch(s, sizeof s, 'u') || has_ch(s, sizeof s, 'g')))
            REACH("copy who");
    } else {
        REACH("invalid");
    }
}

void check_umask_roundtrip(void) {
    mode_t m = (mode_t)nondet_uint();
    ASSUME(m <= 0777u);
    mode_t out = (mode_t)nondet_uint();
    ASSUME(out <= 0777u);

    strbuf sb = {.s = fmt_buf, .len = 0, .cap = sizeof fmt_buf};
    builtin_umask_format(m, true, &sb);
    PROVE(sb.len > 0 && sb.len < sizeof fmt_buf, "formatted length in bounds");
    PROVE(fmt_buf[sb.len - 1] == '\n', "ends with newline");
    fmt_buf[sb.len - 1] = '\0';

    bool ok = parse_symbolic_umask(fmt_buf, &out);
    PROVE(ok, "formatted symbolic umask always parses");
    PROVE(out == m, "symbolic umask format/parse round-trips every mask");
    REACH("roundtrip");
    if (m == 0)
        REACH("zero mask");
    if (m == 0777u)
        REACH("full mask");
}
