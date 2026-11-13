/**
 * @file complete.c
 * @brief Finding what could complete the word under the cursor.
 *
 * Used by the built-in line editor for the Tab key.  The kind of word
 * decides where candidates come from:
 *
 * - a word beginning with `$` completes to a variable name;
 * - the first word of a command, if it has no `/`, completes to an
 *   alias, function, builtin or a program found in `PATH`;
 * - anything else completes to a file name; a directory candidate ends
 *   in `/` so that the next Tab continues inside it.
 *
 * Candidates are whole replacements for the word, without shell quoting;
 * the editor adds backslashes when it inserts one.
 */
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "exec.h"
#include "interact.h"

/** @brief A growing list of candidate strings. */
typedef struct candidates {
    char **list;
    int count;
    int cap;
} candidates;

/**
 * @brief Add a candidate made of two pieces.
 * @param c    The list.
 * @param head First piece (for example a directory prefix).
 * @param tail Second piece.
 */
static void add(candidates *c, const char *head, const char *tail) {
    if (c->count == c->cap) {
        c->cap = c->cap ? c->cap * 2 : 32;
        c->list = xrealloc(c->list, (size_t)c->cap * sizeof *c->list);
    }
    size_t hl = strlen(head);
    size_t tl = strlen(tail);
    char *s = xmalloc(hl + tl + 2);
    memcpy(s, head, hl);
    memcpy(s + hl, tail, tl + 1);
    c->list[c->count++] = s;
}

/** @brief qsort() comparison of two strings. */
static int cmp_str(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/** @brief Does `s` start with the first `n` bytes of `prefix`? */
static bool has_prefix(const char *s, const char *prefix, size_t n) {
    return !strncmp(s, prefix, n);
}

/**
 * @brief Add the entries of one directory that start with a prefix.
 *
 * @param c       The list.
 * @param dir     Directory to read ("" means the current directory).
 * @param shown   The directory as the user typed it, prepended to each
 *                candidate (it may be "~/..." while `dir` is expanded).
 * @param prefix  What the file name must start with.
 * @param execs   true to accept only executable regular files (command
 *                completion from PATH) and to add bare names.
 */
static void add_files(candidates *c, const char *dir, const char *shown,
                      const char *prefix, bool execs) {
    DIR *d = opendir(*dir ? dir : ".");
    if (!d)
        return;
    size_t plen = strlen(prefix);
    const struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        const char *name = e->d_name;
        if (!has_prefix(name, prefix, plen))
            continue;
        if (name[0] == '.' &&
            (plen == 0 || !strcmp(name, ".") || !strcmp(name, "..")))
            continue;
        strbuf path;
        arena_marker mark = arena_mark(&scratch);
        sb_init(&path, &scratch);
        sb_puts(&path, dir);
        if (path.len && path.s[path.len - 1] != '/')
            sb_putc(&path, '/');
        sb_puts(&path, name);
        struct stat st;
        bool ok = stat(sb_cstr(&path), &st) == 0;
        bool is_dir = ok && S_ISDIR(st.st_mode);
        if (execs) {
            if (ok && S_ISREG(st.st_mode) && access(sb_cstr(&path), X_OK) == 0)
                add(c, "", name);
        } else {
            add(c, shown, name);
            if (is_dir) { /* mark a directory with a trailing slash */
                char *s = c->list[c->count - 1];
                size_t n = strlen(s);
                s[n] = '/';
                s[n + 1] = '\0';
            }
        }
        arena_release(&scratch, mark);
    }
    closedir(d);
}

/** @brief Context for the name-collecting callbacks below. */
typedef struct name_ctx {
    candidates *c;
    const char *prefix;
    size_t plen;
    const char *head; /**< Prepended to each name ("$" for variables). */
} name_ctx;

/** @brief Callback: add a name if it starts with the wanted prefix. */
static void add_name(const char *name, void *arg) {
    const name_ctx *x = arg;
    if (has_prefix(name, x->prefix, x->plen))
        add(x->c, x->head, name);
}

/**
 * @brief Collect command names that start with a prefix.
 * @param c      The list.
 * @param prefix What the name must start with.
 */
static void add_commands(candidates *c, const char *prefix) {
    name_ctx x = {c, prefix, strlen(prefix), ""};
    for (size_t i = 0; i < nbuiltins; i++)
        add_name(builtins[i].name, &x);
    func_each(add_name, &x);
    alias_each(add_name, &x);
    const char *path = var_get("PATH");
    for (const char *p = path ? path : "";;) {
        size_t len = strcspn(p, ":");
        arena_marker mark = arena_mark(&scratch);
        add_files(c, len ? arena_strndup(&scratch, p, len) : ".", "", prefix,
                  true);
        arena_release(&scratch, mark);
        if (!p[len])
            break;
        p += len + 1;
    }
}

/**
 * @brief Find the candidates for the word that ends at the cursor.
 *
 * The line is scanned from its start so that quotes and backslashes are
 * understood: the word begins after the last unquoted blank or operator.
 *
 * @param line   The line being edited (need not be NUL-terminated).
 * @param cursor Offset of the cursor.
 * @param out    Receives the sorted candidates, the offset where the
 *               word starts and whether it starts inside quotes.  Free
 *               it with complete_free().
 */
void complete_line(const char *line, size_t cursor, completion *out) {
    arena_marker mark = arena_mark(&scratch);
    strbuf typed; /* the word with its quoting removed */
    sb_init(&typed, &scratch);
    size_t start = 0;
    char quote = 0;
    bool word_quoted = false;
    bool command = true;      /* the typed is in command position */
    bool next_command = true; /* ... and so would a typed starting now be */
    for (size_t i = 0; i < cursor; i++) {
        char ch = line[i];
        if (quote) {
            if (ch == quote)
                quote = 0;
            else
                sb_putc(&typed, ch);
            continue;
        }
        if (ch == '\\' && i + 1 < cursor) {
            sb_putc(&typed, line[++i]);
            continue;
        }
        if (ch == '\'' || ch == '"') {
            quote = ch;
            if (i == start) {
                word_quoted = true;
                start = i + 1;
            }
            continue;
        }
        if (strchr(" \t\n;&|()<>", ch)) {
            if (ch == ';' || ch == '&' || ch == '|' || ch == '(' || ch == '\n')
                next_command = true;
            else if (ch == '<' || ch == '>')
                next_command = false;
            else if (typed.len)
                next_command = false; /* a blank after a typed */
            typed.len = 0;
            start = i + 1;
            word_quoted = false;
            command = next_command;
            continue;
        }
        if (!typed.len && !word_quoted)
            command = next_command;
        sb_putc(&typed, ch);
    }
    if (!quote)
        word_quoted = false; /* the quotes closed: treat as a plain typed */
    const char *w = sb_cstr(&typed);

    candidates c = {0};
    const char *slash = strrchr(w, '/');
    if (w[0] == '$' && !slash) {
        name_ctx x = {&c, w + 1, strlen(w + 1), "$"};
        var_each(add_name, &x);
    } else if (command && !slash && w[0] != '~') {
        if (*w)
            add_commands(&c, w);
    } else {
        /* Split into the directory as word and the name prefix. */
        size_t dlen = slash ? (size_t)(slash - w) + 1 : 0;
        const char *shown = arena_strndup(&scratch, w, dlen);
        const char *dir = shown;
        const char *home = var_get("HOME");
        if (shown[0] == '~' && shown[1] == '/' && home) {
            strbuf sb;
            sb_init(&sb, &scratch);
            sb_puts(&sb, home);
            sb_puts(&sb, shown + 1);
            dir = sb_cstr(&sb);
        }
        add_files(&c, dir, shown, w + dlen, false);
    }
    if (c.count) {
        qsort(c.list, (size_t)c.count, sizeof *c.list, cmp_str);
        int k = 1; /* drop duplicates (a builtin that is also in PATH) */
        for (int i = 1; i < c.count; i++) {
            if (strcmp(c.list[i], c.list[k - 1]))
                c.list[k++] = c.list[i];
            else
                free(c.list[i]);
        }
        c.count = k;
    }
    *out = (completion){c.list, c.count, start, word_quoted};
    arena_release(&scratch, mark);
}

/**
 * @brief Free the result of complete_line().
 * @param c The completion.
 */
void complete_free(completion *c) {
    for (int i = 0; i < c->count; i++)
        free(c->list[i]);
    free(c->list);
    *c = (completion){0};
}
