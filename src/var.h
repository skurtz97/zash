/**
 * @file var.h
 * @brief Shell variables, scopes, positional parameters and the environment.
 */
#ifndef ZASH_VAR_H
#define ZASH_VAR_H

#include "ast.h"

#include <time.h>

/**
 * @brief Variable flags.
 */
enum : unsigned {
    V_EXPORT = 1u << 0,
    V_READONLY = 1u << 1,
    V_UNSET = 1u << 2,   /**< known name with no value */
    V_NOFREE = 1u << 3,  /**< text is not ours to free */
    V_DYNAMIC = 1u << 4, /**< value is computed on each read */
    V_INTEGER = 1u << 5, /**< values assigned are evaluated as arithmetic */
    V_UPPER = 1u << 6,   /**< values assigned are folded to upper case */
    V_LOWER = 1u << 7,   /**< values assigned are folded to lower case */
    V_LJUST = 1u << 8,   /**< values assigned are left justified in `width` */
    V_RJUST = 1u << 9,   /**< values assigned are right justified in `width` */
    V_ZFILL = 1u << 10,  /**< right justify with leading zeros (`typeset -Z`) */
    V_TAG = 1u << 11,    /**< user-defined tag (`typeset -t`) */
};

/**
 * @brief A shell variable.
 *
 * Each variable is stored as one `name=value` string so that the
 * environment for a child is just an array of pointers into the table.
 */
typedef struct var {
    struct var *next;
    char *text; /* "name=value" */
    size_t nlen;
    size_t cap; /* bytes at `text`, when it is ours */
    unsigned flags;
    int width;      /**< field width for V_LJUST, V_RJUST and V_ZFILL */
    int base;       /**< output base for V_INTEGER (0 = default base 10) */
    int save_depth; /**< scope that last saved this variable */
    void (*hook)(const char *value); /**< called after every change */
    const char *(*get)(void);        /**< V_DYNAMIC */
    void (*set)(const char *value);  /**< V_DYNAMIC: assignment, if allowed */
} var;

typedef struct varsave varsave;

/**
 * @brief A variable scope.
 *
 * A scope remembers the previous state of variables changed while it is
 * active and restores them when popped.  With `capture` set, every change
 * is remembered automatically, which is how the shell undoes the side
 * effects of work it does on behalf of a would-be subshell.
 */
typedef struct varscope {
    struct varscope *prev;
    varsave *saved;
    int depth;
    bool capture;
    bool func; /**< scope of a function call: target of `local` */
} varscope;

UNITY_STATIC void var_init(char **envp);

const char *var_get(const char *name);
UNITY_STATIC const char *var_get_n(const char *name, size_t nlen);
/**
 * @brief The value of a variable's record, or nullptr if it is unset.
 */
static inline const char *var_value_of(const var *v) {
    if (v->flags & (V_UNSET | V_DYNAMIC))
        return v->flags & V_UNSET ? nullptr : v->get();
    return v->text + v->nlen + 1;
}

UNITY_STATIC void var_assign(var *v, const char *value, unsigned flags);
UNITY_STATIC var *var_find(const char *name, size_t nlen, bool create);

UNITY_STATIC void var_set(const char *name, const char *value, unsigned flags);
UNITY_STATIC bool var_is_plain(const char *name);
UNITY_STATIC void var_set_n(const char *name, size_t nlen, const char *value,
                            unsigned flags);
UNITY_STATIC void var_set_long(const char *name, long value);
UNITY_STATIC bool var_unset(const char *name);
UNITY_STATIC void var_set_flags(const char *name, unsigned flags);
UNITY_STATIC void var_set_width(const char *name, int width);
UNITY_STATIC void var_set_base(const char *name, int base);
UNITY_STATIC void var_set_last_arg(const char *s);
#ifdef ZASH_FUZZ_LAST_ARG
UNITY_STATIC void var_fuzz_reset_last_arg(void);
#endif
UNITY_STATIC void var_clear_flags(const char *name, unsigned flags);
UNITY_STATIC void var_print_all(unsigned flag, const char *prefix);
UNITY_STATIC void var_each(void (*fn)(const char *name, void *arg), void *arg);

[[nodiscard]] UNITY_STATIC char **var_environ(void);
[[nodiscard]] UNITY_STATIC char **var_environ_with(char **extra, int nextra);

extern varscope *var_scope;
UNITY_STATIC void scope_push(varscope *s, bool capture, bool is_func);
UNITY_STATIC void scope_pop(void);
void scope_unwind(varscope *to);
UNITY_STATIC bool var_make_local(const char *name);
UNITY_STATIC void var_save(var *v, varscope *s);

/** @brief State behind `$RANDOM`, `SECONDS` and `$_` (var_hidden_save()). */
typedef struct var_hidden {
    unsigned random_state;
    bool random_seeded;
    time_t seconds_base;
    char *last_arg; /**< heap copy, or nullptr */
} var_hidden;
UNITY_STATIC void var_hidden_save(var_hidden *h);
UNITY_STATIC void var_hidden_restore(var_hidden *h);

/**
 * @brief Field-splitting classes of a byte: not a separator, IFS white space,
 * or any other IFS character.
 */
enum : unsigned char { IFS_NONE, IFS_SPACE, IFS_HARD };
extern unsigned char ifs_class[256];
extern bool plain_byte[256];
extern char ifs_first;   /**< separator for "$*"; '\0' if IFS is empty */
extern bool ifs_default; /**< true when IFS is the default " \t\n" */

/* ---- positional parameters ------------------------------------------- */

typedef struct paramblk paramblk; /**< defined in var.c */

/**
 * @brief A set of positional parameters.
 *
 * The block is shared: a `for` loop without `in` holds a reference while it
 * iterates, so that a `set --` in the body cannot free the words it reads.
 */
typedef struct shparam {
    int n;
    char **p;
    paramblk *base; /**< heap block holding p and the strings, or nullptr */
} shparam;

extern shparam shellparam;
UNITY_STATIC void params_set(char **argv, int n);
UNITY_STATIC void params_hold(shparam *sp);
UNITY_STATIC void params_free(shparam *sp);

#endif
