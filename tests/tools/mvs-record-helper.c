/**
 * @file mvs-record-helper.c
 * @brief Native z/OS fixture and direct descriptor checks for
 *        tests/zos/mvs-records.sh.
 *
 * Writes VSAM ESDS fixtures with record-mode and text-mode fopen(), reports
 * the physical record lengths a fixture holds, and reads descriptor bytes
 * directly (stdin from a shell redirection) so character-set conversion by an
 * external utility cannot mask the shell's decoded output.  Built on z/OS by
 * ./build.sh as build/helpers/mvs-record-helper.
 */
#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#if !defined(__MVS__) && __has_include(<stdckdint.h>)
#include <stdckdint.h>
#else
#define ckd_add(res, a, b) __builtin_add_overflow((a), (b), (res))
#define ckd_mul(res, a, b) __builtin_mul_overflow((a), (b), (res))
#endif

/** @brief Largest descriptor or expected-hex payload checked directly. */
static constexpr size_t HEX_BUF_MAX = 1024;

/** @brief Record buffer for inspecting the small ZERO fixture (max 80). */
static constexpr size_t INSPECT_BUF_MAX = 256;

/** @brief Decode one hexadecimal digit, or return -1. */
static int hex_digit(char c) {
    if (!isxdigit((unsigned char)c))
        return -1;
    switch (c) {
    case '0':
        return 0;
    case '1':
        return 1;
    case '2':
        return 2;
    case '3':
        return 3;
    case '4':
        return 4;
    case '5':
        return 5;
    case '6':
        return 6;
    case '7':
        return 7;
    case '8':
        return 8;
    case '9':
        return 9;
    case 'a':
    case 'A':
        return 10;
    case 'b':
    case 'B':
        return 11;
    case 'c':
    case 'C':
        return 12;
    case 'd':
    case 'D':
        return 13;
    case 'e':
    case 'E':
        return 14;
    case 'f':
    case 'F':
        return 15;
    default:
        return -1;
    }
}

/**
 * @brief Parse an even-length hexadecimal string into bytes.
 * @param s        NUL-terminated hexadecimal string.
 * @param out      Destination bytes.
 * @param cap      Capacity of @p out.
 * @param out_len  Receives the decoded byte count.
 * @return true on success, false for odd length, bad digits, or overflow.
 */
static bool parse_hex_string(const char *s, unsigned char *out, size_t cap,
                             size_t *out_len) {
    size_t slen = strlen(s);
    if (slen % 2 != 0)
        return false;
    size_t n = slen / 2;
    if (n > cap)
        return false;
    for (size_t i = 0; i < n; i++) {
        int hi = hex_digit(s[2 * i]);
        int lo = hex_digit(s[2 * i + 1]);
        if (hi < 0 || lo < 0)
            return false;
        out[i] = (unsigned char)((hi << 4) | lo);
    }
    *out_len = n;
    return true;
}

/**
 * @brief Parse a non-negative decimal size with checked arithmetic.
 * @param s    NUL-terminated decimal string.
 * @param out  Receives the parsed value.
 * @return true on success, false if empty, non-digit, or overflow.
 */
static bool parse_size(const char *s, size_t *out) {
    if (!*s)
        return false;
    size_t v = 0;
    for (const char *p = s; *p; p++) {
        if (*p < '0' || *p > '9')
            return false;
        size_t next = 0;
        if (ckd_mul(&next, v, (size_t)10) ||
            ckd_add(&next, next, (size_t)(*p - '0')))
            return false;
        v = next;
    }
    *out = v;
    return true;
}

/**
 * @brief Read stdin into a bounded buffer.
 * @param out      Destination buffer.
 * @param cap      Capacity of @p out.
 * @param out_len  Receives the byte count.
 * @return 0 on success, 2 on read error or payload larger than @p cap.
 */
static int read_stdin_bounded(unsigned char *out, size_t cap, size_t *out_len) {
    size_t len = 0;
    for (;;) {
        unsigned char chunk[256];
        ssize_t r = read(STDIN_FILENO, chunk, sizeof chunk);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            fprintf(stderr, "read: %s\n", strerror(errno));
            return 2;
        }
        if (r == 0)
            break;
        size_t add = (size_t)r;
        size_t next = 0;
        if (ckd_add(&next, len, add) || next > cap) {
            fprintf(stderr, "input exceeds %zu bytes\n", cap);
            return 2;
        }
        memcpy(out + len, chunk, add);
        len = next;
    }
    *out_len = len;
    return 0;
}

/** @brief Write exactly @p n bytes to @p f. */
static int write_bytes(FILE *f, const unsigned char *p, size_t n) {
    return fwrite(p, 1, n, f) == n ? 0 : 1;
}

/** @brief Write @p n copies of @p byte to @p f. */
static int write_fill(FILE *f, size_t n, unsigned char byte) {
    int rc = 1;
    unsigned char *buf = malloc(n);
    if (!buf)
        goto cleanup;
    memset(buf, byte, n);
    if (fwrite(buf, 1, n, f) != n)
        goto cleanup;
    rc = 0;
cleanup:
    free(buf);
    return rc;
}

/**
 * @brief Load one named record fixture into a VSAM ESDS cluster.
 *
 * The ZERO fixture writes IBM-1047 bytes with X'15' record boundaries through
 * a text stream, because record I/O never creates empty records
 * (z/OS XL C/C++ Programming Guide, c-xl-programming-guide-cbcpx01_v3r2.txt:
 * 2744-2763, :4920-4947).
 *
 * @param kind Fixture kind: small, fit, over, overbig, eol, or zero.
 * @param path Data set path, `//'DSN'`.
 * @return 0 on success, 1 on I/O failure, 2 for an unknown kind.
 */
static int load_records(const char *kind, const char *path) {
    static const unsigned char a[] = {0xC1};
    static const unsigned char b[] = {0xC2};
    static const unsigned char c[] = {0xC3};
    static const unsigned char eol_rec[] = {0xC1, 0x15};
    static const unsigned char zero_text[] = {
        0xC1, 0x15,                  /* A */
        0x15,                        /* empty */
        0xE3, 0xC1, 0xC9, 0xD3, 0x15 /* TAIL */
    };
    FILE *f = nullptr;
    int rc = 1;
    f = fopen(path, "wb,type=record");
    if (!f)
        goto cleanup;
    if (strcmp(kind, "small") == 0) {
        if (write_bytes(f, a, sizeof a) || write_bytes(f, b, sizeof b) ||
            write_bytes(f, c, sizeof c))
            goto cleanup;
    } else if (strcmp(kind, "fit") == 0) {
        if (write_bytes(f, a, sizeof a) || write_fill(f, 65536, 0xC6))
            goto cleanup;
    } else if (strcmp(kind, "over") == 0) {
        if (write_fill(f, 65537, 0xC6))
            goto cleanup;
    } else if (strcmp(kind, "overbig") == 0) {
        if (write_fill(f, 70000, 0xC6))
            goto cleanup;
    } else if (strcmp(kind, "eol") == 0) {
        if (write_bytes(f, eol_rec, sizeof eol_rec) ||
            write_bytes(f, b, sizeof b))
            goto cleanup;
    } else if (strcmp(kind, "zero") == 0) {
        int close_rc = fclose(f);
        f = nullptr;
        if (close_rc != 0)
            goto cleanup;
        f = fopen(path, "w");
        if (!f)
            goto cleanup;
        if (write_bytes(f, zero_text, sizeof zero_text))
            goto cleanup;
    } else {
        rc = 2;
        goto cleanup;
    }
    {
        int close_rc = fclose(f);
        f = nullptr;
        if (close_rc != 0)
            goto cleanup;
    }
    rc = 0;
cleanup:
    if (f) {
        int saved = errno;
        (void)fclose(f);
        errno = saved;
    }
    return rc;
}

/**
 * @brief Print comma-separated physical record lengths of a fixture.
 * @param path Data set path, `//'DSN'`.
 * @return 0 on success, 1 on open/read/close failure.
 *
 * A zero-length record with _EDC_ZERO_RECLEN=Y returns 0 with neither
 * ferror() nor feof() set, so it is reported as a 0 length and the loop
 * continues to the following record.
 */
static int print_lengths(const char *path) {
    FILE *f = nullptr;
    int rc = 1;
    bool first = true;
    unsigned char buf[INSPECT_BUF_MAX] = {};
    f = fopen(path, "rb,type=record");
    if (!f) {
        fprintf(stderr, "cannot open %s: %s\n", path, strerror(errno));
        goto cleanup;
    }
    for (;;) {
        errno = 0;
        size_t n = fread(buf, 1, sizeof buf, f);
        int read_errno = errno;
        bool read_error = ferror(f) != 0;
        bool read_eof = feof(f) != 0;
        if (read_error) {
            fprintf(stderr, "read %s: %s\n", path,
                    strerror(read_errno ? read_errno : EIO));
            goto cleanup;
        }
        if (read_eof)
            break;
        if (n == sizeof buf) {
            fprintf(stderr, "record too long to inspect: %s\n", path);
            goto cleanup;
        }
        printf("%s%zu", first ? "" : ",", n);
        first = false;
    }
    putchar('\n');
    if (fflush(stdout) != 0) {
        fprintf(stderr, "write: %s\n", strerror(errno));
        goto cleanup;
    }
    rc = 0;
cleanup:
    if (f) {
        int saved = errno;
        int close_rc = fclose(f);
        if (close_rc != 0 && rc == 0) {
            rc = 1;
            errno = saved;
        }
    }
    return rc;
}

/**
 * @brief Print stdin as lowercase hexadecimal bytes.
 * @return 0 on success, 2 on read error or oversized input.
 */
static int dump_hex(void) {
    unsigned char actual[HEX_BUF_MAX] = {};
    size_t actual_len = 0;
    int rc = read_stdin_bounded(actual, sizeof actual, &actual_len);
    if (rc != 0)
        return rc;
    for (size_t i = 0; i < actual_len; i++)
        printf("%02x", (unsigned)actual[i]);
    putchar('\n');
    return fflush(stdout) == 0 ? 0 : 2;
}

/**
 * @brief Compare stdin bytes directly with an expected hexadecimal value.
 * @param expected_hex Expected bytes in lowercase or uppercase hex.
 * @return 0 on exact match, 1 on mismatch, 2 on bad argument or read error.
 */
static int check_hex(const char *expected_hex) {
    unsigned char expected[HEX_BUF_MAX] = {};
    unsigned char actual[HEX_BUF_MAX] = {};
    size_t expected_len = 0;
    size_t actual_len = 0;
    if (!parse_hex_string(expected_hex, expected, sizeof expected,
                          &expected_len)) {
        fprintf(stderr, "check-hex: bad expected hex\n");
        return 2;
    }
    int rc = read_stdin_bounded(actual, sizeof actual, &actual_len);
    if (rc != 0)
        return rc;
    bool match = actual_len == expected_len &&
                 (actual_len == 0 || memcmp(actual, expected, actual_len) == 0);
    printf("bytes=%zu hex=", actual_len);
    for (size_t i = 0; i < actual_len; i++)
        printf("%02x", (unsigned)actual[i]);
    printf(" match=%s\n", match ? "yes" : "no");
    if (fflush(stdout) != 0)
        return 2;
    return match ? 0 : 1;
}

/**
 * @brief Count stdin bytes and bytes not equal to a fill byte.
 * @param fill_arg    One-byte fill value as two hex digits.
 * @param bytes_arg   Expected total byte count.
 * @param nonfill_arg Expected count of bytes other than the fill byte.
 * @return 0 on exact match, 1 on mismatch, 2 on bad argument or read error.
 */
static int check_stats(const char *fill_arg, const char *bytes_arg,
                       const char *nonfill_arg) {
    unsigned char fill_byte[1] = {};
    size_t fill_len = 0;
    if (!parse_hex_string(fill_arg, fill_byte, sizeof fill_byte, &fill_len) ||
        fill_len != 1) {
        fprintf(stderr, "check-stats: bad fill byte\n");
        return 2;
    }
    size_t want_bytes = 0;
    size_t want_nonfill = 0;
    if (!parse_size(bytes_arg, &want_bytes) ||
        !parse_size(nonfill_arg, &want_nonfill)) {
        fprintf(stderr, "check-stats: bad count\n");
        return 2;
    }
    unsigned char buf[8192] = {};
    size_t total = 0;
    size_t nonfill = 0;
    for (;;) {
        ssize_t r = read(STDIN_FILENO, buf, sizeof buf);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            fprintf(stderr, "read: %s\n", strerror(errno));
            return 2;
        }
        if (r == 0)
            break;
        size_t add = (size_t)r;
        for (size_t i = 0; i < add; i++) {
            if (buf[i] != fill_byte[0] &&
                ckd_add(&nonfill, nonfill, (size_t)1)) {
                fprintf(stderr, "count overflow\n");
                return 2;
            }
        }
        if (ckd_add(&total, total, add)) {
            fprintf(stderr, "count overflow\n");
            return 2;
        }
    }
    bool match = total == want_bytes && nonfill == want_nonfill;
    printf("bytes=%zu nonf=%zu match=%s\n", total, nonfill,
           match ? "yes" : "no");
    if (fflush(stdout) != 0)
        return 2;
    return match ? 0 : 1;
}

/** @brief Consume stdin without writing anything, reporting read errors. */
static int sink_stdin(void) {
    unsigned char buf[8192];
    for (;;) {
        ssize_t r = read(STDIN_FILENO, buf, sizeof buf);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            fprintf(stderr, "read: %s\n", strerror(errno));
            return 1;
        }
        if (r == 0)
            return 0;
    }
}

/**
 * @brief Test whether a file contains a literal ASCII substring.
 * @param path   File to read.
 * @param needle Text to find.
 * @return 0 if found, 1 if not found, 2 on open/read error.
 */
static int file_contains(const char *path, const char *needle) {
    FILE *f = nullptr;
    int rc = 2;
    char buf[8192] = {};
    size_t keep = 0;
    size_t nlen = strlen(needle);
    f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "cannot open %s: %s\n", path, strerror(errno));
        goto cleanup;
    }
    for (;;) {
        size_t space = sizeof buf - 1 - keep;
        size_t n = fread(buf + keep, 1, space, f);
        if (ferror(f)) {
            fprintf(stderr, "read %s: %s\n", path, strerror(errno));
            goto cleanup;
        }
        size_t total = 0;
        if (ckd_add(&total, keep, n)) {
            fprintf(stderr, "file too large: %s\n", path);
            goto cleanup;
        }
        buf[total] = '\0';
        if (strstr(buf, needle)) {
            rc = 0;
            goto cleanup;
        }
        if (n == 0) {
            rc = 1;
            goto cleanup;
        }
        size_t overlap = nlen > 0 ? nlen - 1 : 0;
        if (overlap > sizeof buf - 1)
            overlap = sizeof buf - 1;
        if (overlap > total)
            overlap = total;
        memmove(buf, buf + total - overlap, overlap);
        keep = overlap;
    }
cleanup:
    if (f) {
        int saved = errno;
        (void)fclose(f);
        errno = saved;
    }
    return rc;
}

/** @brief Report accepted arguments and return a usage error. */
static int usage(void) {
    fputs("usage: mvs-record-helper load KIND DSN | lengths DSN | hex | "
          "check-hex HEX | check-stats FILL BYTES NONFILL | sink | "
          "contains FILE TEXT\n",
          stderr);
    return 2;
}

/** @brief Dispatch one fixture or descriptor assertion command. */
int main(int argc, char **argv) {
    if (argc < 2)
        return usage();
    if (strcmp(argv[1], "load") == 0) {
        if (argc != 4)
            return usage();
        return load_records(argv[2], argv[3]);
    }
    if (strcmp(argv[1], "lengths") == 0) {
        if (argc != 3)
            return usage();
        return print_lengths(argv[2]);
    }
    if (strcmp(argv[1], "hex") == 0) {
        if (argc != 2)
            return usage();
        return dump_hex();
    }
    if (strcmp(argv[1], "check-hex") == 0) {
        if (argc != 3)
            return usage();
        return check_hex(argv[2]);
    }
    if (strcmp(argv[1], "check-stats") == 0) {
        if (argc != 5)
            return usage();
        return check_stats(argv[2], argv[3], argv[4]);
    }
    if (strcmp(argv[1], "sink") == 0) {
        if (argc != 2)
            return usage();
        return sink_stdin();
    }
    if (strcmp(argv[1], "contains") == 0) {
        if (argc != 4)
            return usage();
        return file_contains(argv[2], argv[3]);
    }
    return usage();
}
