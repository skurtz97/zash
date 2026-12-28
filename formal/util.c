/**
 * @file util.c
 * @brief Proofs about src/util.c: checked arithmetic, numbers, names, the
 *        arena and the string builder.
 */
#include "proof.h"

#include <stdio.h>
#include <unistd.h>

/* The process ends there: nothing after it is to be looked at. */
#define _exit(status) ASSUME(0)
#define vsnprintf(b, sz, f, ap) 0

static void *copy(void *to, const void *from, size_t n);
#define memcpy(to, from, n) copy(to, from, n)

#include "../src/util.c"

options opt;
const char *arg0 = "zash";
int cur_lineno;
varscope *var_scope;
redirsave *redir_top;
input_src *input;

void check_checked_math(void) {
    size_t a = nondet_size_t();
    size_t b = nondet_size_t();
    size_t res = 0;

    if (!ckd_add(&res, a, b))
        PROVE(res >= a && res >= b, "ckd_add did not wrap");
    if (!ckd_sub(&res, a, b))
        PROVE(a >= b && res <= a, "ckd_sub did not underflow");
    /* Against a wider product: symbolic division is hard for the solver. */
    uint16_t x = (uint16_t)a;
    uint16_t y = (uint16_t)b;
    uint16_t prod = 0;
    if (!ckd_mul(&prod, x, y))
        PROVE((uint32_t)prod == (uint32_t)x * (uint32_t)y,
              "ckd_mul exact without wrap");
    REACH("the end");
}

static void fmt_int_one(intmax_t v) {
    char buf[INT_BUFSZ];
    char *s = fmt_int(v, buf);
    PROVE(s >= buf && s < buf + INT_BUFSZ, "fmt_int points into the buffer");
    size_t len = strlen(s);
    PROVE(len >= 1 && (size_t)(s - buf) + len < INT_BUFSZ,
          "fmt_int ends its text inside the buffer");
}

/* The extremes and the edges of the sign. */
void check_fmt_int(void) {
    fmt_int_one(0);
    fmt_int_one(1);
    fmt_int_one(-1);
    fmt_int_one(INTMAX_MIN);
    fmt_int_one(INTMAX_MAX);
    REACH("the end");
}

void check_is_name(void) {
    char s[8];
    any_string(s, sizeof s);
    size_t n = name_len(s);
    PROVE(n <= strlen(s), "name_len stays in the string");
    PROVE(is_name(s) == (n > 0 && s[n] == '\0'),
          "is_name agrees with name_len");
    REACH("the end");
}

/**
 * @brief memcpy() for these proofs: a whole copy of a symbolic length is
 *        hard for the solver.
 *
 * With `witness` set only that one byte is copied.  It stands for each of
 * them: the proof picks it freely and looks at no other.  What comes from
 * `whole` is copied in full all the same.
 */
static bool one_byte;
static const void *whole;
static size_t witness;

static void *copy(void *to, const void *from, size_t n) {
    char *t = to;
    const char *f = from;
    if (one_byte && from != whole) {
        PROVE(!n || holds(from, n), "memcpy() may read its source");
        PROVE(!n || holds(to, n), "memcpy() may write its target");
        if (witness < n)
            t[witness] = f[witness];
        return to;
    }
    for (size_t i = 0; i < n; i++)
        t[i] = f[i];
    return to;
}

/* ---- arena ------------------------------------------------------------ */

/** @brief Do two blocks share a byte? */
static bool overlap(const char *p, size_t n, const char *q, size_t m) {
    return SAME_OBJECT(p, q) && OFFSET(p) < OFFSET(q) + m &&
           OFFSET(q) < OFFSET(p) + n;
}

/** @brief Is the arena in order: its free bytes at the end of its chunk? */
static bool sound(const arena *a) {
    return a->head && SAME_OBJECT(a->head, a->next) &&
           SAME_OBJECT(a->head, a->end) && a->end == a->head->end &&
           OFFSET(a->next) >= sizeof(arena_chunk) &&
           OFFSET(a->next) % ARENA_ALIGN == 0 && a->next <= a->end &&
           OFFSET(a->end) <= OBJECT_SIZE(a->head);
}

/* Three blocks of any size, SIZE_MAX included, starting from an empty arena. */
void check_arena_alloc(void) {
    arena a = {.refs = 1};
    char *p[3];
    size_t n[3];
    for (int i = 0; i < 3; i++) {
        n[i] = nondet_size_t();
        p[i] = arena_alloc(&a, n[i]);
        PROVE(OFFSET(p[i]) % ARENA_ALIGN == 0, "aligned");
        PROVE(holds(p[i], n[i]), "all of it can be written");
        PROVE(sound(&a), "the arena stays in order");
        for (int j = 0; j < i; j++)
            PROVE(!overlap(p[j], n[j], p[i], n[i]), "blocks do not overlap");
    }
    REACH("three blocks");
    if (a.head->prev)
        REACH("a second chunk");
}

/* Released memory is used again, and what is older than the mark stays. */
void check_arena_release(void) {
    arena a = {.refs = 1};
    size_t kept = nondet_size_t();
    size_t gone = nondet_size_t();
    size_t next = nondet_size_t();
    char *k = arena_alloc(&a, kept);
    arena_marker m = arena_mark(&a);
    (void)arena_alloc(&a, gone);
    bool grew = a.head != m.chunk;
    arena_release(&a, m);
    PROVE(a.head == m.chunk && a.next == m.next, "back at the mark");
    PROVE(sound(&a), "the arena stays in order");
    PROVE(holds(k, kept), "the older block is still there");
    char *p = arena_alloc(&a, next);
    PROVE(holds(p, next), "all of it can be written");
    PROVE(!overlap(k, kept, p, next), "the older block is left alone");
    PROVE(sound(&a), "the arena stays in order");
    REACH("the end");
    if (grew && a.head != m.chunk && !a.spare)
        REACH("the spare chunk again");
}

void check_arena_grow(void) {
    arena a = {.refs = 1};
    size_t oldn = nondet_size_t();
    size_t newn = nondet_size_t();
    one_byte = true;
    witness = nondet_size_t();
    ASSUME(newn >= oldn && witness < oldn);
    char *p = arena_alloc(&a, oldn);
    p[witness] = 'x';
    if (nondet_bool())
        (void)arena_alloc(&a, 8); /* p is no longer the last block */
    char *q = arena_grow(&a, p, oldn, newn);
    PROVE(holds(q, newn), "all of it can be written");
    PROVE(q[witness] == 'x', "the bytes are kept");
    PROVE(sound(&a), "the arena stays in order");
    if (q == p)
        REACH("in place");
    else
        REACH("moved");
}

/* A block of no bytes has the address the next one will have. */
void check_arena_grow_empty(void) {
    arena a = {.refs = 1};
    size_t newn = nondet_size_t();
    char *p = arena_alloc(&a, 0);
    char *q = arena_grow(&a, p, 0, newn);
    PROVE(holds(q, newn), "all of it can be written");
    PROVE(sound(&a), "the arena stays in order");
    REACH("the end");
}

/* ---- string builder ---------------------------------------------------- */

static bool sb_sound(const strbuf *b) {
    return b->len <= b->cap && (!b->cap || holds(b->s, b->cap));
}

/* A builder of any size, and any request: also one that wraps. */
void check_sb_reserve(void) {
    arena a = {.refs = 1};
    strbuf b;
    sb_init(&b, &a);
    one_byte = true;
    witness = nondet_size_t();
    sb_reserve(&b, nondet_size_t());
    PROVE(sb_sound(&b), "the builder is in order");
    size_t len = nondet_size_t();
    ASSUME(len <= b.cap);
    b.len = len;
    size_t extra = nondet_size_t();
    sb_reserve(&b, extra);
    PROVE(sb_sound(&b), "the builder is in order");
    PROVE(b.len == len && b.cap > len && b.cap - len > extra,
          "room for the bytes and a NUL");
    REACH("the end");
}

/* One append to a builder of up to 81 bytes that is in order. */
void check_strbuf(void) {
    arena a = {.refs = 1};
    strbuf b;
    sb_init(&b, &a);
    size_t room = nondet_size_t();
    ASSUME(room <= 80); /* with and without a chunk of its own */
    sb_reserve(&b, room);
    b.len = nondet_size_t();
    ASSUME(b.len <= b.cap);
    size_t len = b.len;
    size_t cap = b.cap;
    one_byte = true;
    witness = nondet_size_t();
    if (witness < len)
        b.s[witness] = 'w';
    if (nondet_bool())
        (void)arena_alloc(&a, 8); /* it has to move when it grows */
    char text[3];
    size_t n = nondet_size_t();
    ASSUME(n <= sizeof text);
    whole = text;
    if (nondet_bool()) {
        n = 1;
        sb_putc(&b, text[0]);
    } else {
        sb_put(&b, text, n);
    }
    const char *s = sb_cstr(&b);
    PROVE(sb_sound(&b) && b.len == len + n, "every byte is counted");
    PROVE(s[b.len] == '\0', "the text ends");
    if (witness < len)
        PROVE(s[witness] == 'w', "the older bytes are kept");
    size_t at = nondet_size_t();
    if (at < n)
        PROVE(s[len + at] == text[at], "the new bytes are in place");
    REACH("the end");
    if (b.cap > cap)
        REACH("it has grown");
}

void check_next_opt(void) {
    char a1[4];
    char a2[4];
    any_string(a1, sizeof a1);
    any_string(a2, sizeof a2);
    char *argv[4] = {"cmd", a1, a2, nullptr};
    int argc = nondet_int();
    ASSUME(argc >= 1 && argc <= 3);

    /* Redirect sh_warn() output to a scratch buffer so no fd write occurs. */
    char wbuf[128];
    out2 = (output){.buf = wbuf, .len = 0, .cap = sizeof wbuf, .fd = -2};

    opt_state st = {.idx = 1};
    int c;
    int steps = 0;
    while ((c = next_opt(argc, argv, &st, "ab:c", "cmd")) > 0) {
        PROVE(c == 'a' || c == 'b' || c == 'c', "valid option letter");
        PROVE(st.idx >= 1 && st.idx <= argc, "idx stays in bounds");
        if (c == 'a')
            REACH("flag a");
        if (c == 'b') {
            PROVE(st.arg != nullptr, "option with ':' sets st.arg");
            REACH("optarg");
        }
        steps++;
        PROVE(steps <= 6, "option loop terminates");
    }
    PROVE(c == 0 || c == -1, "terminal return is 0 or -1");
    PROVE(st.idx >= 1 && st.idx <= argc, "final idx in bounds");
    if (c == 0)
        REACH("done");
    else
        REACH("bad or missing arg");
}

void check_out_quote(void) {
    char s[7];
    any_string(s, sizeof s);
    char buf[40];
    output o = {.buf = buf, .len = 0, .cap = sizeof buf, .fd = -2};
    out_quote(&o, s);
    PROVE(o.len > 0 && o.len <= sizeof buf, "quoted output fits and non-empty");
    size_t slen = strlen(s);
    if (o.len == slen && slen > 0 && buf[0] != '\'') {
        REACH("unquoted");
    } else {
        PROVE(buf[0] == '\'' && buf[o.len - 1] == '\'',
              "quoted output wrapped in single quotes");
        if (slen == 0)
            REACH("empty quoted");
        if (strchr(s, '\''))
            REACH("embedded single quote");
    }
}

void check_out_quote_trace(void) {
    char s[6];
    any_string(s, sizeof s);
    char buf[40];
    output o = {.buf = buf, .len = 0, .cap = sizeof buf, .fd = -2};
    out_quote_trace(&o, s);
    PROVE(o.len > 0 && o.len <= sizeof buf, "trace output fits and non-empty");
    size_t i = nondet_size_t();
    if (i < o.len)
        PROVE(!iscntrl((unsigned char)buf[i]),
              "no raw control byte ever reaches the terminal");
    if (strchr(s, '\n'))
        REACH("named escape");
    else if (strchr(s, '\x1b'))
        REACH("octal escape");
    else
        REACH("plain");
}
