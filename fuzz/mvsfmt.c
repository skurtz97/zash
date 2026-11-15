/**
 * @file mvsfmt.c
 * @brief libFuzzer target for the MVS decoders (src/mvsfmt.c).
 *
 * The first byte chooses the decoder; the rest is the buffer it gets:
 * a CSI work area, a PDS directory block, TIOT entries, or a filter key.
 * Built and run by `make fuzz` (clang, ASan, UBSan).
 */
#include <stdlib.h>
#include <string.h>

#include "../src/mvsfmt.h"

/** @brief Callback: touch every byte of the name so ASan sees it. */
static void sink(const char *name, char type, void *arg) {
    size_t *total = arg;
    *total += strlen(name) + (size_t)(unsigned char)type;
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size < 1)
        return 0;
    unsigned char which = data[0] % 4;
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
            free(key);
        }
        break;
    }
    }
    free(buf);
    return 0;
}
