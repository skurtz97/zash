/**
 * @file shell.h
 * @brief Things every module needs: memory, strings, output, errors, the stack
 * guard, options and shared globals.
 */
#ifndef ZASH_SHELL_H
#define ZASH_SHELL_H

/**
 * @brief The release version.  buildenv reads this line for the package.
 */
#define ZASH_VERSION "0.8.8"

#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>
#include <time.h>

#include "linkage.h"
#include "vector.h"

#if defined(__GNUC__) || defined(__clang__)
/**
 * @brief Mark a function as taking a printf() format, so the compiler checks
 * calls.  `f` is the format's argument number and `a` the first value's.
 */
#define PRINTFLIKE(f, a) __attribute__((format(printf, f, a)))
#else
#define PRINTFLIKE(f, a)
#endif

/**
 * @brief Checked integer arithmetic: C23 `<stdckdint.h>` on Linux, with
 *        compiler-builtin fallback on z/OS.  Returns true on overflow.
 */
#if !defined(__MVS__) && !defined(ZASH_LINT_MVS) && __has_include(<stdckdint.h>)
#include <stdckdint.h>
#else
/* NOLINTBEGIN(readability-identifier-naming) */
#define ckd_add(res, a, b) __builtin_add_overflow((a), (b), (res))
#define ckd_sub(res, a, b) __builtin_sub_overflow((a), (b), (res))
#define ckd_mul(res, a, b) __builtin_mul_overflow((a), (b), (res))
/* NOLINTEND(readability-identifier-naming) */
#endif

/**
 * @brief Keep a function out of line (a cold path that would otherwise
 *        be inlined into, and pessimise, a hot one).
 */
#if defined(__GNUC__)
#define NOINLINE __attribute__((noinline))
#else
#define NOINLINE
#endif

/**
 * @brief Tell the compiler that control cannot reach this point.
 */
#if defined(__GNUC__)
#define UNREACHABLE() __builtin_unreachable()
#else
#define UNREACHABLE() abort()
#endif

/**
 * @brief Write out coverage counters. A no-op in a normal build.
 *
 * The shell leaves through _exit() and execve(), which skip the atexit
 * handler that normally saves coverage data, so a coverage build
 * (`./build.sh coverage`) saves it explicitly at those points.
 */
#ifdef ZASH_COVERAGE
#include <unistd.h> /* declare the real _exit() before it is wrapped */
void __gcov_dump(void);
#define COVERAGE_FLUSH() __gcov_dump()
#define _exit(code) (__gcov_dump(), (_exit)(code))
#else
#define COVERAGE_FLUSH() ((void)0)
#endif

/**
 * @brief Number of elements in an array.
 */
#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

/** @brief Exchange two objects of one type. */
#define SWAP(a, b)                                                             \
    do {                                                                       \
        typeof_unqual(a) swap_tmp = (a);                                       \
        (a) = (b);                                                             \
        (b) = swap_tmp;                                                        \
    } while (0)

/** @brief True if two NUL-terminated strings are equal. */
static inline bool streq(const char *a, const char *b) {
    /* "[", "-a" and the like: a few bytes, compared one by one. */
    if (__builtin_constant_p(__builtin_strlen(b)) && __builtin_strlen(b) <= 2)
        return a[0] == b[0] &&
               (!b[0] || (a[1] == b[1] && (!b[1] || a[2] == b[2])));
    return strcmp(a, b) == 0;
}

/**
 * @brief True if `s` starts with string literal `lit`.
 *
 * Concatenating `""` around `lit` rejects non-literal pointers at compile time.
 */
#define STR_PREFIX(s, lit) (strncmp((s), "" lit "", sizeof(lit) - 1) == 0)

/* ---- heap ------------------------------------------------------------ */

[[nodiscard]] void *xmalloc(size_t n);
[[nodiscard]] void *xrealloc(void *p, size_t n);
[[nodiscard]] void *xarray_grow(void *p, size_t *cap, size_t need, size_t elem,
                                size_t min_cap);
[[nodiscard]] char *xstrdup(const char *s);
[[nodiscard]] UNITY_STATIC void *pool_get(size_t n, size_t *cap);
UNITY_STATIC void pool_put(void *p, size_t cap);

/** @brief Ensure heap array `arr` (capacity `cap`) holds at least `need` items.
 */
#define GROW_ARRAY(arr, cap, need, min_cap)                                    \
    do {                                                                       \
        if ((need) > (cap))                                                    \
            (arr) =                                                            \
                xarray_grow((arr), &(cap), (need), sizeof *(arr), (min_cap));  \
    } while (0)

/* ---- arenas ---------------------------------------------------------- */

typedef struct arena_chunk arena_chunk;

/**
 * @brief A bump allocator.
 *
 * Memory is handed out by advancing a pointer and is freed all at once.
 * `scratch` holds expansion results and other per-command temporaries and
 * is used as a stack: take a mark, allocate, release.  Parse trees live in
 * reference-counted arenas of their own so that a function body can
 * outlive the command that defined it without being copied.
 */
typedef struct arena {
    arena_chunk *head;
    arena_chunk *spare; /**< released chunks, kept for reuse */
    char *next;
    char *end;
    int refs;
    int nspare;
} arena;

/**
 * @brief A position in an arena, for arena_release().
 */
typedef struct arena_marker {
    arena_chunk *chunk;
    char *next;
} arena_marker;

extern arena scratch;

[[nodiscard]] arena *arena_new(void);
[[nodiscard]] UNITY_STATIC arena *arena_new_small(void);
void arena_unref(arena *a);
void arena_reset(arena *a);
[[nodiscard]] void *arena_alloc(arena *a, size_t n);
[[nodiscard]] UNITY_STATIC void *arena_grow(arena *a, void *p, size_t oldn,
                                            size_t newn);
[[nodiscard]] char *arena_strndup(arena *a, const char *s, size_t n);
UNITY_STATIC void arena_release(arena *a, arena_marker m);

/**
 * @brief Remember the current position of an arena.
 * @param a The arena.
 * @return A mark to pass to arena_release().
 */
static inline arena_marker arena_mark(const arena *a) {
    return (arena_marker){a->head, a->next};
}

/* ---- string builder (arena backed) ----------------------------------- */

/**
 * @brief A growing string whose storage comes from an arena.
 */
typedef struct strbuf {
    arena *a;
    char *s;
    size_t len;
    size_t cap;
} strbuf;

void sb_reserve(strbuf *b, size_t extra);
void sb_put_slow(strbuf *b, const char *s, size_t n);
void sb_puts(strbuf *b, const char *s);

/**
 * @brief Start an empty string builder.
 * @param b The builder.
 * @param a Arena its storage comes from.
 */
static inline void sb_init(strbuf *b, arena *a) {
    b->a = a;
    b->s = nullptr;
    b->len = b->cap = 0;
}

/**
 * @brief Append bytes to a string builder.
 *
 * Inline for the usual case, bytes that fit: expansion appends to a
 * builder for nearly every word it makes.
 *
 * @param b The builder.
 * @param s Bytes to append. May be nullptr when `n` is 0.
 * @param n How many.
 */
static inline void sb_put(strbuf *b, const char *s, size_t n) {
    if (!n)
        return; /* `s` may be null: memcpy(p, nullptr, 0) is undefined */
    if (b->len + n < b->cap) {
        simd_copy(b->s + b->len, s, n);
        b->len += n;
        return;
    }
    sb_put_slow(b, s, n);
}

/**
 * @brief Append one byte to a string builder.
 */
static inline void sb_putc(strbuf *b, char c) {
    if (b->len + 1 >= b->cap)
        sb_reserve(b, 1);
    b->s[b->len++] = c;
}

/**
 * @brief NUL-terminate a string builder and return its text.
 *
 * The builder may still be appended to afterwards.
 */
static inline char *sb_cstr(strbuf *b) {
    if (b->len >= b->cap)
        sb_reserve(b, 0);
    b->s[b->len] = '\0';
    return b->s;
}

/* ---- output ---------------------------------------------------------- */

/**
 * @brief Value of output::fd for an output that collects in memory.
 */
static constexpr int OUT_MEM = -2;

/**
 * @brief Value of output::fd for an output whose bytes are dropped: the
 *        diagnostics of a command whose standard error is closed (`2>&-`).
 */
static constexpr int OUT_NULL = -3;

/**
 * @brief A buffered output stream.
 *
 * Builtins never write to a file descriptor directly. They write to #out1
 * and #out2.  That lets a builtin's output be captured in memory or
 * pointed at a pipe without forking and without touching the real
 * descriptor table.
 */
typedef struct output {
    char *buf;
    size_t len;
    size_t cap;
    int fd;  /**< OUT_MEM: grow `buf` on the heap instead of writing */
    int err; /**< errno of the first failed write, or 0 */
} output;

extern output out1;
extern output out2;

void out_write(output *o, const char *s, size_t n);
void out_puts(output *o, const char *s);
void out_printf(output *o, const char *fmt, ...) PRINTFLIKE(2, 3);
UNITY_STATIC void out_quote(output *o, const char *s);
UNITY_STATIC void out_quote_trace(output *o, const char *s);
void out_quote_listing(output *o, const char *s);
UNITY_STATIC void out_shown_listing(output *o, const char *s);
UNITY_STATIC void out_shown(output *o, const char *s, size_t n);
void out_flush(output *o);
void flush_all(void);

/**
 * @brief Append one byte to an output.
 */
static inline void out_putc(output *o, char c) {
    out_write(o, &c, 1);
}

/* ---- errors ---------------------------------------------------------- */

/**
 * @brief Kinds of shell exception: an error that aborts the current command,
 * and a request to exit the shell.
 */
enum : int {
    EXC_ERROR = 1,
    EXC_EXIT,
    /** A command substitution run without a fork has handed the rest of
     *  its work to a child (forkless_need_fork()): unwind to it. */
    EXC_SUBFORK,
};

/*
 * Global state an exception must put back: the variable scopes, redirections
 * and inputs that were pushed below the frame that catches it.  The records
 * themselves live in the frames in between, so they are captured when the
 * handler is armed and put back by exc_raise() before the jump, while those
 * frames are still alive.
 */
typedef struct varscope varscope;
typedef struct redirsave redirsave;
typedef struct input_src input_src;

/**
 * @brief Shell state that an exception handler restores.
 */
typedef struct unwind {
    varscope *scope;
    redirsave *redir;
    input_src *input;
    int err_fd; /**< out2.fd: a planned redirection may point it elsewhere */
} unwind;

/**
 * @brief A place exc_raise() can jump to.
 *
 * Arm it with exc_catch() before setjmp(jl.buf); the snapshot so taken is
 * what exc_raise() puts back before the jump.
 */
typedef struct jmploc {
    jmp_buf buf;
    unwind u; /**< state to restore, captured by exc_catch() */
} jmploc;

extern jmploc *exc_handler;
extern int exc_code; /**< the exception being propagated */
extern int exitstatus;

void exc_catch(jmploc *jl);
[[noreturn]] UNITY_STATIC void exc_raise(int exc);
[[noreturn]] void sh_error(const char *fmt, ...) PRINTFLIKE(1, 2);
void sh_warn(const char *fmt, ...) PRINTFLIKE(1, 2);
UNITY_STATIC void sh_vwarn(const char *fmt, va_list ap) PRINTFLIKE(1, 0);
UNITY_STATIC int err_redirect(int fd);
UNITY_STATIC void err_restore(int saved);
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

/**
 * @brief Is the stack nearly used up?
 *
 * Recursion (functions, `eval`, nested commands and expansions) is bounded
 * by how much stack is actually in use rather than by a count, because
 * frame sizes differ widely between platforms and build types.  When this
 * returns true the caller reports "nested too deeply" instead of recursing.
 */
static inline bool stack_low(void) {
    uintptr_t here = (uintptr_t)__builtin_frame_address(0);
    uintptr_t used = here < stack_base ? stack_base - here : here - stack_base;
    return used > stack_budget;
}

/* ---- options --------------------------------------------------------- */

/**
 * @brief The shell options (`set -o`, `$-`).
 */
/**
 * @brief The shell's options: X(field, letter, name, startup_only).
 *
 * The only list of them.  struct options and the table `set` and the
 * command line read (option_table in main.c) are both made from it.  The
 * letter is 0 for an option that only has a name; a startup_only one can
 * be given only when the shell starts.  The order is `set -o`'s.
 */
#define SHELL_OPTIONS(X)                                                       \
    X(allexport, 'a', "allexport", false)                                      \
    X(noclobber, 'C', "noclobber", false)                                      \
    X(errexit, 'e', "errexit", false)                                          \
    X(noglob, 'f', "noglob", false)                                            \
    X(interactive, 'i', "interactive", true)                                   \
    X(monitor, 'm', "monitor", false) /* job control */                        \
    X(noexec, 'n', "noexec", false)                                            \
    X(stdin_cmds, 's', "stdin", true)                                          \
    X(nounset, 'u', "nounset", false)                                          \
    X(verbose, 'v', "verbose", false)                                          \
    X(xtrace, 'x', "xtrace", false)                                            \
    X(pipefail, 0, "pipefail", false)                                          \
    X(jobnames, 0, "jobnames", false)   /* _BPX_JOBNAME per command (z/OS) */  \
    X(shareas, 0, "shareas", false)     /* commands share the address space */ \
    X(msgid, 0, "msgid", false)         /* message IDs on diagnostics */       \
    X(pipetag, 0, "pipetag", false)     /* tag pipes as text (z/OS) */         \
    X(notify, 'b', "notify", false)     /* accepted; reported at the prompt */ \
    X(trackall, 'h', "trackall", false) /* accepted; paths always hashed */    \
    X(ignoreeof, 0, "ignoreeof", false) /* ^D does not leave the shell */      \
    X(nolog, 0, "nolog", false)         /* accepted */                         \
    X(histexpand, 'H', "histexpand", false)                                    \
    X(emacs, 'E', "emacs", false)                                              \
    X(vi, 'V', "vi", false)                                                    \
    X(gmacs, 0, "gmacs", false)                                                \
    X(viraw, 0, "viraw", false)       /* vi raw input mode (always active) */  \
    X(markdirs, 0, "markdirs", false) /* append `/` to globbed directories */  \
    X(bgnice, 0, "bgnice", false)     /* background jobs at lower priority */  \
    X(privileged, 'p', "privileged", false) /* set-ID shell keeps its IDs */

typedef struct options {
#define OPTION_FIELD(field, letter, name, startup_only) bool field;
    SHELL_OPTIONS(OPTION_FIELD)
#undef OPTION_FIELD
} options;

extern options opt;

UNITY_STATIC int option_is_set(const char *name);
UNITY_STATIC const char *option_letters(void);
UNITY_STATIC int parse_set_options(int argc, char **argv, bool *set_params);

/* ---- miscellany ------------------------------------------------------ */

extern const char *arg0;     /* $0 */
extern int cur_lineno;       /* line of the command being executed */
extern int func_lineno_base; /* $FUNC_LINENO is cur_lineno minus this */
extern bool in_subshell;     /* running in a forked copy of the shell */
extern long stat_spawns;     /* processes created with spawn */
extern long stat_forks;      /* processes created with fork */

UNITY_STATIC pid_t shell_pid(void); /* $$: pid of the original shell */
UNITY_STATIC const char *
shell_path(void); /* path used to re-run the shell on scripts */

/**
 * @brief Is `c` a decimal digit?
 *
 * Digits are contiguous in ASCII and in EBCDIC, so <ctype.h> is not
 * needed.
 */
static inline bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

/**
 * @brief Buffer size that fmt_int() needs: any 64-bit number, sign and NUL.
 */
static constexpr size_t INT_BUFSZ = 24;
UNITY_STATIC char *fmt_int(intmax_t v, char buf[static INT_BUFSZ]);

/**
 * @brief Read a number that is only decimal digits, and few enough to fit:
 *        nearly every number a script has.
 * @return false if `s` is anything else, for strtoimax() to judge.
 */
static inline bool short_decimal(const char *s, intmax_t *v) {
#if ZASH_HAS_ZVEC_Z15
    /* One digit is faster without the vectors, more so when it was just
     * stored: a vector load waits for the bytes it takes from a store. */
    if (is_digit(s[0]) && !s[1]) {
        *v = s[0] - '0';
        return true;
    }
    return simd_read_decimal(s, v);
#else
    intmax_t n = 0;
    int i = 0;
    while (is_digit(s[i]) && i < 18)
        n = n * 10 + (s[i++] - '0');
    *v = n;
    return i && !s[i];
#endif
}

/** @brief Is `c` a ksh88 extended-glob prefix operator (`?*+@!`)? */
static inline bool is_extglob_op(char c) {
    return c == '?' || c == '*' || c == '+' || c == '@' || c == '!';
}

/** @brief Signed millisecond difference `later - earlier`, safe even if
 * `time_t` is unsigned. */
static inline long timespec_diff_ms(struct timespec later,
                                    struct timespec earlier) {
    long sec = later.tv_sec >= earlier.tv_sec
                   ? (long)(later.tv_sec - earlier.tv_sec)
                   : -(long)(earlier.tv_sec - later.tv_sec);
    return sec * 1000L + (later.tv_nsec - earlier.tv_nsec) / 1000000L;
}

bool is_name(const char *s);
size_t name_len(const char *s);
[[nodiscard]] bool parse_long(const char *s, long *out);
[[nodiscard]] bool write_all(int fd, const void *buf, size_t n);
int close_err(int fd);
[[nodiscard]] char *read_fd_all(int fd, size_t max, bool reject_over,
                                size_t *out_len);
[[nodiscard]] UNITY_STATIC int
sh_tmpfile(const char *tmpdir, const char *prefix, char *path, size_t sz);
[[nodiscard]] int sh_tmpfile_unlinked(const char *tmpdir, const char *prefix,
                                      char *left, size_t leftsz);
UNITY_STATIC const char *sh_tmpfile_error(int errnum, const char *left);
UNITY_STATIC int sh_cmp_str(const void *a, const void *b);

/**
 * @brief State for next_opt() while scanning a builtin's options.
 */
typedef struct opt_state {
    int idx;         /**< current argv index (initialise to 1) */
    const char *p;   /**< position inside a combined flag word */
    const char *arg; /**< argument of the last option taking ':' */
} opt_state;

int next_opt(int argc, char **argv, opt_state *st, const char *spec,
             const char *cmd);

#endif
