/**
 * @file interact.h
 * @brief The interactive layer: prompts, line editing, history and
 *        completion.
 *
 * None of this is reached by a script.  The only hook on the path that
 * scripts share is one test in input_fill() ("is this input a terminal in
 * an interactive shell?").
 */
#ifndef ZASH_INTERACT_H
#define ZASH_INTERACT_H

#include "parser.h"

/* ---- interact.c ------------------------------------------------------ */

UNITY_STATIC size_t term_cols(void);
UNITY_STATIC size_t term_rows(void);
UNITY_STATIC void interact_init(void);
UNITY_STATIC void interact_exit(void);
bool interact_read(input_src *in);
UNITY_STATIC bool interact_refuse_eof(void);

/* ---- history.c ------------------------------------------------------- */

UNITY_STATIC void hist_init(void);
UNITY_STATIC void hist_add(const char *line, size_t len, bool append);
UNITY_STATIC int hist_count(void);
UNITY_STATIC const char *hist_entry(int index);
UNITY_STATIC void hist_save(void);
[[nodiscard]] UNITY_STATIC char *hist_edit_line(const char *line, size_t len);
UNITY_STATIC int hist_expand(const char *line, size_t len, strbuf *out);

/* ---- the line editor (edit_builtin.c) -------------------------------- */

/*
 * edit_usable() says whether lines can be edited on this terminal;
 * edit_readline() reads one line and returns it without its newline, in
 * storage it owns, or nullptr at end of input.  edit_typeahead() says
 * whether keys meant for the next line were waiting when it returned.
 */
UNITY_STATIC bool edit_usable(void);
UNITY_STATIC bool edit_typeahead(void);
[[nodiscard]] UNITY_STATIC char *edit_readline(const char *prompt, size_t *len);

/*
 * `bind`, in the notation of the BSD shells: edit_bind() records one
 * "keys=action" word, reporting the problem itself and returning -1;
 * edit_bind_list() prints the action names, one per line.
 */
[[nodiscard]] UNITY_STATIC int edit_bind(const char *spec);
UNITY_STATIC void edit_bind_list(void);

/* ---- complete.c ------------------------------------------------------ */

/** @brief The result of asking what could complete a word. */
typedef struct completion {
    char **list;    /**< Candidate replacements for the word, sorted. */
    int count;      /**< Number of candidates. */
    size_t start;   /**< Offset in the line where the word begins. */
    bool quoted;    /**< The word began inside quotes: insert text as is. */
    char quote;     /**< That quote character, to close a final candidate. */
    bool mvs;       /**< Data set candidates: a final candidate is one that
                         does not end in `.` or `(`. */
    bool truncated; /**< Catalog search hit the single-call work-area limit. */
} completion;

UNITY_STATIC const char *expand_quietly(const char *raw, bool escapes);

/**
 * @brief Length of the terminal control sequence at s, which is ESC.
 * @param s Text starting with the escape character.
 * @return Bytes in the sequence; control sequences in a prompt are for
 *         the terminal, not for the screen, so they take no columns.
 */
UNITY_STATIC size_t esc_seq_len(const char *s);
UNITY_STATIC void complete_line(const char *line, size_t cursor, completion *c);
UNITY_STATIC void complete_free(completion *c);
UNITY_STATIC void complete_cache_clear(void);
UNITY_STATIC int builtin_complete(int argc, char **argv);
/**
 * @brief A completion candidate, escaped for insertion into the line.
 *
 * The editors insert the text they are given as it is, so the quoting
 * the word needs has to be added here.
 *
 * @param s      The candidate.
 * @param n      Bytes of it to use.
 * @param quoted The word began inside quotes: insert it as it is.
 * @return The text to insert, for free().
 */
UNITY_STATIC char *complete_escaped(const char *s, size_t n, bool quoted);
/**
 * @brief One screenful of candidates in ls-style column-major order.
 *
 * Columns run top-to-bottom, then left-to-right across the terminal.
 * Repeated Tab presses pass the previous end offset to page through the
 * cached list without re-querying the catalog or filesystem.
 *
 * @param c         The candidates.
 * @param cols      Terminal width.
 * @param rows      Terminal height.
 * @param offset    First candidate index to show on this page.
 * @param shown_out Receives the number of candidates printed on this page
 *                  (may be nullptr).
 * @return Text starting and ending with a newline, for free().
 */
UNITY_STATIC char *complete_listing_page(const completion *c, size_t cols,
                                         size_t rows, size_t offset,
                                         size_t *shown_out);

#endif
