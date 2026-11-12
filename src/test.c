/*
 * test.c: the test and [ builtins.
 */
#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "exec.h"

struct tst {
    char **argv;
    int pos;
    int argc;
    bool error;
};

static bool parse_or(struct tst *t);

static int remaining(const struct tst *t) {
    return t->argc - t->pos;
}

static bool is_binary_op(const char *s) {
    static const char *const ops[] = {"=",   "==",  "!=",  "<",   ">",
                                      "-eq", "-ne", "-lt", "-le", "-gt",
                                      "-ge", "-nt", "-ot", "-ef"};
    for (size_t i = 0; i < ARRAY_LEN(ops); i++) {
        if (!strcmp(s, ops[i]))
            return true;
    }
    return false;
}

static bool is_unary_op(const char *s) {
    return s[0] == '-' && s[1] && !s[2] &&
           strchr("bcdefghkLnprsStuwxzOG", s[1]);
}

static intmax_t to_int(struct tst *t, const char *s) {
    char *end;
    errno = 0;
    intmax_t v = strtoimax(s, &end, 10);
    while (*end == ' ' || *end == '\t')
        end++;
    if (end == s || *end || errno) {
        sh_warn("test: %s: integer expected", s);
        t->error = true;
    }
    return v;
}

static bool eval_unary(char op, const char *arg) {
    struct stat st;
    switch (op) {
    case 'n':
        return *arg != '\0';
    case 'z':
        return *arg == '\0';
    case 't': {
        long fd;
        return parse_long(arg, &fd) && isatty((int)fd);
    }
    case 'r':
        return access(arg, R_OK) == 0;
    case 'w':
        return access(arg, W_OK) == 0;
    case 'x':
        return access(arg, X_OK) == 0;
    case 'L':
    case 'h':
        return lstat(arg, &st) == 0 && S_ISLNK(st.st_mode);
    default:
        break;
    }
    if (stat(arg, &st) != 0)
        return false;
    switch (op) {
    case 'e':
        return true;
    case 'f':
        return S_ISREG(st.st_mode);
    case 'd':
        return S_ISDIR(st.st_mode);
    case 'b':
        return S_ISBLK(st.st_mode);
    case 'c':
        return S_ISCHR(st.st_mode);
    case 'p':
        return S_ISFIFO(st.st_mode);
    case 'S':
        return S_ISSOCK(st.st_mode);
    case 's':
        return st.st_size > 0;
    case 'g':
        return (st.st_mode & S_ISGID) != 0;
    case 'u':
        return (st.st_mode & S_ISUID) != 0;
    case 'k':
        return (st.st_mode & S_ISVTX) != 0;
    case 'O':
        return st.st_uid == geteuid();
    case 'G':
        return st.st_gid == getegid();
    default:
        return false;
    }
}

static bool eval_binary(struct tst *t, const char *a, const char *op,
                        const char *b) {
    if (op[0] != '-') {
        int c = strcmp(a, b);
        if (op[0] == '=')
            return c == 0;
        if (op[0] == '!')
            return c != 0;
        return op[0] == '<' ? c < 0 : c > 0;
    }
    if (!strcmp(op, "-nt") || !strcmp(op, "-ot") || !strcmp(op, "-ef")) {
        struct stat sa;
        struct stat sb;
        bool ha = stat(a, &sa) == 0;
        bool hb = stat(b, &sb) == 0;
        if (op[1] == 'e')
            return ha && hb && sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
        if (op[1] == 'n')
            return ha && (!hb || sa.st_mtime > sb.st_mtime);
        return hb && (!ha || sa.st_mtime < sb.st_mtime);
    }
    intmax_t x = to_int(t, a);
    intmax_t y = to_int(t, b);
    if (!strcmp(op, "-eq"))
        return x == y;
    if (!strcmp(op, "-ne"))
        return x != y;
    if (!strcmp(op, "-lt"))
        return x < y;
    if (!strcmp(op, "-le"))
        return x <= y;
    if (!strcmp(op, "-gt"))
        return x > y;
    return x >= y;
}

/* Is the argument after the current one a binary operator with operands? */
static bool binary_next(const struct tst *t) {
    return remaining(t) >= 3 && is_binary_op(t->argv[t->pos + 1]);
}

static bool parse_primary(struct tst *t) {
    if (remaining(t) == 0) {
        sh_warn("test: argument expected");
        t->error = true;
        return false;
    }
    const char *a = t->argv[t->pos];
    if (binary_next(t)) {
        const char *op = t->argv[t->pos + 1];
        const char *b = t->argv[t->pos + 2];
        t->pos += 3;
        return eval_binary(t, a, op, b);
    }
    if (!strcmp(a, "(") && remaining(t) >= 3) {
        t->pos++;
        bool v = parse_or(t);
        if (remaining(t) == 0 || strcmp(t->argv[t->pos], ")")) {
            sh_warn("test: missing )");
            t->error = true;
            return false;
        }
        t->pos++;
        return v;
    }
    if (is_unary_op(a) && remaining(t) >= 2) {
        t->pos += 2;
        return eval_unary(a[1], t->argv[t->pos - 1]);
    }
    t->pos++;
    return *a != '\0';
}

static bool parse_not(struct tst *t) {
    if (remaining(t) >= 2 && !strcmp(t->argv[t->pos], "!") && !binary_next(t)) {
        t->pos++;
        return !parse_not(t);
    }
    return parse_primary(t);
}

static bool parse_and(struct tst *t) {
    bool v = parse_not(t);
    while (remaining(t) > 0 && !strcmp(t->argv[t->pos], "-a")) {
        t->pos++;
        bool rhs = parse_not(t);
        v = v && rhs;
    }
    return v;
}

static bool parse_or(struct tst *t) {
    bool v = parse_and(t);
    while (remaining(t) > 0 && !strcmp(t->argv[t->pos], "-o")) {
        t->pos++;
        bool rhs = parse_and(t);
        v = v || rhs;
    }
    return v;
}

int builtin_test(int argc, char **argv) {
    if (!strcmp(argv[0], "[")) {
        if (argc < 2 || strcmp(argv[argc - 1], "]")) {
            sh_warn("[: missing ]");
            return 2;
        }
        argc--;
    }
    if (argc == 1)
        return 1;
    struct tst t = {.argv = argv, .pos = 1, .argc = argc};
    bool v = parse_or(&t);
    if (!t.error && remaining(&t) > 0) {
        sh_warn("test: %s: unexpected operator", t.argv[t.pos]);
        t.error = true;
    }
    if (t.error)
        return 2;
    return v ? 0 : 1;
}
