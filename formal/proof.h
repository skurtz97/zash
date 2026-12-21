/**
 * @file proof.h
 * @brief What every proof in formal/ needs: symbolic values, and a mark that
 *        a proof got somewhere.
 *
 * A harness includes this file first and then the source file it is about, so
 * that static functions can be proved too.  Each proof is a function
 * `check_NAME(void)`, which formal/run.sh runs by name with ESBMC.
 */
#ifndef ZASH_PROOF_H
#define ZASH_PROOF_H

#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ESBMC's <stdlib.h> leaves these out. */
int mkstemp(char *);
int setenv(const char *, const char *, int);
int unsetenv(const char *);

/* Functions with no body return any value. */
char nondet_char(void);
bool nondet_bool(void);
int nondet_int(void);
unsigned nondet_uint(void);
size_t nondet_size_t(void);
intmax_t nondet_intmax_t(void);

/** @brief Look only at runs in which `cond` holds. */
#define ASSUME(cond) __ESBMC_assume(cond)

/**
 * @brief Mark a place that a proof must get to.
 *
 * Whatever follows a contradiction is true, so a proof whose assumptions
 * allow nothing succeeds without proving anything.  run.sh runs every proof
 * a second time with ZASH_REACH and wants each of these assertions to fail.
 */
#ifdef ZASH_REACH
#define REACH(what) __ESBMC_assert(0, "reach: " what)
#define PROVE(cond, what) ((void)0)
#else
#define REACH(what) ((void)0)
#define PROVE(cond, what) __ESBMC_assert(cond, what)
#endif

#define SAME_OBJECT(p, q) __ESBMC_same_object(p, q)
#define OFFSET(p) ((size_t)__ESBMC_POINTER_OFFSET(p))
#define OBJECT_SIZE(p) ((size_t)__ESBMC_get_object_size(p))

/** @brief Are there `n` bytes at `p`, in one object? */
static inline bool holds(const void *p, size_t n) {
    return p && OFFSET(p) <= OBJECT_SIZE(p) && n <= OBJECT_SIZE(p) - OFFSET(p);
}

/** @brief Make `s` any string that fits in `size` bytes. */
static inline void any_string(char *s, size_t size) {
    for (size_t i = 0; i + 1 < size; i++)
        s[i] = nondet_char();
    s[size - 1] = '\0';
}

#endif
