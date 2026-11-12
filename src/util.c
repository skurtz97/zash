/*
 * util.c: heap and arena allocation, buffered output, error reporting.
 */
#include "shell.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <unistd.h>

#include "parser.h"

/* ---- heap ------------------------------------------------------------ */

[[noreturn]] static void out_of_memory(void) {
    static const char msg[] = "zash: out of memory\n";
    (void)!write(2, msg, sizeof msg - 1);
    _exit(2);
}

void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p)
        out_of_memory();
    return p;
}

void *xrealloc(void *p, size_t n) {
    p = realloc(p, n ? n : 1);
    if (!p)
        out_of_memory();
    return p;
}

char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1;
    return memcpy(xmalloc(n), s, n);
}

/* ---- stack depth ----------------------------------------------------- */

uintptr_t stack_base;
size_t stack_budget;

/* Call early in main(): use at most half of the stack the system allows. */
void stack_init(void) {
    constexpr size_t fallback = (size_t)8 << 20;
    constexpr size_t most = (size_t)64 << 20;
    struct rlimit rl;
    size_t limit = fallback;
    if (getrlimit(RLIMIT_STACK, &rl) == 0 && rl.rlim_cur != RLIM_INFINITY &&
        rl.rlim_cur > 0)
        limit = (size_t)rl.rlim_cur;
    if (limit > most)
        limit = most;
    stack_base = (uintptr_t)__builtin_frame_address(0);
    stack_budget = limit / 2;
}

/* ---- arenas ---------------------------------------------------------- */

constexpr size_t ARENA_ALIGN = 8;
constexpr size_t ARENA_CHUNK = 4096;

struct arena_chunk {
    struct arena_chunk *prev;
    char *end;
};

struct arena scratch;

static size_t align_up(size_t n) {
    return (n + ARENA_ALIGN - 1) & ~(size_t)(ARENA_ALIGN - 1);
}

/*
 * One released chunk is kept for reuse.  Without it, a loop whose body
 * happens to straddle a chunk boundary would malloc() and free() a chunk
 * on every iteration.
 */
static void arena_drop_chunk(struct arena *a, struct arena_chunk *c) {
    if (!a->spare && c->end - (char *)c == (ptrdiff_t)ARENA_CHUNK)
        a->spare = c;
    else
        free(c);
}

static void arena_add_chunk(struct arena *a, size_t need) {
    size_t size = ARENA_CHUNK - sizeof(struct arena_chunk);
    struct arena_chunk *c;
    if (need <= size && a->spare) {
        c = a->spare;
        a->spare = nullptr;
    } else {
        if (size < need)
            size = need;
        c = xmalloc(sizeof *c + size);
    }
    c->prev = a->head;
    c->end = (char *)(c + 1) + size;
    a->head = c;
    a->next = (char *)(c + 1);
    a->end = c->end;
}

void *arena_alloc(struct arena *a, size_t n) {
    n = align_up(n);
    if ((size_t)(a->end - a->next) < n)
        arena_add_chunk(a, n);
    void *p = a->next;
    a->next += n;
    return p;
}

/* Resize the most recent allocation in place when possible. */
void *arena_grow(struct arena *a, void *p, size_t oldn, size_t newn) {
    size_t olda = align_up(oldn);
    size_t newa = align_up(newn);
    if (p && (char *)p + olda == a->next &&
        newa - olda <= (size_t)(a->end - a->next)) {
        a->next += newa - olda;
        return p;
    }
    void *q = arena_alloc(a, newn);
    if (oldn)
        memcpy(q, p, oldn);
    return q;
}

char *arena_strndup(struct arena *a, const char *s, size_t n) {
    char *p = arena_alloc(a, n + 1);
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

void arena_release(struct arena *a, struct arena_mark m) {
    while (a->head != m.chunk) {
        struct arena_chunk *c = a->head;
        a->head = c->prev;
        arena_drop_chunk(a, c);
    }
    a->next = m.next;
    a->end = a->head ? a->head->end : nullptr;
}

struct arena *arena_new(void) {
    struct arena *a = xmalloc(sizeof *a);
    *a = (struct arena){.refs = 1};
    return a;
}

/* Empty the arena but keep its first chunk for reuse. */
void arena_reset(struct arena *a) {
    if (!a->head)
        return;
    while (a->head->prev) {
        struct arena_chunk *c = a->head;
        a->head = c->prev;
        arena_drop_chunk(a, c);
    }
    a->next = (char *)(a->head + 1);
    a->end = a->head->end;
}

void arena_unref(struct arena *a) {
    if (--a->refs > 0)
        return;
    arena_release(a, (struct arena_mark){nullptr, nullptr});
    free(a->spare);
    free(a);
}

/* ---- string builder -------------------------------------------------- */

/* Make room for `extra` more bytes plus a terminating NUL. */
void sb_reserve(struct strbuf *b, size_t extra) {
    size_t need = b->len + extra + 1;
    if (need <= b->cap)
        return;
    size_t cap = b->cap ? b->cap * 2 : 32;
    if (cap < need)
        cap = need;
    b->s = arena_grow(b->a, b->s, b->cap, cap);
    b->cap = cap;
}

void sb_put(struct strbuf *b, const char *s, size_t n) {
    if (!n)
        return; /* `s` may be null: memcpy(p, nullptr, 0) is undefined */
    sb_reserve(b, n);
    memcpy(b->s + b->len, s, n);
    b->len += n;
}

void sb_puts(struct strbuf *b, const char *s) {
    sb_put(b, s, strlen(s));
}

/* ---- output ---------------------------------------------------------- */

static char out1_buf[4096];
static char out2_buf[512];

struct output out1 = {out1_buf, 0, sizeof out1_buf, 1, 0};
struct output out2 = {out2_buf, 0, sizeof out2_buf, 2, 0};

void out_flush(struct output *o) {
    if (o->fd == OUT_MEM)
        return;
    const char *p = o->buf;
    size_t left = o->len;
    o->len = 0;
    while (left) {
        ssize_t n = write(o->fd, p, left);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (!o->err)
                o->err = errno;
            return;
        }
        p += n;
        left -= (size_t)n;
    }
}

void out_write(struct output *o, const char *s, size_t n) {
    if (!n)
        return;
    if (o->fd == OUT_MEM) {
        if (o->cap - o->len < n) {
            size_t cap = o->cap ? o->cap * 2 : 256;
            if (cap < o->len + n)
                cap = o->len + n;
            o->buf = xrealloc(o->buf, cap);
            o->cap = cap;
        }
    } else if (o->cap - o->len < n) {
        out_flush(o);
        if (n >= o->cap) { /* too big to buffer: write it straight out */
            struct output direct = {(char *)s, n, n, o->fd, o->err};
            out_flush(&direct);
            o->err = direct.err;
            return;
        }
    }
    memcpy(o->buf + o->len, s, n);
    o->len += n;
}

void out_puts(struct output *o, const char *s) {
    out_write(o, s, strlen(s));
}

static void out_vprintf(struct output *o, const char *fmt, va_list ap) {
    char small[256];
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(small, sizeof small, fmt, ap);
    if (n < 0) {
        va_end(ap2);
        return;
    }
    if ((size_t)n < sizeof small) {
        out_write(o, small, (size_t)n);
    } else {
        char *big = xmalloc((size_t)n + 1);
        vsnprintf(big, (size_t)n + 1, fmt, ap2);
        out_write(o, big, (size_t)n);
        free(big);
    }
    va_end(ap2);
}

void out_printf(struct output *o, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    out_vprintf(o, fmt, ap);
    va_end(ap);
}

/* Write `s` so that the shell would read it back as one word. */
void out_quote(struct output *o, const char *s) {
    const char *p = s;
    while (isalnum((unsigned char)*p) || (*p && strchr("_/.-+,:=@%", *p)))
        p++;
    if (*s && !*p) {
        out_puts(o, s);
        return;
    }
    out_putc(o, '\'');
    for (; *s; s++) {
        if (*s == '\'')
            out_puts(o, "'\\''");
        else
            out_putc(o, *s);
    }
    out_putc(o, '\'');
}

void flush_all(void) {
    out_flush(&out1);
    out_flush(&out2);
}

/* ---- errors ---------------------------------------------------------- */

struct jmploc *exc_handler;
int exc_code;
int exitstatus;

void exc_raise(int exc) {
    if (!exc_handler)
        exit_shell(exitstatus);
    exc_code = exc;
    longjmp(exc_handler->buf, exc);
}

static void vwarn(const char *fmt, va_list ap) {
    out_flush(&out1);
    out_puts(&out2, arg0 ? arg0 : "zash");
    if (!opt.interactive && cur_lineno > 0)
        out_printf(&out2, ": line %d", cur_lineno);
    out_puts(&out2, ": ");
    out_vprintf(&out2, fmt, ap);
    out_putc(&out2, '\n');
    out_flush(&out2);
}

void sh_warn(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vwarn(fmt, ap);
    va_end(ap);
}

/*
 * Report an error that aborts the current command.  A non-interactive shell
 * exits; an interactive one returns to the prompt.
 */
void sh_error(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vwarn(fmt, ap);
    va_end(ap);
    exitstatus = 2;
    exc_raise(EXC_ERROR);
}

/* ---- miscellany ------------------------------------------------------ */

size_t name_len(const char *s) {
    const char *p = s;
    if (!isalpha((unsigned char)*p) && *p != '_')
        return 0;
    while (isalnum((unsigned char)*p) || *p == '_')
        p++;
    return (size_t)(p - s);
}

bool is_name(const char *s) {
    size_t n = name_len(s);
    return n && !s[n];
}

bool parse_long(const char *s, long *out) {
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (end == s || *end || errno)
        return false;
    *out = v;
    return true;
}

/* snprintf("%jd") costs more than the arithmetic it reports. */
char *fmt_int(intmax_t v, char buf[static INT_BUFSZ]) {
    char *p = buf + INT_BUFSZ - 1;
    uintmax_t u = v < 0 ? -(uintmax_t)v : (uintmax_t)v;
    *p = '\0';
    do {
        *--p = (char)('0' + u % 10);
        u /= 10;
    } while (u);
    if (v < 0)
        *--p = '-';
    return p;
}
