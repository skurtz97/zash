/**
 * @file input.c
 * @brief The stack of input sources the parser reads from.
 */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "shell.h"

#include "charset.h"
#include "exec.h"
#include "interact.h"
#include "parser.h"
#include "sys.h"
#include "var.h"

/**
 * @brief Size of the read buffer of a file or terminal input.
 */
static constexpr size_t INPUT_BUFSZ = 4096;

input_src *input;
int prompt_state;

/**
 * @brief Push a file descriptor as the current input.
 *
 * When commands come from standard input, the commands themselves may
 * read standard input too, so the shell must not consume more than it has
 * parsed.  A seekable stdin is read in blocks and the read-ahead is given
 * back with lseek() before each command runs. A pipe is read one byte at
 * a time. A terminal already delivers one line per read().
 *
 * @param fd       Descriptor to read commands from.
 * @param is_stdin Whether `fd` is shared with the commands being run.
 */
void input_push_fd(int fd, bool is_stdin) {
    input_src *in = xmalloc(sizeof *in);
    *in = (input_src){.prev = input, .fd = fd, .lineno = 1};
    in->buf = xmalloc(INPUT_BUFSZ);
    in->p = in->end = in->buf;
    /*
     * z/OS: read a script in whatever character set it is in.  Not for
     * stdin, whose conversion state the commands being run would share.
     * An ASCII build needs it for its own scripts; an EBCDIC build reads
     * IBM-1047 as it stands, and must not be handed a converted copy.
     */
    if (SYS_MVS && !is_stdin)
        sys_input_cvt(fd);
    if (is_stdin) {
        if (isatty(fd))
            in->tty = true; /* first: a z/OS terminal also answers lseek() */
        else if (lseek(fd, 0, SEEK_CUR) != (off_t)-1)
            in->seekable = true;
        else
            in->bytewise = true;
    }
    input = in;
}

/**
 * @brief Push a string as the current input.
 * @param s   The text. It must outlive the input.
 * @param len Its length.
 */
void input_push_string(const char *s, size_t len) {
    input_src *in = xmalloc(sizeof *in);
    *in = (input_src){.prev = input, .fd = -1};
    in->lineno = input ? input->lineno : 1;
    in->p = s;
    in->end = s + len;
    input = in;
}

/**
 * @brief Aliases whose text ran out in the middle of a word.
 *
 * `alias echo=echo` must not recurse, but the lexer pops the alias's input
 * as soon as it reads past the end of `echo`, before the parser asks
 * whether that word is an alias in its turn.  So an alias whose text ends
 * in a non-blank stays in use until the next token begins, as dash's
 * end-of-alias marker keeps it.  An alias pushed meanwhile keeps the
 * entries beneath it (spent_mark) for as long as its own text is read:
 * with `alias a=b b=a`, the `a` that ends the text of `b` is still inside
 * the expansion of `a`.  Entries are compared, never dereferenced, so an
 * alias removed in the meantime does no harm.
 */
static const alias **spent;
static size_t nspent, spent_cap;

/**
 * @brief Forget the aliases that ended before the token about to be read,
 * except those still underneath an alias input.
 */
void input_alias_new_token(void) {
    for (const input_src *in = input; in; in = in->prev) {
        if (in->alias) {
            nspent = in->spent_mark;
            return;
        }
    }
    nspent = 0;
}

/**
 * @brief Is this alias's text still being read?
 * @param a The alias.
 * @return true while some input source is reading it.
 */
bool input_alias_active(const alias *a) {
    for (const input_src *in = input; in; in = in->prev) {
        if (in->alias == a)
            return true;
    }
    for (size_t i = 0; i < nspent; i++) {
        if (spent[i] == a)
            return true;
    }
    return false;
}

/**
 * @brief Push the text of an alias as input.
 *
 * The input removes itself when it runs out (see input_fill()), so the
 * lexer carries straight on with whatever followed the alias name.  The
 * text is copied: the alias itself may be redefined or removed while it
 * is being read.
 *
 * @param a The alias.
 */
void input_push_alias(alias *a) {
    size_t n = strlen(a->value);
    input_push_string(a->value, n);
    input_src *in = input;
    /* The input owns a copy: this very command line may redefine or remove
     * the alias while its text is still being read. */
    in->buf = xmalloc(n + 1);
    memcpy(in->buf, a->value, n + 1);
    in->p = in->buf;
    in->end = in->buf + n;
    in->autopop = true;
    in->alias = a;
    in->spent_mark = nspent;
}

/**
 * @brief Push text back so that the lexer reads it again.
 *
 * Used when a construct turns out not to be what it looked like.  Line
 * counting done while re-reading carries over to the input underneath.
 *
 * @param s   Text, which must outlive the parse (parse-arena memory).
 * @param len Length of `s`.
 */
void input_push_back(const char *s, size_t len) {
    input_push_string(s, len);
    input->autopop = true;
}

/**
 * @brief Remove the current input, closing a script file the shell opened.
 */
void input_pop(void) {
    input_src *in = input;
    input = in->prev;
    if (!in->alias && in->autopop && input)
        input->lineno = in->lineno;
    if (in->fd > 2) /* a script or dot file we opened */
        close(in->fd);
    free(in->buf);
    free(in);
}

/**
 * @brief In a forked subshell: close the script and dot files being read.
 *
 * The child runs a command already parsed and never reads them again; the
 * parent's offset is not moved by the close.  Holding them would keep a
 * descriptor at SYS_NFD or above open in every subshell, and z/OS refuses
 * `ulimit -n` below an open descriptor.  Their unread buffer stays, so a
 * pop still works; the end of it is the end of the input.
 */
void input_close_fds(void) {
    for (input_src *in = input; in; in = in->prev) {
        if (in->fd > 2) {
            close(in->fd);
            in->fd = -1;
            in->eof = true;
        }
    }
}

/**
 * @brief Pop inputs until `to` is current again (after an error).
 */
void input_unwind(input_src *to) {
    while (input != to)
        input_pop();
}

/**
 * @brief Refill the current input. Called by pgetc() when its buffer is empty.
 * @return The next character, or PEOF at end of input.
 */
int input_fill(void) {
    input_src *in = input;
    if (in->autopop) {
        /* Alias or pushed-back text has run out: carry on underneath. */
        if (in->alias) {
            /* POSIX: a value ending in a blank lets the next word be
             * expanded too.  The text read decides, not the alias it came
             * from, which may have been replaced by now. */
            char last = in->end > in->buf ? in->end[-1] : '\0';
            alias_ended_blank = last == ' ' || last == '\t';
            if (!alias_ended_blank) {
                if (nspent == spent_cap) {
                    spent_cap = spent_cap ? 2 * spent_cap : 8;
                    spent = xrealloc(spent, spent_cap * sizeof *spent);
                }
                spent[nspent++] = in->alias;
            }
        }
        input_pop();
        return pgetc();
    }
    if (in->fd < 0 || in->eof)
        return PEOF;
    if (in->tty && opt.interactive) {
        /* The one branch scripts share with the interactive layer. */
        if (!interact_read(in)) {
            in->eof = true;
            return PEOF;
        }
        if (opt.verbose) {
            out_write(&out2, in->buf, (size_t)(in->end - in->buf));
            out_flush(&out2);
        }
        return (unsigned char)*in->p++;
    }
    ssize_t n;
    read_sync(); /* `sh <script` whose script reads its stdin, say */
    for (;;) {
        while ((n = read(in->fd, in->buf, in->bytewise ? 1 : INPUT_BUFSZ)) <
               0) {
            if (errno != EINTR)
                break;
            trap_poll();
        }
        if (n < 0) {
            /* A read error is not the end of the input.  At the outermost
             * level nothing can recover from it, so the shell fails. */
            if (!in->prev)
                sh_error("cannot read input: %s", strerror(errno));
            sh_warn("cannot read input: %s", strerror(errno));
        }
        if (n <= 0) {
            in->eof = true;
            return PEOF;
        }
        /* NUL bytes in a script are dropped, as dash and FreeBSD sh drop
         * them: no word can hold one.  Not from a seekable stdin, whose
         * read-ahead input_sync() measures in bytes read. */
        char *nul = in->seekable ? nullptr : memchr(in->buf, '\0', (size_t)n);
        if (!nul)
            break;
        char *w = nul;
        for (const char *r = nul; r < in->buf + n; r++) {
            if (*r)
                *w++ = *r;
        }
        n = w - in->buf;
        if (n > 0)
            break;
    }
    if (opt.verbose) {
        out_write(&out2, in->buf, (size_t)n);
        out_flush(&out2);
    }
    in->p = in->buf;
    in->end = in->buf + n;
    return (unsigned char)*in->p++;
}

/**
 * @brief Give unparsed read-ahead back to a seekable stdin, so that the command
 * about to run reads from where the parser stopped.
 */
void input_sync(void) {
    input_src *in = input;
    if (in->seekable && in->p < in->end &&
        lseek(in->fd, -(off_t)(in->end - in->p), SEEK_CUR) != (off_t)-1)
        in->end = in->p;
}

/**
 * @brief After an error at the prompt, drop the rest of the typed line.
 */
void input_discard_line(void) {
    if (input->tty)
        input->p = input->end;
}

/**
 * @brief Is nothing but blanks left in the string being read?
 *
 * Used to spot the last command of `sh -c`, which may replace the shell
 * with exec.
 */
bool input_at_end(void) {
    for (const input_src *in = input; in; in = in->prev) {
        if (in->fd >= 0)
            return false;
        for (const char *p = in->p; p < in->end; p++) {
            if (*p != ' ' && *p != '\t' && *p != '\n')
                return false;
        }
        if (!in->autopop)
            break;
    }
    return true;
}
