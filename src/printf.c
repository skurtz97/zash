/*
 * printf.c: the printf builtin and backslash-escape output shared with
 * echo.
 */
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "exec.h"

/*
 * Write `s`, interpreting backslash escapes.  In echo style (echo, and
 * printf's %b) an octal escape is \0ooo and \c stops all output, in which
 * case false is returned.  In format style an octal escape is \ooo.
 */
bool out_escaped(struct output *o, const char *s, bool echo_style) {
    for (; *s; s++) {
        if (*s != '\\') {
            out_putc(o, *s);
            continue;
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
                 * \ddd in a format; \0ddd (and, as other shells allow,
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

struct pf {
    char **args;
    int status;
};

static const char *next_arg(struct pf *pf) {
    return *pf->args ? *pf->args++ : nullptr;
}

static intmax_t arg_int(struct pf *pf) {
    const char *s = next_arg(pf);
    if (!s)
        return 0;
    if (*s == '\'' || *s == '"')
        return (unsigned char)s[1];
    char *end;
    errno = 0;
    intmax_t v = strtoimax(s, &end, 0);
    if (errno == ERANGE && *s != '-')
        v = (intmax_t)strtoumax(s, &end, 0);
    if (end == s || *end) {
        sh_warn("printf: %s: expected numeric value", s);
        pf->status = 1;
    }
    return v;
}

static double arg_double(struct pf *pf) {
    const char *s = next_arg(pf);
    if (!s)
        return 0;
    if (*s == '\'' || *s == '"')
        return (unsigned char)s[1];
    char *end;
    double v = strtod(s, &end);
    if (end == s || *end) {
        sh_warn("printf: %s: expected numeric value", s);
        pf->status = 1;
    }
    return v;
}

/* Copy a run of digits, or the value of a "*" argument, into the spec. */
static const char *copy_number(struct pf *pf, const char *f, char *spec,
                               size_t *n) {
    if (*f == '*') {
        *n += (size_t)snprintf(spec + *n, 16, "%d", (int)arg_int(pf));
        return f + 1;
    }
    int digits = 0;
    while (isdigit((unsigned char)*f)) {
        if (digits++ < 9)
            spec[(*n)++] = *f;
        f++;
    }
    return f;
}

/*
 * Handle one conversion.  `f` points after the '%'.  Returns the position
 * of the conversion character, or nullptr to stop (error, or \c in %b).
 */
static const char *convert(struct pf *pf, const char *f) {
    char spec[64];
    size_t n = 0;
    int nflags = 0;
    spec[n++] = '%';
    while (*f && strchr("-+ #0", *f)) {
        if (nflags++ < 5)
            spec[n++] = *f;
        f++;
    }
    f = copy_number(pf, f, spec, &n);
    if (*f == '.') {
        spec[n++] = '.';
        f = copy_number(pf, f + 1, spec, &n);
    }
    switch (*f) {
    case 'd':
    case 'i':
        spec[n++] = 'j';
        spec[n++] = 'd';
        spec[n] = '\0';
        out_printf(&out1, spec, arg_int(pf));
        break;
    case 'u':
    case 'o':
    case 'x':
    case 'X':
        spec[n++] = 'j';
        spec[n++] = *f;
        spec[n] = '\0';
        out_printf(&out1, spec, (uintmax_t)arg_int(pf));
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
        break;
    }
    case 's': {
        const char *s = next_arg(pf);
        spec[n++] = 's';
        spec[n] = '\0';
        out_printf(&out1, spec, s ? s : "");
        break;
    }
    case 'b': {
        const char *s = next_arg(pf);
        struct output mem = {.fd = OUT_MEM};
        bool more = out_escaped(&mem, s ? s : "", true);
        out_putc(&mem, '\0');
        spec[n++] = 's';
        spec[n] = '\0';
        out_printf(&out1, spec, mem.buf);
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

int builtin_printf(int argc, char **argv) {
    int i = 1;
    if (i < argc && !strcmp(argv[i], "--"))
        i++;
    if (i >= argc) {
        sh_warn("printf: usage: printf format [argument ...]");
        return 2;
    }
    const char *fmt = argv[i];
    struct pf pf = {.args = argv + i + 1};

    /* The format is reused until the arguments run out. */
    for (;;) {
        char **before = pf.args;
        for (const char *f = fmt; *f; f++) {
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
                out_putc(&out1, *f);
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
