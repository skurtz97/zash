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
UNITY_STATIC char **expand_words(const word *list, int *argc, bool command);
UNITY_STATIC char *expand_string(wpart *parts, unsigned flags);
UNITY_STATIC char *expand_pattern(wpart *parts);
UNITY_STATIC char *expand_assign(const word *w); /* "name=value" */
UNITY_STATIC intmax_t expand_arith_value(wpart *p);
UNITY_STATIC char *expand_assign_value(const word *w);

/* pattern.c */
UNITY_STATIC bool pat_match(const char *pat, const char *s, const char *send);
UNITY_STATIC size_t pat_cut(const char *pat, const char *s, size_t n, bool back,
                            bool longest);
typedef struct pat_search pat_search;
[[nodiscard]] UNITY_STATIC pat_search *pat_search_new(const char *pat,
                                                      const char *s, size_t n);
UNITY_STATIC size_t pat_search_next(pat_search *f, size_t from, size_t *at);
UNITY_STATIC void glob_expand(const char *pat,
                              void (*add)(void *ctx, const char *path),
                              void *ctx);

/* arith.c */
UNITY_STATIC intmax_t arith_eval(const char *expr);
UNITY_STATIC intmax_t arith_eval_kept(const char *expr, uint64_t *key);
void arith_unwind(void);

#endif
