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
#include <time.h>
#include <unistd.h>

#include "expand.h"
#include "parser.h"
#include "sys.h"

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
 * @brief Build a heap `name=value` string.
 */
static char *make_text(const char *name, size_t nlen, const char *value) {
    size_t vlen = strlen(value);
    char *t = xmalloc(nlen + vlen + 2);
    memcpy(t, name, nlen);
    t[nlen] = '=';
    memcpy(t + nlen + 1, value, vlen + 1);
    return t;
}

/**
 * @brief Look up a variable.
 * @param name   Name (not NUL-terminated).
 * @param nlen   Its length.
 * @param create Make an unset variable if there is none.
 * @return The variable, or nullptr.
 */
var *var_find(const char *name, size_t nlen, bool create) {
    for (var *v = vtab[hash_name(name, nlen)]; v; v = v->next) {
        if (v->nlen == nlen && !memcmp(v->text, name, nlen))
            return v;
    }
    if (!create)
        return nullptr;
    return var_link(make_text(name, nlen, ""), nlen, V_UNSET);
}

/**
 * @brief Value of a variable.
 * @param name Name (not NUL-terminated).
 * @param nlen Its length.
 * @return The value, or nullptr if the variable is unset.
 */
const char *var_get_n(const char *name, size_t nlen) {
    const var *v = var_find(name, nlen, false);
    if (!v || (v->flags & V_UNSET))
        return nullptr;
    if (v->flags & V_DYNAMIC)
        return v->get();
    return v->text + nlen + 1;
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
static void var_replace(var *v, char *text, unsigned flags) {
    unsigned old = v->flags;
    if (!(old & V_NOFREE))
        free(v->text);
    v->text = text;
    v->flags = flags;
    var_changed(v, old);
}

/** @brief Capturing scopes active: none means no assignment looks. */
static int captures;

static void var_capture(var *v);

/**
 * @brief Record a variable's current state in a scope, once per scope.
 *
 * The save record takes over ownership of the old text.
 */
void var_save(var *v, varscope *s) {
    if (v->save_depth == s->depth)
        return;
    varsave *r = xmalloc(sizeof *r);
    *r = (varsave){
        s->saved, v, v->text, v->flags, v->width, v->base, v->save_depth,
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
    for (size_t i = 0; i < n; i++)
        p[i] = v->flags & V_UPPER ? (char)toupper((unsigned char)value[i])
                                  : (char)tolower((unsigned char)value[i]);
    p[n] = '\0';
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

/**
 * @brief Assign to a variable.
 *
 * Fails with an error for a read-only variable.  An integer variable gets
 * the value of the expression. A dynamic one is handed the value.  While
 * a capturing scope is active the old value is saved first.
 *
 * @param name  Name (not NUL-terminated).
 * @param nlen  Its length.
 * @param value New value.
 * @param flags Flags to add (V_EXPORT, V_READONLY).
 */
void var_set_n(const char *name, size_t nlen, const char *value,
               unsigned flags) {
    var *v = var_find(name, nlen, true);
    char num[INT_BUFSZ];
    /* One test covers every unusual kind of variable. */
    if (v->flags & (V_READONLY | V_INTEGER | V_DYNAMIC)) {
        if (v->flags & V_READONLY)
            sh_error("%.*s: is read only", (int)nlen, name);
        if ((v->flags & V_DYNAMIC) && v->set) {
            v->set(value);
            return;
        }
        if (v->flags & V_INTEGER) {
            intmax_t n = arith_eval(value);
            value = v->base >= 2 && v->base != 10 ? fmt_int_base(n, v->base)
                                                  : fmt_int(n, num);
        }
    }
    if (v->flags & (V_UPPER | V_LOWER))
        value = fold_value(v, value);
    if (v->flags & (V_LJUST | V_RJUST | V_ZFILL))
        value = fit_value(v, value);
    var_capture(v);
    unsigned keep = v->flags & ~(V_UNSET | V_NOFREE | V_DYNAMIC);
    if (opt.allexport)
        flags |= V_EXPORT;
    char *text = make_text(name, nlen, value);
    var_replace(v, text, keep | flags | (v->flags & V_NOFREE));
    v->flags &= ~V_NOFREE;
}

/**
 * @brief Assign to a variable named by a NUL-terminated string.
 */
void var_set(const char *name, const char *value, unsigned flags) {
    var_set_n(name, strlen(name), value, flags);
}

/**
 * @brief Can var_set() replace this variable without a side effect or error?
 *
 * A readonly, integer or dynamic variable is not plain: setting it raises,
 * converts the text, or calls a setter.
 */
bool var_is_plain(const char *name) {
    var *v = var_find(name, strlen(name), false);
    return !v || !(v->flags & (V_READONLY | V_INTEGER | V_DYNAMIC));
}

/**
 * @brief Assign a number to a variable.
 */
void var_set_long(const char *name, long value) {
    char buf[32];
    snprintf(buf, sizeof buf, "%ld", value);
    var_set(name, buf, 0);
}

/**
 * @brief Unset a variable.
 * @return false if it is read-only.
 */
bool var_unset(const char *name) {
    size_t nlen = strlen(name);
    var *v = var_find(name, nlen, false);
    if (!v || (v->flags & V_UNSET && !(v->flags & V_EXPORT)))
        return true;
    if (v->flags & V_READONLY) {
        sh_warn("%s: is read only", name);
        return false;
    }
    var_capture(v);
    char *text = make_text(name, nlen, "");
    var_replace(v, text, V_UNSET | (v->flags & V_NOFREE));
    v->flags &= ~V_NOFREE;
    return true;
}

/**
 * @brief Add attributes (export, read-only, integer) to a variable, creating it
 * unset if necessary.
 */
void var_set_flags(const char *name, unsigned flags) {
    var *v = var_find(name, strlen(name), true);
    var_capture(v);
    v->flags |= flags;
    if (flags & V_EXPORT)
        env_dirty = true;
}

/**
 * @brief Set the field width of a `typeset -L`, `-R`, or `-Z` variable.
 */
void var_set_width(const char *name, int width) {
    var *v = var_find(name, strlen(name), true);
    var_capture(v);
    v->width = width;
}

/**
 * @brief Set the output base of a `typeset -i[base]` variable.
 */
void var_set_base(const char *name, int base) {
    var *v = var_find(name, strlen(name), true);
    var_capture(v);
    v->base = base;
}

/**
 * @brief Remove attributes from a variable (`typeset +x`, `typeset +i`).
 * @param name  Variable name.
 * @param flags V_EXPORT and/or V_INTEGER.
 */
void var_clear_flags(const char *name, unsigned flags) {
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
void var_each(void (*fn)(const char *name, void *arg), void *arg) {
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
void scope_push(varscope *s, bool capture, bool is_func) {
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
void scope_pop(void) {
    varscope *s = var_scope;
    while (s->saved) {
        varsave *r = s->saved;
        var *v = r->v;
        unsigned old = v->flags;
        s->saved = r->next;
        if (v->text != r->text && !(v->flags & V_NOFREE))
            free(v->text);
        v->text = r->text;
        v->flags = r->flags;
        v->width = r->width;
        v->base = r->base;
        v->save_depth = r->prev_depth;
        var_changed(v, old);
        free(r);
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
bool var_make_local(const char *name) {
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
char **var_environ(void) {
    if (!env_dirty)
        return env_cache;
    size_t n = 0;
    for (size_t i = 0; i < VTAB_SIZE; i++) {
        for (var *v = vtab[i]; v; v = v->next) {
            if ((v->flags & (V_EXPORT | V_UNSET)) != V_EXPORT)
                continue;
            if (n + 1 >= env_cap) {
                env_cap = env_cap ? env_cap * 2 : 64;
                env_cache = xrealloc(env_cache, env_cap * sizeof *env_cache);
            }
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
char **var_environ_with(char **extra, int nextra) {
    char **base = var_environ();
    size_t n = 0;
    while (base[n])
        n++;
    char **env = arena_alloc(&scratch, (n + (size_t)nextra + 1) * sizeof *env);
    size_t k = 0;
    for (int i = 0; i < nextra; i++) {
        size_t nlen = (size_t)(strchr(extra[i], '=') - extra[i]) + 1;
        bool shadowed = false;
        for (int j = i + 1; j < nextra && !shadowed; j++)
            shadowed = strncmp(extra[i], extra[j], nlen) == 0;
        if (!shadowed)
            env[k++] = extra[i];
    }
    for (size_t i = 0; i < n; i++) {
        size_t nlen = (size_t)(strchr(base[i], '=') - base[i]) + 1;
        bool shadowed = false;
        for (int j = 0; j < nextra && !shadowed; j++)
            shadowed = !strncmp(base[i], extra[j], nlen);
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
void var_print_all(unsigned flag, const char *prefix) {
    size_t n = 0;
    size_t cap = 64;
    var **list = xmalloc(cap * sizeof *list);
    for (size_t i = 0; i < VTAB_SIZE; i++) {
        for (var *v = vtab[i]; v; v = v->next) {
            if (flag ? !(v->flags & flag) : (v->flags & V_UNSET) != 0)
                continue;
            if (n == cap)
                list = xrealloc(list, (cap *= 2) * sizeof *list);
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
    for (const char *p = value; *p; p++) {
        bool space = *p == ' ' || *p == '\t' || *p == '\n';
        ifs_class[(unsigned char)*p] = space ? IFS_SPACE : IFS_HARD;
    }
    ifs_first = value[0];
    ifs_default = strcmp(value, " \t\n") == 0;
}

/**
 * @brief Value of `$LINENO`.
 */
static const char *get_lineno(void) {
    static char buf[16];
    /* Text read from a string (eval, a trap action) numbers its lines from
     * where it started in the script, not from the function. */
    bool from_string = input && input->fd < 0 && !input->autopop;
    snprintf(buf, sizeof buf, "%d",
             cur_lineno - (from_string ? 0 : lineno_base));
    return buf;
}

/**
 * @brief Value of `$PPID`.
 */
static const char *get_ppid(void) {
    static char buf[24];
    snprintf(buf, sizeof buf, "%ld", (long)getppid());
    return buf;
}

static unsigned random_state;
static bool random_seeded;

/** @brief Value of `$RANDOM`: a new number in 0..32767 on each read. */
static const char *get_random(void) {
    static char buf[INT_BUFSZ];
    if (!random_seeded) {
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

/** @brief Value of `$SECONDS`. */
static const char *get_seconds(void) {
    static char buf[INT_BUFSZ];
    return fmt_int((intmax_t)(time(nullptr) - seconds_base), buf);
}

/** @brief Assignment to `SECONDS` restarts the count from that value. */
static void set_seconds(const char *value) {
    seconds_base = time(nullptr) - (time_t)strtol(value, nullptr, 10);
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
void var_set_last_arg(const char *s) {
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

/**
 * @brief Save what the variable table does not hold: the `$RANDOM`
 *        generator, the `SECONDS` origin and `$_`.
 *
 * A command substitution run without a fork (cmdsub_forkless()) restores
 * them after its variable scope, whose restore of RANDOM and SECONDS
 * would otherwise reseed them from stale text.
 */
void var_hidden_save(var_hidden *h) {
    h->random_state = random_state;
    h->random_seeded = random_seeded;
    h->seconds_base = seconds_base;
    h->last_arg = last_arg_ptr ? xstrdup(last_arg_ptr) : nullptr;
}

/** @brief Put back what var_hidden_save() saved, and free it. */
void var_hidden_restore(var_hidden *h) {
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

/**
 * @brief Give a variable a default value unless the environment supplied one.
 */
/**
 * @brief Decode the value of a `_TAG_REDIR_*` variable.
 */
tag_mode tag_value(const char *v) {
    if (v && !strcmp(v, "TXT"))
        return TAG_TXT;
    if (v && !strcmp(v, "BIN"))
        return TAG_BIN;
    return TAG_UNSET;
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

/** @brief Value of `$ZOS_SYSNAME`: the system (LPAR) name. */
static const char *get_zos_sysname(void) {
    return zos_info(SI_SYSNAME);
}

/** @brief Value of `$ZOS_SYSPLEX`: the sysplex name. */
static const char *get_zos_sysplex(void) {
    return zos_info(SI_SYSPLEX);
}

/** @brief Value of `$ZOS_SYSCLONE`: the 1-2 char system clone ID. */
static const char *get_zos_sysclone(void) {
    return zos_info(SI_SYSCLONE);
}

/** @brief Value of `$ZOS_LPARNAME`: the LPAR name from ECVTLPNM. */
static const char *get_zos_lparname(void) {
    return zos_info(SI_LPARNAME);
}

/** @brief Value of `$ZOS_RELEASE`: version and release, "03.02.00". */
static const char *get_zos_release(void) {
    return zos_info(SI_RELEASE);
}

/** @brief Value of `$ZOS_ASID`: the shell's address space ID, in hex. */
static const char *get_zos_asid(void) {
    return zos_info(SI_ASID);
}

/** @brief Value of `$ZOS_JOBNAME`: the shell's job name. */
static const char *get_zos_jobname(void) {
    return zos_info(SI_JOBNAME);
}

/** @brief Value of `$ZOS_JOBID`: the JES job ID from JSABJBID. */
static const char *get_zos_jobid(void) {
    return zos_info(SI_JOBID);
}

/** @brief Value of `$ZOS_SMFID`: the 4-char SMF ID from SMCASID. */
static const char *get_zos_smfid(void) {
    return zos_info(SI_SMFID);
}

/** @brief Value of `$ZOS_IPLVOL`: the 6-char SYSRES volume from UCBVOLI. */
static const char *get_zos_iplvol(void) {
    return zos_info(SI_IPLVOL);
}

static const char *get_zos_maxprocsys(void) {
    return zos_info(SI_MAXPROCSYS);
}

static const char *get_zos_maxprocuser(void) {
    return zos_info(SI_MAXPROCUSER);
}

static const char *get_zos_maxfileproc(void) {
    return zos_info(SI_MAXFILEPROC);
}

static const char *get_zos_maxthreads(void) {
    return zos_info(SI_MAXTHREADS);
}

static const char *get_zos_maxassize(void) {
    return zos_info(SI_MAXASSIZE);
}

static const char *get_zos_autocvt(void) {
    return zos_info(SI_AUTOCVT);
}

static const char *get_zos_omvs_sysplex(void) {
    return zos_info(SI_OMVS_SYSPLEX);
}

static const char *get_zos_bpxprm(void) {
    return zos_info(SI_BPXPRM);
}

static void set_default(char *text) {
    size_t nlen = (size_t)(strchr(text, '=') - text);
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
void var_init(char **envp) {
    static char ifs[] = "IFS= \t\n";
    static char ps1[] = "PS1=$ ";
    static char ps2[] = "PS2=> ";
    static char ps3[] = "PS3=#? ";
    static char ps4[] = "PS4=+ ";
    static char optind1[] = "OPTIND=1";
    static char lineno[] = "LINENO=";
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
        if (setid && nlen == 5 && !strncmp(*envp, "FPATH", 5))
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
        static char sysname[] = "ZOS_SYSNAME=";
        static char sysplex[] = "ZOS_SYSPLEX=";
        static char sysclone[] = "ZOS_SYSCLONE=";
        static char lparname[] = "ZOS_LPARNAME=";
        static char release[] = "ZOS_RELEASE=";
        static char asid[] = "ZOS_ASID=";
        static char jobname[] = "ZOS_JOBNAME=";
        static char jobid[] = "ZOS_JOBID=";
        static char smfid[] = "ZOS_SMFID=";
        static char iplvol[] = "ZOS_IPLVOL=";
        static char maxprocsys[] = "ZOS_MAXPROCSYS=";
        static char maxprocuser[] = "ZOS_MAXPROCUSER=";
        static char maxfileproc[] = "ZOS_MAXFILEPROC=";
        static char maxthreads[] = "ZOS_MAXTHREADS=";
        static char maxassize[] = "ZOS_MAXASSIZE=";
        static char autocvt[] = "ZOS_AUTOCVT=";
        static char omvs_sysplex[] = "ZOS_OMVS_SYSPLEX=";
        static char bpxprm[] = "ZOS_BPXPRM=";
        /* Read from control blocks / BPXPRMxx only when a script asks. */
        set_dynamic(sysname, get_zos_sysname);
        set_dynamic(sysplex, get_zos_sysplex);
        set_dynamic(sysclone, get_zos_sysclone);
        set_dynamic(lparname, get_zos_lparname);
        set_dynamic(release, get_zos_release);
        set_dynamic(asid, get_zos_asid);
        set_dynamic(jobname, get_zos_jobname);
        set_dynamic(jobid, get_zos_jobid);
        set_dynamic(smfid, get_zos_smfid);
        set_dynamic(iplvol, get_zos_iplvol);
        set_dynamic(maxprocsys, get_zos_maxprocsys);
        set_dynamic(maxprocuser, get_zos_maxprocuser);
        set_dynamic(maxfileproc, get_zos_maxfileproc);
        set_dynamic(maxthreads, get_zos_maxthreads);
        set_dynamic(maxassize, get_zos_maxassize);
        set_dynamic(autocvt, get_zos_autocvt);
        set_dynamic(omvs_sysplex, get_zos_omvs_sysplex);
        set_dynamic(bpxprm, get_zos_bpxprm);
        watch("_TAG_REDIR_IN", tag_in_changed);
        watch("_TAG_REDIR_OUT", tag_out_changed);
        watch("_TAG_REDIR_ERR", tag_err_changed);
    }
}

/* ---- positional parameters ------------------------------------------- */

/**
 * @brief Header of the heap block holding a set of positional parameters.
 *
 * It carries a reference count so that a `for` loop iterating over the
 * parameters keeps them alive across a `set --` in the loop body.
 */
struct paramblk {
    int refs; /**< number of shparam copies owning this block */
    char **p; /**< the argument vector, inside the same allocation */
};

/**
 * @brief Take another reference to a block of positional parameters.
 */
void params_hold(shparam *sp) {
    if (sp->base)
        sp->base->refs++;
}

/**
 * @brief Free a heap copy of positional parameters.
 */
void params_free(shparam *sp) {
    if (sp->base && --sp->base->refs <= 0)
        free(sp->base);
    sp->base = nullptr;
}

/**
 * @brief Replace the positional parameters with a private copy of argv[0..n).
 */
void params_set(char **argv, int n) {
    size_t bytes = ((size_t)n + 1) * sizeof(char *);
    size_t total = sizeof(struct paramblk) + bytes;
    for (int i = 0; i < n; i++)
        total += strlen(argv[i]) + 1;
    struct paramblk *b = xmalloc(total);
    b->refs = 1;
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
