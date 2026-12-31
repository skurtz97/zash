/**
 * @file parser.c
 * @brief Lexer and recursive-descent parser.
 *
 * The parser reads characters from the input stack (input.c) and builds a
 * tree (ast.h) in an arena.  Words are stored as a list of typed parts;
 * no control bytes are embedded in strings, so the same code is correct
 * in ASCII and in EBCDIC.
 */
#include "parser.h"

#include "charset.h"
#include "vector.h"

#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

/* ---- tokens ---------------------------------------------------------- */

/**
 * @brief Kinds of token.
 */
typedef enum tok_kind : uint8_t {
    T_EOF,
    T_NL,
    T_SEMI,
    T_AMP,
    T_AND,
    T_OR,
    T_PIPE,
    T_LP,
    T_RP,
    T_DSEMI,
    T_SEMIAMP,
    T_WORD,
    T_REDIR,
} tok_kind;

/**
 * @brief Reserved words: X(enum, spelling).
 *
 * `enum keyword` and `keyword_lookup()` are both made from this.
 */
#define KEYWORDS(X)                                                            \
    X(KW_IF, "if")                                                             \
    X(KW_THEN, "then")                                                         \
    X(KW_ELSE, "else")                                                         \
    X(KW_ELIF, "elif")                                                         \
    X(KW_FI, "fi")                                                             \
    X(KW_DO, "do")                                                             \
    X(KW_DONE, "done")                                                         \
    X(KW_CASE, "case")                                                         \
    X(KW_ESAC, "esac")                                                         \
    X(KW_WHILE, "while")                                                       \
    X(KW_UNTIL, "until")                                                       \
    X(KW_FOR, "for")                                                           \
    X(KW_IN, "in")                                                             \
    X(KW_LBRACE, "{")                                                          \
    X(KW_RBRACE, "}")                                                          \
    X(KW_BANG, "!")                                                            \
    X(KW_FUNCTION, "function")                                                 \
    X(KW_TIME, "time")                                                         \
    X(KW_SELECT, "select")                                                     \
    X(KW_DLBRACKET, "[[")                                                      \
    X(KW_DRBRACKET, "]]")

/**
 * @brief Reserved words.
 */
typedef enum keyword : uint8_t {
    KW_NONE,
#define KW_ENUM(kw, text) kw,
    KEYWORDS(KW_ENUM)
#undef KW_ENUM /* NOLINT(readability-trailing-comma) */
} keyword;

/**
 * @brief The current token.
 */
typedef struct token {
    tok_kind t;
    keyword kw;    /**< T_WORD: reserved word this could be */
    redir_op op;   /**< T_REDIR */
    bool strip;    /**< T_REDIR: <<- */
    bool bare;     /**< T_WORD: one unquoted literal (may be an alias) */
    bool alias_ok; /**< T_WORD: follows an alias whose value ends blank */
    int fd;        /**< T_REDIR */
    word *word;    /**< T_WORD */
} token;

/**
 * @brief A here-document whose body has not been read yet.
 *
 * The body starts on the line after the command, so its redirection is
 * queued when the `<<` is parsed and filled in at the next newline.
 */
typedef struct heredoc {
    struct heredoc *next;
    redir *redir;
    const char *delim;
    bool quoted;
    bool strip;
} heredoc;

static arena *pa; /**< where the tree being built is allocated */
static token tok;
/**
 * @brief `tok` has been peeked at and not yet consumed.
 */
static bool tok_pushed;
/**
 * @brief Queue of here-documents waiting for their bodies.
 */
static heredoc *here_head;
/**
 * @brief Where the next pending here-document is linked.
 */
/** @brief Append `item` to a singly-linked AST list via its tail pointer. */
#define LIST_APPEND(tail, item)                                                \
    do {                                                                       \
        *(tail) = (item);                                                      \
        (tail) = &(*(tail))->next;                                             \
    } while (0)

static heredoc **here_tail = &here_head;
/**
 * @brief The token lex_token() reads next is a here-document delimiter.
 *
 * Set by read_redir_op() for `<<` and consumed by read_word(): the
 * delimiter is the one word of the shell grammar that is not expanded at
 * all (POSIX 2.7.4), so it is lexed with its own rules.
 */
static bool delim_next;

/**
 * @brief The lexer is inside `[[ ]]`, where `<` and `>` are comparison
 * operators, not redirections.
 */
static bool in_cond;

/**
 * @brief Set by input_fill() when an alias whose value ends in a blank runs
 * out: the next word is then subject to alias substitution too.
 */
bool alias_ended_blank;

static node *parse_clist(void);
static node *parse_command_node(void);
static node *parse_substring(const char *s, size_t len);

/**
 * @brief Forget any half-read token and pending here-documents (after an
 * error).
 */
void parser_reset(void) {
    in_cond = false;
    tok_pushed = false;
    delim_next = false;
    here_head = nullptr;
    here_tail = &here_head;
}

/**
 * @brief Report a syntax error at the current line and abort the command.
 */
[[noreturn]] static void syntax_error(const char *msg) {
    cur_lineno = input->lineno;
    parser_reset();
    sh_error("syntax error: %s", msg);
}

/**
 * @brief Push one character back onto the input.
 */
static void unget(int c) {
    if (c != PEOF)
        input->p--;
}

/**
 * @brief pgetc(), with line continuations removed.
 *
 * POSIX removes backslash-newline before it splits the input into tokens,
 * so `;\<newline>;` is `;;` and `${v\<newline>#x}` is `${v#x}`.  Words
 * do this as they read (read_parts()); this is for the places in between,
 * operators and the parts of a parameter expansion, which read character
 * by character.
 *
 * A backslash that turns out not to start a continuation must be given
 * back with the character after it, and a caller may then unget() the
 * backslash too.  Two ungets cannot cross a buffer refill, so when the
 * pair is not already in the buffer it is pushed back as input of its
 * own.
 */
static int pgetc_bnl(void) {
    for (;;) {
        input_src *in = input;
        if (in->end - in->p >= 2) {
            if (in->p[0] == '\\' && in->p[1] == '\n') {
                in->p += 2;
                in->lineno++;
                continue;
            }
            return (unsigned char)*in->p++;
        }
        int c = pgetc();
        if (c != '\\')
            return c;
        int c2 = pgetc();
        if (c2 == '\n') {
            input->lineno++;
            continue;
        }
        char *s = arena_alloc(pa, 2);
        size_t n = 0;
        s[n++] = '\\';
        if (c2 != PEOF)
            s[n++] = (char)c2;
        input_push_back(s, n);
        return pgetc();
    }
}

/**
 * @brief Allocate zeroed memory in the parse arena.
 */
static void *pnew(size_t n) {
    return memset(arena_alloc(pa, n), 0, n);
}

/* ---- building words -------------------------------------------------- */

/**
 * @brief A word under construction: its parts so far and the literal text being
 * gathered.
 */
typedef struct pbuild {
    wpart *head;
    wpart **tail;
    strbuf lit; /**< literal text not yet turned into a part */
    bool litq;  /**< ... and whether it is quoted */
    bool force; /**< emit the literal even if empty: '' or "" */
} pbuild;

/**
 * @brief What surrounds the text being read, which decides what ends it and
 * which characters are special.
 */
typedef enum lex_mode : uint8_t {
    M_WORD,     /**< a command word: ends at a metacharacter */
    M_DQ,       /**< inside "...": ends at the closing quote */
    M_BRACE,    /**< the word in ${x:-word}: ends at } */
    M_BRACE_DQ, /**< the same, inside double quotes */
    M_ARITH,    /**< $(( ... )): ends at )) */
    M_HERE,     /**< here-document body: ends at end of input */
    M_DELIM,    /**< here-document delimiter: a word, nothing expanded */
    M_DELIM_DQ, /**< the same, inside "..." */
} lex_mode;

static int read_parts_to(pbuild *b, lex_mode mode, bool litq, int stop);

/** @brief read_parts_to() with no extra character to stop at. */
static void read_parts(pbuild *b, lex_mode mode, bool litq) {
    (void)read_parts_to(b, mode, litq, 0);
}

/**
 * @brief Start building a word.
 */
static void pb_init(pbuild *b) {
    b->head = nullptr;
    b->tail = &b->head;
    sb_init(&b->lit, pa);
    b->litq = false;
    b->force = false;
}

/**
 * @brief Append a finished part to the word.
 */
static wpart *pb_add(pbuild *b, part_kind kind, bool q) {
    wpart *p = pnew(sizeof *p);
    p->kind = kind;
    p->quoted = q;
    LIST_APPEND(b->tail, p);
    return p;
}

/**
 * @brief Turn the literal text gathered so far into a P_LIT part.
 */
static void pb_flush(pbuild *b) {
    if (!b->lit.len && !b->force)
        return;
    size_t len = b->lit.len;
    const char *s = sb_cstr(&b->lit);
    wpart *p = pb_add(b, P_LIT, b->litq);
    p->u.lit.s = s;
    p->u.lit.len = len;
    sb_init(&b->lit, pa);
    b->force = false;
}

/**
 * @brief Add one literal character, starting a new part when the quoting
 * changes.
 */
static void pb_lit(pbuild *b, int c, bool quoted) {
    if ((b->lit.len || b->force) && b->litq != quoted)
        pb_flush(b);
    b->litq = quoted;
    sb_putc(&b->lit, (char)c);
}

/**
 * @brief pb_lit() for a run of characters.
 */
static void pb_put(pbuild *b, const char *s, size_t n, bool quoted) {
    if ((b->lit.len || b->force) && b->litq != quoted)
        pb_flush(b);
    b->litq = quoted;
    sb_put(&b->lit, s, n);
}

/**
 * @brief Characters that read_parts_to() may treat as more than literal
 *        text in some mode, and so end a run it copies whole.
 *
 * Everything else, the letters, digits and most punctuation of a script,
 * goes into the word as it is in every mode. NUL is here too, so a stop
 * character of 0 (none) never needs testing against a run.
 */
static const bool run_end[256] = {
    ['\0'] = true, ['\n'] = true, [' '] = true,  ['\t'] = true, [';'] = true,
    ['&'] = true,  ['|'] = true,  ['<'] = true,  ['>'] = true,  ['('] = true,
    [')'] = true,  ['\\'] = true, ['\''] = true, ['"'] = true,  ['$'] = true,
    ['`'] = true,  ['}'] = true,
};

/**
 * @brief Copy the plain characters at the read position into the word.
 *
 * Reading them one pgetc() and one pb_lit() at a time was most of the
 * cost of parsing.  Only what is already in the buffer is taken; the
 * caller's own loop refills it.
 *
 * @param stop A character that also ends the run (see read_parts_to()),
 *             or 0.
 * @return Whether there was anything to copy.
 */
static const unsigned char run_end16[16] = {
    '\n', ' ', '\t', ';',  '&', '|', '<', '>',
    '(',  ')', '\\', '\'', '"', '$', '`', '}',
};

/** @brief Fast-scan a literal word-body run using SIMD before the char loop. */
static bool pb_run(pbuild *b, bool quoted, int stop) {
    input_src *in = input;
    const char *s = in->p;
    const char *e;
    if (!stop) {
        e = s + simd_find_set16_or_0(s, (size_t)(in->end - s), run_end16);
    } else {
        e = s;
        while (e < in->end && !run_end[(unsigned char)*e] &&
               (unsigned char)*e != stop)
            e++;
    }
    if (e == s)
        return false;
    in->p = e;
    pb_put(b, s, (size_t)(e - s), quoted);
    return true;
}

/**
 * @brief Record an empty quoted string (`''` or `""`), which still makes a
 * field.
 */
static void pb_empty_quoted(pbuild *b) {
    if (!b->lit.len) {
        b->litq = true;
        b->force = true;
    }
}

/**
 * @brief Is `c` a special parameter character (`@ * # ? - $ ! 0`)?
 */
static bool is_special_param(int c) {
    return c == '@' || c == '*' || c == '#' || c == '?' || c == '-' ||
           c == '$' || c == '!';
}

/**
 * @brief Can `c` appear in a variable name?
 */
static bool is_name_char(int c) {
    return c != PEOF && (isalnum(c) || c == '_');
}

/**
 * @brief Create a parameter record for a name.
 *
 * The kind of parameter (variable, positional, special) is worked out
 * here, once, not at every expansion.
 */
static param *new_param(const char *name, size_t nlen) {
    param *pm = pnew(sizeof *pm);
    pm->name = name;
    pm->nlen = nlen;
    pm->op = PS_NORMAL;
    if (isdigit((unsigned char)name[0])) {
        pm->type = PT_POS;
        /* A number too large for any parameter list is simply unset; INT_MAX
         * is not a valid index, so the range check in param_value rejects it.
         */
        errno = 0;
        long v = strtol(name, nullptr, 10);
        pm->pos = errno == 0 && v <= INT_MAX ? (int)v : INT_MAX;
    } else if (is_special_param((unsigned char)name[0])) {
        pm->type = PT_SPECIAL;
        pm->special = name[0];
    } else {
        pm->type = PT_VAR;
    }
    return pm;
}

/**
 * @brief Read the name that follows `$` when it is not in braces.
 * @return The parameter, or nullptr if `$` is not followed by a name (it
 *         is then an ordinary character).
 */
static param *read_param_name(int c, bool braced) {
    strbuf sb;
    sb_init(&sb, pa);
    sb_putc(&sb, (char)c);
    if (isalpha(c) || c == '_') {
        while (is_name_char(c = pgetc_bnl()))
            sb_putc(&sb, (char)c);
        unget(c);
    } else if (braced && isdigit(c)) {
        while ((c = pgetc_bnl()) != PEOF && isdigit(c))
            sb_putc(&sb, (char)c);
        unget(c);
    }
    size_t len = sb.len;
    return new_param(sb_cstr(&sb), len);
}

/**
 * @brief Parse the rest of `${x:off}` or `${x:off:len}`, after the colon.
 *
 * Both are arithmetic, read as text and evaluated when expanded; the
 * text is literal, so `${x: -1}` needs its space as in bash and ksh93.
 */
static void parse_substr(param *pm, lex_mode mode) {
    pm->op = PS_SUBSTR;
    pbuild ab;
    pb_init(&ab);
    int end = read_parts_to(&ab, mode, true, ':');
    pb_flush(&ab);
    pm->arg = ab.head;
    if (end != ':')
        return;
    pb_init(&ab);
    pb_empty_quoted(&ab); /* ${x:1:} has an empty length, which is 0 */
    read_parts(&ab, mode, true);
    pb_flush(&ab);
    pm->arg2 = ab.head;
}

/**
 * @brief Parse the rest of `${x/pat/rep}`, after the first slash.
 *
 * `//` replaces every match, `/#` one at the start and `/%` one at the
 * end. The pattern ends at the next unquoted slash; without one there
 * is no replacement and matches are deleted. Like a trim pattern, the
 * pattern is not quoted by surrounding double quotes.
 */
static void parse_replace(param *pm, lex_mode mode, bool q) {
    int c = pgetc_bnl();
    pm->op = c == '/'   ? PS_REPLALL
             : c == '#' ? PS_REPLL
             : c == '%' ? PS_REPLR
                        : PS_REPL;
    if (pm->op == PS_REPL)
        unget(c);
    pbuild ab;
    pb_init(&ab);
    if (pm->op == PS_REPLALL) {
        /* `${v////X}` and `${v///}`: a leading slash is the pattern. */
        int c2 = pgetc_bnl();
        if (c2 == '/')
            pb_lit(&ab, '/', false);
        else
            unget(c2);
    }
    int end = read_parts_to(&ab, mode, false, '/');
    pb_flush(&ab);
    pm->arg = ab.head;
    if (end != '/')
        return;
    pb_init(&ab);
    read_parts(&ab, mode, q);
    pb_flush(&ab);
    pm->arg2 = ab.head;
}

/**
 * @brief Parse `${...}`: the name, an optional operator and its word.
 * @param b  Word being built.
 * @param q  The expansion is quoted.
 * @param dq It is inside double quotes or a here-document.
 */
static void parse_braced_param(pbuild *b, bool q, bool dq) {
    bool length = false;
    bool indirect = false;
    param *pm = nullptr;
    int c = pgetc_bnl();
    if (c == '!') {
        /* ${!name} is indirect; ${!}, ${!:-x} and ${!?}, ${!-x}, ${!=x},
         * ${!+x} are $! itself with an operator, as POSIX reads them
         * (FreeBSD's expansion/question1.0 checks ${!?}), not an
         * indirect $? or $-. */
        int c2 = pgetc_bnl();
        if (c2 > 0 && c2 != '}' && !strchr("?-=+", c2) &&
            (is_name_char(c2) || is_special_param(c2))) {
            indirect = true;
            c = c2;
        } else {
            unget(c2);
        }
    }
    if (c == '#' && !indirect) {
        int c2 = pgetc_bnl();
        if (c2 == '}') { /* ${#} */
            pb_add(b, P_PARAM, q)->u.param = new_param("#", 1);
            return;
        }
        if (c2 == '#' || c2 == '-' || c2 == '?') {
            /*
             * ${##}, ${#-} and ${#?} are lengths of $#, $- and $?.  With
             * more before the brace it is $# and an operator: ${##x} and
             * ${###x} trim it, ${#-x} and ${#?msg} test it, as in ash.
             */
            int c3 = pgetc_bnl();
            unget(c3);
            if (c3 == '}') {
                length = true;
                c = c2;
            } else {
                pm = new_param("#", 1);
                c = c2; /* the operator, already read */
            }
        } else if (c2 == '=' || c2 == '+' || c2 == ':' || c2 == '%') {
            pm = new_param("#", 1); /* ${#+x}, ${#:-x}, ${#%x}: $# */
            c = c2;
        } else if (is_name_char(c2) || is_special_param(c2)) {
            length = true;
            c = c2;
        } else {
            unget(c2);
        }
    }
    if (!pm) {
        if (c == PEOF || !(is_name_char(c) || is_special_param(c)))
            syntax_error("bad substitution");
        pm = read_param_name(c, true);
        c = pgetc_bnl();
    }
    pm->indirect = indirect;
    pm->rare = indirect;
    if (length) {
        if (c != '}')
            syntax_error("bad substitution");
        pm->op = PS_LENGTH;
        pb_add(b, P_PARAM, q)->u.param = pm;
        return;
    }
    if (c == '}') {
        pb_add(b, P_PARAM, q)->u.param = pm;
        return;
    }
    lex_mode mode = dq ? M_BRACE_DQ : M_BRACE;
    if (c == '/') {
        parse_replace(pm, mode, q);
        pm->rare = true;
        pb_add(b, P_PARAM, q)->u.param = pm;
        return;
    }
    if (c == ':') {
        c = pgetc_bnl();
        if (c != '-' && c != '=' && c != '?' && c != '+') {
            unget(c);
            parse_substr(pm, mode);
            pm->rare = true;
            pb_add(b, P_PARAM, q)->u.param = pm;
            return;
        }
        pm->colon = true;
    }
    bool trim = false;
    switch (c) {
    case '-':
        pm->op = PS_MINUS;
        break;
    case '=':
        pm->op = PS_EQUAL;
        break;
    case '?':
        pm->op = PS_QUESTION;
        break;
    case '+':
        pm->op = PS_PLUS;
        break;
    case '#':
    case '%': {
        if (pm->colon)
            syntax_error("bad substitution");
        int c2 = pgetc_bnl();
        bool twice = c2 == c;
        if (!twice)
            unget(c2);
        if (c == '#')
            pm->op = twice ? PS_TRIMLL : PS_TRIML;
        else
            pm->op = twice ? PS_TRIMRR : PS_TRIMR;
        trim = true;
        break;
    }
    default:
        syntax_error("bad substitution");
    }
    /*
     * Inside double quotes the word of - = ? + is itself quoted, but a
     * trim pattern is not: "${x#*.}" still treats * as a wildcard.
     */
    pbuild ab;
    pb_init(&ab);
    read_parts(&ab, mode, trim ? false : q);
    pb_flush(&ab);
    pm->arg = ab.head;
    pb_add(b, P_PARAM, q)->u.param = pm;
}

/**
 * @brief Parse `$( ... )` by running the real parser on its contents.
 *
 * Recursing into the parser (and not scanning for the closing
 * parenthesis) is what makes `$(case x in x) ;; esac)` work.
 * @return The command, or nullptr if the substitution is empty.
 */
static node *parse_cmdsub(void) {
    alignas(max_align_t) char saved[PARSER_STATE_SIZE];
    parser_save(saved);
    node *n = parse_clist();
    if (tok.t != T_RP || !tok_pushed)
        syntax_error("missing ')'");
    parser_restore(saved);
    return n;
}

/**
 * @brief Parse a backquoted command substitution.
 *
 * The text is collected up to the closing backquote with its backslash
 * escapes removed, then parsed as a string.
 */
static void parse_backquote(pbuild *b, bool q, bool dq) {
    strbuf sb;
    sb_init(&sb, pa);
    for (;;) {
        int c = pgetc();
        if (c == PEOF)
            syntax_error("unterminated backquote");
        if (c == '`')
            break;
        if (c == '\n')
            input->lineno++;
        if (c == '\\') {
            int c2 = pgetc();
            if (c2 == PEOF)
                syntax_error("unterminated backquote");
            if (c2 == '\n') { /* a line continuation, even inside '...' */
                input->lineno++;
                continue;
            }
            if (c2 != '$' && c2 != '`' && c2 != '\\' && !(dq && c2 == '"'))
                sb_putc(&sb, '\\');
            c = c2;
        }
        sb_putc(&sb, (char)c);
    }
    size_t len = sb.len;
    pb_add(b, P_CMDSUB, q)->u.cmd = parse_substring(sb_cstr(&sb), len);
}

/**
 * @brief Read one hexadecimal or octal digit run for a `$'...'` escape.
 *
 * @param base   8 or 16.
 * @param maxlen Most digits to consume.
 * @return The value read (0 when there were no digits).
 */
static int read_escape_digits(int base, int maxlen) {
    int v = 0;
    for (int i = 0; i < maxlen; i++) {
        int c = pgetc();
        int d;
        if (c >= '0' && c <= '7') {
            d = c - '0';
        } else if (base == 16 && (c == '8' || c == '9')) {
            d = c - '0';
        } else if (base == 16 && c >= 'a' && c <= 'f') {
            d = 10 + (c - 'a');
        } else if (base == 16 && c >= 'A' && c <= 'F') {
            d = 10 + (c - 'A');
        } else {
            unget(c);
            break;
        }
        v = v * base + d;
    }
    return v;
}

/**
 * @brief Read the body of `$'...'` (the opening quote has been consumed).
 *
 * The text is a quoted literal in which backslash escapes are decoded at
 * parse time:
 *
 * @verbatim
 *   \a \b \e \f \n \r \t \v   the usual control characters
 *   \\ \' \"                  the character itself
 *   \nnn                      a byte, in octal (1 to 3 digits)
 *   \xHH                      a byte, in hexadecimal
 *   \cX                       control-X (ASCII builds only)
 * @endverbatim
 *
 * Numeric escapes name raw bytes of the build's character set.  A NUL
 * produced by an escape ends the string's contribution, as in FreeBSD
 * sh.  A backslash before any other character is kept.
 *
 * @param b Word being built.
 */
static void read_ansi_quoted(pbuild *b) {
    size_t len0 = b->lit.len;
    wpart **tail0 = b->tail;
    bool dead = false; /* an escape produced NUL: drop the rest */
    for (;;) {
        int c = pgetc();
        if (c == PEOF)
            syntax_error("unterminated quoted string");
        if (c == '\'')
            break;
        if (c == '\n')
            input->lineno++;
        if (c == '\\') {
            c = pgetc();
            switch (c) {
            case PEOF:
                syntax_error("unterminated quoted string");
            case 'a':
                c = '\a';
                break;
            case 'b':
                c = '\b';
                break;
            case 'e':
                c = CH_ESC;
                break;
            case 'f':
                c = '\f';
                break;
            case 'n':
                c = '\n';
                break;
            case 'r':
                c = '\r';
                break;
            case 't':
                c = '\t';
                break;
            case 'v':
                c = '\v';
                break;
            case 'x':
                c = read_escape_digits(16, 2) & 0xff;
                break;
            case '0':
            case '1':
            case '2':
            case '3':
            case '4':
            case '5':
            case '6':
            case '7':
                unget(c);
                c = read_escape_digits(8, 3) & 0xff;
                break;
            case 'c':
                c = pgetc();
                /* POSIX: control-backslash is written \c\\. */
                if (c == '\\' && (c = pgetc()) != '\\')
                    syntax_error("bad \\c escape");
                if (c == PEOF)
                    syntax_error("unterminated quoted string");
                c = c == '?' ? CH_DEL : c & 0x1f;
                break;
            case '\n':
                input->lineno++;
                break;
            case '\\':
            case '\'':
            case '"':
                break;
            default: /* not an escape: the backslash stays */
                unget(c);
                c = '\\';
                break;
            }
            if (c == 0)
                dead = true;
        }
        if (!dead)
            pb_lit(b, c, true);
    }
    if (b->lit.len == len0 && b->tail == tail0)
        pb_empty_quoted(b);
}

/**
 * @brief Parse whatever follows a `$`: `$'...'`, `$(...)`, `$((...))`,
 * `${...}`, `$name`, or a lone dollar sign.
 */
static void parse_dollar(pbuild *b, bool q, bool dq) {
    int c = pgetc_bnl();
    if (c == '\'' && !dq) {
        PARSER_NOTE(NOTE_ANSI_QUOTE);
        read_ansi_quoted(b);
        return;
    }
    if (c == '(') {
        pb_flush(b);
        int c2 = pgetc_bnl();
        if (c2 == '(') {
            pbuild ab;
            pb_init(&ab);
            read_parts(&ab, M_ARITH, true);
            pb_flush(&ab);
            pb_add(b, P_ARITH, q)->u.arith = ab.head;
        } else {
            unget(c2);
            pb_add(b, P_CMDSUB, q)->u.cmd = parse_cmdsub();
        }
    } else if (c == '{') {
        pb_flush(b);
        parse_braced_param(b, q, dq);
    } else if (c != PEOF && (is_name_char(c) || is_special_param(c))) {
        pb_flush(b);
        pb_add(b, P_PARAM, q)->u.param = read_param_name(c, false);
    } else {
        unget(c);
        pb_lit(b, '$', q);
    }
}

/**
 * @brief Does `c` end an unquoted word?
 */
static bool is_meta(int c) {
    switch (c) {
    case ' ':
    case '\t':
    case '\n':
    case ';':
    case '&':
    case '|':
    case '<':
    case '>':
    case '(':
    case ')':
        return true;
    default:
        return false;
    }
}

/**
 * @brief Read a single-quoted string up to the closing quote.
 */
static void read_single_quoted(pbuild *b) {
    size_t len0 = b->lit.len;
    wpart **tail0 = b->tail;
    int c;
    for (;;) {
        input_src *in = input;
        const char *e = in->p + simd_find_any4(in->p, (size_t)(in->end - in->p),
                                               '\'', '\n', '\'', '\n');
        if (e > in->p) {
            pb_put(b, in->p, (size_t)(e - in->p), true);
            in->p = e;
        }
        if ((c = pgetc()) == '\'')
            break;
        if (c == PEOF)
            syntax_error("unterminated quoted string");
        if (c == '\n')
            input->lineno++;
        pb_lit(b, c, true);
    }
    if (b->lit.len == len0 && b->tail == tail0)
        pb_empty_quoted(b);
}

/**
 * @brief Copy a substitution a here-document delimiter contains.
 *
 * A delimiter is not expanded (POSIX 2.7.4), so the text of `$(...)`,
 * `${...}` and `...` is part of the delimiter word itself: quote removal
 * does not reach inside it and nothing in it is run.  The scan finds where
 * the construct ends the way the constructs nest; it does not parse them, so
 * a `)` that only a command grammar would know about (the pattern of a
 * `case` inside `$(...)`) ends it early, as it does in sh.
 *
 * @param b    Word being built.
 * @param open The character that opened it: `(`, `{` or a backquote.  It is
 *             already read; the one that closes it ends the scan, and both
 *             belong to the delimiter.
 * @param q    Whether the text counts as quoted, as in the word around it.
 */
/**
 * @brief Copy an old-style backquote substitution a delimiter contains.
 *
 * The boundary is `parse_backquote()`'s: the substitution ends at the first
 * backquote that a backslash does not escape, and nothing in it shields that
 * backquote -- not a single quote, not a `$(`.  Quotes are the inner shell's
 * business there, not this reader's.  The text, though, is kept as written:
 * only a `\<newline>` goes, because POSIX removes those before it splits the
 * input into tokens, and the delimiter would otherwise hold a newline and
 * could never match a line.
 *
 * @param b Word being built.
 * @param q Whether the text counts as quoted, as in the word around it.
 */
static void read_delim_backquote(pbuild *b, bool q) {
    if (stack_low())
        syntax_error("expansions nested too deeply");
    for (;;) {
        int c = pgetc();
        if (c == PEOF)
            syntax_error("unterminated backquote");
        if (c == '`') {
            pb_lit(b, c, q);
            return;
        }
        if (c == '\n')
            input->lineno++;
        if (c == '\\') {
            int c2 = pgetc();
            if (c2 == PEOF)
                syntax_error("unterminated backquote");
            if (c2 == '\n') { /* a line continuation, even inside '...' */
                input->lineno++;
                continue;
            }
            /* Kept as written, so `\$` and `` \` `` stay in the delimiter. */
            pb_lit(b, '\\', q);
            pb_lit(b, c2, q);
            continue;
        }
        pb_lit(b, c, q);
    }
}

/**
 * @brief Copy a `$(...)` or `${...}` substitution a delimiter contains.
 *
 * A delimiter is not expanded (POSIX 2.7.4), so the text is part of the
 * delimiter word itself: nothing in it is run and the characters are kept as
 * written, with two exceptions the shell's own tokenization makes.  A
 * `\<newline>` is removed, except inside single quotes where the backslash is
 * quoted, and quotes shield a closer, so `$(echo ")")` is one substitution.
 *
 * The scan does not parse the substitution, so a `)` that only a command
 * grammar would know about (the pattern of a `case` inside `$(...)`) ends it
 * early.  No reference shell agrees on that one: bash builds such a delimiter
 * from the parsed command, which reprints it across several lines and can
 * never match one, and dash and ksh reject the construct altogether.
 *
 * @param b    Word being built.
 * @param open The character that opened it: `(` or `{`.  It is already read,
 *             and the one that closes it ends the scan; both belong to the
 *             delimiter.
 * @param q    Whether the text counts as quoted, as in the word around it.
 */
static void read_delim_subst(pbuild *b, int open, bool q) {
    if (stack_low())
        syntax_error("expansions nested too deeply");
    pb_lit(b, open, q);
    const int close = open == '(' ? ')' : '}';
    const char *what = "unterminated substitution";
    int depth = 1;
    for (;;) {
        int c = pgetc();
        if (c == PEOF)
            syntax_error(what);
        if (c == '\n')
            input->lineno++;
        switch (c) {
        case '\\': {
            int c2 = pgetc();
            if (c2 == PEOF)
                syntax_error(what);
            if (c2 == '\n') { /* a line continuation: both characters go */
                input->lineno++;
                continue;
            }
            pb_lit(b, '\\', q);
            pb_lit(b, c2, q);
            continue;
        }
        case '\'':
        case '"': {
            /* Copied as written, so a closer inside quotes is not one. */
            pb_lit(b, c, q);
            for (;;) {
                int c2 = pgetc();
                if (c2 == PEOF)
                    syntax_error("unterminated quoted string");
                if (c2 == '\n')
                    input->lineno++;
                if (c2 == '\\' && c == '"') {
                    /* Double quotes: `\<newline>` is a continuation there
                     * too, and `\"` does not end the string. */
                    int c3 = pgetc();
                    if (c3 == PEOF)
                        syntax_error("unterminated quoted string");
                    if (c3 == '\n') {
                        input->lineno++;
                        continue;
                    }
                    pb_lit(b, '\\', q);
                    pb_lit(b, c3, q);
                    continue;
                }
                /* Single quotes: the backslash is an ordinary character, so
                 * the quote that follows it is read as itself and does end
                 * the string. */
                pb_lit(b, c2, q);
                if (c2 == c)
                    break;
            }
            continue;
        }
        case '$': {
            int c2 = pgetc_bnl();
            if (c2 == '(' || c2 == '{') {
                pb_lit(b, '$', q);
                read_delim_subst(b, c2, q);
                continue;
            }
            unget(c2);
            break;
        }
        case '`':
            pb_lit(b, c, q);
            read_delim_backquote(b, q);
            continue;
        default:
            break;
        }
        if (c == close && --depth == 0) {
            pb_lit(b, c, q);
            return;
        }
        if (c == open)
            depth++;
        pb_lit(b, c, q);
    }
}

/**
 * @brief Read a double-quoted string up to the closing quote.
 * @param b    Word being built.
 * @param mode M_DQ, or M_DELIM_DQ for a here-document delimiter.
 */
static void read_double_quoted(pbuild *b, lex_mode mode) {
    size_t len0 = b->lit.len;
    wpart **tail0 = b->tail;
    read_parts(b, mode, true);
    if (b->lit.len == len0 && b->tail == tail0)
        pb_empty_quoted(b);
}

/**
 * @brief Read text into word parts until the construct `mode` describes ends.
 *
 * This one function serves words, double-quoted strings, the word of
 * `${x-word}`, arithmetic, and here-document bodies. `mode` says which
 * characters are special and what terminates.
 *
 * @param b    Word being built.
 * @param mode The surrounding construct.
 * @param litq Whether literal text read here counts as quoted.
 * @param stop In the word of `${...}`, an unquoted character that also
 *             ends it (the `/` after a pattern, the `:` after an offset),
 *             or 0.
 * @return The character that ended the construct, or PEOF.
 */
static int read_parts_to(pbuild *b, lex_mode mode, bool litq, int stop) {
    /* Contexts that follow double-quote rules for backslash and quotes. */
    bool dq = mode != M_WORD && mode != M_DELIM && mode != M_BRACE;
    /* A here-document delimiter is a word with every expansion turned off
     * (POSIX 2.7.4), so `$` and a backquote are ordinary characters. */
    bool delim = mode == M_DELIM || mode == M_DELIM_DQ;
    /* A word that ends at a metacharacter: a command word or a delimiter. */
    bool word = mode == M_WORD || mode == M_DELIM;
    /* A trim pattern inside double quotes: quotes still quote. */
    bool pattern = mode == M_BRACE_DQ && !litq;
    int depth = 0;

    if (stack_low())
        syntax_error("expansions nested too deeply");

    for (;;) {
        if (pb_run(b, litq, stop))
            continue;
        int c = pgetc();
        if (c == stop && c != 0 && depth == 0)
            return c;
        switch (c) {
        case PEOF:
            if (mode == M_WORD || mode == M_HERE || mode == M_DELIM)
                return PEOF;
            syntax_error(mode == M_DQ || mode == M_DELIM_DQ
                             ? "unterminated quoted string"
                             : "unterminated substitution");
        case '\\': {
            int c2 = pgetc();
            if (c2 == '\n') {
                input->lineno++;
                continue;
            }
            if (c2 == PEOF) {
                pb_lit(b, '\\', litq);
            } else if (!dq || c2 == '$' || c2 == '`' || c2 == '\\' ||
                       (c2 == '"' && mode != M_HERE) ||
                       (c2 == '}' && mode == M_BRACE_DQ)) {
                pb_lit(b, c2, true);
            } else {
                pb_lit(b, '\\', litq);
                pb_lit(b, c2, litq);
            }
            continue;
        }
        case '\'':
            if (dq && !pattern)
                break;
            read_single_quoted(b);
            continue;
        case '"':
            if (mode == M_DQ || mode == M_DELIM_DQ)
                return c;
            if (mode == M_HERE || mode == M_ARITH)
                break;
            read_double_quoted(b, mode == M_DELIM ? M_DELIM_DQ : M_DQ);
            continue;
        case '$':
            if (delim) {
                /* Nothing after a `$` is expanded, but the word still has
                 * the syntax of a word: `$'...'` quotes, and `$(`, `${` and
                 * a backquote open a substitution whose text is kept. */
                int c2 = pgetc_bnl();
                if (c2 == '\'' && mode == M_DELIM) {
                    PARSER_NOTE(NOTE_ANSI_QUOTE);
                    read_ansi_quoted(b);
                } else if (c2 == '(' || c2 == '{') {
                    pb_lit(b, '$', litq);
                    read_delim_subst(b, c2, litq);
                } else {
                    unget(c2);
                    pb_lit(b, '$', litq);
                }
                continue;
            }
            parse_dollar(b, litq, dq);
            continue;
        case '`':
            if (delim) {
                /* The backquote is `c`, already read: it belongs to the
                 * delimiter before the reader looks for its other one. */
                pb_lit(b, c, litq);
                read_delim_backquote(b, litq);
                continue;
            }
            pb_flush(b);
            parse_backquote(b, litq, dq);
            continue;
        case '}':
            if (mode == M_BRACE || mode == M_BRACE_DQ)
                return c;
            break;
        case '(':
            if (mode == M_ARITH || stop == ':') {
                depth++;
            } else if (word && (depth > 0 ||
                                (!b->litq && b->lit.len > 0 &&
                                 is_extglob_op(b->lit.s[b->lit.len - 1])))) {
                depth++;
                pb_lit(b, c, litq);
                continue;
            }
            break;
        case ')':
            if (mode == M_ARITH) {
                if (depth == 0) {
                    if (pgetc_bnl() != ')')
                        syntax_error("missing '))'");
                    return c;
                }
                depth--;
            } else if (stop == ':' && depth > 0) {
                depth--;
            } else if (word && depth > 0) {
                depth--;
                pb_lit(b, c, litq);
                continue;
            }
            break;
        case '|':
            if (word && depth > 0) {
                pb_lit(b, c, litq);
                continue;
            }
            break;
        case '\n':
            if (!word)
                input->lineno++;
            break;
        default:
            break;
        }
        if (word && is_meta(c)) {
            unget(c);
            return c;
        }
        pb_lit(b, c, litq);
    }
}

/* ---- tokens ---------------------------------------------------------- */

/**
 * @brief Is this word a reserved word?
 */
static keyword keyword_lookup(const char *s) {
    static const struct {
        const char *name;
        keyword kw;
    } table[] = {
#define KW_ROW(kw, text) {text, kw},
        KEYWORDS(KW_ROW)
#undef KW_ROW
    };
    for (size_t i = 0; i < ARRAY_LEN(table); i++) {
        if (s[0] == table[i].name[0] && streq(s, table[i].name))
            return table[i].kw;
    }
    return KW_NONE;
}

/**
 * @brief Is `s` a reserved word of the shell language?
 */
UNITY_STATIC bool parser_is_keyword(const char *s) {
    return keyword_lookup(s) != KW_NONE;
}

/**
 * @brief Read a redirection operator. `c` is its first character.
 */
static void read_redir_op(int c, int fd) {
    tok.t = T_REDIR;
    tok.strip = false;
    int c2 = pgetc_bnl();
    if (c == '<') {
        tok.fd = fd < 0 ? 0 : fd;
        if (c2 == '<') {
            tok.op = R_HERE;
            int c3 = pgetc_bnl();
            if (c3 == '-')
                tok.strip = true;
            else if (c3 == '<')
                tok.op = R_HERESTR;
            else
                unget(c3);
            delim_next = tok.op == R_HERE;
        } else if (c2 == '&') {
            tok.op = R_DUPIN;
        } else if (c2 == '>') {
            tok.op = R_RDWR;
        } else {
            tok.op = R_IN;
            unget(c2);
        }
    } else {
        tok.fd = fd < 0 ? 1 : fd;
        if (c2 == '>') {
            tok.op = R_APPEND;
        } else if (c2 == '&') {
            tok.op = R_DUPOUT;
        } else if (c2 == '|') {
            tok.op = R_CLOBBER;
        } else {
            tok.op = R_OUT;
            unget(c2);
        }
    }
}

/**
 * @brief Read a word token starting with `c`.
 *
 * Works out the facts the evaluator's fast paths rely on: whether the
 * word is a single literal (`plain`), whether it looks like an
 * assignment, and whether it is a reserved word.
 *
 * @param escaped The first character of the word, already unescaped, or
 *                PEOF when the word starts at the read position.
 * @param delim   The word is a here-document delimiter, which is never
 *                expanded and is never anything but a word.
 */
static void read_word(int escaped, bool delim) {
    pbuild b;
    pb_init(&b);
    if (escaped != PEOF)
        pb_lit(&b, escaped, true);
    read_parts(&b, delim ? M_DELIM : M_WORD, false);
    pb_flush(&b);

    wpart *p = b.head;
    bool single_lit = p && !p->next && p->kind == P_LIT;

    /* A lone digit directly before < or > is a file descriptor number. */
    if (!in_cond && !delim && single_lit && !p->quoted && p->u.lit.len == 1 &&
        isdigit((unsigned char)p->u.lit.s[0])) {
        int c = pgetc_bnl();
        if (c == '<' || c == '>') {
            read_redir_op(c, p->u.lit.s[0] - '0');
            return;
        }
        unget(c);
    }

    word *w = pnew(sizeof *w);
    w->parts = p;
    tok.t = T_WORD;
    tok.word = w;
    tok.kw = KW_NONE;
    tok.bare = single_lit && !p->quoted;
    if (single_lit) {
        const char *s = p->u.lit.s;
        if (p->quoted) {
            w->plain = s;
        } else {
            tok.kw = keyword_lookup(s);
            /* "[" alone is not a pattern: keep the test command cheap. */
            const char *open = simd_strchr(s, '[');
            if (s[0] != '~' && !simd_strpbrk(s, "*?") &&
                !(open && simd_strchr(open, ']')))
                w->plain = s;
        }
    }
    if (p && p->kind == P_LIT && !p->quoted) {
        size_t n = name_len(p->u.lit.s);
        if (n && p->u.lit.s[n] == '=')
            w->assign_len = n;
    }
}

static void read_heredocs(void);

/**
 * @brief Read the next token from the input into #tok.
 */
static void lex_token(void) {
    int c;
    /* A `<<` read by the previous lex_token() makes this token a
     * here-document delimiter; read_redir_op() sets it for the next one. */
    bool delim = delim_next;
    delim_next = false;
    tok.bare = false;
    for (;;) {
        input_src *in = input;
        while (in->p < in->end && (*in->p == ' ' || *in->p == '\t'))
            in->p++;
        c = pgetc();
        if (c == ' ' || c == '\t')
            continue;
        if (c == '\\') {
            int c2 = pgetc();
            if (c2 == '\n') {
                input->lineno++;
                continue;
            }
            if (c2 == PEOF) {
                unget(c2);
                c2 = '\\';
            }
            read_word(c2, delim);
            return;
        }
        break;
    }
    if (c == '#') {
        do { /* to the newline, a buffer at a time */
            input_src *in = input;
            if (in->p < in->end) {
                const char *nl =
                    simd_memchr(in->p, '\n', (size_t)(in->end - in->p));
                in->p = nl ? nl : in->end;
            }
        } while ((c = pgetc()) != '\n' && c != PEOF);
    }
    tok.word = nullptr;
    tok.kw = KW_NONE;
    switch (c) {
    case PEOF:
        /* A here-document with no body before the end of input has an empty
         * body, not the delimiter as its body.  Read it so the delimiter
         * word never stands in for one. */
        if (here_head)
            read_heredocs();
        tok.t = T_EOF;
        return;
    case '\n':
        input->lineno++;
        tok.t = T_NL;
        if (here_head)
            read_heredocs();
        return;
    case ';':
        if ((c = pgetc_bnl()) == ';') {
            tok.t = T_DSEMI;
        } else if (c == '&') {
            tok.t = T_SEMIAMP;
        } else {
            unget(c);
            tok.t = T_SEMI;
        }
        return;
    case '&':
        if ((c = pgetc_bnl()) == '&') {
            tok.t = T_AND;
        } else {
            unget(c);
            tok.t = T_AMP;
        }
        return;
    case '|':
        if ((c = pgetc_bnl()) == '|') {
            tok.t = T_OR;
        } else {
            unget(c);
            tok.t = T_PIPE;
        }
        return;
    case '(':
        tok.t = T_LP;
        return;
    case ')':
        tok.t = T_RP;
        return;
    case '<':
    case '>':
        if (in_cond) { /* a comparison: an operator word */
            static const char lt[] = "<";
            static const char gt[] = ">";
            wpart *p = pnew(sizeof *p);
            p->kind = P_LIT;
            p->u.lit.s = c == '<' ? lt : gt;
            p->u.lit.len = 1;
            word *w = pnew(sizeof *w);
            w->parts = p;
            w->plain = p->u.lit.s;
            tok.t = T_WORD;
            tok.word = w;
            tok.bare = true;
            return;
        }
        read_redir_op(c, -1);
        return;
    default:
        unget(c);
        read_word(PEOF, delim);
        return;
    }
}

/**
 * @brief Advance to the next token, or re-deliver one that was pushed back.
 *
 * Also records whether the token directly follows the text of an alias
 * whose value ends in a blank, in which case POSIX says the token is
 * itself subject to alias substitution.
 */
static void next_token(void) {
    if (tok_pushed) {
        tok_pushed = false;
        return;
    }
    alias_ended_blank = false;
    if (alias_count)
        input_alias_new_token();
    lex_token();
    tok.alias_ok = alias_ended_blank;
}

/**
 * @brief Substitute an alias for the word token that was just peeked.
 *
 * The alias text is pushed as an input source, so the caller simply reads
 * the next token again.  An alias is not expanded inside its own text,
 * which is what stops `alias ls='ls -F'` from recursing.  The whole
 * function is skipped while no aliases are defined.
 *
 * @return true if the token was replaced and must be read again.
 */
static bool alias_expand(void) {
    if (!alias_count || !tok.bare)
        return false;
    alias *a = alias_find(tok.word->parts->u.lit.s);
    if (!a || input_alias_active(a))
        return false;
    tok_pushed = false;
    input_push_alias(a);
    return true;
}

/**
 * @brief Look at the next token without consuming it.
 */
static tok_kind peek(void) {
    next_token();
    tok_pushed = true;
    return tok.t;
}

/**
 * @brief Consume the token that was peeked.
 */
static void consume(void) {
    tok_pushed = false;
}

/**
 * @brief Is the next token the reserved word `k`?
 */
static bool peek_kw(keyword kw) {
    return peek() == T_WORD && tok.kw == kw;
}

/**
 * @brief Consume the next token if it is the reserved word `k`.
 */
static bool accept_kw(keyword kw) {
    if (!peek_kw(kw))
        return false;
    consume();
    return true;
}

/**
 * @brief Describe the current token for an error message.
 */
static const char *token_text(void) {
    switch (tok.t) {
    case T_EOF:
        return "end of file";
    case T_NL:
        return "newline";
    case T_SEMI:
        return ";";
    case T_AMP:
        return "&";
    case T_AND:
        return "&&";
    case T_OR:
        return "||";
    case T_PIPE:
        return "|";
    case T_LP:
        return "(";
    case T_RP:
        return ")";
    case T_DSEMI:
        return ";;";
    case T_SEMIAMP:
        return ";&";
    case T_REDIR:
        return "redirection";
    case T_WORD:
        return tok.word->plain ? tok.word->plain : "word";
    }
    return "?";
}

/**
 * @brief Report the current token as a syntax error.
 */
[[noreturn]] static void unexpected(void) {
    strbuf sb;
    sb_init(&sb, &scratch);
    sb_puts(&sb, "unexpected '");
    sb_puts(&sb, token_text());
    sb_puts(&sb, "'");
    syntax_error(sb_cstr(&sb));
}

/**
 * @brief Require the reserved word `k` next.
 */
static void expect_kw(keyword kw) {
    if (!accept_kw(kw))
        unexpected();
}

/**
 * @brief Skip newline tokens, reading pending here-document bodies as they
 * pass.
 */
static void skip_newlines(void) {
    while (peek() == T_NL)
        consume();
}

/* ---- here-documents -------------------------------------------------- */

/**
 * @brief Read the body of one here-document up to its delimiter line.
 */
static void read_heredoc_body(heredoc *h) {
    strbuf sb;
    sb_init(&sb, pa);
    size_t dlen = strlen(h->delim);
    for (;;) {
        size_t start = sb.len;
        int c = pgetc();
        while (h->strip && c == '\t')
            c = pgetc();
        while (c != '\n' && c != PEOF) {
            sb_putc(&sb, (char)c);
            /* The rest of the line, as far as the buffer holds it. */
            input_src *in = input;
            if (in->p < in->end) {
                const char *nl =
                    simd_memchr(in->p, '\n', (size_t)(in->end - in->p));
                const char *e = nl ? nl : in->end;
                sb_put(&sb, in->p, (size_t)(e - in->p));
                in->p = e;
            }
            c = pgetc();
        }
        if (c == '\n')
            input->lineno++;
        if (sb.len - start == dlen &&
            (!dlen || simd_memeq(sb.s + start, h->delim, dlen))) {
            sb.len = start;
            break;
        }
        if (c == PEOF)
            break; /* unterminated: take what there is */
        sb_putc(&sb, '\n');
    }
    size_t len = sb.len;
    const char *body = sb_cstr(&sb);

    pbuild b;
    pb_init(&b);
    if (h->quoted) {
        wpart *p = pb_add(&b, P_LIT, true);
        p->u.lit.s = body;
        p->u.lit.len = len;
    } else {
        input_push_string(body, len);
        read_parts(&b, M_HERE, true);
        pb_flush(&b);
        input_pop();
    }
    word *w = pnew(sizeof *w);
    w->parts = b.head;
    h->redir->target = w;
}

/**
 * @brief Read the bodies of all pending here-documents.
 */
static void read_heredocs(void) {
    heredoc *h = here_head;
    here_head = nullptr;
    here_tail = &here_head;
    for (; h; h = h->next)
        read_heredoc_body(h);
}

/**
 * @brief Queue a here-document whose body follows the current line.
 */
static void add_heredoc(redir *r, const word *delim, bool strip) {
    heredoc *h = pnew(sizeof *h);
    strbuf sb;
    sb_init(&sb, pa);
    for (const wpart *p = delim->parts; p; p = p->next) {
        if (p->kind != P_LIT)
            syntax_error("bad here-document delimiter");
        if (p->quoted)
            h->quoted = true;
        sb_put(&sb, p->u.lit.s, p->u.lit.len);
    }
    h->delim = sb_cstr(&sb);
    h->redir = r;
    h->strip = strip;
    LIST_APPEND(here_tail, h);
}

/* ---- grammar --------------------------------------------------------- */

/**
 * @brief Allocate a tree node of the given kind, stamped with the current line.
 */
static node *new_node(node_kind kind) {
    node *n = pnew(sizeof *n);
    n->kind = kind;
    n->lineno = input->lineno;
    return n;
}

/**
 * @brief Parse one redirection. The operator token is current.
 */
static redir *parse_redir(void) {
    redir *r = pnew(sizeof *r);
    r->fd = tok.fd;
    r->op = tok.op;
    bool strip = tok.strip;
    consume();
    next_token();
    if (tok.t != T_WORD)
        unexpected();
    r->target = tok.word;
    if (r->op == R_HERE)
        add_heredoc(r, tok.word, strip);
    return r;
}

/**
 * @brief Parse any redirections that follow a compound command.
 */
static void parse_redirs(node *n) {
    redir **tail = &n->redirs;
    while (*tail)
        tail = &(*tail)->next;
    for (;;) {
        /*
         * Only a keyword or an operator can follow, so an alias here is
         * expanded the way ash does: `{ ...; } alias` where the alias is
         * `| cat` makes a pipeline instead of a syntax error.
         */
        while (peek() == T_WORD && tok.kw == KW_NONE && alias_expand())
            ;
        if (tok.t != T_REDIR)
            break;
        LIST_APPEND(tail, parse_redir());
    }
}

/**
 * @brief Can the token just peeked begin a command?
 *
 * This is the command-name position, so it is also where alias
 * substitution happens.
 */
static bool command_start(void) {
    /* This is the command-name position: the one place aliases apply. */
    while (tok.t == T_WORD && tok.kw == KW_NONE && alias_expand())
        peek();
    switch (tok.t) {
    case T_LP:
    case T_REDIR:
        return true;
    case T_WORD:
        switch (tok.kw) {
        case KW_THEN:
        case KW_ELSE:
        case KW_ELIF:
        case KW_FI:
        case KW_DO:
        case KW_DONE:
        case KW_ESAC:
        case KW_RBRACE:
            return false;
        default:
            return true;
        }
    default:
        return false;
    }
}

/**
 * @brief Parse a simple command: assignments, words and redirections in any
 * order.  `name()` here turns it into a function definition.
 */
static node *parse_simple(void) {
    node *n = new_node(N_SIMPLE);
    word **atail = &n->u.simple.assigns;
    word **wtail = &n->u.simple.args;
    redir **rtail = &n->redirs;

    for (;;) {
        tok_kind t = peek();
        if (t == T_REDIR) {
            LIST_APPEND(rtail, parse_redir());
        } else if (t == T_WORD) {
            word *w = tok.word;
            assert(w != nullptr);
            /* After "x=1" or "<file" the command name is still to come,
             * and a word after a blank-ended alias is checked too
             * ("sudo ll"). */
            bool name_pos = !n->u.simple.args &&
                            (n->u.simple.assigns || n->redirs) &&
                            !w->assign_len;
            if ((name_pos || tok.alias_ok) && alias_expand())
                continue;
            consume();
            if (!n->u.simple.args && w->assign_len) {
                LIST_APPEND(atail, w);
                continue;
            }
            bool first = !n->u.simple.args;
            LIST_APPEND(wtail, w);
            if (first && !n->u.simple.assigns && !n->redirs && peek() == T_LP) {
                /* name() compound-command */
                if (!w->plain || !is_name(w->plain))
                    syntax_error("bad function name");
                consume();
                next_token();
                if (tok.t != T_RP)
                    unexpected();
                skip_newlines();
                node *f = new_node(N_FUNC);
                f->u.func.name = w->plain;
                f->u.func.arena = pa;
                if (!command_start())
                    unexpected();
                f->u.func.body = parse_command_node();
                return f;
            }
        } else {
            return n;
        }
    }
}

/**
 * @brief Parse `if ... then ... [elif ...] [else ...] fi`.
 */
static node *parse_if(void) {
    node *n = new_node(N_IF);
    n->u.if_.cond = parse_clist();
    expect_kw(KW_THEN);
    n->u.if_.then_part = parse_clist();
    if (accept_kw(KW_ELIF)) {
        n->u.if_.else_part = parse_if(); /* consumes the shared "fi" */
        return n;
    }
    if (accept_kw(KW_ELSE))
        n->u.if_.else_part = parse_clist();
    expect_kw(KW_FI);
    return n;
}

/**
 * @brief Parse a `while` or `until` loop.
 */
static node *parse_loop(node_kind kind) {
    node *n = new_node(kind);
    n->u.loop.cond = parse_clist();
    expect_kw(KW_DO);
    n->u.loop.body = parse_clist();
    expect_kw(KW_DONE);
    return n;
}

/**
 * @brief Parse `for name [in words]` or `select name [in words]`.
 *
 * The two differ only in what the loop body sees and what it does with
 * the input, so the tree is the same and `menu` records which was read.
 *
 * @param menu True for `select`.
 * @return The node, an N_FOR in both cases.
 */
static node *parse_for(bool menu) {
    node *n = new_node(N_FOR);
    n->u.for_.menu = menu;
    next_token();
    if (tok.t != T_WORD || !tok.word->plain || !is_name(tok.word->plain))
        syntax_error("bad for loop variable");
    n->u.for_.var = tok.word->plain;
    bool had_semi = false;
    if (peek() == T_SEMI) {
        had_semi = true;
        consume();
    }
    skip_newlines();
    if (!had_semi && accept_kw(KW_IN)) {
        n->u.for_.has_in = true;
        word **tail = &n->u.for_.words;
        while (peek() == T_WORD) {
            LIST_APPEND(tail, tok.word);
            consume();
        }
        if (tok.t != T_SEMI && tok.t != T_NL)
            unexpected();
        consume();
        skip_newlines();
    }
    expect_kw(KW_DO);
    n->u.for_.body = parse_clist();
    expect_kw(KW_DONE);
    return n;
}

/**
 * @brief Parse `case word in pattern) list ;; ... esac`.
 */
static node *parse_case(void) {
    node *n = new_node(N_CASE);
    next_token();
    if (tok.t != T_WORD)
        unexpected();
    n->u.case_.subject = tok.word;
    skip_newlines();
    expect_kw(KW_IN);
    caseitem **itail = &n->u.case_.items;
    for (;;) {
        skip_newlines();
        if (accept_kw(KW_ESAC))
            break;
        if (peek() == T_LP)
            consume();
        caseitem *item = pnew(sizeof *item);
        word **ptail = &item->patterns;
        for (;;) {
            next_token();
            if (tok.t != T_WORD)
                unexpected();
            LIST_APPEND(ptail, tok.word);
            if (peek() != T_PIPE)
                break;
            consume();
        }
        if (tok.t != T_RP)
            unexpected();
        consume();
        item->body = parse_clist();
        LIST_APPEND(itail, item);
        if (peek() == T_DSEMI) {
            consume();
        } else if (peek() == T_SEMIAMP) {
            consume();
            item->fallthrough = true;
        } else if (!peek_kw(KW_ESAC)) {
            unexpected();
        }
    }
    return n;
}

/* ---- [[ expression ]] ------------------------------------------------ */

/**
 * @brief The text of the current token if it is one unquoted literal.
 *
 * Inside `[[ ]]` only an unquoted word can be an operator: `[[ "-f" ]]`
 * tests the string `-f`.
 *
 * @return The text, or nullptr.
 */
static const char *cond_bare(void) {
    return tok.t == T_WORD && tok.bare ? tok.word->parts->u.lit.s : nullptr;
}

/**
 * @brief Is the current token the closing `]]`?
 */
static bool cond_at_end(void) {
    return tok.t == T_WORD && tok.kw == KW_DRBRACKET;
}

/**
 * @brief Is `s` a unary operator of `[[ ]]`?
 *
 * The file and string tests of `test`, plus `-a file` (exists),
 * `-o option` (shell option is on) and `-v name` (variable is set).
 *
 * @return The operator's letter, or 0.
 */
static char cond_unary_op(const char *s) {
    if (!s || s[0] != '-' || !s[1] || s[2])
        return 0;
    return strchr("abcdefghknoprstuvwxzGLOS", s[1]) ? s[1] : 0;
}

/**
 * @brief Is `s` a binary operator of `[[ ]]`?
 * @param s  Candidate text, or nullptr.
 * @param op Receives the operator.
 */
static bool cond_binary_op(const char *s, cond_op *op) {
    static const struct {
        const char *name;
        cond_op op;
    } ops[] = {{"=", CO_MATCH},
#define COND_ROW(op, text) {text, op},
               COND_OPS(COND_ROW)
#undef COND_ROW
    };
    if (!s)
        return false;
    for (size_t i = 0; i < ARRAY_LEN(ops); i++) {
        if (streq(s, ops[i].name)) {
            *op = ops[i].op;
            return true;
        }
    }
    return false;
}

/**
 * @brief Allocate a `[[ ]]` expression node.
 */
static cond *cond_new(cond_kind kind) {
    cond *c = pnew(sizeof *c);
    c->kind = kind;
    return c;
}

/**
 * @brief Take the current token as an operand word.
 *
 * `]]`, `&&`, `||` and parentheses cannot be operands.
 */
static word *cond_operand(void) {
    peek();
    if (tok.t != T_WORD || cond_at_end())
        unexpected();
    word *w = tok.word;
    consume();
    return w;
}

static cond *parse_cond_or(void);

/**
 * @brief Parse a primary: `( expr )`, a unary test, a binary test, or a
 *        lone word.
 */
static cond *parse_cond_primary(void) {
    if (stack_low())
        syntax_error("expression nested too deeply");
    peek();
    if (tok.t == T_LP) {
        consume();
        cond *c = parse_cond_or();
        if (peek() != T_RP)
            unexpected();
        consume();
        return c;
    }
    if (tok.t != T_WORD || cond_at_end())
        unexpected();
    char uop = cond_unary_op(cond_bare());
    if (uop) {
        word *opw = tok.word;
        consume();
        peek();
        /* "-f" alone, or followed by an operator, is a string. */
        cond_op dummy;
        if (tok.t == T_WORD && !cond_at_end() &&
            !cond_binary_op(cond_bare(), &dummy)) {
            cond *c = cond_new(CN_UNARY);
            c->uop = uop;
            c->a = cond_operand();
            return c;
        }
        tok_pushed = true; /* the token after it is still current */
        if (tok.t == T_WORD && !cond_at_end()) {
            /* "-f == x": the operator word is the left operand. */
            cond_binary_op(cond_bare(), &dummy);
            consume();
            cond *c = cond_new(CN_BINARY);
            c->op = dummy;
            c->a = opw;
            c->b = cond_operand();
            return c;
        }
        cond *c = cond_new(CN_STRING);
        c->a = opw;
        return c;
    }
    word *a = tok.word;
    consume();
    peek();
    cond_op op;
    if (cond_binary_op(cond_bare(), &op)) {
        consume();
        cond *c = cond_new(CN_BINARY);
        c->op = op;
        c->a = a;
        c->b = cond_operand();
        return c;
    }
    cond *c = cond_new(CN_STRING);
    c->a = a;
    return c;
}

/**
 * @brief Parse `! expr`.
 */
static cond *parse_cond_not(void) {
    peek();
    if (tok.t == T_WORD && tok.kw == KW_BANG && tok.bare) {
        consume();
        cond *c = cond_new(CN_NOT);
        c->left = parse_cond_not();
        return c;
    }
    return parse_cond_primary();
}

/**
 * @brief Parse `expr && expr`.
 */
static cond *parse_cond_and(void) {
    cond *left = parse_cond_not();
    while (peek() == T_AND) {
        consume();
        skip_newlines();
        cond *c = cond_new(CN_AND);
        c->left = left;
        c->right = parse_cond_not();
        left = c;
    }
    return left;
}

/**
 * @brief Parse `expr || expr`.
 */
static cond *parse_cond_or(void) {
    cond *left = parse_cond_and();
    while (peek() == T_OR) {
        consume();
        skip_newlines();
        cond *c = cond_new(CN_OR);
        c->left = left;
        c->right = parse_cond_and();
        left = c;
    }
    return left;
}

/**
 * @brief Parse `[[ expression ]]` (the Korn shell conditional command);
 *        the `[[` has been peeked.
 *
 * Inside the brackets the usual command syntax is suspended: `&&`, `||`,
 * `!` and parentheses build the expression, `<` and `>` compare strings,
 * and words are neither split nor globbed.  Precedence, highest first:
 * `!`, `&&`, `||`.
 *
 * Patterns and regular expressions are read as ordinary words, so a
 * regular expression that contains `(`, `)` or `|` must be quoted or
 * come from a variable: `re='^(a|b)$'; [[ $x =~ $re ]]`.
 *
 * @return An N_COND node.
 */
static node *parse_cond_command(void) {
    consume();
    node *n = new_node(N_COND);
    bool saved = in_cond;
    in_cond = true;
    skip_newlines();
    peek();
    if (cond_at_end())
        syntax_error("empty [[ ]]");
    n->u.cond = parse_cond_or();
    skip_newlines();
    peek();
    in_cond = saved;
    if (!cond_at_end())
        unexpected();
    consume();
    return n;
}

/**
 * @brief Parse `function name { ...; }` (the Korn shell spelling).
 *
 * `function name() compound-command` is accepted as well.  The result is
 * the same N_FUNC node that `name() compound-command` produces.
 *
 * @return The function-definition node.
 */
static node *parse_function_kw(void) {
    next_token();
    if (tok.t != T_WORD || !tok.word->plain || !is_name(tok.word->plain))
        syntax_error("bad function name");
    node *f = new_node(N_FUNC);
    f->u.func.name = tok.word->plain;
    f->u.func.arena = pa;
    f->u.func.ksh = true;
    if (peek() == T_LP) {
        consume();
        next_token();
        if (tok.t != T_RP)
            unexpected();
    }
    skip_newlines();
    if (!command_start())
        unexpected();
    f->u.func.body = parse_command_node();
    return f;
}

/**
 * @brief Give back text read while testing for `(( ))`, as a subshell.
 * @param sb   What was read after the "((".
 * @param last The character read after that, or PEOF.
 * @return nullptr, for the caller to return.
 */
static node *arith_fallback(strbuf *sb, int last) {
    strbuf back;
    sb_init(&back, pa);
    sb_putc(&back, '(');
    sb_put(&back, sb->s, sb->len);
    if (last != PEOF)
        sb_putc(&back, (char)last);
    size_t len = back.len;
    input_push_back(sb_cstr(&back), len);
    return nullptr;
}

/**
 * @brief Try to parse an arithmetic command, `(( expression ))`.
 *
 * Called when "((" has just been read at the start of a command.  That
 * spelling is ambiguous: `((a) | b)` and `((echo x))` are legal nested
 * subshells in POSIX `sh`.  The text is read up to the parenthesis that
 * balances the first "(", and is taken as arithmetic only if
 *
 * - that parenthesis is immediately followed by ")", and
 * - the text could be an expression: it has no `;`, and no two words
 *   separated only by blanks (`echo x`), which no expression contains.
 *
 * Otherwise everything read is pushed back as input, with the second "("
 * restored, and the caller parses a subshell.  POSIX advises writing
 * `( (` for nested subshells, which is never taken as arithmetic.
 *
 * The scan gives up early (as "not arithmetic") on a long run of opening
 * parentheses or a very long body, so that deeply nested subshells do not
 * get rescanned at every level.
 *
 * @return An N_ARITH node, or nullptr if this is not arithmetic.
 */
static node *parse_arith_command(void) {
    const size_t max_body = 4096;
    const int max_open_run = 8;
    strbuf sb;
    sb_init(&sb, pa);
    int depth = 2;
    int lines = 0;
    int open_run = 0;        /* "(" seen with nothing else before them */
    bool only_open = true;   /* nothing but "(" so far */
    bool after_word = false; /* the last non-blank ended a word */
    bool gap = false;        /* blanks since then */
    char quote = 0;
    for (;;) {
        int c = pgetc();
        if (c == PEOF)
            syntax_error("missing '))'");
        if (quote) {
            sb_putc(&sb, (char)c);
            if (c == '\n')
                lines++;
            if (c == quote)
                quote = 0;
            continue;
        }
        bool word_char = is_name_char(c) || c == '$' || c == '"' || c == '\'';
        if (c == ';' || (word_char && after_word && gap) || sb.len > max_body ||
            (only_open && open_run > max_open_run))
            return arith_fallback(&sb, c);
        sb_putc(&sb, (char)c);
        if (c == '(' && only_open)
            open_run++;
        else
            only_open = false;
        if (c == ' ' || c == '\t' || c == '\n') {
            gap = true;
        } else {
            after_word = is_name_char(c) || c == '}';
            gap = false;
        }
        if (c == '\n')
            lines++;
        if (c == '\\') {
            c = pgetc();
            if (c != PEOF)
                sb_putc(&sb, (char)c);
        } else if (c == '\'' || c == '"') {
            quote = (char)c;
            after_word = true;
        } else if (c == '(') {
            depth++;
        } else if (c == ')' && --depth == 1) {
            c = pgetc();
            if (c == ')')
                break;
            return arith_fallback(&sb, c);
        }
    }
    /* sb holds "expression)": hand read_parts the usual "))" ending. */
    sb_putc(&sb, ')');
    size_t len = sb.len;
    node *n = new_node(N_ARITH);
    pbuild ab;
    pb_init(&ab);
    input_push_string(sb_cstr(&sb), len);
    read_parts(&ab, M_ARITH, true);
    pb_flush(&ab);
    input_pop();
    input->lineno += lines;
    wpart *p = pnew(sizeof *p);
    p->kind = P_ARITH;
    p->quoted = true;
    p->u.arith = ab.head;
    n->u.arith = p;
    return n;
}

/**
 * @brief Parse one command: simple, compound, or a function definition.
 */
static node *parse_command_node(void) {
    node *n;
    if (stack_low())
        syntax_error("commands nested too deeply");
    peek();
    if (tok.t == T_LP) {
        consume();
        int c = pgetc();
        if (c == '(' && (n = parse_arith_command()) != nullptr) {
            parse_redirs(n);
            return n;
        }
        if (c != '(')
            unget(c);
        n = new_node(N_SUBSHELL);
        n->u.body = parse_clist();
        if (!n->u.body || peek() != T_RP) /* `()` is not a command */
            unexpected();
        consume();
    } else if (tok.t == T_WORD && tok.kw != KW_NONE && tok.kw != KW_IN) {
        keyword kw = tok.kw;
        consume();
        switch (kw) {
        case KW_IF:
            n = parse_if();
            break;
        case KW_WHILE:
            n = parse_loop(N_WHILE);
            break;
        case KW_UNTIL:
            n = parse_loop(N_UNTIL);
            break;
        case KW_FOR:
            n = parse_for(false);
            break;
        case KW_SELECT:
            n = parse_for(true);
            break;
        case KW_CASE:
            n = parse_case();
            break;
        case KW_FUNCTION:
            return parse_function_kw();
        case KW_DLBRACKET:
            n = parse_cond_command();
            break;
        case KW_LBRACE:
            n = new_node(N_GROUP);
            /* An empty `{ }` is allowed: scripts rely on it (FreeBSD's
             * parser/empty-braces1), though `()` is an error. */
            n->u.body = parse_clist();
            expect_kw(KW_RBRACE);
            break;
        default:
            tok_pushed = true;
            unexpected();
        }
    } else {
        return parse_simple();
    }
    parse_redirs(n);
    return n;
}

/**
 * @brief Accept a `!` that starts a pipeline, including the `!` of
 * `!(false)`.
 *
 * POSIX: `(` ends a word, so `!(false)` is `! (false)`.  The lexer reads it
 * as a ksh extended glob, which is what it is as an argument (`ls !(*.o)`),
 * but a pattern cannot start a command, so here it is split again: the
 * text after the `!` is read once more as input.
 */
static bool accept_bang(void) {
    if (peek() == T_WORD && tok.kw == KW_NONE && tok.bare) {
        const char *s = tok.word->parts->u.lit.s;
        if (s[0] == '!' && s[1] == '(') {
            input_push_back(s + 1, strlen(s + 1));
            tok.kw = KW_BANG;
        }
    }
    return accept_kw(KW_BANG);
}

/**
 * @brief Parse `[!] command [| command]...`.
 */
static node *parse_pipeline(void) {
    bool negate = false;
    while (accept_bang())
        negate = !negate;
    if (accept_kw(KW_TIME)) {
        /*
         * `time [-p] pipeline`: a keyword, as in ksh, so that it times
         * builtins, functions and whole pipelines without a process.
         */
        node *t = new_node(N_TIME);
        if (peek() == T_WORD && tok.kw == KW_NONE && tok.bare &&
            tok.word->plain && streq(tok.word->plain, "-p")) {
            consume();
            t->u.time.posix = true;
            peek();
        }
        if (command_start() || peek_kw(KW_BANG))
            t->u.time.body = parse_pipeline();
        if (negate) {
            node *not = new_node(N_NOT);
            not->u.body = t;
            t = not;
        }
        return t;
    }
    if (!command_start())
        unexpected();
    node *n = parse_command_node();
    if (peek() == T_PIPE) {
        typedef struct pipe_item {
            struct pipe_item *next;
            node *n;
        } pipe_item;
        pipe_item *head = pnew(sizeof *head), **tail = &head->next;
        head->n = n;
        int count = 1;
        while (peek() == T_PIPE) {
            consume();
            skip_newlines();
            if (!command_start())
                unexpected();
            pipe_item *it = pnew(sizeof *it);
            it->n = parse_command_node();
            LIST_APPEND(tail, it);
            count++;
        }
        n = new_node(N_PIPE);
        n->u.pipe.n = count;
        n->u.pipe.cmds = pnew((size_t)count * sizeof(node *));
        int i = 0;
        for (pipe_item *it = head; it; it = it->next)
            n->u.pipe.cmds[i++] = it->n;
    }
    if (negate) {
        node *not = new_node(N_NOT);
        not->u.body = n;
        n = not;
    }
    return n;
}

/**
 * @brief Parse pipelines joined by `&&` and `||`.
 */
static node *parse_and_or(void) {
    node *n = parse_pipeline();
    for (;;) {
        tok_kind t = peek();
        if (t != T_AND && t != T_OR)
            return n;
        consume();
        skip_newlines();
        node *b = new_node(t == T_AND ? N_AND : N_OR);
        b->u.bin.left = n;
        b->u.bin.right = parse_pipeline();
        n = b;
    }
}

/**
 * @brief Append a command to a sequence.
 *
 * The list is built right-leaning so that the evaluator can walk a long
 * script in a loop rather than recursing.
 */
static void seq_append(node ***slot, node *n) {
    if (!**slot) {
        **slot = n;
        return;
    }
    node *s = new_node(N_SEQ);
    s->u.bin.left = **slot;
    s->u.bin.right = n;
    **slot = s;
    *slot = &s->u.bin.right;
}

/**
 * @brief Parse one and-or list and its terminator (`;`, `&` or newline).
 */
static node *parse_list_item(tok_kind *term) {
    node *n = parse_and_or();
    tok_kind t = peek();
    if (t == T_AMP) {
        node *bg = new_node(N_BG);
        bg->u.body = n;
        n = bg;
        consume();
    } else if (t == T_SEMI) {
        consume();
    }
    *term = t;
    return n;
}

/**
 * @brief Parse a compound list: the body of a loop, group, `if` branch and so
 * on.
 */
static node *parse_clist(void) {
    node *head = nullptr;
    node **slot = &head;
    skip_newlines();
    while (command_start() || peek_kw(KW_BANG)) {
        tok_kind term;
        seq_append(&slot, parse_list_item(&term));
        if (term != T_AMP && term != T_SEMI && term != T_NL)
            break;
        skip_newlines();
    }
    return head;
}

/**
 * @brief Parse one complete command line.
 *
 * @param a   Arena for the tree.
 * @param eof Set when the input has ended.
 * @return The command, or nullptr for an empty line.
 */
node *parse_command(arena *a, bool *eof) {
    pa = a;
    node *head = nullptr;
    node **slot = &head;
    for (;;) {
        tok_kind t = peek();
        if (t == T_WORD) { /* an alias may expand to nothing at all */
            command_start();
            t = tok.t;
        }
        if (t == T_EOF) {
            consume();
            *eof = true;
            break;
        }
        if (t == T_NL) {
            consume();
            break;
        }
        if (!command_start())
            unexpected();
        tok_kind term;
        seq_append(&slot, parse_list_item(&term));
        if (term != T_AMP && term != T_SEMI && term != T_NL && term != T_EOF)
            unexpected();
    }
    return head;
}

/**
 * @brief Parse a string as a complete script (backquotes, `eval` of a
 * constant).
 */
static node *parse_substring(const char *s, size_t len) {
    alignas(max_align_t) char saved[PARSER_STATE_SIZE];
    parser_save(saved);
    input_push_string(s, len);
    node *n = parse_clist();
    if (peek() != T_EOF)
        unexpected();
    input_pop();
    parser_restore(saved);
    return n;
}

/**
 * @brief Parse a string the way a here-document body is parsed.
 *
 * Parameter expansions, command substitutions and arithmetic are
 * recognised. Quotes are ordinary characters.  This is how PS1, PS2 and
 * PS4 are prepared for expansion.  The parser's own state is saved and
 * restored, so this is safe to call while a command is being parsed (the
 * PS2 prompt is printed from inside the lexer).
 *
 * @param a   Arena for the parts.
 * @param s   Text to parse.
 * @param len Length of `s`.
 * @return The parts, ready for expand_string().
 */
UNITY_STATIC wpart *parse_text_parts(arena *a, const char *s, size_t len) {
    arena *saved_pa = pa;
    pbuild b;
    pa = a;
    pb_init(&b);
    input_push_string(s, len);
    read_parts(&b, M_HERE, true);
    pb_flush(&b);
    input_pop();
    pa = saved_pa;
    return b.head;
}

/**
 * @brief Snapshot of the parser's static state.
 *
 * Taken around anything that might run the parser re-entrantly while a
 * command is half parsed (expanding a prompt that contains `$(...)`).
 */
typedef struct parser_state {
    arena *pa;
    token tok;
    bool tok_pushed;
    heredoc *here_head;
    heredoc **here_tail;
    bool in_cond;
    bool alias_ended_blank;
    bool delim_next;
} parser_state;

static_assert(sizeof(parser_state) <= PARSER_STATE_SIZE,
              "PARSER_STATE_SIZE in parser.h is too small");

/**
 * @brief Save the parser's state and reset it.
 * @param state A buffer of PARSER_STATE_SIZE bytes, suitably aligned.
 */
UNITY_STATIC void parser_save(void *state) {
    parser_state *ps = state;
    *ps = (parser_state){
        pa,        tok,     tok_pushed,        here_head,
        here_tail, in_cond, alias_ended_blank, delim_next,
    };
    if (here_tail == &here_head)
        ps->here_tail = nullptr;
    parser_reset();
}

/**
 * @brief Put back the state saved by parser_save().
 */
UNITY_STATIC void parser_restore(const void *state) {
    const parser_state *ps = state;
    pa = ps->pa;
    tok = ps->tok;
    tok_pushed = ps->tok_pushed;
    here_head = ps->here_head;
    here_tail = ps->here_tail ? ps->here_tail : &here_head;
    in_cond = ps->in_cond;
    alias_ended_blank = ps->alias_ended_blank;
    delim_next = ps->delim_next;
}
