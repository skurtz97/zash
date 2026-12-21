/**
 * @file asmlist.c
 * @brief The release build's assembly as one readable HLASM source.
 *
 *     asmlist OUTPUT ASSEMBLY PROGRAM STUB FLAGS        (`make listing`)
 *
 * ASSEMBLY is what ibm-clang writes for src/unity.c with the release flags
 * and `-S -g1 -fverbose-asm`.  This program keeps its instructions, puts the
 * C line each was made from above it, and turns the rest, debug data and
 * Language Environment tables, into a few remarks:
 *
 *     * if (need <= b->cap)                                 util.c:361
 *              LG       R3,24(,R8)
 *              CLGRJHE  R3,R10,BB381_15
 *
 * Registers are written as names.  The compiler writes bare numbers, and
 * which operand is a register depends on the instruction: FORMATS says.
 *
 * PROGRAM is the zash that ships.  -g1 must not change what the compiler
 * generates, so every function is held against its object code there: the
 * number of bytes of code, and where each branch goes.  A difference ends
 * the run.
 *
 * STUB is the one HLASM source, which follows the compiled functions as it
 * is.  ASSEMBLY is read as text: on z/OS it is IBM-1047 and tagged so, and
 * _BPXK_AUTOCVT=ON has the system convert it.
 */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "zstrnlen.h"

/** @brief Columns of the output: operation, operands and remarks. */
static constexpr int COL_OP = 10;
static constexpr int COL_OPERANDS = 19;
static constexpr int COL_REMARKS = 38;
/** @brief Last column of a line.  HLASM takes the next line for the rest of
 *         a statement if there is anything in column 72. */
static constexpr size_t COL_END = 71;
/** @brief A constant longer than this is cut in a remark. */
static constexpr size_t REMARK_MAX = 60;
/** @brief The compiler wraps a comment after so many columns. */
static constexpr size_t WRAP = 78;
/** @brief Most operands of an instruction. */
static constexpr size_t OPERANDS_MAX = 8;
/** @brief Source files the assembly may name. */
static constexpr size_t FILES_MAX = 256;
/** @brief Bytes in a chunk of the arena, but for a larger request. */
static constexpr size_t CHUNK = 1'048'576;

/* ---- instruction formats --------------------------------------------- */

/**
 * @brief The operands of a set of instructions, one letter each.
 *
 *   r f v  general, floating-point or vector register
 *   i      value, mask or symbol: as written
 *   x      storage with index and base, D(X,B)
 *   s      storage with a base only, D(B), or a shift count
 *   l      storage with a length, D(L,B)
 *
 * An instruction may have fewer operands than letters: the last are masks
 * the compiler leaves out.
 */
typedef struct format {
    const char *operands;
    const char *mnemonics; /**< each between blanks */
} format;

/** @brief Every instruction ibm-clang has used in zash.  One that is missing
 *         is listed with bare numbers, and counted at the end. */
static const format FORMATS[] = {
    {
        "rr",
        " agfr agr algfr algr ar basr cgfr cgr clgfr clgr clr clst cr dlgr"
        " dlr dsgr lbr lcgr lcr lgbr lgfr lghr lgr lhr llcr llgcr llgfr"
        " llghr llgtr llhr lngr lnr locfhre locgre locgrh locgrhe locgrl"
        " locgrle locgrlh locgrne locgrnh locgrnhe locgrnl locgrnle locre"
        " locrh locrhe locrl locrle locrlh locrne locrnh locrnhe locrnl"
        " locrnle lpgr lpr lr ltgfr ltgr ltr lrvgr lrvr mlgr mvcl ngr nr"
        " ogr or sgfr sgr slgfr slgr slr sr srst xgr xr ",
    },
    {
        "ri",
        " afi agfi aghi ahi aih algfi brasl brct brctg cfi cgfi cghi chi"
        " cih clfi clgfi clih exrl iihf iilf larl lgfi lghi lgrl lhi llihf"
        " llihh llihl llilf llilh llill lochhie lochhih lochhihe lochhil"
        " lochhile lochhilh lochie lochih lochihe lochil lochile lochilh"
        " lochine lochinh lochinhe lochinl lochinle locghie locghih"
        " locghihe locghil locghile locghilh locghine locghinh locghinhe"
        " locghinl locghinle lrl mghi mhi msfi msgfi nihf nihh nihl nilf"
        " nilh nill oihf oihh oihl oilf oilh oill slfi slgfi stgrl strl"
        " tmhh tmhl tmlh tmll xihf xilf ",
    },
    {
        "rx",
        " a ag agf ah ahy al alg algf ay c cg cgf ch chf cl clg clgf clhf"
        " cly cy dl dlg ds dsg ic icy l la lay lb lbh lfh lg lgb lgf lgh lh"
        " lhh lhy llc llch llgc llgf llgh llgt llh llhh lrv lrvg lt ltg ltgf"
        " ly ml mlg ms msg msgf msy n ng ny o og oy s sg sgf sh shy sl slg"
        " slgf st stc stch stcy stfh stg sth sthh sthy strv strvg sty sy x"
        " xg xy ",
    },
    {
        "rs",
        " loce locg locge locgh locghe locgl locgle locglh locgne loch"
        " loche locl locle loclh locne sla sll sra srl ",
    },
    {
        "rrs",
        " cds cdsg cs csg csy icm lm lmg lmy rll rllg slag slak sllg sllk"
        " srag srak srlg srlk stcm stm stmg stmy ",
    },
    {
        "rrr",
        " agrk algrk alrk ark mgrk msgrkc msrkc ncgrk ncrk ngrk nngrk nnrk"
        " nogrk nork nrk nxgrk nxrk ocgrk ocrk ogrk ork selgre selgrh"
        " selgrhe selgrl selgrle selgrlh selgrne selre selrh selrhe selrl"
        " selrle selrlh selrne sgrk slgrk slrk srk xgrk xrk ",
    },
    {
        "rri",
        " aghik ahik alghsik alhsik cgrje cgrjh cgrjhe cgrjl cgrjle cgrjlh"
        " cgrjne clgrjh clgrjhe clgrjl clgrjle clrjh clrjhe clrjl clrjle"
        " crje crjh crjhe crjl crjle crjlh crjne ",
    },
    {
        "rii",
        " cgije cgijh cgijhe cgijl cgijle cgijlh cgijne cije cijh cijhe"
        " cijl cijle cijlh cijne clgijh clgijhe clgijl clgijle clijh"
        " clijhe clijl clijle ",
    },
    {"rriii", " risbg risbgn risbhg risblg rnsbg rosbg rxsbg "},
    {"i", " j je jh jhe jl jle jlh jne jnh jnhe jnl jnle jno jo "},
    {"x", " b be bh bhe bi bl ble blh bne "},
    {"ix", " bc pfd "},
    {"ir", " bcr "},
    {"r", " br ipm "},
    {
        "si",
        " agsi asi cghsi chhsi chsi clfhsi clghsi clhhsi cli cliy mvghi"
        " mvhhi mvhi mvi mviy ni niy oi oiy tm tmy xi xiy ",
    },
    {"ls", " clc mvc nc oc tr trt xc "},
    {"f", " lzdr lzer "},
    {"ff", " adbr cdbr ddbr ldr ltdbr mdbr sdbr sqdbr "},
    {"fr", " cdfbr cdgbr ldgr "},
    {"rf", " lgdr "},
    {"firi", " cdlfbr cdlgbr "},
    {"rifi", " cfdbr cgdbr clfdbr clgdbr fidbr "},
    {"fx", " adb cdb ddb ld ldy mdb sdb std stdy tcdb "},
    {"v", " vone vzero "},
    {"vv", " vlcb vlcf vlcg vlpb vlpf vlpg vlr wfcdb "},
    {"vi", " vgbm vrepib vrepif vrepig vrepih "},
    {"vvi", " vrepb vrepf vrepg vreph "},
    {
        "vxi",
        " vl vlbb vleb vlef vleg vleh vlrepb vlrepf vlrepg vlreph vst"
        " vsteb vstef vsteg vsteh ",
    },
    {"vrs", " vll vlvgb vlvgf vlvgg vlvgh vstl "},
    {"rvs", " vlgvb vlgvf vlgvg vlgvh "},
    {"vrr", " vlvgp "},
    {"vvs", " veslb veslf veslg veslh vesrlb vesrlf vesrlg vesrlh vlm vstm "},
    {
        "vvv",
        " vab vaf vag vah vaq vceqb vceqbs vceqf vceqfs vceqg vceqgs vceqh"
        " vceqhs vchb vchbs vchf vchfs vchg vchgs vchlb vchlbs vchlf"
        " vchlfs vchlg vchlgs vmnlb vmrhb vmrhf vmrhg vmrhh vmrlb vmrlf"
        " vmrlg vmrlh vmxlb vn vnc vno vnn vno vnx vo voc vsb vsf vsg vsh"
        " vsl vslb vsq vsra vsrab vsrl vsrlb vx wfadb wfddb wfmdb"
        " wfsdb ",
    },
    {
        "vvvi",
        " vfaeb vfaebs vfaezb vfaezbs vfeeb vfeebs vfeezb vfeezbs vfeneb"
        " vfenebs vfenezb vfenezbs vpdi vsldb ",
    },
    {"vvvv", " vperm vsel "},
};

/* ---- memory ----------------------------------------------------------- */

/** @brief Report an error and exit. */
[[noreturn]] static void die(const char *fmt, ...) {
    va_list ap;
    (void)fputs("asmlist: ", stderr);
    va_start(ap, fmt);
    (void)vfprintf(stderr, fmt, ap);
    va_end(ap);
    (void)fputc('\n', stderr);
    exit(1);
}

/** @brief One block of the arena. */
typedef struct chunk {
    struct chunk *prev;
    size_t used;
    size_t size;
    char data[];
} chunk;

/** @brief All strings and tables: they live until the program ends. */
static chunk *arena;

/** @brief `n` zeroed bytes from the arena, or exit. */
static void *take(size_t n) {
    static constexpr size_t ALIGN = alignof(max_align_t);
    if (n > SIZE_MAX / 2)
        die("out of memory");
    n = (n + ALIGN - 1) / ALIGN * ALIGN;
    if (!arena || arena->size - arena->used < n) {
        size_t size = n > CHUNK ? n : CHUNK;
        chunk *c = calloc(1, sizeof *c + size);
        if (!c)
            die("out of memory");
        c->prev = arena;
        c->size = size;
        arena = c;
    }
    void *p = arena->data + arena->used;
    arena->used += n;
    return p;
}

/** @brief Release the arena. */
static void arena_free(void) {
    while (arena) {
        chunk *prev = arena->prev;
        free(arena);
        arena = prev;
    }
}

/**
 * @brief Room for one more in a table: `v` itself, or a copy twice as large.
 * @param v    The table.
 * @param n    Entries in use.
 * @param cap  Entries it has room for, updated.
 * @param size Bytes in an entry.
 */
static void *room(void *v, size_t n, size_t *cap, size_t size) {
    if (n < *cap)
        return v;
    size_t more = *cap ? *cap * 2 : 64;
    if (more > SIZE_MAX / 2 / size)
        die("out of memory");
    void *p = take(more * size);
    if (n)
        memcpy(p, v, n * size);
    *cap = more;
    return p;
}

/** @brief Growable text. */
typedef struct buf {
    char *data;
    size_t len;
    size_t cap;
} buf;

/** @brief Append `n` bytes. */
static void buf_put(buf *b, const char *s, size_t n) {
    if (n >= b->cap - b->len) {
        size_t cap = (b->cap + n) * 2 + 64;
        char *p = take(cap);
        if (b->len)
            memcpy(p, b->data, b->len);
        b->data = p;
        b->cap = cap;
    }
    if (n)
        memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

/** @brief Append a string. */
static void buf_puts(buf *b, const char *s) {
    buf_put(b, s, strlen(s));
}

/** @brief Append blanks up to `column`, counted from 1, and at least one. */
static void buf_tab(buf *b, size_t line, int column) {
    do
        buf_put(b, " ", 1);
    while (b->len - line < (size_t)column - 1);
}

/** @brief Its text, for as long as the program runs. */
static const char *buf_text(const buf *b) {
    return b->len ? b->data : "";
}

/** @brief Copy of the `n` bytes at `s`, as a string. */
static char *copy(const char *s, size_t n) {
    char *p = take(n + 1);
    memcpy(p, s, n);
    return p;
}

/** @brief True if `s` starts with `prefix`. */
static bool starts(const char *s, const char *prefix) {
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

/** @brief True if `s` is one or more decimal digits. */
static bool is_number(const char *s) {
    size_t n = strspn(s, "0123456789");
    return n && !s[n];
}

/* ---- files ------------------------------------------------------------ */

/** @brief The bytes of a file.  A NUL follows them. */
typedef struct contents {
    char *data;
    size_t len;
} contents;

/** @brief Read a file.  Returns false if it cannot be opened. */
static bool read_file(const char *path, contents *out) {
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return false;
    size_t cap = 65'536;
    char *data = malloc(cap);
    size_t len = 0;
    ssize_t n = 0;
    while (data && (n = read(fd, data + len, cap - len)) != 0) {
        if (n < 0) {
            if (errno == EINTR)
                continue;
            die("%s: %s", path, strerror(errno));
        }
        len += (size_t)n;
        if (len == cap) {
            char *more = realloc(data, cap *= 2);
            if (!more)
                free(data);
            data = more;
        }
    }
    (void)close(fd);
    if (!data)
        die("out of memory");
    *out = (contents){.data = copy(data, len), .len = len};
    free(data);
    return true;
}

/** @brief The lines of a text file, without trailing blanks. */
typedef struct text {
    char **line;
    size_t n;
    size_t cap;
} text;

/** @brief Read a text file.  Returns false if it cannot be opened. */
static bool read_text(const char *path, text *out) {
    contents c;
    if (!read_file(path, &c))
        return false;
    for (char *p = c.data; p < c.data + c.len;) {
        char *end = strchr(p, '\n');
        char *next = end ? end + 1 : c.data + c.len;
        if (!end)
            end = next;
        while (end > p && (end[-1] == ' ' || end[-1] == '\r'))
            end--;
        *end = '\0';
        out->line = room(out->line, out->n, &out->cap, sizeof *out->line);
        out->line[out->n++] = p;
        p = next;
    }
    return true;
}

/* ---- the listing being made ------------------------------------------- */

/** @brief A symbol whose value belongs in a remark. */
typedef struct symbol {
    const char *name;
    const char *value;
} symbol;

/** @brief A C source file, read when a line of it is first needed. */
typedef struct source {
    const char *path;
    text lines;
} source;

/** @brief A branch, to be held against its label at the end of a function. */
typedef struct branch {
    size_t block; /**< number of the block it names */
    size_t target;
} branch;

/** @brief One function in the index. */
typedef struct row {
    const char *name;
    size_t line; /**< in the list of functions */
    size_t bytes;
    size_t instructions;
    size_t spills;
    unsigned frame;
} row;

/** @brief The function being listed. */
typedef struct function {
    const char *name;
    const char *place; /**< where it is defined, as `file:line` */
    size_t entry;      /**< of its object code in the program */
    size_t pc;         /**< next instruction there */
    size_t instructions;
    size_t spills;       /**< spills and reloads */
    unsigned number;     /**< of its blocks: the 3 in L#BB3_7 */
    unsigned depth;      /**< loops around the current block */
    bool looped;         /**< the current block was said to be in a loop */
    bool branched;       /**< the last instruction may leave the block */
    const char *where;   /**< C line of the next instruction, if it changed */
    const char *shown;   /**< C line last listed */
    const char *heading; /**< what the next label says of its loop */
    buf remarks;         /**< for the next instruction */
    buf operands;        /**< of the instruction being listed */
    buf body;
} function;

static text assembly;
static contents program;

static symbol *symbols;
static size_t nsymbols;
static size_t symbols_cap;

static source sources[FILES_MAX];
static size_t nsources;
/** @brief Path of each file number of the debug data. */
static const char *file_names[FILES_MAX];

static branch *branches;
static size_t nbranches;
static size_t branches_cap;
/** @brief Object code offset of each block of the function, or 0. */
static size_t *blocks;
static size_t nblocks;

static row *rows;
static size_t nrows;
static size_t rows_cap;

static size_t unknown;           /**< instructions FORMATS lacks */
static const char *unknown_name; /**< the first of them */

/* ---- symbols ---------------------------------------------------------- */

/** @brief qsort() and bsearch() order for symbols. */
static int by_name(const void *a, const void *b) {
    const symbol *x = a;
    const symbol *y = b;
    return strcmp(x->name, y->name);
}

/** @brief What a remark says of a symbol, or nullptr. */
static const char *symbol_value(const char *name) {
    symbol key = {.name = name};
    const symbol *s =
        nsymbols ? bsearch(&key, symbols, nsymbols, sizeof *symbols, by_name)
                 : nullptr;
    return s ? s->value : nullptr;
}

/** @brief Add a symbol: by_name() order comes later. */
static void add_symbol(const char *name, const char *value) {
    symbols = room(symbols, nsymbols, &symbols_cap, sizeof *symbols);
    symbols[nsymbols++] = (symbol){.name = name, .value = value};
}

/** @brief Value of a hexadecimal digit, or -1. */
static int hex_digit(char c) {
    static const char digits[] = "0123456789ABCDEF";
    const char *p = c ? strchr(digits, toupper((unsigned char)c)) : nullptr;
    return p ? (int)(p - digits) : -1;
}

/** @brief Hexadecimal ASCII as a quoted C string, cut at REMARK_MAX. */
static const char *quoted(const char *hex) {
    static const char printable[] =
        " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_"
        "`abcdefghijklmnopqrstuvwxyz{|}~";
    buf b = {};
    buf_puts(&b, "\"");
    for (size_t i = 0; hex[i] && hex[i + 1]; i += 2) {
        int c = hex_digit(hex[i]) * 16 + hex_digit(hex[i + 1]);
        if (c <= 0)
            break;
        if (b.len > REMARK_MAX) {
            buf_puts(&b, "...");
            break;
        }
        if (c == 0x0a)
            buf_puts(&b, "\\n");
        else if (c == 0x09)
            buf_puts(&b, "\\t");
        else if (c >= 0x20 && c < 0x7f)
            buf_put(&b, &printable[c - 0x20], 1);
        else
            buf_put(&b, ".", 1);
    }
    buf_puts(&b, "\"");
    return buf_text(&b);
}

/** @brief The digits of the `DC XLn'...'` lines from `i` on. */
static const char *constant(size_t i) {
    buf b = {};
    for (; i < assembly.n; i++) {
        const char *s = assembly.line[i];
        if (*s == '*' || strcmp(s, " DS 0B") == 0)
            continue;
        const char *hex = starts(s, " DC XL") ? strchr(s, '\'') : nullptr;
        if (!hex)
            break;
        hex++;
        buf_put(&b, hex, strcspn(hex, "'"));
    }
    return buf_text(&b);
}

/* ---- instructions ----------------------------------------------------- */

/** @brief An instruction as the compiler writes it. */
typedef struct instruction {
    const char *label; /**< only inline assembly has any here */
    const char *op;
    const char *operands;
} instruction;

/** @brief Take a line apart.  Returns false if it is no instruction. */
static bool parse_instruction(const char *line, instruction *out) {
    if (!*line || *line == '*' || *line == '\t' || starts(line, "L#") ||
        starts(line, "  "))
        return false;
    size_t label = strcspn(line, " ");
    const char *op = line + label + strspn(line + label, " ");
    size_t n = strcspn(op, " ");
    if (!n || (n == 2 && (starts(op, "DS") || starts(op, "DC"))))
        return false;
    *out = (instruction){
        .label = copy(line, label),
        .op = copy(op, n),
        .operands = op + n + strspn(op + n, " "),
    };
    return true;
}

/** @brief Operand letters of an instruction, or nullptr. */
static const char *format_of(const char *op) {
    char word[24];
    int n = snprintf(word, sizeof word, " %s ", op);
    if (n < 0 || (size_t)n >= sizeof word)
        return nullptr;
    for (char *p = word; *p; p++)
        *p = (char)tolower((unsigned char)*p);
    for (size_t i = 0; i < sizeof FORMATS / sizeof *FORMATS; i++)
        if (strstr(FORMATS[i].mnemonics, word))
            return FORMATS[i].operands;
    return nullptr;
}

/** @brief A symbol without quotes and what only the linkage needs. */
static const char *plain_symbol(const char *s) {
    buf b = {};
    for (; *s && *s != '@' && !starts(s, "-L#ada_sec_start"); s++)
        if (*s != '"')
            buf_put(&b, s, 1);
    /* An @ may be part of the name; @PLT is not. */
    for (; *s && strcmp(s, "@PLT") != 0 && !starts(s, "-L#ada_sec_start"); s++)
        if (*s != '"')
            buf_put(&b, s, 1);
    return buf_text(&b);
}

/**
 * @brief The name a function has in the listing.
 *
 * The compiler's copies of a function get names HLASM would not take:
 * f.880_rfcloned and f@@clone_%%nargs_4_private.880 are both f_880 here.
 */
static const char *function_name(const char *symbol) {
    const char *s = plain_symbol(symbol);
    const char *number = strrchr(s, '.');
    if (!number || !isdigit((unsigned char)number[1]) ||
        (!strstr(s, "@@clone") && !strstr(s, "_rfcloned")))
        return s;
    size_t n = strcspn(s, "@.");
    buf b = {};
    buf_put(&b, s, n);
    buf_puts(&b, "_");
    buf_put(&b, number + 1, strspn(number + 1, "0123456789"));
    return buf_text(&b);
}

/**
 * @brief Append a comment, on as many lines as it takes.
 * @param out   Gets it.
 * @param s     The text, broken at blanks.
 * @param place Set against the right edge, or "".
 */
static void put_comment(buf *out, const char *s, const char *place) {
    size_t line = out->len;
    buf_puts(out, "* ");
    while (*s) {
        size_t space = COL_END - (out->len - line);
        size_t n = z_strnlen(s, space + 1);
        if (n > space) {
            for (n = space; n && s[n] != ' ';)
                n--;
            if (!n)
                n = space;
        }
        buf_put(out, s, n);
        for (s += n; *s == ' ';)
            s++;
        if (*s) {
            buf_puts(out, "\n");
            line = out->len;
            buf_puts(out, "*     ");
        }
    }
    size_t width = strlen(place);
    if (width > COL_END - 2) {
        buf_puts(out, "\n");
        put_comment(out, place, "");
        return;
    }
    if (width) {
        if (out->len - line + 2 + width > COL_END) {
            buf_puts(out, "\n");
            line = out->len;
            buf_puts(out, "*");
        }
        while (out->len - line + width < COL_END)
            buf_puts(out, " ");
        buf_puts(out, place);
    }
    buf_puts(out, "\n");
}

/** @brief Append a symbol's name in the listing: L#.str.7 is str_7. */
static void put_symbol(buf *out, const char *name) {
    if (!starts(name, "L#")) {
        for (name = function_name(name); *name; name++)
            buf_put(out, strchr(".%", *name) ? "_" : name, 1);
        return;
    }
    name += 2;
    if (*name == '.')
        name++;
    for (; *name; name++)
        buf_put(out, *name == '.' ? "_" : name, 1);
}

/** @brief Append a remark for the next instruction. */
static void add_remark(buf *remarks, const char *s) {
    if (remarks->len)
        buf_puts(remarks, ", ");
    buf_puts(remarks, s);
}

/** @brief Append storage, D(...), with its registers named. */
static void put_storage(buf *out, const char *s, char kind) {
    const char *paren = strchr(s, '(');
    if (!paren) {
        buf_puts(out, s);
        return;
    }
    buf_put(out, s, (size_t)(paren - s) + 1);
    const char *second = strchr(paren, ',');
    const char *first = paren + 1;
    size_t n = strcspn(first, ",)");
    if (second) {
        if (kind == 'x')
            buf_puts(out, "R");
        buf_put(out, first, n);
        buf_puts(out, ",R");
        buf_puts(out, second + 1);
        return;
    }
    buf_puts(out, kind == 'x' ? ",R" : "R");
    buf_puts(out, first);
}

/**
 * @brief Append the operands of an instruction.
 * @param out     Gets them.
 * @param in      The instruction.
 * @param remarks Gets the values of the symbols, unless it is nullptr.
 */
static void put_operands(buf *out, const instruction *in, buf *remarks) {
    const char *format = format_of(in->op);
    size_t letters = format ? strlen(format) : 0;
    const char *s = in->operands;
    for (size_t i = 0; *s && i < OPERANDS_MAX; i++) {
        size_t n = 0;
        for (bool inside = false; s[n] && (inside || s[n] != ','); n++)
            inside = s[n] == '(' || (inside && s[n] != ')');
        char *operand = copy(s, n);
        s += n + (s[n] == ',');
        if (i)
            buf_puts(out, ",");
        char kind = i < letters ? format[i] : '?';
        bool number = is_number(operand);
        if (strchr("rfv", kind) && number) {
            char name = (char)toupper((unsigned char)kind);
            buf_put(out, &name, 1);
            buf_puts(out, operand);
        } else if (strchr("xsl", kind)) {
            put_storage(out, operand, kind);
        } else if (number || *operand == '-' || !strpbrk(operand, "#\"@_")) {
            buf_puts(out, operand);
        } else {
            const char *name = plain_symbol(operand);
            put_symbol(out, name);
            const char *value = remarks ? symbol_value(name) : nullptr;
            if (value)
                add_remark(remarks, value);
        }
    }
}

/** @brief Append an operation code, in capitals. */
static void put_op(buf *out, const char *op) {
    for (; *op; op++) {
        char c = (char)toupper((unsigned char)*op);
        buf_put(out, &c, 1);
    }
}

/**
 * @brief Collect what remarks need: strings, vector constants, the targets
 *        of EXRL, and the files of the debug data.
 */
static void collect_symbols(void) {
    for (size_t i = 0; i < assembly.n; i++) {
        const char *s = assembly.line[i];
        size_t n = strcspn(s, " ");
        if (strcmp(s + n, " DS 0H") == 0 && n) {
            const char *name = copy(s, n);
            instruction in;
            if (starts(s, "L#.str") || starts(s, "__func__")) {
                add_symbol(name, quoted(constant(i + 1)));
            } else if (starts(s, "L#CPI")) {
                buf b = {};
                buf_puts(&b, "X'");
                buf_puts(&b, constant(i + 1));
                buf_puts(&b, "'");
                add_symbol(name, buf_text(&b));
            } else if (starts(s, "L#tmp") && i + 1 < assembly.n &&
                       parse_instruction(assembly.line[i + 1], &in)) {
                buf b = {};
                put_op(&b, in.op);
                buf_puts(&b, " ");
                put_operands(&b, &in, nullptr);
                add_symbol(name, buf_text(&b));
            }
        } else if (starts(s, "* FileNo:") && i) {
            size_t number = strtoul(s + strlen("* FileNo:"), nullptr, 10);
            const char *place = assembly.line[i - 1] + 2;
            size_t path = strcspn(place, ": ");
            if (number < FILES_MAX && !file_names[number] &&
                starts(assembly.line[i - 1], "* ") && place[path] == ':' &&
                memchr(place, '.', path))
                file_names[number] = copy(place, path);
        }
    }
    if (nsymbols)
        qsort(symbols, nsymbols, sizeof *symbols, by_name);
}

/* ---- C source --------------------------------------------------------- */

/** @brief A path without its directories. */
static const char *base_name(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

/** @brief Text of a line of a source file, or "" if there is none. */
static const char *source_line(const char *path, size_t line) {
    source *s = nullptr;
    for (size_t i = 0; i < nsources && !s; i++)
        if (strcmp(sources[i].path, path) == 0)
            s = &sources[i];
    if (!s) {
        if (nsources == FILES_MAX)
            return "";
        s = &sources[nsources++];
        s->path = path;
        (void)read_text(path, &s->lines);
    }
    return line && line <= s->lines.n ? s->lines.line[line - 1] : "";
}

/**
 * @brief The comment for a place in the debug data.
 *
 * `src/a.c:1:2 @[ src/b.c:3:4 ]` is line 1 of a.c, inlined at line 3 of b.c:
 * the text of the former, and `a.c:1 from b.c:3`.
 *
 * @return The comment, or nullptr for code that belongs to no C line.
 */
static const char *source_comment(const char *place) {
    const char *code = nullptr;
    buf where = {};
    while (*place) {
        size_t colon = strcspn(place, ":");
        if (!place[colon])
            break;
        const char *file = copy(place, colon);
        char *end;
        size_t number = strtoul(place + colon + 1, &end, 10);
        if (!code) {
            if (!number)
                return nullptr;
            code = source_line(file, number);
            code += strspn(code, " \t");
        } else {
            buf_puts(&where, " from ");
        }
        char at[32];
        (void)snprintf(at, sizeof at, ":%zu", number);
        buf_puts(&where, base_name(file));
        buf_puts(&where, at);
        const char *next = strstr(end, "@[ ");
        if (!next)
            break;
        place = next + 3;
    }
    if (!code)
        return nullptr;
    buf b = {};
    put_comment(&b, code, buf_text(&where));
    return buf_text(&b);
}

/* ---- object code ------------------------------------------------------ */

/** @brief The big-endian value of `n` bytes of the program. */
static uint32_t field(size_t at, size_t n) {
    if (at > program.len || program.len - at < n)
        die("the program ends in the middle of a function");
    uint32_t v = 0;
    for (size_t i = 0; i < n; i++)
        v = v << 8 | (unsigned char)program.data[at + i];
    return v;
}

/** @brief Offset of the next XPLINK entry marker from `from` on, or die. */
static size_t find_marker(size_t from, const char *name) {
    static const unsigned char mark[] = {
        0x00, 0xc3, 0x00, 0xc5, 0x00, 0xc5, 0x00, 0xf1,
    };
    for (size_t i = from; i + sizeof mark <= program.len; i += 2)
        if (memcmp(program.data + i, mark, sizeof mark) == 0)
            return i;
    die("%s: not in the program", name);
}

/** @brief Number of the block in `L#BB3_7`: 7. */
static size_t block_number(const char *label) {
    const char *p = strchr(label, '_');
    return p ? strtoul(p + 1, nullptr, 10) : 0;
}

/** @brief Remember where a block starts. */
static void place_block(size_t block, size_t at) {
    if (block >= nblocks) {
        size_t n = block * 2 + 64;
        size_t *p = take(n * sizeof *p);
        if (nblocks)
            memcpy(p, blocks, nblocks * sizeof *p);
        blocks = p;
        nblocks = n;
    }
    blocks[block] = at;
}

/** @brief Pass over the object code of an instruction, noting a branch. */
static void advance(function *f, const instruction *in) {
    unsigned first = field(f->pc, 1);
    size_t size = first < 0x40 ? 2 : first < 0xc0 ? 4 : 6;
    const char *label = strstr(in->operands, "L#BB");
    if (label && size > 2) {
        /* Halfwords to go, signed: 32 bits in BRCL, 16 in the others. */
        int64_t go = first >> 4 == 0xc ? (int32_t)field(f->pc + 2, 4)
                                       : (int16_t)field(f->pc + 2, 2);
        branches = room(branches, nbranches, &branches_cap, sizeof *branches);
        branches[nbranches++] = (branch){
            .block = block_number(label),
            .target = (size_t)((int64_t)f->pc + go * 2),
        };
    }
    f->pc += size;
}

/** @brief Hold the function against its object code. */
static void check_function(const function *f) {
    /* The entry marker is 16 bytes: the mark, where the PPA1 is, and the
     * size of the stack frame.  At +16 the PPA1 has the length of the code,
     * marker included. */
    size_t marker = f->entry - 16;
    size_t ppa1 = marker + (size_t)(int32_t)field(marker + 8, 4);
    size_t length = field(ppa1 + 16, 4);
    if (f->pc - marker != length)
        die("%s: %zu bytes of assembly, %zu in the program", f->name,
            f->pc - marker, length);
    for (size_t i = 0; i < nbranches; i++)
        if (branches[i].block >= nblocks ||
            blocks[branches[i].block] != branches[i].target)
            die("%s: the program branches elsewhere than to block %zu", f->name,
                branches[i].block);
}

/* ---- one function ----------------------------------------------------- */

/** @brief List a branch table that follows the code. */
static void put_table(buf *out, size_t *line) {
    size_t start = out->len;
    const char *s = assembly.line[*line];
    put_symbol(out, copy(s, strcspn(s, " ")));
    size_t used = 0;
    for (; *line + 1 < assembly.n; (*line)++) {
        const char *entry = assembly.line[*line + 1];
        if (!starts(entry, " DC A(L#BB"))
            break;
        const char *name = entry + strlen(" DC A(L#");
        size_t n = strcspn(name, "-)");
        if (used && out->len - start + n > 68) {
            buf_puts(out, ")\n");
            start = out->len;
            used = 0;
        }
        if (!used++) {
            buf_tab(out, start, COL_OP);
            buf_puts(out, "DC");
            buf_tab(out, start, COL_OPERANDS);
            buf_puts(out, "A(");
        } else {
            buf_puts(out, ",");
        }
        buf_put(out, name, n);
    }
    buf_puts(out, used ? ")\n" : "\n");
}

/** @brief List an instruction, below its C line if that is a new one. */
static void put_instruction(function *f, const instruction *in) {
    /* A block without a label starts after a branch.  In a loop it says
     * so; one that does not is outside. */
    if (f->branched && !f->looped && strcmp(in->op, "j") != 0)
        f->depth = 0;
    f->looped = false;
    const char *format = format_of(in->op);
    f->branched = strstr(in->operands, "L#BB") != nullptr;
    if (!format && !unknown++)
        unknown_name = in->op;
    const char *comment = f->where ? source_comment(f->where) : nullptr;
    f->where = nullptr;
    if (comment && (!f->shown || strcmp(comment, f->shown) != 0)) {
        f->shown = comment;
        buf_puts(&f->body, comment);
    }

    f->operands.len = 0;
    put_operands(&f->operands, in, &f->remarks);
    if (strcmp(in->op, "b") == 0 && strcmp(in->operands, "2(7)") == 0)
        add_remark(&f->remarks, "return");
    if (strcmp(in->op, "bcr") == 0 && starts(in->operands, "0,"))
        add_remark(&f->remarks, "no-op");
    /* A remark there is no room for goes above the instruction. */
    size_t column = COL_OPERANDS + f->operands.len + 1;
    if (column < COL_REMARKS)
        column = COL_REMARKS;
    if (column + f->depth + 1 + f->remarks.len > COL_END + 1) {
        put_comment(&f->body, buf_text(&f->remarks), "");
        f->remarks.len = 0;
    }

    size_t line = f->body.len;
    buf_puts(&f->body, in->label);
    buf_tab(&f->body, line, COL_OP);
    put_op(&f->body, in->op);
    buf_tab(&f->body, line, COL_OPERANDS);
    buf_puts(&f->body, buf_text(&f->operands));
    if (f->depth || f->remarks.len) {
        buf_tab(&f->body, line, COL_REMARKS);
        for (unsigned i = 0; i < f->depth; i++)
            buf_puts(&f->body, "|");
        if (f->depth && f->remarks.len)
            buf_puts(&f->body, " ");
        buf_puts(&f->body, buf_text(&f->remarks));
    }
    buf_puts(&f->body, "\n");
    f->remarks.len = 0;
    f->instructions++;
    advance(f, in);
}

/** @brief Start a labelled block. */
static void put_label(function *f, const char *line) {
    const char *label = copy(line, strcspn(line, " "));
    if (!f->looped)
        f->depth = 0;
    f->branched = false;
    place_block(block_number(label), f->pc);
    size_t start = f->body.len;
    put_symbol(&f->body, label);
    buf_tab(&f->body, start, COL_OP);
    buf_puts(&f->body, "DS");
    buf_tab(&f->body, start, COL_OPERANDS);
    buf_puts(&f->body, "0H");
    if (f->heading) {
        buf_tab(&f->body, start, COL_REMARKS);
        buf_puts(&f->body, f->heading);
    }
    buf_puts(&f->body, "\n");
    f->heading = nullptr;
}

/**
 * @brief Take in a comment of the compiler.
 * @param f    The function.
 * @param line Its line, moved past the comment if that is wrapped.
 */
static void read_comment(function *f, size_t *line) {
    const char *s = assembly.line[*line] + 1;
    s += strspn(s, " ");
    size_t path = strcspn(s, ": ");
    if (s[path] == ':' && memchr(s, '.', path) && isdigit(s[path + 1])) {
        /* A place, wrapped if it was inlined through many calls. */
        buf b = {};
        buf_puts(&b, s);
        while (*line + 1 < assembly.n && assembly.line[*line + 1][0] == '*' &&
               !starts(assembly.line[*line + 1], "* FileNo:")) {
            while (b.len % WRAP)
                buf_puts(&b, " ");
            const char *more = assembly.line[++*line];
            buf_puts(&b, more[1] ? more + 2 : "");
        }
        f->where = buf_text(&b);
    } else if (starts(s, "FileNo:") && !f->place) {
        size_t number = strtoul(s + strlen("FileNo:"), nullptr, 10);
        const char *at = strstr(s, "Line:");
        const char *name =
            number < FILES_MAX && file_names[number] ? file_names[number] : "";
        buf b = {};
        buf_puts(&b, name);
        buf_puts(&b, ":");
        if (at)
            buf_put(&b, at + 5, strspn(at + 5, "0123456789"));
        f->where = buf_text(&b);
        f->place = base_name(f->where);
    } else if (strstr(s, "Loop") && !strstr(s, "Child Loop") &&
               !strstr(s, "Parent Loop")) {
        const char *depth = strstr(s, "Depth=");
        if (!depth)
            return;
        f->depth = (unsigned)strtoul(depth + strlen("Depth="), nullptr, 10);
        f->looped = true;
        if (strstr(s, "Loop Header")) {
            char text[32];
            (void)snprintf(text, sizeof text, "loop, depth %u", f->depth);
            f->heading = copy(text, strlen(text));
        }
    } else if (strstr(s, "Spill") || strstr(s, "Reload")) {
        f->spills++;
        buf b = {};
        for (; *s; s++) {
            char c = (char)tolower((unsigned char)*s);
            buf_put(&b, &c, 1);
        }
        add_remark(&f->remarks, buf_text(&b));
    } else if (starts(s, "Load ") && strstr(s, " from offset")) {
        s += strlen("Load ");
        size_t n = strcspn(s, " ");
        bool entry = n > 2 && memcmp(s + n - 2, "+8", 2) == 0;
        add_remark(&f->remarks, function_name(copy(s, entry ? n - 2 : n)));
        if (entry)
            buf_puts(&f->remarks, " entry");
    }
}

/** @brief Append the box that names a function, then its listing. */
static void put_function(buf *out, const function *f, unsigned frame) {
    static const char rule[] = "***********************************************"
                               "************************"
                               "\n";
    char counts[96];
    (void)snprintf(counts, sizeof counts,
                   "%zu instructions, frame %u, %zu spills and reloads",
                   f->instructions, frame, f->spills);
    buf_puts(out, "\n");
    buf_puts(out, rule);
    put_comment(out, f->name, f->place ? f->place : "");
    put_comment(out, counts, "");
    buf_puts(out, rule);
    size_t start = out->len;
    buf_puts(out, f->name);
    buf_tab(out, start, COL_OP);
    buf_puts(out, "DS");
    buf_tab(out, start, COL_OPERANDS);
    buf_puts(out, "0H\n");
    buf_put(out, buf_text(&f->body), f->body.len);
}

/** @brief Number of lines in a buffer from `from` on. */
static size_t count_lines(const buf *b, size_t from) {
    size_t n = 0;
    for (size_t i = from; i < b->len; i++)
        n += b->data[i] == '\n';
    return n;
}

/**
 * @brief List one function.
 * @param out  Gets the listing.
 * @param line Its `Begin function` line; left at the last line it has.
 * @param f    The function before, whose object code this one's follows, and
 *             whose buffer is used again.
 */
static void list_function(buf *out, size_t *line, function *f) {
    f->name =
        function_name(assembly.line[*line] + strlen("* -- Begin function "));
    f->place = f->where = f->shown = f->heading = nullptr;
    f->instructions = f->spills = 0;
    f->depth = 0;
    f->looped = f->branched = false;
    f->remarks.len = f->body.len = 0;
    nbranches = 0;
    if (nblocks)
        memset(blocks, 0, nblocks * sizeof *blocks);

    size_t marker = find_marker(f->pc, f->name);
    f->entry = f->pc = marker + 16;
    /* The low five bits are flags; the size is a multiple of 32. */
    unsigned frame = field(marker + 12, 4) & ~31u;

    bool code = false;
    for (; *line < assembly.n; ++*line) {
        const char *s = assembly.line[*line];
        instruction in;
        if (starts(s, "* -- End function"))
            break;
        if (starts(s, "L#func_begin")) {
            code = true;
        } else if (starts(s, "L#func_end")) {
            code = false;
        } else if (starts(s, "L#JTI")) {
            put_table(&f->body, line);
        } else if (!code) {
            continue;
        } else if (*s == '*') {
            read_comment(f, line);
        } else if (starts(s, "L#BB")) {
            put_label(f, s);
        } else if (parse_instruction(s, &in)) {
            put_instruction(f, &in);
        } else if (*s != 'L' && *s != ' ' && *s != '\t' &&
                   strstr(s, " DS 0H")) {
            /* A label of inline assembly. */
            buf_puts(&f->body, s);
            buf_puts(&f->body, "\n");
        }
    }
    check_function(f);

    size_t start = out->len;
    size_t before = nrows ? rows[nrows - 1].line : 0;
    put_function(out, f, frame);
    rows = room(rows, nrows, &rows_cap, sizeof *rows);
    rows[nrows++] = (row){
        .name = f->name,
        .line = before + count_lines(out, start),
        .bytes = f->pc - f->entry,
        .instructions = f->instructions,
        .spills = f->spills,
        .frame = frame,
    };
}

/* ---- the whole listing ------------------------------------------------ */

/** @brief Append the text before the functions: what this is, and the index. */
static void put_index(buf *out, const char *flags) {
    static const char about[] =
        "*\n"
        "* Above the instructions stands the C line they were made from, with\n"
        "* its place on the right.  Optimised code goes back and forth "
        "between\n"
        "* lines.  `a.c:1 from b.c:2` is line 1 of a.c, inlined at line 2 of\n"
        "* b.c.  A name such as parse_not_887 is a copy of parse_not that the\n"
        "* compiler made for some of its callers.\n"
        "*\n"
        "* In the remarks each | is a loop around the instruction, and a "
        "spill\n"
        "* or reload is a register saved to the stack or fetched from it.  R4\n"
        "* is the stack pointer less 2048, R1 to R3 have the first "
        "parameters,\n"
        "* R3 the result, and R7 the return address.\n"
        "*\n"
        "* The code was held against the program zash: it is what ships.\n"
        "*\n"
        "*   line  bytes instrs frame spills  function\n";
    size_t total = 0;
    size_t bytes = 0;
    for (size_t i = 0; i < nrows; i++) {
        total += rows[i].instructions;
        bytes += rows[i].bytes;
    }
    char text[160];
    (void)snprintf(text, sizeof text,
                   "* zash: %zu functions, %zu instructions, %zu bytes\n",
                   nrows, total, bytes);
    buf_puts(out, text);
    put_comment(out, flags, "");
    buf_puts(out, about);
    size_t before = count_lines(out, 0) + nrows;
    /* A row's line is that of the end of its function; the next one starts
     * there, after a blank line and the rule of its box. */
    size_t end = 0;
    for (size_t i = 0; i < nrows; i++) {
        const row *r = &rows[i];
        (void)snprintf(text, sizeof text, "* %6zu %6zu %6zu %5u %6zu  ",
                       before + end + 3, r->bytes, r->instructions, r->frame,
                       r->spills);
        buf_puts(out, text);
        buf_puts(out, r->name);
        buf_puts(out, "\n");
        end = r->line;
    }
}

/** @brief Write the parts of the listing to a file. */
static void write_listing(const char *path, const buf *index, const buf *body,
                          const text *stub) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd < 0)
        die("%s: %s", path, strerror(errno));
#ifdef __MVS__
#if (__CHARSET_LIB == 1)
    struct file_tag tag = {.ft_ccsid = 819, .ft_txtflag = 1};
    if (fcntl(fd, F_SETTAG, &tag) < 0)
        die("%s: cannot tag it: %s", path, strerror(errno));
#endif
#endif
    FILE *f = fdopen(fd, "w");
    if (!f)
        die("%s: %s", path, strerror(errno));
    (void)fwrite(buf_text(index), 1, index->len, f);
    (void)fwrite(buf_text(body), 1, body->len, f);
    (void)fputc('\n', f);
    for (size_t i = 0; i < stub->n; i++)
        (void)fprintf(f, "%s\n", stub->line[i]);
    bool bad = ferror(f) != 0;
    if (fclose(f) != 0 || bad)
        die("%s: %s", path, strerror(errno));
}

int main(int argc, char **argv) {
    if (argc != 6) {
        (void)fputs("usage: asmlist output assembly program stub flags\n",
                    stderr);
        return 2;
    }
    text stub = {};
    if (!read_text(argv[2], &assembly))
        die("%s: %s", argv[2], strerror(errno));
    if (!read_file(argv[3], &program))
        die("%s: %s", argv[3], strerror(errno));
    if (!read_text(argv[4], &stub))
        die("%s: %s", argv[4], strerror(errno));

    collect_symbols();
    buf body = {};
    function f = {};
    for (size_t i = 0; i < assembly.n; i++)
        if (starts(assembly.line[i], "* -- Begin function "))
            list_function(&body, &i, &f);
    if (!nrows)
        die("%s: no functions: not the compiler's assembly?", argv[2]);

    buf index = {};
    put_index(&index, argv[5]);
    write_listing(argv[1], &index, &body, &stub);
    if (unknown)
        (void)fprintf(stderr,
                      "asmlist: %zu instructions are not in FORMATS (%s): their"
                      " registers are bare numbers\n",
                      unknown, unknown_name);
    arena_free();
    return 0;
}
