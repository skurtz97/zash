/**
 * @file cbmc_util.c
 * @brief CBMC bounded model checking harness for checked arithmetic and
 *        core pure helpers (fmt_int, is_name, name_len, zash_ckd_*).
 */
#include "cbmc_compat.h"

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "../src/exec.h"
#include "../src/expand.h"
#include "../src/parser.h"
#include "../src/shell.h"
#include "../src/sys.h"
#include "../src/var.h"

#ifdef __CPROVER__
char nondet_char(void);
size_t nondet_size_t(void);
intmax_t nondet_intmax_t(void);
#endif

/* Minimal stubs for symbols referenced by other functions in util.c. */
options opt;
const char *arg0 = "zash";
int cur_lineno;
varscope *var_scope;
redirsave *redir_top;
input_src *input;

size_t sys_stack_size(void) {
    return 0;
}
void arith_unwind(void) {
}
void redir_unwind(redirsave *to) {
    (void)to;
}
void scope_unwind(varscope *to) {
    (void)to;
}
void input_unwind(input_src *to) {
    (void)to;
}
[[noreturn]] void exit_shell(int status) {
    (void)status;
    abort();
}

static void check_checked_math(void) {
    size_t a = nondet_size_t();
    size_t b = nondet_size_t();
    size_t res = 0;

    if (!zash_ckd_add(&res, a, b))
        __CPROVER_assert(res >= a && res >= b, "ckd_add did not wrap");
    if (!zash_ckd_sub(&res, a, b))
        __CPROVER_assert(a >= b && res <= a, "ckd_sub did not underflow");
    /* Compare against widened product (avoids SAT-hard symbolic division). */
    uint16_t x = (uint16_t)a;
    uint16_t y = (uint16_t)b;
    uint16_t prod = 0;
    if (!zash_ckd_mul(&prod, x, y))
        __CPROVER_assert((uint32_t)prod == (uint32_t)x * (uint32_t)y,
                         "ckd_mul exact without wrap");
}

static void check_fmt_int_one(intmax_t v) {
    char buf[INT_BUFSZ];
    char *s = fmt_int(v, buf);
    __CPROVER_assert(s >= buf && s < buf + INT_BUFSZ,
                     "fmt_int pointer inside buffer");
    size_t len = strlen(s);
    __CPROVER_assert(len >= 1 && (size_t)(s - buf) + len < INT_BUFSZ,
                     "fmt_int NUL-terminated inside buffer");
}

static void check_fmt_int(void) {
    /* Concrete 64-bit extremes + zero/sign edges (constant-folded in CBMC). */
    check_fmt_int_one(0);
    check_fmt_int_one(1);
    check_fmt_int_one(-1);
    check_fmt_int_one(INTMAX_MIN);
    check_fmt_int_one(INTMAX_MAX);
}

static void check_is_name(void) {
    char s[8];
    for (size_t i = 0; i < sizeof s - 1; i++)
        s[i] = nondet_char();
    s[sizeof s - 1] = '\0';

    size_t n = name_len(s);
    __CPROVER_assert(n <= strlen(s), "name_len bounded by string length");
    bool ok = is_name(s);
    __CPROVER_assert(ok == (n > 0 && s[n] == '\0'),
                     "is_name agrees with name_len");
}

int main(void) {
    check_checked_math();
    check_fmt_int();
    check_is_name();
    return 0;
}
