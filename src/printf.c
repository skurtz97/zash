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
#include "zvec.h"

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
bool out_escaped(output *o, const char *s, bool echo_style) {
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

/**
 * @brief Copy a width or precision into a conversion specification.
 * @param pf   printf state (a `*` takes its value from the next argument).
 * @param f    Position in the format.
 * @param spec Specification being built.
 * @param n    Receives the new length of `spec`.
 * @param dot  Length of `spec` before the '.' that starts this precision,
 *             or 0 when this is the width.
 * @return Position in the format after the number.
 */
static const char *copy_number(printf_state *pf, const char *f, char *spec,
                               size_t *n, size_t dot) {
    /* Cap width/precision at 1 MiB so `%999999999s` / `%*f` cannot OOM. */
    constexpr intmax_t width_max = 1 << 20;
    if (*f == '*') {
        intmax_t v = arg_int(pf, false);
        /*
         * C99: a negative precision is as if the precision were omitted,
         * so drop the '.' as well; a negative width is a '-' flag, which
         * snprintf() reads from the "%*d" this writes.
         */
        if (dot && v < 0) {
            *n = dot;
            return f + 1;
        }
        if (v > width_max || v < -width_max) {
            sh_warn("printf: field width or precision too large");
            pf->status = 1;
            return nullptr;
        }
        *n += (size_t)snprintf(spec + *n, 24, "%jd", v);
        return f + 1;
    }
    intmax_t v = 0;
    bool overflow = false;
    const char *start = f;
    while (isdigit((unsigned char)*f)) {
        if (v > width_max)
            overflow = true;
        else
            v = v * 10 + (*f - '0');
        f++;
    }
    if (f == start)
        return f;
    if (overflow || v > width_max) {
        sh_warn("printf: field width or precision too large");
        pf->status = 1;
        return nullptr;
    }
    *n += (size_t)snprintf(spec + *n, 24, "%jd", v);
    return f;
}

/**
 * @brief Fast direct integer formatting for `%d`/`%i`/`%u`/`%x`/`%X` with
 *        optional `-`/`0` flags and width (no libc vsnprintf/locale overhead).
 */
static void fmt_int_fast(uintmax_t u, bool neg, int base, bool upper,
                         size_t width, bool left, bool zero) {
    static const char hex_lo[16] = "0123456789abcdef";
    static const char hex_hi[16] = "0123456789ABCDEF";
    const char *digs = upper ? hex_hi : hex_lo;
    char tmp[32];
    size_t len = 0;
    do {
        tmp[len++] = digs[u % (unsigned)base];
        u /= (unsigned)base;
    } while (u);
    size_t total = len + (neg ? 1 : 0);
    size_t pad = width > total ? width - total : 0;
    if (!left && !zero) {
        while (pad--)
            out_putc(&out1, ' ');
    }
    if (neg)
        out_putc(&out1, '-');
    if (!left && zero) {
        while (pad--)
            out_putc(&out1, '0');
    }
    while (len--)
        out_putc(&out1, tmp[len]);
    if (left) {
        while (pad--)
            out_putc(&out1, ' ');
    }
}

/**
 * @brief Handle one conversion.
 * @param pf printf state.
 * @param f  Points just after the `%`.
 * @return Position of the conversion character, or nullptr to stop (an
 *         error, or `\c` in a `%b` argument).
 */
static const char *convert(printf_state *pf, const char *f) {
    /* Fast path for common integer specs: %d, %i, %u, %x, %X with optional
     * '-' or '0' flags and literal width (e.g. %05d, %-8u, %04X). */
    const char *p = f;
    bool left = false;
    bool zero = false;
    while (*p == '-' || *p == '0') {
        if (*p == '-')
            left = true;
        else
            zero = true;
        p++;
    }
    size_t w = 0;
    bool w_ok = true;
    while (isdigit((unsigned char)*p)) {
        if (w > (size_t)width_max)
            w_ok = false;
        else
            w = w * 10 + (size_t)(*p - '0');
        p++;
    }
    if (w_ok && w <= (size_t)width_max &&
        (*p == 'd' || *p == 'i' || *p == 'u' || *p == 'x' || *p == 'X')) {
        if (*p == 'd' || *p == 'i') {
            intmax_t v = arg_int(pf, false);
            bool neg = v < 0;
            uintmax_t u = neg ? (uintmax_t)0 - (uintmax_t)v : (uintmax_t)v;
            fmt_int_fast(u, neg, 10, false, w, left, zero && !left);
        } else {
            uintmax_t u = (uintmax_t)arg_int(pf, true);
            fmt_int_fast(u, false, *p == 'u' ? 10 : 16, *p == 'X', w, left,
                         zero && !left);
        }
        return p;
    }

    char spec[64];
    size_t n = 0;
    int nflags = 0;
    spec[n++] = '%';
    while (*f && strchr("-+ #0", *f)) {
        if (nflags++ < 5)
            spec[n++] = *f;
        f++;
    }
    f = copy_number(pf, f, spec, &n, 0);
    if (!f)
        return nullptr;
    if (*f == '.') {
        size_t dot = n;
        spec[n++] = '.';
        f = copy_number(pf, f + 1, spec, &n, dot);
        if (!f)
            return nullptr;
    }
    switch (*f) {
    case 'd':
    case 'i':
        spec[n++] = 'j';
        spec[n++] = 'd';
        spec[n] = '\0';
        out_printf(&out1, spec, arg_int(pf, false));
        break;
    case 'u':
    case 'o':
    case 'x':
    case 'X':
        spec[n++] = 'j';
        spec[n++] = *f;
        spec[n] = '\0';
        out_printf(&out1, spec, (uintmax_t)arg_int(pf, true));
        break;
    case 'e':
    case 'E':
    case 'f':
    case 'F':
    case 'g':
    case 'G':
        spec[n++] = *f;
        spec[n] = '\0';
        out_printf(&out1, spec, arg_double(pf));
        break;
    case 'c': {
        const char *s = next_arg(pf);
        spec[n++] = 'c';
        spec[n] = '\0';
        if (s && *s)
            out_printf(&out1, spec, *s);
        else /* "%c" of an empty or missing argument is a NUL (dash, bash) */
            out_write(&out1, "", 1);
        break;
    }
    case 's': {
        const char *s = next_arg(pf);
        if (n == 1) { /* a bare "%s": there is nothing to pad or truncate */
            out_puts(&out1, s ? s : "");
            break;
        }
        spec[n++] = 's';
        spec[n] = '\0';
        out_printf(&out1, spec, s ? s : "");
        break;
    }
    case 'b': {
        const char *s = next_arg(pf);
        output mem = {.fd = OUT_MEM};
        bool more = out_escaped(&mem, s ? s : "", true);
        if (n == 1) {
            out_write(&out1, mem.buf, mem.len);
        } else {
            out_putc(&mem, '\0');
            spec[n++] = 's';
            spec[n] = '\0';
            out_printf(&out1, spec, mem.buf);
        }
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

/**
 * @brief The `printf` builtin.
 *
 * The format is reused until the arguments are exhausted, as POSIX
 * requires.
 *
 * @return 0, or 1 if an argument could not be converted.
 */
int builtin_printf(int argc, char **argv) {
    int i = 1;
    if (i < argc && !strcmp(argv[i], "--"))
        i++;
    if (i >= argc) {
        sh_warn("printf: usage: printf format [argument ...]");
        return 2;
    }
    const char *fmt = argv[i];
    size_t fmt_len = strlen(fmt);
    const char *fmt_end = fmt + fmt_len;
    printf_state pf = {.args = argv + i + 1};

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
                size_t span =
                    zvec_find_any4(f, (size_t)(fmt_end - f), '%', '\\', '%',
                                   '\\');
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
