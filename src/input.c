/*
 * input.c: the stack of input sources the parser reads from.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "exec.h"
#include "parser.h"
#include "var.h"

constexpr size_t INPUT_BUFSZ = 4096;

struct input *input;
int prompt_state;

/*
 * When commands come from standard input, the commands themselves may read
 * standard input too, so the shell must not consume more than it has
 * parsed.  A seekable stdin is read in blocks and the read-ahead is given
 * back with lseek() before each command runs; a pipe is read one byte at a
 * time; a terminal already delivers one line per read().
 */
void input_push_fd(int fd, bool is_stdin) {
    struct input *in = xmalloc(sizeof *in);
    *in = (struct input){.prev = input, .fd = fd, .lineno = 1};
    in->buf = xmalloc(INPUT_BUFSZ);
    in->p = in->end = in->buf;
    if (is_stdin) {
        if (lseek(fd, 0, SEEK_CUR) != (off_t)-1)
            in->seekable = true;
        else if (isatty(fd))
            in->tty = true;
        else
            in->bytewise = true;
    }
    input = in;
}

void input_push_string(const char *s, size_t len) {
    struct input *in = xmalloc(sizeof *in);
    *in = (struct input){.prev = input, .fd = -1};
    in->lineno = input ? input->lineno : 1;
    in->p = s;
    in->end = s + len;
    input = in;
}

void input_pop(void) {
    struct input *in = input;
    input = in->prev;
    if (in->fd > 2) /* a script or dot file we opened */
        close(in->fd);
    free(in->buf);
    free(in);
}

void input_unwind(struct input *to) {
    while (input != to)
        input_pop();
}

static void print_prompt(void) {
    const char *ps = var_get(prompt_state == 1 ? "PS1" : "PS2");
    if (ps) {
        out_puts(&out2, ps);
        out_flush(&out2);
    }
    prompt_state = 2;
}

int input_fill(void) {
    struct input *in = input;
    if (in->fd < 0 || in->eof)
        return PEOF;
    if (in->tty && opt.interactive && prompt_state)
        print_prompt();
    ssize_t n;
    while ((n = read(in->fd, in->buf, in->bytewise ? 1 : INPUT_BUFSZ)) < 0) {
        if (errno != EINTR)
            break;
        trap_poll();
    }
    if (n <= 0) {
        in->eof = true;
        return PEOF;
    }
    if (opt.verbose) {
        out_write(&out2, in->buf, (size_t)n);
        out_flush(&out2);
    }
    in->p = in->buf;
    in->end = in->buf + n;
    return (unsigned char)*in->p++;
}

/* Give unparsed read-ahead back to a seekable stdin. */
void input_sync(void) {
    struct input *in = input;
    if (in->seekable && in->p < in->end) {
        if (lseek(in->fd, -(off_t)(in->end - in->p), SEEK_CUR) != (off_t)-1)
            in->end = in->p;
    }
}

/* After an error at the prompt, drop the rest of the typed line. */
void input_discard_line(void) {
    if (input->tty)
        input->p = input->end;
}

/* True when a string input holds nothing more than trailing blanks. */
bool input_at_end(void) {
    if (input->fd >= 0)
        return false;
    for (const char *p = input->p; p < input->end; p++) {
        if (*p != ' ' && *p != '\t' && *p != '\n')
            return false;
    }
    return true;
}
