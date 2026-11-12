/*
 * parser.c: lexer and recursive-descent parser.
 *
 * Words are parsed into typed parts as they are read (see ast.h), so the
 * evaluator never looks for quote characters again.
 */
#include "parser.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* ---- tokens ---------------------------------------------------------- */

enum tok : unsigned char {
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
    T_WORD,
    T_REDIR
};

enum keyword : unsigned char {
    KW_NONE,
    KW_IF,
    KW_THEN,
    KW_ELSE,
    KW_ELIF,
    KW_FI,
    KW_DO,
    KW_DONE,
    KW_CASE,
    KW_ESAC,
    KW_WHILE,
    KW_UNTIL,
    KW_FOR,
    KW_IN,
    KW_LBRACE,
    KW_RBRACE,
    KW_BANG
};

struct token {
    enum tok t;
    enum keyword kw;   /* T_WORD: reserved word this could be */
    enum redir_op op;  /* T_REDIR */
    bool strip;        /* T_REDIR: <<- */
    int fd;            /* T_REDIR */
    struct word *word; /* T_WORD */
};

struct heredoc {
    struct heredoc *next;
    struct redir *redir;
    const char *delim;
    bool quoted;
    bool strip;
};

static struct arena *pa; /* where the tree being built is allocated */
static struct token tok;
static bool tok_pushed;
static struct heredoc *here_head;
static struct heredoc **here_tail = &here_head;

static struct node *parse_clist(void);
static struct node *parse_command_node(void);
static struct node *parse_substring(const char *s, size_t len);

void parser_reset(void) {
    tok_pushed = false;
    here_head = nullptr;
    here_tail = &here_head;
}

[[noreturn]] static void syntax_error(const char *msg) {
    cur_lineno = input->lineno;
    parser_reset();
    sh_error("syntax error: %s", msg);
}

static void unget(int c) {
    if (c != PEOF)
        input->p--;
}

static void *pnew(size_t n) {
    return memset(arena_alloc(pa, n), 0, n);
}

/* ---- building words -------------------------------------------------- */

struct pbuild {
    struct wpart *head;
    struct wpart **tail;
    struct strbuf lit; /* literal text not yet turned into a part */
    bool litq;         /* ... and whether it is quoted */
    bool force;        /* emit the literal even if empty: '' or "" */
};

/* Contexts in which word text is read. */
enum mode : unsigned char {
    M_WORD,     /* a command word: ends at a metacharacter */
    M_DQ,       /* inside "...": ends at the closing quote */
    M_BRACE,    /* the word in ${x:-word}: ends at } */
    M_BRACE_DQ, /* the same, inside double quotes */
    M_ARITH,    /* $(( ... )): ends at )) */
    M_HERE      /* here-document body: ends at end of input */
};

static void read_parts(struct pbuild *b, enum mode mode, bool litq);

static void pb_init(struct pbuild *b) {
    b->head = nullptr;
    b->tail = &b->head;
    sb_init(&b->lit, pa);
    b->litq = false;
    b->force = false;
}

static struct wpart *pb_add(struct pbuild *b, enum part_kind kind, bool q) {
    struct wpart *p = pnew(sizeof *p);
    p->kind = kind;
    p->quoted = q;
    *b->tail = p;
    b->tail = &p->next;
    return p;
}

static void pb_flush(struct pbuild *b) {
    if (!b->lit.len && !b->force)
        return;
    size_t len = b->lit.len;
    const char *s = sb_cstr(&b->lit);
    struct wpart *p = pb_add(b, P_LIT, b->litq);
    p->u.lit.s = s;
    p->u.lit.len = len;
    sb_init(&b->lit, pa);
    b->force = false;
}

static void pb_lit(struct pbuild *b, int c, bool quoted) {
    if ((b->lit.len || b->force) && b->litq != quoted)
        pb_flush(b);
    b->litq = quoted;
    sb_putc(&b->lit, (char)c);
}

/* Record that '' or "" was seen, so the word yields an empty field. */
static void pb_empty_quoted(struct pbuild *b) {
    if (!b->lit.len) {
        b->litq = true;
        b->force = true;
    }
}

static bool is_special_param(int c) {
    return c == '@' || c == '*' || c == '#' || c == '?' || c == '-' ||
           c == '$' || c == '!';
}

static bool is_name_char(int c) {
    return c != PEOF && (isalnum(c) || c == '_');
}

static struct param *new_param(const char *name, size_t nlen) {
    struct param *pm = pnew(sizeof *pm);
    pm->name = name;
    pm->nlen = nlen;
    pm->op = PS_NORMAL;
    if (isdigit((unsigned char)name[0])) {
        pm->type = PT_POS;
        pm->pos = atoi(name);
    } else if (is_special_param((unsigned char)name[0])) {
        pm->type = PT_SPECIAL;
        pm->special = name[0];
    } else {
        pm->type = PT_VAR;
    }
    return pm;
}

/* Read a parameter name whose first character `c` has been consumed. */
static struct param *read_param_name(int c, bool braced) {
    struct strbuf sb;
    sb_init(&sb, pa);
    sb_putc(&sb, (char)c);
    if (isalpha(c) || c == '_') {
        while (is_name_char(c = pgetc()))
            sb_putc(&sb, (char)c);
        unget(c);
    } else if (braced && isdigit(c)) {
        while ((c = pgetc()) != PEOF && isdigit(c))
            sb_putc(&sb, (char)c);
        unget(c);
    }
    size_t len = sb.len;
    return new_param(sb_cstr(&sb), len);
}

static void parse_braced_param(struct pbuild *b, bool q, bool dq) {
    bool length = false;
    int c = pgetc();
    if (c == '#') {
        int c2 = pgetc();
        if (c2 == '}') { /* ${#} */
            pb_add(b, P_PARAM, q)->u.param = new_param("#", 1);
            return;
        }
        if (is_name_char(c2) || (is_special_param(c2) && c2 != '-')) {
            length = true;
            c = c2;
        } else {
            unget(c2);
        }
    }
    if (c == PEOF || !(is_name_char(c) || is_special_param(c)))
        syntax_error("bad substitution");
    struct param *pm = read_param_name(c, true);
    c = pgetc();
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
    if (c == ':') {
        pm->colon = true;
        c = pgetc();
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
        int c2 = pgetc();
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
    struct pbuild ab;
    pb_init(&ab);
    read_parts(&ab, dq ? M_BRACE_DQ : M_BRACE, trim ? false : q);
    pb_flush(&ab);
    pm->arg = ab.head;
    pb_add(b, P_PARAM, q)->u.param = pm;
}

/* Parse "$(" ... ")" in place, from the same input as the word. */
static struct node *parse_cmdsub(void) {
    struct token saved = tok;
    bool saved_pushed = tok_pushed;
    tok_pushed = false;
    struct node *n = parse_clist();
    if (tok.t != T_RP || !tok_pushed)
        syntax_error("missing ')'");
    tok = saved;
    tok_pushed = saved_pushed;
    return n;
}

static void parse_backquote(struct pbuild *b, bool q, bool dq) {
    struct strbuf sb;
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
            if (c2 != '$' && c2 != '`' && c2 != '\\' && !(dq && c2 == '"'))
                sb_putc(&sb, '\\');
            c = c2;
        }
        sb_putc(&sb, (char)c);
    }
    size_t len = sb.len;
    pb_add(b, P_CMDSUB, q)->u.cmd = parse_substring(sb_cstr(&sb), len);
}

static void parse_dollar(struct pbuild *b, bool q, bool dq) {
    int c = pgetc();
    if (c == '(') {
        pb_flush(b);
        int c2 = pgetc();
        if (c2 == '(') {
            struct pbuild ab;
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

static void read_single_quoted(struct pbuild *b) {
    size_t len0 = b->lit.len;
    struct wpart **tail0 = b->tail;
    int c;
    while ((c = pgetc()) != '\'') {
        if (c == PEOF)
            syntax_error("unterminated quoted string");
        if (c == '\n')
            input->lineno++;
        pb_lit(b, c, true);
    }
    if (b->lit.len == len0 && b->tail == tail0)
        pb_empty_quoted(b);
}

static void read_double_quoted(struct pbuild *b) {
    size_t len0 = b->lit.len;
    struct wpart **tail0 = b->tail;
    read_parts(b, M_DQ, true);
    if (b->lit.len == len0 && b->tail == tail0)
        pb_empty_quoted(b);
}

/*
 * Read word text in the given context, appending parts to `b`.  `litq`
 * says whether ordinary characters and expansions count as quoted.
 */
static void read_parts(struct pbuild *b, enum mode mode, bool litq) {
    /* Contexts that follow double-quote rules for backslash and quotes. */
    bool dq = mode != M_WORD && mode != M_BRACE;
    /* A trim pattern inside double quotes: quotes still quote. */
    bool pattern = mode == M_BRACE_DQ && !litq;
    int depth = 0;

    if (stack_low())
        syntax_error("expansions nested too deeply");

    for (;;) {
        int c = pgetc();
        switch (c) {
        case PEOF:
            if (mode == M_WORD || mode == M_HERE)
                return;
            syntax_error(mode == M_DQ ? "unterminated quoted string"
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
            if (mode == M_DQ)
                return;
            if (mode == M_HERE || mode == M_ARITH)
                break;
            if (mode == M_BRACE_DQ && !pattern)
                continue; /* "${x:-"y"}": the inner quotes are redundant */
            read_double_quoted(b);
            continue;
        case '$':
            parse_dollar(b, litq, dq);
            continue;
        case '`':
            pb_flush(b);
            parse_backquote(b, litq, dq);
            continue;
        case '}':
            if (mode == M_BRACE || mode == M_BRACE_DQ)
                return;
            break;
        case '(':
            if (mode == M_ARITH)
                depth++;
            break;
        case ')':
            if (mode == M_ARITH) {
                if (depth == 0) {
                    if (pgetc() != ')')
                        syntax_error("missing '))'");
                    return;
                }
                depth--;
            }
            break;
        case '\n':
            if (mode != M_WORD)
                input->lineno++;
            break;
        default:
            break;
        }
        if (mode == M_WORD && is_meta(c)) {
            unget(c);
            return;
        }
        pb_lit(b, c, litq);
    }
}

/* ---- tokens ---------------------------------------------------------- */

static enum keyword keyword_lookup(const char *s) {
    static const struct {
        const char *name;
        enum keyword kw;
    } table[] = {
        {"if", KW_IF},       {"then", KW_THEN},   {"else", KW_ELSE},
        {"elif", KW_ELIF},   {"fi", KW_FI},       {"do", KW_DO},
        {"done", KW_DONE},   {"case", KW_CASE},   {"esac", KW_ESAC},
        {"while", KW_WHILE}, {"until", KW_UNTIL}, {"for", KW_FOR},
        {"in", KW_IN},       {"{", KW_LBRACE},    {"}", KW_RBRACE},
        {"!", KW_BANG},
    };
    for (size_t i = 0; i < ARRAY_LEN(table); i++) {
        if (s[0] == table[i].name[0] && !strcmp(s, table[i].name))
            return table[i].kw;
    }
    return KW_NONE;
}

static void read_redir_op(int c, int fd) {
    tok.t = T_REDIR;
    tok.strip = false;
    int c2 = pgetc();
    if (c == '<') {
        tok.fd = fd < 0 ? 0 : fd;
        if (c2 == '<') {
            tok.op = R_HERE;
            int c3 = pgetc();
            if (c3 == '-')
                tok.strip = true;
            else
                unget(c3);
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

/* Read a word.  `escaped` is a character already consumed after "\". */
static void read_word(int escaped) {
    struct pbuild b;
    pb_init(&b);
    if (escaped != PEOF)
        pb_lit(&b, escaped, true);
    read_parts(&b, M_WORD, false);
    pb_flush(&b);

    struct wpart *p = b.head;
    bool single_lit = p && !p->next && p->kind == P_LIT;

    /* A lone digit directly before < or > is a file descriptor number. */
    if (single_lit && !p->quoted && p->u.lit.len == 1 &&
        isdigit((unsigned char)p->u.lit.s[0])) {
        int c = pgetc();
        if (c == '<' || c == '>') {
            char digit[2] = {p->u.lit.s[0], '\0'};
            read_redir_op(c, atoi(digit));
            return;
        }
        unget(c);
    }

    struct word *w = pnew(sizeof *w);
    w->parts = p;
    tok.t = T_WORD;
    tok.word = w;
    tok.kw = KW_NONE;
    if (single_lit) {
        const char *s = p->u.lit.s;
        if (p->quoted) {
            w->plain = s;
        } else {
            tok.kw = keyword_lookup(s);
            /* "[" alone is not a pattern: keep the test command cheap. */
            const char *open = strchr(s, '[');
            if (s[0] != '~' && !strpbrk(s, "*?") &&
                !(open && strchr(open, ']')))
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

static void next_token(void) {
    if (tok_pushed) {
        tok_pushed = false;
        return;
    }
    int c;
    for (;;) {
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
            read_word(c2);
            return;
        }
        break;
    }
    if (c == '#') {
        while ((c = pgetc()) != '\n' && c != PEOF)
            ;
    }
    tok.word = nullptr;
    tok.kw = KW_NONE;
    switch (c) {
    case PEOF:
        tok.t = T_EOF;
        return;
    case '\n':
        input->lineno++;
        tok.t = T_NL;
        if (here_head)
            read_heredocs();
        return;
    case ';':
        if ((c = pgetc()) == ';') {
            tok.t = T_DSEMI;
        } else {
            unget(c);
            tok.t = T_SEMI;
        }
        return;
    case '&':
        if ((c = pgetc()) == '&') {
            tok.t = T_AND;
        } else {
            unget(c);
            tok.t = T_AMP;
        }
        return;
    case '|':
        if ((c = pgetc()) == '|') {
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
        read_redir_op(c, -1);
        return;
    default:
        unget(c);
        read_word(PEOF);
        return;
    }
}

static enum tok peek(void) {
    next_token();
    tok_pushed = true;
    return tok.t;
}

static void consume(void) {
    tok_pushed = false;
}

static bool peek_kw(enum keyword kw) {
    return peek() == T_WORD && tok.kw == kw;
}

static bool accept_kw(enum keyword kw) {
    if (!peek_kw(kw))
        return false;
    consume();
    return true;
}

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
    case T_REDIR:
        return "redirection";
    case T_WORD:
        return tok.word->plain ? tok.word->plain : "word";
    }
    return "?";
}

[[noreturn]] static void unexpected(void) {
    struct strbuf sb;
    sb_init(&sb, &scratch);
    sb_puts(&sb, "unexpected '");
    sb_puts(&sb, token_text());
    sb_puts(&sb, "'");
    syntax_error(sb_cstr(&sb));
}

static void expect_kw(enum keyword kw) {
    if (!accept_kw(kw))
        unexpected();
}

static void skip_newlines(void) {
    while (peek() == T_NL)
        consume();
}

/* ---- here-documents -------------------------------------------------- */

static void read_heredoc_body(struct heredoc *h) {
    struct strbuf sb;
    sb_init(&sb, pa);
    size_t dlen = strlen(h->delim);
    for (;;) {
        size_t start = sb.len;
        int c = pgetc();
        while (h->strip && c == '\t')
            c = pgetc();
        while (c != '\n' && c != PEOF) {
            sb_putc(&sb, (char)c);
            c = pgetc();
        }
        if (c == '\n')
            input->lineno++;
        if (sb.len - start == dlen && !memcmp(sb.s + start, h->delim, dlen)) {
            sb.len = start;
            break;
        }
        if (c == PEOF)
            break; /* unterminated: take what there is */
        sb_putc(&sb, '\n');
    }
    size_t len = sb.len;
    const char *body = sb_cstr(&sb);

    struct pbuild b;
    pb_init(&b);
    if (h->quoted) {
        struct wpart *p = pb_add(&b, P_LIT, true);
        p->u.lit.s = body;
        p->u.lit.len = len;
    } else {
        input_push_string(body, len);
        read_parts(&b, M_HERE, true);
        pb_flush(&b);
        input_pop();
    }
    struct word *w = pnew(sizeof *w);
    w->parts = b.head;
    h->redir->target = w;
}

static void read_heredocs(void) {
    struct heredoc *h = here_head;
    here_head = nullptr;
    here_tail = &here_head;
    for (; h; h = h->next)
        read_heredoc_body(h);
}

static void add_heredoc(struct redir *r, const struct word *delim, bool strip) {
    struct heredoc *h = pnew(sizeof *h);
    struct strbuf sb;
    sb_init(&sb, pa);
    for (const struct wpart *p = delim->parts; p; p = p->next) {
        if (p->kind != P_LIT)
            syntax_error("bad here-document delimiter");
        if (p->quoted)
            h->quoted = true;
        sb_put(&sb, p->u.lit.s, p->u.lit.len);
    }
    h->delim = sb_cstr(&sb);
    h->redir = r;
    h->strip = strip;
    *here_tail = h;
    here_tail = &h->next;
}

/* ---- grammar --------------------------------------------------------- */

static struct node *new_node(enum node_kind kind) {
    struct node *n = pnew(sizeof *n);
    n->kind = kind;
    n->lineno = input->lineno;
    return n;
}

/* The current token is T_REDIR: parse it and its operand. */
static struct redir *parse_redir(void) {
    struct redir *r = pnew(sizeof *r);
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

static void parse_redirs(struct node *n) {
    struct redir **tail = &n->redirs;
    while (*tail)
        tail = &(*tail)->next;
    while (peek() == T_REDIR) {
        *tail = parse_redir();
        tail = &(*tail)->next;
    }
}

/* Can the token just peeked begin a command? */
static bool command_start(void) {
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

static struct node *parse_simple(void) {
    struct node *n = new_node(N_SIMPLE);
    struct word **atail = &n->u.simple.assigns;
    struct word **wtail = &n->u.simple.args;
    struct redir **rtail = &n->redirs;

    for (;;) {
        enum tok t = peek();
        if (t == T_REDIR) {
            *rtail = parse_redir();
            rtail = &(*rtail)->next;
        } else if (t == T_WORD) {
            struct word *w = tok.word;
            consume();
            if (!n->u.simple.args && w->assign_len) {
                *atail = w;
                atail = &w->next;
                continue;
            }
            bool first = !n->u.simple.args;
            *wtail = w;
            wtail = &w->next;
            if (first && !n->u.simple.assigns && !n->redirs && peek() == T_LP) {
                /* name() compound-command */
                if (!w->plain || !is_name(w->plain))
                    syntax_error("bad function name");
                consume();
                next_token();
                if (tok.t != T_RP)
                    unexpected();
                skip_newlines();
                struct node *f = new_node(N_FUNC);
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

static struct node *parse_if(void) {
    struct node *n = new_node(N_IF);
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

static struct node *parse_loop(enum node_kind kind) {
    struct node *n = new_node(kind);
    n->u.loop.cond = parse_clist();
    expect_kw(KW_DO);
    n->u.loop.body = parse_clist();
    expect_kw(KW_DONE);
    return n;
}

static struct node *parse_for(void) {
    struct node *n = new_node(N_FOR);
    next_token();
    if (tok.t != T_WORD || !tok.word->plain || !is_name(tok.word->plain))
        syntax_error("bad for loop variable");
    n->u.for_.var = tok.word->plain;
    if (peek() == T_SEMI)
        consume();
    skip_newlines();
    if (accept_kw(KW_IN)) {
        n->u.for_.has_in = true;
        struct word **tail = &n->u.for_.words;
        while (peek() == T_WORD) {
            *tail = tok.word;
            tail = &tok.word->next;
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

static struct node *parse_case(void) {
    struct node *n = new_node(N_CASE);
    next_token();
    if (tok.t != T_WORD)
        unexpected();
    n->u.case_.subject = tok.word;
    skip_newlines();
    expect_kw(KW_IN);
    struct caseitem **itail = &n->u.case_.items;
    for (;;) {
        skip_newlines();
        if (accept_kw(KW_ESAC))
            break;
        if (peek() == T_LP)
            consume();
        struct caseitem *item = pnew(sizeof *item);
        struct word **ptail = &item->patterns;
        for (;;) {
            next_token();
            if (tok.t != T_WORD)
                unexpected();
            *ptail = tok.word;
            ptail = &tok.word->next;
            if (peek() != T_PIPE)
                break;
            consume();
        }
        if (tok.t != T_RP)
            unexpected();
        consume();
        item->body = parse_clist();
        *itail = item;
        itail = &item->next;
        if (peek() == T_DSEMI) {
            consume();
        } else if (!peek_kw(KW_ESAC)) {
            unexpected();
        }
    }
    return n;
}

static struct node *parse_command_node(void) {
    struct node *n;
    if (stack_low())
        syntax_error("commands nested too deeply");
    peek();
    if (tok.t == T_LP) {
        consume();
        n = new_node(N_SUBSHELL);
        n->u.body = parse_clist();
        if (peek() != T_RP)
            unexpected();
        consume();
    } else if (tok.t == T_WORD && tok.kw != KW_NONE && tok.kw != KW_IN) {
        enum keyword kw = tok.kw;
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
            n = parse_for();
            break;
        case KW_CASE:
            n = parse_case();
            break;
        case KW_LBRACE:
            n = new_node(N_GROUP);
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

static struct node *parse_pipeline(void) {
    bool negate = false;
    while (accept_kw(KW_BANG))
        negate = !negate;
    if (!command_start())
        unexpected();
    struct node *n = parse_command_node();
    if (peek() == T_PIPE) {
        struct item {
            struct item *next;
            struct node *n;
        } *head = pnew(sizeof *head), **tail = &head->next;
        head->n = n;
        int count = 1;
        while (peek() == T_PIPE) {
            consume();
            skip_newlines();
            if (!command_start())
                unexpected();
            struct item *it = pnew(sizeof *it);
            it->n = parse_command_node();
            *tail = it;
            tail = &it->next;
            count++;
        }
        n = new_node(N_PIPE);
        n->u.pipe.n = count;
        n->u.pipe.cmds = pnew((size_t)count * sizeof(struct node *));
        int i = 0;
        for (struct item *it = head; it; it = it->next)
            n->u.pipe.cmds[i++] = it->n;
    }
    if (negate) {
        struct node *not = new_node(N_NOT);
        not->u.body = n;
        n = not;
    }
    return n;
}

static struct node *parse_and_or(void) {
    struct node *n = parse_pipeline();
    for (;;) {
        enum tok t = peek();
        if (t != T_AND && t != T_OR)
            return n;
        consume();
        skip_newlines();
        struct node *b = new_node(t == T_AND ? N_AND : N_OR);
        b->u.bin.left = n;
        b->u.bin.right = parse_pipeline();
        n = b;
    }
}

/*
 * Append `n` to a right-leaning chain of N_SEQ nodes so that a long list
 * can be evaluated by iteration rather than recursion.
 */
static void seq_append(struct node ***slot, struct node *n) {
    if (!**slot) {
        **slot = n;
        return;
    }
    struct node *s = new_node(N_SEQ);
    s->u.bin.left = **slot;
    s->u.bin.right = n;
    **slot = s;
    *slot = &s->u.bin.right;
}

/* One and-or list plus its terminator; returns the terminator seen. */
static struct node *parse_list_item(enum tok *term) {
    struct node *n = parse_and_or();
    enum tok t = peek();
    if (t == T_AMP) {
        struct node *bg = new_node(N_BG);
        bg->u.body = n;
        n = bg;
        consume();
    } else if (t == T_SEMI) {
        consume();
    }
    *term = t;
    return n;
}

/* A list inside a compound command: runs until a closing token. */
static struct node *parse_clist(void) {
    struct node *head = nullptr;
    struct node **slot = &head;
    skip_newlines();
    while (command_start() || peek_kw(KW_BANG)) {
        enum tok term;
        seq_append(&slot, parse_list_item(&term));
        if (term != T_AMP && term != T_SEMI && term != T_NL)
            break;
        skip_newlines();
    }
    return head;
}

struct node *parse_command(struct arena *a, bool *eof) {
    pa = a;
    struct node *head = nullptr;
    struct node **slot = &head;
    for (;;) {
        enum tok t = peek();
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
        enum tok term;
        seq_append(&slot, parse_list_item(&term));
        if (term != T_AMP && term != T_SEMI && term != T_NL && term != T_EOF)
            unexpected();
    }
    return head;
}

/* Parse a complete string (the inside of backquotes). */
static struct node *parse_substring(const char *s, size_t len) {
    struct token saved = tok;
    bool saved_pushed = tok_pushed;
    tok_pushed = false;
    input_push_string(s, len);
    struct node *n = parse_clist();
    if (peek() != T_EOF)
        unexpected();
    input_pop();
    tok = saved;
    tok_pushed = saved_pushed;
    return n;
}
