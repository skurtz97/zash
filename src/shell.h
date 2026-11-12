/*
 * zash - a small, fast POSIX shell for z/OS UNIX.
 *
 * shell.h: memory, output, errors, options and other things every module
 * needs.
 */
#ifndef ZASH_SHELL_H
#define ZASH_SHELL_H

#include <setjmp.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#if defined(__GNUC__) || defined(__clang__)
#define PRINTFLIKE(f, a) __attribute__((format(printf, f, a)))
#else
#define PRINTFLIKE(f, a)
#endif

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

/* ---- heap ------------------------------------------------------------ */

void *xmalloc(size_t n);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);

/* ---- arenas ---------------------------------------------------------- */

/*
 * A bump allocator.  `scratch` holds expansion results and other per-command
 * temporaries and is used as a stack: take a mark, allocate, release.  Parse
 * trees live in reference-counted arenas of their own so that a function
 * body can outlive the command that defined it without being copied.
 */
struct arena_chunk;

struct arena {
    struct arena_chunk *head;
    struct arena_chunk *spare; /* one released chunk, kept for reuse */
    char *next;
    char *end;
    int refs;
};

struct arena_mark {
    struct arena_chunk *chunk;
    char *next;
};

extern struct arena scratch;

struct arena *arena_new(void);
void arena_unref(struct arena *a);
void arena_reset(struct arena *a);
void *arena_alloc(struct arena *a, size_t n);
void *arena_grow(struct arena *a, void *p, size_t oldn, size_t newn);
char *arena_strndup(struct arena *a, const char *s, size_t n);
void arena_release(struct arena *a, struct arena_mark m);

static inline struct arena_mark arena_mark(const struct arena *a) {
    return (struct arena_mark){a->head, a->next};
}

/* ---- string builder (arena backed) ----------------------------------- */

struct strbuf {
    struct arena *a;
    char *s;
    size_t len;
    size_t cap;
};

void sb_reserve(struct strbuf *b, size_t extra);
void sb_put(struct strbuf *b, const char *s, size_t n);
void sb_puts(struct strbuf *b, const char *s);

static inline void sb_init(struct strbuf *b, struct arena *a) {
    b->a = a;
    b->s = nullptr;
    b->len = b->cap = 0;
}

static inline void sb_putc(struct strbuf *b, char c) {
    if (b->len + 1 >= b->cap)
        sb_reserve(b, 1);
    b->s[b->len++] = c;
}

/* NUL-terminate and return the buffer; it may still be appended to. */
static inline char *sb_cstr(struct strbuf *b) {
    if (b->len >= b->cap)
        sb_reserve(b, 0);
    b->s[b->len] = '\0';
    return b->s;
}

/* ---- output ---------------------------------------------------------- */

/*
 * Builtins never write to a file descriptor directly; they write to out1
 * and out2.  That lets a builtin's output be captured in memory or pointed
 * at a pipe without forking and without touching the real fd table.
 */
#define OUT_MEM (-2)

struct output {
    char *buf;
    size_t len;
    size_t cap;
    int fd;  /* OUT_MEM: grow `buf` on the heap instead of writing */
    int err; /* errno of the first failed write, or 0 */
};

extern struct output out1;
extern struct output out2;

void out_write(struct output *o, const char *s, size_t n);
void out_puts(struct output *o, const char *s);
void out_printf(struct output *o, const char *fmt, ...) PRINTFLIKE(2, 3);
void out_quote(struct output *o, const char *s);
void out_flush(struct output *o);
void flush_all(void);

static inline void out_putc(struct output *o, char c) {
    out_write(o, &c, 1);
}

/* ---- errors ---------------------------------------------------------- */

enum { EXC_ERROR = 1, EXC_EXIT };

struct jmploc {
    jmp_buf buf;
};

extern struct jmploc *exc_handler;
extern int exc_code; /* the exception being propagated */
extern int exitstatus;

[[noreturn]] void exc_raise(int exc);
[[noreturn]] void sh_error(const char *fmt, ...) PRINTFLIKE(1, 2);
void sh_warn(const char *fmt, ...) PRINTFLIKE(1, 2);
[[noreturn]] void exit_shell(int status);

/* ---- stack depth ----------------------------------------------------- */

/*
 * Recursion (functions, eval, nested commands and expansions) is bounded
 * by how much stack is actually in use rather than by a count, because
 * frame sizes differ widely between platforms and build types.  When
 * stack_low() is true the caller reports an error instead of recursing.
 */
extern uintptr_t stack_base;
extern size_t stack_budget;

void stack_init(void);

static inline bool stack_low(void) {
    uintptr_t here = (uintptr_t)__builtin_frame_address(0);
    uintptr_t used = here < stack_base ? stack_base - here : here - stack_base;
    return used > stack_budget;
}

/* ---- options --------------------------------------------------------- */

struct options {
    bool allexport;   /* -a */
    bool noclobber;   /* -C */
    bool errexit;     /* -e */
    bool noglob;      /* -f */
    bool interactive; /* -i */
    bool monitor;     /* -m (accepted; job control is not implemented yet) */
    bool noexec;      /* -n */
    bool stdin_cmds;  /* -s */
    bool nounset;     /* -u */
    bool verbose;     /* -v */
    bool xtrace;      /* -x */
    bool pipefail;    /* -o pipefail */
};

extern struct options opt;

bool option_set_letter(int letter, bool on);
bool option_set_name(const char *name, bool on);
void options_print(bool as_commands);
const char *option_letters(void);
int parse_set_options(int argc, char **argv, bool *set_params);

/* ---- miscellany ------------------------------------------------------ */

extern const char *arg0; /* $0 */
extern int cur_lineno;   /* line of the command being executed */
extern bool in_subshell; /* running in a forked copy of the shell */
extern long stat_spawns; /* processes created with spawn */
extern long stat_forks;  /* processes created with fork */

pid_t shell_pid(void);        /* $$: pid of the original shell */
const char *shell_path(void); /* path used to re-run the shell on scripts */

/* Digits are contiguous in ASCII and in EBCDIC; <ctype.h> is not needed. */
static inline bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

/* Format `v` in decimal at the end of `buf`; returns where it starts. */
constexpr size_t INT_BUFSZ = 24;
char *fmt_int(intmax_t v, char buf[static INT_BUFSZ]);

bool is_name(const char *s);
size_t name_len(const char *s);
bool parse_long(const char *s, long *out);

#endif
