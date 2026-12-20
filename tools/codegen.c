/**
 * @file codegen.c
 * @brief codegen: what the compiler made of zash.
 *
 *     codegen top  [-n N] [-s KEY] DIR            where the code is
 *     codegen show [-a] DIR FUNCTION|FILE:LINE    source, code and remarks
 *     codegen opt  [-n N] DIR [FUNCTION]          what was not optimised
 *     codegen diff [-n N] OLD NEW [FUNCTION]      what a change did
 *     codegen dump DIR FILE                       where a dump failed
 *     codegen bench [-a] [-n N] COUNTED OLD NEW RESULTS
 *                                                 what a benchmark runs
 *
 * DIR is what tools/codegen/build.sh leaves of a z/OS build (`make
 * zos-codegen`): for every source file the compiler's listing, its
 * optimisation record and the same code with source lines; AMBLIST's map
 * of the program; and a copy of the source.  All of it is text, so the
 * directory can be copied from z/OS and read on another system.
 *
 * A remark says what stopped an optimisation and a count says how much
 * code there is; which of it matters only a benchmark can say.  `bench`
 * reads what tools/codegen/bench.sh measured, and names the functions a
 * change altered among those each workload enters.
 */
#include "mvsfmt.h"
#include "shell.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#ifdef ZASH_FUZZ
#include <setjmp.h>
static jmp_buf fuzz_failed;
#define GIVE_UP() longjmp(fuzz_failed, 1)
#else
#define GIVE_UP() exit(2)
#endif

/* ---- memory and strings ----------------------------------------------- */

/** @brief Strings and sources, kept until the program ends. */
static arena *keep;

[[noreturn]] static void fail(const char *fmt, ...) PRINTFLIKE(1, 2);

/** @brief Says why there is no going on, and ends the program. */
static void fail(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
#ifndef ZASH_FUZZ
    fflush(stdout);
    fputs("codegen: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
#endif
    va_end(ap);
    GIVE_UP();
}

/** @brief Does a string start with another? */
static bool starts(const char *s, const char *prefix) {
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

/** @brief Zeroed storage for @p n elements, released with the arena. */
static void *zeroed(arena *a, size_t n, size_t size) {
    size_t bytes = 0;
    if (ckd_mul(&bytes, n, size))
        fail("out of memory");
    void *p = arena_alloc(a, bytes);
    memset(p, 0, bytes);
    return p;
}

/** @brief An interned string: equal strings are the same pointer. */
typedef struct interned {
    struct interned *next;
    const char *s;
    uint32_t hash;
    uint32_t number; /**< for whoever uses the string as a key */
} interned;

static constexpr size_t INTERN_SLOTS = (size_t)1 << 16;
static interned *intern_table[INTERN_SLOTS];

/** @brief The one entry for a string of @p n bytes. */
static interned *intern_entry(const char *s, size_t n) {
    uint32_t h = 2'166'136'261u; /* FNV-1a */
    for (size_t i = 0; i < n; i++)
        h = (h ^ (unsigned char)s[i]) * 16'777'619u;
    interned **slot = &intern_table[h % INTERN_SLOTS];
    for (interned *e = *slot; e != nullptr; e = e->next)
        if (e->hash == h && strncmp(e->s, s, n) == 0 && e->s[n] == '\0')
            return e;
    interned *e = arena_alloc(keep, sizeof *e);
    *e = (interned){.next = *slot, .s = arena_strndup(keep, s, n), .hash = h};
    *slot = e;
    return e;
}

/** @brief Interns the first @p n bytes of a string. */
static const char *intern_n(const char *s, size_t n) {
    return intern_entry(s, n)->s;
}

/** @brief Interns a string. */
static const char *intern(const char *s) {
    return intern_n(s, strlen(s));
}

/** @brief A line being put together; what does not fit is left off. */
typedef struct linebuf {
    char s[2048];
    size_t n;
} linebuf;

static void add(linebuf *t, const char *fmt, ...) PRINTFLIKE(2, 3);

/** @brief Appends to a line, as printf() does. */
static void add(linebuf *t, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(t->s + t->n, sizeof t->s - t->n, fmt, ap);
    va_end(ap);
    if (n > 0)
        t->n += (size_t)n;
    if (t->n >= sizeof t->s)
        t->n = sizeof t->s - 1;
}

/** @brief Appends one character to a line. */
static void addc(linebuf *t, char c) {
    if (t->n < sizeof t->s - 1) {
        t->s[t->n++] = c;
        t->s[t->n] = '\0';
    }
}

/* ---- reading ---------------------------------------------------------- */

/**
 * @brief Converts text to ASCII if it looks like EBCDIC.
 *
 * The compiler, AMBLIST and LE write IBM-1047.  Whether the system has
 * converted that on the way in depends on tags and on _BPXK_AUTOCVT, and
 * for a copy on another system nobody has; the text itself says.
 */
static void to_ascii(char *s, size_t n) {
    if (mvs_guess_charset((unsigned char *)s, n < 4096 ? n : 4096) ==
        CHARSET_EBCDIC)
        mvs_from_ebcdic(s, n);
}

/**
 * @brief Reads a whole text file.
 * @param a Where to put the text.
 * @return The text, NUL terminated, or nullptr with errno set if the file
 *         cannot be opened.
 */
static char *slurp(arena *a, const char *path) {
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return nullptr;
    size_t n = 0;
    char *text = read_fd_all(fd, 0, false, &n);
    int saved = errno;
    close(fd);
    if (text == nullptr)
        fail("%s: %s", path, strerror(saved));
    to_ascii(text, n);
    char *s = arena_strndup(a, text, n);
    free(text);
    return s;
}

/** @brief Cuts the next line off a text, without its trailing blanks. */
static char *next_line(char **rest) {
    char *s = *rest;
    if (*s == '\0')
        return nullptr;
    char *e = s + strcspn(s, "\n");
    *rest = *e == '\0' ? e : e + 1;
    while (e > s && (e[-1] == ' ' || e[-1] == '\r'))
        e--;
    *e = '\0';
    return s;
}

/** @brief The first character of a string that is not a blank. */
static char *skip_blanks(char *s) {
    return s + strspn(s, " \t");
}

/** @brief Splits a line at blanks, in place. */
static size_t fields(char *s, char **w, size_t max) {
    size_t n = 0;
    for (s = strtok(s, " \t"); s != nullptr && n < max;
         s = strtok(nullptr, " \t"))
        w[n++] = s;
    return n;
}

/** @brief The value of a hexadecimal digit, or -1. */
static int hexval(char c) {
    static const char digits[] = "0123456789ABCDEF";
    const char *p =
        c == '\0' ? nullptr : strchr(digits, toupper((unsigned char)c));
    return p == nullptr ? -1 : (int)(p - digits);
}

/** @brief A hexadecimal number; IPCS writes 00000050_082FF080. */
static uint64_t hex(const char *s) {
    uint64_t v = 0;
    for (; hexval(*s) >= 0 || *s == '_'; s++)
        if (*s != '_')
            v = v * 16 + (uint64_t)hexval(*s);
    return v;
}

/** @brief Is the whole string a hexadecimal number? */
static bool is_hex(const char *s) {
    if (*s == '\0')
        return false;
    for (; *s != '\0'; s++)
        if (hexval(*s) < 0 && *s != '_')
            return false;
    return true;
}
/* ---- a build ---------------------------------------------------------- */

/** @brief One instruction, or one block of inline assembly (op "ASM"). */
typedef struct insn {
    const char *op;
    const char *args; /**< normalised: see clean_args() */
    const char *obj;  /**< object code in hexadecimal */
    const char *file; /**< of the source line it is for, or "" */
    const char *via;  /**< "file:line<file:line" it was inlined at, or "" */
    uint32_t line;
    uint32_t off; /**< from the function's entry point */
    uint32_t len;
    int32_t hop; /**< instructions from here to the branch target, or 0 */
} insn;

/** @brief One function. */
typedef struct routine {
    const char *file;
    const char *name;
    const char *key; /**< name without the compiler's numbering of clones */
    insn *code;
    size_t n, cap;
    uint32_t bytes;
    uint32_t frame;
    uint64_t loc; /**< entry point, as an offset into the program's code */
    bool mapped;
} routine;

/** @brief One thing the optimiser said, with how often it did. */
typedef struct remark {
    const char *kind; /**< Missed, Passed or Analysis */
    const char *pass;
    const char *name;
    const char *func;
    const char *callee;
    const char *file;
    const char *text;
    uint32_t line;
    uint32_t copies; /**< how often the compiler said it */
    double figure;   /**< cost of inlining, of reloads */
    double limit;
} remark;

/** @brief A source file as the build had it. */
typedef struct source_file {
    const char *path;
    char **line;
    size_t n;
} source_file;

/** @brief All that is known of one build of zash. */
typedef struct build {
    const char *dir;
    unsigned id; /**< one directory can be loaded twice */
    routine *f;
    size_t nf, capf;
    remark *r;
    size_t nr, capr;
    source_file *s;
    size_t ns, caps;
} build;

/** @brief One line of the source, without its indentation. */
static const char *quote(build *b, const char *file, uint32_t line) {
    source_file *s = nullptr;
    for (size_t i = 0; i < b->ns && s == nullptr; i++)
        if (b->s[i].path == file)
            s = &b->s[i];
    if (s == nullptr) {
        GROW_ARRAY(b->s, b->caps, b->ns + 1, 16);
        s = &b->s[b->ns++];
        *s = (source_file){.path = file};
        linebuf path = {};
        add(&path, "%s/%s", b->dir, file);
        char *rest = slurp(keep, path.s);
        size_t cap = 0;
        for (char *l; rest != nullptr && (l = next_line(&rest)) != nullptr;) {
            GROW_ARRAY(s->line, cap, s->n + 1, 16);
            s->line[s->n++] = skip_blanks(l);
        }
    }
    return line >= 1 && line <= s->n ? s->line[line - 1] : "";
}

/** @brief A path's last component. */
static const char *base_name(const char *path) {
    const char *p = strrchr(path, '/');
    return p == nullptr ? path : p + 1;
}

/* ---- the listing ------------------------------------------------------ */

/** @brief Where a label of the function being read is. */
typedef struct label {
    const char *name;
    size_t at;
} label;

/** @brief Is this a line of object code: " 0000001E  E360 5030 0004 ..."? */
static bool is_code(const char *s) {
    if (*s++ != ' ')
        return false;
    for (int i = 0; i < 8; i++)
        if (hexval(*s++) < 0)
            return false;
    return s[0] == ' ' && s[1] == ' ';
}

/** @brief The hexadecimal digits of a piece of a line, joined. */
static void add_object(linebuf *t, const char *s, size_t width) {
    for (size_t i = 0; i < width && s[i] != '\0'; i++)
        if (hexval(s[i]) >= 0)
            addc(t, s[i]);
}

/**
 * @brief An instruction's operands, the same in two builds if the code is.
 *
 * A label becomes L#, and a load from the ADA names the symbol (@p note,
 * from the listing's comment) and not the slot it has in this build.
 */
static const char *clean_args(const char *s, const char *note) {
    linebuf t = {};
    bool noted = note == nullptr;
    while (*s != '\0') {
        if (starts(s, "L#")) {
            for (s += 2; isalpha((unsigned char)*s) || *s == '_' || *s == '.';)
                s++;
            while (isdigit((unsigned char)*s) || *s == '_')
                s++;
            add(&t, "L#");
        } else if (starts(s, "@@A")) {
            for (s += 3; isdigit((unsigned char)*s);)
                s++;
            add(&t, "@@A");
        } else if (!noted && *s == ',') {
            s += s[1] == '-' ? 2 : 1;
            while (isdigit((unsigned char)*s))
                s++;
            add(&t, ",=%s", note);
            noted = true;
        } else {
            addc(&t, *s++);
        }
    }
    return intern(t.s);
}

/** @brief Adds an instruction, to be filled in, to a function. */
static insn *new_insn(routine *f) {
    GROW_ARRAY(f->code, f->cap, f->n + 1, 16);
    insn *i = &f->code[f->n++];
    *i = (insn){.file = "", .via = ""};
    return i;
}

/** @brief Adds the functions of one listing to the build. */
static void read_listing(build *b, const char *file, char *rest) {
    routine *f = nullptr;
    bool started = false; /* past the entry point */
    bool in_asm = false;  /* in a block of inline assembly */
    uint64_t entry = 0;   /* offset of the entry point in the listing */
    uint64_t asm_off = 0;
    linebuf asm_text = {}, asm_obj = {}, note = {};
    label *labels = nullptr, *jumps = nullptr;
    size_t nlabels = 0, caplabels = 0, njumps = 0, capjumps = 0;

    for (char *s; (s = next_line(&rest)) != nullptr;) {
        char *t = skip_blanks(s);
        if (starts(t, "> Begin Function :")) {
            GROW_ARRAY(b->f, b->capf, b->nf + 1, 16);
            f = &b->f[b->nf++];
            *f = (routine){.file = file, .name = intern(strrchr(t, ' ') + 1)};
            linebuf key = {};
            for (const char *p = f->name; *p != '\0'; p++)
                if (!(isdigit((unsigned char)*p) && strchr(f->name, '.') &&
                      p > strchr(f->name, '.')))
                    addc(&key, *p);
            f->key = intern(key.s);
            started = in_asm = false;
            nlabels = njumps = 0;
            note = (linebuf){};
            continue;
        }
        if (f == nullptr)
            continue;
        if (starts(t, "> End Function :")) {
            for (size_t j = 0; j < njumps; j++)
                for (size_t l = 0; l < nlabels; l++)
                    if (labels[l].name == jumps[j].name && labels[l].at < f->n)
                        f->code[jumps[j].at].hop =
                            (int32_t)labels[l].at - (int32_t)jumps[j].at;
            f = nullptr;
            continue;
        }
        if (starts(t, "> Inline Assembly --- Begin")) {
            in_asm = true;
            asm_text = asm_obj = (linebuf){};
            continue;
        }
        if (starts(t, "> Inline Assembly --- End")) {
            in_asm = false;
            if (asm_obj.n == 0)
                continue;
            insn *i = new_insn(f);
            i->op = intern("ASM");
            i->args = intern(asm_text.s);
            i->obj = intern(asm_obj.s);
            i->off = (uint32_t)(asm_off - entry);
            i->len = (uint32_t)(asm_obj.n / 2);
            f->bytes += i->len;
            continue;
        }
        if (in_asm) {
            if (*t == '*') {
                /* Its labels are numbered: TR12T and TR13T are one text. */
                add(&asm_text, "%s", asm_text.n ? "; " : "");
                for (t = skip_blanks(t + 1); *t != '\0'; t++) {
                    if (*t == ' ' && t[1] == ' ')
                        continue;
                    addc(&asm_text, *t);
                    if (starts(t, "TR") && isdigit((unsigned char)t[2])) {
                        add(&asm_text, "R");
                        for (t++; isdigit((unsigned char)t[1]);)
                            t++;
                    }
                }
            } else if (is_code(s)) {
                if (asm_obj.n == 0)
                    asm_off = hex(s + 1);
                add_object(&asm_obj, s + 11, 20);
            } else if (hexval(*t) >= 0 && strchr(t, ':') == nullptr) {
                add_object(&asm_obj, t, 20);
            }
            continue;
        }
        if (is_code(s)) {
            if (!started || strlen(s) <= 31 || starts(s + 31, "DC "))
                continue;
            if (f->n == 0)
                entry = hex(s + 1);
            linebuf obj = {};
            add_object(&obj, s + 11, 14);
            char *args = strchr(s + 31, ' ');
            if (args != nullptr)
                *args++ = '\0';
            args = args == nullptr ? s + strlen(s) : skip_blanks(args);
            const char *to = strstr(args, "L#BB");
            if (to != nullptr) {
                size_t n = strspn(to, "L#B0123456789_");
                GROW_ARRAY(jumps, capjumps, njumps + 1, 16);
                jumps[njumps++] = (label){intern_n(to, n), f->n};
            }
            insn *i = new_insn(f);
            i->op = intern(s + 31);
            i->args = clean_args(args, note.n ? note.s : nullptr);
            i->obj = intern(obj.s);
            i->off = (uint32_t)(hex(s + 1) - entry);
            i->len = (uint32_t)(obj.n / 2);
            f->bytes += i->len;
            note = (linebuf){};
            if (f->frame == 0 && starts(i->args, "4,-") &&
                (streq(i->op, "AGHI") || streq(i->op, "AGFI") ||
                 streq(i->op, "LAY")))
                f->frame = (uint32_t)strtoul(i->args + 3, nullptr, 10);
            continue;
        }
        size_t n = strlen(t);
        if (n > 1 && t[n - 1] == ':') {
            t[n - 1] = '\0';
            if (streq(t, f->name)) {
                started = true;
            } else if (starts(t, "L#BB")) {
                GROW_ARRAY(labels, caplabels, nlabels + 1, 16);
                labels[nlabels++] = (label){intern(t), f->n};
            }
            continue;
        }
        /* "* Load xmalloc+8 from offset 64" is about the next line. */
        if (starts(t, "* Load ") && strstr(t, " from offset ") != nullptr) {
            *strstr(t, " from offset ") = '\0';
            note = (linebuf){};
            add(&note, "%s", clean_args(t + 7, nullptr));
        }
    }
    free(labels);
    free(jumps);
}

/* ---- source lines ----------------------------------------------------- */

/**
 * @brief Reads "src/a.c:12:3 @[ src/b.c:40:7 ]" into @p to.
 * @return Whether it is a place.
 */
static bool read_place(char *s, insn *to) {
    char *w[32];
    size_t n = 0;
    for (s = strtok(s, " @[]"); s != nullptr && n < 32;
         s = strtok(nullptr, " @[]"))
        w[n++] = s;
    linebuf via = {};
    for (size_t i = 0; i < n; i++) {
        char *colon = strchr(w[i], ':');
        if (colon == nullptr || !isdigit((unsigned char)colon[1]))
            return false;
        unsigned long line = strtoul(colon + 1, nullptr, 10);
        *colon = '\0';
        if (i == 0) {
            to->file = intern(w[0]);
            to->line = (uint32_t)line;
        } else {
            add(&via, "%s%s:%lu", via.n ? "<" : "", base_name(w[i]), line);
        }
    }
    to->via = intern(via.s);
    return n > 0;
}

/**
 * @brief Gives a file's instructions their source lines.
 *
 * The listing has none.  The same compilation with -S -g1 does, and -g1
 * changes no instruction; that the two agree is checked one by one.
 */
static void read_places(build *b, size_t first, const char *path, char *rest) {
    routine *f = nullptr;
    size_t next = first, i = 0;
    bool in_asm = false, asm_code = false;
    insn at = {.file = "", .via = ""};
    for (char *s; (s = next_line(&rest)) != nullptr;) {
        if (starts(s, "L#func_begin") && strstr(s, " DS ") != nullptr) {
            if (next == b->nf)
                fail("%s: more functions than the listing", path);
            f = &b->f[next++];
            i = 0;
            at = (insn){.file = "", .via = ""};
            continue;
        }
        if (f == nullptr)
            continue;
        if (starts(s, "L#func_end") && strstr(s, " DS ") != nullptr) {
            if (i != f->n)
                fail("%s: %s has %zu instructions, the listing %zu", path,
                     f->name, i, f->n);
            f = nullptr;
            continue;
        }
        bool code = *s == ' ' && islower((unsigned char)s[1]);
        if (starts(s, "* Start of InlineAsm")) {
            in_asm = true;
            asm_code = false;
            continue;
        }
        if (starts(s, "* End of InlineAsm")) {
            in_asm = false;
            if (!asm_code)
                continue;
            code = true;
            s = " asm";
        } else if (in_asm) {
            asm_code |= *s != '*' && *s != '\0';
            continue;
        }
        if (code) {
            size_t n = strcspn(s + 1, " ");
            if (i == f->n || strlen(f->code[i].op) != n ||
                strncasecmp(f->code[i].op, s + 1, n) != 0)
                fail("%s: %s: instruction %zu is %.*s, the listing has %s",
                     path, f->name, i + 1, (int)n, s + 1,
                     i == f->n ? "no more" : f->code[i].op);
            f->code[i].file = at.file;
            f->code[i].line = at.line;
            f->code[i].via = at.via;
            i++;
        } else if (starts(s, "* FileNo:")) {
            char *line = strstr(s, " Line:");
            if (*at.file == '\0' && line != nullptr) {
                at.file = f->file;
                at.line = (uint32_t)strtoul(line + 6, nullptr, 10);
            }
        } else if (starts(s, "* ") && strchr(s, ':') != nullptr) {
            insn here = {.file = "", .via = ""};
            if (read_place(s + 2, &here))
                at = here;
        }
    }
    if (next != b->nf)
        fail("%s: fewer functions than the listing", path);
}
/* ---- optimisation remarks --------------------------------------------- */

/** @brief Takes the quotes off a YAML scalar, in place. */
static char *unquote(char *s) {
    s = skip_blanks(s);
    size_t n = strlen(s);
    if (n < 2 || (*s != '\'' && *s != '"') || s[n - 1] != *s)
        return s;
    char q = *s;
    char *to = s;
    s[n - 1] = '\0';
    for (const char *p = s + 1; *p != '\0'; p++) {
        if (q == '\'' && p[0] == '\'' && p[1] == '\'') {
            p++;
        } else if (q == '"' && p[0] == '\\' && p[1] != '\0') {
            p++;
            *to++ = *p == 'n' ? ' ' : *p;
            continue;
        }
        *to++ = *p;
    }
    *to = '\0';
    return s;
}

/** @brief Adds a remark to the build, or counts it if it is there. */
static void add_remark(build *b, remark r, const linebuf *t) {
    if (r.kind == nullptr || streq(r.name, "InstructionMix"))
        return;
    r.text = intern(t->s);
    linebuf key = {};
    add(&key, "%u|%s|%s|%s|%s:%u|%s|%s", b->id, r.pass, r.name, r.func, r.file,
        r.line, r.callee, r.text);
    interned *w = intern_entry(key.s, key.n);
    if (w->number == 0) {
        GROW_ARRAY(b->r, b->capr, b->nr + 1, 16);
        b->r[b->nr++] = r;
        w->number = (uint32_t)b->nr;
    }
    b->r[w->number - 1].copies++;
}

/** @brief Reads what -fsave-optimization-record wrote for one file. */
static void read_remarks(build *b, char *rest) {
    static const remark empty = {
        .pass = "",
        .name = "",
        .func = "",
        .callee = "",
        .file = "",
        .text = "",
    };
    remark r = empty;
    linebuf t = {};
    for (char *s; (s = next_line(&rest)) != nullptr;) {
        if (starts(s, "--- !")) {
            add_remark(b, r, &t);
            r = empty;
            r.kind = intern(s + 5);
            t = (linebuf){};
        } else if (starts(s, "Pass:")) {
            r.pass = intern(skip_blanks(s + 5));
        } else if (starts(s, "Name:")) {
            r.name = intern(skip_blanks(s + 5));
        } else if (starts(s, "Function:")) {
            r.func = intern(unquote(s + 9));
        } else if (starts(s, "DebugLoc:")) {
            char *line = strstr(s, "Line: ");
            char *file = strstr(s, "File: ");
            if (line != nullptr && file != nullptr) {
                r.line = (uint32_t)strtoul(line + 6, nullptr, 10);
                file += 6 + (file[6] == '\'');
                r.file = intern_n(file, strcspn(file, "',"));
            }
        } else if (starts(s, "  - ")) {
            char *value = strchr(s + 4, ':');
            if (value == nullptr)
                continue;
            *value++ = '\0';
            value = unquote(value);
            add(&t, "%s", value);
            const char *k = s + 4;
            if (streq(k, "Callee"))
                r.callee = intern(value);
            else if (streq(k, "Cost") || streq(k, "TotalReloadsCost"))
                r.figure = strtod(value, nullptr);
            else if (streq(k, "Threshold"))
                r.limit = strtod(value, nullptr);
        }
    }
    add_remark(b, r, &t);
}

/* ---- the map ---------------------------------------------------------- */

/** @brief Does a name fit what the map has?  It shortens long ones. */
static bool map_name_ok(const char *map, const char *name) {
    const char *dash = strchr(map, '-');
    if (starts(map, "$PRIV"))
        return true;
    if (dash == nullptr)
        return streq(map, name);
    size_t head = (size_t)(dash - map), tail = strlen(dash + 1);
    return strlen(name) >= head + tail && strncmp(map, name, head) == 0 &&
           streq(name + strlen(name) - tail, dash + 1);
}

/**
 * @brief Finds each function in the program, from AMBLIST's map.
 *
 * The map calls a static function $PRIVnnnnnn, so functions are found by
 * position.  The binder keeps the files in link order after CELQSTRT, and
 * a file's functions in the compiler's order, with its read-only tables
 * behind them.  Names the map does give, and the sizes, are checked.
 */
static void read_map(build *b, const char *path, char *rest) {
    bool on = false;
    int section = -1;
    size_t i = 0; /* the next function to place */
    routine *last = nullptr;
    const char *file = "";
    for (char *s; (s = next_line(&rest)) != nullptr;) {
        if (*s == '\0')
            continue;
        s++; /* printer control */
        if (strstr(s, "RESIDENT CLASS:") != nullptr) {
            on = strstr(s, " C_CODE64") != nullptr;
            continue;
        }
        char *w[8];
        if (!on || fields(s, w, 8) < 4 || !is_hex(w[0]) || !is_hex(w[1]))
            continue;
        if (streq(w[2], "ED")) {
            if (last != nullptr && i < b->nf && b->f[i].file == file)
                fail("%s: no entry for %s in %s", path, b->f[i].name, file);
            last = nullptr;
            if (++section > 0 && i < b->nf)
                file = b->f[i].file;
        } else if (streq(w[2], "LD") && section > 0) {
            uint64_t loc = hex(w[0]);
            if (last != nullptr && loc < last->loc + last->bytes)
                fail("%s: %s does not fit", path, last->name);
            last = nullptr;
            if (i == b->nf || b->f[i].file != file)
                continue; /* a table */
            last = &b->f[i++];
            if (!map_name_ok(w[3], last->name))
                fail("%s: %s where %s was expected", path, w[3], last->name);
            last->loc = loc;
            last->mapped = true;
        }
    }
    if (i != b->nf)
        fail("%s: no entry for %s", path, b->f[i].name);
}

#ifndef ZASH_FUZZ
/** @brief Reads one of a build's files, into #scratch. */
static char *slurp_in(const char *dir, const char *name, const char *suffix) {
    linebuf path = {};
    add(&path, "%s/%s%s", dir, name, suffix);
    return slurp(&scratch, path.s);
}

/** @brief Reads what build.sh left of one source file. */
static void load_file(build *b, const char *unit, const char *file) {
    arena_marker mark = arena_mark(&scratch);
    char *t = slurp_in(b->dir, unit, ".lst");
    if (t == nullptr)
        fail("%s/%s.lst: %s", b->dir, unit, strerror(errno));
    size_t first = b->nf;
    read_listing(b, file, t);
    if ((t = slurp_in(b->dir, unit, ".s")) != nullptr)
        read_places(b, first, file, t);
    if ((t = slurp_in(b->dir, unit, ".opt.yaml")) != nullptr)
        read_remarks(b, t);
    arena_release(&scratch, mark);
}

/** @brief Reads a whole build. */
static build load(const char *dir) {
    static unsigned loaded;
    build b = {.dir = dir, .id = ++loaded};
    arena_marker mark = arena_mark(&scratch);
    char *list = slurp_in(dir, "sources", "");
    if (list == nullptr)
        fail("%s: not a build: `make zos-codegen` makes one", dir);
    for (char *s; (s = next_line(&list)) != nullptr;) {
        /* "07-exec src/exec.c" */
        char *w[2];
        if (fields(s, w, 2) == 2)
            load_file(&b, w[0], intern(w[1]));
    }
    char *map = slurp_in(dir, "zash.map", "");
    if (map != nullptr)
        read_map(&b, "zash.map", map);
    arena_release(&scratch, mark);
    if (b.nf == 0)
        fail("%s: no functions", dir);
    return b;
}

#endif

/** @brief Frees what a build holds outside of the arenas. */
static void unload(build *b) {
    for (size_t i = 0; i < b->nf; i++)
        free(b->f[i].code);
    for (size_t i = 0; i < b->ns; i++)
        free(b->s[i].line);
    free(b->f);
    free(b->r);
    free(b->s);
    *b = (build){.dir = b->dir, .id = b->id};
}

/* ---- what an instruction is ------------------------------------------- */

/** @brief What an instruction is for. */
typedef enum insn_kind : uint8_t {
    K_LOAD,
    K_STORE,
    K_BRANCH,
    K_CALL,
    K_VECTOR,
    K_ASM,
    K_OTHER,
    K_COUNT,
} insn_kind;

/** @brief The kinds as reports name them. */
static const char *const kind_name[K_COUNT] = {
    "loads",  "stores and moves", "branches", "calls",
    "vector", "inline assembly",  "other",
};

/** @brief Sorts an instruction by its mnemonic. */
static insn_kind kind_of(const insn *i) {
    static const char *const calls[] = {
        "BASR", "BRASL", "BRAS", "BALR", "BASSM",
    };
    for (size_t k = 0; k < ARRAY_LEN(calls); k++)
        if (streq(i->op, calls[k]))
            return K_CALL;
    if (streq(i->op, "ASM"))
        return K_ASM;
    switch (*i->op) {
    case 'V':
        return K_VECTOR;
    case 'J':
    case 'B':
        return K_BRANCH;
    case 'C': /* CGIJE compares and branches, CGHI compares */
        return strchr(i->op, 'J') != nullptr ? K_BRANCH : K_OTHER;
    case 'S':
        return starts(i->op, "ST") ? K_STORE : K_OTHER;
    case 'M':
        return starts(i->op, "MV") ? K_STORE : K_OTHER;
    case 'L':
        if (strchr(i->args, '(') != nullptr && !starts(i->op, "LA"))
            return K_LOAD;
        return K_OTHER;
    default:
        return K_OTHER;
    }
}

/**
 * @brief Does it load or store a stack slot (R4 is the stack pointer)?
 *
 * These are locals kept in memory and spilled registers.  Saving the
 * caller's registers (STMG, LMG) is not counted.
 */
static bool on_stack(const insn *i) {
    insn_kind k = kind_of(i);
    return (k == K_LOAD || k == K_STORE) && !streq(i->op, "LMG") &&
           !streq(i->op, "STMG") &&
           (strstr(i->args, "(4)") != nullptr ||
            strstr(i->args, ",4)") != nullptr);
}

/* ---- loops ------------------------------------------------------------ */

/** @brief A straight run of instructions. */
typedef struct block {
    size_t first, last;
    size_t succ, pred; /**< where its edges start in graph.succ, .pred */
    size_t rank;       /**< in reverse postorder; NOWHERE if not reached */
    size_t idom;       /**< rank of its immediate dominator */
} block;

/** @brief A function's control flow. */
typedef struct graph {
    block *b; /**< one more than `n`, to end the last block's edges */
    size_t n;
    size_t *succ, *pred;
    size_t *order; /**< the blocks by rank */
    size_t reached;
} graph;

static constexpr size_t NOWHERE = SIZE_MAX;

/** @brief Is it a branch that is always taken? */
static bool always(const insn *i) {
    return streq(i->op, "J") || streq(i->op, "JG") || streq(i->op, "B") ||
           streq(i->op, "BR");
}

/** @brief The instruction a branch goes to. */
static size_t target(const routine *f, size_t i) {
    return (size_t)((ptrdiff_t)i + f->code[i].hop);
}

/**
 * @brief Cuts a function into blocks and finds the ways between them.
 *
 * A `switch` through a table jumps to places the listing gives no branch
 * for.  Blocks nothing else leads to are taken to be its cases.
 */
static graph flow(const routine *f) {
    graph g = {.b = zeroed(&scratch, f->n + 2, sizeof *g.b)};
    bool *leads = zeroed(&scratch, f->n + 1, sizeof *leads);
    size_t *of = zeroed(&scratch, f->n + 1, sizeof *of);
    leads[0] = true;
    for (size_t i = 0; i < f->n; i++) {
        if (f->code[i].hop != 0)
            leads[target(f, i)] = true;
        if (f->code[i].hop != 0 || always(&f->code[i]))
            leads[i + 1] = true;
    }
    for (size_t i = 0; i < f->n; i++) {
        if (leads[i])
            g.b[g.n++].first = i;
        of[i] = g.n - 1;
        g.b[g.n - 1].last = i;
    }

    /* At most a fall-through, a branch and a case for each block. */
    size_t *from = zeroed(&scratch, 3 * g.n + 1, sizeof *from);
    size_t *to = zeroed(&scratch, 3 * g.n + 1, sizeof *to);
    size_t n = 0;
    bool *led_to = zeroed(&scratch, g.n + 1, sizeof *led_to);
    for (size_t k = 0; k < g.n; k++) {
        const insn *end = &f->code[g.b[k].last];
        if (!always(end) && k + 1 < g.n) {
            from[n] = k;
            led_to[to[n++] = k + 1] = true;
        }
        if (end->hop != 0) {
            from[n] = k;
            led_to[to[n++] = of[target(f, g.b[k].last)]] = true;
        }
    }
    size_t table = 0; /* the last block that jumps through a register */
    for (size_t k = 0; k < g.n; k++) {
        const insn *end = &f->code[g.b[k].last];
        if (k > 0 && !led_to[k]) {
            from[n] = table;
            to[n++] = k;
        }
        /* "B 2(7)" returns. */
        if (always(end) && end->hop == 0 && !streq(end->args, "2(7)"))
            table = k;
    }

    /* Both lists of edges, sorted by block. */
    g.succ = zeroed(&scratch, n + 1, sizeof *g.succ);
    g.pred = zeroed(&scratch, n + 1, sizeof *g.pred);
    for (size_t e = 0; e < n; e++) {
        g.b[from[e] + 1].succ++;
        g.b[to[e] + 1].pred++;
    }
    for (size_t k = 0; k < g.n; k++) {
        g.b[k + 1].succ += g.b[k].succ;
        g.b[k + 1].pred += g.b[k].pred;
    }
    size_t *used = zeroed(&scratch, 2 * (g.n + 1), sizeof *used);
    for (size_t e = 0; e < n; e++) {
        g.succ[g.b[from[e]].succ + used[2 * from[e]]++] = to[e];
        g.pred[g.b[to[e]].pred + used[2 * to[e] + 1]++] = from[e];
    }
    return g;
}

/**
 * @brief Finds every block's immediate dominator.
 *
 * Cooper, Harvey and Kennedy, "A Simple, Fast Dominance Algorithm": go
 * over the blocks in reverse postorder until nothing changes.
 */
static void dominators(graph *g) {
    size_t *stack = zeroed(&scratch, g->n + 1, sizeof *stack);
    size_t *next = zeroed(&scratch, g->n + 1, sizeof *next);
    bool *seen = zeroed(&scratch, g->n + 1, sizeof *seen);
    size_t *post = zeroed(&scratch, g->n + 1, sizeof *post);
    g->order = zeroed(&scratch, g->n + 1, sizeof *g->order);
    for (size_t k = 0; k < g->n; k++)
        g->b[k].rank = g->b[k].idom = NOWHERE;
    size_t sp = 0, done = 0;
    seen[0] = true;
    stack[sp++] = 0;
    while (sp > 0) {
        size_t k = stack[sp - 1];
        if (g->b[k].succ + next[k] == g->b[k + 1].succ) {
            post[done++] = k;
            sp--;
            continue;
        }
        size_t s = g->succ[g->b[k].succ + next[k]++];
        if (!seen[s]) {
            seen[s] = true;
            stack[sp++] = s;
        }
    }
    g->reached = done;
    for (size_t i = 0; i < done; i++) {
        g->order[i] = post[done - 1 - i];
        g->b[g->order[i]].rank = i;
    }

    g->b[0].idom = 0;
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t i = 1; i < done; i++) {
            size_t k = g->order[i], dom = NOWHERE;
            for (size_t e = g->b[k].pred; e < g->b[k + 1].pred; e++) {
                size_t p = g->b[g->pred[e]].rank;
                if (p == NOWHERE || g->b[g->pred[e]].idom == NOWHERE)
                    continue;
                while (dom != NOWHERE && dom != p) {
                    if (dom > p)
                        dom = g->b[g->order[dom]].idom;
                    else
                        p = g->b[g->order[p]].idom;
                }
                dom = p;
            }
            if (g->b[k].idom != dom) {
                g->b[k].idom = dom;
                changed = true;
            }
        }
    }
}

/**
 * @brief How many loops each instruction of a function is in.
 *
 * A branch back is not enough to make a loop: the compiler also puts
 * blocks that return early in the middle of a function and jumps back to
 * them.  It is one if every way to the branch leads through its target,
 * that is, if the target dominates it.  The loop is then whatever reaches
 * the branch without passing the target.
 *
 * @param loops Gets the number of loops.
 * @return The depths, in #scratch.
 */
static unsigned *loop_depth(const routine *f, unsigned *loops) {
    unsigned *depth = zeroed(&scratch, f->n + 1, sizeof *depth);
    *loops = 0;
    if (f->n == 0)
        return depth;
    arena_marker mark = arena_mark(&scratch);
    graph g = flow(f);
    dominators(&g);
    bool *in = zeroed(&scratch, g.n + 1, sizeof *in);
    size_t *stack = zeroed(&scratch, g.n + 1, sizeof *stack);
    for (size_t h = 0; h < g.reached; h++) {
        size_t head = g.order[h], sp = 0;
        memset(in, 0, g.n * sizeof *in);
        for (size_t e = g.b[head].pred; e < g.b[head + 1].pred; e++) {
            size_t from = g.pred[e], up = g.b[from].rank;
            if (up == NOWHERE || in[from])
                continue;
            while (up > h)
                up = g.b[g.order[up]].idom;
            if (up == h) {
                in[from] = true;
                stack[sp++] = from;
            }
        }
        if (sp == 0)
            continue;
        ++*loops;
        in[head] = true;
        while (sp > 0) {
            size_t k = stack[--sp];
            if (k == head)
                continue;
            for (size_t e = g.b[k].pred; e < g.b[k + 1].pred; e++)
                if (!in[g.pred[e]] && g.b[g.pred[e]].rank != NOWHERE) {
                    in[g.pred[e]] = true;
                    stack[sp++] = g.pred[e];
                }
        }
        for (size_t k = 0; k < g.n; k++)
            for (size_t i = g.b[k].first; in[k] && i <= g.b[k].last; i++)
                depth[i]++;
    }
    arena_release(&scratch, mark);
    return depth;
}
/* ---- finding a function ----------------------------------------------- */

/** @brief Is @p f what "name" or "file.c:name" asks for? */
static bool named(const routine *f, const char *want) {
    const char *colon = strchr(want, ':');
    if (colon == nullptr)
        return streq(f->name, want) || streq(f->key, want);
    size_t n = (size_t)(colon - want);
    const char *file = base_name(f->file);
    return strlen(file) == n && strncmp(file, want, n) == 0 &&
           (streq(f->name, colon + 1) || streq(f->key, colon + 1));
}

/** @brief Says that there is no such function, and what there is. */
[[noreturn]] static void no_such(const build *b, const char *want) {
    const char *part = strrchr(want, ':');
    part = part == nullptr ? want : part + 1;
    fprintf(stderr, "codegen: no function %s in %s", want, b->dir);
    int n = 0;
    for (size_t i = 0; i < b->nf; i++)
        if (*part != '\0' && strstr(b->f[i].name, part) != nullptr && n++ < 8)
            fprintf(stderr, "%s%s", n == 1 ? "; there is " : ", ",
                    b->f[i].name);
    fputs("\n(one that was inlined everywhere has no code of its own)\n",
          stderr);
    GIVE_UP();
}

/* ---- top -------------------------------------------------------------- */

/** @brief A row of a report, to be sorted. */
typedef struct row {
    double by; /**< largest first */
    const char *name;
    const char *line;
} row;

/** @brief The rows of one report. */
typedef struct rows {
    row *v;
    size_t n, cap;
} rows;

static void add_row(rows *r, double by, const char *name, const char *fmt, ...)
    PRINTFLIKE(4, 5);

/** @brief Adds a row; rows that are equal in @p by are sorted by name. */
static void add_row(rows *r, double by, const char *name, const char *fmt,
                    ...) {
    linebuf t = {};
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(t.s, sizeof t.s, fmt, ap);
    va_end(ap);
    GROW_ARRAY(r->v, r->cap, r->n + 1, 64);
    r->v[r->n++] = (row){.by = by, .name = name, .line = intern(t.s)};
}

/** @brief qsort() order of rows. */
static int by_rank(const void *a, const void *b) {
    const row *x = a, *y = b;
    if (x->by != y->by)
        return x->by < y->by ? 1 : -1;
    int c = strcmp(x->name, y->name);
    return c != 0 ? c : strcmp(x->line, y->line);
}

/** @brief Prints the first @p top rows and forgets them all. */
static void print_rows(rows *r, size_t top, const char *heading) {
    if (r->n == 0)
        return;
    qsort(r->v, r->n, sizeof *r->v, by_rank);
    puts(heading);
    for (size_t i = 0; i < r->n && i < top; i++)
        puts(r->v[i].line);
    if (r->n > top)
        printf("  (%zu more: -n %zu)\n", r->n - top, r->n);
    free(r->v);
    *r = (rows){};
}
/** @brief The top command: the largest functions by @p key. */
static void cmd_top(build *b, size_t top, const char *key) {
    static const char *const keys[] = {
        "instrs", "bytes", "frame", "stack", "calls", "loops",
    };
    static constexpr size_t NKEYS = ARRAY_LEN(keys);
    size_t by = 0;
    while (by < NKEYS && !streq(keys[by], key))
        by++;
    if (by == NKEYS)
        fail("-s %s: one of instrs, bytes, frame, stack, calls, loops", key);
    size_t count[K_COUNT] = {}, total = 0, bytes = 0, stack = 0;
    rows r = {};
    for (size_t i = 0; i < b->nf; i++) {
        routine *f = &b->f[i];
        size_t own[K_COUNT] = {}, slots = 0;
        unsigned loops = 0;
        (void)loop_depth(f, &loops);
        for (size_t j = 0; j < f->n; j++) {
            own[kind_of(&f->code[j])]++;
            slots += on_stack(&f->code[j]);
        }
        for (int k = 0; k < K_COUNT; k++)
            count[k] += own[k];
        total += f->n;
        bytes += f->bytes;
        stack += slots;
        const size_t value[NKEYS] = {
            f->n, f->bytes, f->frame, slots, own[K_CALL], loops,
        };
        add_row(&r, (double)value[by], f->name,
                "%7zu %7u %7u %6zu %6zu %6u  %s:%s", f->n, f->bytes, f->frame,
                slots, own[K_CALL], loops, base_name(f->file), f->name);
    }
    printf("%zu functions, %zu instructions, %zu bytes\n\n", b->nf, total,
           bytes);
    for (int k = 0; k < K_COUNT; k++)
        printf("%7zu %5.1f%%  %s\n", count[k],
               100 * (double)count[k] / (double)total, kind_name[k]);
    printf("%7zu %5.1f%%  of those loads and stores are of stack slots\n\n",
           stack,
           100 * (double)stack / (double)(count[K_LOAD] + count[K_STORE]));
    print_rows(&r, top,
               " instrs   bytes   frame  stack  calls  loops  function");
}

/* ---- show ------------------------------------------------------------- */

/** @brief Remarks that are only bookkeeping, or that repeat another. */
static bool is_noise(const remark *r) {
    static const char *const names[] = {
        "NotACloneCandidate", "NoDefinition",       "StackSize",
        "InstructionCount",   "MissedDetails",      "NotPossible",
        "NotBeneficial",      "NotPerfectLoopNest", "NotLegal",
        "SpillReloadCopies",
    };
    for (size_t i = 0; i < ARRAY_LEN(names); i++)
        if (streq(r->name, names[i]))
            return true;
    /* Copies between registers alone are not worth a line. */
    return streq(r->name, "LoopSpillReloadCopies") && r->figure == 0;
}

/** @brief Prints a remark; + is done, ! is not done. */
static void print_remark(const remark *r, const char *indent) {
    char mark = *r->kind == 'P' ? '+' : '!';
    printf("%s%c %s: %.110s", indent, mark, r->pass,
           skip_blanks((char *)r->text));
    if (r->copies > 1)
        printf(" (x%u)", r->copies);
    putchar('\n');
}

/** @brief Prints an instruction, with a bar for each loop it is in. */
static void print_insn(const routine *f, size_t i, unsigned depth, char mark) {
    const insn *c = &f->code[i];
    char bars[5] = "    ";
    for (unsigned k = 0; k < depth && k < 4; k++)
        bars[k] = '|';
    printf("%c%s %5X  %-12.12s  %-8s %s", mark, bars, c->off, c->obj, c->op,
           c->args);
    if (c->hop != 0)
        printf("  -> %X", f->code[(size_t)((ptrdiff_t)i + c->hop)].off);
    putchar('\n');
}

/** @brief Prints the source line of an instruction. */
static void print_place(build *b, const insn *i) {
    if (*i->file == '\0')
        return;
    printf("  * %s:%u", base_name(i->file), i->line);
    if (*i->via != '\0')
        printf(" in %s", i->via);
    printf("  %s\n", quote(b, i->file, i->line));
}

/** @brief Are two instructions for the same source line? */
static bool same_place(const insn *a, const insn *b) {
    return a->file == b->file && a->line == b->line && a->via == b->via;
}

/** @brief Prints a function's name and size. */
static void show_head(const routine *f) {
    printf("%s:%s: %zu instructions, %u bytes, frame %u", f->file, f->name,
           f->n, f->bytes, f->frame);
    if (f->mapped)
        printf(", at %llX in the program", (unsigned long long)f->loc);
    putchar('\n');
}

/** @brief Prints a function's code under the source it is for. */
static void show_func(build *b, const routine *f, bool all) {
    show_head(f);
    unsigned loops;
    arena_marker mark = arena_mark(&scratch);
    unsigned *depth = loop_depth(f, &loops);
    bool *said = zeroed(&scratch, b->nr + 1, sizeof *said);
    for (size_t i = 0; i < f->n; i++) {
        const insn *c = &f->code[i];
        if (i == 0 || !same_place(c, c - 1)) {
            print_place(b, c);
            for (size_t j = 0; j < b->nr; j++) {
                const remark *r = &b->r[j];
                if (said[j] || r->func != f->name || r->file != c->file ||
                    r->line != c->line || (is_noise(r) && !all))
                    continue;
                said[j] = true;
                print_remark(r, "    ");
            }
        }
        print_insn(f, i, depth[i], ' ');
    }
    arena_release(&scratch, mark);
}

/** @brief The code a source line became, wherever it was inlined. */
static bool show_line(build *b, const char *want) {
    const char *colon = strrchr(want, ':');
    if (colon == nullptr || !isdigit((unsigned char)colon[1]))
        return false;
    uint32_t line = (uint32_t)strtoul(colon + 1, nullptr, 10);
    const char *name = base_name(want);
    size_t n = (size_t)(colon - name);
    size_t total = 0;
    for (size_t k = 0; k < b->nf; k++) {
        const routine *f = &b->f[k];
        unsigned loops;
        arena_marker mark = arena_mark(&scratch);
        unsigned *depth = loop_depth(f, &loops);
        const insn *last = nullptr;
        for (size_t i = 0; i < f->n; i++) {
            const insn *c = &f->code[i];
            const char *file = base_name(c->file);
            if (c->line != line || strlen(file) != n ||
                strncmp(file, name, n) != 0)
                continue;
            if (last == nullptr) {
                printf("%s", total ? "\n" : "");
                show_head(f);
            }
            if (last == nullptr || !same_place(last, c))
                print_place(b, c);
            else if (last != c - 1)
                puts("      ...");
            print_insn(f, i, depth[i], ' ');
            last = c;
            total++;
        }
        arena_release(&scratch, mark);
    }
    if (total == 0)
        fail("%s: no code", want);
    printf("\n%zu instructions for %s\n", total, want);
    return true;
}

/** @brief The show command. */
static void cmd_show(build *b, const char *want, bool all) {
    if (show_line(b, want))
        return;
    int n = 0;
    for (size_t i = 0; i < b->nf; i++)
        if (named(&b->f[i], want)) {
            if (n++ > 0)
                putchar('\n');
            show_func(b, &b->f[i], all);
        }
    if (n == 0)
        no_such(b, want);
}
/* ---- opt -------------------------------------------------------------- */

/** @brief The function of an interned name, or nullptr. */
static const routine *find_func(const build *b, const char *name) {
    for (size_t i = 0; i < b->nf; i++)
        if (b->f[i].name == name)
            return &b->f[i];
    return nullptr;
}

/** @brief "exec.c:379", for a column. */
static const char *brief(const char *file, uint32_t line) {
    linebuf t = {};
    if (*file != '\0')
        add(&t, "%s:%u", base_name(file), line);
    return intern(t.s);
}

/**
 * @brief Callees that stayed calls although their code was at hand.
 *
 * The compiler stops adding up a cost when it passes the limit, so cost
 * less limit says nothing about how near a call was to being inlined.
 * The size of the callee does.
 */
static void opt_inline(build *b, size_t top) {
    /* The limit for call sites the compiler thinks are hardly reached. */
    static constexpr double COLD = 45;
    rows r = {};
    size_t cold = 0;
    for (size_t i = 0; i < b->nr; i++) {
        const remark *x = &b->r[i];
        bool never = streq(x->name, "NeverInline");
        if (!never && !streq(x->name, "TooCostly"))
            continue;
        /* One row per callee: the first of its remarks speaks for all. */
        uint32_t sites = 0;
        const remark *best = x;
        bool first = true;
        for (size_t j = 0; j < b->nr && first; j++) {
            const remark *y = &b->r[j];
            if (y->callee != x->callee || y->name != x->name)
                continue;
            first = j >= i;
            sites += y->copies;
            if (y->limit > best->limit)
                best = y;
        }
        if (!first)
            continue;
        if (!never && best->limit <= COLD) {
            cold++;
            continue;
        }
        const routine *f = find_func(b, x->callee);
        linebuf why = {}, size = {};
        if (never) {
            const char *p = strstr(x->text, "(cost=never): ");
            add(&why, "never: %s", p == nullptr ? x->text : p + 14);
        } else {
            add(&why, "over the limit of %.0f", best->limit);
        }
        add(&size, "%s", "-");
        if (f != nullptr) {
            size.n = 0;
            add(&size, "%zu", f->n);
        }
        add_row(&r, f == nullptr ? -1e9 : -(double)f->n, x->callee,
                "%7s %7u  %-24s %-20s %s", size.s, sites, x->callee,
                brief(best->file, best->line), why.s);
    }
    print_rows(&r, top,
               "\nCalls that were not inlined, the smallest callee first\n"
               " instrs   sites  callee                   for example"
               "          why");
    if (cold > 0)
        printf(
            "  (and %zu callees only where the compiler thinks it is cold)\n",
            cold);
}

/** @brief Remarks of one name, a row per source line. */
static void opt_lines(build *b, size_t top, const char *name,
                      const char *heading) {
    rows r = {};
    for (size_t i = 0; i < b->nr; i++) {
        const remark *x = &b->r[i];
        if (!streq(x->name, name) || *x->file == '\0' || is_noise(x))
            continue;
        double by = 0;
        unsigned funcs = 0;
        bool first = true;
        const char *last = nullptr;
        for (size_t j = 0; j < b->nr && first; j++) {
            const remark *y = &b->r[j];
            if (y->line != x->line || y->file != x->file ||
                y->name != x->name || is_noise(y))
                continue;
            first = j >= i;
            by += y->figure != 0 ? y->figure * y->copies : y->copies;
            funcs += y->func != last;
            last = y->func;
        }
        if (!first)
            continue;
        linebuf in = {};
        add(&in, "%s", x->func);
        if (funcs > 1) {
            in.n = 0;
            add(&in, "%u functions", funcs);
        }
        add_row(&r, by, x->func, "%7.0f  %-20s %-24s %.60s", by,
                brief(x->file, x->line), in.s, quote(b, x->file, x->line));
    }
    print_rows(&r, top, heading);
}

/** @brief Which functions load again what they had loaded before. */
static void opt_reloads(build *b, size_t top) {
    rows r = {};
    for (size_t i = 0; i < b->nf; i++) {
        const routine *f = &b->f[i];
        uint32_t loads = 0, calls = 0;
        for (size_t j = 0; j < b->nr; j++) {
            const remark *x = &b->r[j];
            if (x->func != f->name || !streq(x->name, "LoadClobbered"))
                continue;
            loads += x->copies;
            if (strstr(x->text, "clobbered by call") != nullptr)
                calls += x->copies;
        }
        if (loads > 0)
            add_row(&r, loads, f->name, "%7u %7u %7zu  %s:%s", loads, calls,
                    f->n, base_name(f->file), f->name);
    }
    print_rows(&r, top,
               "\nLoads done again because something came between\n"
               "  loads a call   instrs  function");
}

/** @brief Why loops were not vectorised, and which were. */
static void opt_loops(build *b, size_t top) {
    rows r = {};
    linebuf good = {};
    for (size_t i = 0; i < b->nr; i++) {
        const remark *x = &b->r[i];
        if (!streq(x->pass, "loop-vectorize"))
            continue;
        if (streq(x->name, "Vectorized"))
            add(&good, " %s", brief(x->file, x->line));
        if (!streq(x->kind, "Analysis"))
            continue;
        uint32_t loops = 0;
        bool first = true;
        for (size_t j = 0; j < b->nr; j++)
            if (b->r[j].text == x->text && b->r[j].pass == x->pass) {
                first &= j >= i;
                loops++;
            }
        if (!first)
            continue;
        const char *why = strstr(x->text, "not vectorized: ");
        add_row(&r, loops, x->text, "%7u  %-20s %.100s", loops,
                brief(x->file, x->line), why == nullptr ? x->text : why + 16);
    }
    print_rows(&r, top,
               "\nLoops that were not vectorised, by reason\n"
               "  loops  for example          why");
    printf("vectorised:%s\n", good.n ? good.s : " none");
}

/** @brief The opt command, for the program or for one function. */
static void cmd_opt(build *b, size_t top, const char *want) {
    if (b->nr == 0)
        fail("%s: no remarks", b->dir);
    if (want == nullptr) {
        opt_inline(b, top);
        opt_lines(
            b, top, "LoadWithLoopInvariantAddressInvalidated",
            "\nLoads repeated in a loop that may write there\n"
            "  loads  line                 in                       source");
        opt_lines(
            b, top, "LoopSpillReloadCopies",
            "\nRegisters spilled in a loop, by the cost of reloading\n"
            "   cost  loop                 in                       source");
        opt_reloads(b, top);
        opt_loops(b, top);
        return;
    }
    int found = 0;
    for (size_t i = 0; i < b->nf; i++) {
        const routine *f = &b->f[i];
        if (!named(f, want))
            continue;
        found++;
        show_head(f);
        for (size_t j = 0; j < b->nr; j++) {
            const remark *x = &b->r[j];
            if (x->func != f->name || is_noise(x))
                continue;
            /* Remarks come by pass; print each line's together. */
            bool first = true;
            for (size_t k = 0; k < j && first; k++)
                first = !(b->r[k].func == x->func && b->r[k].file == x->file &&
                          b->r[k].line == x->line && !is_noise(&b->r[k]));
            if (!first)
                continue;
            if (*x->file != '\0')
                printf("  * %s  %s\n", brief(x->file, x->line),
                       quote(b, x->file, x->line));
            for (size_t k = j; k < b->nr; k++)
                if (b->r[k].func == x->func && b->r[k].file == x->file &&
                    b->r[k].line == x->line && !is_noise(&b->r[k]))
                    print_remark(&b->r[k], "    ");
        }
    }
    if (found == 0)
        no_such(b, want);
}

/* ---- diff ------------------------------------------------------------- */

/** @brief Are two instructions the same but for addresses? */
static bool same_insn(const insn *a, const insn *b) {
    return a->op == b->op && a->args == b->args && a->hop == b->hop;
}

/** @brief Is the code of two functions the same? */
static bool same_code(const routine *a, const routine *b) {
    if (a->n != b->n || a->frame != b->frame)
        return false;
    for (size_t i = 0; i < a->n; i++)
        if (!same_insn(&a->code[i], &b->code[i]))
            return false;
    return true;
}

/** @brief The function in another build that @p f corresponds to. */
static routine *counterpart(const build *b, const routine *f) {
    for (size_t i = 0; i < b->nf; i++)
        if (b->f[i].key == f->key && b->f[i].file == f->file)
            return &b->f[i];
    return nullptr;
}

/** @brief How many more of an opcode there are. */
typedef struct op_count {
    const char *op;
    int d;
} op_count;

/** @brief The opcodes @p b has more or fewer of than @p a. */
static void add_moved(linebuf *t, const routine *a, const routine *b) {
    op_count v[256];
    size_t n = 0;
    for (int side = 0; side < 2; side++) {
        const routine *f = side == 0 ? a : b;
        for (size_t i = 0; i < f->n; i++) {
            size_t k = 0;
            while (k < n && v[k].op != f->code[i].op)
                k++;
            if (k == n) {
                if (n == ARRAY_LEN(v))
                    continue;
                v[n].op = f->code[i].op;
                v[n++].d = 0;
            }
            v[k].d += side == 0 ? -1 : 1;
        }
    }
    int said = 0;
    for (; said < 6; said++) {
        size_t best = 0;
        for (size_t k = 1; k < n; k++)
            if (abs(v[k].d) > abs(v[best].d))
                best = k;
        if (n == 0 || v[best].d == 0)
            break;
        add(t, " %+d%s", v[best].d, v[best].op);
        v[best].d = 0;
    }
    if (said == 0)
        add(t, " same opcodes");
}

/** @brief Two versions of a function, as diff would show them. */
static void diff_func(const routine *a, const routine *b) {
    size_t w = b->n + 1, cells;
    if (ckd_mul(&cells, a->n + 1, w) || cells > (size_t)1 << 28)
        fail("%s: too long to compare", a->name);
    arena_marker mark = arena_mark(&scratch);
    uint32_t *lcs = zeroed(&scratch, cells, sizeof *lcs);
    /* How far a branch goes changes with what is in between, so only here
     * the target does not count. */
#define SAME(i, j)                                                             \
    (a->code[i].op == b->code[j].op && a->code[i].args == b->code[j].args)
    for (size_t i = a->n; i-- > 0;)
        for (size_t j = b->n; j-- > 0;) {
            uint32_t skip_a = lcs[(i + 1) * w + j], skip_b = lcs[i * w + j + 1];
            lcs[i * w + j] = SAME(i, j)        ? lcs[(i + 1) * w + j + 1] + 1
                             : skip_a > skip_b ? skip_a
                                               : skip_b;
        }
    unsigned loops;
    unsigned *da = loop_depth(a, &loops), *db = loop_depth(b, &loops);
    size_t i = 0, j = 0, quiet = 0;
    while (i < a->n || j < b->n) {
        if (i < a->n && j < b->n && SAME(i, j)) {
            /* Three lines of context after a change and before the next. */
            bool soon = false;
            for (size_t k = 1; k <= 3 && !soon; k++)
                soon = (i + k < a->n) != (j + k < b->n) ||
                       (i + k < a->n && j + k < b->n && !SAME(i + k, j + k));
            if (quiet < 3 || soon)
                print_insn(b, j, db[j], ' ');
            else if (quiet == 3)
                puts("      ...");
            quiet++;
            i++;
            j++;
            continue;
        }
        quiet = 0;
        if (j == b->n ||
            (i < a->n && lcs[(i + 1) * w + j] >= lcs[i * w + j + 1])) {
            print_insn(a, i, da[i], '-');
            i++;
        } else {
            print_insn(b, j, db[j], '+');
            j++;
        }
    }
#undef SAME
    arena_release(&scratch, mark);
}

/** @brief The diff command, for the program or for one function. */
static void cmd_diff(build *a, build *b, size_t top, const char *want) {
    if (want != nullptr) {
        int found = 0;
        for (size_t i = 0; i < b->nf; i++) {
            const routine *g = &b->f[i], *f = counterpart(a, g);
            if (!named(g, want))
                continue;
            found++;
            if (f != nullptr)
                show_head(f);
            show_head(g);
            if (f == nullptr)
                puts("only in the new build");
            else if (same_code(f, g))
                puts("no difference");
            else
                diff_func(f, g);
        }
        if (found == 0)
            no_such(b, want);
        return;
    }
    size_t n[2] = {}, bytes[2] = {}, kinds[2][K_COUNT] = {};
    build *both[2] = {a, b};
    for (int s = 0; s < 2; s++)
        for (size_t i = 0; i < both[s]->nf; i++) {
            const routine *f = &both[s]->f[i];
            n[s] += f->n;
            bytes[s] += f->bytes;
            for (size_t j = 0; j < f->n; j++)
                kinds[s][kind_of(&f->code[j])]++;
        }
    size_t same = 0, changed = 0, gone = 0, fresh = 0;
    rows r = {};
    for (size_t i = 0; i < b->nf; i++) {
        const routine *g = &b->f[i], *f = counterpart(a, g);
        if (f != nullptr && same_code(f, g)) {
            same++;
            continue;
        }
        size_t was = f == nullptr ? 0 : f->n;
        int d = (int)g->n - (int)was;
        linebuf t = {};
        add(&t, "%7zu %7zu %+6d ", was, g->n, d);
        if (f == nullptr) {
            fresh++;
            add(&t, "%7u          %s:%s  new", g->frame, base_name(g->file),
                g->name);
            add_row(&r, abs(d) + 0.5, g->name, "%s", t.s);
            continue;
        }
        changed++;
        if (f->frame == g->frame)
            add(&t, "%7u          ", g->frame);
        else
            add(&t, "%7u to %-6u", f->frame, g->frame);
        add(&t, "%s:%s ", base_name(g->file), g->name);
        add_moved(&t, f, g);
        add_row(&r, abs(d) + 0.5, g->name, "%s", t.s);
    }
    for (size_t i = 0; i < a->nf; i++) {
        const routine *f = &a->f[i];
        if (counterpart(b, f) != nullptr)
            continue;
        gone++;
        add_row(&r, (double)f->n, f->name,
                "%7zu       0 %+6d %7u          %s:%s  gone", f->n, -(int)f->n,
                f->frame, base_name(f->file), f->name);
    }
    printf("instructions %zu to %zu (%+.2f%%), bytes %zu to %zu (%+.2f%%)\n",
           n[0], n[1], 100 * ((double)n[1] / (double)n[0] - 1), bytes[0],
           bytes[1], 100 * ((double)bytes[1] / (double)bytes[0] - 1));
    printf("functions: %zu changed, %zu new, %zu gone, %zu the same\n", changed,
           fresh, gone, same);
    if (r.n == 0)
        return;
    putchar('\n');
    for (int k = 0; k < K_COUNT; k++)
        printf("%7zu %7zu %+6d  %s\n", kinds[0][k], kinds[1][k],
               (int)kinds[1][k] - (int)kinds[0][k], kind_name[k]);
    print_rows(&r, top,
               "\n    old     new   diff   frame          function"
               "  opcodes");
}

/* ---- dump ------------------------------------------------------------- */

static constexpr size_t FRAMES_MAX = 256;

/** @brief One line of LE's traceback. */
typedef struct le_frame {
    const char *name;
    int64_t off;
    uint64_t entry;
    unsigned dsa;
    bool failed; /**< status Exception */
} le_frame;

/** @brief What a CEEDUMP, or IPCS's LEDATA, says of a failure. */
typedef struct failure {
    le_frame v[FRAMES_MAX];
    size_t n;
    uint64_t psw;
    const char *gpr[16];
    const char *cond;
    linebuf code; /**< storage around the failure, in hexadecimal */
    uint64_t code_at;
    bool has_psw;
} failure;

/** @brief Which of the traceback's two tables is being read. */
typedef enum dump_table : uint8_t {
    TABLE_NONE,
    TABLE_ENTRIES,   /**< entry names and offsets */
    TABLE_ADDRESSES, /**< the same frames' entry points */
} dump_table;

/** @brief Takes "GPR7..... 0000" (CEEDUMP) and "GPR07:0000 0000" (IPCS). */
static void read_gprs(const char *s, const char *gpr[16]) {
    while ((s = strstr(s, "GPR")) != nullptr) {
        s += 3;
        char *e;
        unsigned long r = strtoul(s, &e, 10);
        if (e == s || r > 15 || (*e != '.' && *e != ':'))
            continue;
        bool ipcs = *e == ':';
        while (*e == '.' || *e == ':' || *e == ' ')
            e++;
        linebuf v = {};
        add_object(&v, e, ipcs ? 17 : 16);
        gpr[r] = intern(v.s);
        s = e;
    }
}

/** @brief Reads a CEEDUMP, or IPCS output from LEDATA. */
static void read_dump(failure *d, char *rest) {
    dump_table table = TABLE_NONE;
    bool near = false;
    const char *held[16] = {};
    for (char *s; (s = next_line(&rest)) != nullptr;) {
        char *cee = strstr(s, "CEE");
        if (d->cond == nullptr && cee != nullptr && strlen(cee) > 9 &&
            isdigit((unsigned char)cee[3]) && isdigit((unsigned char)cee[6]) &&
            cee[8] == ' ' && !starts(cee, "CEE0198S") && !starts(cee, "CEE384"))
            d->cond = intern(cee);
        char *psw = strstr(s, "PSW");
        if (!d->has_psw && psw != nullptr && starts(psw, "PSW....")) {
            /* The first machine state in a CEEDUMP is the failure's. */
            char *last = strrchr(psw, ' ');
            if (last == nullptr)
                continue;
            d->psw = hex(last + 1);
            d->has_psw = true;
            continue;
        }
        if (strstr(s, "GPR") != nullptr) {
            const char *seen[16] = {};
            read_gprs(s, seen);
            for (int i = 0; i < 16; i++)
                if (seen[i] != nullptr) {
                    held[i] = seen[i];
                    if (d->has_psw && d->gpr[i] == nullptr)
                        d->gpr[i] = seen[i];
                }
            continue;
        }
        if (!d->has_psw && psw != nullptr && starts(psw, "PSW:") &&
            strchr(s, '+') != nullptr) {
            /* LEDATA 'CM' prints a machine state for every condition block,
             * registers first; all but the failure's are empty. */
            char *w[4];
            if (fields(psw + 4, w, 4) == 4 && (hex(w[2]) | hex(w[3])) != 0) {
                d->psw = hex(w[2]) << 32 | hex(w[3]);
                d->has_psw = true;
                memcpy(d->gpr, held, sizeof held);
            }
            continue;
        }
        if (strstr(s, "Storage dump near condition") != nullptr) {
            near = true;
            continue;
        }
        char *w[8];
        size_t n = fields(s, w, 8);
        if (near && n >= 6 && *w[0] == '+') {
            if (d->code.n == 0)
                d->code_at = hex(w[1]);
            for (size_t i = 2; i < 6; i++)
                add_object(&d->code, w[i], 8);
            continue;
        }
        near = false;
        if (n >= 2 && streq(w[0], "DSA") && d->cond == nullptr) {
            table = streq(w[1], "Entry") ? TABLE_ENTRIES : TABLE_ADDRESSES;
        } else if (n >= 3 && isdigit((unsigned char)*w[0]) &&
                   table == TABLE_ENTRIES && (*w[2] == '+' || *w[2] == '-') &&
                   d->n < FRAMES_MAX) {
            d->v[d->n++] = (le_frame){
                .name = intern(w[1]),
                .off = *w[2] == '-' ? -(int64_t)hex(w[2] + 1)
                                    : (int64_t)hex(w[2] + 1),
                .dsa = (unsigned)strtoul(w[0], nullptr, 10),
                .failed = streq(w[n - 1], "Exception"),
            };
        } else if (n >= 3 && table == TABLE_ADDRESSES && is_hex(w[1]) &&
                   is_hex(w[2])) {
            for (size_t i = 0; i < d->n; i++)
                if (d->v[i].dsa == strtoul(w[0], nullptr, 10) &&
                    d->v[i].entry == 0)
                    d->v[i].entry = hex(w[2]);
        }
    }
}

/** @brief The function an offset into the program is in. */
static const routine *func_at(const build *b, uint64_t at) {
    for (size_t i = 0; i < b->nf; i++)
        if (at >= b->f[i].loc && at < b->f[i].loc + b->f[i].bytes)
            return &b->f[i];
    return nullptr;
}

/** @brief The instruction that covers an offset, or nullptr. */
static const insn *insn_at(const routine *f, uint64_t off) {
    for (size_t i = 0; i < f->n; i++)
        if (off >= f->code[i].off && off < f->code[i].off + f->code[i].len)
            return &f->code[i];
    return nullptr;
}

/** @brief Prints a place and the places it was inlined at. */
static void print_chain(const insn *i) {
    if (i == nullptr) {
        puts("?");
        return;
    }
    printf("%s:%u", base_name(i->file), i->line);
    for (const char *p = i->via; *p != '\0';) {
        size_t n = strcspn(p, "<");
        printf(", inlined at %.*s", (int)n, p);
        p += n + (p[n] == '<');
    }
    putchar('\n');
}

/** @brief The registers an instruction names, with their contents. */
static void print_registers(const failure *d, const insn *i) {
    bool rr = i->len == 2 || starts(i->obj, "B2") || starts(i->obj, "B3") ||
              starts(i->obj, "B9");
    bool said[16] = {};
    bool first = true;
    for (const char *p = i->args; *p != '\0';) {
        char *e;
        unsigned long r = strtoul(p, &e, 10);
        bool number = e != p && isdigit((unsigned char)*p);
        bool in_parens = p > i->args && (p[-1] == '(' || *e == ')');
        if (number && r < 16 && (first || rr || in_parens) && *e != '(' &&
            !said[r] && d->gpr[r] != nullptr) {
            said[r] = true;
            printf("      R%-2lu %s\n", r, d->gpr[r]);
        }
        p = number ? e : p + 1;
        first = false;
    }
}

/**
 * @brief Stops if the dump is not of this build.
 *
 * Compares the code around the failure with the listing's.  Only first
 * bytes: the listing has zeros where the binder fills in an address.
 * @return How many instructions were compared.
 */
static size_t check_code(const failure *d, const routine *f, uint64_t base) {
    size_t n = 0, bad = 0;
    for (size_t i = 0; i < f->n; i++) {
        uint64_t at = base + f->loc + f->code[i].off - d->code_at;
        if (at >= d->code.n / 2)
            continue;
        n++;
        bad += strncmp(d->code.s + at * 2, f->code[i].obj, 2) != 0;
    }
    if (bad > 0)
        fail("the dump is of another build: %zu of the %zu instructions at "
             "the failure differ",
             bad, n);
    return n;
}

/** @brief Says where a failure was, in terms of a build. */
static void report(build *b, const failure *d) {
    if (d->n == 0 && !d->has_psw)
        fail("no traceback and no PSW in the dump");
    if (!b->f[0].mapped)
        fail("%s: no zash.map", b->dir);

    /* Entry points, less the functions' places in the map, give the address
     * the program was loaded at.  Static functions can share a name: take
     * the address most frames agree on. */
    uint64_t base = 0;
    size_t most = 0;
    for (size_t i = 0; i < d->n; i++)
        for (size_t k = 0; k < b->nf; k++) {
            if (b->f[k].name != d->v[i].name || d->v[i].entry < b->f[k].loc)
                continue;
            uint64_t guess = d->v[i].entry - b->f[k].loc;
            size_t votes = 0;
            for (size_t j = 0; j < d->n; j++) {
                const routine *g = func_at(b, d->v[j].entry - guess);
                votes += g != nullptr && g->name == d->v[j].name &&
                         g->loc + guess == d->v[j].entry;
            }
            if (votes > most) {
                most = votes;
                base = guess;
            }
        }
    puts(d->cond == nullptr ? "condition: not in the dump" : d->cond);
    if (most == 0)
        fail("no function of this program in the traceback");
    printf("PSW address %llX, program loaded at %llX\n",
           (unsigned long long)d->psw, (unsigned long long)base);

    const routine *f = d->has_psw ? func_at(b, d->psw - base) : nullptr;
    const insn *at =
        f == nullptr ? nullptr : insn_at(f, d->psw - base - f->loc);
    if (at != nullptr) {
        size_t same = check_code(d, f, base);
        size_t i = (size_t)(at - f->code);
        printf("\nfailed at %s+%llX, ", f->name,
               (unsigned long long)(d->psw - base - f->loc));
        print_chain(at);
        putchar('\n');
        size_t from = i > 8 ? i - 8 : 0, to = i + 4 < f->n ? i + 4 : f->n - 1;
        unsigned loops;
        arena_marker mark = arena_mark(&scratch);
        unsigned *depth = loop_depth(f, &loops);
        for (size_t j = from; j <= to; j++) {
            if (j == from || !same_place(&f->code[j], &f->code[j - 1]))
                print_place(b, &f->code[j]);
            print_insn(f, j, depth[j], j == i ? '>' : ' ');
            if (j == i)
                print_registers(d, at);
        }
        arena_release(&scratch, mark);
        if (same > 0)
            printf("\nthe code in the dump is this build's (%zu instructions "
                   "compared)\n",
                   same);
    } else if (d->has_psw) {
        puts("\nfailed outside zash's own code");
    }

    puts("\ntraceback");
    for (size_t i = 0; i < d->n; i++) {
        const le_frame *v = &d->v[i];
        const routine *g =
            v->entry < base ? nullptr : func_at(b, v->entry - base);
        if (g == nullptr || g->name != v->name) {
            printf("  %-28s not zash\n", v->name);
            continue;
        }
        if (v->failed && f != nullptr && f != g) {
            /* A leaf has no frame: LE puts it down to its caller.  Where
             * that called it is in R7, unless the leaf has used it. */
            printf("  %-28s ", f->name);
            print_chain(at);
            uint64_t back = d->gpr[7] == nullptr ? 0 : hex(d->gpr[7]);
            const insn *call = back < base || func_at(b, back - base) != g
                                   ? nullptr
                                   : insn_at(g, back - base - g->loc - 1);
            linebuf name = {};
            add(&name, "%s", g->name);
            if (call != nullptr)
                add(&name, "+%X", call->off);
            printf("  %-28s ", name.s);
            print_chain(call);
            continue;
        }
        linebuf name = {};
        add(&name, "%s+%llX", g->name, (unsigned long long)v->off);
        printf("  %-28s ", name.s);
        print_chain(v->off < 0 ? nullptr : insn_at(g, (uint64_t)v->off));
    }
}

/* ---- bench ------------------------------------------------------------ */

/** @brief The functions one workload entered. */
typedef struct workload {
    const char *name;
    uint64_t entries;
    size_t entered, changed;
    rows r;
} workload;

/** @brief Prints one measurement of both builds. */
static void print_figure(const char *was, const char *now, const char *what) {
    double a = strtod(was, nullptr), b = strtod(now, nullptr);
    printf("  %-24s %12s %12s", what, was, now);
    if (a > 0)
        printf(" %+7.1f%%", 100 * (b / a - 1));
    putchar('\n');
}

/** @brief Adds a function the workload entered @p count times. */
static void add_entered(workload *w, const build *old, const routine *g,
                        uint64_t count, bool all) {
    const routine *f = counterpart(old, g);
    bool same = f != nullptr && same_code(f, g);
    w->entered++;
    w->entries += count;
    w->changed += !same;
    if (same && !all)
        return;
    size_t was = f == nullptr ? 0 : f->n;
    int d = (int)g->n - (int)was;
    linebuf t = {};
    add(&t, "%12llu %7zu %7zu %+6d  %s:%s", (unsigned long long)count, was,
        g->n, d, base_name(g->file), g->name);
    if (f == nullptr)
        add(&t, "  new");
    if (f != nullptr && !same) {
        addc(&t, ' ');
        add_moved(&t, f, g);
    }
    /* Entries times instructions is not time: loops and the paths taken
     * are not in it.  It is enough to say where to look first. */
    double each = all ? (double)g->n : abs(d) + 0.5;
    add_row(&w->r, (double)count * each, g->name, "%s", t.s);
}

/** @brief Prints what there is to say of a workload's functions. */
static void end_workload(workload *w, size_t top) {
    if (w->entered > 0) {
        printf("  functions entered: %zu, %llu times in all; changed: ",
               w->entered, (unsigned long long)w->entries);
        if (w->changed == 0)
            puts("none");
        else
            printf("%zu\n", w->changed);
        print_rows(&w->r, top,
                   "     entries     old     new   diff  function  opcodes");
    }
    *w = (workload){};
}

/**
 * @brief The bench command: measurements beside the code that changed.
 *
 * bench.sh writes one line per fact:
 *
 *     workload NAME
 *     figure OLD NEW WHAT
 *     call DISTANCE COUNT
 *
 * the last for every function that was entered, with its distance from
 * main() in @p counted, the build that has the counters (calls.c).
 * @param all List the functions that did not change, too.
 */
static void cmd_bench(const build *counted, const build *old, const build *now,
                      char *rest, size_t top, bool all) {
    const routine *start = find_func(counted, intern("main"));
    if (start == nullptr || !start->mapped)
        fail("%s: main() is not in a zash.map", counted->dir);
    workload w = {};
    const char *wrong = nullptr;
    for (char *s; (s = next_line(&rest)) != nullptr && wrong == nullptr;) {
        char *v[4];
        size_t n = fields(s, v, 4);
        if (n == 2 && streq(v[0], "workload")) {
            end_workload(&w, top);
            printf("%s\n", v[1]);
        } else if (n == 4 && streq(v[0], "figure")) {
            print_figure(v[1], v[2], v[3]);
        } else if (n == 3 && streq(v[0], "call")) {
            uint64_t at = start->loc + (uint64_t)strtoll(v[1], nullptr, 10);
            const routine *f = func_at(counted, at);
            const routine *g =
                f == nullptr || f->loc != at ? nullptr : counterpart(now, f);
            if (g == nullptr)
                wrong = v[1];
            else
                add_entered(&w, old, g, strtoull(v[2], nullptr, 10), all);
        } else if (n > 0) {
            wrong = v[0];
        }
    }
    if (wrong != nullptr) {
        free(w.r.v);
        fail("%s: the results are not of this build", wrong);
    }
    end_workload(&w, top);
}
/* ---- main ------------------------------------------------------------- */

#ifndef ZASH_FUZZ
/** @brief The dump command. */
static void cmd_dump(build *b, const char *path) {
    char *t = slurp(&scratch, path);
    if (t == nullptr)
        fail("%s: %s", path, strerror(errno));
    failure *d = zeroed(&scratch, 1, sizeof *d);
    read_dump(d, t);
    report(b, d);
}

/** @brief Prints how to call the program. */
static void usage(FILE *to) {
    fputs(
        "usage: codegen top  [-n N] [-s KEY] DIR\n"
        "       codegen show [-a] DIR FUNCTION|FILE:LINE\n"
        "       codegen opt  [-n N] DIR [FUNCTION]\n"
        "       codegen diff [-n N] OLD NEW [FUNCTION]\n"
        "       codegen dump DIR FILE\n"
        "       codegen bench [-a] [-n N] COUNTED OLD NEW RESULTS\n"
        "\n"
        "top   the largest functions (-s instrs, bytes, frame, stack, calls, "
        "loops)\n"
        "show  a function's code beside its source and the compiler's "
        "remarks,\n"
        "      or all the code one source line became (-a: every remark)\n"
        "opt   calls not inlined, loads repeated, registers spilled, loops "
        "not\n"
        "      vectorised; for one function, everything the compiler said\n"
        "diff  the functions a change altered, or the new code of one of them\n"
        "dump  the failing instruction and the traceback of a CEEDUMP\n"
        "bench what bench.sh measured, and which of the functions each "
        "workload\n"
        "      enters have changed (-a: all it enters)\n"
        "\n"
        "DIR, OLD and NEW are builds that `make zos-codegen` or build.sh "
        "made.\n",
        to);
}

/** @brief Reads the command line and runs one command. */
int main(int argc, char **argv) {
    arg0 = "codegen";
    stack_init();
    keep = arena_new();
    size_t top = 15;
    const char *key = "instrs";
    bool all = false;
    const char *arg[5] = {};
    int n = 0;
    for (int i = 1; i < argc; i++) {
        if (streq(argv[i], "-h") || streq(argv[i], "--help")) {
            usage(stdout);
            return 0;
        }
        if (streq(argv[i], "-a")) {
            all = true;
        } else if (streq(argv[i], "-n") && i + 1 < argc) {
            char *e;
            top = strtoul(argv[++i], &e, 10);
            if (*e != '\0' || top == 0)
                fail("-n %s: not a number", argv[i]);
        } else if (streq(argv[i], "-s") && i + 1 < argc) {
            key = argv[++i];
        } else if (*argv[i] == '-' || n == 5) {
            usage(stderr);
            return 2;
        } else {
            arg[n++] = argv[i];
        }
    }
    const char *cmd = n > 0 ? arg[0] : "";
    if (streq(cmd, "top") && n == 2) {
        build b = load(arg[1]);
        cmd_top(&b, top, key);
        unload(&b);
    } else if (streq(cmd, "show") && n == 3) {
        build b = load(arg[1]);
        cmd_show(&b, arg[2], all);
        unload(&b);
    } else if (streq(cmd, "opt") && (n == 2 || n == 3)) {
        build b = load(arg[1]);
        cmd_opt(&b, top, arg[2]);
        unload(&b);
    } else if (streq(cmd, "diff") && (n == 3 || n == 4)) {
        build a = load(arg[1]), b = load(arg[2]);
        cmd_diff(&a, &b, top, arg[3]);
        unload(&a);
        unload(&b);
    } else if (streq(cmd, "dump") && n == 3) {
        build b = load(arg[1]);
        cmd_dump(&b, arg[2]);
        unload(&b);
    } else if (streq(cmd, "bench") && n == 5) {
        build c = load(arg[1]), a = load(arg[2]), b = load(arg[3]);
        char *t = slurp(&scratch, arg[4]);
        if (t == nullptr)
            fail("%s: %s", arg[4], strerror(errno));
        cmd_bench(&c, &a, &b, t, top, all);
        unload(&c);
        unload(&a);
        unload(&b);
    } else {
        usage(stderr);
        return 2;
    }
    return 0;
}
#endif
