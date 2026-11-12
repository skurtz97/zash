/*
 * arith.c: $(( )) evaluation.
 *
 * A precedence-climbing evaluator over intmax_t with the C operators POSIX
 * requires, plus ++ and --.  Signed overflow wraps (the arithmetic is done
 * unsigned), so no expression has undefined behaviour.
 */
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "expand.h"
#include "var.h"

struct arith {
    const char *p;
    const char *expr;
    int noeval; /* >0 while skipping the untaken side of ?: && || */
};

static intmax_t parse_assign(struct arith *a);

[[noreturn]] static void arith_error(const struct arith *a, const char *msg) {
    sh_error("arithmetic: %s: \"%s\"", msg, a->expr);
}

/*
 * This is on the hot path of every loop counter, so the scanner avoids
 * the locale-aware <ctype.h> calls and string comparisons: operators are
 * recognised by switching on their first character.
 */
static void skip_space(struct arith *a) {
    while (*a->p == ' ' || *a->p == '\t' || *a->p == '\n')
        a->p++;
}

/* Consume the one-character token `c` if it is next. */
static bool eat(struct arith *a, char c) {
    skip_space(a);
    if (*a->p != c)
        return false;
    a->p++;
    return true;
}

static intmax_t var_value(const struct arith *a, const char *name,
                          size_t nlen) {
    const char *s = var_get_n(name, nlen);
    if (!s || !*s)
        return 0;
    /* The usual case: a short run of decimal digits. */
    if (s[0] != '0' || !s[1]) {
        intmax_t v = 0;
        int n = 0;
        while (is_digit(s[n]) && n < 18)
            v = v * 10 + (s[n++] - '0');
        if (n && !s[n])
            return v;
    }
    char *end;
    errno = 0;
    intmax_t v = strtoimax(s, &end, 0);
    while (isspace((unsigned char)*end))
        end++;
    if (*end || errno)
        arith_error(a, "variable is not a number");
    return v;
}

static void assign(const struct arith *a, const char *name, size_t nlen,
                   intmax_t v) {
    if (a->noeval)
        return;
    char buf[INT_BUFSZ];
    var_set_n(name, nlen, fmt_int(v, buf), 0);
}

static intmax_t wrap_add(intmax_t x, intmax_t y) {
    return (intmax_t)((uintmax_t)x + (uintmax_t)y);
}

static intmax_t wrap_sub(intmax_t x, intmax_t y) {
    return (intmax_t)((uintmax_t)x - (uintmax_t)y);
}

static intmax_t wrap_mul(intmax_t x, intmax_t y) {
    return (intmax_t)((uintmax_t)x * (uintmax_t)y);
}

enum binop : unsigned char {
    OP_MUL,
    OP_DIV,
    OP_MOD,
    OP_ADD,
    OP_SUB,
    OP_SHL,
    OP_SHR,
    OP_LT,
    OP_LE,
    OP_GT,
    OP_GE,
    OP_EQ,
    OP_NE,
    OP_BAND,
    OP_BXOR,
    OP_BOR,
    OP_LAND,
    OP_LOR
};

static intmax_t apply(const struct arith *a, enum binop op, intmax_t x,
                      intmax_t y) {
    switch (op) {
    case OP_MUL:
        return wrap_mul(x, y);
    case OP_DIV:
    case OP_MOD:
        if (y == 0) {
            if (a->noeval)
                return 0;
            arith_error(a, "division by zero");
        }
        if (y == -1) /* INTMAX_MIN / -1 would trap */
            return op == OP_DIV ? wrap_sub(0, x) : 0;
        return op == OP_DIV ? x / y : x % y;
    case OP_ADD:
        return wrap_add(x, y);
    case OP_SUB:
        return wrap_sub(x, y);
    case OP_SHL:
        return (intmax_t)((uintmax_t)x << (y & 63));
    case OP_SHR:
        return x >> (y & 63);
    case OP_LT:
        return x < y;
    case OP_LE:
        return x <= y;
    case OP_GT:
        return x > y;
    case OP_GE:
        return x >= y;
    case OP_EQ:
        return x == y;
    case OP_NE:
        return x != y;
    case OP_BAND:
        return x & y;
    case OP_BXOR:
        return x ^ y;
    case OP_BOR:
        return x | y;
    case OP_LAND:
        return x && y;
    case OP_LOR:
        return x || y;
    }
    unreachable();
}

static intmax_t parse_primary(struct arith *a) {
    skip_space(a);
    const char *p = a->p;
    if (*p == '(') {
        a->p++;
        intmax_t v = parse_assign(a);
        while (eat(a, ','))
            v = parse_assign(a);
        if (!eat(a, ')'))
            arith_error(a, "missing ')'");
        return v;
    }
    if (is_digit(*p)) {
        if (*p != '0') { /* decimal: no need for strtoumax() */
            intmax_t v = 0;
            int n = 0;
            while (is_digit(p[n]) && n < 18)
                v = v * 10 + (p[n++] - '0');
            if (!is_digit(p[n]) && !isalpha((unsigned char)p[n]) &&
                p[n] != '_') {
                a->p = p + n;
                return v;
            }
        }
        char *end;
        errno = 0;
        intmax_t v = (intmax_t)strtoumax(p, &end, 0);
        if (errno || isalnum((unsigned char)*end) || *end == '_')
            arith_error(a, "bad number");
        a->p = end;
        return v;
    }
    size_t nlen = name_len(p);
    if (!nlen)
        arith_error(a, "syntax error");
    a->p += nlen;
    intmax_t v = var_value(a, p, nlen);
    skip_space(a);
    if ((a->p[0] == '+' || a->p[0] == '-') && a->p[1] == a->p[0]) {
        assign(a, p, nlen, a->p[0] == '+' ? wrap_add(v, 1) : wrap_sub(v, 1));
        a->p += 2;
    }
    return v;
}

static intmax_t parse_unary(struct arith *a) {
    skip_space(a);
    const char *p = a->p;
    if ((p[0] == '+' || p[0] == '-') && p[1] == p[0] &&
        name_len(p + 2 + strspn(p + 2, " \t\n"))) {
        a->p += 2;
        skip_space(a);
        size_t nlen = name_len(a->p);
        if (!nlen)
            arith_error(a, "++ or -- needs a variable");
        const char *name = a->p;
        a->p += nlen;
        intmax_t v = var_value(a, name, nlen);
        v = p[0] == '+' ? wrap_add(v, 1) : wrap_sub(v, 1);
        assign(a, name, nlen, v);
        return v;
    }
    switch (*p) {
    case '+':
        a->p++;
        return parse_unary(a);
    case '-':
        a->p++;
        return wrap_sub(0, parse_unary(a));
    case '!':
        a->p++;
        return !parse_unary(a);
    case '~':
        a->p++;
        return ~parse_unary(a);
    default:
        return parse_primary(a);
    }
}

/*
 * Recognise the binary operator at `p`.  Returns its length (0 if there
 * is none) and sets *op and *prec; a higher precedence binds tighter.
 */
static int scan_binop(const char *p, enum binop *op, int *prec) {
    char c1 = p[1];
    switch (p[0]) {
    case '|':
        if (c1 == '|')
            return *op = OP_LOR, *prec = 1, 2;
        return *op = OP_BOR, *prec = 3, 1;
    case '&':
        if (c1 == '&')
            return *op = OP_LAND, *prec = 2, 2;
        return *op = OP_BAND, *prec = 5, 1;
    case '^':
        return *op = OP_BXOR, *prec = 4, 1;
    case '=':
        if (c1 == '=')
            return *op = OP_EQ, *prec = 6, 2;
        return 0;
    case '!':
        if (c1 == '=')
            return *op = OP_NE, *prec = 6, 2;
        return 0;
    case '<':
        if (c1 == '<')
            return *op = OP_SHL, *prec = 8, 2;
        if (c1 == '=')
            return *op = OP_LE, *prec = 7, 2;
        return *op = OP_LT, *prec = 7, 1;
    case '>':
        if (c1 == '>')
            return *op = OP_SHR, *prec = 8, 2;
        if (c1 == '=')
            return *op = OP_GE, *prec = 7, 2;
        return *op = OP_GT, *prec = 7, 1;
    case '+':
        return *op = OP_ADD, *prec = 9, 1;
    case '-':
        return *op = OP_SUB, *prec = 9, 1;
    case '*':
        return *op = OP_MUL, *prec = 10, 1;
    case '/':
        return *op = OP_DIV, *prec = 10, 1;
    case '%':
        return *op = OP_MOD, *prec = 10, 1;
    default:
        return 0;
    }
}

static intmax_t parse_binary(struct arith *a, int min_prec) {
    intmax_t lhs = parse_unary(a);
    for (;;) {
        skip_space(a);
        enum binop op;
        int prec;
        int len = scan_binop(a->p, &op, &prec);
        if (!len || prec < min_prec)
            return lhs;
        /* Leave "x op= y" for the assignment level to report. */
        if (a->p[len] == '=' && prec != 6 && prec != 7)
            return lhs;
        a->p += len;
        bool skip = (op == OP_LAND && !lhs) || (op == OP_LOR && lhs);
        a->noeval += skip;
        intmax_t rhs = parse_binary(a, prec + 1);
        a->noeval -= skip;
        lhs = apply(a, op, lhs, rhs);
    }
}

static intmax_t parse_ternary(struct arith *a) {
    intmax_t cond = parse_binary(a, 1);
    if (!eat(a, '?'))
        return cond;
    a->noeval += !cond;
    intmax_t yes = parse_assign(a);
    a->noeval -= !cond;
    if (!eat(a, ':'))
        arith_error(a, "missing ':'");
    a->noeval += cond != 0;
    intmax_t no = parse_ternary(a);
    a->noeval -= cond != 0;
    return cond ? yes : no;
}

static intmax_t parse_assign(struct arith *a) {
    skip_space(a);
    const char *name = a->p;
    size_t nlen = name_len(name);
    if (nlen) {
        const char *save = a->p;
        a->p += nlen;
        skip_space(a);
        if (a->p[0] == '=' && a->p[1] != '=') {
            a->p++;
            intmax_t v = parse_assign(a);
            assign(a, name, nlen, v);
            return v;
        }
        /* "op=": any binary operator but the comparisons and && ||. */
        enum binop op;
        int prec;
        int len = scan_binop(a->p, &op, &prec);
        if (len && a->p[len] == '=' && prec != 6 && prec != 7 &&
            op != OP_LAND && op != OP_LOR) {
            a->p += len + 1;
            intmax_t rhs = parse_assign(a);
            intmax_t v = apply(a, op, var_value(a, name, nlen), rhs);
            assign(a, name, nlen, v);
            return v;
        }
        a->p = save;
    }
    return parse_ternary(a);
}

intmax_t arith_eval(const char *expr) {
    struct arith a = {.p = expr, .expr = expr};
    skip_space(&a);
    if (!*a.p)
        return 0;
    intmax_t v = parse_assign(&a);
    while (eat(&a, ','))
        v = parse_assign(&a);
    skip_space(&a);
    if (*a.p)
        arith_error(&a, "syntax error");
    return v;
}
