/*
 * var.c: shell variables.
 *
 * Each variable is stored as one "name=value" string so that the
 * environment for a child is just an array of pointers into the table.
 */
#include "var.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

constexpr size_t VTAB_SIZE = 128;

struct varsave {
    struct varsave *next;
    struct var *v;
    char *text;
    unsigned flags;
    int prev_depth;
};

static struct var *vtab[VTAB_SIZE];
static struct arena var_arena; /* struct var is never freed */
static char **env_cache;
static size_t env_cap;
static bool env_dirty = true;

struct varscope *var_scope;
struct shparam shellparam;
unsigned char ifs_class[256];
char ifs_first = ' ';

static unsigned hash_name(const char *s, size_t n) {
    unsigned h = 5381;
    while (n--)
        h = h * 33 + (unsigned char)*s++;
    return h % VTAB_SIZE;
}

static struct var *var_link(char *text, size_t nlen, unsigned flags) {
    struct var *v = arena_alloc(&var_arena, sizeof *v);
    *v = (struct var){.text = text, .nlen = nlen, .flags = flags};
    struct var **bucket = &vtab[hash_name(text, nlen)];
    v->next = *bucket;
    *bucket = v;
    return v;
}

static char *make_text(const char *name, size_t nlen, const char *value) {
    size_t vlen = strlen(value);
    char *t = xmalloc(nlen + vlen + 2);
    memcpy(t, name, nlen);
    t[nlen] = '=';
    memcpy(t + nlen + 1, value, vlen + 1);
    return t;
}

struct var *var_find(const char *name, size_t nlen, bool create) {
    for (struct var *v = vtab[hash_name(name, nlen)]; v; v = v->next) {
        if (v->nlen == nlen && !memcmp(v->text, name, nlen))
            return v;
    }
    if (!create)
        return nullptr;
    return var_link(make_text(name, nlen, ""), nlen, V_UNSET);
}

const char *var_get_n(const char *name, size_t nlen) {
    const struct var *v = var_find(name, nlen, false);
    if (!v || (v->flags & V_UNSET))
        return nullptr;
    if (v->flags & V_DYNAMIC)
        return v->get();
    return v->text + nlen + 1;
}

const char *var_get(const char *name) {
    return var_get_n(name, strlen(name));
}

static void var_changed(struct var *v, unsigned old_flags) {
    if ((v->flags | old_flags) & V_EXPORT)
        env_dirty = true;
    if (v->hook)
        v->hook((v->flags & V_UNSET) ? nullptr : v->text + v->nlen + 1);
}

/* Replace a variable's text, freeing the old one if the table owns it. */
static void var_replace(struct var *v, char *text, unsigned flags) {
    unsigned old = v->flags;
    if (!(old & V_NOFREE))
        free(v->text);
    v->text = text;
    v->flags = flags;
    var_changed(v, old);
}

void var_save(struct var *v, struct varscope *s) {
    if (v->save_depth == s->depth)
        return;
    struct varsave *r = xmalloc(sizeof *r);
    *r = (struct varsave){s->saved, v, v->text, v->flags, v->save_depth};
    s->saved = r;
    v->flags |= V_NOFREE; /* the save record owns the old text now */
    v->save_depth = s->depth;
}

void var_set_n(const char *name, size_t nlen, const char *value,
               unsigned flags) {
    struct var *v = var_find(name, nlen, true);
    if (v->flags & V_READONLY)
        sh_error("%.*s: is read only", (int)nlen, name);
    if (var_scope && var_scope->capture)
        var_save(v, var_scope);
    unsigned keep = v->flags & ~(V_UNSET | V_NOFREE | V_DYNAMIC);
    if (opt.allexport)
        flags |= V_EXPORT;
    char *text = make_text(name, nlen, value);
    var_replace(v, text, keep | flags | (v->flags & V_NOFREE));
    v->flags &= ~V_NOFREE;
}

void var_set(const char *name, const char *value, unsigned flags) {
    var_set_n(name, strlen(name), value, flags);
}

void var_set_long(const char *name, long value) {
    char buf[32];
    snprintf(buf, sizeof buf, "%ld", value);
    var_set(name, buf, 0);
}

bool var_unset(const char *name) {
    size_t nlen = strlen(name);
    struct var *v = var_find(name, nlen, false);
    if (!v || (v->flags & V_UNSET && !(v->flags & V_EXPORT)))
        return true;
    if (v->flags & V_READONLY) {
        sh_warn("%s: is read only", name);
        return false;
    }
    if (var_scope && var_scope->capture)
        var_save(v, var_scope);
    char *text = make_text(name, nlen, "");
    var_replace(v, text, V_UNSET | (v->flags & V_NOFREE));
    v->flags &= ~V_NOFREE;
    return true;
}

void var_set_flags(const char *name, unsigned flags) {
    struct var *v = var_find(name, strlen(name), true);
    if (var_scope && var_scope->capture)
        var_save(v, var_scope);
    v->flags |= flags;
    if (flags & V_EXPORT)
        env_dirty = true;
}

/* ---- scopes ---------------------------------------------------------- */

void scope_push(struct varscope *s, bool capture, bool func) {
    s->prev = var_scope;
    s->saved = nullptr;
    s->depth = var_scope ? var_scope->depth + 1 : 1;
    s->capture = capture;
    s->func = func;
    var_scope = s;
}

void scope_pop(void) {
    struct varscope *s = var_scope;
    while (s->saved) {
        struct varsave *r = s->saved;
        struct var *v = r->v;
        unsigned old = v->flags;
        s->saved = r->next;
        if (v->text != r->text && !(v->flags & V_NOFREE))
            free(v->text);
        v->text = r->text;
        v->flags = r->flags;
        v->save_depth = r->prev_depth;
        var_changed(v, old);
        free(r);
    }
    var_scope = s->prev;
}

void scope_unwind(struct varscope *to) {
    while (var_scope != to)
        scope_pop();
}

/* Make `name` local to the innermost function call. */
bool var_make_local(const char *name) {
    struct varscope *s = var_scope;
    while (s && !s->func)
        s = s->prev;
    if (!s)
        return false;
    var_save(var_find(name, strlen(name), true), s);
    return true;
}

/* ---- environment ----------------------------------------------------- */

char **var_environ(void) {
    if (!env_dirty)
        return env_cache;
    size_t n = 0;
    for (size_t i = 0; i < VTAB_SIZE; i++) {
        for (struct var *v = vtab[i]; v; v = v->next) {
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

/* The environment plus `extra` "name=value" strings, which take priority. */
char **var_environ_with(char **extra, int nextra) {
    char **base = var_environ();
    size_t n = 0;
    while (base[n])
        n++;
    char **env = arena_alloc(&scratch, (n + (size_t)nextra + 1) * sizeof *env);
    size_t k = 0;
    for (int i = 0; i < nextra; i++)
        env[k++] = extra[i];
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

static int cmp_text(const void *a, const void *b) {
    const struct var *const *va = a;
    const struct var *const *vb = b;
    return strcmp((*va)->text, (*vb)->text);
}

/*
 * Print variables that have `flag` (all set variables if flag is 0), one
 * per line, each preceded by `prefix`, in a form the shell can read back.
 */
void var_print_all(unsigned flag, const char *prefix) {
    size_t n = 0;
    size_t cap = 64;
    struct var **list = xmalloc(cap * sizeof *list);
    for (size_t i = 0; i < VTAB_SIZE; i++) {
        for (struct var *v = vtab[i]; v; v = v->next) {
            if (flag ? !(v->flags & flag) : (v->flags & V_UNSET) != 0)
                continue;
            if (n == cap)
                list = xrealloc(list, (cap *= 2) * sizeof *list);
            list[n++] = v;
        }
    }
    qsort(list, n, sizeof *list, cmp_text);
    for (size_t i = 0; i < n; i++) {
        const struct var *v = list[i];
        out_puts(&out1, prefix);
        out_write(&out1, v->text, v->nlen);
        if (!(v->flags & V_UNSET)) {
            const char *value =
                v->flags & V_DYNAMIC ? v->get() : v->text + v->nlen + 1;
            out_putc(&out1, '=');
            out_quote(&out1, value);
        }
        out_putc(&out1, '\n');
    }
    free(list);
}

/* ---- special variables ----------------------------------------------- */

static void ifs_changed(const char *value) {
    if (!value)
        value = " \t\n";
    memset(ifs_class, IFS_NONE, sizeof ifs_class);
    for (const char *p = value; *p; p++) {
        bool space = *p == ' ' || *p == '\t' || *p == '\n';
        ifs_class[(unsigned char)*p] = space ? IFS_SPACE : IFS_HARD;
    }
    ifs_first = value[0];
}

static const char *get_lineno(void) {
    static char buf[16];
    snprintf(buf, sizeof buf, "%d", cur_lineno);
    return buf;
}

static const char *get_ppid(void) {
    static char buf[24];
    snprintf(buf, sizeof buf, "%ld", (long)getppid());
    return buf;
}

static void set_default(char *text) {
    size_t nlen = (size_t)(strchr(text, '=') - text);
    if (!var_find(text, nlen, false))
        var_link(text, nlen, V_NOFREE);
}

static void set_dynamic(char *text, const char *(*get)(void)) {
    size_t nlen = strlen(text) - 1;
    struct var *v = var_find(text, nlen, false);
    if (!v)
        v = var_link(text, nlen, 0);
    v->flags |= V_NOFREE | V_DYNAMIC;
    v->flags &= ~V_UNSET;
    v->get = get;
}

void var_init(char **envp) {
    static char ifs[] = "IFS= \t\n";
    static char ps1[] = "PS1=$ ";
    static char ps2[] = "PS2=> ";
    static char ps4[] = "PS4=+ ";
    static char optind1[] = "OPTIND=1";
    static char lineno[] = "LINENO=";
    static char ppid[] = "PPID=";

    /* Imported strings are used where they are; nothing is copied. */
    for (; envp && *envp; envp++) {
        size_t nlen = name_len(*envp);
        if (nlen && (*envp)[nlen] == '=' && !var_find(*envp, nlen, false))
            var_link(*envp, nlen, V_EXPORT | V_NOFREE);
    }

    /* IFS is never taken from the environment. */
    struct var *v = var_find("IFS", 3, false);
    if (v) {
        v->text = ifs;
        v->flags |= V_NOFREE;
    } else {
        v = var_link(ifs, 3, V_NOFREE);
    }
    v->hook = ifs_changed;
    ifs_changed(nullptr);

    set_default(ps1);
    set_default(ps2);
    set_default(ps4);
    set_default(optind1);
    set_dynamic(lineno, get_lineno);
    set_dynamic(ppid, get_ppid);
}

/* ---- positional parameters ------------------------------------------- */

void params_free(struct shparam *sp) {
    free(sp->base);
    sp->base = nullptr;
}

/* Replace the positional parameters with a private copy of argv[0..n). */
void params_set(char **argv, int n) {
    size_t bytes = ((size_t)n + 1) * sizeof(char *);
    size_t total = bytes;
    for (int i = 0; i < n; i++)
        total += strlen(argv[i]) + 1;
    char **p = xmalloc(total);
    char *s = (char *)p + bytes;
    for (int i = 0; i < n; i++) {
        size_t len = strlen(argv[i]) + 1;
        p[i] = memcpy(s, argv[i], len);
        s += len;
    }
    p[n] = nullptr;
    params_free(&shellparam);
    shellparam = (struct shparam){n, p, p};
}
