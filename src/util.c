/**
 * @file util.c
 * @brief Heap and arena allocation, string building, buffered output, error
 * reporting and a few small helpers used everywhere.
 */
#include "shell.h"

#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "exec.h"
#include "expand.h"
#include "var.h"
#include "parser.h"
#include "charset.h"

/* ---- heap ------------------------------------------------------------ */

/**
 * @brief Report that memory has run out and end the process.
 *
 * Uses write() directly: buffered output could itself need memory.
 */
[[noreturn]] static void out_of_memory(void) {
    static const char msg[] = "zash: out of memory\n";
    (void)!write(2, msg, sizeof msg - 1);
    _exit(2);
}

/**
 * @brief Allocate memory. Never returns nullptr.
 * @param n Bytes wanted (0 is treated as 1).
 * @return The block.  The shell exits if memory is exhausted.
 */
void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p)
        out_of_memory();
    return p;
}

/**
 * @brief Resize a heap block. Never returns nullptr.
 * @param p Block from xmalloc(), or nullptr.
 * @param n New size in bytes.
 * @return The resized block.  The shell exits if memory is exhausted.
 */
void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    if (!q)
        out_of_memory();
    return q;
}

/**
 * @brief Grow a heap array geometrically with overflow checks.
 * @param p       Current buffer, or nullptr.
 * @param cap     Current element capacity; updated on return.
 * @param need    Minimum element count required.
 * @param elem    Size of one element in bytes.
 * @param min_cap Initial capacity when `*cap` is 0.
 * @return The resized array. The shell exits if memory is exhausted.
 */
void *xarray_grow(void *p, size_t *cap, size_t need, size_t elem,
                  size_t min_cap) {
    if (need <= *cap)
        return p;
    size_t ncap = *cap ? *cap : (min_cap ? min_cap : 1);
    while (ncap < need) {
        if (ckd_mul(&ncap, ncap, (size_t)2))
            out_of_memory();
    }
    size_t bytes = 0;
    if (ckd_mul(&bytes, ncap, elem))
        out_of_memory();
    p = xrealloc(p, bytes);
    *cap = ncap;
    return p;
}

/**
 * @brief Copy a string to the heap.
 * @param s NUL-terminated string.
 * @return A copy the caller frees.
 */
char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1;
    return memcpy(xmalloc(n), s, n);
}

/* ---- stack depth ----------------------------------------------------- */

/**
 * @brief Address of a local variable in main(): where the stack starts.
 */
uintptr_t stack_base;
size_t stack_budget;

/**
 * @brief Record where the stack starts and how much of it may be used.
 *
 * Call early in main().  The budget is half of the stack the system allows
 * (sys_stack_size(): RLIMIT_STACK, and on z/OS also MEMLIMIT and LE's
 * STACK64), capped at 32 MB, so that the "nested too deeply" error is
 * raised long before the real limit.  Where nothing bounds the stack, 8 MB
 * is assumed.
 */
void stack_init(void) {
    const size_t fallback = (size_t)8 << 20;
    const size_t most = (size_t)64 << 20;
    size_t limit = sys_stack_size();
    if (!limit)
        limit = fallback;
    if (limit > most)
        limit = most;
    stack_base = (uintptr_t)__builtin_frame_address(0);
    stack_budget = limit / 2;
}

/* ---- arenas ---------------------------------------------------------- */

/**
 * @brief Alignment of every arena allocation.
 */
static constexpr size_t ARENA_ALIGN = 8;
/**
 * @brief Size of an ordinary arena chunk, header included.
 */
static constexpr size_t ARENA_CHUNK = 4096;
/**
 * @brief Size of the first chunk of arena_new_small(), header included.
 */
static constexpr size_t ARENA_SMALL = 512;

/**
 * @brief Header of one block of arena memory. The usable bytes follow it.
 */
typedef struct arena_chunk {
    struct arena_chunk *prev;
    char *end;
} arena_chunk;

/**
 * @brief The scratch arena: per-command temporaries, used as a stack.
 */
arena scratch;

/**
 * @brief Round a size up to the arena alignment.
 */
static size_t align_up(size_t n) {
    return (n + ARENA_ALIGN - 1) & ~(ARENA_ALIGN - 1);
}

/** @brief How many released chunks an arena keeps: a recursive function goes
 *         up and down over several. */
static constexpr int ARENA_SPARES = 8;

/**
 * @brief Release a chunk the arena no longer needs.
 *
 * A few ordinary-sized chunks are kept in `a->spare` instead of being freed.
 * Without it, a loop whose body happens to straddle a chunk boundary would
 * malloc() and free() a chunk on every iteration.
 *
 * @param a The arena.
 * @param c The chunk, already unlinked from the arena.
 */
static void arena_drop_chunk(arena *a, arena_chunk *c) {
    if (a->nspare < ARENA_SPARES && c->end - (char *)c == ARENA_CHUNK) {
        c->prev = a->spare;
        a->spare = c;
        a->nspare++;
    } else {
        free(c);
    }
}

/**
 * @brief Start a new chunk with room for at least `need` bytes.
 *
 * Not inline: arena_alloc() is called for nearly every command and seldom
 * gets here, and the malloc() call would cost each caller its registers.
 *
 * @param a    The arena.
 * @param need Bytes the caller is about to allocate.
 */
static NOINLINE void arena_add_chunk(arena *a, size_t need) {
    size_t size = ARENA_CHUNK - sizeof(arena_chunk);
    arena_chunk *c;
    if (need > SIZE_MAX / 2) /* sizeof *c + size must not wrap */
        out_of_memory();
    if (need <= size && a->spare) {
        c = a->spare;
        a->spare = c->prev;
        a->nspare--;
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

/**
 * @brief Allocate from an arena.
 *
 * This is a pointer bump in the common case.  Memory is not freed
 * individually: it goes away with arena_release(), arena_reset() or
 * arena_unref().
 *
 * @param a The arena.
 * @param n Bytes wanted.
 * @return Uninitialised memory aligned for any object.
 */
void *arena_alloc(arena *a, size_t n) {
    if (n > SIZE_MAX / 2) /* align_up() must not wrap */
        out_of_memory();
    n = align_up(n);
    if (!a->head || (size_t)(a->end - a->next) < n)
        arena_add_chunk(a, n);
    void *p = a->next;
    a->next += n;
    return p;
}

/* ---- the block pool --------------------------------------------------- */

/* Blocks for what outlives a command and is then replaced or dropped:
 * variables' text, scopes' save records, positional parameters.  They are
 * cut from an arena in five sizes and go back to a free list, so that a
 * running script does not call malloc() for them. */
static constexpr size_t POOL_MIN = 32;
static constexpr size_t POOL_MAX = 512;

typedef struct pool_block {
    struct pool_block *next;
} pool_block;

static arena pool_arena;
static pool_block *pool_free[5]; /* 32, 64, 128, 256, 512 */

/* The sanitizer cannot see a block of a pool used after it is put back. */
#ifdef __has_feature
#define POOL_OFF __has_feature(address_sanitizer)
#else
#define POOL_OFF 0
#endif

/** @brief Which free list holds blocks of at least `n` bytes. */
static size_t pool_class(size_t n) {
    size_t k = 0;
    while (POOL_MIN << k < n)
        k++;
    return k;
}

/**
 * @brief Get a block that lives until pool_put().
 * @param n   Bytes wanted.
 * @param cap Gets the size of the block: pool_put() wants it back.
 */
UNITY_STATIC void *pool_get(size_t n, size_t *cap) {
    if (POOL_OFF || n > POOL_MAX) {
        *cap = n;
        return xmalloc(n);
    }
    size_t k = pool_class(n);
    *cap = POOL_MIN << k;
    pool_block *b = pool_free[k];
    if (!b)
        return arena_alloc(&pool_arena, *cap);
    pool_free[k] = b->next;
    return b;
}

/** @brief Give back a block of `cap` bytes from pool_get(). */
UNITY_STATIC void pool_put(void *p, size_t cap) {
    if (POOL_OFF || cap > POOL_MAX) {
        free(p);
        return;
    }
    if (!p)
        return;
    pool_block *b = p;
    size_t k = pool_class(cap);
    b->next = pool_free[k];
    pool_free[k] = b;
}
#undef POOL_OFF

/**
 * @brief Resize an arena allocation.
 *
 * If `p` is the most recent allocation and the chunk has room, it grows in
 * place. This is what makes appending to a strbuf cheap.  Otherwise a new
 * block is allocated and the old contents copied.
 *
 * @param a    The arena.
 * @param p    Existing block, or nullptr.
 * @param oldn Its size.
 * @param newn Size wanted.
 * @return The block, possibly moved.
 * @pre `newn >= oldn`: this grows a block, it never shrinks one.
 */
UNITY_STATIC void *arena_grow(arena *a, void *p, size_t oldn, size_t newn) {
    assert(newn >= oldn);
    if (newn > SIZE_MAX / 2) /* align_up() must not wrap */
        out_of_memory();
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

/**
 * @brief Copy `n` bytes of a string into an arena and NUL-terminate the copy.
 * @param a The arena.
 * @param s Source bytes.
 * @param n How many to copy.
 * @return The copy.
 */
char *arena_strndup(arena *a, const char *s, size_t n) {
    char *p = arena_alloc(a, n + 1);
    if (n)
        simd_copy(p, s, n);
    p[n] = '\0';
    return p;
}

/**
 * @brief Free everything allocated since a mark was taken.
 *
 * This is how `scratch` works as a stack: take arena_mark(), allocate
 * freely, release.
 *
 * @param a The arena.
 * @param m A mark from arena_mark() on the same arena.
 */
UNITY_STATIC void arena_release(arena *a, arena_marker m) {
    while (a->head != m.chunk) {
        arena_chunk *c = a->head;
        a->head = c->prev;
        arena_drop_chunk(a, c);
    }
    a->next = m.next;
    a->end = a->head ? a->head->end : nullptr;
}

/**
 * @brief Create an empty arena with one reference.
 * @return The arena. Drop it with arena_unref().
 */
arena *arena_new(void) {
    arena *a = xmalloc(sizeof *a);
    *a = (arena){.refs = 1};
    return a;
}

/**
 * @brief Create an empty arena with one reference and a first chunk of 512
 *        bytes, for a small tree that is kept: most commands parse to a few
 *        hundred bytes.  A bigger tree goes on in ordinary chunks.
 *
 * Not for a script's parse arena: a loop's tree split over two chunks
 * cost 1.3% of a function-call loop on z/OS.
 *
 * @return The arena. Drop it with arena_unref().
 */
UNITY_STATIC arena *arena_new_small(void) {
    arena *a = arena_new();
    arena_chunk *c = xmalloc(ARENA_SMALL);
    *c = (arena_chunk){nullptr, (char *)c + ARENA_SMALL};
    a->head = c;
    a->next = (char *)(c + 1);
    a->end = c->end;
    return a;
}

/**
 * @brief Empty an arena but keep its first chunk for reuse.
 * @param a The arena.
 */
void arena_reset(arena *a) {
    if (!a->head)
        return;
    while (a->head->prev) {
        arena_chunk *c = a->head;
        a->head = c->prev;
        arena_drop_chunk(a, c);
    }
    a->next = (char *)(a->head + 1);
    a->end = a->head->end;
}

/**
 * @brief Drop a reference to an arena and free it when none remain.
 *
 * Parse trees are reference counted this way: a function definition takes
 * a reference to the arena that holds its body.
 *
 * @param a The arena.
 */
void arena_unref(arena *a) {
    if (--a->refs > 0)
        return;
    arena_release(a, (arena_marker){nullptr, nullptr});
    while (a->spare) {
        arena_chunk *c = a->spare;
        a->spare = c->prev;
        free(c);
    }
    free(a);
}

/* ---- string builder -------------------------------------------------- */

/** @brief Size of a string builder's first block; a multiple of 8. */
static constexpr int SB_FIRST = 32;

/**
 * @brief sb_reserve() when the first block will not do.  Apart from it, so
 *        that the usual path saves no registers.
 */
static NOINLINE void sb_grow(strbuf *b, size_t extra) {
    /* A size_t 1: with an int the compiler adds in 65 bits. */
    size_t need;
    if (ckd_add(&need, b->len, extra) || ckd_add(&need, need, (size_t)1))
        out_of_memory();
    size_t cap = SB_FIRST;
    if (b->cap && ckd_mul(&cap, b->cap, (size_t)2))
        cap = need;
    if (cap < need)
        cap = need;
    /* A new builder takes its first block directly. */
    b->s = b->s ? arena_grow(b->a, b->s, b->cap, cap) : arena_alloc(b->a, cap);
    b->cap = cap;
}

/**
 * @brief Make room in a string builder.
 * @param b     The builder.
 * @param extra Bytes about to be appended. Room for a NUL is added.
 */
void sb_reserve(strbuf *b, size_t extra) {
    /* len never passes cap, so this cannot wrap. */
    if (extra < b->cap - b->len)
        return;
    /* A new builder's first bytes: most never need more than these. */
    if (!b->cap && extra < SB_FIRST && b->a->head &&
        b->a->end - b->a->next >= SB_FIRST) {
        b->s = b->a->next;
        b->a->next += SB_FIRST;
        b->cap = SB_FIRST;
        return;
    }
    sb_grow(b, extra);
}

/**
 * @brief sb_put() when the builder has to grow.
 */
void sb_put_slow(strbuf *b, const char *s, size_t n) {
    sb_reserve(b, n);
    memcpy(b->s + b->len, s, n);
    b->len += n;
}

/**
 * @brief Append a NUL-terminated string to a string builder.
 * @param b The builder.
 * @param s The string.
 */
void sb_puts(strbuf *b, const char *s) {
    sb_put(b, s, strlen(s));
}

/* ---- output ---------------------------------------------------------- */

static char out1_buf[4096];
static char out2_buf[512];

/**
 * @brief Where builtins write their output. Normally descriptor 1.
 */
output out1 = {out1_buf, 0, sizeof out1_buf, 1, 0};
/**
 * @brief Where messages and prompts go. Normally descriptor 2.
 */
output out2 = {out2_buf, 0, sizeof out2_buf, 2, 0};

/**
 * @brief Write out whatever an output has buffered.
 *
 * A write error is remembered in `o->err` (the first one wins) rather than
 * reported here. The caller decides whether it matters.  Does nothing for
 * an in-memory output, and drops the bytes of an #OUT_NULL one.
 *
 * @param o The output.
 */
void out_flush(output *o) {
    if (o->fd == OUT_MEM)
        return;
    if (o->fd == OUT_NULL) {
        o->len = 0;
        return;
    }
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

/**
 * @brief Append bytes to an output.
 *
 * For an in-memory output (`fd == OUT_MEM`) the heap buffer grows.  For a
 * descriptor the bytes are buffered, and a block larger than the buffer is
 * written directly.
 *
 * @param o The output.
 * @param s Bytes to write.
 * @param n How many.
 */
void out_write(output *o, const char *s, size_t n) {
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
            output direct = {(char *)s, n, n, o->fd, o->err};
            out_flush(&direct);
            o->err = direct.err;
            return;
        }
    }
    memcpy(o->buf + o->len, s, n);
    o->len += n;
}

/**
 * @brief Append a NUL-terminated string to an output.
 * @param o The output.
 * @param s The string.
 */
void out_puts(output *o, const char *s) {
    out_write(o, s, strlen(s));
}

/**
 * @brief Formatted output to an output, `vprintf` style.
 * @param o   The output.
 * @param fmt printf() format.
 * @param ap  Arguments.
 */
static void out_vprintf(output *o, const char *fmt, va_list ap) {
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

/**
 * @brief Formatted output to an output, `printf` style.
 * @param o   The output.
 * @param fmt printf() format.
 */
void out_printf(output *o, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    out_vprintf(o, fmt, ap);
    va_end(ap);
}

/**
 * @brief Write a string so that the shell would read it back as one word.
 *
 * Text made only of safe characters is written as is. Anything else is
 * wrapped in single quotes.
 *
 * @param o The output.
 * @param s The string.
 */
UNITY_STATIC void out_quote(output *o, const char *s) {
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

/**
 * @brief Write a word for `set -x`: as out_quote(), but a word holding a
 * control character is written as `$'...'` with that character escaped.
 *
 * A trace goes to the terminal, and the words in it can come from file
 * names or other data, so an escape sequence among them would otherwise
 * reach the terminal and act on it.  The listings (`set`, `export -p`,
 * `alias`, `trap`) use it only on a terminal (out_quote_listing()):
 * otherwise they are input for other shells, and not every shell reads
 * `$'...'`.
 *
 * @param o The output.
 * @param s The string.
 */
UNITY_STATIC void out_quote_trace(output *o, const char *s) {
    const char *p = s;
    while (*p && !iscntrl((unsigned char)*p))
        p++;
    if (!*p) {
        out_quote(o, s);
        return;
    }
    static const char named[] = "\a\b\f\n\r\t\v";
    static const char letters[] = "abfnrtv";
    out_puts(o, "$'");
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        const char *n = c ? strchr(named, c) : nullptr;
        if (n) {
            out_putc(o, '\\');
            out_putc(o, letters[n - named]);
        } else if (c == '\\' || c == '\'') {
            out_putc(o, '\\');
            out_putc(o, (char)c);
        } else if (iscntrl(c)) {
            out_putc(o, '\\');
            out_putc(o, (char)('0' + ((c >> 6) & 7u)));
            out_putc(o, (char)('0' + ((c >> 3) & 7u)));
            out_putc(o, (char)('0' + (c & 7u)));
        } else {
            out_putc(o, (char)c);
        }
    }
    out_putc(o, '\'');
}

/** @brief Does a string hold a control character? */
static bool has_control(const char *s) {
    for (; *s; s++) {
        if (iscntrl((unsigned char)*s))
            return true;
    }
    return false;
}

/**
 * @brief Write a value for a listing (`set`, `export -p`, `alias`, `trap`).
 *
 * As out_quote(), which any POSIX shell reads back, unless the value holds
 * a control character and the listing is going to a terminal: then as
 * out_quote_trace(), `$'...'` with the character escaped, so that a value
 * cannot drive the terminal of the person reading it (set the title, clear
 * or rewrite the screen, write the clipboard).  Captured or redirected, a
 * listing is input for another shell, the z/OS /bin/sh among them, which
 * has no `$'...'`; there the bytes stay as they are.  The terminal check is
 * made only for a value that needs it.
 *
 * @param o The output.
 * @param s The value.
 */
void out_quote_listing(output *o, const char *s) {
    if (o->fd >= 0 && has_control(s) && isatty(o->fd))
        out_quote_trace(o, s);
    else
        out_quote(o, s);
}

/**
 * @brief Write a value for a person to read (`type`, `command -V`).
 *
 * As it is, unless it holds a control character and is going to a
 * terminal: then as out_quote_trace(), as out_quote_listing() does.
 *
 * @param o The output.
 * @param s The value.
 */
UNITY_STATIC void out_shown_listing(output *o, const char *s) {
    if (o->fd >= 0 && has_control(s) && isatty(o->fd))
        out_quote_trace(o, s);
    else
        out_puts(o, s);
}

/**
 * @brief Write bytes with each control character shown as `^X`.
 *
 * For diagnostics, whose text comes partly from data (a command or file
 * name, $0): a name holding an escape sequence would otherwise act on the
 * terminal, or on whoever reads the log later.  `^X` is how the line
 * editor and completion list show such a byte.
 *
 * @param o The output.
 * @param s The bytes.
 * @param n How many.
 */
UNITY_STATIC void out_shown(output *o, const char *s, size_t n) {
    size_t run = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!iscntrl(c))
            continue;
        out_write(o, s + run, i - run);
        out_putc(o, '^');
        out_putc(o, (char)((unsigned)c ^ 0x40u));
        run = i + 1;
    }
    out_write(o, s + run, n - run);
}

/**
 * @brief Flush standard output and standard error.
 *
 * Called before anything that creates a process or replaces the shell, so
 * that buffered text is not lost or written twice.
 */
void flush_all(void) {
    out_flush(&out1);
    out_flush(&out2);
}

/* ---- errors ---------------------------------------------------------- */

/**
 * @brief Where exc_raise() jumps to: the innermost active handler.
 */
jmploc *exc_handler;
int exc_code;
/**
 * @brief `$?`: exit status of the last command.
 */
int exitstatus;

/*
 * Restore what exc_raise() unwinds.  Defined here, next to the jump, because
 * they reach into the arenas, scopes and inputs that modules own.
 */

/**
 * @brief Record the state an exception handler must put back.
 */
static void unwind_save(unwind *u) {
    u->scope = var_scope;
    u->redir = redir_top;
    u->input = input;
    u->err_fd = out2.fd;
}

/**
 * @brief Undo redirections, variable scopes and inputs back to a saved state,
 *        and send diagnostics to the descriptor they went to then.
 */
static void unwind_restore(const unwind *u) {
    arith_unwind();
    redir_unwind(u->redir);
    scope_unwind(u->scope);
    input_unwind(u->input);
    if (out2.fd != u->err_fd) {
        out_flush(&out2);
        out2.fd = u->err_fd;
    }
}

/**
 * @brief Arm a handler: capture the state to restore and make it innermost.
 *
 * Follow with setjmp(jl->buf) in the same frame.
 *
 * @param jl The handler.
 */
void exc_catch(jmploc *jl) {
    unwind_save(&jl->u);
    exc_handler = jl;
}

/**
 * @brief Raise a shell exception.
 *
 * The handler's recorded state is put back first, while the frames that own
 * it are still alive: after longjmp() they are gone, and walking the chains
 * through them would read dead stack (C11 7.13.2.1).  Control then passes to
 * the innermost handler installed in #exc_handler.  With no handler the shell
 * exits.
 *
 * @param exc EXC_ERROR or EXC_EXIT.
 */
UNITY_STATIC void exc_raise(int exc) {
    if (!exc_handler)
        exit_shell(exitstatus);
    exc_code = exc;
    unwind_restore(&exc_handler->u);
    longjmp(exc_handler->buf, exc);
}

/**
 * @brief Derive a message number from a message's format string.
 *
 * `set -o msgid` puts an identifier such as `ZSH4711E` in front of every
 * diagnostic, which is what automation and SYSLOG filters on z/OS key
 * on.  The number is a hash of the format string, so no table has to be
 * kept in step with the messages. It changes only if the wording does.
 * Characters are hashed by their position in the portable character set
 * (not by code point), so ASCII and EBCDIC builds give the same number.
 *
 * @param fmt The printf() format of the message.
 * @return A number from 1000 to 9999.
 */
static unsigned message_number(const char *fmt) {
    static const char alphabet[] =
        " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`"
        "abcdefghijklmnopqrstuvwxyz{|}~";
    unsigned h = 2166136261u;
    for (; *fmt; fmt++) {
        const char *at = strchr(alphabet, *fmt);
        h = (h ^ (at ? (unsigned)(at - alphabet) + 1 : 0)) * 16777619u;
    }
    return 1000 + h % 9000;
}

/**
 * @brief Print a message on standard error, prefixed with the shell's name and,
 * in a script, the current line number.
 * @param fmt      printf() format.
 * @param ap       Arguments.
 * @param severity 'W' for a warning, 'E' for an error.
 */
/*
 * Bounds on a diagnostic.  A message can land in a pipe that the shell
 * itself drains only later (`x=$(cmd 2>&1)`, a pipeline stage that could
 * not start), and a message bigger than the pipe would block the shell
 * for good.  With every part bounded a message stays under 4 KiB, the
 * PIPE_BUF of Linux (z/OS: 16 KiB), which an empty pipe always takes in
 * one write.  A longer message keeps its start and its end, which is
 * where "not found" and the reason are.  The bounds count bytes as they
 * are shown: a control character takes two (out_shown()).
 */
static constexpr size_t WARN_NAME_MAX = 512;
static constexpr size_t WARN_TEXT_MAX = 3072;
static constexpr size_t WARN_TEXT_HEAD = 2048;
static constexpr size_t WARN_TEXT_TAIL = 1000;

/**
 * @brief How many bytes out_shown() writes for `n` bytes of `s`.
 */
static size_t shown_width(const char *s, size_t n) {
    size_t w = n;
    for (size_t i = 0; i < n; i++)
        w += iscntrl((unsigned char)s[i]) != 0;
    return w;
}

/**
 * @brief The longest start of `s` that out_shown() writes in `budget` bytes.
 * @return Its length in bytes of `s`.
 */
static size_t shown_head(const char *s, size_t n, size_t budget) {
    size_t i = 0;
    for (size_t w = 0; i < n; i++) {
        w += iscntrl((unsigned char)s[i]) ? 2 : 1;
        if (w > budget)
            break;
    }
    return i;
}

/**
 * @brief The longest end of `s` that out_shown() writes in `budget` bytes.
 * @return Its length in bytes of `s`.
 */
static size_t shown_tail(const char *s, size_t n, size_t budget) {
    size_t k = 0;
    for (size_t w = 0; k < n; k++) {
        w += iscntrl((unsigned char)s[n - 1 - k]) ? 2 : 1;
        if (w > budget)
            break;
    }
    return k;
}

/** @brief Format and write a shell diagnostic with optional ZSH message ID. */
static void vwarn(const char *fmt, va_list ap, char severity) {
    out_flush(&out1);
    if (opt.msgid)
        out_printf(&out2, "ZSH%u%c ", message_number(fmt), severity);
    const char *name = arg0 ? arg0 : "zash";
    size_t nlen = strlen(name);
    size_t nshown = shown_head(name, nlen, WARN_NAME_MAX);
    out_shown(&out2, name, nshown);
    if (nshown < nlen)
        out_puts(&out2, "...");
    if (!opt.interactive && cur_lineno > 0)
        out_printf(&out2, ": line %d", cur_lineno);
    out_puts(&out2, ": ");
    /* The message is formatted first so that its control characters can be
     * shown (out_shown()).  No heap for the usual short message: vwarn()
     * also reports running out of memory.  A message too long for the heap
     * either is cut short rather than lost. */
    char small[512];
    va_list again;
    va_copy(again, ap);
    int len = vsnprintf(small, sizeof small, fmt, ap);
    const char *text = small;
    char *big = nullptr;
    if (len < 0) {
        len = 0;
    } else if ((size_t)len >= sizeof small) {
        big = malloc((size_t)len + 1);
        if (big) {
            (void)vsnprintf(big, (size_t)len + 1, fmt, again);
            text = big;
        } else {
            len = (int)sizeof small - 1;
        }
    }
    va_end(again);
    size_t tlen = (size_t)len;
    if (shown_width(text, tlen) > WARN_TEXT_MAX) {
        size_t tail = shown_tail(text, tlen, WARN_TEXT_TAIL);
        out_shown(&out2, text, shown_head(text, tlen, WARN_TEXT_HEAD));
        out_puts(&out2, "...");
        out_shown(&out2, text + tlen - tail, tail);
    } else {
        out_shown(&out2, text, tlen);
    }
    free(big);
    out_putc(&out2, '\n');
    out_flush(&out2);
}

/**
 * @brief Report a problem and carry on.
 *
 * Regular builtins use this and return a non-zero status.
 *
 * @param fmt printf() format.
 */
void sh_warn(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vwarn(fmt, ap, 'W');
    va_end(ap);
}

/**
 * @brief sh_warn() with its arguments in a va_list.
 */
UNITY_STATIC void sh_vwarn(const char *fmt, va_list ap) {
    vwarn(fmt, ap, 'W');
}

/**
 * @brief Send the shell's own diagnostics to another descriptor for a moment.
 *
 * Used for a message that belongs to a command whose redirections are only
 * planned (fdplan): it goes where that command's standard error would.
 * Keep the window to the message itself.  Anything that runs inside it,
 * a command substitution or a copy of the shell, would report its own
 * problems there too, whatever its own `2>` says.
 *
 * @param fd A descriptor, or #OUT_NULL to drop the messages.
 * @return Where they went before, for err_restore().
 */
UNITY_STATIC int err_redirect(int fd) {
    out_flush(&out2);
    int saved = out2.fd;
    out2.fd = fd;
    return saved;
}

/**
 * @brief End an err_redirect().
 * @param saved Its return value.
 */
UNITY_STATIC void err_restore(int saved) {
    out_flush(&out2);
    out2.fd = saved;
}

/**
 * @brief Report an error that aborts the current command.
 *
 * Sets `$?` to 2 and raises EXC_ERROR: a non-interactive shell exits, an
 * interactive one returns to the prompt.
 *
 * @param fmt printf() format.
 */
void sh_error(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vwarn(fmt, ap, 'E');
    va_end(ap);
    exitstatus = 2;
    exc_raise(EXC_ERROR);
}

/* ---- miscellany ------------------------------------------------------ */

/**
 * @brief Length of the variable name at the start of a string.
 * @param s Text.
 * @return Number of bytes that form a valid name. 0 if there is none.
 */
size_t name_len(const char *s) {
    const char *p = s;
    if (!isalpha((unsigned char)*p) && *p != '_')
        return 0;
    while (isalnum((unsigned char)*p) || *p == '_')
        p++;
    return (size_t)(p - s);
}

/**
 * @brief Is the whole string a valid variable name?
 */
bool is_name(const char *s) {
    size_t n = name_len(s);
    return n && !s[n];
}

/**
 * @brief Convert a decimal string to a number, strictly.
 * @param s   Text. The whole of it must be a number.
 * @param out Receives the value.
 * @return false if `s` is not a number or does not fit.
 */
bool parse_long(const char *s, long *out) {
    intmax_t n;
    if (short_decimal(s, &n)) {
        *out = (long)n;
        return true;
    }
    char *end;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (end == s || *end || errno)
        return false;
    *out = v;
    return true;
}

/**
 * @brief Close a descriptor on the way out of a failed call, keeping the
 *        error that made it fail.
 * @return -1, for the caller to return.
 */
int close_err(int fd) {
    int saved = errno;
    close(fd);
    errno = saved;
    return -1;
}

/**
 * @brief fmt_int() in C: for every value, two digits from each division, out
 *        of a table of the pairs.
 */
static NOINLINE char *fmt_pairs(intmax_t v, char buf[static INT_BUFSZ]) {
    char *p = buf + INT_BUFSZ - 1;
    static const char pairs[] = "00010203040506070809"
                                "10111213141516171819"
                                "20212223242526272829"
                                "30313233343536373839"
                                "40414243444546474849"
                                "50515253545556575859"
                                "60616263646566676869"
                                "70717273747576777879"
                                "80818283848586878889"
                                "90919293949596979899";
    uintmax_t u = v < 0 ? -(uintmax_t)v : (uintmax_t)v;
    *p = '\0';
    while (u >= 100) {
        const char *d = pairs + 2 * (u % 100);
        u /= 100;
        *--p = d[1];
        *--p = d[0];
    }
    if (u >= 10) {
        *--p = pairs[2 * u + 1];
        *--p = pairs[2 * u];
    } else {
        *--p = (char)('0' + u);
    }
    if (v < 0)
        *--p = '-';
    return p;
}

/**
 * @brief Format an integer in decimal.
 *
 * Hand-written because snprintf("%jd") costs more than the arithmetic
 * whose result it prints, and the shell formats numbers constantly.
 *
 * @param v   The value.
 * @param buf Work space. The digits are written at its end.
 * @return Pointer to the first character, inside `buf`.
 */
UNITY_STATIC char *fmt_int(intmax_t v, char buf[static INT_BUFSZ]) {
#if ZASH_HAS_ZVEC_Z15
    static constexpr intmax_t MOST = 999'999'999'999'999;
    if (v >= 0 && v <= 9) {
        buf[INT_BUFSZ - 2] = (char)('0' + v);
        buf[INT_BUFSZ - 1] = '\0';
        return buf + INT_BUFSZ - 2;
    }
    if (v >= -MOST && v <= MOST)
        return simd_write_decimal(v, buf);
#endif
    return fmt_pairs(v, buf);
}

/**
 * @brief Write all `n` bytes to `fd`, retrying short writes and EINTR.
 * @return false on write error (with errno set).
 */
bool write_all(int fd, const void *buf, size_t n) {
    const char *p = buf;
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        p += w;
        n -= (size_t)w;
    }
    return true;
}

/**
 * @brief Read bytes from `fd` into a NUL-terminated heap buffer.
 * @param fd          Open descriptor to read from.
 * @param max         Maximum byte count, or 0 for unlimited.
 * @param reject_over If true, exceeding `max` fails with EFBIG; if false,
 *                    reading stops at `max`.
 * @param out_len     Receives byte count if non-null.
 * @return Heap-allocated string, or nullptr on error (with errno set).
 */
char *read_fd_all(int fd, size_t max, bool reject_over, size_t *out_len) {
    size_t cap = 4096;
    if (max && !reject_over && cap > max + 1)
        cap = max + 1;
    size_t len = 0;
    char *buf = xmalloc(cap);
    for (;;) {
        if (max && !reject_over && len >= max)
            break;
        if (len + 1 >= cap) {
            size_t limit = max ? max + (reject_over ? 2 : 1) : SIZE_MAX;
            if (cap >= limit) {
                errno = EFBIG;
                goto fail;
            }
            size_t next;
            if (ckd_mul(&next, cap, (size_t)2) || next > limit)
                next = limit;
            cap = next;
            buf = xrealloc(buf, cap);
        }
        size_t room = cap - len - 1;
        if (max && !reject_over && room > max - len)
            room = max - len;
        ssize_t n = read(fd, buf + len, room);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            goto fail;
        }
        if (n == 0)
            break;
        len += (size_t)n;
        if (max && reject_over && len > max) {
            errno = EFBIG;
            goto fail;
        }
    }
    buf[len] = '\0';
    if (out_len)
        *out_len = len;
    return buf;

fail:;
    int errnum = errno;
    free(buf);
    errno = errnum;
    return nullptr;
}

/** @brief Length of the random suffix in temporary file names. */
static constexpr size_t SH_TMP_RAND_LEN = 6;

/**
 * @brief Build a temporary pathname and locate its basename and suffix.
 * @param dir    Directory for the file.
 * @param prefix Basename prefix before `XXXXXX`.
 * @param path   Receives the full pathname.
 * @param sz     Capacity of `path`.
 * @param base   Receives the basename inside `path`.
 * @param suffix Receives the start of the six-character suffix in `path`.
 * @return 0 on success, or -1 with errno set to ENAMETOOLONG.
 */
static int tmp_pathname(const char *dir, const char *prefix, char *path,
                        size_t sz, const char **base, char **suffix) {
    int n = snprintf(path, sz, "%s/%sXXXXXX", dir, prefix);
    if (n < 0 || (size_t)n >= sz) {
        errno = ENAMETOOLONG;
        return -1;
    }
    *base = path + strlen(dir) + 1;
    *suffix = path + (size_t)n - SH_TMP_RAND_LEN;
    return 0;
}

/**
 * @brief Create a unique file with a random suffix.
 *
 * Relative creation uses the pinned `dirfd` when present.  The named fallback
 * may open the full pathname or use mkstemp() when randomness or a directory
 * descriptor is unavailable; the anonymous variant never does.
 *
 * @param path           Full pathname from tmp_pathname(); suffix updated.
 * @param base           Basename inside the pinned directory.
 * @param suffix         Start of the random suffix in `path`.
 * @param dirfd          Pinned directory descriptor, or -1 for named fallback.
 * @param named_fallback True for the historical named sh_tmpfile() behavior.
 * @return Open descriptor, or -1 with errno set.
 */
static int tmp_try_open(char *path, const char *base, char *suffix, int dirfd,
                        bool named_fallback) {
    static const char alphabet[] =
        "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    static constexpr int MAX_TRIES = 128;
    unsigned char rnd[SH_TMP_RAND_LEN];
    for (int tries = 0; tries < MAX_TRIES; tries++) {
        errno = 0;
        if (!sys_random_bytes(rnd, sizeof rnd)) {
            if (!named_fallback) {
                if (!errno)
                    errno = EIO;
                return -1;
            }
            memcpy(suffix, "XXXXXX", SH_TMP_RAND_LEN);
            return mkstemp(path);
        }
        for (size_t i = 0; i < SH_TMP_RAND_LEN; i++)
            suffix[i] = alphabet[rnd[i] % (sizeof alphabet - 1)];
        int fd;
        if (dirfd >= 0) {
            fd = sys_openat_safe(dirfd, base, O_RDWR | O_CREAT | O_EXCL, 0600,
                                 SYS_RESOLVE_BENEATH | SYS_RESOLVE_NO_SYMLINKS);
        } else if (named_fallback) {
            fd = open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
        } else {
            errno = EBADF;
            return -1;
        }
        if (fd >= 0 || errno != EEXIST)
            return fd;
    }
    errno = EEXIST;
    return -1;
}

/**
 * @brief Create a unique named temporary file under `tmpdir` (default `/tmp`).
 *
 * Kept for callers that need a pathname, such as the history editor.  Anonymous
 * staging uses sh_tmpfile_unlinked() instead.
 *
 * @param tmpdir Directory override, or nullptr/empty for `/tmp`.
 * @param prefix Filename prefix before `XXXXXX`.
 * @param path   Receives the created path.
 * @param sz     Capacity of `path`.
 * @return Open descriptor, or -1 with errno set (ENAMETOOLONG on truncation).
 */
UNITY_STATIC int sh_tmpfile(const char *tmpdir, const char *prefix, char *path,
                            size_t sz) {
    const char *dir = tmpdir && *tmpdir ? tmpdir : "/tmp";
    int dirfd = -1;
    int fd = -1;
    const char *base;
    char *suffix;
    if (tmp_pathname(dir, prefix, path, sz, &base, &suffix) < 0)
        goto cleanup;
    dirfd = sys_open_dir(dir);
    if (dirfd < 0 && errno != ENOSYS && errno != EACCES)
        goto cleanup;
    fd = tmp_try_open(path, base, suffix, dirfd, true);

cleanup:
    if (dirfd >= 0)
        (void)close_err(dirfd);
    return fd;
}

/**
 * @brief Create an anonymous (unlinked) temporary file under `tmpdir`.
 *
 * The directory descriptor is pinned from creation through identity checks,
 * unlinkat() and final verification.  The staging file is returned only after
 * its open descriptor reports `st_nlink == 0`; a failed or ENOENT unlinkat()
 * is not proof by itself.
 *
 * Mode 0600 restricts ordinary pathname opens by other users.  It does not
 * protect against an attacker who already opened the created name; removing
 * the directory entry is still required for cleanup and fail-closed behavior.
 *
 * On failure after creation, `left` receives the pathname that was created.
 * It may still identify the linked staging inode or may have been replaced;
 * it is not proof that the current pathname names that inode.  The staging and
 * directory descriptors are closed without changing the primary errno.
 *
 * @param tmpdir Directory override, or nullptr/empty for `/tmp`.
 * @param prefix Filename prefix before the random suffix.
 * @param left   Receives the created pathname on failure, or empty.
 * @param leftsz Capacity of `left`.
 * @return Open descriptor with no remaining link, or -1 with errno set.
 */
int sh_tmpfile_unlinked(const char *tmpdir, const char *prefix, char *left,
                        size_t leftsz) {
    char path[PATH_MAX];
    const char *dir = tmpdir && *tmpdir ? tmpdir : "/tmp";
    const char *base = nullptr;
    char *suffix = nullptr;
    int dirfd = -1;
    int fd = -1;
    int ret = -1;
    if (left && leftsz)
        left[0] = '\0';
    if (tmp_pathname(dir, prefix, path, sizeof path, &base, &suffix) < 0)
        goto cleanup;
    dirfd = sys_open_dir(dir);
    if (dirfd < 0)
        goto cleanup;
    fd = tmp_try_open(path, base, suffix, dirfd, false);
    if (fd < 0)
        goto cleanup;

    struct stat open_st = {};
    struct stat link_st = {};
    if (fstat(fd, &open_st) != 0)
        goto fail_left;
    if (!S_ISREG(open_st.st_mode) || open_st.st_nlink != 1) {
        errno = EAGAIN;
        goto fail_left;
    }
    if (fstatat(dirfd, base, &link_st, AT_SYMLINK_NOFOLLOW) != 0)
        goto fail_left;
    if (!S_ISREG(link_st.st_mode) || link_st.st_nlink != 1 ||
        link_st.st_dev != open_st.st_dev || link_st.st_ino != open_st.st_ino) {
        errno = EAGAIN;
        goto fail_left;
    }
    if (unlinkat(dirfd, base, 0) != 0 && errno != ENOENT)
        goto fail_left;
    if (fstat(fd, &open_st) != 0)
        goto fail_left;
    if (open_st.st_nlink != 0) {
        errno = EAGAIN;
        goto fail_left;
    }
    ret = fd;
    fd = -1;
    goto cleanup;

fail_left:
    if (left && leftsz)
        snprintf(left, leftsz, "%s", path);

cleanup:
    if (fd >= 0)
        (void)close_err(fd);
    if (dirfd >= 0)
        (void)close_err(dirfd);
    return ret;
}

/**
 * @brief User-facing reason for a staging-file failure.
 *
 * `EAGAIN` keeps its programmatic meaning in sh_tmpfile_unlinked(); callers
 * only replace its terse strerror() text with the staging invariant it means
 * when a created pathname was left behind.  A failure before creation, or
 * after the staging file was already unlinked (such as sys_dupfd() failing
 * with EAGAIN), has no link-count meaning and keeps strerror().
 *
 * @param errnum Failure errno from sh_tmpfile_unlinked() or a caller's open.
 * @param left   Created pathname buffer, or nullptr; nonempty only when a
 *               pathname may remain linked.
 * @return A static description, or strerror(errnum).
 */
UNITY_STATIC const char *sh_tmpfile_error(int errnum, const char *left) {
    if (errnum == EAGAIN && left && *left)
        return "staging file still has a link";
    return strerror(errnum);
}

/**
 * @brief qsort() comparator for arrays of `char *` strings.
 */
UNITY_STATIC int sh_cmp_str(const void *a, const void *b) {
    return strcmp(*(char *const *)a, *(char *const *)b);
}

/**
 * @brief Parse the next POSIX option from a builtin's `argv`.
 *
 * Recognises combined short flags (`-Pv`), `--` end-of-options, and `-` as an
 * operand.  Characters in `spec` followed by `:` take an argument, returned in
 * `st->arg`.
 *
 * @return The option letter, `0` when options end (`st->idx` is the first
 *         operand), or `-1` on a bad option or missing argument (already
 *         diagnosed with sh_warn()).
 */
int next_opt(int argc, char **argv, opt_state *st, const char *spec,
             const char *cmd) {
    if (!st->p || !*st->p) {
        if (st->idx >= argc || argv[st->idx][0] != '-' || !argv[st->idx][1])
            return 0;
        if (argv[st->idx][1] == '-' && !argv[st->idx][2]) {
            st->idx++;
            return 0;
        }
        st->p = argv[st->idx] + 1;
    }
    int c = (unsigned char)*st->p++;
    const char *hit = strchr(spec, c);
    if (!hit || c == ':') {
        sh_warn("%s: -%c: bad option", cmd, c);
        return -1;
    }
    if (hit[1] == ':') {
        if (*st->p) {
            st->arg = st->p;
            st->p = nullptr;
            st->idx++;
        } else if (st->idx + 1 < argc) {
            st->arg = argv[++st->idx];
            st->p = nullptr;
            st->idx++;
        } else {
            sh_warn("%s: -%c: requires an argument", cmd, c);
            return -1;
        }
    } else if (!*st->p) {
        st->p = nullptr;
        st->idx++;
    }
    return c;
}
