/**
 * @file zashfmt.c
 * @brief zashfmt: deterministic, lossless ASCII formatter for zash, POSIX,
 *        Korn and similar shell scripts.
 *
 * Pre-validates scripts with zash's own parser (parser.c) before formatting so
 * broken scripts are never rewritten.  Preserves shebangs, comments, quoting
 * styles, MVS dataset literals and here-documents verbatim while normalizing
 * indentation, trailing whitespace, blank-line runs and trailing newlines.
 */
#include "parser.h"

#include "exec.h"
#include "expand.h"
#include "interact.h"
#include "sys.h"
#include "var.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- formatter options and limits ------------------------------------ */

/** @brief Maximum nesting depth of compound blocks tracked by zashfmt. */
static constexpr size_t BLK_MAX = 128;
/** @brief Maximum nesting of quotes and expansions tracked across lines. */
static constexpr size_t LEX_MAX = 128;
/** @brief Maximum pending here-documents queued on a single line. */
static constexpr size_t HDOC_MAX = 16;
/** @brief Maximum length of a here-document delimiter word. */
static constexpr size_t HDOC_DELIM_MAX = 128;
/** @brief Maximum input file size accepted by zashfmt (16 MiB). */
static constexpr size_t FMT_FILE_MAX = (size_t)16 << 20;

/** @brief Formatter CLI options. */
typedef struct fmt_opts {
    int indent;       /**< spaces per level, or 0 for tabs */
    bool case_indent; /**< -ci: indent case pattern clauses */
    bool write_files; /**< -w: rewrite files in place */
    bool list_diff;   /**< -l: list files that would change */
    bool check_diff;  /**< -d: exit non-zero if any file differs */
    bool skip_syntax; /**< -s: skip parser syntax validation */
} fmt_opts;

/**
 * @brief Lexical contexts a line can leave open for the next one.
 *
 * The body of a command substitution is code and is indented like any other
 * line.  Every other kind is text whose spacing belongs to the script, so a
 * line that starts inside one is copied verbatim.
 */
typedef enum lex_kind : uint8_t {
    LX_SQUOTE, /**< '...' */
    LX_DQUOTE, /**< "..." */
    LX_ANSI,   /**< $'...' */
    LX_BQUOTE, /**< `...` */
    LX_PARAM,  /**< ${...} */
    LX_ARITH,  /**< one parenthesis of $((...)) or ((...)) */
    LX_CMDSUB, /**< $(...) */
} lex_kind;

/** @brief One open lexical context. */
typedef struct lex_frame {
    lex_kind kind;
    size_t blk_depth; /**< block depth at `$(`, restored at its `)` */
    size_t parens;    /**< open `(` in a `$(` body that began no subshell */
} lex_frame;

/** @brief What an unquoted `)` in code closes. */
typedef enum paren_kind : uint8_t {
    PK_NONE,     /**< nothing tracked */
    PK_GROUP,    /**< a `(` in a `$(` body that began no subshell */
    PK_SUBSHELL, /**< ( ... ) */
    PK_PATTERN,  /**< a case pattern in a `$(` body */
    PK_CMDSUB,   /**< $( ... ) */
} paren_kind;

/** @brief Compound block kinds tracked on the indent stack. */
typedef enum blk_kind : uint8_t {
    BK_IF,       /**< if ... fi */
    BK_LOOP,     /**< for/select/while/until ... done */
    BK_CASE,     /**< case ... esac */
    BK_CASE_ARM, /**< inside one case pattern) ... ;; arm */
    BK_BRACE,    /**< { ... } */
    BK_SUBSHELL, /**< ( ... ) */
} blk_kind;

/** @brief One pending here-document queued by `<<` or `<<-`. */
typedef struct hdoc_entry {
    char delim[HDOC_DELIM_MAX];
    size_t len;
    bool strip_tabs;
} hdoc_entry;

/** @brief Persistent state across lines of one script. */
typedef struct fmt_state {
    lex_frame lex[LEX_MAX];
    size_t lex_depth;
    bool lex_lost; /**< nesting passed LEX_MAX: the rest is copied verbatim */
    blk_kind stack[BLK_MAX];
    size_t depth;
    hdoc_entry hdocs[HDOC_MAX];
    size_t hdoc_head;
    size_t hdoc_tail;
    bool in_hdoc;
    bool cont;   /**< previous line ended with \, |, &&, or || */
    bool splice; /**< that \ ends a word, which the next line continues */
    bool saw_content;
    bool pending_blank;
} fmt_state;

/* ---- syntax validation via zash's parser ----------------------------- */

/**
 * @brief Validate shell syntax using zash's real parser without executing.
 * @param src  Script text.
 * @param len  Byte length of @p src.
 * @param name File name for diagnostics.
 * @return true if @p src parses with zero syntax errors.
 */
[[nodiscard]] static bool check_syntax(const char *src, size_t len,
                                       const char *name) {
    const char *prev_arg0 = arg0;
    arg0 = name;
    cur_lineno = 1;
    parser_reset();
    input_push_string(src, len);

    arena *a = arena_new();
    bool ok = true;
    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        bool eof = false;
        while (!eof) {
            (void)parse_command(a, &eof);
            arena_reset(a);
        }
    } else {
        ok = false;
    }
    exc_handler = prev;
    input_pop();
    arena_unref(a);
    arg0 = prev_arg0;
    return ok;
}

/* ---- lexical context helpers ----------------------------------------- */

/** @brief Open context @p k; past LEX_MAX, stop formatting altogether. */
static void lex_push(fmt_state *st, lex_kind k) {
    if (st->lex_depth == LEX_MAX) {
        st->lex_lost = true;
        return;
    }
    st->lex[st->lex_depth++] = (lex_frame){.kind = k, .blk_depth = st->depth};
}

/** @brief Close the innermost context. */
static void lex_pop(fmt_state *st) {
    if (st->lex_depth > 0)
        st->lex_depth--;
}

/** @brief True outside every context or directly in a `$(` body. */
static bool lex_in_code(const fmt_state *st) {
    return !st->lex_lost &&
           (st->lex_depth == 0 || st->lex[st->lex_depth - 1].kind == LX_CMDSUB);
}

/** @brief The `$(` whose body the scanner is in, or nullptr at top level. */
static lex_frame *lex_cmdsub(fmt_state *st) {
    if (st->lex_depth == 0 || st->lex[st->lex_depth - 1].kind != LX_CMDSUB)
        return nullptr;
    return &st->lex[st->lex_depth - 1];
}

/* ---- block stack helpers --------------------------------------------- */

/**
 * @brief Lowest block depth code may pop to: a `$(` body cannot close a
 *        block that was open before its `$(`.
 */
static size_t blk_floor(const fmt_state *st) {
    for (size_t i = st->lex_depth; i > 0; i--) {
        if (st->lex[i - 1].kind == LX_CMDSUB)
            return st->lex[i - 1].blk_depth;
    }
    return 0;
}

static void blk_push(fmt_state *st, blk_kind k) {
    if (st->depth < BLK_MAX)
        st->stack[st->depth++] = k;
}

/** @brief True if the innermost block that code may close is a @p k. */
static bool blk_top_is(const fmt_state *st, blk_kind k) {
    return st->depth > blk_floor(st) && st->stack[st->depth - 1] == k;
}

/** @brief Close the innermost @p k block code may close, and those in it. */
static void blk_pop_matching(fmt_state *st, blk_kind k) {
    for (size_t i = st->depth; i > blk_floor(st); i--) {
        if (st->stack[i - 1] == k) {
            st->depth = i - 1;
            return;
        }
    }
}

/** @brief Compute visual indentation level for the current block stack. */
static size_t visual_depth(const fmt_state *st, const fmt_opts *opts) {
    size_t d = 0;
    for (size_t i = 0; i < st->depth; i++) {
        if (st->stack[i] == BK_CASE && !opts->case_indent)
            continue;
        d++;
    }
    return d;
}

/* ---- token helpers --------------------------------------------------- */

static bool is_word_sep(char c) {
    return c == ' ' || c == '\t' || c == ';' || c == '&' || c == '|' ||
           c == '(' || c == ')' || c == '<' || c == '>' || c == '\n' ||
           c == '\0';
}

static bool tok_eq(const char *s, size_t n, const char *kw) {
    return strlen(kw) == n && memcmp(s, kw, n) == 0;
}

/**
 * @brief Queue a here-document delimiter parsed starting at `s[i]`.
 * @return Index after the delimiter token.
 */
static size_t parse_hdoc_delim(fmt_state *st, const char *s, size_t len,
                               size_t i, bool strip_tabs) {
    while (i < len && (s[i] == ' ' || s[i] == '\t'))
        i++;
    char delim[HDOC_DELIM_MAX];
    size_t dlen = 0;
    while (i < len && !is_word_sep(s[i])) {
        if (s[i] == '\'' || s[i] == '"') {
            char q = s[i++];
            while (i < len && s[i] != q) {
                if (q == '"' && s[i] == '\\' && i + 1 < len)
                    i++;
                if (dlen + 1 < sizeof delim)
                    delim[dlen++] = s[i];
                i++;
            }
            if (i < len)
                i++;
        } else if (s[i] == '\\' && i + 1 < len) {
            i++;
            if (dlen + 1 < sizeof delim)
                delim[dlen++] = s[i];
            i++;
        } else {
            if (dlen + 1 < sizeof delim)
                delim[dlen++] = s[i];
            i++;
        }
    }
    delim[dlen] = '\0';
    if (dlen > 0 && st->hdoc_tail < HDOC_MAX) {
        hdoc_entry *e = &st->hdocs[st->hdoc_tail++];
        memcpy(e->delim, delim, dlen + 1);
        e->len = dlen;
        e->strip_tabs = strip_tabs;
    }
    return i;
}

/**
 * @brief Open the expansion that starts at `s[i]`, if one does.
 * @return Index past its opening characters, or @p i when none starts there.
 */
static size_t lex_open(fmt_state *st, const char *s, size_t len, size_t i) {
    if (s[i] == '`') {
        lex_push(st, LX_BQUOTE);
        return i + 1;
    }
    if (s[i] != '$' || i + 1 == len)
        return i;
    if (s[i + 1] == '{') {
        lex_push(st, LX_PARAM);
        return i + 2;
    }
    if (s[i + 1] != '(')
        return i;
    if (i + 2 < len && s[i + 2] == '(') {
        lex_push(st, LX_ARITH);
        lex_push(st, LX_ARITH);
        return i + 3;
    }
    lex_push(st, LX_CMDSUB);
    return i + 2;
}

/**
 * @brief Step over one character, or one escape, of the innermost context
 *        when that context is not code, opening and closing the contexts
 *        nested in it.
 * @return Index of the next character to scan.
 */
static size_t lex_step(fmt_state *st, const char *s, size_t len, size_t i) {
    lex_kind k = st->lex[st->lex_depth - 1].kind;
    char c = s[i];
    if (k == LX_SQUOTE) {
        if (c == '\'')
            lex_pop(st);
        return i + 1;
    }
    if (c == '\\' && i + 1 < len)
        return i + 2;
    if ((k == LX_ANSI && c == '\'') || (k == LX_BQUOTE && c == '`') ||
        (k == LX_DQUOTE && c == '"') || (k == LX_PARAM && c == '}') ||
        (k == LX_ARITH && c == ')')) {
        lex_pop(st);
        return i + 1;
    }
    if (k == LX_ANSI || k == LX_BQUOTE)
        return i + 1;
    if (k == LX_ARITH && c == '(') {
        lex_push(st, LX_ARITH);
        return i + 1;
    }
    if (k != LX_DQUOTE && (c == '\'' || c == '"')) {
        lex_push(st, c == '\'' ? LX_SQUOTE : LX_DQUOTE);
        return i + 1;
    }
    size_t next = lex_open(st, s, len, i);
    return next > i ? next : i + 1;
}

/** @brief Classify the `)` that code would meet next, without closing it. */
static paren_kind paren_target(fmt_state *st) {
    const lex_frame *f = lex_cmdsub(st);
    if (f && f->parens > 0)
        return PK_GROUP;
    if (blk_top_is(st, BK_SUBSHELL))
        return PK_SUBSHELL;
    if (!f)
        return PK_NONE;
    return blk_top_is(st, BK_CASE) ? PK_PATTERN : PK_CMDSUB;
}

/**
 * @brief Close what an unquoted `)` in code closes.  Closing a `$(` drops
 *        any block its body left open, so the lines after it are indented
 *        as they were before it.
 */
static paren_kind close_paren(fmt_state *st) {
    paren_kind pk = paren_target(st);
    lex_frame *f = lex_cmdsub(st);
    if (pk == PK_SUBSHELL) {
        st->depth--;
    } else if (f && pk == PK_GROUP) {
        f->parens--;
    } else if (f && pk == PK_PATTERN) {
        blk_push(st, BK_CASE_ARM);
    } else if (f && pk == PK_CMDSUB) {
        st->depth = f->blk_depth;
        lex_pop(st);
    }
    return pk;
}

/**
 * @brief Check if a trimmed line (in `BK_CASE` outside an arm) is a case
 *        pattern header ending with an unquoted `)`.
 */
static bool is_case_pattern_line(const char *s, size_t len) {
    bool in_sq = false;
    bool in_dq = false;
    int paren = 0;
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (in_sq) {
            if (c == '\'')
                in_sq = false;
            continue;
        }
        if (in_dq) {
            if (c == '\\' && i + 1 < len) {
                i++;
                continue;
            }
            if (c == '"')
                in_dq = false;
            continue;
        }
        if (c == '\\' && i + 1 < len) {
            i++;
            continue;
        }
        if (c == '\'') {
            in_sq = true;
            continue;
        }
        if (c == '"') {
            in_dq = true;
            continue;
        }
        if (c == '#')
            break;
        if (c == '(') {
            paren++;
            continue;
        }
        if (c == ')') {
            if (paren == 0)
                return true;
            paren--;
        }
    }
    return false;
}

/**
 * @brief Extract the first unquoted token of a trimmed line for leading
 *        dedent decisions.
 */
static size_t first_token(const char *s, size_t len) {
    if (len == 0)
        return 0;
    if (s[0] == '}' || s[0] == ')' || s[0] == '{' || s[0] == '(')
        return 1;
    if (len >= 2 && s[0] == ';' && (s[1] == ';' || s[1] == '&'))
        return 2;
    size_t i = 0;
    while (i < len && !is_word_sep(s[i]))
        i++;
    return i;
}

/**
 * @brief Scan a line to update the open quotes and expansions, here-doc
 *        queue, block stack, and trailing line-continuation state.
 * @param st              Formatter state.
 * @param s               Trimmed line (no leading/trailing horizontal space).
 * @param len             Byte length of @p s.
 * @param skip_first_clos True if the leading closing keyword was already popped
 *                        before emitting this line's indent.
 * @param case_arm_opened True if a `case` pattern header on this line already
 *                        pushed `BK_CASE_ARM`.
 */
static void scan_line(fmt_state *st, const char *s, size_t len,
                      bool skip_first_clos, bool case_arm_opened) {
    bool cmd_pos = !st->cont && lex_in_code(st);
    bool first_tok = true;
    bool in_case_hdr = false;
    bool trailing_cont = false;
    bool splice = false;
    bool past_case_pat = !case_arm_opened;

    for (size_t i = 0; i < len;) {
        if (st->lex_lost)
            return;
        if (!lex_in_code(st)) {
            size_t opened_at = st->lex_depth;
            i = lex_step(st, s, len, i);
            if (st->lex_depth > opened_at && lex_in_code(st))
                cmd_pos = true; /* a `$(` body begins with a command */
            continue;
        }

        char c = s[i];

        if (c == ' ' || c == '\t') {
            i++;
            continue;
        }
        if (c == '#' && (i == 0 || is_word_sep(s[i - 1])))
            break; /* rest of line is comment */

        if (c == '\\') {
            if (i + 1 == len) {
                trailing_cont = true;
                splice = i > 0 && s[i - 1] != ' ' && s[i - 1] != '\t';
                break;
            }
            i += 2;
            cmd_pos = false;
            trailing_cont = false;
            continue;
        }

        if (c == '\'' || c == '"') {
            lex_push(st, c == '\'' ? LX_SQUOTE : LX_DQUOTE);
            cmd_pos = false;
            trailing_cont = false;
            i++;
            continue;
        }
        if (c == '$' && i + 1 < len && s[i + 1] == '\'') {
            lex_push(st, LX_ANSI);
            cmd_pos = false;
            trailing_cont = false;
            i += 2;
            continue;
        }
        size_t opened = lex_open(st, s, len, i);
        if (opened > i) {
            cmd_pos = lex_in_code(st); /* a `$(` body begins with a command */
            trailing_cont = false;
            i = opened;
            continue;
        }

        /* Here-string `<<<`, which queues no here-document. */
        if (c == '<' && i + 2 < len && s[i + 1] == '<' && s[i + 2] == '<') {
            i += 3;
            trailing_cont = false;
            continue;
        }
        /* Here-document redirection `<<` or `<<-`. */
        if (c == '<' && i + 1 < len && s[i + 1] == '<') {
            bool strip = (i + 2 < len && s[i + 2] == '-');
            i = parse_hdoc_delim(st, s, len, i + (strip ? 3 : 2), strip);
            trailing_cont = false;
            continue;
        }

        /* Case arm terminators `;;` and `;&`. */
        if (c == ';' && i + 1 < len && (s[i + 1] == ';' || s[i + 1] == '&')) {
            if (!(first_tok && skip_first_clos) && blk_top_is(st, BK_CASE_ARM))
                st->depth--;
            first_tok = false;
            cmd_pos = true;
            trailing_cont = false;
            i += 2;
            continue;
        }

        /* Command separators and pipeline/list operators. */
        if (c == ';') {
            cmd_pos = true;
            in_case_hdr = false;
            trailing_cont = false;
            first_tok = false;
            i++;
            continue;
        }
        if (c == '|' && i + 1 < len && s[i + 1] == '|') {
            cmd_pos = true;
            trailing_cont = true;
            first_tok = false;
            i += 2;
            continue;
        }
        if (c == '&' && i + 1 < len && s[i + 1] == '&') {
            cmd_pos = true;
            trailing_cont = true;
            first_tok = false;
            i += 2;
            continue;
        }
        if (c == '|') {
            cmd_pos = true;
            trailing_cont = true;
            first_tok = false;
            i++;
            continue;
        }
        if (c == '&') {
            cmd_pos = true;
            trailing_cont = false;
            first_tok = false;
            i++;
            continue;
        }

        /* Subshell / function-def / case-pattern parentheses. */
        if (c == '(') {
            if (cmd_pos && i + 1 < len && s[i + 1] == '(') {
                lex_push(st, LX_ARITH);
                lex_push(st, LX_ARITH);
                cmd_pos = false;
                i++;
            } else if (cmd_pos) {
                blk_push(st, BK_SUBSHELL);
            } else {
                lex_frame *f = lex_cmdsub(st);
                if (f)
                    f->parens++;
            }
            trailing_cont = false;
            first_tok = false;
            i++;
            continue;
        }
        if (c == ')') {
            if (!past_case_pat) {
                past_case_pat = true;
                cmd_pos = true;
            } else if (first_tok && skip_first_clos) {
                cmd_pos = false;
            } else {
                cmd_pos = close_paren(st) == PK_PATTERN;
            }
            trailing_cont = false;
            first_tok = false;
            i++;
            continue;
        }

        /* Word token. */
        size_t start = i;
        while (i < len && !is_word_sep(s[i]) && s[i] != '\'' && s[i] != '"' &&
               s[i] != '\\' && s[i] != '$' && s[i] != '`')
            i++;
        if (i == start) {
            i++;
            continue;
        }
        const char *w = s + start;
        size_t wlen = i - start;

        /* Skip `name() {` function parens so `{` is seen in command position.
         */
        if (cmd_pos && i + 1 < len && s[i] == '(' && s[i + 1] == ')') {
            i += 2;
            cmd_pos = true;
            trailing_cont = false;
            first_tok = false;
            continue;
        }

        if (cmd_pos && !in_case_hdr) {
            if (tok_eq(w, wlen, "if")) {
                blk_push(st, BK_IF);
                cmd_pos = true;
            } else if (tok_eq(w, wlen, "for") || tok_eq(w, wlen, "select")) {
                blk_push(st, BK_LOOP);
                cmd_pos = false;
            } else if (tok_eq(w, wlen, "while") || tok_eq(w, wlen, "until")) {
                blk_push(st, BK_LOOP);
                cmd_pos = true;
            } else if (tok_eq(w, wlen, "case")) {
                blk_push(st, BK_CASE);
                in_case_hdr = true;
                cmd_pos = false;
            } else if (tok_eq(w, wlen, "function")) {
                cmd_pos = true;
            } else if (tok_eq(w, wlen, "{")) {
                blk_push(st, BK_BRACE);
                cmd_pos = true;
            } else if (tok_eq(w, wlen, "}")) {
                if (!(first_tok && skip_first_clos))
                    blk_pop_matching(st, BK_BRACE);
                cmd_pos = false;
            } else if (tok_eq(w, wlen, "fi")) {
                if (!(first_tok && skip_first_clos))
                    blk_pop_matching(st, BK_IF);
                cmd_pos = false;
            } else if (tok_eq(w, wlen, "done")) {
                if (!(first_tok && skip_first_clos))
                    blk_pop_matching(st, BK_LOOP);
                cmd_pos = false;
            } else if (tok_eq(w, wlen, "esac")) {
                if (!(first_tok && skip_first_clos)) {
                    if (blk_top_is(st, BK_CASE_ARM))
                        st->depth--;
                    blk_pop_matching(st, BK_CASE);
                }
                cmd_pos = false;
            } else if (tok_eq(w, wlen, "then") || tok_eq(w, wlen, "else") ||
                       tok_eq(w, wlen, "elif") || tok_eq(w, wlen, "do") ||
                       tok_eq(w, wlen, "!")) {
                cmd_pos = true;
            } else {
                cmd_pos = false;
            }
        } else if (tok_eq(w, wlen, "{")) {
            /* `function foo {` or `foo() {` after function name. */
            blk_push(st, BK_BRACE);
            cmd_pos = true;
        } else if (in_case_hdr && tok_eq(w, wlen, "in")) {
            in_case_hdr = false;
            cmd_pos = true;
        } else {
            cmd_pos = false;
        }

        trailing_cont = false;
        first_tok = false;
    }

    st->cont = trailing_cont;
    st->splice = splice;
}

/** @brief Append @p level units of indentation to @p out. */
static void put_indent(strbuf *out, size_t level, const fmt_opts *opts) {
    if (opts->indent == 0) {
        for (size_t i = 0; i < level; i++)
            sb_putc(out, '\t');
    } else {
        size_t spaces = level * (size_t)opts->indent;
        for (size_t i = 0; i < spaces; i++)
            sb_putc(out, ' ');
    }
}

/**
 * @brief Format a shell script into a newly allocated NUL-terminated buffer.
 * @param src     Input script bytes.
 * @param len     Byte length of @p src.
 * @param opts    Formatting options.
 * @param out_len Receives formatted byte length.
 * @return Heap-allocated formatted text (caller frees).
 */
[[nodiscard]] static char *format_script(const char *src, size_t len,
                                         const fmt_opts *opts,
                                         size_t *out_len) {
    arena *a = arena_new();
    strbuf out;
    sb_init(&out, a);

    fmt_state st = {};
    size_t pos = 0;
    size_t lineno = 0;

    while (pos < len) {
        lineno++;
        size_t line_start = pos;
        while (pos < len && src[pos] != '\n')
            pos++;
        size_t line_len = pos - line_start;
        bool has_nl = pos < len && src[pos] == '\n';
        if (has_nl)
            pos++;

        const char *line = src + line_start;

        /* 1. Inside a here-document body: emit verbatim until delimiter. */
        if (st.in_hdoc) {
            if (st.pending_blank) {
                sb_putc(&out, '\n');
                st.pending_blank = false;
            }
            sb_put(&out, line, line_len);
            sb_putc(&out, '\n');
            st.saw_content = true;

            const hdoc_entry *hd = &st.hdocs[st.hdoc_head];
            size_t cmp_off = 0;
            if (hd->strip_tabs) {
                while (cmp_off < line_len && line[cmp_off] == '\t')
                    cmp_off++;
            }
            if (line_len - cmp_off == hd->len &&
                memcmp(line + cmp_off, hd->delim, hd->len) == 0) {
                st.hdoc_head++;
                if (st.hdoc_head == st.hdoc_tail) {
                    st.hdoc_head = 0;
                    st.hdoc_tail = 0;
                    st.in_hdoc = false;
                }
            }
            continue;
        }

        /* 2. Continuing inside a multi-line string or expansion: verbatim. */
        if (!lex_in_code(&st)) {
            if (st.pending_blank) {
                sb_putc(&out, '\n');
                st.pending_blank = false;
            }
            sb_put(&out, line, line_len);
            sb_putc(&out, '\n');
            st.saw_content = true;
            scan_line(&st, line, line_len, false, false);
            if (lex_in_code(&st) && st.hdoc_head < st.hdoc_tail)
                st.in_hdoc = true;
            continue;
        }

        /* 3. Trim leading and trailing horizontal whitespace. */
        size_t l = 0;
        while (l < line_len && (line[l] == ' ' || line[l] == '\t'))
            l++;
        size_t r = line_len;
        while (r > l && (line[r - 1] == ' ' || line[r - 1] == '\t'))
            r--;
        const char *trim = line + l;
        size_t tlen = r - l;

        /* Collapse consecutive blank lines; skip leading/trailing blanks. */
        if (tlen == 0) {
            if (st.saw_content)
                st.pending_blank = true;
            st.cont = false;
            st.splice = false;
            continue;
        }

        if (st.pending_blank) {
            sb_putc(&out, '\n');
            st.pending_blank = false;
        }
        st.saw_content = true;

        /* 4. Comment lines (preserve shebang at column 0). */
        if (trim[0] == '#' && !st.splice) {
            if (!(lineno == 1 && tlen >= 2 && trim[1] == '!')) {
                size_t lvl = visual_depth(&st, opts) + (st.cont ? 1 : 0);
                put_indent(&out, lvl, opts);
            }
            sb_put(&out, trim, tlen);
            sb_putc(&out, '\n');
            continue;
        }

        /* 5. Code line: compute leading dedent / case-pattern state. */
        size_t ftok_len = first_token(trim, tlen);
        bool skip_first_clos = false;
        bool mid_dedent = false;
        bool case_arm_opened = false;

        if (tok_eq(trim, ftok_len, "fi")) {
            blk_pop_matching(&st, BK_IF);
            skip_first_clos = true;
        } else if (tok_eq(trim, ftok_len, "done")) {
            blk_pop_matching(&st, BK_LOOP);
            skip_first_clos = true;
        } else if (tok_eq(trim, ftok_len, "esac")) {
            if (blk_top_is(&st, BK_CASE_ARM))
                st.depth--;
            blk_pop_matching(&st, BK_CASE);
            skip_first_clos = true;
        } else if (tok_eq(trim, ftok_len, "}")) {
            blk_pop_matching(&st, BK_BRACE);
            skip_first_clos = true;
        } else if (tok_eq(trim, ftok_len, ")")) {
            paren_kind pk = paren_target(&st);
            if (pk == PK_SUBSHELL || pk == PK_CMDSUB) {
                (void)close_paren(&st);
                skip_first_clos = true;
            }
        } else if (tok_eq(trim, ftok_len, "elif") ||
                   tok_eq(trim, ftok_len, "else") ||
                   tok_eq(trim, ftok_len, "then") ||
                   tok_eq(trim, ftok_len, "do")) {
            mid_dedent = true;
        } else if (blk_top_is(&st, BK_CASE) &&
                   is_case_pattern_line(trim, tlen)) {
            case_arm_opened = true;
        }

        size_t lvl = visual_depth(&st, opts);
        if (mid_dedent && lvl > 0)
            lvl--;
        if (st.cont && !skip_first_clos && !mid_dedent)
            lvl++;
        if (st.splice)
            sb_put(&out, line, l); /* indenting would split the word */
        else
            put_indent(&out, lvl, opts);
        sb_put(&out, trim, tlen);

        if (case_arm_opened)
            blk_push(&st, BK_CASE_ARM);

        scan_line(&st, trim, tlen, skip_first_clos, case_arm_opened);
        if (!lex_in_code(&st))
            sb_put(&out, trim + tlen, line_len - l - tlen); /* the string's */

        /* Don't turn an unterminated literal trailing `\` at EOF into `\\\n`.
         */
        if (has_nl || !st.cont)
            sb_putc(&out, '\n');

        if (lex_in_code(&st) && st.hdoc_head < st.hdoc_tail)
            st.in_hdoc = true;
    }

    char *res = xmalloc(out.len + 1);
    if (out.len > 0)
        memcpy(res, out.s, out.len);
    res[out.len] = '\0';
    *out_len = out.len;
    arena_unref(a);
    return res;
}

/* ---- file I/O and atomic in-place write ------------------------------ */

#ifndef ZASH_FUZZ
/**
 * @brief Atomically rewrite @p path with @p data, preserving permissions.
 */
[[nodiscard]] static bool write_inplace(const char *path, const char *data,
                                        size_t len) {
    struct stat st;
    if (stat(path, &st) < 0)
        return false;

    size_t plen = strlen(path);
    static const char suffix[] = ".zashfmt.XXXXXX";
    size_t tlen;
    if (ckd_add(&tlen, plen, sizeof suffix)) {
        errno = ENAMETOOLONG;
        return false;
    }
    char *tmp = xmalloc(tlen);
    memcpy(tmp, path, plen);
    memcpy(tmp + plen, suffix, sizeof suffix);

    bool ok = false;
    int fd = mkstemp(tmp);
    if (fd < 0)
        goto cleanup;

    ok = write_all(fd, data, len) && fchmod(fd, st.st_mode & 07777) == 0;
    if (close(fd) < 0)
        ok = false;
#ifdef __MVS__
    if (ok && sys_tag_set(tmp, "ISO8859-1", 1) < 0)
        ok = false;
#endif
    if (ok && rename(tmp, path) < 0)
        ok = false;

    if (!ok) {
        int saved = errno;
        unlink(tmp);
        errno = saved;
    }

cleanup:
    free(tmp);
    return ok;
}
#endif

/** @brief Return the 1-based line number of the first difference. */
static size_t first_diff_line(const char *a, size_t alen, const char *b,
                              size_t blen) {
    size_t n = alen < blen ? alen : blen;
    size_t line = 1;
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i])
            return line;
        if (a[i] == '\n')
            line++;
    }
    return line;
}

#ifndef ZASH_FUZZ
/** @brief Format one file (or stdin when @p path is nullptr or "-"). */
[[nodiscard]] static int process_file(const char *path, const fmt_opts *opts,
                                      bool *any_diff) {
    bool is_stdin = !path || streq(path, "-");
    const char *label = is_stdin ? "<stdin>" : path;
    int fd = STDIN_FILENO;
    if (!is_stdin) {
        fd = open(path, O_RDONLY);
        if (fd < 0) {
            fprintf(stderr, "zashfmt: %s: %s\n", path, strerror(errno));
            return 2;
        }
    }
#ifdef __MVS__
    /* Only a file zashfmt opened: stdin's conversion state belongs to the
     * caller and every program sharing it (STANDARDS 5.2, input.c). */
    if (!is_stdin)
        sys_input_cvt(fd);
#endif

    int rc = 2;
    char *formatted = nullptr;
    size_t srclen = 0;
    char *src = read_fd_all(fd, FMT_FILE_MAX, true, &srclen);
    if (!is_stdin)
        close(fd);
    if (!src) {
        fprintf(stderr, "zashfmt: %s: %s\n", label, strerror(errno));
        goto cleanup;
    }

    if (!opts->skip_syntax && !check_syntax(src, srclen, label))
        goto cleanup;

    size_t fmtlen = 0;
    formatted = format_script(src, srclen, opts, &fmtlen);
    bool differs = (fmtlen != srclen || memcmp(formatted, src, fmtlen) != 0);
    if (differs)
        *any_diff = true;

    rc = 0;
    if (opts->write_files) {
        if (is_stdin) {
            fprintf(stderr, "zashfmt: -w cannot be used with stdin\n");
            rc = 2;
        } else if (differs) {
            if (!opts->skip_syntax && !check_syntax(formatted, fmtlen, label)) {
                fprintf(stderr,
                        "zashfmt: %s: internal error: formatted output failed "
                        "syntax check; file left untouched\n",
                        path);
                rc = 2;
            } else if (!write_inplace(path, formatted, fmtlen)) {
                fprintf(stderr, "zashfmt: %s: %s\n", path, strerror(errno));
                rc = 2;
            }
        }
    } else if (opts->list_diff) {
        if (differs)
            printf("%s\n", label);
    } else if (opts->check_diff) {
        if (differs)
            printf("%s:%zu: formatting differs\n", label,
                   first_diff_line(src, srclen, formatted, fmtlen));
    } else {
        if (!write_all(STDOUT_FILENO, formatted, fmtlen)) {
            fprintf(stderr, "zashfmt: write: %s\n", strerror(errno));
            rc = 2;
        }
    }

cleanup:
    free(formatted);
    free(src);
    return rc;
}

static void usage(void) {
    fprintf(
        stderr,
        "usage: zashfmt [-i spaces] [-ci] [-w | -l | -d] [-s] [file ...]\n");
}

int main(int argc, char **argv) {
    arg0 = "zashfmt";
    stack_init();
    fmt_opts opts = {.indent = 4};
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1] != '\0'; i++) {
        if (streq(argv[i], "--")) {
            i++;
            break;
        }
        if (streq(argv[i], "-h") || streq(argv[i], "--help")) {
            usage();
            return 0;
        }
        if (streq(argv[i], "-V") || streq(argv[i], "--version")) {
            printf("zashfmt %s\n", ZASH_VERSION);
            return 0;
        }
        if (streq(argv[i], "-i")) {
            if (++i >= argc) {
                usage();
                return 2;
            }
            long n = 0;
            if (!parse_long(argv[i], &n) || n < 0 || n > 16) {
                fprintf(stderr, "zashfmt: invalid indent: %s\n", argv[i]);
                return 2;
            }
            opts.indent = (int)n;
        } else if (streq(argv[i], "-ci")) {
            opts.case_indent = true;
        } else if (streq(argv[i], "-w")) {
            opts.write_files = true;
        } else if (streq(argv[i], "-l")) {
            opts.list_diff = true;
        } else if (streq(argv[i], "-d")) {
            opts.check_diff = true;
        } else if (streq(argv[i], "-s")) {
            opts.skip_syntax = true;
        } else {
            fprintf(stderr, "zashfmt: unknown option: %s\n", argv[i]);
            usage();
            return 2;
        }
    }

    stack_init();
    bool any_diff = false;
    int rc = 0;
    if (i >= argc) {
        rc = process_file(nullptr, &opts, &any_diff);
    } else {
        for (; i < argc; i++) {
            int r = process_file(argv[i], &opts, &any_diff);
            if (r > rc)
                rc = r;
        }
    }

    if (rc == 0 && opts.check_diff && any_diff)
        return 1;
    return rc;
}
#endif
