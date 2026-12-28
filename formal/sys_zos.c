/**
 * @file sys_zos.c
 * @brief Proofs about src/sys_zos.c: LE STACK64 size parsing, _CEE_RUNOPTS
 *        scanning, MVS path validation, and dirfd parent-path splitting.
 */
#include "proof.h"

static bool proof_open_fail;
static int proof_zos_open(const char *path, int flags, ...) {
    PROVE(path != nullptr && holds(path, strlen(path) + 1),
          "open() path is a valid NUL-terminated string");
    PROVE(flags == (O_PATH | O_DIRECTORY | O_CLOEXEC),
          "sys_open_dir passes O_PATH | O_DIRECTORY | O_CLOEXEC");
    return proof_open_fail ? -1 : 7;
}

static const char *proof_env_val;
static char *proof_zos_getenv(const char *name) {
    (void)name;
    return (char *)proof_env_val;
}

#define open proof_zos_open
#define getenv proof_zos_getenv

#include "../src/sys_zos.c"

/** @brief What `n` bytes of `s` say, by the book; 0 if it does not fit. */
static size_t exact_size(const char *s, size_t n) {
    size_t v = 0;
    size_t i = 0;
    for (; i < n && s[i] >= '0' && s[i] <= '9'; i++) {
        /* SIZE_MAX is 18446744073709551615. */
        if (v > SIZE_MAX / 10 || (v == SIZE_MAX / 10 && s[i] > '5'))
            return 0;
        v = v * 10 + (size_t)(s[i] - '0');
    }
    if (i == 0)
        return 0;
    if (i == n)
        return v;
    int unit = 0;
    if (s[i] == 'K' || s[i] == 'k')
        unit = 10;
    else if (s[i] == 'M' || s[i] == 'm')
        unit = 20;
    else if (s[i] == 'G' || s[i] == 'g')
        unit = 30;
    if (!unit || i + 1 != n || v << unit >> unit != v)
        return 0;
    return v << unit;
}

void check_le_size(void) {
    char s[24];
    any_string(s, sizeof s);
    size_t n = nondet_size_t();
    ASSUME(n < sizeof s);
    size_t size = le_size(s, s + n);
    /* It may give up a little early, but it never makes a size up. */
    PROVE(size == 0 || size == exact_size(s, n), "the size is right or 0");
    REACH("the end");
    if (size > (size_t)1 << 60)
        REACH("a huge size");
}

void check_open_parent_dir(void) {
    char p[10];
    any_string(p, sizeof p);
    proof_open_fail = nondet_bool();
    int dirfd = -99;
    const char *base = nullptr;
    int rc = open_parent_dir(p, &dirfd, &base);
    if (rc == 0) {
        PROVE(dirfd == AT_FDCWD || dirfd == 7, "dirfd is AT_FDCWD or opened");
        PROVE(SAME_OBJECT(base, p) && OFFSET(base) <= strlen(p),
              "base points inside path");
        if (dirfd == AT_FDCWD) {
            if (p[0] == '/' && p[1] == '\0')
                REACH("root");
            else
                REACH("bare");
        } else {
            REACH("subdir");
            if (p[0] == '/' && p[1] != '\0' && p[1] != '/')
                REACH("root child");
            size_t len = strlen(p);
            if (len > 1 && p[len - 1] == '/')
                REACH("trailing slash");
        }
    } else {
        PROVE(rc == -1, "error returns -1");
        REACH("open fail");
    }
}

void check_mvs_path_plausible(void) {
    char p[18];
    any_string(p, sizeof p);
    p[0] = '/';
    p[1] = '/';
    /* Guard: callers only call mvs_path_plausible() after checking //' or
     * //DD:. */
    bool is_dsn = nondet_bool();
    if (is_dsn) {
        p[2] = '\'';
    } else {
        p[2] = 'D';
        p[3] = 'D';
        p[4] = ':';
    }
    bool ok = mvs_path_plausible(p);
    size_t len = strlen(p);
    if (ok && is_dsn)
        PROVE(len >= 5 && p[len - 1] == '\'', "valid DSN has closing quote");
    if (ok && !is_dsn) {
        size_t dlen = strcspn(p + 5, "(");
        PROVE(dlen >= 1 && dlen <= 8, "valid DD name is 1..8 chars");
    }
    if (ok && is_dsn)
        REACH("valid dsn");
    if (!ok && is_dsn)
        REACH("invalid dsn");
    if (ok && !is_dsn)
        REACH("valid dd");
    if (!ok && !is_dsn)
        REACH("invalid dd");
}

void check_runopts_stack64(void) {
    char buf[14];
    int which = nondet_int();
    ASSUME(which >= 0 && which <= 3);
    char d = nondet_char();
    if (which == 0) {
        proof_env_val = nullptr;
    } else if (which == 1) {
        memcpy(buf, "XSTACK64(,,1)", 14);
        proof_env_val = buf;
    } else if (which == 2) {
        any_string(buf, 10);
        proof_env_val = buf;
    } else {
        ASSUME(d >= '1' && d <= '9');
        memcpy(buf, "stack64(,,0K)", 14);
        buf[10] = d;
        proof_env_val = buf;
    }
    size_t sz = runopts_stack64();
    if (which == 0) {
        PROVE(sz == 0, "unset returns 0");
        REACH("unset");
    } else if (which == 1) {
        PROVE(sz == 0, "prefixed STACK64 is ignored");
        REACH("prefixed stack64 skipped");
    } else if (which == 2) {
        REACH("arbitrary");
    } else {
        PROVE(sz == (size_t)(d - '0') * 1024,
              "lowercase STACK64(,,NK) parses to N*1024");
        REACH("parsed");
    }
}
