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

/* ---- minimal shell-core hooks for parser.c / input.c / util.c -------- */

options opt;
const char *arg0 = "zashfmt";
int cur_lineno;
redirsave *redir_top;
varscope *var_scope;

void arith_unwind(void) {
}
void redir_unwind(redirsave *to) {
    (void)to;
}
void scope_unwind(varscope *to) {
    (void)to;
}
void trap_poll(void) {
}
bool interact_read(input_src *in) {
    (void)in;
    return false;
}
const char *var_get(const char *name) {
    (void)name;
    return nullptr;
}
char *path_search(const char *name, const char *path, bool executable) {
    (void)name;
    (void)path;
    (void)executable;
    return nullptr;
}
[[noreturn]] void exit_shell(int status) {
    flush_all();
    exit(status);
}
#ifndef __MVS__
size_t sys_stack_size(void);
size_t sys_stack_size(void) {
    return 0;
}
#endif

/* ---- formatter options and limits ------------------------------------ */

/** @brief Maximum nesting depth of compound blocks tracked by zashfmt. */
static constexpr size_t BLK_MAX = 128;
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

/** @brief Persistent multi-line quote state. */
typedef enum quote_state : uint8_t {
    QS_NONE,
    QS_SQUOTE, /**< inside '...' */
    QS_DQUOTE, /**< inside "..." */
    QS_ANSI,   /**< inside $'...' */
} quote_state;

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
    quote_state qs;
    blk_kind stack[BLK_MAX];
    size_t depth;
    hdoc_entry hdocs[HDOC_MAX];
    size_t hdoc_head;
    size_t hdoc_tail;
    bool in_hdoc;
    bool cont; /**< previous line ended with \, |, &&, or || */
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

/* ---- block stack helpers --------------------------------------------- */

static void blk_push(fmt_state *st, blk_kind k) {
    if (st->depth < BLK_MAX)
        st->stack[st->depth++] = k;
}

static bool blk_top_is(const fmt_state *st, blk_kind k) {
    return st->depth > 0 && st->stack[st->depth - 1] == k;
}

static void blk_pop_matching(fmt_state *st, blk_kind k) {
    for (size_t i = st->depth; i > 0; i--) {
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
 * @brief Skip a balanced `$(...)`, `$((...))`, or `${...}` expansion on one
 *        line, updating @p p in place.
 */
static size_t skip_dollar_group(const char *s, size_t len, size_t i, char open,
                                char close) {
    int depth = 1;
    i++; /* past open */
    while (i < len && depth > 0) {
        char c = s[i];
        if (c == '\\' && i + 1 < len) {
            i += 2;
            continue;
        }
        if (c == '\'') {
            i++;
            while (i < len && s[i] != '\'')
                i++;
            if (i < len)
                i++;
            continue;
        }
        if (c == '"') {
            i++;
            while (i < len && s[i] != '"') {
                if (s[i] == '\\' && i + 1 < len)
                    i++;
                i++;
            }
            if (i < len)
                i++;
            continue;
        }
        if (c == open)
            depth++;
        else if (c == close)
            depth--;
        i++;
    }
    return i;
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
 * @brief Scan a trimmed code line to update quote state, here-doc queue,
 *        block stack, and trailing line-continuation state.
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
    bool cmd_pos = !st->cont;
    bool first_tok = true;
    bool in_case_hdr = false;
    bool trailing_cont = false;
    bool past_case_pat = !case_arm_opened;

    for (size_t i = 0; i < len;) {
        char c = s[i];

        if (st->qs == QS_SQUOTE) {
            if (c == '\'')
                st->qs = QS_NONE;
            i++;
            continue;
        }
        if (st->qs == QS_ANSI) {
            if (c == '\\' && i + 1 < len) {
                i += 2;
                continue;
            }
            if (c == '\'')
                st->qs = QS_NONE;
            i++;
            continue;
        }
        if (st->qs == QS_DQUOTE) {
            if (c == '\\' && i + 1 < len) {
                i += 2;
                continue;
            }
            if (c == '$' && i + 1 < len && s[i + 1] == '(') {
                i = skip_dollar_group(s, len, i + 1, '(', ')');
                continue;
            }
            if (c == '$' && i + 1 < len && s[i + 1] == '{') {
                i = skip_dollar_group(s, len, i + 1, '{', '}');
                continue;
            }
            if (c == '"')
                st->qs = QS_NONE;
            i++;
            continue;
        }

        if (c == ' ' || c == '\t') {
            i++;
            continue;
        }
        if (c == '#' && (i == 0 || is_word_sep(s[i - 1])))
            break; /* rest of line is comment */

        if (c == '\\') {
            if (i + 1 == len) {
                trailing_cont = true;
                break;
            }
            i += 2;
            cmd_pos = false;
            trailing_cont = false;
            continue;
        }

        if (c == '\'') {
            st->qs = QS_SQUOTE;
            cmd_pos = false;
            trailing_cont = false;
            i++;
            continue;
        }
        if (c == '"') {
            st->qs = QS_DQUOTE;
            cmd_pos = false;
            trailing_cont = false;
            i++;
            continue;
        }
        if (c == '$' && i + 1 < len && s[i + 1] == '\'') {
            st->qs = QS_ANSI;
            cmd_pos = false;
            trailing_cont = false;
            i += 2;
            continue;
        }
        if (c == '$' && i + 1 < len && s[i + 1] == '(') {
            i = skip_dollar_group(s, len, i + 1, '(', ')');
            cmd_pos = false;
            trailing_cont = false;
            continue;
        }
        if (c == '$' && i + 1 < len && s[i + 1] == '{') {
            i = skip_dollar_group(s, len, i + 1, '{', '}');
            cmd_pos = false;
            trailing_cont = false;
            continue;
        }
        if (c == '`') {
            i++;
            while (i < len && s[i] != '`') {
                if (s[i] == '\\' && i + 1 < len)
                    i++;
                i++;
            }
            if (i < len)
                i++;
            cmd_pos = false;
            trailing_cont = false;
            continue;
        }

        /* Here-document redirection `<<` or `<<-` (not `<<<`). */
        if (c == '<' && i + 1 < len && s[i + 1] == '<' &&
            !(i + 2 < len && s[i + 2] == '<')) {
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
            if (cmd_pos && !(i + 1 < len && s[i + 1] == '(')) {
                blk_push(st, BK_SUBSHELL);
                cmd_pos = true;
            } else {
                cmd_pos = false;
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
            } else if (!(first_tok && skip_first_clos) &&
                       blk_top_is(st, BK_SUBSHELL)) {
                st->depth--;
                cmd_pos = false;
            } else {
                cmd_pos = false;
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

    fmt_state st = {.qs = QS_NONE};
    size_t pos = 0;
    size_t lineno = 0;

    while (pos < len) {
        lineno++;
        size_t line_start = pos;
        while (pos < len && src[pos] != '\n')
            pos++;
        size_t line_len = pos - line_start;
        if (pos < len && src[pos] == '\n')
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

        /* 2. Continuing inside a multi-line string literal: emit verbatim. */
        if (st.qs != QS_NONE) {
            if (st.pending_blank) {
                sb_putc(&out, '\n');
                st.pending_blank = false;
            }
            sb_put(&out, line, line_len);
            sb_putc(&out, '\n');
            st.saw_content = true;
            scan_line(&st, line, line_len, false, false);
            if (st.qs == QS_NONE && st.hdoc_head < st.hdoc_tail)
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
            continue;
        }

        if (st.pending_blank) {
            sb_putc(&out, '\n');
            st.pending_blank = false;
        }
        st.saw_content = true;

        /* 4. Comment lines (preserve shebang at column 0). */
        if (trim[0] == '#') {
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
            if (blk_top_is(&st, BK_SUBSHELL)) {
                st.depth--;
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
        put_indent(&out, lvl, opts);
        sb_put(&out, trim, tlen);
        sb_putc(&out, '\n');

        if (case_arm_opened)
            blk_push(&st, BK_CASE_ARM);

        scan_line(&st, trim, tlen, skip_first_clos, case_arm_opened);

        if (st.qs == QS_NONE && st.hdoc_head < st.hdoc_tail)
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

/**
 * @brief Read all bytes from an open descriptor into a heap buffer.
 * @param fd      Open descriptor.
 * @param out_len Receives byte count.
 * @return Heap-allocated NUL-terminated buffer, or nullptr on error.
 */
[[nodiscard]] static char *read_all(int fd, size_t *out_len) {
    size_t cap = 4096;
    size_t len = 0;
    char *buf = xmalloc(cap);
    for (;;) {
        if (len + 1 >= cap) {
            size_t next;
            if (zash_ckd_mul(&next, cap, 2) || next > FMT_FILE_MAX + 1) {
                free(buf);
                errno = EFBIG;
                return nullptr;
            }
            cap = next;
            buf = xrealloc(buf, cap);
        }
        ssize_t n = read(fd, buf + len, cap - len - 1);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            free(buf);
            return nullptr;
        }
        if (n == 0)
            break;
        len += (size_t)n;
        if (len > FMT_FILE_MAX) {
            free(buf);
            errno = EFBIG;
            return nullptr;
        }
    }
    buf[len] = '\0';
    *out_len = len;
    return buf;
}

/** @brief Write all @p len bytes to @p fd, handling short writes and EINTR. */
[[nodiscard]] static bool write_all(int fd, const char *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, buf + off, len - off);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        off += (size_t)n;
    }
    return true;
}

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
    if (zash_ckd_add(&tlen, plen, sizeof suffix)) {
        errno = ENAMETOOLONG;
        return false;
    }
    char *tmp = xmalloc(tlen);
    memcpy(tmp, path, plen);
    memcpy(tmp + plen, suffix, sizeof suffix);

    int fd = mkstemp(tmp);
    if (fd < 0) {
        free(tmp);
        return false;
    }

    bool ok = write_all(fd, data, len) && fchmod(fd, st.st_mode & 07777) == 0;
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
    free(tmp);
    return ok;
}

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

/** @brief Format one file (or stdin when @p path is nullptr or "-"). */
[[nodiscard]] static int process_file(const char *path, const fmt_opts *opts,
                                      bool *any_diff) {
    bool is_stdin = !path || strcmp(path, "-") == 0;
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

    size_t srclen = 0;
    char *src = read_all(fd, &srclen);
    if (!is_stdin)
        close(fd);
    if (!src) {
        fprintf(stderr, "zashfmt: %s: %s\n", label, strerror(errno));
        return 2;
    }

    if (!opts->skip_syntax && !check_syntax(src, srclen, label)) {
        free(src);
        return 2;
    }

    size_t fmtlen = 0;
    char *formatted = format_script(src, srclen, opts, &fmtlen);
    bool differs = (fmtlen != srclen || memcmp(formatted, src, fmtlen) != 0);
    if (differs)
        *any_diff = true;

    int rc = 0;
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
    stack_init();
    fmt_opts opts = {.indent = 4};
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1] != '\0'; i++) {
        if (strcmp(argv[i], "--") == 0) {
            i++;
            break;
        }
        if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            usage();
            return 0;
        }
        if (strcmp(argv[i], "-V") == 0 || strcmp(argv[i], "--version") == 0) {
            printf("zashfmt %s\n", ZASH_VERSION);
            return 0;
        }
        if (strcmp(argv[i], "-i") == 0) {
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
        } else if (strcmp(argv[i], "-ci") == 0) {
            opts.case_indent = true;
        } else if (strcmp(argv[i], "-w") == 0) {
            opts.write_files = true;
        } else if (strcmp(argv[i], "-l") == 0) {
            opts.list_diff = true;
        } else if (strcmp(argv[i], "-d") == 0) {
            opts.check_diff = true;
        } else if (strcmp(argv[i], "-s") == 0) {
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
