/**
 * @file mk2ninja.c
 * @brief Convert the Makefile into build.ninja, for people who have Ninja.
 *
 *     make ninja                          the usual way
 *     build/mk2ninja [NAME=value ...]   the same, with macros set
 *     ninja                               what `make` builds
 *     ninja check                         any target the Makefile has
 *
 * The Makefile stays the only place a build is described: build.ninja is
 * generated, not committed, and Ninja converts again by itself when the
 * Makefile or this program changes.
 *
 * A NAME=value sets a macro as on make's command line (CC=clang-21,
 * FUZZTIME=10).  It is fixed in build.ninja: to change it, convert again.
 *
 * What a target becomes:
 *   - A file is one build statement: its prerequisites and its recipe, with
 *     the macros expanded.  Ninja also rebuilds when the command changes.
 *   - A .PHONY target with a recipe is a task.  It runs every time it is
 *     asked for, one at a time, on the terminal.
 *   - A recipe that asks `uname` which of two $(MAKE) targets to build gets
 *     the one for this system, as a prerequisite, so Ninja never starts
 *     another build of the same tree: `zash` is made by the recipe of
 *     zash-posix, or on z/OS by that of zos.
 *
 * It reads the make that STANDARDS.md 7.1 allows and stops with an error at
 * anything else, rather than guess.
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
/** @brief This program, as the Makefile builds it. */
static const char SELF[] = "build/mk2ninja";
/** @brief expand() leaves this one macro alone, for take_goals() to find. */
static const char SUBMAKE[] = "$(MAKE)";

/** @brief What a macro name is made of, and what needs no quoting for Ninja
 *         or the shell. */
#define DIGITS "0123456789"
#define NAME_CHARS                                                             \
    "ABCDEFGHIJKLMNOPQRSTUVWXYZ_abcdefghijklmnopqrstuvwxyz" DIGITS
#define PLAIN_CHARS NAME_CHARS "./+-"
static const char BLANKS[] = " \t";

/** @brief Deepest nesting of macros in macros: more is one naming itself. */
static constexpr int EXPAND_MAX = 32;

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

/** @brief Line of the Makefile being read, or 0. */
static int lineno;

/**
 * @brief Report an error, with the line when one is being read, and exit.
 */
[[noreturn]] static void die(const char *fmt, ...) {
    va_list ap;
    if (lineno)
        (void)fprintf(stderr, "mk2ninja: %s:%d: ", INPUT, lineno);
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

/** @brief `NAME = value`, the value not expanded. */
typedef struct macro {
    char *name;
    char *value;
    bool given; /**< on the command line, which beats the Makefile */
} macro;

/** @brief One target, and after convert() what Ninja is told about it. */
typedef struct target {
    char *name;
    list prereq;
    list recipe;   /**< its lines, not expanded */
    list goals;    /**< what the recipe starts $(MAKE) for */
    buf script;    /**< the rest of the recipe, as one command line */
    size_t alias;  /**< when is_alias: the target that stands for this one */
    bool is_alias; /**< see hand_over() */
} target;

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

static list phony;
/** @brief Targets of the rule being read, whose recipe lines come next. */
static list current;

static macro *find_macro(const char *name) {
    for (size_t i = 0; i < macros.n; i++)
        if (strcmp(macros.v[i].name, name) == 0)
            return &macros.v[i];
    return nullptr;
}

static void set_macro(const char *name, const char *value, bool given) {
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
        n = s[1] == '(' ? name_len(s + 2) : 0;
        if (s[1] == '$') {
            buf_puts(out, "$");
            s += 2;
        } else if (s[1] == '@' && t) {
            buf_puts(out, t->name);
            s += 2;
        } else if (s[1] == '<' && t && t->prereq.n) {
            buf_puts(out, t->prereq.v[0]);
            s += 2;
        } else if (n && s[2 + n] == ')') {
            char *name = copy(s + 2, n);
            const macro *m = find_macro(name);
            const char *value = getenv(name);
            if (m)
                expand(out, m->value, t, depth + 1);
            else if (strncmp(s, SUBMAKE, strlen(SUBMAKE)) == 0)
                buf_puts(out, SUBMAKE);
            else
                buf_puts(out, value ? value : "");
            free(name);
            s += n + 3;
        } else {
            die("only $(NAME), $@, $< and $$ are supported: %.20s", s);
        }
    }
}

/** @brief `targets: prerequisites`, with the colon at `colon`. */
static void rule_line(const char *s, const char *colon) {
    buf left = {};
    buf right = {};
    char *names = copy(s, (size_t)(colon - s));
    expand(&left, names, nullptr, 0);
    expand(&right, colon + 1, nullptr, 0);
    if (strpbrk(right.data, "=:;|"))
        die("not a plain rule: %s", s);
    list_free(&current);
    list_add_words(&current, left.data);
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
            list_add_words(&get_target(name)->prereq, right.data);
        }
    }
    free(names);
    buf_free(&left);
    buf_free(&right);
}

/** @brief A line that is not part of a recipe. */
static void plain_line(char *s) {
    char *comment = strchr(s, '#');
    if (comment)
        *comment = '\0';
    if (strspn(s, BLANKS) == strlen(s))
        return;
    const char *p = strpbrk(s, ":=");
    if (p && *p == ':' && p[1] != '=' && !strspn(s, BLANKS)) {
        rule_line(s, p);
        return;
    }
    size_t n = name_len(s);
    if (!p || *p != '=' || !n || s + n + strspn(s + n, BLANKS) != p)
        die("not understood: %s", s);
    p++;
    skip_blanks(&p);
    s[n] = '\0';
    set_macro(s, p, false);
}

/** @brief Read the whole Makefile as one string. */
static void read_input(buf *text) {
    int fd = open(INPUT, O_RDONLY);
    if (fd < 0)
        die("%s: %s (run it in the source directory)", INPUT, strerror(errno));
    char block[8192];
    ssize_t n;
    while ((n = read(fd, block, sizeof block)) != 0) {
        if (n > 0)
            buf_put(text, block, (size_t)n);
        else if (errno != EINTR)
            die("%s: %s", INPUT, strerror(errno));
    }
    (void)close(fd);
    buf_puts(text, "");
    if (strlen(text->data) != text->len)
        die("%s: not a text file", INPUT);
}

/**
 * @brief Read the Makefile into macros, targets and phony.
 *
 * A backslash at the end of a line joins the next.  In a recipe make leaves
 * the pair to the shell, which drops it; make itself drops the tab.
 */
static void read_makefile(void) {
    buf text = {};
    buf whole = {};
    bool recipe = false;
    bool joining = false;
    read_input(&text);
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
            plain_line(whole.data);
            continue;
        }
        for (size_t i = 0; i < current.n; i++)
            list_add(&get_target(current.v[i])->recipe, whole.data, whole.len);
    }
    buf_free(&text);
    buf_free(&whole);
    lineno = 0;
}

/* ---- from make's rules to Ninja's -------------------------------------- */

/**
 * @brief Give a `.o` without a recipe the `.c.o` rule's, and its source as
 *        the first prerequisite.
 */
static void infer(target *t) {
    size_t n = strlen(t->name);
    if (t->recipe.n || n < 3 || strcmp(t->name + n - 2, ".o") != 0)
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

/** @brief Write the command that makes build.ninja again, as this run did. */
static void put_self(FILE *f, int argc, char *const *argv) {
    (void)fputs(SELF, f);
    for (int i = 1; i < argc; i++) {
        (void)fputs(" '", f);
        for (const char *s = argv[i]; *s; s++) {
            char c[] = {*s, '\0'};
            put_escaped(f, *s == '\'' ? "'\\''" : c);
        }
        (void)fputc('\'', f);
    }
}

static void put_target(FILE *f, const target *t) {
    if (t->is_alias) {
        (void)fprintf(f, "\nbuild %s: phony %s\n", t->name,
                      targets.v[t->alias].name);
        return;
    }
    /* A task's output is not named after it: docs/ and bench/ exist, and
     * would count as built. */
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
    (void)fputs("# Generated from the Makefile by tools/mk2ninja.c;"
                " do not edit.\n"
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
                  "build %s: convert %s %s\n",
                  OUTPUT, INPUT, SELF);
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
        set_macro(name, value, true);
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
        list_free(&t->prereq);
        list_free(&t->recipe);
        list_free(&t->goals);
        buf_free(&t->script);
    }
    free(targets.v);
    for (size_t i = 0; i < macros.n; i++) {
        free(macros.v[i].name);
        free(macros.v[i].value);
    }
    free(macros.v);
    list_free(&phony);
    list_free(&current);
    return 0;
}