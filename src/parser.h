/**
 * @file parser.h
 * @brief Input sources, the parser's interface, and aliases.
 */
#ifndef ZASH_PARSER_H
#define ZASH_PARSER_H

#include "ast.h"

/**
 * @brief End of input, as returned by pgetc().
 */
static constexpr int PEOF = -1;

/* Defined below; an input can be the text of an alias. */
typedef struct alias alias;

/**
 * @brief One source of shell text: a file descriptor or a string.
 *
 * Sources form a stack. The parser reads from the top one.
 */
typedef struct input_src {
    struct input_src *prev;
    const char *p;
    const char *end;
    char *buf; /**< read buffer for fd inputs */
    int fd;    /**< -1 for string inputs */
    int lineno;
    bool eof;
    bool bytewise; /**< unseekable stdin: never read ahead */
    bool seekable; /**< seekable stdin: give back read-ahead before commands */
    bool tty;      /**< print prompts */
    bool autopop;  /**< string input that vanishes when it runs out */
    alias *alias;  /**< the alias whose text this is, if any */
    size_t spent_mark; /**< alias input: input_alias_spent count when pushed */
} input_src;

/* ---- aliases (alias.c) ----------------------------------------------- */

/**
 * @brief An alias.
 */
typedef struct alias {
    struct alias *next;
    char *name;
    char *value;
    bool tracked;  /**< `alias -t`: cached PATH lookup */
    bool exported; /**< `alias -x`: exported alias attribute */
} alias;

extern int alias_count;         /**< number of aliases defined */
extern unsigned long alias_gen; /**< changes whenever an alias does */
extern bool alias_ended_blank;  /**< see next_token() in parser.c */
alias *alias_find(const char *name);
UNITY_STATIC alias *alias_set(const char *name, const char *value);
UNITY_STATIC void alias_each(void (*fn)(const char *name, void *arg),
                             void *arg);
void input_push_alias(alias *a);
bool input_alias_active(const alias *a);
void input_alias_new_token(void);
void input_push_back(const char *s, size_t len);

extern input_src *input;
extern int prompt_state; /**< 0: none, 1: PS1 next, 2: PS2 next */

void input_push_fd(int fd, bool is_stdin);
void input_push_string(const char *s, size_t len);
void input_pop(void);
UNITY_STATIC void input_close_fds(void);
void input_unwind(input_src *to);
int input_fill(void);
UNITY_STATIC void input_sync(void);
UNITY_STATIC void input_discard_line(void);
UNITY_STATIC bool input_at_end(void);

/**
 * @brief Read the next character of input.
 *
 * The common case is one compare and one load. input_fill() handles the
 * rest.
 */
static inline int pgetc(void) {
    return input->p < input->end ? (unsigned char)*input->p++ : input_fill();
}

/*
 * Parse one complete command line into `a`.  Returns nullptr for a blank line;
 * sets *eof when the input is exhausted.
 */
node *parse_command(arena *a, bool *eof);
void parser_reset(void);
UNITY_STATIC wpart *parse_text_parts(arena *a, const char *s, size_t len);
UNITY_STATIC bool parser_is_keyword(const char *s);

/**
 * @brief Room for a snapshot of the parser's state. See parser_save().
 */
static constexpr size_t PARSER_STATE_SIZE = 96;
UNITY_STATIC void parser_save(void *state);
UNITY_STATIC void parser_restore(const void *state);

/**
 * @brief What the parser tells zashcheck about that leaves no trace in the
 *        tree.
 *
 * zashcheck builds parser.c with ZASH_CHECK defined and implements
 * parser_note(); in zash PARSER_NOTE() is empty and costs nothing.
 */
typedef enum parse_note : uint8_t {
    NOTE_ANSI_QUOTE, /**< `$'...'`, decoded as it is read */
} parse_note;

#ifdef ZASH_CHECK
void parser_note(parse_note what, int lineno);
#define PARSER_NOTE(what) parser_note((what), input->lineno)
#else
#define PARSER_NOTE(what) ((void)0)
#endif

#endif
