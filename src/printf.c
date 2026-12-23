/**
 * @file printf.c
 * @brief The `printf` builtin and the backslash-escape writer shared with
 * `echo` and `print`.
 */
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "exec.h"
#include "var.h"
#include "vector.h"

/**
 * @brief Write a string, interpreting backslash escapes.
 *
 * In echo style (`echo`, `print`, and printf's `%b`) an octal escape is
 * `\0ooo` and `\c` stops all output.  In format style an octal escape is
 * `\ooo`.
 *
 * @param o          The output.
 * @param s          The string.
 * @param echo_style Which rules apply.
 * @return false if `\c` was seen: the caller prints nothing more.
 */
UNITY_STATIC bool out_escaped(output *o, const char *s, bool echo_style) {
    for (; *s; s++) {
        if (*s != '\\') {
            const char *bs = strchr(s, '\\');
            if (!bs) {
                out_puts(o, s);
                return true;
            }
            out_write(o, s, (size_t)(bs - s));
            s = bs;
        }
        s++;
        switch (*s) {
        case 'a':
            out_putc(o, '\a');
            break;
        case 'b':
            out_putc(o, '\b');
            break;
        case 'f':
            out_putc(o, '\f');
            break;
        case 'n':
            out_putc(o, '\n');
            break;
        case 'r':
            out_putc(o, '\r');
            break;
        case 't':
            out_putc(o, '\t');
            break;
        case 'v':
            out_putc(o, '\v');
            break;
        case '\\':
            out_putc(o, '\\');
            break;
        case '\0':
            out_putc(o, '\\');
            return true;
        case 'c':
            if (echo_style)
                return false;
            out_puts(o, "\\c");
            break;
        default:
            if (*s >= '0' && *s <= '7') {
                /*
                 * \ddd in a format. \0ddd (and, as other shells allow,
                 * \ddd) in a %b argument or for echo.  The digits 0-9 are
                 * contiguous in every C character set.
                 */
                unsigned v = 0;
                int digits = echo_style && *s == '0' ? 4 : 3;
                for (int i = 0; i < digits && *s >= '0' && *s <= '7'; i++)
                    v = v * 8 + (unsigned)(*s++ - '0');
                s--;
                out_putc(o, (char)v);
            } else {
                out_putc(o, '\\');
                out_putc(o, *s);
            }
            break;
        }
    }
    return true;
}

/**
 * @brief State of one printf: the arguments not yet used and the exit status.
 */
typedef struct printf_state {
    char **args;
    int status;
} printf_state;

/**
 * @brief Take the next argument, or an empty string when they have run out.
 */
static const char *next_arg(printf_state *pf) {
    return *pf->args ? *pf->args++ : nullptr;
}

/**
 * @brief Take the next argument as an integer.
 *
 * A leading quote means "the code of the next character".  A bad number is
 * reported and makes the exit status 1, but printing continues.
 */
static intmax_t arg_int(printf_state *pf, bool is_unsigned) {
    const char *s = next_arg(pf);
    if (!s)
        return 0;
    if (*s == '\'' || *s == '"')
        return (unsigned char)s[1];
    /* The usual argument, a short run of decimal digits. */
    if (*s != '0' || !s[1]) {
        intmax_t n = 0;
        int i = 0;
        while (is_digit(s[i]) && i < 18)
            n = n * 10 + (s[i++] - '0');
        if (i && !s[i])
            return n;
    }
    char *end;
    errno = 0;
    intmax_t v =
        is_unsigned ? (intmax_t)strtoumax(s, &end, 0) : strtoimax(s, &end, 0);
    if (end == s || *end) {
        sh_warn("printf: %s: expected numeric value", s);
        pf->status = 1;
    } else if (errno == ERANGE) {
        sh_warn("printf: %s: out of range", s);
        pf->status = 1;
    }
    return v;
}

/**
 * @brief Take the next argument as a floating-point number.
 */
static double arg_double(printf_state *pf) {
    const char *s = next_arg(pf);
    if (!s)
        return 0;
    if (*s == '\'' || *s == '"')
        return (unsigned char)s[1];
    char *end;
    errno = 0;
    double v = strtod(s, &end);
    if (end == s || *end) {
        sh_warn("printf: %s: expected numeric value", s);
        pf->status = 1;
    } else if (errno == ERANGE && (v == HUGE_VAL || v == -HUGE_VAL)) {
        sh_warn("printf: %s: out of range", s);
        pf->status = 1;
    }
    return v;
}

/** @brief The flags of a conversion. */
enum : unsigned {
    PF_LEFT = 1u << 0,  /* - */
    PF_PLUS = 1u << 1,  /* + */
    PF_SPACE = 1u << 2, /* space */
    PF_ALT = 1u << 3,   /* # */
    PF_ZERO = 1u << 4,  /* 0 */
};

/** @brief A conversion specification, without its conversion character. */
typedef struct pf_spec {
    unsigned flags;
    size_t width;
    size_t prec;
    bool has_prec;
} pf_spec;

/** @brief Widths and precisions stop at 1 MiB, so that `%999999999s` cannot
 *         use up the memory. */
static constexpr intmax_t width_max = 1 << 20;

/**
 * @brief Read a width or a precision, or take it from the arguments for `*`.
 * @param pf  printf state.
 * @param f   Position in the format.
 * @param out Receives the number, 0 if there is none.
 * @return Position in the format after the number, or nullptr if it is too
 *         large (a message has been printed).
 */
static const char *read_number(printf_state *pf, const char *f, intmax_t *out) {
    intmax_t v = 0;
    if (*f == '*') {
        v = arg_int(pf, false);
        f++;
    } else {
        for (; is_digit(*f); f++) {
            if (v <= width_max)
                v = v * 10 + (*f - '0');
        }
    }
    *out = v;
    if (v <= width_max && v >= -width_max)
        return f;
    sh_warn("printf: field width or precision too large");
    pf->status = 1;
    return nullptr;
}

/** @brief Write `n` copies of a character. */
static void out_fill(output *o, char c, size_t n) {
    char run[64];
    memset(run, c, n < sizeof run ? n : sizeof run);
    while (n) {
        size_t k = n < sizeof run ? n : sizeof run;
        out_write(o, run, k);
        n -= k;
    }
}

/** @brief Write text for `%s`, `%b` and `%c`: cut to the precision, padded
 *         to the width. */
static void put_text(const pf_spec *sp, const char *s, size_t n) {
    if (sp->has_prec && n > sp->prec)
        n = sp->prec;
    size_t pad = sp->width > n ? sp->width - n : 0;
    if (pad && !(sp->flags & PF_LEFT))
        out_fill(&out1, ' ', pad);
    if (n)
        out_write(&out1, s, n);
    if (pad && (sp->flags & PF_LEFT))
        out_fill(&out1, ' ', pad);
}

/**
 * @brief Write an integer, as the C library's printf() would.
 *
 * By hand, because each call of that costs more than everything else a
 * `printf '%d'` does.
 *
 * @param sp   The specification.
 * @param conv The conversion: d, i, u, o, x or X.
 * @param v    The value; for all but d and i, its bits are unsigned.
 */
static void put_int(const pf_spec *sp, char conv, intmax_t v) {
    char buf[INT_BUFSZ + 2]; /* an octal uintmax_t has 22 digits */
    static_assert(sizeof buf > 22);
    char *end = buf + sizeof buf;
    char *p = end;
    uintmax_t u = (uintmax_t)v;
    const char *sign = "";
    if (conv == 'd' || conv == 'i') {
        if (v < 0) {
            sign = "-";
            u = -u;
        } else if (sp->flags & PF_PLUS) {
            sign = "+";
        } else if (sp->flags & PF_SPACE) {
            sign = " ";
        }
    }
    if (conv == 'x' || conv == 'X') {
        const char *digits =
            conv == 'x' ? "0123456789abcdef" : "0123456789ABCDEF";
        if (u && (sp->flags & PF_ALT))
            sign = conv == 'x' ? "0x" : "0X";
        for (; u; u >>= 4)
            *--p = digits[u & 15];
    } else if (conv == 'o') {
        for (; u; u >>= 3)
            *--p = (char)('0' + (u & 7));
    } else {
        for (; u; u /= 10)
            *--p = (char)('0' + u % 10);
    }
    size_t n = (size_t)(end - p);
    size_t nsign = strlen(sign);
    /* No precision is a precision of 1: 0 is written "0", but "%.0d" of 0
     * writes nothing. */
    size_t least = sp->has_prec ? sp->prec : 1;
    if (conv == 'o' && (sp->flags & PF_ALT) && least <= n)
        least = n + (n == 0 || *p != '0');
    size_t zeros = least > n ? least - n : 0;
    size_t len = nsign + zeros + n;
    size_t pad = sp->width > len ? sp->width - len : 0;
    if ((sp->flags & (PF_ZERO | PF_LEFT)) == PF_ZERO && !sp->has_prec) {
        zeros += pad;
        pad = 0;
    }
    if (pad && !(sp->flags & PF_LEFT))
        out_fill(&out1, ' ', pad);
    if (nsign)
        out_write(&out1, sign, nsign);
    if (zeros)
        out_fill(&out1, '0', zeros);
    if (n)
        out_write(&out1, p, n);
    if (pad && (sp->flags & PF_LEFT))
        out_fill(&out1, ' ', pad);
}

/** @brief Write a floating-point number, which the C library formats. */
static void put_double(const pf_spec *sp, char conv, double v) {
    char spec[12]; /* "%-+ #0*.*f" */
    size_t n = 0;
    spec[n++] = '%';
    for (int i = 0; i < 5; i++) {
        if (sp->flags & (1u << i))
            spec[n++] = "-+ #0"[i];
    }
    spec[n++] = '*';
    spec[n++] = '.';
    spec[n++] = '*';
    spec[n++] = conv;
    spec[n] = '\0';
    /* A negative precision is none (C23 7.23.6.1). */
    out_printf(&out1, spec, (int)sp->width, sp->has_prec ? (int)sp->prec : -1,
               v);
}

/**
 * @brief Handle one conversion.
 * @param pf printf state.
 * @param f  Points just after the `%`.
 * @return Position of the conversion character, or nullptr to stop (an
 *         error, or `\c` in a `%b` argument).
 */
static const char *convert(printf_state *pf, const char *f) {
    pf_spec sp = {};
    static const char flag_chars[] = "-+ #0";
    for (; *f; f++) {
        const char *k = strchr(flag_chars, *f);
        if (!k)
            break;
        sp.flags |= 1u << (k - flag_chars);
    }
    intmax_t v;
    f = read_number(pf, f, &v);
    if (!f)
        return nullptr;
    if (v < 0) { /* from a `*`: a '-' flag and the width */
        sp.flags |= PF_LEFT;
        v = -v;
    }
    sp.width = (size_t)v;
    if (*f == '.') {
        f = read_number(pf, f + 1, &v);
        if (!f)
            return nullptr;
        sp.has_prec = v >= 0; /* a negative one is as if there were none */
        sp.prec = v >= 0 ? (size_t)v : 0;
    }
    switch (*f) {
    case 'd':
    case 'i':
        put_int(&sp, *f, arg_int(pf, false));
        break;
    case 'u':
    case 'o':
    case 'x':
    case 'X':
        put_int(&sp, *f, arg_int(pf, true));
        break;
    case 'e':
    case 'E':
    case 'f':
    case 'F':
    case 'g':
    case 'G':
        put_double(&sp, *f, arg_double(pf));
        break;
    case 'c': {
        const char *s = next_arg(pf);
        sp.has_prec = false;
        if (s && *s)
            put_text(&sp, s, 1);
        else /* "%c" of an empty or missing argument is a NUL (dash, bash) */
            out_write(&out1, "", 1);
        break;
    }
    case 's': {
        const char *s = next_arg(pf);
        if (s)
            put_text(&sp, s, strlen(s));
        else
            put_text(&sp, "", 0);
        break;
    }
    case 'b': {
        const char *s = next_arg(pf);
        output mem = {.fd = OUT_MEM};
        bool more = out_escaped(&mem, s ? s : "", true);
        put_text(&sp, mem.buf, mem.len);
        free(mem.buf);
        if (!more)
            return nullptr;
        break;
    }
    default:
        sh_warn("printf: %%%c: invalid directive", *f ? *f : ' ');
        pf->status = 1;
        return nullptr;
    }
    return f;
}

static int printf_run(const char *fmt, char **args);

/**
 * @brief The `printf` builtin.
 *
 * The format is reused until the arguments are exhausted, as POSIX
 * requires.
 *
 * @return 0, or 1 if an argument could not be converted.
 */
UNITY_STATIC int builtin_printf(int argc, char **argv) {
    int i = 1;
    const char *var = nullptr;
    if (i < argc && argv[i][0] == '-' && argv[i][1] == 'v') {
        /* -v name, or -vname: assign the output instead of writing it. */
        var = argv[i][2] ? argv[i] + 2 : argv[++i];
        i++;
        if (!var) {
            sh_warn("printf: -v: requires an argument");
            return 2;
        }
        if (!is_name(var)) {
            sh_warn("printf: %s: bad variable name", var);
            return 2;
        }
    }
    if (i < argc && streq(argv[i], "--"))
        i++;
    if (i >= argc) {
        sh_warn("printf: usage: printf [-v var] format [argument ...]");
        return 2;
    }
    if (var) {
        /* The output goes to memory, then into the variable. Nothing in
         * printf_run() leaves early by longjmp, so out1 is always put back
         * before var_set(), which can (a readonly variable). */
        output saved = out1;
        out1 = (output){.fd = OUT_MEM};
        int status = printf_run(argv[i], argv + i + 1);
        output mem = out1;
        out1 = saved;
        const char *val =
            arena_strndup(&scratch, mem.buf ? mem.buf : "", mem.len);
        free(mem.buf);
        /* Standing in for a subshell or a pipeline stage (run_pure()), the
         * assignment is lost, as it would be in the child, while readonly
         * and integer-arithmetic errors still fire. */
        if (pure_subshell) {
            varscope vs;
            scope_push(&vs, true, false);
            var_set_n(var, strlen(var), val, 0);
            scope_pop();
            return status;
        }
        var_set_n(var, strlen(var), val, 0);
        return status;
    }
    return printf_run(argv[i], argv + i + 1);
}

/**
 * @brief Format and write: the body of `printf` after its options.
 * @param fmt  The format.
 * @param args The arguments, nullptr-terminated.
 * @return 0, or 1 if an argument could not be converted.
 */
static int printf_run(const char *fmt, char **args) {
    size_t fmt_len = strlen(fmt);
    const char *fmt_end = fmt + fmt_len;
    printf_state pf = {.args = args};

    /* The format is reused until the arguments run out. */
    for (;;) {
        char **before = pf.args;
        for (const char *f = fmt; f < fmt_end; f++) {
            if (*f == '\\') {
                char esc[6] = {'\\'};
                size_t len = 1;
                /* Take one escape: \X or up to three octal digits. */
                if (f[1] >= '0' && f[1] <= '7') {
                    while (len < 4 && f[len] >= '0' && f[len] <= '7') {
                        esc[len] = f[len];
                        len++;
                    }
                } else if (f[1]) {
                    esc[len] = f[len];
                    len++;
                }
                out_escaped(&out1, esc, false);
                f += len - 1;
            } else if (*f != '%') {
                size_t span = simd_find_any4(f, (size_t)(fmt_end - f), '%',
                                             '\\', '%', '\\');
                out_write(&out1, f, span);
                f += span - 1;
            } else if (f[1] == '%') {
                out_putc(&out1, '%');
                f++;
            } else {
                f = convert(&pf, f + 1);
                if (!f)
                    return pf.status;
            }
        }
        if (pf.args == before || !*pf.args)
            break;
    }
    return pf.status;
}
