/**
 * @file printf.c
 * @brief Proofs about src/printf.c: escape decoding, width/precision parsing,
 *        and integer formatting buffer bounds.
 */
#include "proof.h"

#include "../src/printf.c"

output out1;
static size_t emitted;

void sh_warn(const char *fmt, ...) {
    (void)fmt;
}

void out_write(output *o, const char *s, size_t n) {
    (void)o;
    if (n) {
        (void)s[0];
        (void)s[n - 1];
    }
    emitted += n;
}

void out_puts(output *o, const char *s) {
    (void)o;
    size_t n = strlen(s);
    PROVE(holds(s, n + 1), "out_puts reads within its string");
    emitted += n;
}

void check_out_escaped(void) {
    char s[10];
    any_string(s, sizeof s);
    bool echo_style = nondet_bool();
    emitted = 0;
    bool ok = out_escaped(&out1, s, echo_style);
    PROVE(ok || echo_style, "\\c only stops output in echo style");
    if (ok)
        REACH("completed");
    else
        REACH("stopped by \\c");
}

void check_read_number(void) {
    char f[12];
    any_string(f, sizeof f);
    ASSUME(f[0] != '*');
    char *no_args[] = {nullptr};
    printf_state pf = {.args = no_args, .status = 0};
    intmax_t v = 0;
    const char *end = read_number(&pf, f, &v);
    if (end) {
        PROVE(SAME_OBJECT(end, f) && end >= f && end <= f + strlen(f),
              "stops within format string");
        PROVE(v >= 0 && v <= WIDTH_MAX, "parsed width fits within WIDTH_MAX");
        PROVE(pf.status == 0, "valid number keeps status 0");
        REACH("valid number");
    } else {
        PROVE(pf.status == 1, "overflow sets status 1");
        REACH("too large");
    }
}

static void check_one_int(const pf_spec *sp, char conv, intmax_t v) {
    emitted = 0;
    put_int(sp, conv, v);
    PROVE(emitted >= sp->width, "output meets requested minimum width");
}

void check_put_int_bits(void) {
    pf_spec sp = {
        .flags = nondet_uint(),
        .width = nondet_size_t(),
        .prec = nondet_size_t(),
        .has_prec = nondet_bool(),
    };
    ASSUME(sp.flags <= (PF_LEFT | PF_PLUS | PF_SPACE | PF_ALT | PF_ZERO));
    ASSUME(sp.width <= 32 && sp.prec <= 32);

    static const char bit_convs[] = {'o', 'x', 'X'};
    unsigned idx = nondet_uint();
    ASSUME(idx < ARRAY_LEN(bit_convs));
    check_one_int(&sp, bit_convs[idx], nondet_intmax_t());
    REACH("the end");
}

void check_put_int_dec(void) {
    pf_spec sp = {
        .flags = nondet_uint(),
        .width = nondet_size_t(),
        .prec = nondet_size_t(),
        .has_prec = nondet_bool(),
    };
    ASSUME(sp.flags <= (PF_LEFT | PF_PLUS | PF_SPACE | PF_ALT | PF_ZERO));
    ASSUME(sp.width <= 32 && sp.prec <= 32);

    static const intmax_t edges[] = {0, 1, -1, INTMAX_MIN, INTMAX_MAX};
    unsigned ei = nondet_uint();
    ASSUME(ei < ARRAY_LEN(edges));
    check_one_int(&sp, nondet_bool() ? 'd' : 'u', edges[ei]);
    REACH("the end");
}
