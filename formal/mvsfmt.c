/**
 * @file mvsfmt.c
 * @brief Proofs about src/mvsfmt.c: data set names, and the records that the
 *        catalog, a PDS directory and the TIOT give the shell.
 *
 * Every byte of the input is symbolic: the records may hold anything.
 */
#include "proof.h"

#include "../src/mvsfmt.c"

static void sink(const char *name, char type, void *arg) {
    (void)type;
    size_t *longest = arg;
    PROVE(name[0] != '\0' && strlen(name) <= *longest, "a name that fits");
    REACH("a name is reported");
}

void check_mvs_name(void) {
    unsigned char field[8];
    char dst[9];
    size_t n = nondet_size_t();
    ASSUME(n <= sizeof field);
    mvs_name(field, n, dst);
    PROVE(strlen(dst) <= n, "no longer than the field");
    REACH("the end");
}

void check_mvs_split(void) {
    char path[14];
    any_string(path, sizeof path);
    mvs_parts out;
    if (mvs_split(path, &out)) {
        PROVE(out.name[0] != '\0', "a name");
        PROVE(strlen(out.name) <= MVS_DSN_MAX, "the name fits");
        PROVE(strlen(out.member) <= 8, "the member fits");
        REACH("a data set");
        if (out.member[0])
            REACH("a member");
    }
}

void check_tiot_parse(void) {
    unsigned char buf[24];
    size_t len = nondet_size_t();
    size_t longest = 8;
    ASSUME(len <= sizeof buf);
    (void)tiot_parse(buf, len, sink, &longest);
}

/* A whole entry and the start of the next. */
void check_csi_parse(void) {
    unsigned char work[72];
    size_t len = nondet_size_t();
    size_t longest = MVS_DSN_MAX;
    ASSUME(len <= sizeof work);
    (void)csi_parse(work, len, sink, &longest);
}

/* An entry with 256 bytes of lengths and fields or more: any less, and the
 * byte after the name is 0, which would hide a name read one byte too far. */
void check_csi_long(void) {
    unsigned char work[330];
    size_t longest = MVS_DSN_MAX;
    ASSUME(work[CSI_FIRST + CSIE_FIXED] != 0);
    ASSUME(work[CSI_FIRST + 1] != EB_ZERO && !(work[CSI_FIRST] & CSIENTER));
    (void)csi_parse(work, sizeof work, sink, &longest);
}

/* Entries of any length, in the first bytes of a block. */
void check_pds_block(void) {
    unsigned char blk[PDS_DIRBLK];
    bool end = false;
    size_t longest = 8;
    ASSUME(blk[0] != 0 || blk[1] <= 40);
    ASSUME(blk[0] == 0 || blk[0] > 1);
    (void)pds_parse_block(blk, sink, &longest, &end);
    if (end)
        REACH("the end of the directory");
}

/* Three entries of the longest kind, up to the end of a block. */
void check_pds_block_end(void) {
    unsigned char blk[PDS_DIRBLK];
    bool end = false;
    size_t longest = 8;
    ASSUME(blk[13] == 31 && blk[87] == 31 && blk[161] == 31);
    (void)pds_parse_block(blk, sink, &longest, &end);
}

/* Arbitrary bytes handed to mvs_rmon_decode(): never read past len, and a
 * successful decode matches the big-endian BPXYRMON header and endpoints. */
void check_rmon_decode(void) {
    unsigned char buf[MVS_RMON_LEN + 4];
    size_t len = nondet_size_t();
    ASSUME(len <= sizeof buf);
    mvs_rmon out = {};
    if (mvs_rmon_decode(buf, len, &out)) {
        PROVE(len >= MVS_RMON_LEN, "decoded buffer is at least MVS_RMON_LEN");
        PROVE(buf[0] == 0xD9u && buf[1] == 0xD4u && buf[2] == 0xD6u &&
                  buf[3] == 0xD5u,
              "eyecatcher is IBM-1047 RMON");
        PROVE(out.syscalls == be32(buf + 8), "syscalls matches offset +8");
        PROVE(out.num_uid == (uint16_t)be16(buf + 36),
              "num_uid matches offset +36");
        PROVE(out.max_shr_pages == be32(buf + 100),
              "max_shr_pages matches offset +100");
        PROVE(out.ovr_queued_sigs == be32(buf + 128),
              "ovr_queued_sigs matches offset +128");
        REACH("decoded");
    } else {
        REACH("rejected");
    }
}

/* Arbitrary bytes handed to mvs_pgth_decode(): never read past len, and a
 * successful decode matches the big-endian BPXYPGTH header and sections. */
void check_pgth_decode(void) {
    unsigned char buf[MVS_PGTHB_LEN + MVS_PGTHC_LEN + MVS_PGTHG_LEN + 14];
    size_t len = nondet_size_t();
    ASSUME(len <= sizeof buf);
    if (len >= MVS_PGTHB_LEN) {
        uint32_t offf = be24(buf + 37);
        if (offf >= MVS_PGTHB_LEN && offf <= sizeof buf - 6)
            ASSUME(be16(buf + offf + 4) <= 8);
    }
    mvs_proc_info out = {};
    if (mvs_pgth_decode(buf, len, &out)) {
        PROVE(len >= MVS_PGTHB_LEN + MVS_PGTHC_LEN, "minimum PGTHB+PGTHC size");
        PROVE(buf[0] == 0x87u && buf[1] == 0xA3u && buf[2] == 0x88u &&
                  buf[3] == 0x82u,
              "eyecatcher is IBM-1047 gthb");
        uint32_t offc = be24(buf + 25);
        PROVE(offc >= MVS_PGTHB_LEN && offc + MVS_PGTHC_LEN <= len,
              "PGTHC in bounds");
        PROVE(out.pid == be32(buf + offc + 8), "pid matches PGTHC +8");
        PROVE(out.asid == (uint16_t)be16(buf + offc + 78),
              "asid matches PGTHC +78");
        PROVE(out.user_us == be64(buf + offc + 104),
              "user_us matches PGTHC +104");
        PROVE(out.cmd[MVS_PGTH_CMD_MAX - 1] == '\0', "cmd NUL-terminated");
        REACH("decoded");
        if (out.cmd[0])
            REACH("with_cmd");
        if (out.has_files)
            REACH("with_files");
    } else {
        REACH("rejected");
    }
}

/* Arbitrary bytes handed to mvs_csrsi_decode(): never read past len, and a
 * successful decode matches the SI00/SI11V1/SI22V1/SI22V2 big-endian fields. */
void check_csrsi_decode(void) {
    unsigned char buf[MVS_CSRSI_V1V2_LEN + 4];
    size_t len = nondet_size_t();
    ASSUME(len <= sizeof buf);
    mvs_csrsi out = {};
    if (mvs_csrsi_decode(buf, len, &out)) {
        PROVE(len >= MVS_CSRSI_V1V2_LEN,
              "decoded buffer is at least MVS_CSRSI_V1V2_LEN");
        PROVE(out.cpc_variety >= 1u && out.cpc_variety <= 3u,
              "cpc_variety in 1..3");
        PROVE(out.has_cpc || out.has_v1_cpus || out.has_lpar,
              "at least one section valid");
        if (out.has_cpc) {
            const unsigned char *s11 = buf + MVS_CSRSI_SI00_LEN;
            PROVE(out.max_pu == (uint16_t)be16(s11 + 52),
                  "max_pu matches SI11V1 +52");
            PROVE(out.cap_rating == be32(s11 + 148),
                  "cap_rating matches SI11V1 +148");
            PROVE(out.manufacturer[16] == '\0' && out.model[16] == '\0',
                  "SI11V1 strings NUL-terminated");
            REACH("with_cpc");
        }
        if (out.has_v1_cpus) {
            const unsigned char *s22v1 =
                buf + MVS_CSRSI_SI00_LEN + MVS_CSRSI_SEC_LEN;
            PROVE(out.cpu_capability == be32(s22v1 + 32),
                  "cpu_capability matches SI22V1 +32");
            PROVE(out.cpc_cfg_cpus == (uint16_t)be16(s22v1 + 38),
                  "cpc_cfg_cpus matches SI22V1 +38");
            REACH("with_v1_cpus");
        }
        if (out.has_lpar) {
            const unsigned char *s22v2 =
                buf + MVS_CSRSI_SI00_LEN + 2 * MVS_CSRSI_SEC_LEN;
            PROVE(out.lpar_num == (uint16_t)be16(s22v2 + 32),
                  "lpar_num matches SI22V2 +32");
            PROVE(out.lpar_caf == be32(s22v2 + 60),
                  "lpar_caf matches SI22V2 +60");
            PROVE(out.lpar_name[8] == '\0', "lpar_name NUL-terminated");
            REACH("with_lpar");
        }
        REACH("decoded");
    } else {
        REACH("rejected");
    }
}
