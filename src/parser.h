/*
 * parser.h: input sources and the parser.
 */
#ifndef ZASH_PARSER_H
#define ZASH_PARSER_H

#include "ast.h"

#define PEOF (-1)

struct input {
    struct input *prev;
    const char *p;
    const char *end;
    char *buf; /* read buffer for fd inputs */
    int fd;    /* -1 for string inputs */
    int lineno;
    bool eof;
    bool bytewise; /* unseekable stdin: never read ahead */
    bool seekable; /* seekable stdin: give back read-ahead before commands */
    bool tty;      /* print prompts */
};

extern struct input *input;
extern int prompt_state; /* 0: none, 1: PS1 next, 2: PS2 next */

void input_push_fd(int fd, bool is_stdin);
void input_push_string(const char *s, size_t len);
void input_pop(void);
void input_unwind(struct input *to);
int input_fill(void);
void input_sync(void);
void input_discard_line(void);
bool input_at_end(void);

static inline int pgetc(void) {
    return input->p < input->end ? (unsigned char)*input->p++ : input_fill();
}

/*
 * Parse one complete command line into `a`.  Returns nullptr for a blank line;
 * sets *eof when the input is exhausted.
 */
struct node *parse_command(struct arena *a, bool *eof);
void parser_reset(void);

#endif
