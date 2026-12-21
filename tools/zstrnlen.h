/**
 * @file zstrnlen.h
 * @brief strnlen(), which z/OS does not have: it is POSIX.1-2008.
 *
 * Measured on cbt (z15 code), SEARCH STRING takes about 13 ns for a short
 * string and wins from about 100 bytes on.  A loop in C takes 3 ns for a
 * dozen bytes, which is why arith_eval() has one.
 */
#ifndef ZASH_ZSTRNLEN_H
#define ZASH_ZSTRNLEN_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/**
 * @brief Length of a string of which no more than `max` bytes may be read.
 *
 * On z/OS this is SEARCH STRING.  It looks for the byte in R0 from its second
 * operand up to its first, the address after the last byte, and leaves the
 * address of the byte found in the first.  When there is none the first
 * operand stays as it is, which makes the result `max`.  Condition code 3
 * says that the machine stopped on the way, with the second operand where it
 * is to go on.
 *
 * @param s   The string.  Without a NUL in it, `max` bytes.
 * @param max The most to look at.
 * @return Bytes before the first NUL, or `max` if there is none in them.
 */
static inline size_t z_strnlen(const char *s, size_t max) {
#ifdef __MVS__
    uintptr_t start = (uintptr_t)s;
    uintptr_t next = start;
    /* With a max such as SIZE_MAX the end would be below the start. */
    uintptr_t end = max > UINTPTR_MAX - start ? UINTPTR_MAX : start + max;
    __asm__(" LHI 0,0\n"
            " SRST %0,%1\n"
            " JO *-4"
            : "+a"(end), "+a"(next)
            :
            : "r0", "cc", "memory");
    return end - start;
#else
    return strnlen(s, max);
#endif
}

#endif
