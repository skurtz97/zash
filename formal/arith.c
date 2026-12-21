/**
 * @file arith.c
 * @brief Proofs about src/arith.c: the operators on any two values, and the
 *        reading of numbers.
 */
#include "proof.h"

#include "../src/arith.c"

options opt;
jmploc *exc_handler;
int exc_code;

/* An error leaves the evaluation. */
void sh_error(const char *fmt, ...) {
    (void)fmt;
    ASSUME(0);
}

void check_operators(void) {
    arith a = {.noeval = nondet_bool()};
    intmax_t x = nondet_intmax_t();
    intmax_t y = nondet_intmax_t();
    unsigned op = nondet_uint();
    ASSUME(op <= OP_LOR && op != OP_POW);
    intmax_t r = apply(&a, (binop)op, x, y);
    if (op == OP_MOD && y == -1)
        PROVE(r == 0, "x % -1 is 0");
    if (op == OP_DIV && y == -1 && x == INTMAX_MIN)
        PROVE(r == INTMAX_MIN, "INTMAX_MIN / -1 wraps");
    if (op == OP_DIV && y == 0)
        PROVE(a.noeval && r == 0, "x / 0 has a value only when skipped");
    if (op >= OP_LT && op <= OP_NE)
        PROVE(r == 0 || r == 1, "a comparison gives 0 or 1");
    REACH("the end");
    if (op == OP_DIV && y == -1 && x == INTMAX_MIN)
        REACH("INTMAX_MIN / -1");
}

/* The loop ends for any exponent. */
void check_power(void) {
    arith a = {.noeval = 0};
    intmax_t x = nondet_intmax_t();
    intmax_t y = nondet_intmax_t();
    intmax_t r = apply(&a, OP_POW, x, y);
    if (y == 0)
        PROVE(r == 1, "x ** 0 is 1");
    if (y < 0)
        PROVE(r >= -1 && r <= 1, "a fraction is cut to an integer");
    REACH("the end");
}

/* What the C library promises: it stops somewhere in the string. */
uintmax_t strtoumax(const char *s, char **end, int base) {
    (void)base;
    size_t n = nondet_size_t();
    ASSUME(n >= 1 && n <= strlen(s));
    *end = (char *)s + n;
    errno = nondet_bool() ? ERANGE : 0;
    return (uintmax_t)nondet_intmax_t();
}

/** @brief The first byte of `s` that is no digit. */
static char after_digits(const char *s) {
    while (is_digit(*s))
        s++;
    return *s;
}

static bool scan(const char *s, size_t len) {
    intmax_t v = 0;
    const char *end = nullptr;
    const char *wrong = scan_number(s, &v, &end);
    if (wrong) {
        REACH("a bad number");
        return false;
    }
    PROVE(end > s && end <= s + len, "it stops in the string");
    PROVE(!is_digit(*end), "it takes every digit");
    REACH("a number");
    return true;
}

/* Longer than the 18 digits that need no strtoumax(). */
void check_scan_decimal(void) {
    char s[24];
    any_string(s, sizeof s);
    ASSUME(is_digit(s[0]));
    ASSUME(after_digits(s) != '#');
    (void)scan(s, strlen(s));
}

/* `base#digits`, with any base and any bytes after it. */
void check_scan_base(void) {
    char s[9];
    any_string(s, sizeof s);
    ASSUME(is_digit(s[0]));
    ASSUME(after_digits(s) == '#');
    if (scan(s, strlen(s))) {
        int base = 0;
        for (const char *p = s; *p != '#'; p++)
            base = base * 10 + (*p - '0');
        PROVE(base >= 2 && base <= 64, "the base is one of 2 to 64");
    }
}
