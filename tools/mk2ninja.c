/**
 * @file mk2ninja.c
 * @brief Convert a POSIX Makefile into build.ninja, for people who have Ninja.
 *
 *     mk2ninja [NAME=value ...]           generate build.ninja from Makefile
 *     ninja                               what `make` builds
 *     ninja check                         any target the Makefile has
 *
 * The Makefile stays the only place a build is described: build.ninja is
 * generated, not committed, and Ninja converts again by itself when the
 * Makefile (or a local mk2ninja binary) changes.
 *
 * A NAME=value sets a macro as on make's command line (CC=clang,
 * CFLAGS=-O2).  It is fixed in build.ninja: to change it, convert again.
 *
 * What a target becomes:
 *   - A file is one build statement: its prerequisites and its recipe, with
 *     the macros expanded.  Ninja also rebuilds when the command changes.
 *   - A .PHONY target with a recipe is a task.  It runs every time it is
 *     asked for, one at a time, on the terminal.
 *   - A recipe that asks `uname` which of two $(MAKE) targets to build gets
 *     the one for this system, as a prerequisite, so Ninja never starts
 *     another build of the same tree (e.g., an OS/390 target on z/OS vs.
 *     a POSIX target elsewhere).
 *
 * It reads strictly POSIX Makefiles and stops with an error at anything it
 * does not understand, rather than guess.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char INPUT[] = "Makefile";
static const char OUTPUT[] = "build.ninja";
static const char OUTPUT_NEW[] = "build.ninja.new";
/** @brief expand() leaves this one macro alone, for take_goals() to find. */
static const char SUBMAKE[] = "$(MAKE)";

/** @brief What a macro name is made of, and what needs no quoting for Ninja
 *         or the shell. */
#define DIGITS "0123456789"
#define NAME_CHARS                                                             \
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ_abcdefghijklmnopqrstuvwxyz" DIGITS
#define PLAIN_CHARS NAME_CHARS "./+-"
static const char BLANKS[] = " \t";

/** @brief Deepest nesting of macros, includes, and conditionals. */
static constexpr int EXPAND_MAX = 32;
static constexpr int INCLUDE_MAX = 32;
static constexpr int COND_MAX = 64;

#ifdef __MVS__
static constexpr bool ON_ZOS = true;
#else
static constexpr bool ON_ZOS = false;
#endif

/* ---- memory and strings ----------------------------------------------- */

/** @brief Growable string. */
typedef struct buf {
    char *data;
    size_t len;
    size_t cap;
} buf;

/** @brief Growable list of strings. */
typedef struct list {
    char **v;
    size_t n;
    size_t cap;
} list;

/** @brief Current file and line being read, or nullptr / 0. */
static const char *cur_file;
static int lineno;

/**
 * @brief Report an error, with the file and line when one is being read, and
 *        exit.
 */
[[noreturn]] static void die(const char *fmt, ...) {
    va_list ap;
    if (lineno)
        (void)fprintf(stderr, "mk2ninja: %s:%d: ", cur_file ? cur_file : INPUT,
                      lineno);
    else
        (void)fputs("mk2ninja: ", stderr);
    va_start(ap, fmt);
    (void)vfprintf(stderr, fmt, ap);
    va_end(ap);
    (void)fputc('\n', stderr);
    exit(1);
}

/** @brief realloc() an array to hold `n` elements, or exit. */
static void *grow(void *p, size_t n, size_t size) {
    void *q = n > SIZE_MAX / size ? nullptr : realloc(p, n * size);
    if (!q)
        die("out of memory");
    return q;
}

static void buf_put(buf *b, const char *s, size_t n) {
    if (n >= b->cap - b->len) {
        b->cap = (b->cap + n) * 2 + 64;
        b->data = grow(b->data, b->cap, 1);
    }
    if (n)
        memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

static void buf_puts(buf *b, const char *s) {
    buf_put(b, s, strlen(s));
}

static void buf_free(buf *b) {
    free(b->data);
    *b = (buf){};
}

/** @brief Copy of the `n` bytes at `s`, as a string. */
static char *copy(const char *s, size_t n) {
    char *p = grow(nullptr, n + 1, 1);
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

/** @brief strdup(), or exit. */
static char *copy_all(const char *s) {
    char *p = strdup(s);
    if (!p)
        die("out of memory");
    return p;
}

static bool list_has(const list *l, const char *s) {
    for (size_t i = 0; i < l->n; i++)
        if (strcmp(l->v[i], s) == 0)
            return true;
    return false;
}

/** @brief Append a copy of the `n` bytes at `s`. */
static void list_add(list *l, const char *s, size_t n) {
    if (l->n == l->cap) {
        l->cap = l->cap * 2 + 8;
        l->v = grow(l->v, l->cap, sizeof *l->v);
    }
    l->v[l->n++] = copy(s, n);
}

static void skip_blanks(const char **s) {
    while (**s == ' ' || **s == '\t')
        (*s)++;
}

/** @brief Append the blank-separated words of `s`. */
static void list_add_words(list *l, const char *s) {
    for (;;) {
        skip_blanks(&s);
        size_t n = strcspn(s, BLANKS);
        if (!n)
            return;
        list_add(l, s, n);
        s += n;
    }
}

/** @brief Append what `from` has and `l` does not. */
static void list_merge(list *l, const list *from) {
    for (size_t i = 0; i < from->n; i++)
        if (!list_has(l, from->v[i]))
            list_add(l, from->v[i], strlen(from->v[i]));
}

static void list_free(list *l) {
    for (size_t i = 0; i < l->n; i++)
        free(l->v[i]);
    free(l->v);
    *l = (list){};
}

/** @brief If `*s` starts with `word`, step over it. */
static bool skip(const char **s, const char *word) {
    const char *p = *s;
    while (*word && *p == *word) {
        p++;
        word++;
    }
    if (*word)
        return false;
    *s = p;
    return true;
}

/** @brief Length of the macro name `s` starts with, or 0. */
static size_t name_len(const char *s) {
    return strspn(s, DIGITS) ? 0 : strspn(s, NAME_CHARS);
}

/** @brief A file or target name that can be written as it is? */
static bool plain_name(const char *s) {
    size_t n = strspn(s, PLAIN_CHARS);
    return n && n == strlen(s);
}

/* ---- the Makefile ------------------------------------------------------ */

/** @brief `NAME = value` (or `:=`, `?=`, `+=`). */
typedef struct macro {
    char *name;
    char *value;
    bool given;  /**< on the command line, which beats the Makefile */
    bool simple; /**< `:=` / `::=`: already expanded, do not re-expand */
} macro;

/** @brief One target, and after convert() what Ninja is told about it. */
typedef struct target {
    char *name;
    char *stem; /**< stem for `$*` from pattern or suffix inference */
    list prereq;
    list order_only; /**< prerequisites after `|` */
    list recipe;     /**< its lines, not expanded */
    list goals;      /**< what the recipe starts $(MAKE) for */
    buf script;      /**< the rest of the recipe, as one command line */
    size_t alias;    /**< when is_alias: the target that stands for this one */
    bool is_alias;   /**< see hand_over() */
} target;

/** @brief A GNU pattern rule (`%.o: %.c`). */
typedef struct pat_rule {
    char *target;
    list prereq;
    list order_only;
    list recipe;
} pat_rule;

static struct {
    macro *v;
    size_t n;
    size_t cap;
} macros;

static struct {
    target *v;
    size_t n;
    size_t cap;
} targets;

static struct {
    pat_rule *v;
    size_t n;
    size_t cap;
} patterns;

static list phony;
/** @brief Targets of the rule being read, whose recipe lines come next. */
static list current;
/** @brief Pattern rule being read, or SIZE_MAX when reading normal targets. */
static size_t current_pat = SIZE_MAX;
/** @brief Makefiles loaded via include / .include, tracked for regeneration. */
static list included;

typedef struct cond_frame {
    bool parent_active;
    bool branch_taken;
    bool active;
    bool seen_else;
} cond_frame;

static cond_frame cond_stack[COND_MAX];
static int cond_depth;

static bool cond_active(void) {
    return cond_depth == 0 || cond_stack[cond_depth - 1].active;
}

static macro *find_macro(const char *name) {
    for (size_t i = 0; i < macros.n; i++)
        if (strcmp(macros.v[i].name, name) == 0)
            return &macros.v[i];
    return nullptr;
}

static void set_macro(const char *name, const char *value, bool given,
                      bool simple) {
    macro *m = find_macro(name);
    if (!m) {
        if (macros.n == macros.cap) {
            macros.cap = macros.cap * 2 + 32;
            macros.v = grow(macros.v, macros.cap, sizeof *macros.v);
        }
        m = &macros.v[macros.n++];
        *m = (macro){.name = copy_all(name)};
    } else if (m->given && !given) {
        return;
    }
    free(m->value);
    m->value = copy_all(value);
    m->given = given;
    m->simple = simple;
}

/** @brief Index of a target, or targets.n if the Makefile has none. */
static size_t find_target(const char *name) {
    size_t i = 0;
    while (i < targets.n && strcmp(targets.v[i].name, name) != 0)
        i++;
    return i;
}

/** @brief The target of that name, made if it is new. */
static target *get_target(const char *name) {
    size_t i = find_target(name);
    if (i == targets.n) {
        if (targets.n == targets.cap) {
            targets.cap = targets.cap * 2 + 64;
            targets.v = grow(targets.v, targets.cap, sizeof *targets.v);
        }
        targets.v[targets.n++] = (target){.name = copy_all(name)};
    }
    return &targets.v[i];
}

/**
 * @brief Append `s` to `out` with its macros expanded.
 *
 * As in make, a macro nobody set comes from the environment, or is empty.
 *
 * @param t     The target whose recipe this is, for `$@` and `$<`, or
 *              nullptr.
 * @param depth How many macros deep: 0 for text of the Makefile.
 */
static void expand(buf *out, const char *s, const target *t, int depth) {
    if (depth > EXPAND_MAX)
        die("a macro refers to itself");
    for (;;) {
        size_t n = strcspn(s, "$");
        buf_put(out, s, n);
        s += n;
        if (!*s)
            return;
        char close_ch = s[1] == '(' ? ')' : s[1] == '{' ? '}' : '\0';
        n = close_ch ? name_len(s + 2) : 0;
        if (s[1] == '$') {
            buf_puts(out, "$");
            s += 2;
        } else if (s[1] == '@' && t) {
            buf_puts(out, t->name);
            s += 2;
        } else if (s[1] == '<' && t && t->prereq.n) {
            buf_puts(out, t->prereq.v[0]);
            s += 2;
        } else if (s[1] == '^' && t) {
            for (size_t i = 0; i < t->prereq.n; i++) {
                if (i)
                    buf_puts(out, " ");
                buf_puts(out, t->prereq.v[i]);
            }
            s += 2;
        } else if (s[1] == '*' && t) {
            if (t->stem) {
                buf_puts(out, t->stem);
            } else {
                const char *dot = strrchr(t->name, '.');
                const char *sl = strrchr(t->name, '/');
                if (dot && (!sl || dot > sl))
                    buf_put(out, t->name, (size_t)(dot - t->name));
                else
                    buf_puts(out, t->name);
            }
            s += 2;
        } else if (n && s[2 + n] == close_ch) {
            char *name = copy(s + 2, n);
            const macro *m = find_macro(name);
            const char *value = getenv(name);
            if (m) {
                if (m->simple)
                    buf_puts(out, m->value);
                else
                    expand(out, m->value, t, depth + 1);
            } else if (strcmp(name, "MAKE") == 0) {
                buf_puts(out, SUBMAKE);
            } else {
                buf_puts(out, value ? value : "");
            }
            free(name);
            s += n + 3;
        } else {
            die("only $(NAME), ${NAME}, $@, $<, $^, $* and $$ are supported: "
                "%.20s",
                s);
        }
    }
}

/** @brief Check whether `s` is a valid pattern name with a single `%`. */
static bool pattern_name(const char *s) {
    const char *pct = strchr(s, '%');
    if (!pct || strchr(pct + 1, '%'))
        return false;
    for (const char *p = s; *p; p++)
        if (*p != '%' && !strchr(PLAIN_CHARS, *p))
            return false;
    return true;
}

/** @brief `targets: prerequisites [| order-only]`, with the colon at `colon`.
 */
static void rule_line(const char *s, const char *colon) {
    buf left = {};
    buf right = {};
    char *names = copy(s, (size_t)(colon - s));
    expand(&left, names, nullptr, 0);
    expand(&right, colon + 1, nullptr, 0);
    if (strpbrk(right.data, "=:;"))
        die("not a plain rule: %s", s);
    char *bar = strchr(right.data, '|');
    const char *order = "";
    if (bar) {
        if (strchr(bar + 1, '|'))
            die("not a plain rule: %s", s);
        *bar = '\0';
        order = bar + 1;
    }
    list_free(&current);
    current_pat = SIZE_MAX;
    list_add_words(&current, left.data);
    if (current.n == 1 && strchr(current.v[0], '%')) {
        if (!pattern_name(current.v[0]))
            die("pattern target: %s", current.v[0]);
        if (patterns.n == patterns.cap) {
            patterns.cap = patterns.cap * 2 + 8;
            patterns.v = grow(patterns.v, patterns.cap, sizeof *patterns.v);
        }
        current_pat = patterns.n++;
        patterns.v[current_pat] = (pat_rule){.target = copy_all(current.v[0])};
        list_add_words(&patterns.v[current_pat].prereq, right.data);
        list_add_words(&patterns.v[current_pat].order_only, order);
        list_free(&current);
    } else {
        for (size_t i = 0; i < current.n; i++) {
            const char *name = current.v[i];
            if (strcmp(name, ".PHONY") == 0) {
                list_add_words(&phony, right.data);
            } else if (strcmp(name, ".POSIX") == 0 ||
                       strcmp(name, ".SUFFIXES") == 0) {
                continue; /* nothing Ninja needs to know */
            } else if (!plain_name(name) ||
                       (name[0] == '.' && strcmp(name, ".c.o") != 0)) {
                die("target name: %s", name);
            } else {
                target *t = get_target(name);
                list_add_words(&t->prereq, right.data);
                list_add_words(&t->order_only, order);
            }
        }
    }
    free(names);
    buf_free(&left);
    buf_free(&right);
}

/** @brief Append `val` to macro `name`, respecting simple vs recursive mode. */
static void append_macro(const char *name, const char *val) {
    macro *m = find_macro(name);
    if (m && m->given)
        return;
    buf combined = {};
    bool simple = m && m->simple;
    if (m) {
        buf_puts(&combined, m->value);
    } else {
        const char *env = getenv(name);
        if (env)
            buf_puts(&combined, env);
    }
    buf rhs = {};
    const char *add = val;
    if (simple) {
        expand(&rhs, val, nullptr, 0);
        add = rhs.data ? rhs.data : "";
    }
    if (combined.len && *add)
        buf_puts(&combined, " ");
    buf_puts(&combined, add);
    set_macro(name, combined.data ? combined.data : "", false, simple);
    buf_free(&rhs);
    buf_free(&combined);
}

/** @brief Trim trailing blanks from `s` in place. */
static void rtrim(char *s) {
    size_t n = strlen(s);
    while (n && strchr(BLANKS, s[n - 1]))
        s[--n] = '\0';
}

/** @brief Check whether macro `name` is defined and non-empty. */
static bool is_defined(const char *name) {
    const macro *m = find_macro(name);
    if (m) {
        buf exp = {};
        if (m->simple)
            buf_puts(&exp, m->value);
        else
            expand(&exp, m->value, nullptr, 0);
        bool non_empty = exp.len > 0;
        buf_free(&exp);
        return non_empty;
    }
    const char *env = getenv(name);
    return env && *env;
}

/** @brief Evaluate GNU `ifeq` / `ifneq` argument: `(a,b)`, `'a' 'b'`, `"a"
 * "b"`. */
static bool eval_gnu_eq(const char *arg) {
    skip_blanks(&arg);
    buf left = {};
    buf right = {};
    if (*arg == '(') {
        arg++;
        const char *comma = nullptr;
        int parens = 0;
        for (const char *p = arg; *p; p++) {
            if (*p == '(') {
                parens++;
            } else if (*p == ')') {
                if (parens == 0) {
                    if (!comma)
                        die("malformed ifeq/ifneq: %s", arg);
                    char *a = copy(arg, (size_t)(comma - arg));
                    char *b = copy(comma + 1, (size_t)(p - comma - 1));
                    const char *ap = a;
                    const char *bp = b;
                    skip_blanks(&ap);
                    skip_blanks(&bp);
                    rtrim(a);
                    rtrim(b);
                    expand(&left, ap, nullptr, 0);
                    expand(&right, bp, nullptr, 0);
                    free(a);
                    free(b);
                    bool eq = strcmp(left.data ? left.data : "",
                                     right.data ? right.data : "") == 0;
                    buf_free(&left);
                    buf_free(&right);
                    return eq;
                }
                parens--;
            } else if (*p == ',' && parens == 0 && !comma) {
                comma = p;
            }
        }
        die("unterminated ifeq/ifneq: %s", arg);
    }
    if (*arg == '\'' || *arg == '"') {
        char q1 = *arg++;
        const char *end1 = strchr(arg, q1);
        if (!end1)
            die("unterminated quote in ifeq/ifneq");
        char *a = copy(arg, (size_t)(end1 - arg));
        arg = end1 + 1;
        skip_blanks(&arg);
        if (*arg != '\'' && *arg != '"')
            die("expected second quoted string in ifeq/ifneq");
        char q2 = *arg++;
        const char *end2 = strchr(arg, q2);
        if (!end2)
            die("unterminated quote in ifeq/ifneq");
        char *b = copy(arg, (size_t)(end2 - arg));
        expand(&left, a, nullptr, 0);
        expand(&right, b, nullptr, 0);
        free(a);
        free(b);
        bool eq = strcmp(left.data ? left.data : "",
                         right.data ? right.data : "") == 0;
        buf_free(&left);
        buf_free(&right);
        return eq;
    }
    die("malformed ifeq/ifneq: %s", arg);
}

/** @brief Evaluate GNU `ifdef` / `ifndef` argument. */
static bool eval_gnu_def(const char *arg) {
    skip_blanks(&arg);
    buf name = {};
    expand(&name, arg, nullptr, 0);
    if (name.data)
        rtrim(name.data);
    bool def = name.data && is_defined(name.data);
    buf_free(&name);
    return def;
}

/** @brief Unquote a BSD `.if` operand and expand macros in it. */
static void bsd_operand(buf *out, const char *s, size_t n) {
    while (n && strchr(BLANKS, *s)) {
        s++;
        n--;
    }
    while (n && strchr(BLANKS, s[n - 1]))
        n--;
    if (n >= 2 && ((s[0] == '"' && s[n - 1] == '"') ||
                   (s[0] == '\'' && s[n - 1] == '\''))) {
        s++;
        n -= 2;
    }
    char *tmp = copy(s, n);
    expand(out, tmp, nullptr, 0);
    free(tmp);
}

/** @brief Find top-level two-char operator `op` outside quotes/parens. */
static const char *find_top_op(const char *s, const char *op) {
    int parens = 0;
    char quote = '\0';
    for (const char *p = s; *p; p++) {
        if (quote) {
            if (*p == quote)
                quote = '\0';
            continue;
        }
        if (*p == '"' || *p == '\'') {
            quote = *p;
        } else if (*p == '(' || *p == '{') {
            parens++;
        } else if ((*p == ')' || *p == '}') && parens > 0) {
            parens--;
        } else if (parens == 0 && p[0] == op[0] && p[1] == op[1]) {
            return p;
        }
    }
    return nullptr;
}

/** @brief Evaluate a BSD `.if` / `.elif` expression. */
static bool eval_bsd_expr(const char *expr) {
    skip_blanks(&expr);
    size_t len = strlen(expr);
    while (len && strchr(BLANKS, expr[len - 1]))
        len--;
    char *s = copy(expr, len);
    const char *p = find_top_op(s, "||");
    if (p) {
        char *lhs = copy(s, (size_t)(p - s));
        bool res = eval_bsd_expr(lhs) || eval_bsd_expr(p + 2);
        free(lhs);
        free(s);
        return res;
    }
    p = find_top_op(s, "&&");
    if (p) {
        char *lhs = copy(s, (size_t)(p - s));
        bool res = eval_bsd_expr(lhs) && eval_bsd_expr(p + 2);
        free(lhs);
        free(s);
        return res;
    }
    if (s[0] == '!') {
        bool res = !eval_bsd_expr(s + 1);
        free(s);
        return res;
    }
    if (s[0] == '(' && len >= 2 && s[len - 1] == ')') {
        int depth = 0;
        bool wraps = true;
        for (size_t i = 0; i + 1 < len; i++) {
            if (s[i] == '(')
                depth++;
            else if (s[i] == ')' && --depth == 0)
                wraps = false;
        }
        if (wraps) {
            s[len - 1] = '\0';
            bool res = eval_bsd_expr(s + 1);
            free(s);
            return res;
        }
    }
    p = find_top_op(s, "==");
    if (!p)
        p = find_top_op(s, "!=");
    if (p) {
        bool want_eq = p[0] == '=';
        buf left = {};
        buf right = {};
        bsd_operand(&left, s, (size_t)(p - s));
        bsd_operand(&right, p + 2, strlen(p + 2));
        bool eq = strcmp(left.data ? left.data : "",
                         right.data ? right.data : "") == 0;
        buf_free(&left);
        buf_free(&right);
        free(s);
        return want_eq ? eq : !eq;
    }
    const char *q = s;
    if (skip(&q, "defined(") && len > 9 && s[len - 1] == ')') {
        char *name = copy(q, (size_t)(s + len - 1 - q));
        rtrim(name);
        const char *np = name;
        skip_blanks(&np);
        bool def = find_macro(np) != nullptr || getenv(np) != nullptr;
        free(name);
        free(s);
        return def;
    }
    q = s;
    if (skip(&q, "empty(") && len > 7 && s[len - 1] == ')') {
        char *name = copy(q, (size_t)(s + len - 1 - q));
        rtrim(name);
        const char *np = name;
        skip_blanks(&np);
        bool emp = !is_defined(np);
        free(name);
        free(s);
        return emp;
    }
    buf val = {};
    bsd_operand(&val, s, len);
    bool truthy = val.len > 0 && strcmp(val.data, "0") != 0;
    buf_free(&val);
    free(s);
    return truthy;
}

static void cond_push(bool cond) {
    if (cond_depth >= COND_MAX)
        die("conditionals nested too deeply");
    bool parent = cond_active();
    bool take = parent && cond;
    cond_stack[cond_depth++] = (cond_frame){
        .parent_active = parent,
        .branch_taken = take,
        .active = take,
        .seen_else = false,
    };
}

static bool match_keyword(const char **s, const char *kw) {
    const char *p = *s;
    if (!skip(&p, kw))
        return false;
    if (*p && !strchr(BLANKS, *p) && *p != '(' && *p != '\'' && *p != '"')
        return false;
    *s = p;
    return true;
}

/**
 * @brief Handle GNU/BSD conditional directives.
 * @return true if the line was a conditional directive.
 */
static bool try_conditional(const char *s) {
    skip_blanks(&s);
    const char *p = s;
    bool active = cond_active();
    if (match_keyword(&p, "ifeq")) {
        cond_push(active && eval_gnu_eq(p));
        return true;
    }
    p = s;
    if (match_keyword(&p, "ifneq")) {
        cond_push(active && !eval_gnu_eq(p));
        return true;
    }
    p = s;
    if (match_keyword(&p, "ifdef") || match_keyword(&p, ".ifdef")) {
        cond_push(active && eval_gnu_def(p));
        return true;
    }
    p = s;
    if (match_keyword(&p, "ifndef") || match_keyword(&p, ".ifndef")) {
        cond_push(active && !eval_gnu_def(p));
        return true;
    }
    p = s;
    if (match_keyword(&p, ".if")) {
        cond_push(active && eval_bsd_expr(p));
        return true;
    }
    p = s;
    if (match_keyword(&p, ".elif")) {
        if (!cond_depth || cond_stack[cond_depth - 1].seen_else)
            die("unexpected .elif");
        cond_frame *f = &cond_stack[cond_depth - 1];
        if (f->parent_active && !f->branch_taken && eval_bsd_expr(p)) {
            f->active = true;
            f->branch_taken = true;
        } else {
            f->active = false;
        }
        return true;
    }
    p = s;
    if (match_keyword(&p, "else") || match_keyword(&p, ".else")) {
        if (!cond_depth || cond_stack[cond_depth - 1].seen_else)
            die("unexpected else");
        cond_frame *f = &cond_stack[cond_depth - 1];
        skip_blanks(&p);
        if (*p) {
            /* GNU `else ifeq ...` / `else ifdef ...` */
            const char *q = p;
            bool take = false;
            if (match_keyword(&q, "ifeq"))
                take = f->parent_active && !f->branch_taken && eval_gnu_eq(q);
            else if (match_keyword(&q, "ifneq"))
                take = f->parent_active && !f->branch_taken && !eval_gnu_eq(q);
            else if (match_keyword(&q, "ifdef"))
                take = f->parent_active && !f->branch_taken && eval_gnu_def(q);
            else if (match_keyword(&q, "ifndef"))
                take = f->parent_active && !f->branch_taken && !eval_gnu_def(q);
            else
                die("not understood after else: %s", p);
            f->active = take;
            if (take)
                f->branch_taken = true;
            return true;
        }
        f->seen_else = true;
        f->active = f->parent_active && !f->branch_taken;
        if (f->active)
            f->branch_taken = true;
        return true;
    }
    p = s;
    if (match_keyword(&p, "endif") || match_keyword(&p, ".endif")) {
        if (!cond_depth)
            die("unexpected endif");
        cond_depth--;
        return true;
    }
    return false;
}

static void read_makefile_file(const char *path, int depth, bool optional);

/** @brief Handle GNU `include`/`-include`/`sinclude` and BSD `.include`. */
static bool try_include(const char *s, int depth) {
    skip_blanks(&s);
    const char *p = s;
    bool optional = false;
    bool bsd = false;
    if (match_keyword(&p, "include")) {
        optional = false;
    } else if (match_keyword(&p, "-include") || match_keyword(&p, "sinclude")) {
        optional = true;
    } else if (match_keyword(&p, ".include")) {
        optional = false;
        bsd = true;
    } else if (match_keyword(&p, ".-include") ||
               match_keyword(&p, ".sinclude")) {
        optional = true;
        bsd = true;
    } else {
        return false;
    }
    buf exp = {};
    expand(&exp, p, nullptr, 0);
    list files = {};
    list_add_words(&files, exp.data ? exp.data : "");
    for (size_t i = 0; i < files.n; i++) {
        char *f = files.v[i];
        size_t n = strlen(f);
        if (bsd && n >= 2 &&
            ((f[0] == '"' && f[n - 1] == '"') ||
             (f[0] == '<' && f[n - 1] == '>'))) {
            f[n - 1] = '\0';
            f++;
        }
        read_makefile_file(f, depth + 1, optional);
    }
    list_free(&files);
    buf_free(&exp);
    return true;
}

/** @brief A line that is not part of a recipe. */
static void plain_line(char *s, int depth) {
    char *comment = strchr(s, '#');
    if (comment)
        *comment = '\0';
    if (strspn(s, BLANKS) == strlen(s))
        return;
    if (try_conditional(s))
        return;
    if (!cond_active())
        return;
    if (try_include(s, depth))
        return;
    while (*s == ' ')
        s++;
    size_t n = name_len(s);
    if (n) {
        const char *op = s + n + strspn(s + n, BLANKS);
        if (op[0] == '=' || (op[0] == ':' && op[1] == '=') ||
            (op[0] == ':' && op[1] == ':' && op[2] == '=') ||
            (op[0] == '?' && op[1] == '=') || (op[0] == '+' && op[1] == '=')) {
            char kind = op[0];
            const char *val = op + (kind == '=' ? 1 : (op[1] == ':' ? 3 : 2));
            skip_blanks(&val);
            s[n] = '\0';
            if (kind == '=') {
                set_macro(s, val, false, false);
            } else if (kind == ':') {
                buf exp = {};
                expand(&exp, val, nullptr, 0);
                set_macro(s, exp.data ? exp.data : "", false, true);
                buf_free(&exp);
            } else if (kind == '?') {
                if (!find_macro(s) && !getenv(s))
                    set_macro(s, val, false, false);
            } else {
                append_macro(s, val);
            }
            return;
        }
    }
    const char *p = strpbrk(s, ":=");
    if (p && *p == ':' && p[1] != '=' && !strspn(s, BLANKS)) {
        rule_line(s, p);
        return;
    }
    die("not understood: %s", s);
}

/** @brief Read a Makefile as one string. Returns false if optional and missing.
 */
static bool read_input(const char *path, buf *text, bool optional) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        if (optional && errno == ENOENT)
            return false;
        if (strcmp(path, INPUT) == 0)
            die("%s: %s (run it in the source directory)", path,
                strerror(errno));
        die("%s: %s", path, strerror(errno));
    }
    char block[8192];
    ssize_t n;
    while ((n = read(fd, block, sizeof block)) != 0) {
        if (n > 0)
            buf_put(text, block, (size_t)n);
        else if (errno != EINTR)
            die("%s: %s", path, strerror(errno));
    }
    (void)close(fd);
    buf_puts(text, "");
    if (strlen(text->data) != text->len)
        die("%s: not a text file", path);
    return true;
}

/**
 * @brief Read a Makefile (or included file) into macros, targets and phony.
 *
 * A backslash at the end of a line joins the next.  In a recipe make leaves
 * the pair to the shell, which drops it; make itself drops the tab.
 */
static void read_makefile_file(const char *path, int depth, bool optional) {
    if (depth > INCLUDE_MAX)
        die("includes nested too deeply: %s", path);
    buf text = {};
    if (!read_input(path, &text, optional))
        return;
    if (depth > 0 && !list_has(&included, path))
        list_add(&included, path, strlen(path));
    const char *prev_file = cur_file;
    int prev_line = lineno;
    int start_cond = cond_depth;
    cur_file = path;
    lineno = 0;
    buf whole = {};
    bool recipe = false;
    bool joining = false;
    const char *next = text.data;
    while (*next) {
        const char *s = next;
        const char *end = s + strcspn(s, "\n");
        next = *end ? end + 1 : end;
        lineno++;
        if (!joining) {
            whole.len = 0;
            recipe = skip(&s, "\t");
        } else if (recipe) {
            (void)skip(&s, "\t");
        } else {
            skip_blanks(&s);
        }
        joining = end > s && end[-1] == '\\';
        buf_put(&whole, s, (size_t)(end - s) - (joining ? 1 : 0));
        if (joining && *next)
            continue;
        if (!recipe) {
            plain_line(whole.data, depth);
            continue;
        }
        if (!cond_active())
            continue;
        if (current_pat != SIZE_MAX) {
            list_add(&patterns.v[current_pat].recipe, whole.data, whole.len);
        } else {
            for (size_t i = 0; i < current.n; i++)
                list_add(&get_target(current.v[i])->recipe, whole.data,
                         whole.len);
        }
    }
    if (cond_depth != start_cond)
        die("unterminated conditional");
    buf_free(&text);
    buf_free(&whole);
    cur_file = prev_file;
    lineno = prev_line;
}

static void read_makefile(void) {
    read_makefile_file(INPUT, 0, false);
}

/* ---- from make's rules to Ninja's -------------------------------------- */

/**
 * @brief Match `name` against pattern `pat` (containing one `%`).
 * @return Heap-allocated stem on match, or nullptr.
 */
static char *pat_match(const char *pat, const char *name) {
    const char *pct = strchr(pat, '%');
    if (!pct)
        return nullptr;
    size_t pre = (size_t)(pct - pat);
    const char *suf = pct + 1;
    size_t suf_len = strlen(suf);
    size_t name_len_v = strlen(name);
    if (name_len_v <= pre + suf_len)
        return nullptr;
    if (strncmp(name, pat, pre) != 0)
        return nullptr;
    if (strcmp(name + name_len_v - suf_len, suf) != 0)
        return nullptr;
    return copy(name + pre, name_len_v - pre - suf_len);
}

/** @brief Replace `%` in `pat` with `stem` (or copy `pat` if no `%`). */
static char *pat_subst(const char *pat, const char *stem) {
    const char *pct = strchr(pat, '%');
    if (!pct)
        return copy_all(pat);
    buf b = {};
    buf_put(&b, pat, (size_t)(pct - pat));
    buf_puts(&b, stem);
    buf_puts(&b, pct + 1);
    return b.data;
}

/** @brief True if every prerequisite of `pr` with `stem` exists or is a target.
 */
static bool pat_prereqs_exist(const pat_rule *pr, const char *stem) {
    if (!pr->prereq.n)
        return true;
    for (size_t i = 0; i < pr->prereq.n; i++) {
        char *p = pat_subst(pr->prereq.v[i], stem);
        bool ok = find_target(p) != targets.n || access(p, F_OK) == 0;
        free(p);
        if (!ok)
            return false;
    }
    return true;
}

/**
 * @brief Find the best matching pattern rule for `name`.
 * @param require_exist If true, only match when substituted prereqs exist.
 * @param stem_out Receives heap-allocated stem on match.
 * @return Index into `patterns`, or `patterns.n` if none matched.
 */
static size_t find_pattern(const char *name, bool require_exist,
                           char **stem_out) {
    if (stem_out)
        *stem_out = nullptr;
    size_t fallback = patterns.n;
    char *fallback_stem = nullptr;
    for (size_t i = 0; i < patterns.n; i++) {
        char *stem = pat_match(patterns.v[i].target, name);
        if (!stem)
            continue;
        if (pat_prereqs_exist(&patterns.v[i], stem)) {
            free(fallback_stem);
            if (stem_out)
                *stem_out = stem;
            else
                free(stem);
            return i;
        }
        if (!require_exist && fallback == patterns.n) {
            fallback = i;
            fallback_stem = stem;
        } else {
            free(stem);
        }
    }
    if (fallback != patterns.n) {
        if (stem_out)
            *stem_out = fallback_stem;
        else
            free(fallback_stem);
        return fallback;
    }
    free(fallback_stem);
    return patterns.n;
}

/**
 * @brief Materialize implicit targets referenced as prerequisites that match a
 *        pattern rule or `.c.o` suffix rule.
 */
static void materialize_implicit(void) {
    size_t c_o = find_target(".c.o");
    for (size_t i = 0; i < targets.n; i++) {
        if (targets.v[i].name[0] == '.')
            continue;
        for (size_t j = 0; j < targets.v[i].prereq.n; j++) {
            const char *p = targets.v[i].prereq.v[j];
            if (find_target(p) != targets.n)
                continue;
            if (find_pattern(p, true, nullptr) != patterns.n) {
                (void)get_target(p);
                continue;
            }
            size_t n = strlen(p);
            if (c_o != targets.n && n >= 3 && strcmp(p + n - 2, ".o") == 0) {
                char *src = copy(p, n);
                src[n - 1] = 'c';
                bool ok =
                    find_target(src) != targets.n || access(src, F_OK) == 0;
                free(src);
                if (ok)
                    (void)get_target(p);
            }
        }
    }
}

/**
 * @brief Give a target without a recipe a matching pattern rule's or `.c.o`
 *        rule's recipe and inferred prerequisites.
 */
static void infer(target *t) {
    if (t->recipe.n || list_has(&phony, t->name))
        return;
    char *stem = nullptr;
    size_t pi = find_pattern(t->name, false, &stem);
    if (pi != patterns.n && stem) {
        const pat_rule *pr = &patterns.v[pi];
        list prereq = {};
        for (size_t i = 0; i < pr->prereq.n; i++) {
            char *p = pat_subst(pr->prereq.v[i], stem);
            list_add(&prereq, p, strlen(p));
            free(p);
        }
        list_merge(&prereq, &t->prereq);
        list_free(&t->prereq);
        t->prereq = prereq;
        for (size_t i = 0; i < pr->order_only.n; i++) {
            char *p = pat_subst(pr->order_only.v[i], stem);
            if (!list_has(&t->order_only, p))
                list_add(&t->order_only, p, strlen(p));
            free(p);
        }
        list_merge(&t->recipe, &pr->recipe);
        free(t->stem);
        t->stem = stem;
        return;
    }
    free(stem);
    size_t n = strlen(t->name);
    if (n < 3 || strcmp(t->name + n - 2, ".o") != 0)
        return;
    size_t rule = find_target(".c.o");
    if (rule == targets.n)
        return;
    char *source = copy(t->name, n);
    source[n - 1] = 'c';
    list prereq = {};
    list_add(&prereq, source, n);
    list_merge(&prereq, &t->prereq);
    list_free(&t->prereq);
    t->prereq = prereq;
    list_merge(&t->recipe, &targets.v[rule].recipe);
    free(t->stem);
    t->stem = copy(t->name, n - 2);
    free(source);
}

/**
 * @brief Cut `s` down to the branch for this system, if it is
 *        `if uname -s | grep OS/390; then $(MAKE) A; else $(MAKE) B; fi`.
 *
 * Other recipes keep their test, and the shell answers it.
 */
static void choose_branch(char *s) {
    const char *p = s;
    if (!strstr(s, SUBMAKE) || !skip(&p, "if uname -s | grep "))
        return;
    (void)skip(&p, "-q ");
    bool known = skip(&p, "OS/390");
    (void)skip(&p, " >/dev/null");
    known = known && skip(&p, "; then ");
    const char *other = known ? strstr(p, "; else ") : nullptr;
    const char *end = other ? strstr(other, "; fi") : nullptr;
    if (!end || end[4 + strspn(end + 4, BLANKS)] || strstr(p, "if ") ||
        strstr(other + 1, "; else "))
        die("cannot choose a branch of: %s", s);
    if (ON_ZOS)
        end = other;
    else
        p = other + strlen("; else ");
    skip_blanks(&p);
    size_t n = (size_t)(end - p);
    memmove(s, p, n);
    s[n] = '\0';
}

/**
 * @brief Take a leading `$(MAKE) A B &&` off a recipe line.
 * @param goals Receives A and B.
 * @return What is left of the line.
 */
static const char *take_goals(const char *s, list *goals) {
    const char *p = s;
    if (!skip(&p, SUBMAKE))
        return s;
    skip_blanks(&p);
    if (!*p || *p == '-')
        return s;
    const char *end = strstr(p, " && ");
    char *names = copy(p, end ? (size_t)(end - p) : strlen(p));
    list_add_words(goals, names);
    free(names);
    for (size_t i = 0; i < goals->n; i++)
        if (!plain_name(goals->v[i]))
            die("cannot tell what this builds: %s", s);
    if (!end)
        return "";
    end += strlen(" && ");
    skip_blanks(&end);
    return end;
}

/** @brief Append a recipe line, with `make` for each $(MAKE) still in it. */
static void put_line(buf *out, const char *s) {
    const char *p;
    while ((p = strstr(s, SUBMAKE)) != nullptr) {
        buf_put(out, s, (size_t)(p - s));
        buf_puts(out, "make");
        s = p + strlen(SUBMAKE);
    }
    size_t n = strlen(s);
    while (n && strchr(BLANKS, s[n - 1]))
        n--;
    buf_put(out, s, n);
}

/**
 * @brief Turn the recipe of `t` into goals and a script.
 *
 * make gives each line a shell of its own, started with -e.  A single
 * simple command needs neither.
 */
static void convert(target *t) {
    buf line = {};
    buf last = {};
    size_t n = 0;
    bool simple = false;
    for (size_t i = 0; i < t->recipe.n; i++) {
        const char *s = t->recipe.v[i];
        size_t marks = strspn(s, "-@+ \t");
        bool may_fail = memchr(s, '-', marks) != nullptr;
        line.len = 0;
        expand(&line, s + marks, t, 0);
        choose_branch(line.data);
        s = i ? line.data : take_goals(line.data, &t->goals);
        if (!*s || *s == '#')
            continue;
        simple = !strpbrk(s, ";&|(){}!") || strcmp(s, SUBMAKE) == 0;
        last.len = 0;
        buf_puts(&last, simple ? "" : "( ");
        put_line(&last, s);
        buf_puts(&last, simple ? "" : " )");
        buf_puts(&last, may_fail ? " || :" : "");
        buf_puts(&t->script, "; ");
        buf_puts(&t->script, last.data);
        n++;
    }
    if (n == 1 && simple) {
        t->script.len = 0;
        buf_puts(&t->script, last.data);
    } else if (n) {
        buf all = {};
        buf_puts(&all, "set -e");
        buf_puts(&all, t->script.data);
        buf_free(&t->script);
        t->script = all;
    }
    buf_free(&line);
    buf_free(&last);
}

/**
 * @brief Let a file whose recipe only starts $(MAKE) for one other target
 *        have the recipe of that one, whose own name then stands for the
 *        file.
 */
static void hand_over(size_t i) {
    target *t = &targets.v[i];
    if (t->script.len || t->goals.n != 1 || list_has(&phony, t->name))
        return;
    size_t by = find_target(t->goals.v[0]);
    if (by == targets.n || by == i)
        return;
    target *u = &targets.v[by];
    list_free(&t->prereq);
    list_merge(&t->prereq, &u->prereq);
    list_free(&t->order_only);
    list_merge(&t->order_only, &u->order_only);
    list_free(&t->goals);
    list_merge(&t->goals, &u->goals);
    if (u->script.len)
        buf_puts(&t->script, u->script.data);
    u->is_alias = true;
    u->alias = i;
}

/* ---- build.ninja ------------------------------------------------------- */

/** @brief Write `s` as Ninja text: a `$` is written twice. */
static void put_escaped(FILE *f, const char *s) {
    for (; *s; s++) {
        if (*s == '$')
            (void)fputc('$', f);
        (void)fputc(*s, f);
    }
}

/** @brief Write `s` as a shell-quoted argument, escaped for Ninja. */
static void put_arg(FILE *f, const char *s) {
    if (plain_name(s)) {
        put_escaped(f, s);
        return;
    }
    (void)fputc('\'', f);
    for (; *s; s++) {
        char c[] = {*s, '\0'};
        put_escaped(f, *s == '\'' ? "'\\''" : c);
    }
    (void)fputc('\'', f);
}

/** @brief Write the command that makes build.ninja again, as this run did. */
static void put_self(FILE *f, int argc, char *const *argv) {
    const char *prog = argc > 0 && argv[0][0] ? argv[0] : "mk2ninja";
    put_arg(f, prog);
    for (int i = 1; i < argc; i++) {
        (void)fputc(' ', f);
        put_arg(f, argv[i]);
    }
}

static void put_target(FILE *f, const target *t) {
    if (t->is_alias) {
        (void)fprintf(f, "\nbuild %s: phony %s\n", t->name,
                      targets.v[t->alias].name);
        return;
    }
    /* A task's output is not named after it: a directory of the same name
     * (such as docs/ or tests/) may exist and would count as built. */
    bool task = t->script.len && list_has(&phony, t->name);
    (void)fprintf(f, "\nbuild %s%s: %s", task ? "build/tasks/" : "", t->name,
                  task            ? "task"
                  : t->script.len ? "file"
                                  : "phony");
    list needs = {};
    list_merge(&needs, &t->prereq);
    list_merge(&needs, &t->goals);
    for (size_t i = 0; i < needs.n; i++)
        (void)fprintf(f, " %s", needs.v[i]);
    list_free(&needs);
    if (t->order_only.n) {
        (void)fputs(" ||", f);
        for (size_t i = 0; i < t->order_only.n; i++)
            (void)fprintf(f, " %s", t->order_only.v[i]);
    }
    (void)fputc('\n', f);
    if (!t->script.len)
        return;
    (void)fputs("  cmd = ", f);
    put_escaped(f, t->script.data);
    (void)fputc('\n', f);
    if (task)
        (void)fprintf(f, "  name = %s\nbuild %s: phony build/tasks/%s\n",
                      t->name, t->name, t->name);
}

/** @brief Write build.ninja, whole or not at all. */
static void write_ninja(int argc, char *const *argv) {
    int fd = open(OUTPUT_NEW, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        die("%s: %s", OUTPUT_NEW, strerror(errno));
#ifdef __MVS__
#if (__CHARSET_LIB == 1)
    struct file_tag tag = {.ft_ccsid = 819, .ft_txtflag = 1};
    if (fcntl(fd, F_SETTAG, &tag) < 0)
        die("%s: cannot tag it: %s", OUTPUT_NEW, strerror(errno));
#endif
#endif
    FILE *f = fdopen(fd, "w");
    if (!f)
        die("%s: %s", OUTPUT_NEW, strerror(errno));
    const char *prog = argc > 0 && argv[0][0] ? argv[0] : "mk2ninja";
    bool track_self = strchr(prog, '/') != nullptr && plain_name(prog) &&
                      access(prog, F_OK) == 0;
    (void)fputs("# Generated from the Makefile by mk2ninja; do not edit.\n"
                "ninja_required_version = 1.5\n"
                "\n"
                "rule file\n"
                "  command = $cmd\n"
                "  description = $out\n"
                "\n"
                "rule task\n"
                "  command = $cmd\n"
                "  description = $name\n"
                "  pool = console\n"
                "\n"
                "rule convert\n"
                "  command = ",
                f);
    put_self(f, argc, argv);
    (void)fprintf(f,
                  "\n"
                  "  description = $out\n"
                  "  generator = 1\n"
                  "\n"
                  "build %s: convert %s",
                  OUTPUT, INPUT);
    for (size_t i = 0; i < included.n; i++)
        if (plain_name(included.v[i]))
            (void)fprintf(f, " %s", included.v[i]);
    if (track_self)
        (void)fprintf(f, " %s", prog);
    (void)fputc('\n', f);
    const char *first = nullptr;
    for (size_t i = 0; i < targets.n; i++) {
        if (targets.v[i].name[0] == '.')
            continue;
        if (!first)
            first = targets.v[i].name;
        put_target(f, &targets.v[i]);
    }
    if (first)
        (void)fprintf(f, "\ndefault %s\n", first);
    bool bad = ferror(f) != 0;
    if (fclose(f) != 0 || bad || rename(OUTPUT_NEW, OUTPUT) != 0) {
        int errnum = errno;
        (void)unlink(OUTPUT_NEW);
        die("%s: %s", OUTPUT, strerror(errnum));
    }
}

/** @brief Set a macro from `NAME=value`.  Returns false if it is not that. */
static bool set_from_argument(const char *arg) {
    char *name = copy_all(arg);
    char *value = strchr(name, '=');
    bool ok = value && value != name && name + name_len(name) == value &&
              !strchr(value, '\n');
    if (ok) {
        *value++ = '\0';
        set_macro(name, value, true, false);
    }
    free(name);
    return ok;
}

int main(int argc, char **argv) {
    for (int i = 1; i < argc; i++) {
        if (!set_from_argument(argv[i])) {
            (void)fputs("usage: mk2ninja [NAME=value ...]\n", stderr);
            return 2;
        }
    }
    read_makefile();
    materialize_implicit();
    for (size_t i = 0; i < targets.n; i++) {
        if (targets.v[i].name[0] == '.')
            continue;
        infer(&targets.v[i]);
        convert(&targets.v[i]);
    }
    for (size_t i = 0; i < targets.n; i++)
        hand_over(i);
    write_ninja(argc, argv);

    for (size_t i = 0; i < targets.n; i++) {
        target *t = &targets.v[i];
        free(t->name);
        free(t->stem);
        list_free(&t->prereq);
        list_free(&t->order_only);
        list_free(&t->recipe);
        list_free(&t->goals);
        buf_free(&t->script);
    }
    free(targets.v);
    for (size_t i = 0; i < patterns.n; i++) {
        free(patterns.v[i].target);
        list_free(&patterns.v[i].prereq);
        list_free(&patterns.v[i].order_only);
        list_free(&patterns.v[i].recipe);
    }
    free(patterns.v);
    for (size_t i = 0; i < macros.n; i++) {
        free(macros.v[i].name);
        free(macros.v[i].value);
    }
    free(macros.v);
    list_free(&phony);
    list_free(&current);
    list_free(&included);
    return 0;
}
