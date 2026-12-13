/**
 * @file expand.h
 * @brief Word expansion, pattern matching and arithmetic.
 */
#ifndef ZASH_EXPAND_H
#define ZASH_EXPAND_H

#include "ast.h"

/**
 * @brief Flags for expand_string().
 */
enum : unsigned {
    XS_TILDE = 1u << 0, /**< expand a leading ~ */
};

/* All results are allocated in `scratch`. */
char **expand_words(const word *list, int *argc, bool command);
char *expand_string(const wpart *parts, unsigned flags);
char *expand_pattern(const wpart *parts);
char *expand_assign(const word *w); /* "name=value" */

/* pattern.c */
bool pat_match(const char *pat, const char *s, const char *send);
void glob_expand(const char *pat, void (*add)(void *ctx, const char *path),
                 void *ctx);

/* arith.c */
intmax_t arith_eval(const char *expr);
void arith_unwind(void);

#endif
