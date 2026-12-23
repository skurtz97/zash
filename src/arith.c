/**
 * @file arith.c
 * @brief Arithmetic evaluation for `$(( ))`, `(( ))` and `let`.
 *
 * A precedence-climbing evaluator over `intmax_t` with the C operators
 * POSIX requires, plus `++`, `--` and the comma operator.  Signed overflow
 * wraps (the arithmetic is done unsigned), so no expression has undefined
 * behaviour.
 *
 * This is on the hot path of every loop counter, so the scanner avoids the
 * locale-aware <ctype.h> calls and string comparisons: operators are
 * recognised by switching on their first character.
 */
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "expand.h"
#include "var.h"

/**
 * @brief State of one evaluation.
 */
typedef struct arith {
    const char *p;
    const char *expr;
    int noeval; /**< >0 while skipping the untaken side of ?: && || */
} arith;

static intmax_t parse_assign(arith *a);

/**
 * @brief Abort the evaluation with an error message that quotes the expression.
 * @param a   Evaluation state.
 * @param msg What is wrong.
 */
[[noreturn]] static void arith_error(const arith *a, const char *msg) {
    sh_error("arithmetic: %s: \"%s\"", msg, a->expr);
}

/**
 * @brief Advance past blanks and newlines.
 */
static void skip_space(arith *a) {
    while (*a->p == ' ' || *a->p == '\t' || *a->p == '\n')
        a->p++;
}

/**
 * @brief Consume the one-character token `c` if it is next.
 * @param a Evaluation state.
 * @param c The character.
 * @return true if it was there.
 */
static bool eat(arith *a, char c) {
    skip_space(a);
    if (*a->p != c)
        return false;
    a->p++;
    return true;
}

/**
 * @brief The slow path of var_value(): a value that is not a number is
 *        evaluated as an expression, as ksh and bash do, so that after
 *        `r=x; x=7` `$((r))` is 7.
 *
 * Kept out of var_value() because the setjmp() here would otherwise
 * stop the compiler optimising the common, numeric case (measured: 12M
 * more instructions in bench/loop.sh).  A cycle such as `a=b; b=a` is
 * stopped by the depth limit, which is bash's; stack_low() still guards
 * the stack on the way down.
 *
 * @param a     Evaluation state, for error reports.
 * @param s     The variable's value.
 * @param range strtoimax() reported overflow.
 * @return The value of the expression.
 */
/** @brief How deep one variable's value may refer to another's. */
static constexpr int var_expr_max = 1024;

static NOINLINE intmax_t var_value_expr(const arith *a, const char *s,
                                        bool range) {
    static int depth;
    if (range || depth >= var_expr_max)
        arith_error(a, range ? "number out of range"
                             : "expression recursion too deep");
    if (a->noeval)
        return 0;
    depth++;
    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf)) {
        exc_handler = prev;
        depth = 0;
        exc_raise(exc_code);
    }
    exc_catch(&jl);
    /* A copy: the expression may assign to the variable it is the value of. */
    intmax_t v = arith_eval(arena_strndup(&scratch, s, strlen(s)));
    exc_handler = prev;
    depth--;
    return v;
}

/**
 * @brief Numeric value of a variable used in an expression.
 *
 * An unset or empty variable is 0, and an unset one is an error under
 * set -u.  A short run of decimal digits, the usual case, is converted
 * here.  Anything else (hex, octal, a sign) goes through strtoimax().
 *
 * @param a    Evaluation state, for error reports.
 * @param name Variable name (not NUL-terminated).
 * @param nlen Its length.
 * @return The value.
 */
static intmax_t value_of(const arith *a, const var *v, const char *name,
                         size_t nlen) {
    const char *s = v ? var_value_of(v) : nullptr;
    if (!s) {
        /* set -u: an unset variable is an error here as in "$x", as in
         * bash, ksh and FreeBSD sh (dash reads 0); not in a branch that
         * is not evaluated, `$((0 && x))`. */
        if (opt.nounset && !a->noeval)
            sh_error("%.*s: parameter not set", (int)nlen, name);
        return 0;
    }
    if (!*s)
        return 0;
    /* The usual case: a short run of decimal digits. */
    if (s[0] != '0' || !s[1]) {
        intmax_t n = 0;
        int i = 0;
        while (is_digit(s[i]) && i < 18)
            n = n * 10 + (s[i++] - '0');
        if (i && !s[i])
            return n;
    }
    char *end;
    errno = 0;
    intmax_t n = strtoimax(s, &end, 0);
    while (isspace((unsigned char)*end))
        end++;
    if (*end || errno)
        n = var_value_expr(a, s, errno != 0);
    return n;
}

/** @brief value_of() for a variable given by name. */
static intmax_t var_value(const arith *a, const char *name, size_t nlen) {
    return value_of(a, var_find(name, nlen, false), name, nlen);
}

/**
 * @brief Store a result in a variable, unless evaluation is switched off.
 * @param a    Evaluation state.
 * @param name Variable name.
 * @param nlen Its length.
 * @param v    The value.
 */
static void assign(const arith *a, const char *name, size_t nlen, intmax_t v) {
    if (a->noeval)
        return;
    char buf[INT_BUFSZ];
    var_set_n(name, nlen, fmt_int(v, buf), 0);
}

/**
 * @brief Add with two's-complement wrap-around instead of undefined overflow.
 */
static intmax_t wrap_add(intmax_t x, intmax_t y) {
    return (intmax_t)((uintmax_t)x + (uintmax_t)y);
}

/**
 * @brief Subtract with wrap-around.
 */
static intmax_t wrap_sub(intmax_t x, intmax_t y) {
    return (intmax_t)((uintmax_t)x - (uintmax_t)y);
}

/**
 * @brief Multiply with wrap-around.
 */
static intmax_t wrap_mul(intmax_t x, intmax_t y) {
    return (intmax_t)((uintmax_t)x * (uintmax_t)y);
}

/**
 * @brief The binary operators, in no particular order (precedence comes from
 * scan_binop()).
 */
typedef enum binop : uint8_t {
    OP_POW,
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
    OP_LOR,
} binop;

/**
 * @brief Apply a binary operator to two values.
 *
 * Division by zero is an error, except in a branch that is not being
 * evaluated.  `INTMAX_MIN / -1`, which would trap, is given its wrapped
 * result.
 *
 * @param a  Evaluation state.
 * @param op The operator.
 * @param x  Left operand.
 * @param y  Right operand.
 * @return The result.
 */
static intmax_t apply(const arith *a, binop op, intmax_t x, intmax_t y) {
    switch (op) {
    case OP_POW: {
        /* Right operand negative: the integer part of x**y, which is 0
         * unless |x| is 1 (ksh93 with its floats gives the same integers). */
        if (y < 0) {
            if (x == 1)
                return 1;
            if (x == -1)
                return (y & 1) ? -1 : 1;
            return 0;
        }
        uintmax_t b = (uintmax_t)x;
        uintmax_t r = 1;
        while (y) {
            if (y & 1)
                r *= b;
            b *= b;
            y >>= 1;
        }
        return (intmax_t)r;
    }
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
    UNREACHABLE();
}

/**
 * @brief Read a number at `p`: decimal, octal (`017`), hex (`0x1f`) or
 *        `base#digits`, the way ksh and bash write a number in a base.
 *
 * Shared by the evaluator, which reports a failure, and the compiler,
 * which leaves the expression to the evaluator so that the report comes
 * at the same moment.
 *
 * @param p   Start of the number (a digit).
 * @param v   Receives the value.
 * @param end Receives the first character after it.
 * @return nullptr, or what is wrong with it.
 */
static const char *scan_number(const char *p, intmax_t *v, const char **end) {
    const char *hash = p;
    while (is_digit(*hash))
        hash++;
    if (*hash != '#') {
        if (*p != '0') { /* decimal: no need for strtoumax() */
            intmax_t n10 = 0;
            int n = 0;
            while (is_digit(p[n]) && n < 18)
                n10 = n10 * 10 + (p[n++] - '0');
            if (!is_digit(p[n]) && !isalpha((unsigned char)p[n]) &&
                p[n] != '_') {
                *v = n10;
                *end = p + n;
                return nullptr;
            }
        }
        char *e;
        errno = 0;
        *v = (intmax_t)strtoumax(p, &e, 0);
        if (errno || isalnum((unsigned char)*e) || *e == '_')
            return "bad number";
        *end = e;
        return nullptr;
    }
    int base = 0;
    for (const char *q = p; q < hash; q++) {
        base = base * 10 + (*q - '0');
        if (base > 64)
            return "bad number base";
    }
    if (base < 2)
        return "bad number base";
    /*
     * The digit set of ksh and bash.  Spelling it out beats arithmetic on
     * character codes: the letters are not contiguous in EBCDIC.
     */
    static const char digits[] = "0123456789abcdefghijklmnopqrstuvwxyz"
                                 "ABCDEFGHIJKLMNOPQRSTUVWXYZ@_";
    uintmax_t u = 0;
    const char *q = hash + 1;
    for (; *q; q++) {
        int ch = (unsigned char)*q;
        if (base <= 36)
            ch = tolower(ch);
        const char *d = strchr(digits, ch);
        if (!d)
            break;
        uintmax_t dv = (uintmax_t)(d - digits);
        if (dv >= (uintmax_t)base)
            break;
        if (u > (UINTMAX_MAX - dv) / (uintmax_t)base)
            return "bad number";
        u = u * base + dv;
    }
    /* No digits, or a digit the base does not have (16#0x10, 16# f). */
    if (q == hash + 1 || (*q && strchr(digits, *q)))
        return "bad number";
    *v = (intmax_t)u;
    *end = q;
    return nullptr;
}

/**
 * @brief Parse a number, a variable, or a parenthesised expression.
 * @return Its value.
 */
static intmax_t parse_primary(arith *a) {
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
        if (*p != '0') { /* the usual short decimal, inline */
            intmax_t v = 0;
            int n = 0;
            while (is_digit(p[n]) && n < 18)
                v = v * 10 + (p[n++] - '0');
            if (!is_digit(p[n]) && !isalpha((unsigned char)p[n]) &&
                p[n] != '_' && p[n] != '#') {
                a->p = p + n;
                return v;
            }
        }
        intmax_t v;
        const char *why = scan_number(p, &v, &a->p);
        if (why)
            arith_error(a, why);
        return v;
    }
    size_t nlen = name_len(p);
    if (!nlen)
        arith_error(a, "syntax error");
    a->p += nlen;
    skip_space(a);
    if ((a->p[0] == '+' || a->p[0] == '-') && a->p[1] == a->p[0]) {
        intmax_t v = var_value(a, p, nlen);
        assign(a, p, nlen, a->p[0] == '+' ? wrap_add(v, 1) : wrap_sub(v, 1));
        a->p += 2;
        return v;
    }
    return var_value(a, p, nlen);
}

/**
 * @brief Parse unary `+ - ! ~`, prefix and postfix `++` and `--`, then a
 * primary.
 * @return Its value.
 */
static intmax_t parse_unary(arith *a) {
    /* Every recursion in the grammar passes through here. */
    if (stack_low())
        arith_error(a, "expression nested too deeply");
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

/**
 * @brief Recognise the binary operator at `p`.
 * @param p    Text.
 * @param op   Receives the operator.
 * @param prec Receives its precedence. A higher value binds tighter.
 * @return The operator's length in characters, or 0 if there is none.
 */
static int scan_binop(const char *p, binop *op, int *prec) {
    if (!p[0])
        return 0; /* at the end: p[1] is past the string */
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
        if (c1 == '*')
            return *op = OP_POW, *prec = 11, 2;
        return *op = OP_MUL, *prec = 10, 1;
    case '/':
        return *op = OP_DIV, *prec = 10, 1;
    case '%':
        return *op = OP_MOD, *prec = 10, 1;
    default:
        return 0;
    }
}

/**
 * @brief Parse a chain of binary operators by precedence climbing.
 *
 * `&&` and `||` do not evaluate their right-hand side when the left
 * decides the result (`noeval` is raised while it is parsed).
 *
 * @param a        Evaluation state.
 * @param min_prec Only operators at least this strong are consumed.
 * @return The value.
 */
static intmax_t parse_binary(arith *a, int min_prec) {
    intmax_t lhs = parse_unary(a);
    for (;;) {
        skip_space(a);
        binop op;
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
        /* ** groups to the right: 2**3**2 is 2**(3**2). */
        intmax_t rhs = parse_binary(a, op == OP_POW ? prec : prec + 1);
        a->noeval -= skip;
        lhs = apply(a, op, lhs, rhs);
    }
}

/**
 * @brief Parse `cond ? a : b`. Only the chosen branch is evaluated.
 * @return The value.
 */
static intmax_t parse_ternary(arith *a) {
    intmax_t test = parse_binary(a, 1);
    if (!eat(a, '?'))
        return test;
    /* The middle operand is a whole expression, commas and all, as in C:
     * `c ? 7, 8 : 9` is `c ? (7, 8) : 9`. */
    a->noeval += !test;
    intmax_t yes = parse_assign(a);
    while (eat(a, ','))
        yes = parse_assign(a);
    a->noeval -= !test;
    if (!eat(a, ':'))
        arith_error(a, "missing ':'");
    a->noeval += test != 0;
    intmax_t no = parse_ternary(a);
    a->noeval -= test != 0;
    return test ? yes : no;
}

/**
 * @brief Parse an assignment (`=` or `op=`) or fall through to the ternary
 * level.
 * @return The value assigned or computed.
 */
static intmax_t parse_assign(arith *a) {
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
        binop op;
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

/**
 * @brief Evaluate an expression from its text, as it is parsed.
 */
static intmax_t interpret(const char *expr) {
    arith a = {.p = expr, .expr = expr};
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

/* ---- compiled expressions --------------------------------------------- */

/*
 * A loop evaluates the same few expressions over and over (`i += 1`,
 * `n < max`), and interpret() spent most of its time reading the text
 * again: 700 to 1200 instructions a call, a third of bench/loop.sh.  An
 * expression seen a second time is compiled into a list of steps for a
 * small stack machine, and run from that afterwards.
 *
 * The steps are the evaluator's own, in its order: every variable is read
 * and every operand computed where interpret() would, the untaken side of
 * && || ?: included, with `noeval` raised just as it is there.  So
 * assignments, errors and their messages are the same.  What the compiler
 * would have to report (a syntax error, a bad number, nesting too deep for
 * its stack) it does not: the expression stays with interpret(), which
 * reports it at the moment it always has, after the side effects before
 * it.
 */

/** @brief A step of a compiled expression. */
typedef enum aop : uint8_t {
    A_NUM,      /**< push u.num */
    A_VAR,      /**< push the variable's value */
    A_POSTINC,  /**< push the value, then add 1 to the variable */
    A_POSTDEC,  /**< push the value, then subtract 1 */
    A_PREINC,   /**< add 1 to the variable and push the result */
    A_PREDEC,   /**< subtract 1 and push the result */
    A_ASSIGN,   /**< assign the top to the variable (it stays) */
    A_OPASSIGN, /**< replace the top y by `var op y`, assigned */
    A_NEG,      /**< unary - */
    A_NOT,      /**< ! */
    A_BNOT,     /**< ~ */
    A_BIN,      /**< replace x y by `x op y` */
    A_SC_BEGIN, /**< after the left side of && or ||: maybe raise noeval */
    A_SC_END,   /**< after the right side: lower it, then as A_BIN */
    A_TERN_Q,   /**< after the test of ?:: noeval for the "yes" side */
    A_TERN_C,   /**< after "yes": noeval for the "no" side */
    A_TERN_END, /**< replace t yes no by the chosen one */
    A_POP,      /**< drop the top (the comma operator) */
} aop;

/** @brief One step: an operation, its operator, and a number or a name. */
typedef struct ainsn {
    aop op;
    uint8_t bop; /**< binop, for A_BIN, A_SC_* and A_OPASSIGN */
    uint32_t nlen;
    union {
        intmax_t num;
        const char *name; /**< in the cached copy of the text */
    } u;
    var *var; /**< the variable's record, once found: never freed */
} ainsn;

/** @brief How many values each step reads from the stack. */
static const uint8_t aop_needs[] = {
    [A_NUM] = 0,      [A_VAR] = 0,    [A_POSTINC] = 0, [A_POSTDEC] = 0,
    [A_PREINC] = 0,   [A_PREDEC] = 0, [A_ASSIGN] = 1,  [A_OPASSIGN] = 1,
    [A_NEG] = 1,      [A_NOT] = 1,    [A_BNOT] = 1,    [A_BIN] = 2,
    [A_SC_BEGIN] = 1, [A_SC_END] = 2, [A_TERN_Q] = 1,  [A_TERN_C] = 2,
    [A_TERN_END] = 3, [A_POP] = 1,
};

/** @brief Longest compiled expression, in steps. */
static constexpr int acode_max = 256;
/** @brief Deepest stack it may use. */
static constexpr int astack_max = 64;

/** @brief State of one compilation. */
typedef struct acomp {
    const char *p;
    ainsn code[acode_max];
    int n;
    int depth; /**< stack depth after the steps so far */
    bool bad;  /**< leave this expression to interpret() */
} acomp;

static void c_assign(acomp *c);

/**
 * @brief Add a step that changes the stack depth by `delta`.
 *
 * The depth is checked as the steps are made, so run() can rely on every
 * step finding its operands: one that would not leaves the expression to
 * interpret().
 */
static void c_emit(acomp *c, aop op, int bop, int delta) {
    if (c->n == acode_max || c->depth < aop_needs[op] ||
        c->depth + delta > astack_max) {
        c->bad = true;
        return;
    }
    c->code[c->n++] = (ainsn){.op = op, .bop = (uint8_t)bop};
    c->depth += delta;
}

/** @brief Add a step that names a variable. */
static void c_emit_name(acomp *c, aop op, const char *name, size_t nlen,
                        int delta) {
    c_emit(c, op, 0, delta);
    if (!c->bad) {
        c->code[c->n - 1].u.name = name;
        c->code[c->n - 1].nlen = (uint32_t)nlen;
    }
}

static void c_space(acomp *c) {
    while (*c->p == ' ' || *c->p == '\t' || *c->p == '\n')
        c->p++;
}

static bool c_eat(acomp *c, char ch) {
    c_space(c);
    if (*c->p != ch)
        return false;
    c->p++;
    return true;
}

/** @brief parse_primary(), compiled. */
static void c_primary(acomp *c) {
    c_space(c);
    const char *p = c->p;
    if (*p == '(') {
        c->p++;
        c_assign(c);
        while (!c->bad && c_eat(c, ',')) {
            c_emit(c, A_POP, 0, -1);
            c_assign(c);
        }
        if (!c->bad && !c_eat(c, ')'))
            c->bad = true;
        return;
    }
    if (is_digit(*p)) {
        intmax_t v;
        if (scan_number(p, &v, &c->p)) {
            c->bad = true;
            return;
        }
        c_emit(c, A_NUM, 0, 1);
        if (!c->bad)
            c->code[c->n - 1].u.num = v;
        return;
    }
    size_t nlen = name_len(p);
    if (!nlen) {
        c->bad = true;
        return;
    }
    c->p += nlen;
    c_space(c);
    if ((c->p[0] == '+' || c->p[0] == '-') && c->p[1] == c->p[0]) {
        c_emit_name(c, c->p[0] == '+' ? A_POSTINC : A_POSTDEC, p, nlen, 1);
        c->p += 2;
        return;
    }
    c_emit_name(c, A_VAR, p, nlen, 1);
}

/** @brief parse_unary(), compiled. */
static void c_unary(acomp *c) {
    if (c->bad || stack_low()) {
        c->bad = true;
        return;
    }
    c_space(c);
    const char *p = c->p;
    if ((p[0] == '+' || p[0] == '-') && p[1] == p[0] &&
        name_len(p + 2 + strspn(p + 2, " \t\n"))) {
        c->p += 2;
        c_space(c);
        size_t nlen = name_len(c->p);
        c_emit_name(c, p[0] == '+' ? A_PREINC : A_PREDEC, c->p, nlen, 1);
        c->p += nlen;
        return;
    }
    switch (*p) {
    case '+':
        c->p++;
        c_unary(c);
        return;
    case '-':
        c->p++;
        c_unary(c);
        c_emit(c, A_NEG, 0, 0);
        return;
    case '!':
        c->p++;
        c_unary(c);
        c_emit(c, A_NOT, 0, 0);
        return;
    case '~':
        c->p++;
        c_unary(c);
        c_emit(c, A_BNOT, 0, 0);
        return;
    default:
        c_primary(c);
        return;
    }
}

/** @brief parse_binary(), compiled. */
static void c_binary(acomp *c, int min_prec) {
    c_unary(c);
    while (!c->bad) {
        c_space(c);
        binop op;
        int prec;
        int len = scan_binop(c->p, &op, &prec);
        if (!len || prec < min_prec)
            return;
        if (c->p[len] == '=' && prec != 6 && prec != 7)
            return;
        c->p += len;
        bool sc = op == OP_LAND || op == OP_LOR;
        if (sc)
            c_emit(c, A_SC_BEGIN, op, 0);
        c_binary(c, op == OP_POW ? prec : prec + 1);
        c_emit(c, sc ? A_SC_END : A_BIN, op, -1);
    }
}

/** @brief parse_ternary(), compiled. */
static void c_ternary(acomp *c) {
    c_binary(c, 1);
    if (c->bad || !c_eat(c, '?'))
        return;
    c_emit(c, A_TERN_Q, 0, 0);
    c_assign(c);
    while (!c->bad && c_eat(c, ',')) { /* `c ? 7, 8 : 9`, as in C */
        c_emit(c, A_POP, 0, -1);
        c_assign(c);
    }
    if (c->bad || !c_eat(c, ':')) {
        c->bad = true;
        return;
    }
    c_emit(c, A_TERN_C, 0, 0);
    c_ternary(c);
    c_emit(c, A_TERN_END, 0, -2);
}

/** @brief parse_assign(), compiled. */
static void c_assign(acomp *c) {
    if (c->bad)
        return;
    c_space(c);
    const char *name = c->p;
    size_t nlen = name_len(name);
    if (nlen) {
        const char *save = c->p;
        c->p += nlen;
        c_space(c);
        if (c->p[0] == '=' && c->p[1] != '=') {
            c->p++;
            c_assign(c);
            c_emit_name(c, A_ASSIGN, name, nlen, 0);
            return;
        }
        binop op;
        int prec;
        int len = scan_binop(c->p, &op, &prec);
        if (len && c->p[len] == '=' && prec != 6 && prec != 7 &&
            op != OP_LAND && op != OP_LOR) {
            c->p += len + 1;
            c_assign(c);
            c_emit_name(c, A_OPASSIGN, name, nlen, 0);
            if (!c->bad)
                c->code[c->n - 1].bop = (uint8_t)op;
            return;
        }
        c->p = save;
    }
    c_ternary(c);
}

/**
 * @brief Compile an expression (interpret()'s top level).
 * @return The number of steps, or 0 if it is left to interpret().
 */
static int compile(acomp *c, const char *expr) {
    c->p = expr;
    c->n = 0;
    c->depth = 0;
    c->bad = false;
    c_space(c);
    if (!*c->p)
        return 0; /* empty: interpret() returns 0 at once */
    c_assign(c);
    while (!c->bad && c_eat(c, ',')) {
        c_emit(c, A_POP, 0, -1);
        c_assign(c);
    }
    c_space(c);
    return c->bad || *c->p || c->depth != 1 ? 0 : c->n;
}

/** @brief Does the left operand `x` mean the right one is not evaluated? */
static int short_circuits(int bop, intmax_t x) {
    return (bop == OP_LAND && x == 0) || (bop == OP_LOR && x != 0) ? 1 : 0;
}

/** @brief The value of the variable a step names. */
static intmax_t step_value(const arith *a, ainsn *i) {
    if (!i->var)
        i->var = var_find(i->u.name, i->nlen, false);
    return value_of(a, i->var, i->u.name, i->nlen);
}

/** @brief Assign to the variable a step names. */
static void step_assign(const arith *a, ainsn *i, intmax_t v) {
    if (a->noeval)
        return;
    char buf[INT_BUFSZ];
    if (!i->var)
        i->var = var_find(i->u.name, i->nlen, true);
    var_assign(i->var, fmt_int(v, buf), 0);
}

/**
 * @brief Run a compiled expression.
 * @param expr Its text, for error messages.
 * @param code The steps.
 * @param n    How many.
 * @return Its value.
 */
static intmax_t run(const char *expr, ainsn *code, int n) {
    arith a = {.p = expr, .expr = expr};
    intmax_t st[astack_max]; /* not cleared: a step reads what one pushed */
    size_t sp = 0;
    for (ainsn *i = code; i < code + n; i++) {
        /* compile() made sure of it (c_emit()). */
        if (sp < aop_needs[i->op] || sp > astack_max)
            UNREACHABLE();
        switch (i->op) {
        case A_NUM:
            st[sp++] = i->u.num;
            break;
        case A_VAR:
            st[sp++] = step_value(&a, i);
            break;
        case A_POSTINC:
        case A_POSTDEC: {
            intmax_t v = step_value(&a, i);
            step_assign(&a, i,
                        i->op == A_POSTINC ? wrap_add(v, 1) : wrap_sub(v, 1));
            st[sp++] = v;
            break;
        }
        case A_PREINC:
        case A_PREDEC: {
            intmax_t v = step_value(&a, i);
            v = i->op == A_PREINC ? wrap_add(v, 1) : wrap_sub(v, 1);
            step_assign(&a, i, v);
            st[sp++] = v;
            break;
        }
        case A_ASSIGN:
            if (sp < 1)
                UNREACHABLE();
            step_assign(&a, i, st[sp - 1]);
            break;
        case A_OPASSIGN: {
            if (sp < 1)
                UNREACHABLE();
            intmax_t v =
                apply(&a, (binop)i->bop, step_value(&a, i), st[sp - 1]);
            step_assign(&a, i, v);
            st[sp - 1] = v;
            break;
        }
        case A_NEG:
            if (sp < 1)
                UNREACHABLE();
            st[sp - 1] = wrap_sub(0, st[sp - 1]);
            break;
        case A_NOT:
            if (sp < 1)
                UNREACHABLE();
            st[sp - 1] = !st[sp - 1];
            break;
        case A_BNOT:
            if (sp < 1)
                UNREACHABLE();
            st[sp - 1] = ~st[sp - 1];
            break;
        case A_SC_BEGIN:
            if (sp < 1)
                UNREACHABLE();
            a.noeval += short_circuits(i->bop, st[sp - 1]);
            break;
        case A_SC_END:
            if (sp < 2)
                UNREACHABLE();
            a.noeval -= short_circuits(i->bop, st[sp - 2]);
            [[fallthrough]];
        case A_BIN:
            if (sp < 2)
                UNREACHABLE();
            sp--;
            st[sp - 1] = apply(&a, (binop)i->bop, st[sp - 1], st[sp]);
            break;
        case A_TERN_Q:
            if (sp < 1)
                UNREACHABLE();
            a.noeval += !st[sp - 1];
            break;
        case A_TERN_C:
            if (sp < 2)
                UNREACHABLE();
            a.noeval -= !st[sp - 2];
            a.noeval += st[sp - 2] != 0;
            break;
        case A_TERN_END:
            if (sp < 3)
                UNREACHABLE();
            a.noeval -= st[sp - 3] != 0;
            sp -= 2;
            st[sp - 1] = st[sp - 1] ? st[sp] : st[sp + 1];
            break;
        case A_POP:
            if (sp < 1)
                UNREACHABLE();
            sp--;
            break;
        }
    }
    if (sp != 1)
        UNREACHABLE();
    return st[0];
}

/*
 * The cache: a few compiled expressions, each in the slot its text hashes
 * to.  A text is compiled the second time it comes in a row to its slot,
 * which remembers the hash of the last text that missed.  Text that
 * changes each time (`$(( $i + 1 ))` expands to a new one) therefore
 * costs only its hash, and does not push out an expression that a loop
 * keeps using.  A slot in use by a running expression (a variable's value
 * can be an expression, and assigning to an integer variable evaluates
 * one) is not replaced under it.  arith_unwind() clears busy on an
 * exception unwind so erroring expressions never wedge slots.
 */

/** @brief Slots in the cache. */
static constexpr unsigned acache_slots = 64;
/** @brief Longer texts are not cached. */
static constexpr size_t acache_text_max = 120;

/** @brief One cached expression. */
typedef struct acache {
    uint64_t key; /**< a number no other text in any slot has had, times
                   *   #acache_slots, plus the slot: arith_eval_kept() */
    uint64_t hash;
    uint64_t cand; /**< hash of the last other text that came here */
    size_t len;
    unsigned busy;
    int n; /**< steps, or 0: the text is left to interpret() */
    ainsn *code;
    char text[acache_text_max + 1]; /**< the steps' names point in here */
} acache;

static acache acache_tab[acache_slots];
static uint64_t acache_serial;

/** @brief Clear busy flags across all cache slots on exception unwind. */
void arith_unwind(void) {
    for (unsigned i = 0; i < acache_slots; i++)
        acache_tab[i].busy = 0;
}

/**
 * @brief Compile a slot's text into it.
 *
 * Apart from arith_eval() so that the compiler's work space is on the
 * stack only while it compiles: arith_eval() itself recurses, through a
 * variable whose value is an expression.
 */
static NOINLINE void cache_compile(acache *e) {
    acomp c;
    e->n = compile(&c, e->text);
    if (e->n) {
        e->code = xmalloc((size_t)e->n * sizeof *e->code);
        memcpy(e->code, c.code, (size_t)e->n * sizeof *e->code);
    }
}

/** @brief Run a slot's steps, during which it is not to be replaced. */
static intmax_t run_slot(acache *e) {
    e->busy++;
    intmax_t v = run(e->text, e->code, e->n);
    e->busy--;
    return v;
}

/**
 * @brief Evaluate an expression by its text, compiled if it came here before.
 * @param expr The text.
 * @param key  Gets the key of its slot if it has one, or nullptr.
 */
static intmax_t eval_text(const char *expr, uint64_t *key) {
    size_t len = 0; /* strnlen() is POSIX.1-2008, which z/OS does not claim */
    while (len <= acache_text_max && expr[len])
        len++;
    if (len > acache_text_max)
        return interpret(expr);
    /* Eight bytes a step: a text that changes each time pays this and
     * nothing else. */
    uint64_t h = 0x9e3779b97f4a7c15u ^ len;
    size_t i = 0;
    for (; i + 8 <= len; i += 8) {
        uint64_t w;
        memcpy(&w, expr + i, 8);
        h = (h ^ w) * 0xff51afd7ed558ccdu;
    }
    if (i < len) {
        uint64_t w = 0;
        memcpy(&w, expr + i, len - i);
        h = (h ^ w) * 0xff51afd7ed558ccdu;
    }
    h ^= h >> 29;
    acache *e = &acache_tab[h % acache_slots];
    if (e->hash != h || e->len != len || memcmp(e->text, expr, len)) {
        if (e->busy || e->cand != h) {
            e->cand = h;
            return interpret(expr);
        }
        /* The second time in a row: take the slot. */
        free(e->code);
        e->code = nullptr;
        e->hash = h;
        e->len = len;
        memcpy(e->text, expr, len + 1);
        e->key = ++acache_serial * acache_slots + h % acache_slots;
        cache_compile(e);
    }
    if (!e->n)
        return interpret(expr);
    if (key)
        *key = e->key;
    return run_slot(e);
}

/**
 * @brief Evaluate an arithmetic expression.
 *
 * @param expr The expression text, already expanded.
 * @return Its value.  A syntax error or division by zero raises EXC_ERROR.
 */
UNITY_STATIC intmax_t arith_eval(const char *expr) {
    return eval_text(expr, nullptr);
}

/**
 * @brief arith_eval() for a text that is the same at every call.
 *
 * @param expr The text.
 * @param key  0 at first, and kept with the text.  While the slot with that
 *             key holds this text there is nothing to look up.
 */
UNITY_STATIC intmax_t arith_eval_kept(const char *expr, uint64_t *key) {
    acache *e = &acache_tab[*key % acache_slots];
    if (*key && e->key == *key)
        return run_slot(e);
    return eval_text(expr, key);
}
