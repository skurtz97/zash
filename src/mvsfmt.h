/**
 * @file mvsfmt.h
 * @brief Formats of MVS data that zash reads: Catalog Search Interface
 *        work areas, PDS directory blocks and the TIOT.
 *
 * The decoders are plain C over byte buffers, compiled on every platform.
 * On z/OS they read what IGGCSI00, the directory and the TIOT really
 * hold. Elsewhere sys_posix.c builds the same bytes from a test catalog,
 * so the decoding (and its bounds checks) runs under ASan, UBSan,
 * Valgrind and a fuzzer long before it runs on z/OS.
 *
 * All multi-byte integers are big-endian and are read a byte at a time,
 * so nothing here depends on the host's byte order or alignment.
 */
#ifndef ZASH_MVSFMT_H
#define ZASH_MVSFMT_H

#include <stddef.h>
#include <stdint.h>

#include "linkage.h"

/** @brief Longest data set name. */
static constexpr unsigned MVS_DSN_MAX = 44;

/** @brief IBM-1047 to ISO8859-1, with z/OS's NL/LF assignment. */
extern const unsigned char mvs_e2a[256];
/** @brief ISO8859-1 to IBM-1047, the inverse of #mvs_e2a. */
extern const unsigned char mvs_a2e[256];

/** @brief What mvs_guess_charset() makes of a block of untagged text. */
typedef enum mvs_charset : uint8_t {
    CHARSET_UNKNOWN, /**< binary, empty, or no telling */
    CHARSET_ASCII,   /**< ISO8859-1 or UTF-8 */
    CHARSET_EBCDIC,  /**< IBM-1047 */
} mvs_charset;

[[nodiscard]] mvs_charset mvs_guess_charset(const unsigned char *buf, size_t n);
void mvs_from_ebcdic(char *s, size_t n);
void mvs_to_ebcdic(char *s, size_t n);
void mvs_name(const unsigned char *field, size_t n, char *dst);
MVS_STATIC void mvs_put32(unsigned char *p, uint32_t v);

/**
 * @brief Called with each name a listing finds.
 * @param name The name, in the program's character set.
 * @param type For catalog entries the CSI entry type as an ASCII letter
 *             ('A' non-VSAM, 'X' alias, ...). 0 for members and DD names.
 * @param arg  Caller's context.
 */
typedef void mvs_name_fn(const char *name, char type, void *arg);

/* ---- Catalog Search Interface ----------------------------------------- */

/** @brief Selection criteria with one field name (CSIFIELD). */
static constexpr unsigned CSI_FIELD_LEN = 162;
/** @brief Smallest work area worth passing. */
static constexpr unsigned CSI_WORK_MIN = 1024;

/**
 * @brief The three areas of a CSI call, as IGGCSI00 sees them.
 *
 * On z/OS all three must be 31-bit addresses (below 2 GB), because
 * IGGCSI00 is AMODE 31.
 */
typedef struct csi_area {
    unsigned char *reason; /**< 4 bytes: module ID, reason, return code */
    unsigned char *field;  /**< CSI_FIELD_LEN bytes of selection criteria */
    unsigned char *work;   /**< return work area */
    uint32_t worklen;      /**< its size */
} csi_area;

/**
 * @brief Performs one IGGCSI00 call on an area.
 * @return The return code in register 15 (0 OK, 4 some entries in
 *         error, 8 and up the request failed).
 */
typedef int csi_call_fn(csi_area *a, void *ctx);

MVS_STATIC bool csi_filter_ok(const char *filter);
MVS_STATIC bool mvs_dsn_ok(const char *dsn);
bool mvs_is_path(const char *path);

/** @brief What an MVS name is, as `test` asks (sys_mvs_stat()). */
typedef enum mvs_kind : uint8_t {
    MVSK_NONE,   /**< not there, or not something zash can tell exists */
    MVSK_EXISTS, /**< there, kind not asked for or not known */
    MVSK_SEQ,    /**< a sequential data set (or concatenated sequential DD) */
    MVSK_PDS,    /**< a PDS or PDSE named without a member */
    MVSK_MEMBER, /**< a member (or a GDG generation) */
    MVSK_VSAM,   /**< a VSAM cluster, AIX, or path (KSDS, ESDS, RRDS, LDS) */
    MVSK_GDG,    /**< a generation data group base */
} mvs_kind;

/** @brief An MVS path taken apart by mvs_split(). */
typedef struct mvs_parts {
    bool dd;                    /**< `//DD:NAME`, not `//'DSN'` */
    char name[MVS_DSN_MAX + 1]; /**< data set or DD name, upper case */
    char member[9];             /**< what was in parentheses, or "" */
} mvs_parts;

/** @brief Context for mvs_find_name() callbacks when looking up one name. */
typedef struct mvs_find {
    const char *want;
    bool found;
    char type; /**< CSI entry type ('A', 'B', 'C', 'G', 'H', 'R', 'X') */
} mvs_find;

void mvs_find_name(const char *name, char type, void *arg);
mvs_kind mvs_kind_from_csi(char type);

[[nodiscard]] bool mvs_split(const char *path, mvs_parts *out);
MVS_STATIC void csi_build(unsigned char *field, const char *filter);
[[nodiscard]] MVS_STATIC bool csi_parse(const unsigned char *work,
                                        size_t worklen, mvs_name_fn *fn,
                                        void *arg);
[[nodiscard]] bool csi_search(const char *filter, csi_area *a,
                              csi_call_fn *call, void *ctx, mvs_name_fn *fn,
                              void *arg, bool *truncated);

/* ---- PDS directories and the TIOT -------------------------------------- */

/** @brief Size of a PDS directory block. */
static constexpr unsigned PDS_DIRBLK = 256;

[[nodiscard]] bool pds_parse_block(const unsigned char *blk, mvs_name_fn *fn,
                                   void *arg, bool *end);
[[nodiscard]] bool tiot_parse(const unsigned char *entries, size_t maxlen,
                              mvs_name_fn *fn, void *arg);

#endif
