/**
 * @file parser.c
 * @brief Proofs about src/parser.c: escape-digit decoding, ANSI-C quoting
 *        ($'...'), parameter classification, and [[ ]] operator lookup.
 */
#include "proof.h"

#include "../src/parser.c"

input_src *input;
int cur_lineno;

static char fake_heap[64];
static size_t fake_used;
static input_src cur_in;
static char in_buf[8];

static void reset_input(size_t len) {
    for (size_t i = 0; i < len; i++)
        in_buf[i] = nondet_char();
    cur_in = (input_src){
        .p = in_buf,
        .end = in_buf + len,
        .fd = -1,
        .lineno = 1,
        .eof = false,
    };
    input = &cur_in;
    cur_lineno = 1;
    fake_used = 0;
}

int input_fill(void) {
    cur_in.eof = true;
    return PEOF;
}

void sh_error(const char *fmt, ...) {
    (void)fmt;
    ASSUME(0);
}

void *arena_alloc(arena *a, size_t n) {
    (void)a;
    ASSUME(n <= sizeof fake_heap - fake_used);
    void *p = fake_heap + fake_used;
    fake_used += n;
    return p;
}

void sb_reserve(strbuf *sb, size_t extra) {
    if (!sb->cap) {
        sb->s = fake_heap + fake_used;
        sb->cap = sizeof fake_heap - fake_used;
        ASSUME(sb->cap > sb->len + extra);
        fake_used += sb->cap;
    } else {
        PROVE(sb->len + extra < sb->cap, "strbuf fits without reallocation");
    }
}

void check_read_escape_digits(void) {
    size_t len = nondet_size_t();
    ASSUME(len <= 4);
    reset_input(len);
    int base = nondet_bool() ? 8 : 16;
    int maxlen = base == 8 ? 3 : 2;
    int v = read_escape_digits(base, maxlen);
    PROVE(v >= 0, "escape value is non-negative");
    if (base == 8)
        PROVE(v <= 511, "3 octal digits fit in 0..511");
    else
        PROVE(v <= 255, "2 hex digits fit in 0..255");
    PROVE(SAME_OBJECT(input->p, in_buf) && input->p >= in_buf &&
              input->p <= in_buf + len,
          "input cursor stays within buffer");
    if (v == 0)
        REACH("zero value");
    else if (base == 8 && v > 0)
        REACH("nonzero octal");
    else
        REACH("nonzero hex");
}

void check_read_ansi_quoted(void) {
    size_t len = nondet_size_t();
    ASSUME(len >= 1 && len <= 6);
    reset_input(len);
    /* Always terminate with a closing quote so non-error path is reachable. */
    in_buf[len - 1] = '\'';

    arena a = {};
    pa = &a;
    pbuild b;
    pb_init(&b);
    static char lit_buf[16];
    b.lit.s = lit_buf;
    b.lit.cap = sizeof lit_buf;

    read_ansi_quoted(&b);
    PROVE(b.lit.len < b.lit.cap, "literal buffer stays within capacity");
    PROVE(SAME_OBJECT(input->p, in_buf) && input->p >= in_buf &&
              input->p <= in_buf + len,
          "input cursor stays within buffer");
    if (b.force && b.lit.len == 0)
        REACH("empty quoted");
    else if (b.lit.len > 0)
        REACH("non-empty literal");
}

void check_new_param(void) {
    char name[9];
    any_string(name, sizeof name);
    size_t nlen = strlen(name);
    ASSUME(nlen >= 1);
    reset_input(0);
    arena a = {};
    pa = &a;

    param *pm = new_param(name, nlen);
    PROVE(pm != nullptr, "new_param returns non-null");
    PROVE(pm->name == name && pm->nlen == nlen, "preserves name and length");
    PROVE(pm->op == PS_NORMAL, "defaults to PS_NORMAL");
    if (isdigit((unsigned char)name[0])) {
        PROVE(pm->type == PT_POS, "digit starts positional parameter");
        PROVE(pm->pos >= 0 && pm->pos <= INT_MAX, "pos is non-negative");
        REACH("positional");
    } else if (is_special_param((unsigned char)name[0])) {
        PROVE(pm->type == PT_SPECIAL && pm->special == name[0],
              "special parameter recorded");
        REACH("special");
    } else {
        PROVE(pm->type == PT_VAR, "ordinary variable");
        REACH("variable");
    }
}

void check_cond_ops(void) {
    char s[5];
    any_string(s, sizeof s);
    char u = cond_unary_op(s);
    if (u) {
        PROVE(s[0] == '-' && s[1] == u && s[2] == '\0',
              "unary op matches -X");
        REACH("unary match");
    } else {
        REACH("unary no match");
    }
    cond_op op = CO_MATCH;
    if (cond_binary_op(s, &op))
        REACH("binary match");
    else
        REACH("binary no match");
}
