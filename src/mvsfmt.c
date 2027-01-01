/**
 * @file mvsfmt.c
 * @brief Decoding of MVS data: CSI work areas, PDS directories, the TIOT.
 *
 * See mvsfmt.h.  Every decoder takes the length of what it may read and
 * stops, returning false, at the first entry that would run past it or
 * that cannot be valid.  Nothing is trusted to be well formed: the
 * fuzz/mvsfmt target feeds these functions arbitrary bytes.
 */
#include "mvsfmt.h"

#include <ctype.h>
#include <stdint.h>
#include <string.h>

#include "charset.h"
#include "vector.h"

const unsigned char mvs_e2a[256] = {
    0x00, 0x01, 0x02, 0x03, 0x9c, 0x09, 0x86, 0x7f, 0x97, 0x8d, 0x8e, 0x0b,
    0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x9d, 0x0a, 0x08, 0x87,
    0x18, 0x19, 0x92, 0x8f, 0x1c, 0x1d, 0x1e, 0x1f, 0x80, 0x81, 0x82, 0x83,
    0x84, 0x85, 0x17, 0x1b, 0x88, 0x89, 0x8a, 0x8b, 0x8c, 0x05, 0x06, 0x07,
    0x90, 0x91, 0x16, 0x93, 0x94, 0x95, 0x96, 0x04, 0x98, 0x99, 0x9a, 0x9b,
    0x14, 0x15, 0x9e, 0x1a, 0x20, 0xa0, 0xe2, 0xe4, 0xe0, 0xe1, 0xe3, 0xe5,
    0xe7, 0xf1, 0xa2, 0x2e, 0x3c, 0x28, 0x2b, 0x7c, 0x26, 0xe9, 0xea, 0xeb,
    0xe8, 0xed, 0xee, 0xef, 0xec, 0xdf, 0x21, 0x24, 0x2a, 0x29, 0x3b, 0x5e,
    0x2d, 0x2f, 0xc2, 0xc4, 0xc0, 0xc1, 0xc3, 0xc5, 0xc7, 0xd1, 0xa6, 0x2c,
    0x25, 0x5f, 0x3e, 0x3f, 0xf8, 0xc9, 0xca, 0xcb, 0xc8, 0xcd, 0xce, 0xcf,
    0xcc, 0x60, 0x3a, 0x23, 0x40, 0x27, 0x3d, 0x22, 0xd8, 0x61, 0x62, 0x63,
    0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0xab, 0xbb, 0xf0, 0xfd, 0xfe, 0xb1,
    0xb0, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e, 0x6f, 0x70, 0x71, 0x72, 0xaa, 0xba,
    0xe6, 0xb8, 0xc6, 0xa4, 0xb5, 0x7e, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78,
    0x79, 0x7a, 0xa1, 0xbf, 0xd0, 0x5b, 0xde, 0xae, 0xac, 0xa3, 0xa5, 0xb7,
    0xa9, 0xa7, 0xb6, 0xbc, 0xbd, 0xbe, 0xdd, 0xa8, 0xaf, 0x5d, 0xb4, 0xd7,
    0x7b, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0xad, 0xf4,
    0xf6, 0xf2, 0xf3, 0xf5, 0x7d, 0x4a, 0x4b, 0x4c, 0x4d, 0x4e, 0x4f, 0x50,
    0x51, 0x52, 0xb9, 0xfb, 0xfc, 0xf9, 0xfa, 0xff, 0x5c, 0xf7, 0x53, 0x54,
    0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0xb2, 0xd4, 0xd6, 0xd2, 0xd3, 0xd5,
    0x30, 0x31, 0x32, 0x33, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0xb3, 0xdb,
    0xdc, 0xd9, 0xda, 0x9f,
};

const unsigned char mvs_a2e[256] = {
    0x00, 0x01, 0x02, 0x03, 0x37, 0x2d, 0x2e, 0x2f, 0x16, 0x05, 0x15, 0x0b,
    0x0c, 0x0d, 0x0e, 0x0f, 0x10, 0x11, 0x12, 0x13, 0x3c, 0x3d, 0x32, 0x26,
    0x18, 0x19, 0x3f, 0x27, 0x1c, 0x1d, 0x1e, 0x1f, 0x40, 0x5a, 0x7f, 0x7b,
    0x5b, 0x6c, 0x50, 0x7d, 0x4d, 0x5d, 0x5c, 0x4e, 0x6b, 0x60, 0x4b, 0x61,
    0xf0, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0x7a, 0x5e,
    0x4c, 0x7e, 0x6e, 0x6f, 0x7c, 0xc1, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7,
    0xc8, 0xc9, 0xd1, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xe2,
    0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xad, 0xe0, 0xbd, 0x5f, 0x6d,
    0x79, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89, 0x91, 0x92,
    0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6,
    0xa7, 0xa8, 0xa9, 0xc0, 0x4f, 0xd0, 0xa1, 0x07, 0x20, 0x21, 0x22, 0x23,
    0x24, 0x25, 0x06, 0x17, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x09, 0x0a, 0x1b,
    0x30, 0x31, 0x1a, 0x33, 0x34, 0x35, 0x36, 0x08, 0x38, 0x39, 0x3a, 0x3b,
    0x04, 0x14, 0x3e, 0xff, 0x41, 0xaa, 0x4a, 0xb1, 0x9f, 0xb2, 0x6a, 0xb5,
    0xbb, 0xb4, 0x9a, 0x8a, 0xb0, 0xca, 0xaf, 0xbc, 0x90, 0x8f, 0xea, 0xfa,
    0xbe, 0xa0, 0xb6, 0xb3, 0x9d, 0xda, 0x9b, 0x8b, 0xb7, 0xb8, 0xb9, 0xab,
    0x64, 0x65, 0x62, 0x66, 0x63, 0x67, 0x9e, 0x68, 0x74, 0x71, 0x72, 0x73,
    0x78, 0x75, 0x76, 0x77, 0xac, 0x69, 0xed, 0xee, 0xeb, 0xef, 0xec, 0xbf,
    0x80, 0xfd, 0xfe, 0xfb, 0xfc, 0xba, 0xae, 0x59, 0x44, 0x45, 0x42, 0x46,
    0x43, 0x47, 0x9c, 0x48, 0x54, 0x51, 0x52, 0x53, 0x58, 0x55, 0x56, 0x57,
    0x8c, 0x49, 0xcd, 0xce, 0xcb, 0xcf, 0xcc, 0xe1, 0x70, 0xdd, 0xde, 0xdb,
    0xdc, 0x8d, 0x8e, 0xdf,
};

#ifdef __MVS__
/**
 * @brief Hardware-accelerated in-place byte translation using z/Architecture
 *        TR (256 bytes per instruction) and EXRL for the trailing 1..255 bytes.
 *
 * Uses "a" constraints (R1..R15) so R0 is never chosen as base or EXRL length.
 */
static inline void mvs_tr(char *s, size_t n, const unsigned char tbl[256]) {
    while (n >= 256) {
        __asm__ volatile(" TR 0(256,%0),0(%1)" : : "a"(s), "a"(tbl) : "memory");
        s += 256;
        n -= 256;
    }
    if (n > 0) {
        size_t len = n - 1;
        __asm__ volatile(" EXRL %0,TR%=T\n"
                         " J TR%=E\n"
                         "TR%=T TR 0(1,%1),0(%2)\n"
                         "TR%=E DS 0H"
                         :
                         : "a"(len), "a"(s), "a"(tbl)
                         : "memory");
    }
}
#endif

/**
 * @brief Convert IBM-1047 text to the program's character set, in place.
 */
void mvs_from_ebcdic(char *s, size_t n) {
#ifdef __MVS__
    mvs_tr(s, n, mvs_e2a);
#else
    for (size_t i = 0; i < n; i++)
        s[i] = (char)mvs_e2a[(unsigned char)s[i]];
#endif
}

/**
 * @brief Convert program text to IBM-1047, in place.
 */
void mvs_to_ebcdic(char *s, size_t n) {
#ifdef __MVS__
    mvs_tr(s, n, mvs_a2e);
#else
    for (size_t i = 0; i < n; i++)
        s[i] = (char)mvs_a2e[(unsigned char)s[i]];
#endif
}

/** @brief Is `c` a control character that ordinary text does not hold? */
static bool text_stranger(unsigned char c) {
    return (c < ' ' && c != '\t' && c != '\n' && c != '\f' && c != '\r') ||
           c == CH_DEL;
}

/** @brief Is the block well-formed UTF-8?  A sequence cut off at the end is. */
static bool utf8_ok(const unsigned char *buf, size_t n) {
    unsigned more = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = buf[i];
        if (more) {
            if ((c & 0xc0) != 0x80)
                return false;
            more--;
        } else if (c >= 0xc2 && c <= 0xf4) {
            more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : 1;
        } else if (c >= 0x80) {
            return false;
        }
    }
    return true;
}

/**
 * @brief Say which character set a block of untagged text is in.
 *
 * Each byte is read both ways, and a reading that yields a control
 * character text does not hold is ruled out.  That settles nearly every
 * file: an ASCII newline, blank or digit is a control character in
 * IBM-1047, and an IBM-1047 newline is one in ASCII.  Binary data fails
 * both readings.
 *
 * What passes both is a single unfinished line without blanks or digits.
 * Seven-bit bytes are then ASCII, because every IBM-1047 letter is above
 * 0x80.  Otherwise it is IBM-1047 if that makes it all seven-bit
 * characters and it is not UTF-8 as it stands.
 *
 * @return CHARSET_UNKNOWN for an empty block, binary data, or no telling.
 */
mvs_charset mvs_guess_charset(const unsigned char *buf, size_t n) {
    bool ascii = n > 0;
    bool ebcdic = n > 0;
    bool ascii7 = true;
    bool ebcdic7 = true;
    for (size_t i = 0; i < n; i++) {
        unsigned char e = mvs_e2a[buf[i]];
        if (text_stranger(buf[i]))
            ascii = false;
        if (text_stranger(e) || (e >= 0x80 && e < 0xa0))
            ebcdic = false;
        if (buf[i] >= 0x80)
            ascii7 = false;
        if (e >= 0x80)
            ebcdic7 = false;
    }
    if (ascii != ebcdic)
        return ascii ? CHARSET_ASCII : CHARSET_EBCDIC;
    if (!ascii)
        return CHARSET_UNKNOWN;
    if (ascii7)
        return CHARSET_ASCII;
    return ebcdic7 && !utf8_ok(buf, n) ? CHARSET_EBCDIC : CHARSET_UNKNOWN;
}
/** @brief EBCDIC blank, as MVS pads names. */
static constexpr unsigned char EB_BLANK = 0x40;

/**
 * @brief Copy a blank-padded EBCDIC name field to a C string.
 * @param field The field (not NUL-terminated).
 * @param n     Its length.
 * @param dst   Receives the trimmed name. At least n+1 bytes.
 */
void mvs_name(const unsigned char *field, size_t n, char *dst) {
#ifdef __clang__
#pragma clang loop unroll(disable)
#endif
    while (n && (field[n - 1] == EB_BLANK || field[n - 1] == 0))
        n--;
    memcpy(dst, field, n);
    dst[n] = '\0';
    mvs_from_ebcdic(dst, n);
}

/** @brief Read a big-endian halfword. */
static uint32_t be16(const unsigned char *p) {
    return (uint32_t)p[0] << 8 | p[1];
}

/** @brief Read a big-endian 24-bit unsigned integer. */
static uint32_t be24(const unsigned char *p) {
    return (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
}

/** @brief Read a big-endian fullword. */
static uint32_t be32(const unsigned char *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 |
           p[3];
}

/** @brief Read a big-endian doubleword. */
static uint64_t be64(const unsigned char *p) {
    return (uint64_t)be32(p) << 32 | be32(p + 4);
}

/** @brief Store a big-endian fullword. */
void mvs_put32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

/** @brief mvs_name_fn callback that records whether `f->want` was seen. */
void mvs_find_name(const char *name, char type, void *arg) {
    mvs_find *f = arg;
    if (!strcmp(name, f->want)) {
        f->found = true;
        f->type = type;
    }
}

/** @brief Classify a CSI entry type when fopen() cannot open it directly. */
mvs_kind mvs_kind_from_csi(char type) {
    switch (type) {
    case 'C':
    case 'G':
    case 'R':
        return MVSK_VSAM;
    case 'B':
        return MVSK_GDG;
    default:
        return MVSK_NONE;
    }
}

/*
 * Selection criteria (CSIFIELD), z/OS DFSMS Managing Catalogs:
 *
 * | Offset | Len | Field    |                                         |
 * |--------|-----|----------|-----------------------------------------|
 * | 0      | 44  | CSIFILTK | generic filter key                      |
 * | 44     | 44  | CSICATNM | catalog name, blank: all                |
 * | 88     | 44  | CSIRESNM | resume name (set by CSI)                |
 * | 132    | 16  | CSIDTYPS | entry types, blank: all                 |
 * | 148    | 1   | CSICLDI  | Y: return data or index components      |
 * | 149    | 1   | CSIRESUM | Y: resume (set by CSI)                  |
 * | 150    | 1   | CSIS1CAT | Y: search one catalog only              |
 * | 151    | 1   | CSIOPTNS | F: fullword lengths, else halfword      |
 * | 152    | 2   | CSINUMEN | number of field names                   |
 * | 154    | 8   | CSIFLDNM | field names                             |
 */
static constexpr unsigned CSIFILTK = 0;   /**< +0, length of the filter key */
static constexpr unsigned CSIDTYPS = 132; /**< entry types to return */
static constexpr unsigned CSIRESUM = 149; /**< Y: return error information */
static constexpr unsigned CSIS1CAT = 150; /**< Y: search one catalog only */
static constexpr unsigned CSINUMEN = 152; /**< number of field names */

/* Return work area, the first field of it (see csi_parse()). */
static constexpr unsigned CSIREQLN = 4; /**< length of the entry that failed */

/*
 * Return work area: CSIUSRLN +0 (4, set by the caller), CSIREQLN +4,
 * CSIUSDLN +8, CSINUMFD +12 (2). Entries start at +14.  Each entry is
 * flags (1), type (1), name (44), then either 4 bytes of return
 * information (a catalog entry, type '0', or an entry in error, flag
 * X'40') or, with halfword lengths, CSITOTLN (2) counting itself, two
 * reserved bytes, one length per field and the fields.
 */
static constexpr unsigned CSIUSDLN = 8; /**< bytes of return information used */
static constexpr unsigned CSI_FIRST = 14;  /**< offset of the first entry */
static constexpr unsigned CSIE_NAME = 2;   /**< name, within an entry */
static constexpr unsigned CSIE_FIXED = 46; /**< bytes before the lengths */
static constexpr unsigned CSIE_RETINFO =
    50; /**< bytes of an entry with return info */
static constexpr unsigned char CSIENTER =
    0x40; /**< CSIEFLAG: error, return info follows */
static constexpr unsigned char EB_ZERO =
    0xf0; /* CSIETYPE of a catalog entry, EBCDIC '0' */
static constexpr unsigned char EB_Y = 0xe8; /* EBCDIC 'Y' */

/**
 * @brief Is this a filter key the CSI accepts?
 *
 * 1 to 44 characters. Qualifiers of 1 to 8 characters, separated by
 * single dots. Letters, digits, national characters, `-`, and the
 * wildcards `%`, `*` and `**`.  The first qualifier must not be all
 * wildcard: a search of every catalog for every name is never what Tab
 * means.  Checking here means a typo costs nothing and a hostile
 * prompt line cannot reach the catalog with anything odd.
 */
MVS_STATIC bool csi_filter_ok(const char *filter) {
    size_t len = strlen(filter);
    if (len == 0 || len > MVS_DSN_MAX)
        return false;
    size_t qlen = 0;
    bool first = true;
    bool literal = false;
    for (const char *p = filter;; p++) {
        if (*p == '.' || !*p) {
            if (qlen == 0 || qlen > 8 || (first && !literal))
                return false;
            if (!*p)
                return true;
            qlen = 0;
            first = false;
            continue;
        }
        unsigned char c = (unsigned char)*p;
        if (c == '*' && p[1] == '*') {
            /* Managing Catalogs, Ch. 11, p. 205: "**" must stand alone as a
             * qualifier (preceded and followed by '.' or start/end). */
            if (qlen != 0 || (p[2] != '.' && p[2] != '\0'))
                return false;
            qlen = 2;
            p++;
            continue;
        }
        if (isupper(c) || isdigit(c) || c == '@' || c == '#' || c == '$' ||
            c == '-')
            literal = true;
        else if (c != '%' && c != '*')
            return false;
        qlen++;
    }
}

/**
 * @brief Is this a valid data set name (no wildcards)?
 */
MVS_STATIC bool mvs_dsn_ok(const char *dsn) {
    return !strpbrk(dsn, "%*") && csi_filter_ok(dsn);
}

/**
 * @brief Does a path name an MVS data set (`//'...'`) or DD (`//DD:...`)?
 *
 * A bare `//NAME` is not matched: POSIX allows leading `//` paths and
 * zash does not guess a user's high-level qualifier.
 */
bool mvs_is_path(const char *path) {
    if (path[0] != '/' || path[1] != '/')
        return false;
    if (path[2] == '\'')
        return true;
    return (path[2] == 'D' || path[2] == 'd') &&
           (path[3] == 'D' || path[3] == 'd') && path[4] == ':';
}

/** @brief A character of a DD name, member name or relative generation. */
static bool mvs_name_char(int c) {
    return isupper(c) || isdigit(c) || c == '@' || c == '#' || c == '$';
}

/**
 * @brief Take an MVS path apart: `//'DSN'`, `//'DSN(MEM)'`, `//DD:NAME` or
 *        `//DD:NAME(MEM)`, case-insensitively.
 *
 * The part in parentheses is a member name or, for a generation data
 * group, a relative generation such as `0`, `+1` or `-2`: up to 8
 * characters of a name, digits, `+` and `-`, which the open interprets.
 *
 * @param path A path mvs_is_path() accepts.
 * @param out  Receives the parts, names folded to upper case.
 * @return false if the path is not a well-formed name, which no data set
 *         or DD can have.
 */
bool mvs_split(const char *path, mvs_parts *out) {
    *out = (mvs_parts){.dd = false};
    if (!mvs_is_path(path))
        return false;
    const char *p = path + 2;
    size_t len;
    if (*p == '\'') {
        p++;
        len = strlen(p);
        if (len < 2 || p[len - 1] != '\'')
            return false;
        len--;
    } else {
        out->dd = true;
        p += 3; /* DD: */
        len = strlen(p);
    }
    const char *paren = memchr(p, '(', len);
    size_t nlen = paren ? (size_t)(paren - p) : len;
    if (paren) {
        if (len < nlen + 3 || p[len - 1] != ')')
            return false;
        size_t mlen = len - nlen - 2; /* without ( and ) */
        if (mlen > 8)
            return false;
        for (size_t i = 0; i < mlen; i++) {
            int c = toupper((unsigned char)paren[1 + i]);
            if (!mvs_name_char(c) && c != '+' && c != '-')
                return false;
            out->member[i] = (char)c;
        }
    }
    if (nlen == 0 || nlen > (out->dd ? 8 : MVS_DSN_MAX))
        return false;
    simd_ascii_upper(out->name, p, nlen);
    if (out->dd) {
        for (size_t i = 0; i < nlen; i++)
            if (!mvs_name_char((unsigned char)out->name[i]))
                return false;
        return isdigit((unsigned char)out->name[0]) == 0;
    }
    return mvs_dsn_ok(out->name);
}

/**
 * @brief Fill in the selection criteria for a name-only search.
 *
 * Zero field names are requested (CSINUMEN = 0, valid per Managing
 * Catalogs, Chapter 11): each returned entry is then a uniform 50 bytes
 * (46 fixed + 4-byte CSITOTLN/reserved header), and Catalog Management
 * does not have to unpack VOLSER or VVDS data for completion.
 *
 * @param field  CSI_FIELD_LEN bytes.
 * @param filter A key that passed csi_filter_ok().
 */
MVS_STATIC void csi_build(unsigned char *field, const char *filter) {
    memset(field, EB_BLANK, CSI_FIELD_LEN);
    size_t len = strlen(filter);
    memcpy(field + CSIFILTK, filter, len);
    mvs_to_ebcdic((char *)field + CSIFILTK, len);
    /*
     * CSIS1CAT: search one catalog.  The filter's first qualifier is the
     * high-level qualifier, and "caution should be exercised in using high-
     * level qualifiers that contain generic filters because multiple catalogs
     * can be searched" -- every alias it matches, plus the master, which is
     * not something a Tab key should do (Managing Catalogs, CSICATNM).
     */
    field[CSIS1CAT] = EB_Y;
    /*
     * Entry types in IBM-1047: non-VSAM (A), GDG base (B), VSAM cluster (C),
     * alternate index (G), generation data set (H), VSAM path (R).  When the
     * filter has a dot (multi-qualifier), also include dataset aliases (X);
     * single-qualifier filters omit X so master-catalog HLQ aliases do not
     * pollute HLQ completion.  Pre-encoded in IBM-1047 to avoid a runtime
     * translation call on every CSI search.
     */
    static constexpr unsigned char dtyps_base[8] = {
        0xC1, 0xC2, 0xC3, 0xC7, 0xC8, 0xD9, 0x40, 0x40, /* "ABCGHR  " */
    };
    static constexpr unsigned char dtyps_alias[8] = {
        0xC1, 0xC2, 0xC3, 0xC7, 0xC8, 0xD9, 0xE7, 0x40, /* "ABCGHRX " */
    };
    memcpy(field + CSIDTYPS, strchr(filter, '.') ? dtyps_alias : dtyps_base, 8);
    field[CSINUMEN] = 0;
    field[CSINUMEN + 1] = 0;
}

/**
 * @brief Report the entries in a CSI return work area.
 *
 * Catalog entries, entries in error and user catalog connectors are
 * skipped. Every other entry's name is passed to `fn` with its type.
 *
 * @param work    The work area.
 * @param worklen Its size: nothing past it is read, whatever CSIUSDLN says.
 * @param fn      Called with each name.
 * @param arg     Passed to `fn`.
 * @return false if the area is malformed (decoding stops there).
 */
MVS_STATIC bool csi_parse(const unsigned char *work, size_t worklen,
                          mvs_name_fn *fn, void *arg) {
    if (worklen < CSI_FIRST)
        return false;
    size_t used = be32(work + CSIUSDLN);
    if (used > worklen || used < CSI_FIRST)
        return false;
    for (size_t off = CSI_FIRST; off < used;) {
        if (used - off < CSIE_FIXED)
            return false;
        const unsigned char *e = work + off;
        if (e[1] == EB_ZERO || (e[0] & CSIENTER)) {
            if (used - off < CSIE_RETINFO)
                return false;
            off += CSIE_RETINFO;
            continue;
        }
        if (used - off < CSIE_FIXED + 2)
            return false;
        size_t total = be16(e + CSIE_FIXED);
        if (total < 4 || total > used - off - CSIE_FIXED)
            return false; /* also guarantees progress */
        char name[MVS_DSN_MAX + 1];
        mvs_name(e + CSIE_NAME, MVS_DSN_MAX, name);
        /* In an EBCDIC build the byte already is the character. */
        char type = (char)mvs_e2a[e[1]];
        if (type != 'U' && name[0])
            fn(name, type, arg);
        off += CSIE_FIXED + total;
    }
    return true;
}

/**
 * @brief Most IGGCSI00 calls for one search.
 *
 * One call fills an 8 KB work area with up to 162 entries (50 bytes each
 * with CSINUMEN = 0) -- enough for most HLQs in a single CAS trip while
 * staying well below 32 KB/64 KB.  Stopping after one call never hammers
 * the Catalog Address Space with resume loops; if CSIRESUM is 'Y' on
 * return, the caller tells the user to narrow the prefix.
 */
static constexpr int CSI_MAX_CALLS = 1;

/**
 * @brief Search the catalog: build the criteria, call once, and decode.
 *
 * @param filter    Filter key (checked with csi_filter_ok()).
 * @param a         The areas to use. `a->worklen` >= CSI_WORK_MIN.
 * @param call      Performs one IGGCSI00 call.
 * @param ctx       Passed to `call`.
 * @param fn        Called with each name.
 * @param arg       Passed to `fn`.
 * @param truncated Set to true if more entries exist in the catalog than
 *                  fit in one work area (CSIRESUM == 'Y' or CSIREQLN too
 *                  large), else false. May be nullptr.
 * @return false if the filter is bad, the CSI failed, or the work area
 *         was malformed.
 */
bool csi_search(const char *filter, csi_area *a, csi_call_fn *call, void *ctx,
                mvs_name_fn *fn, void *arg, bool *truncated) {
    if (truncated)
        *truncated = false;
    if (!csi_filter_ok(filter) || a->worklen < CSI_WORK_MIN)
        return false;
    csi_build(a->field, filter);
    for (int i = 0; i < CSI_MAX_CALLS; i++) {
        memset(a->reason, 0, 4);
        mvs_put32(a->work, a->worklen);
        mvs_put32(a->work + CSIUSDLN, 0);
        if (call(a, ctx) > 4)
            return false;
        bool need_more = be32(a->work + CSIREQLN) > a->worklen;
        if (!csi_parse(a->work, a->worklen, fn, arg))
            return false;
        if (need_more || a->field[CSIRESUM] == EB_Y) {
            if (truncated)
                *truncated = true;
            return true;
        }
        return true;
    }
    return true;
}

/**
 * @brief Report the member names in one PDS directory block.
 *
 * A block is a halfword count of the bytes used (counting itself),
 * then entries: name (8), TTR (3), and a byte whose low five bits are
 * the number of halfwords of user data that follow.  A name of eight
 * X'FF' ends the directory.  Alias entries (bit X'80') are reported
 * like members.
 *
 * @param blk PDS_DIRBLK bytes.
 * @param fn  Called with each name.
 * @param arg Passed to `fn`.
 * @param end Set to true at the end of the directory.
 * @return false if the block is malformed.
 */
bool pds_parse_block(const unsigned char *blk, mvs_name_fn *fn, void *arg,
                     bool *end) {
    size_t used = be16(blk);
    if (used < 2 || used > PDS_DIRBLK)
        return false;
    for (size_t off = 2; off < used;) {
        if (used - off < 8)
            return false;
        const unsigned char *e = blk + off;
        static const unsigned char last[8] = {
            0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
        };
        if (!memcmp(e, last, 8)) {
            *end = true;
            return true;
        }
        if (used - off < 12)
            return false;
        size_t len = 12 + (size_t)(e[11] & 0x1f) * 2;
        if (len > used - off)
            return false;
        char name[9];
        mvs_name(e, 8, name);
        if (name[0])
            fn(name, 0, arg);
        off += len;
    }
    return true;
}

/**
 * @brief Report the DD names in the entries of a TIOT.
 *
 * Each entry starts with its length (TIOELNGH, 1 byte. 0 ends the
 * table) and has the DD name at +4 (TIOEDDNM, 8).  A blank name is a
 * concatenated data set. A name starting X'00' is a freed DD.  Names
 * are reported once each.
 *
 * @param entries The first entry (TIOT + 24).
 * @param maxlen  Most bytes that may be read.
 * @param fn      Called with each name.
 * @param arg     Passed to `fn`.
 * @return false if an entry would run past `maxlen`.
 */
bool tiot_parse(const unsigned char *entries, size_t maxlen, mvs_name_fn *fn,
                void *arg) {
    for (size_t off = 0;;) {
        if (off >= maxlen)
            return false;
        size_t len = entries[off];
        if (len == 0)
            return true;
        if (len < 12 || len > maxlen - off)
            return false;
        const unsigned char *e = entries + off;
        /* Skip freed TIOT entries (TIOESTTA bit X'80' = TIOSLTYP on z/OS,
         * or zeroed TIOEDDNM) and concatenated data sets (blank TIOEDDNM). */
        if (((unsigned)e[1] & 0x80u) == 0 && e[4] != EB_BLANK && e[4] != 0) {
            char name[9];
            mvs_name(e + 4, 8, name);
            fn(name, 0, arg);
        }
        off += len;
    }
}

/* ---- OMVS resource monitor (BPXYRMON) --------------------------------- */

/**
 * @brief Decode a big-endian BPXYRMON buffer returned by BPX4RMG (`resource`).
 *
 * Validates the IBM-1047 `"RMON"` eyecatcher (`D9 D4 D6 D5`) and length field
 * (`>= MVS_RMON_LEN`), then reads every field at its documented BPXYRMON
 * offset (bpxb100_v3r2, Appendix B, pp. 1143-1144).
 *
 * @param buf Raw BPXYRMON bytes.
 * @param len Size of `buf` in bytes.
 * @param out Receives the decoded metrics on success.
 * @return true if valid, false on null pointers, short buffer, or bad header.
 */
bool mvs_rmon_decode(const unsigned char *buf, size_t len, mvs_rmon *out) {
    /* IBM-1047 "RMON" eyecatcher at RMONID (+0). */
    static const unsigned char RMON_EYE[4] = {0xD9u, 0xD4u, 0xD6u, 0xD5u};
    if (!buf || !out || len < MVS_RMON_LEN)
        return false;
    if (memcmp(buf, RMON_EYE, sizeof RMON_EYE) != 0)
        return false;
    if (be32(buf + 4) < MVS_RMON_LEN)
        return false;
    *out = (mvs_rmon){
        .syscalls = be32(buf + 8),
        .cputime = be32(buf + 12),
        .ovr_proc = be32(buf + 16),
        .ovr_uid = be32(buf + 20),
        .ovr_pruid = be32(buf + 24),
        .max_proc = (uint16_t)be16(buf + 28),
        .max_uid = (uint16_t)be16(buf + 30),
        .max_pruid = (uint16_t)be16(buf + 32),
        .num_proc = (uint16_t)be16(buf + 34),
        .num_uid = (uint16_t)be16(buf + 36),
        /* +38..+39 reserved */
        .ovr_ipc_msgnids = be32(buf + 40),
        .ovr_ipc_semnids = be32(buf + 44),
        .ovr_ipc_shmnids = be32(buf + 48),
        .ovr_ipc_shmspgs = be32(buf + 52),
        .max_ipc_msgnids = be32(buf + 56),
        .max_ipc_semnids = be32(buf + 60),
        .max_ipc_shmnids = be32(buf + 64),
        .max_ipc_shmspgs = be32(buf + 68),
        .num_ipc_msgnids = be32(buf + 72),
        .num_ipc_semnids = be32(buf + 76),
        .num_ipc_shmnids = be32(buf + 80),
        .num_ipc_shmspgs = be32(buf + 84),
        .ovr_mmap_area = be32(buf + 88),
        .max_mmap_area = be32(buf + 92),
        .num_mmap_pages = be32(buf + 96),
        .max_shr_pages = be32(buf + 100),
        .num_shr_pages = be32(buf + 104),
        .ovr_shr_pages = be32(buf + 108),
        .max_shrlib_rgn = be32(buf + 112),
        .cur_shrlib_rgn = be32(buf + 116),
        .ovr_shrlib_rgn = be32(buf + 120),
        .max_queued_sigs = be32(buf + 124),
        .ovr_queued_sigs = be32(buf + 128),
    };
    return true;
}

/* ---- OMVS process/thread inquiry (BPXYPGTH) --------------------------- */

/** @brief Decode a PGTHC MEMLIMIT/MEMUSAGE 4-byte field (optional multiplier).
 */
static void pgth_mem_field(const unsigned char *p, bool has_mult,
                           uint32_t *val_out, char *mult_out) {
    if (has_mult) {
        *val_out = be24(p);
        unsigned char c = mvs_e2a[p[3]];
        *mult_out = (c >= 'A' && c <= 'Z') ? (char)c : 0;
    } else {
        *val_out = be32(p);
        *mult_out = 0;
    }
}

/**
 * @brief Decode a big-endian BPXYPGTH buffer returned by BPX4GTH
 * (`__getthent`).
 *
 * Validates the IBM-1047 `"gthb"` header, `lenused` bound, mandatory `"gthc"`
 * process area, and optional `"gthf"` (command) and `"gthg"` (file counts)
 * sections using the offsets from `SYS1.MACLIB(BPXYPGTH)`.
 *
 * @param buf Raw BPXYPGTH bytes.
 * @param len Size of `buf` in bytes.
 * @param out Receives the decoded process information on success.
 * @return true if valid, false on null pointers, short buffer, or bad offsets.
 */
bool mvs_pgth_decode(const unsigned char *buf, size_t len, mvs_proc_info *out) {
    static const unsigned char EYE_B[4] = {0x87u, 0xA3u, 0x88u, 0x82u};
    static const unsigned char EYE_C[4] = {0x87u, 0xA3u, 0x88u, 0x83u};
    static const unsigned char EYE_F[4] = {0x87u, 0xA3u, 0x88u, 0x86u};
    static const unsigned char EYE_G[4] = {0x87u, 0xA3u, 0x88u, 0x87u};
    if (!buf || !out || len < MVS_PGTHB_LEN)
        return false;
    if (memcmp(buf, EYE_B, sizeof EYE_B) != 0)
        return false;
    uint32_t used = be32(buf + 20);
    if (used < MVS_PGTHB_LEN || used > len)
        return false;

    uint32_t offc = be24(buf + 25);
    if (offc < MVS_PGTHB_LEN || offc > used || used - offc < MVS_PGTHC_LEN)
        return false;
    const unsigned char *c = buf + offc;
    if (memcmp(c, EYE_C, sizeof EYE_C) != 0)
        return false;

    mvs_proc_info res = {
        .pid = be32(c + 8),
        .ppid = be32(c + 12),
        .pgid = be32(c + 16),
        .sid = be32(c + 20),
        .euid = be32(c + 28),
        .ruid = be32(c + 32),
        .egid = be32(c + 40),
        .rgid = be32(c + 44),
        .syscalls = be32(c + 56),
        .usertime = be32(c + 60),
        .systime = be32(c + 64),
        .user_us = be64(c + 104),
        .sys_us = be64(c + 112),
        .threads = (uint16_t)be16(c + 76),
        .asid = (uint16_t)be16(c + 78),
    };
    mvs_name(c + 80, 8, res.jobname);
    mvs_name(c + 88, 8, res.loginname);
    pgth_mem_field(c + 96, (c[5] & 0x80u) != 0, &res.memlimit_val,
                   &res.memlimit_mult);
    pgth_mem_field(c + 100, (c[6] & 0x80u) != 0, &res.memusage_val,
                   &res.memusage_mult);

    uint32_t offf = be24(buf + 37);
    if (offf != 0) {
        if (offf < MVS_PGTHB_LEN || offf > used || used - offf < 6)
            return false;
        const unsigned char *f = buf + offf;
        if (memcmp(f, EYE_F, sizeof EYE_F) != 0)
            return false;
        size_t cmdlen = be16(f + 4);
        if (cmdlen > used - offf - 6)
            return false;
        size_t n =
            cmdlen < MVS_PGTH_CMD_MAX - 1 ? cmdlen : MVS_PGTH_CMD_MAX - 1;
        for (size_t i = 0; i < n; i++) {
            unsigned char raw = f[6 + i];
            unsigned char ch = raw == 0 ? (unsigned char)' ' : mvs_e2a[raw];
            res.cmd[i] = (ch < 0x20u || ch == 0x7fu) ? ' ' : (char)ch;
        }
        while (n > 0 && res.cmd[n - 1] == ' ')
            n--;
        res.cmd[n] = '\0';
    }

    uint32_t offg = be24(buf + 41);
    if (offg != 0) {
        if (offg < MVS_PGTHB_LEN || offg > used || used - offg < MVS_PGTHG_LEN)
            return false;
        const unsigned char *g = buf + offg;
        if (memcmp(g, EYE_G, sizeof EYE_G) != 0)
            return false;
        res.has_files = true;
        res.open_files = be32(g + 8);
    }

    *out = res;
    return true;
}

/* ---- CPC / LPAR hardware information (CSRSIIDF SIV1V2) ---------------- */

/**
 * @brief Decode a big-endian CSRSI `SIV1V2` buffer (`SYS1.MACLIB(CSRSIIDF)`).
 *
 * Validates `SI00` (`cpc_variety` in 1..3 and at least one of the `SI11V1`,
 * `SI22V1`, `SI22V2` validity flags set) and extracts each valid 4 KB section
 * using the offsets in *z/OS MVS Data Areas Vol. 1* (`CSRSIIDF`).
 *
 * @param buf Raw `SIV1V2` bytes (`MVS_CSRSI_V1V2_LEN`).
 * @param len Size of `buf` in bytes.
 * @param out Receives the decoded hardware information on success.
 * @return true if valid, false on null pointers, short buffer, or bad header.
 */
bool mvs_csrsi_decode(const unsigned char *buf, size_t len, mvs_csrsi *out) {
    if (!buf || !out || len < MVS_CSRSI_V1V2_LEN)
        return false;
    uint8_t variety = buf[0];
    uint8_t valid = buf[1];
    if (variety < 1u || variety > 3u || (valid & 0xE0u) == 0u)
        return false;

    mvs_csrsi res = {
        .cpc_variety = variety,
        .has_cpc = (valid & 0x80u) != 0u,
        .has_v1_cpus = (valid & 0x40u) != 0u,
        .has_lpar = (valid & 0x20u) != 0u,
    };

    if (res.has_cpc) {
        const unsigned char *s11 = buf + MVS_CSRSI_SI00_LEN;
        mvs_name(s11 + 32, 16, res.manufacturer);
        mvs_name(s11 + 48, 4, res.type);
        res.max_pu = (uint16_t)be16(s11 + 52);
        mvs_name(s11 + 64, 16, res.model_cap_id);
        mvs_name(s11 + 80, 16, res.sequence);
        mvs_name(s11 + 96, 4, res.plant);
        /* SI11V1CPCMODEL1 (+100) is valid when its first word is non-zero;
         * otherwise SI11V1CPCMODEL (+64) holds the model identifier. */
        if (be32(s11 + 100) != 0u)
            mvs_name(s11 + 100, 16, res.model);
        else
            memcpy(res.model, res.model_cap_id, sizeof res.model);
        res.cap_rating = be32(s11 + 148);
    }

    if (res.has_v1_cpus) {
        const unsigned char *s22v1 =
            buf + MVS_CSRSI_SI00_LEN + MVS_CSRSI_SEC_LEN;
        res.cpu_capability = be32(s22v1 + 32);
        res.cpc_total_cpus = (uint16_t)be16(s22v1 + 36);
        res.cpc_cfg_cpus = (uint16_t)be16(s22v1 + 38);
        res.cpc_stby_cpus = (uint16_t)be16(s22v1 + 40);
        res.cpc_rsv_cpus = (uint16_t)be16(s22v1 + 42);
    }

    if (res.has_lpar) {
        const unsigned char *s22v2 =
            buf + MVS_CSRSI_SI00_LEN + 2 * MVS_CSRSI_SEC_LEN;
        res.lpar_num = (uint16_t)be16(s22v2 + 32);
        res.lpar_flags = s22v2[35];
        res.lpar_total_cpus = (uint16_t)be16(s22v2 + 36);
        res.lpar_cfg_cpus = (uint16_t)be16(s22v2 + 38);
        res.lpar_stby_cpus = (uint16_t)be16(s22v2 + 40);
        res.lpar_rsv_cpus = (uint16_t)be16(s22v2 + 42);
        mvs_name(s22v2 + 44, 8, res.lpar_name);
        res.lpar_caf = be32(s22v2 + 60);
        res.lpar_ded_cpus = (uint16_t)be16(s22v2 + 80);
        res.lpar_shr_cpus = (uint16_t)be16(s22v2 + 82);
    }

    *out = res;
    return true;
}
