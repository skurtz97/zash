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
void mvs_put32(unsigned char *p, uint32_t v);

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

/* ---- OMVS resource monitor (BPX4RMG / BPXYRMON) ----------------------- */

/**
 * @brief Byte length of the BPXYRMON control block (`SYS1.MACLIB(BPXYRMON)` on
 *        z/OS 3.1; note `bpxb100_v3r2` PDF omits `RMONMAXSHRPAGES` at +100).
 */
static constexpr size_t MVS_RMON_LEN = 132;

/** @brief Decoded BPXYRMON system-wide OMVS resource metrics. */
typedef struct mvs_rmon {
    uint32_t syscalls;        /**< total OMVS syscalls (wrapping) */
    uint32_t cputime;         /**< kernel CPU time, hundredths of a second */
    uint32_t ovr_proc;        /**< MAXPROCSYS overruns */
    uint32_t ovr_uid;         /**< MAXUIDS overruns */
    uint32_t ovr_pruid;       /**< MAXPROCUSER overruns */
    uint16_t max_proc;        /**< MAXPROCSYS */
    uint16_t max_uid;         /**< MAXUIDS */
    uint16_t max_pruid;       /**< MAXPROCUSER */
    uint16_t num_proc;        /**< current processes */
    uint16_t num_uid;         /**< current active UIDs */
    uint32_t ovr_ipc_msgnids; /**< IPC message queue ID overruns */
    uint32_t ovr_ipc_semnids; /**< IPC semaphore ID overruns */
    uint32_t ovr_ipc_shmnids; /**< IPC shared memory ID overruns */
    uint32_t ovr_ipc_shmspgs; /**< IPC shared memory page overruns */
    uint32_t max_ipc_msgnids; /**< max IPC message queue IDs */
    uint32_t max_ipc_semnids; /**< max IPC semaphore IDs */
    uint32_t max_ipc_shmnids; /**< max IPC shared memory IDs */
    uint32_t max_ipc_shmspgs; /**< max IPC shared memory pages */
    uint32_t num_ipc_msgnids; /**< current IPC message queue IDs */
    uint32_t num_ipc_semnids; /**< current IPC semaphore IDs */
    uint32_t num_ipc_shmnids; /**< current IPC shared memory IDs */
    uint32_t num_ipc_shmspgs; /**< current IPC shared memory pages */
    uint32_t ovr_mmap_area;   /**< mmap area page overruns */
    uint32_t max_mmap_area;   /**< max mmap area pages */
    uint32_t num_mmap_pages;  /**< current mmap pages in use */
    uint32_t max_shr_pages;   /**< MAXSHAREPAGES() */
    uint32_t num_shr_pages;   /**< current shared storage pages */
    uint32_t ovr_shr_pages;   /**< shared storage page overruns */
    uint32_t max_shrlib_rgn;  /**< SHRLIBRGNSIZE max (MB) */
    uint32_t cur_shrlib_rgn;  /**< SHRLIBRGNSIZE current (MB) */
    uint32_t ovr_shrlib_rgn;  /**< SHRLIBRGNSIZE overruns */
    uint32_t max_queued_sigs; /**< MAXQUEUEDSIGS per process */
    uint32_t ovr_queued_sigs; /**< MAXQUEUEDSIGS overruns */
} mvs_rmon;

[[nodiscard]] bool mvs_rmon_decode(const unsigned char *buf, size_t len,
                                   mvs_rmon *out);

/* ---- OMVS process/thread inquiry (BPX4GTH / BPXYPGTH) ----------------- */

/** @brief Input area length for BPX4GTH (`PGTHA`, SYS1.MACLIB(BPXYPGTH)). */
static constexpr size_t MVS_PGTHA_LEN = 26;
/** @brief Output header length (`PGTHB`). */
static constexpr size_t MVS_PGTHB_LEN = 52;
/** @brief Process data area length (`PGTHC`). */
static constexpr size_t MVS_PGTHC_LEN = 140;
/** @brief File data header length (`PGTHG`). */
static constexpr size_t MVS_PGTHG_LEN = 68;
/** @brief Maximum decoded command-line buffer size (including NUL). */
static constexpr size_t MVS_PGTH_CMD_MAX = 256;

/** @brief Decoded BPXYPGTH process, command, and file-table metrics. */
typedef struct mvs_proc_info {
    uint32_t pid;
    uint32_t ppid;
    uint32_t pgid;
    uint32_t sid;
    uint32_t euid;
    uint32_t ruid;
    uint32_t egid;
    uint32_t rgid;
    uint32_t syscalls;
    uint32_t usertime;          /**< user CPU time, hundredths of a second */
    uint32_t systime;           /**< system CPU time, hundredths of a second */
    uint64_t user_us;           /**< user CPU time, microseconds */
    uint64_t sys_us;            /**< system CPU time, microseconds */
    uint16_t threads;           /**< current thread count */
    uint16_t asid;              /**< address space ID */
    uint32_t memlimit_val;      /**< MEMLIMIT value (bytes if mult == 0) */
    char memlimit_mult;         /**< 'K'/'M'/'G'/'T'/'P', or 0 */
    uint32_t memusage_val;      /**< MEMUSAGE value (bytes if mult == 0) */
    char memusage_mult;         /**< 'K'/'M'/'G'/'T'/'P', or 0 */
    bool has_files;             /**< true if PGTHG was present */
    uint32_t open_files;        /**< open file entries (PGTHGCOUNT) */
    char jobname[9];            /**< MVS job name (ASCII) */
    char loginname[9];          /**< login/user name (ASCII) */
    char cmd[MVS_PGTH_CMD_MAX]; /**< command line (ASCII) */
} mvs_proc_info;

[[nodiscard]] bool mvs_pgth_decode(const unsigned char *buf, size_t len,
                                   mvs_proc_info *out);

/* ---- CPC / LPAR hardware information (CSRSI / CSRSIIDF) --------------- */

/** @brief Header length (`SI00`, SYS1.MACLIB(CSRSIIDF)). */
static constexpr size_t MVS_CSRSI_SI00_LEN = 64;
/** @brief Length of each 4 KB STSI section (`SI11V1`, `SI22V1`, `SI22V2`). */
static constexpr size_t MVS_CSRSI_SEC_LEN = 4096;
/** @brief Output area length for V1CPC_MACHINE + V2CPC_LPAR (`SIV1V2`). */
static constexpr size_t MVS_CSRSI_V1V2_LEN =
    MVS_CSRSI_SI00_LEN + 3 * MVS_CSRSI_SEC_LEN;

/** @brief Decoded CSRSI `SIV1V2` CPC and LPAR hardware information. */
typedef struct mvs_csrsi {
    uint8_t cpc_variety; /**< 1=Machine, 2=LPAR, 3=VM */
    bool has_cpc;        /**< SI11V1 valid */
    bool has_v1_cpus;    /**< SI22V1 valid */
    bool has_lpar;       /**< SI22V2 valid */
    /* SI11V1 (CPC general info) */
    char manufacturer[17];
    char type[5];
    uint16_t max_pu;
    char model[17];
    char model_cap_id[17];
    char sequence[17];
    char plant[5];
    uint32_t cap_rating;
    /* SI22V1 (CPC physical CPU set) */
    uint32_t cpu_capability;
    uint16_t cpc_total_cpus;
    uint16_t cpc_cfg_cpus;
    uint16_t cpc_stby_cpus;
    uint16_t cpc_rsv_cpus;
    /* SI22V2 (LPAR logical CPU set) */
    uint16_t lpar_num;
    uint8_t lpar_flags; /**< 0x80=dedicated, 0x40=shared, 0x20=ulimit */
    uint16_t lpar_total_cpus;
    uint16_t lpar_cfg_cpus;
    uint16_t lpar_stby_cpus;
    uint16_t lpar_rsv_cpus;
    char lpar_name[9];
    uint32_t lpar_caf; /**< capability adjustment factor (0..1000) */
    uint16_t lpar_ded_cpus;
    uint16_t lpar_shr_cpus;
} mvs_csrsi;

[[nodiscard]] bool mvs_csrsi_decode(const unsigned char *buf, size_t len,
                                    mvs_csrsi *out);

#endif
