/**
 * @file cbmc_compat.h
 * @brief Minimal C23-to-CBMC compatibility shims for bounded model checking.
 *
 * CBMC's built-in C front-end lags behind Clang 19+/21+ on a few C23 tokens
 * (`nullptr`, `constexpr`).  When compiling under `__CPROVER__`, map them to
 * equivalent standard C constructs without modifying production sources.
 */
#ifndef ZASH_CBMC_COMPAT_H
#define ZASH_CBMC_COMPAT_H

#ifdef __CPROVER__
#ifndef nullptr
#define nullptr ((void *)0)
#endif
#define constexpr const
#else
#include <assert.h>
#include <stddef.h>
#include <stdint.h>
/* Allow plain clang syntax/smoke checks when CBMC is not installed. */
#define __CPROVER_assert(cond, msg) assert((cond) && (msg))
#define __CPROVER_assume(cond) ((void)(cond))
static inline unsigned char nondet_uchar(void) {
    return 0;
}
static inline char nondet_char(void) {
    return 'A';
}
static inline size_t nondet_size_t(void) {
    return 0;
}
static inline intmax_t nondet_intmax_t(void) {
    return 0;
}
#endif

#endif
