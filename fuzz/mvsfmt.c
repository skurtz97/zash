/**
 * @file mvsfmt.c
 * @brief libFuzzer target for the MVS decoders (src/mvsfmt.c).
 *
 * The first byte chooses the decoder; the rest is the buffer it gets:
 * a CSI work area, a PDS directory block, TIOT entries, a filter key,
 * the work area a fake IGGCSI00 returns, a name field, or text whose
 * character set is to be guessed.  Built and run by `./build.sh fuzz`
 * (clang, ASan, UBSan).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/mvsfmt.h"

/** @brief CSIRESUM in src/mvsfmt.c: the byte that asks for a resume. */
#define CSI_RESUM 149

/** @brief Callback: touch every byte of the name so ASan sees it. */
static void sink(const char *name, char type, void *arg) {
    size_t *total = arg;
    *total += strlen(name) + (size_t)(unsigned char)type;
}

/* ---- a fake IGGCSI00, so csi_search's resume loop can be fuzzed ------ */

/** @brief Bytes the fake call fills the work area with. */
static const unsigned char *fake_src;
/** @brief Their number. */
static size_t fake_len;

/** @brief One fake IGGCSI00 call: hand back the fuzz bytes and maybe resume. */
static int fake_call(csi_area *a, void *ctx) {
    (void)ctx;
    memset(a->work, 0, a->worklen);
    memcpy(a->work, fake_src, fake_len < a->worklen ? fake_len : a->worklen);
    /* A blank byte here means "no more"; anything else resumes. */
    a->field[CSI_RESUM] = fake_len && (fake_src[0] & 1) ? 0xe8 : 0x40;
    return fake_len && (fake_src[0] & 2) ? 4 : 0;
}

/** @brief Search with a work area of `worklen` the fake call fills. */
static void fuzz_search(const unsigned char *buf, size_t size,
                        uint32_t worklen) {
    unsigned char reason[4] = {0};
    unsigned char field[CSI_FIELD_LEN];
    char *filter = malloc(size + 1);
    unsigned char *work = malloc(worklen);
    if (!filter || !work) {
        free(filter);
        free(work);
        return;
    }
    memcpy(filter, buf, size);
    filter[size] = '\0';
    fake_src = buf;
    fake_len = size;
    csi_area a = {reason, field, work, worklen};
    size_t total = 0;
    bool truncated = false;
    (void)csi_search(filter, &a, fake_call, nullptr, sink, &total, &truncated);
    free(work);
    free(filter);
}

/**
 * @brief Guess the character set of the bytes as they are, then of plain
 *        text made from them, where the answer is known both ways round.
 */
static void guess_text(unsigned char *buf, size_t size) {
    (void)mvs_guess_charset(buf, size);
    if (!size)
        return;
    for (size_t i = 0; i < size; i++)
        buf[i] = (unsigned char)(' ' + buf[i] % ('~' - ' ' + 1));
    if (mvs_guess_charset(buf, size) != CHARSET_ASCII)
        abort();
    buf[size - 1] = '\n';
    if (mvs_guess_charset(buf, size) != CHARSET_ASCII)
        abort();
    mvs_to_ebcdic((char *)buf, size);
    if (mvs_guess_charset(buf, size) != CHARSET_EBCDIC)
        abort();
    /* One byte no text holds, and it is binary. */
    buf[size / 2] = 0;
    if (mvs_guess_charset(buf, size) != CHARSET_UNKNOWN)
        abort();
}
/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size < 1)
        return 0;
    unsigned char which = data[0] % 10;
    data++;
    size--;
    /* An exact-size heap copy, so a read past the end is caught. */
    unsigned char *buf = malloc(size ? size : 1);
    if (!buf)
        return 0;
    memcpy(buf, data, size);
    size_t total = 0;
    bool end = false;
    switch (which) {
    case 0:
        (void)csi_parse(buf, size, sink, &total);
        break;
    case 1:
        if (size >= PDS_DIRBLK)
            (void)pds_parse_block(buf, sink, &total, &end);
        break;
    case 2:
        (void)tiot_parse(buf, size, sink, &total);
        break;
    case 3: {
        char *key = malloc(size + 1);
        if (key) {
            memcpy(key, buf, size);
            key[size] = '\0';
            if (csi_filter_ok(key)) {
                unsigned char field[CSI_FIELD_LEN];
                csi_build(field, key);
            }
            (void)mvs_dsn_ok(key);
            mvs_parts mp;
            (void)mvs_split(key, &mp);
            free(key);
        }
        break;
    }
    case 4:
        /* The smallest work area csi_search accepts, and a larger one. */
        fuzz_search(buf, size, CSI_WORK_MIN);
        fuzz_search(buf, size, CSI_WORK_MIN + 3);
        break;
    case 5: {
        /* A name field and both directions of the byte map, each in a
         * buffer exactly the size the function is allowed to touch. */
        char *dst = malloc(size + 1);
        if (dst) {
            mvs_name(buf, size, dst);
            total += strlen(dst);
            free(dst);
        }
        mvs_from_ebcdic((char *)buf, size);
        mvs_to_ebcdic((char *)buf, size);
        break;
    }
    case 6:
        guess_text(buf, size);
        break;
    case 7: {
        mvs_rmon rm = {};
        (void)mvs_rmon_decode(buf, size, &rm);
        if (size >= MVS_RMON_LEN) {
            buf[0] = 0xD9u;
            buf[1] = 0xD4u;
            buf[2] = 0xD6u;
            buf[3] = 0xD5u;
            buf[4] = 0;
            buf[5] = 0;
            buf[6] = 0;
            buf[7] = (unsigned char)MVS_RMON_LEN;
            if (!mvs_rmon_decode(buf, size, &rm))
                abort();
        }
        break;
    }
    case 8: {
        mvs_proc_info pi = {};
        (void)mvs_pgth_decode(buf, size, &pi);
        if (size >= MVS_PGTHB_LEN + MVS_PGTHC_LEN) {
            buf[0] = 0x87u;
            buf[1] = 0xA3u;
            buf[2] = 0x88u;
            buf[3] = 0x82u;
            uint32_t used = size > 0xffffffu ? 0xffffffu : (uint32_t)size;
            buf[20] = (unsigned char)(used >> 24);
            buf[21] = (unsigned char)(used >> 16);
            buf[22] = (unsigned char)(used >> 8);
            buf[23] = (unsigned char)used;
            buf[25] = 0;
            buf[26] = 0;
            buf[27] = (unsigned char)MVS_PGTHB_LEN;
            buf[MVS_PGTHB_LEN] = 0x87u;
            buf[MVS_PGTHB_LEN + 1] = 0xA3u;
            buf[MVS_PGTHB_LEN + 2] = 0x88u;
            buf[MVS_PGTHB_LEN + 3] = 0x83u;
            (void)mvs_pgth_decode(buf, size, &pi);
        }
        break;
    }
    case 9: {
        mvs_csrsi cs = {};
        (void)mvs_csrsi_decode(buf, size, &cs);
        if (size >= MVS_CSRSI_V1V2_LEN) {
            buf[0] = 2u;
            buf[1] = 0xE0u;
            if (!mvs_csrsi_decode(buf, size, &cs))
                abort();
        }
        break;
    }
    }
    free(buf);
    return 0;
}
