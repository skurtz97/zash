/*
 * expand.h: word expansion, pattern matching, arithmetic.
 */
#ifndef ZASH_EXPAND_H
#define ZASH_EXPAND_H

#include "ast.h"

enum : unsigned {
    XS_TILDE = 1u << 0, /* expand a leading ~ */
};

/* All results are allocated in `scratch`. */
char **expand_words(const struct word *list, int *argc);
char *expand_string(const struct wpart *parts, unsigned flags);
char *expand_pattern(const struct wpart *parts);
char *expand_assign(const struct word *w); /* "name=value" */

/* pattern.c */
bool pat_match(const char *pat, const char *s, const char *send);
void glob_expand(const char *pat, void (*add)(void *ctx, const char *path),
                 void *ctx);

/* arith.c */
intmax_t arith_eval(const char *expr);

#endif
