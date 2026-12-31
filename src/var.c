/**
 * @file var.c
 * @brief Shell variables.
 */
#include "var.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include "expand.h"
#include "parser.h"
#include "sys.h"
#include "vector.h"

/**
 * @brief Number of hash buckets for variables.
 */
static constexpr size_t VTAB_SIZE = 128;

/**
 * @brief The saved state of one variable, to be restored when a scope ends.
 */
typedef struct varsave {
    struct varsave *next;
    var *v;
    char *text;
    size_t cap;
    size_t self; /* the size of this record's block */
    unsigned flags;
    int width;
    int base;
    int prev_depth;
} varsave;

static var *vtab[VTAB_SIZE];
static arena var_arena; /**< struct var is never freed */
static char **env_cache;
static size_t env_cap;
/**
 * @brief An exported variable changed: env_cache must be rebuilt.
 */
static bool env_dirty = true;

varscope *var_scope;
shparam shellparam;
/**
 * @brief Field-splitting class of every byte value, rebuilt when IFS changes.
 */
unsigned char ifs_class[256];
/**
 * @brief The bytes that neither split an unquoted value nor can be part of a
 *        pattern; not the NUL.  Rebuilt with #ifs_class.
 */
bool plain_byte[256];
char ifs_first = ' ';
bool ifs_default = true;

/**
 * @brief Hash a variable name to a bucket.
 */
static unsigned hash_name(const char *s, size_t n) {
    unsigned h = 5381;
    while (n--)
        h = h * 33 + (unsigned char)*s++;
    return h % VTAB_SIZE;
}

/**
 * @brief Create a variable record and put it in the table.
 * @param text  Its `name=value` string.
 * @param nlen  Length of the name.
 * @param flags Initial flags.
 */
static var *var_link(char *text, size_t nlen, unsigned flags) {
    var *v = arena_alloc(&var_arena, sizeof *v);
    *v = (var){.text = text, .nlen = nlen, .flags = flags};
    var **bucket = &vtab[hash_name(text, nlen)];
    v->next = *bucket;
    *bucket = v;
    return v;
}

/**
 * @brief Build a `name=value` string in a block of the pool.
 * @param cap Gets the size of the block.
 */
static char *make_text(const char *name, size_t nlen, const char *value,
                       size_t *cap) {
    size_t vlen = strlen(value);
    char *t = pool_get(nlen + vlen + 2, cap);
    memcpy(t, name, nlen);
    t[nlen] = '=';
    memcpy(t + nlen + 1, value, vlen + 1);
    return t;
}

/**
 * @brief Add an unset variable: the rare half of var_find(), kept out of it
 *        so that a lookup saves few registers.
 */
static NOINLINE var *var_create(const char *name, size_t nlen) {
    size_t cap;
    char *text = make_text(name, nlen, "", &cap);
    var *v = var_link(text, nlen, V_UNSET);
    v->cap = cap;
    return v;
}

/**
 * @brief Look up a variable.
 * @param name   Name (not NUL-terminated).
 * @param nlen   Its length.
 * @param create Make an unset variable if there is none.
 * @return The variable, or nullptr.
 */
UNITY_STATIC var *var_find(const char *name, size_t nlen, bool create) {
    for (var *v = vtab[hash_name(name, nlen)]; v; v = v->next) {
        if (v->nlen == nlen && simd_memeq(v->text, name, nlen))
            return v;
    }
    return create ? var_create(name, nlen) : nullptr;
}

/**
 * @brief Value of a variable.
 * @param name Name (not NUL-terminated).
 * @param nlen Its length.
 * @return The value, or nullptr if the variable is unset.
 */
UNITY_STATIC const char *var_get_n(const char *name, size_t nlen) {
    const var *v = var_find(name, nlen, false);
    return v ? var_value_of(v) : nullptr;
}

/**
 * @brief Value of a variable named by a NUL-terminated string.
 */
const char *var_get(const char *name) {
    return var_get_n(name, strlen(name));
}

/**
 * @brief Note that a variable changed: mark the environment stale if it is (or
 * was) exported and run its hook.
 */
static void var_changed(var *v, unsigned old_flags) {
    if ((v->flags | old_flags) & V_EXPORT)
        env_dirty = true;
    if (v->hook)
        v->hook((v->flags & V_UNSET) ? nullptr : v->text + v->nlen + 1);
}

/**
 * @brief Replace a variable's text, freeing the old one if the table owns it.
 */
static void var_replace(var *v, char *text, size_t cap, unsigned flags) {
    unsigned old = v->flags;
    if (!(old & V_NOFREE))
        pool_put(v->text, v->cap);
    v->text = text;
    v->cap = cap;
    v->flags = flags;
    var_changed(v, old);
}

/** @brief A bigger block than this is given up when it is mostly empty. */
static constexpr size_t VAR_KEEP_MAX = 1024;

/**
 * @brief Set a value in the block the variable has, if it owns one that fits.
 *
 * A counter's new value nearly always does.  `value` may be part of the old
 * text.
 */
static bool var_reuse(var *v, const char *value, unsigned flags) {
    size_t vlen = strlen(value);
    size_t need = v->nlen + vlen + 2;
    if (v->flags & V_NOFREE || need > v->cap ||
        (v->cap > VAR_KEEP_MAX && need < v->cap / 2))
        return false;
    unsigned old = v->flags;
    memmove(v->text + v->nlen + 1, value, vlen + 1);
    v->flags = flags;
    var_changed(v, old);
    return true;
}

/** @brief Capturing scopes active: none means no assignment looks. */
static int captures;

static void var_capture(var *v);

/**
 * @brief Record a variable's current state in a scope, once per scope.
 *
 * The save record takes over ownership of the old text.
 */
UNITY_STATIC void var_save(var *v, varscope *s) {
    if (v->save_depth == s->depth)
        return;
    size_t self;
    varsave *r = pool_get(sizeof *r, &self);
    *r = (varsave){
        .next = s->saved,
        .v = v,
        .text = v->text,
        .cap = v->cap,
        .self = self,
        .flags = v->flags,
        .width = v->width,
        .base = v->base,
        .prev_depth = v->save_depth,
    };
    s->saved = r;
    v->flags |= V_NOFREE; /* the save record owns the old text now */
    v->save_depth = s->depth;
}

/**
 * @brief Before a variable changes: let the capturing scope it is changing
 *        in record it, so that the change is undone when that scope ends.
 *
 * That is the innermost capturing scope, even if a function's or a
 * command's own scope is inside it (`$(f)` where `f` assigns a global),
 * unless such an inner scope already holds the variable's old state: a
 * `local` or a temporary assignment, which that scope puts back itself.
 */
static void var_capture(var *v) {
    if (!captures)
        return;
    for (varscope *s = var_scope; s; s = s->prev) {
        if (s->capture) {
            if (v->save_depth <= s->depth)
                var_save(v, s);
            return;
        }
    }
}

/**
 * @brief Apply a case attribute (`typeset -u`, `typeset -l`) to a new value.
 */
static const char *fold_value(const var *v, const char *value) {
    size_t n = strlen(value);
    char *p = arena_alloc(&scratch, n + 1);
    if (v->flags & V_UPPER)
        simd_ascii_upper(p, value, n + 1);
    else
        simd_ascii_lower(p, value, n + 1);
    return p;
}

/**
 * @brief Format an integer in base `base` (2..64) as `base#digits`.
 */
static const char *fmt_int_base(intmax_t n, int base) {
    static const char digits[] =
        "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ@_";
    uintmax_t u = n < 0 ? (uintmax_t)0 - (uintmax_t)n : (uintmax_t)n;
    char tmp[80];
    size_t pos = sizeof tmp;
    tmp[--pos] = '\0';
    do {
        tmp[--pos] = digits[u % (uintmax_t)base];
        u /= (uintmax_t)base;
    } while (u);
    strbuf sb;
    sb_init(&sb, &scratch);
    if (n < 0)
        sb_putc(&sb, '-');
    char bbuf[INT_BUFSZ];
    sb_puts(&sb, fmt_int(base, bbuf));
    sb_putc(&sb, '#');
    sb_puts(&sb, tmp + pos);
    return sb_cstr(&sb);
}

/**
 * @brief Apply a field attribute (`typeset -L`, `typeset -R`, `typeset -Z`)
 *        to a new value.
 *
 * When `v->width` is 0 (no explicit width given), the first assignment
 * establishes the width. Values are truncated or padded to `v->width`.
 */
static const char *fit_value(var *v, const char *value) {
    const char *s = value;
    if (v->flags & V_LJUST) {
        while (*s == ' ')
            s++;
        if (v->flags & V_ZFILL) {
            while (*s == '0' && s[1])
                s++;
        }
    } else if (v->flags & V_ZFILL) {
        while (*s == ' ')
            s++;
    }
    size_t n = strlen(s);
    if (v->width == 0)
        v->width = (int)n;
    size_t w = v->width > 0 ? (size_t)v->width : 0;
    char *p = arena_alloc(&scratch, w + 1);
    if (v->flags & V_LJUST) {
        if (n > w)
            n = w;
        memcpy(p, s, n);
        memset(p + n, ' ', w - n);
    } else {
        if (n > w) {
            s += n - w;
            n = w;
        }
        size_t pad = w - n;
        char fill = (v->flags & V_ZFILL) && n > 0 && is_digit(s[0]) ? '0' : ' ';
        memset(p, fill, pad);
        memcpy(p + pad, s, n);
    }
    p[w] = '\0';
    return p;
}

/** @brief The kinds of variable that change or refuse a value. */
static constexpr unsigned V_SPECIAL = V_READONLY | V_INTEGER | V_DYNAMIC |
                                      V_UPPER | V_LOWER | V_LJUST | V_RJUST |
                                      V_ZFILL;

/** @brief Store a value in a new block: the old one is too small, or not ours.
 */
static NOINLINE void var_store_new(var *v, const char *value, unsigned flags) {
    size_t cap;
    char *text = make_text(v->text, v->nlen, value, &cap);
    var_replace(v, text, cap, flags | (v->flags & V_NOFREE));
    v->flags &= ~V_NOFREE;
}

/** @brief Store a variable's final value. */
static inline void var_store(var *v, const char *value, unsigned flags) {
    var_capture(v);
    flags |= v->flags & ~(V_UNSET | V_NOFREE | V_DYNAMIC);
    if (opt.allexport)
        flags |= V_EXPORT;
    if (!var_reuse(v, value, flags))
        var_store_new(v, value, flags);
}

/** @brief var_assign() for a variable of an unusual kind (#V_SPECIAL). */
static NOINLINE void var_assign_special(var *v, const char *value,
                                        unsigned flags) {
    char num[INT_BUFSZ];
    if (v->flags & V_READONLY)
        sh_error("%.*s: is read only", (int)v->nlen, v->text);
    if ((v->flags & V_DYNAMIC) && v->set) {
        v->set(value);
        return;
    }
    if (v->flags & V_INTEGER) {
        intmax_t n = arith_eval(value);
        value = v->base >= 2 && v->base != 10 ? fmt_int_base(n, v->base)
                                              : fmt_int(n, num);
    }
    if (v->flags & (V_UPPER | V_LOWER))
        value = fold_value(v, value);
    if (v->flags & (V_LJUST | V_RJUST | V_ZFILL))
        value = fit_value(v, value);
    var_store(v, value, flags);
}

/**
 * @brief Assign to a variable.
 *
 * Fails with an error for a read-only variable.  An integer variable gets
 * the value of the expression. A dynamic one is handed the value.  While
 * a capturing scope is active the old value is saved first.
 *
 * @param v     Its record.
 * @param value New value.
 * @param flags Flags to add (V_EXPORT, V_READONLY).
 */
UNITY_STATIC void var_assign(var *v, const char *value, unsigned flags) {
    if (v->flags & V_SPECIAL)
        var_assign_special(v, value, flags);
    else
        var_store(v, value, flags);
}

/**
 * @brief var_assign() for a variable given by name, made if there is none.
 */
UNITY_STATIC void var_set_n(const char *name, size_t nlen, const char *value,
                            unsigned flags) {
    var_assign(var_find(name, nlen, true), value, flags);
}

/**
 * @brief Assign to a variable named by a NUL-terminated string.
 */
UNITY_STATIC void var_set(const char *name, const char *value, unsigned flags) {
    var_set_n(name, strlen(name), value, flags);
}

/**
 * @brief Can var_set() replace this variable without a side effect or error?
 *
 * A readonly, integer or dynamic variable is not plain: setting it raises,
 * converts the text, or calls a setter.
 */
UNITY_STATIC bool var_is_plain(const char *name) {
    var *v = var_find(name, strlen(name), false);
    return !v || !(v->flags & (V_READONLY | V_INTEGER | V_DYNAMIC));
}

/**
 * @brief Assign a number to a variable.
 */
UNITY_STATIC void var_set_long(const char *name, long value) {
    char buf[INT_BUFSZ];
    var_set(name, fmt_int(value, buf), 0);
}

/**
 * @brief Unset a variable.
 * @return false if it is read-only.
 */
UNITY_STATIC bool var_unset(const char *name) {
    size_t nlen = strlen(name);
    var *v = var_find(name, nlen, false);
    if (!v || (v->flags & V_UNSET && !(v->flags & V_EXPORT)))
        return true;
    if (v->flags & V_READONLY) {
        sh_warn("%s: is read only", name);
        return false;
    }
    var_capture(v);
    size_t cap;
    char *text = make_text(name, nlen, "", &cap);
    var_replace(v, text, cap, V_UNSET | (v->flags & V_NOFREE));
    v->flags &= ~V_NOFREE;
    return true;
}

/**
 * @brief Add attributes (export, read-only, integer) to a variable, creating it
 * unset if necessary.
 */
UNITY_STATIC void var_set_flags(const char *name, unsigned flags) {
    var *v = var_find(name, strlen(name), true);
    var_capture(v);
    v->flags |= flags;
    if (flags & V_EXPORT)
        env_dirty = true;
}

/**
 * @brief Set the field width of a `typeset -L`, `-R`, or `-Z` variable.
 */
UNITY_STATIC void var_set_width(const char *name, int width) {
    var *v = var_find(name, strlen(name), true);
    var_capture(v);
    v->width = width;
}

/**
 * @brief Set the output base of a `typeset -i[base]` variable.
 */
UNITY_STATIC void var_set_base(const char *name, int base) {
    var *v = var_find(name, strlen(name), true);
    var_capture(v);
    v->base = base;
}

/**
 * @brief Remove attributes from a variable (`typeset +x`, `typeset +i`).
 * @param name  Variable name.
 * @param flags V_EXPORT and/or V_INTEGER.
 */
UNITY_STATIC void var_clear_flags(const char *name, unsigned flags) {
    var *v = var_find(name, strlen(name), false);
    if (!v)
        return;
    var_capture(v);
    if (v->flags & flags & V_EXPORT)
        env_dirty = true;
    v->flags &= ~flags;
}

/**
 * @brief Call a function for the name of every variable that is set.
 * @param fn  Callback. Receives a NUL-terminated copy of the name.
 * @param arg Passed through to the callback.
 */
UNITY_STATIC void var_each(void (*fn)(const char *name, void *arg), void *arg) {
    for (size_t i = 0; i < VTAB_SIZE; i++) {
        for (const var *v = vtab[i]; v; v = v->next) {
            if (v->flags & V_UNSET)
                continue;
            arena_marker mark = arena_mark(&scratch);
            fn(arena_strndup(&scratch, v->text, v->nlen), arg);
            arena_release(&scratch, mark);
        }
    }
}

/* ---- scopes ---------------------------------------------------------- */

/**
 * @brief Enter a variable scope.
 * @param s       Caller-provided scope record.
 * @param capture Save every variable that changes while it is active.
 * @param is_func It is the scope of a function call (target of `local`).
 */
UNITY_STATIC void scope_push(varscope *s, bool capture, bool is_func) {
    s->prev = var_scope;
    s->saved = nullptr;
    s->depth = var_scope ? var_scope->depth + 1 : 1;
    s->capture = capture;
    s->func = is_func;
    var_scope = s;
    if (capture)
        captures++;
}

/**
 * @brief Leave the innermost scope, restoring every variable it saved.
 */
UNITY_STATIC void scope_pop(void) {
    varscope *s = var_scope;
    while (s->saved) {
        varsave *r = s->saved;
        var *v = r->v;
        unsigned old = v->flags;
        s->saved = r->next;
        if (v->text != r->text && !(v->flags & V_NOFREE))
            pool_put(v->text, v->cap);
        v->text = r->text;
        v->cap = r->cap;
        v->flags = r->flags;
        v->width = r->width;
        v->base = r->base;
        v->save_depth = r->prev_depth;
        var_changed(v, old);
        pool_put(r, r->self);
    }
    if (s->capture)
        captures--;
    var_scope = s->prev;
}

/**
 * @brief Pop scopes until `to` is innermost again (after an error).
 */
void scope_unwind(varscope *to) {
    while (var_scope != to)
        scope_pop();
}

/**
 * @brief Make a variable local to the innermost function call.
 * @return false if no function is running.
 */
UNITY_STATIC bool var_make_local(const char *name) {
    varscope *s = var_scope;
    while (s && !s->func)
        s = s->prev;
    if (!s)
        return false;
    var_save(var_find(name, strlen(name), true), s);
    return true;
}

/* ---- environment ----------------------------------------------------- */

/**
 * @brief The environment for a child: every exported variable.
 *
 * The vector points straight at the variables' `name=value` strings and
 * is rebuilt only after an exported variable has changed.
 */
UNITY_STATIC char **var_environ(void) {
    if (!env_dirty)
        return env_cache;
    size_t n = 0;
    for (size_t i = 0; i < VTAB_SIZE; i++) {
        for (var *v = vtab[i]; v; v = v->next) {
            if ((v->flags & (V_EXPORT | V_UNSET)) != V_EXPORT)
                continue;
            GROW_ARRAY(env_cache, env_cap, n + 2, 64);
            env_cache[n++] = v->text;
        }
    }
    if (!env_cache)
        env_cache = xmalloc(sizeof *env_cache);
    env_cache[n] = nullptr;
    env_dirty = false;
    return env_cache;
}

/**
 * @brief The environment plus extra `name=value` strings, which take priority
 * (the assignments in `X=1 command`).
 * @param extra  The extra strings.
 * @param nextra How many.
 * @return A vector in scratch memory.
 */
UNITY_STATIC char **var_environ_with(char **extra, int nextra) {
    char **base = var_environ();
    size_t n = 0;
    while (base[n])
        n++;
    char **env = arena_alloc(&scratch, (n + (size_t)nextra + 1) * sizeof *env);
    size_t k = 0;
    for (int i = 0; i < nextra; i++) {
        size_t nlen = (size_t)(simd_strchr(extra[i], '=') - extra[i]) + 1;
        bool shadowed = false;
        for (int j = i + 1; j < nextra && !shadowed; j++)
            shadowed = simd_strncmp(extra[i], extra[j], nlen) == 0;
        if (!shadowed)
            env[k++] = extra[i];
    }
    for (size_t i = 0; i < n; i++) {
        size_t nlen = (size_t)(simd_strchr(base[i], '=') - base[i]) + 1;
        bool shadowed = false;
        for (int j = 0; j < nextra && !shadowed; j++)
            shadowed = !simd_strncmp(base[i], extra[j], nlen);
        if (!shadowed)
            env[k++] = base[i];
    }
    env[k] = nullptr;
    return env;
}

/**
 * @brief qsort() comparison of two variables by their text.
 */
static int cmp_text(const void *a, const void *b) {
    const var *const *va = a;
    const var *const *vb = b;
    return strcmp((*va)->text, (*vb)->text);
}

/**
 * @brief Print variables in a form the shell can read back.
 * @param flag   Only variables with this flag. 0 for every set variable.
 * @param prefix Printed before each (`export `, `readonly `, ...).
 */
UNITY_STATIC void var_print_all(unsigned flag, const char *prefix) {
    size_t n = 0;
    size_t cap = 64;
    var **list = xmalloc(cap * sizeof *list);
    for (size_t i = 0; i < VTAB_SIZE; i++) {
        for (var *v = vtab[i]; v; v = v->next) {
            if (flag ? !(v->flags & flag) : (v->flags & V_UNSET) != 0)
                continue;
            GROW_ARRAY(list, cap, n + 1, 16);
            list[n++] = v;
        }
    }
    qsort(list, n, sizeof *list, cmp_text);
    for (size_t i = 0; i < n; i++) {
        const var *v = list[i];
        out_puts(&out1, prefix);
        out_write(&out1, v->text, v->nlen);
        if (!(v->flags & V_UNSET)) {
            const char *value =
                v->flags & V_DYNAMIC ? v->get() : v->text + v->nlen + 1;
            out_putc(&out1, '=');
            out_quote_listing(&out1, value);
        }
        out_putc(&out1, '\n');
    }
    free(list);
}

/* ---- special variables ----------------------------------------------- */

/**
 * @brief IFS hook: rebuild the splitting table.
 */
static void ifs_changed(const char *value) {
    if (!value)
        value = " \t\n";
    memset(ifs_class, IFS_NONE, sizeof ifs_class);
    memset(plain_byte, true, sizeof plain_byte);
    plain_byte[0] = false;
    for (const char *p = "*?[\\("; *p; p++)
        plain_byte[(unsigned char)*p] = false;
    for (const char *p = value; *p; p++) {
        bool space = *p == ' ' || *p == '\t' || *p == '\n';
        ifs_class[(unsigned char)*p] = space ? IFS_SPACE : IFS_HARD;
        plain_byte[(unsigned char)*p] = false;
    }
    ifs_first = value[0];
    ifs_default = streq(value, " \t\n");
}

/**
 * @brief Value of `$LINENO`.
 */
static const char *get_lineno(void) {
    static char buf[INT_BUFSZ];
    return fmt_int(cur_lineno, buf);
}

/**
 * @brief Value of `$FUNC_LINENO`: `$LINENO` counted from the running
 *        function's definition, which is line 1, and the file's line
 *        outside any function and in a `.` file.
 */
static const char *get_func_lineno(void) {
    static char buf[INT_BUFSZ];
    return fmt_int(cur_lineno - func_lineno_base, buf);
}

/**
 * @brief Value of `$PPID`.
 */
static const char *get_ppid(void) {
    static char buf[INT_BUFSZ];
    return fmt_int(getppid(), buf);
}

static unsigned random_state;
static bool random_seeded;

/** @brief Value of `$RANDOM`: a new number in 0..32767 on each read. */
static const char *get_random(void) {
    static char buf[INT_BUFSZ];
    if (!random_seeded) {
        if (!sys_random_bytes(&random_state, sizeof random_state))
            random_state = (unsigned)time(nullptr) ^ ((unsigned)getpid() << 8);
        random_seeded = true;
    }
    random_state = random_state * 1103515245u + 12345u;
    return fmt_int((random_state >> 16) & 0x7fff, buf);
}

/** @brief Assignment to `RANDOM` seeds the generator. */
static void set_random(const char *value) {
    random_state = (unsigned)strtoul(value, nullptr, 10);
    random_seeded = true;
}

static time_t seconds_base;

/** @brief `a - b`, wrapping: a script can set `SECONDS` to any number. */
static time_t seconds_sub(time_t a, time_t b) {
    return (time_t)((uintmax_t)a - (uintmax_t)b);
}

/** @brief Value of `$SECONDS`. */
static const char *get_seconds(void) {
    static char buf[INT_BUFSZ];
    return fmt_int((intmax_t)seconds_sub(time(nullptr), seconds_base), buf);
}

/** @brief Assignment to `SECONDS` restarts the count from that value. */
static void set_seconds(const char *value) {
    seconds_base =
        seconds_sub(time(nullptr), (time_t)strtol(value, nullptr, 10));
}

/** @brief Value of `$ERRNO`: the current C library errno. */
static const char *get_errno_var(void) {
    static char buf[INT_BUFSZ];
    return fmt_int((intmax_t)errno, buf);
}

/** @brief Fast static buffer for short `$_` values (avoids heap traffic). */
static char last_arg_small[64];
/** @brief Active pointer for `$_` (points to #last_arg_small or heap). */
static const char *last_arg_ptr;
/** @brief Heap buffer for `$_` values longer than #last_arg_small. */
static char *last_arg_heap;
/** @brief Allocated capacity of #last_arg_heap. */
static size_t last_arg_cap;

/** @brief Update `$_` without per-command heap churn. */
UNITY_STATIC void var_set_last_arg(const char *s) {
    if (!s || s == last_arg_ptr)
        return;
    size_t len = strlen(s) + 1;
    if (len <= sizeof last_arg_small) {
        memcpy(last_arg_small, s, len);
        last_arg_ptr = last_arg_small;
        return;
    }
    if (len > last_arg_cap) {
        size_t ncap = len * 2;
        last_arg_heap = xrealloc(last_arg_heap, ncap);
        last_arg_cap = ncap;
    }
    memcpy(last_arg_heap, s, len);
    last_arg_ptr = last_arg_heap;
}

#ifdef ZASH_FUZZ_LAST_ARG
/**
 * @brief Release the cached `$_` heap buffer between fuzzer inputs.
 *
 * Production keeps the buffer to avoid per-command heap churn, but a fuzzer
 * input must not start with a large allocation retained from the previous
 * input.
 */
UNITY_STATIC void var_fuzz_reset_last_arg(void) {
    free(last_arg_heap);
    last_arg_heap = nullptr;
    last_arg_cap = 0;
    last_arg_ptr = nullptr;
}
#endif

/**
 * @brief Save what the variable table does not hold: the `$RANDOM`
 *        generator, the `SECONDS` origin and `$_`.
 *
 * A command substitution run without a fork (cmdsub_forkless()) restores
 * them after its variable scope, whose restore of RANDOM and SECONDS
 * would otherwise reseed them from stale text.
 */
UNITY_STATIC void var_hidden_save(var_hidden *h) {
    h->random_state = random_state;
    h->random_seeded = random_seeded;
    h->seconds_base = seconds_base;
    h->last_arg = last_arg_ptr ? xstrdup(last_arg_ptr) : nullptr;
}

/** @brief Put back what var_hidden_save() saved, and free it. */
UNITY_STATIC void var_hidden_restore(var_hidden *h) {
    random_state = h->random_state;
    random_seeded = h->random_seeded;
    seconds_base = h->seconds_base;
    if (h->last_arg) {
        var_set_last_arg(h->last_arg);
        free(h->last_arg);
        h->last_arg = nullptr;
    } else {
        last_arg_ptr = nullptr;
    }
}

/** @brief Value of `$_`. */
static const char *get_underscore(void) {
    return last_arg_ptr ? last_arg_ptr : (arg0 ? arg0 : "");
}

/** @brief `_TAG_REDIR_IN` hook: cache the setting for redir.c. */
static void tag_in_changed(const char *v) {
    tag_redir[TAG_IN] = tag_value(v);
}

/** @brief `_TAG_REDIR_OUT` hook. */
static void tag_out_changed(const char *v) {
    tag_redir[TAG_OUT] = tag_value(v);
}

/** @brief `_TAG_REDIR_ERR` hook. */
static void tag_err_changed(const char *v) {
    tag_redir[TAG_ERR] = tag_value(v);
}

/**
 * @brief Attach a hook to a variable and run it for the current value
 *        (which may have come from the environment).
 */
static void watch(const char *name, void (*hook)(const char *value)) {
    var *v = var_find(name, strlen(name), true);
    v->hook = hook;
    hook((v->flags & V_UNSET) ? nullptr : v->text + v->nlen + 1);
}

/**
 * @brief A system fact for a ZOS_* variable. Never nullptr (a dynamic
 *        variable's getter must return a string).
 */
static const char *zos_info(sys_info_kind kind) {
    const char *s = sys_info(kind);
    return s ? s : "";
}

/* One getter per fact, `get_zos_SYSNAME()` and so on (ZOS_INFO in sys.h). */
#define ZOS_GETTER(name)                                                       \
    static const char *get_zos_##name(void) {                                  \
        return zos_info(SI_##name);                                            \
    }
ZOS_INFO(ZOS_GETTER)
#undef ZOS_GETTER

/**
 * @brief Give a variable a default value unless the environment supplied one.
 */
static void set_default(char *text) {
    size_t nlen = (size_t)(simd_strchr(text, '=') - text);
    if (!var_find(text, nlen, false))
        var_link(text, nlen, V_NOFREE);
}

/**
 * @brief Define a variable whose value is computed when it is read.
 * @param text Static `NAME=` string.
 * @param get  Function producing the value.
 */
static void set_dynamic(char *text, const char *(*get)(void)) {
    size_t nlen = strlen(text) - 1;
    var *v = var_find(text, nlen, false);
    if (!v)
        v = var_link(text, nlen, 0);
    v->flags |= V_NOFREE | V_DYNAMIC;
    v->flags &= ~(V_UNSET | V_EXPORT);
    v->get = get;
}

/**
 * @brief Set up the variable table from the environment and add the shell's own
 * variables.
 *
 * Imported strings are used where they are. Nothing is copied.
 */
UNITY_STATIC void var_init(char **envp) {
    static char ifs[] = "IFS= \t\n";
    static char ps1[] = "PS1=$ ";
    static char ps2[] = "PS2=> ";
    static char ps3[] = "PS3=#? ";
    static char ps4[] = "PS4=+ ";
    static char optind1[] = "OPTIND=1";
    static char lineno[] = "LINENO=";
    static char func_lineno[] = "FUNC_LINENO=";
    static char ppid[] = "PPID=";
    static char random[] = "RANDOM=";
    static char seconds[] = "SECONDS=";
    static char errnovar[] = "ERRNO=";
    static char underscore[] = "_=";

    /*
     * Imported strings are used where they are; nothing is copied.  A
     * set-ID shell does not take FPATH: a command not found on PATH is
     * loaded from it as a function and run with the shell's IDs, so an
     * inherited FPATH would run files the invoking user chose.  PS4 below
     * is the same, and main.c ignores ENV and the profiles likewise.
     */
    bool setid = sys_setid();
    for (; envp && *envp; envp++) {
        size_t nlen = name_len(*envp);
        if (setid && nlen == sizeof "FPATH" - 1 && STR_PREFIX(*envp, "FPATH"))
            continue;
        if (nlen && (*envp)[nlen] == '=' && !var_find(*envp, nlen, false))
            var_link(*envp, nlen, V_EXPORT | V_NOFREE);
    }

    /* IFS is never taken from the environment. */
    var *v = var_find("IFS", 3, false);
    if (v) {
        v->text = ifs;
        v->flags |= V_NOFREE;
    } else {
        v = var_link(ifs, 3, V_NOFREE);
    }
    v->hook = ifs_changed;
    ifs_changed(nullptr);

    /*
     * A set-ID shell does not take PS4 from the environment.  `set -x`
     * expands it, command substitution included, with the shell's effective
     * IDs, so an inherited PS4 would run a command the invoking user chose.
     */
    if (setid) {
        v = var_find("PS4", 3, false);
        if (v) {
            v->text = ps4;
            v->flags |= V_NOFREE;
        }
    }
    set_default(ps1);
    set_default(ps2);
    set_default(ps3);
    set_default(ps4);
    /* POSIX: OPTIND is 1 when the shell starts, whatever came in. */
    v = var_find("OPTIND", 6, false);
    if (v) {
        v->text = optind1;
        v->flags |= V_NOFREE;
    } else {
        set_default(optind1);
    }
    set_dynamic(lineno, get_lineno);
    set_dynamic(func_lineno, get_func_lineno);
    set_dynamic(ppid, get_ppid);
    /* Computed when read, so they cost nothing until a script asks. */
    seconds_base = time(nullptr);
    set_dynamic(random, get_random);
    var_find("RANDOM", 6, false)->set = set_random;
    set_dynamic(seconds, get_seconds);
    var_find("SECONDS", 7, false)->set = set_seconds;
    set_dynamic(errnovar, get_errno_var);
    set_dynamic(underscore, get_underscore);
    var_find("_", 1, false)->set = var_set_last_arg;
    if (SYS_MVS) {
        /* Read from control blocks or BPXPRMxx only when a script asks. */
#define ZOS_VARIABLE(name)                                                     \
    {                                                                          \
        static char text[] = "ZOS_" #name "=";                                 \
        set_dynamic(text, get_zos_##name);                                     \
    }
        ZOS_INFO(ZOS_VARIABLE)
#undef ZOS_VARIABLE
        watch("_TAG_REDIR_IN", tag_in_changed);
        watch("_TAG_REDIR_OUT", tag_out_changed);
        watch("_TAG_REDIR_ERR", tag_err_changed);
        watch("ZASH_DSN_CODESET", sys_dsn_codeset);
    }
}

/* ---- positional parameters ------------------------------------------- */

/**
 * @brief Header of the block holding a set of positional parameters.
 *
 * It carries a reference count so that a `for` loop iterating over the
 * parameters keeps them alive across a `set --` in the loop body.
 */
typedef struct paramblk {
    int refs;   /**< number of shparam copies owning this block */
    size_t cap; /* the size of this block */
    char **p;   /**< the argument vector, inside the same allocation */
} paramblk;

/**
 * @brief Take another reference to a block of positional parameters.
 */
UNITY_STATIC void params_hold(shparam *sp) {
    if (sp->base)
        sp->base->refs++;
}

/**
 * @brief Drop a copy of positional parameters.
 */
UNITY_STATIC void params_free(shparam *sp) {
    if (sp->base && --sp->base->refs <= 0)
        pool_put(sp->base, sp->base->cap);
    sp->base = nullptr;
}

/**
 * @brief Replace the positional parameters with a private copy of argv[0..n).
 */
UNITY_STATIC void params_set(char **argv, int n) {
    size_t bytes = ((size_t)n + 1) * sizeof(char *);
    size_t total = sizeof(paramblk) + bytes;
    for (int i = 0; i < n; i++)
        total += strlen(argv[i]) + 1;
    size_t cap;
    paramblk *b = pool_get(total, &cap);
    b->refs = 1;
    b->cap = cap;
    char **p = (char **)(b + 1);
    b->p = p;
    char *s = (char *)p + bytes;
    for (int i = 0; i < n; i++) {
        size_t len = strlen(argv[i]) + 1;
        p[i] = memcpy(s, argv[i], len);
        s += len;
    }
    p[n] = nullptr;
    params_free(&shellparam);
    shellparam = (shparam){n, p, b};
}
