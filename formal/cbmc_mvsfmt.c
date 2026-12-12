/**
 * @file cbmc_mvsfmt.c
 * @brief CBMC bounded model checking harness for src/mvsfmt.c.
 *
 * Proves absence of buffer overruns, null dereferences, signed/unsigned
 * overflow, and broken NUL-termination invariants across MVS path splitting,
 * EBCDIC name decoding, CSI work-area parsing, PDS directory block parsing,
 * and TIOT walking on arbitrary symbolic byte inputs.
 */
#include "cbmc_compat.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "../src/mvsfmt.h"

#ifdef __CPROVER__
unsigned char nondet_uchar(void);
char nondet_char(void);
size_t nondet_size_t(void);

/* CBMC 5.95's built-in library leaves memchr() unmodeled. */
void *memchr(const void *s, int c, size_t n) {
    const unsigned char *p = s;
    for (size_t i = 0; i < n; i++) {
        if (p[i] == (unsigned char)c)
            return (void *)(p + i);
    }
    return nullptr;
}
#endif

static void sink_cb(const char *name, char type, void *arg) {
    (void)type;
    size_t *count = arg;
    __CPROVER_assert(name != nullptr, "callback receives non-null name");
    (*count)++;
}

static void check_mvs_name(void) {
    unsigned char field[8];
    char dst[9];
    size_t n = nondet_size_t();
    __CPROVER_assume(n <= 8);
    for (size_t i = 0; i < n; i++)
        field[i] = nondet_uchar();
    mvs_name(field, n, dst);
    size_t len = strlen(dst);
    __CPROVER_assert(len <= n, "mvs_name output length bounded by input");
}

static void check_mvs_split(void) {
    char path[14];
    for (size_t i = 0; i < sizeof path - 1; i++)
        path[i] = nondet_char();
    path[sizeof path - 1] = '\0';

    mvs_parts out;
    if (mvs_split(path, &out)) {
        __CPROVER_assert(out.name[0] != '\0', "split name must be non-empty");
        __CPROVER_assert(strlen(out.name) <= MVS_DSN_MAX,
                         "split name within MVS_DSN_MAX");
        __CPROVER_assert(strlen(out.member) <= 8,
                         "split member within 8 chars");
    }
}

static void check_tiot_parse(void) {
    unsigned char buf[24];
    size_t len = nondet_size_t();
    __CPROVER_assume(len <= sizeof buf);
    for (size_t i = 0; i < len; i++)
        buf[i] = nondet_uchar();
    size_t count = 0;
    (void)tiot_parse(buf, len, sink_cb, &count);
}

static void check_csi_parse(void) {
    unsigned char work[64];
    size_t len = nondet_size_t();
    __CPROVER_assume(len <= sizeof work);
    for (size_t i = 0; i < len; i++)
        work[i] = nondet_uchar();
    size_t count = 0;
    (void)csi_parse(work, len, sink_cb, &count);
}

static void check_pds_parse_block(void) {
    unsigned char blk[256];
    /* Keep the active byte count small so CBMC unwinds quickly while still
     * covering arbitrary malformed entry headers, user-data halfword counts,
     * and end-of-directory sentinels. */
    blk[0] = 0;
    blk[1] = nondet_uchar();
    __CPROVER_assume(blk[1] <= 24);
    for (size_t i = 2; i < 24; i++)
        blk[i] = nondet_uchar();
    for (size_t i = 24; i < sizeof blk; i++)
        blk[i] = 0;
    bool end = false;
    size_t count = 0;
    (void)pds_parse_block(blk, sink_cb, &count, &end);
}

int main(void) {
    check_mvs_name();
    check_mvs_split();
    check_tiot_parse();
    check_csi_parse();
    check_pds_parse_block();
    return 0;
}
