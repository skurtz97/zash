/**
 * @file interact.c
 * @brief Reading commands from a terminal: prompts and line input.
 *
 * input_fill() calls interact_read() when the input is a terminal and the
 * shell is interactive.  It reports finished background jobs, expands and
 * shows the prompt, reads a line (through the line editor when one of the
 * editing options is on and the terminal can do it) and records the line
 * in the history.
 */
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "charset.h"
#include "exec.h"
#include "var.h"
#include "expand.h"
#include "interact.h"
#include "sys.h"

/**
 * @brief Width of the terminal.
 * @return Columns, or 80 if the terminal will not say.
 */
UNITY_STATIC size_t term_cols(void) {
#ifdef TIOCGWINSZ
    struct winsize ws;
    if (ioctl(2, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0)
        return ws.ws_col;
#endif
    long n;
    const char *v = var_get("COLUMNS");
    return v && parse_long(v, &n) && n > 0 ? (size_t)n : 80;
}

/**
 * @brief Height of the terminal.
 * @return Rows, or 24 if the terminal will not say.
 */
UNITY_STATIC size_t term_rows(void) {
#ifdef TIOCGWINSZ
    struct winsize ws;
    if (ioctl(2, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 0)
        return ws.ws_row;
#endif
    long n;
    const char *v = var_get("LINES");
    return v && parse_long(v, &n) && n > 0 ? (size_t)n : 24;
}

/** @brief Size of the block read from a terminal without the editor. */
static constexpr size_t TTY_BUFSZ = 4096;

/**
 * @brief Append text that will be parsed as a here-document, protecting
 *        the characters that parsing would otherwise act on.
 * @param sb Destination.
 * @param s  Text to append literally.
 */
static void put_protected(strbuf *sb, const char *s) {
    for (; *s; s++) {
        if (*s == '$' || *s == '`' || *s == '\\')
            sb_putc(sb, '\\');
        sb_putc(sb, *s);
    }
}

/**
 * @brief Does this byte end a terminal control sequence?
 *
 * The final byte of a CSI sequence is a letter or one of the symbols
 * below; the parameters and intermediates that come first are digits
 * and punctuation.  Spelled as characters, not as a byte range, so the
 * EBCDIC build reads its own prompts the same way.
 *
 * @param c Candidate byte.
 * @return true if it ends the sequence.
 */
static bool esc_final(char c) {
    return isalpha((unsigned char)c) ||
           (c && strchr("@[\\]^_`{|}~", c) != nullptr);
}

/**
 * @brief Length of the terminal control sequence that starts at s.
 *
 * A prompt's sequences come from the terminal's terminfo entry, from
 * another shell's configuration, or from whatever a search turned up, so
 * every form is expected: CSI (`ESC [`, parameters and intermediates to
 * a final byte), OSC (`ESC ]`, to BEL or `ESC \` and used for titles and
 * hyperlinks), DCS and its relatives (to `ESC \`), and the two- and
 * three-byte escapes.  The three-byte ones matter: `tput sgr0` is
 * `ESC ( B ESC [ m`, and `ESC ( B` resets the character set back to
 * ASCII, so a prompt built with `$(tput ...)` contains it.  An
 * unfinished sequence runs to the end of the text.
 *
 * @param s Text starting with CH_ESC.
 * @return Number of bytes in the sequence, at least 1.
 */
UNITY_STATIC size_t esc_seq_len(const char *s) {
    size_t i = 1;
    if (!s[i])
        return i;
    if (s[i] == '[') { /* CSI */
        for (i++; s[i] && !esc_final(s[i]); i++)
            ;
        return s[i] ? i + 1 : i;
    }
    if (s[i] == ']' || s[i] == 'P' || s[i] == 'X' || s[i] == '^' ||
        s[i] == '_') { /* OSC, DCS, SOS, PM, APC: to ST */
        for (i++; s[i]; i++) {
            if (s[i] == '\a')
                return i + 1;
            if (s[i] == CH_ESC && s[i + 1] == '\\')
                return i + 2;
        }
        return i;
    }
    if (strchr(" !\"#$%&'()*+,-./", s[i])) { /* ESC ( B, ESC # 8, ... */
        for (i++; s[i] && !esc_final(s[i]); i++)
            ;
        return s[i] ? i + 1 : i;
    }
    return i + 1; /* ESC 7, ESC =, ESC > */
}

/**
 * @brief Replace the FreeBSD-style backslash escapes of a prompt string.
 *
 * | Escape | Becomes                                              |
 * |--------|------------------------------------------------------|
 * | `\h`   | host name up to the first dot                        |
 * | `\H`   | full host name                                       |
 * | `\u`   | user name                                            |
 * | `\w`   | working directory, with `$HOME` shown as `~`         |
 * | `\W`   | last component of the working directory              |
 * | `\$`   | `#` for the superuser, otherwise `$`                 |
 * | `\S`   | z/OS system name (elsewhere the short host name)     |
 * | `\n`   | a newline                                            |
 * | `\e`   | the escape character (for colour sequences)          |
 * | `\\`   | a backslash                                          |
 *
 * Other backslashes are left alone.  The result is still to be expanded
 * (see prompt_text()), so inserted values are protected against that.
 *
 * @param raw The prompt as set by the user.
 * @return The rewritten prompt, in scratch memory.
 */
static char *prompt_escapes(const char *raw) {
    strbuf sb;
    sb_init(&sb, &scratch);
    for (const char *p = raw; *p; p++) {
        if (*p != '\\' || !p[1]) {
            sb_putc(&sb, *p);
            continue;
        }
        char host[256];
        const char *pwd;
        const char *home;
        switch (*++p) {
        case 'h':
        case 'H':
            if (gethostname(host, sizeof host) < 0)
                host[0] = '\0';
            host[sizeof host - 1] = '\0';
            if (*p == 'h') {
                char *dot = strchr(host, '.');
                if (dot)
                    *dot = '\0';
            }
            put_protected(&sb, host);
            break;
        case 'u': {
            const char *user = var_get("USER");
            if (!user)
                user = var_get("LOGNAME");
            if (!user) {
                const struct passwd *pw = getpwuid(geteuid());
                user = pw ? pw->pw_name : "?";
            }
            put_protected(&sb, user);
            break;
        }
        case 'w':
        case 'W':
            pwd = var_get("PWD");
            if (!pwd)
                pwd = "?";
            home = var_get("HOME");
            if (*p == 'W') {
                const char *slash = strrchr(pwd, '/');
                put_protected(&sb, slash && slash[1] ? slash + 1 : pwd);
            } else if (home && *home) {
                size_t hlen = strlen(home);
                if (strlen(pwd) >= hlen && !memcmp(pwd, home, hlen) &&
                    (pwd[hlen] == '/' || !pwd[hlen])) {
                    sb_putc(&sb, '~');
                    put_protected(&sb, pwd + hlen);
                } else {
                    put_protected(&sb, pwd);
                }
            } else {
                put_protected(&sb, pwd);
            }
            break;
        case '$':
            sb_puts(&sb, geteuid() == 0 ? "#" : "\\$");
            break;
        case 'n':
            sb_putc(&sb, '\n');
            break;
        case 'S': { /* z/OS system name; elsewhere the short host name */
            const char *sys = SYS_MVS ? sys_info(SI_SYSNAME) : nullptr;
            if (!sys) {
                if (gethostname(host, sizeof host) < 0)
                    host[0] = '\0';
                host[sizeof host - 1] = '\0';
                char *dot = strchr(host, '.');
                if (dot)
                    *dot = '\0';
                sys = host;
            }
            put_protected(&sb, sys);
            break;
        }
        case 'e':
            sb_putc(&sb, CH_ESC);
            break;
        case '[': /* bash's "this part is not printed" markers: the width
                   * rule already skips control sequences, so drop them */
        case ']':
            break;
        case '\\':
            sb_puts(&sb, "\\\\");
            break;
        default:
            sb_putc(&sb, '\\');
            sb_putc(&sb, *p);
            break;
        }
    }
    return sb_cstr(&sb);
}

/**
 * @brief Produce the text of a prompt.
 *
 * The value of PS1 or PS2 goes through the backslash escapes above and
 * then through parameter expansion, command substitution and arithmetic
 * expansion, as POSIX specifies for PS1.
 *
 * A prompt is expanded from inside the lexer, possibly half way through
 * a command, so the parser's state is saved around the expansion. And an
 * error in the expansion must not come back as an error at the prompt
 * (which would prompt again, and fail again), so on error the raw value
 * is used.
 *
 * @param which 1 for PS1, 2 for PS2.
 * @return The prompt, in scratch memory.
 */
static const char *prompt_text(int which) {
    const char *raw = var_get(which == 1 ? "PS1" : "PS2");
    if (!raw)
        return "";
    if (!strpbrk(raw, "$`\\"))
        return raw; /* nothing to expand: the usual "$ " */
    return expand_quietly(raw, true);
}

/**
 * @brief Expand text as a double-quoted word, with errors contained.
 *
 * Used for prompts and for `ENV`.  An expansion error (`${x?}`, a bad
 * substitution) prints its message and the text is used unexpanded. It
 * never unwinds into the caller, and `$?` is preserved.
 *
 * @param raw     The text.
 * @param escapes Process prompt backslash escapes first.
 * @return The expansion, in scratch memory, or `raw` on error.
 */
UNITY_STATIC const char *expand_quietly(const char *raw, bool escapes) {
    alignas(max_align_t) char pstate[PARSER_STATE_SIZE];
    jmploc jl;
    jmploc *prev = exc_handler;
    arena *volatile pa = arena_new();
    const char *volatile result = raw;
    int saved_status = exitstatus;

    /* The text may be a variable's, and its expansion may assign to it. */
    result = raw = arena_strndup(&scratch, raw, strlen(raw));
    parser_save(pstate);
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        const char *text = escapes ? prompt_escapes(raw) : raw;
        result = expand_string(parse_text_parts(pa, text, strlen(text)), 0);
    }
    exc_handler = prev;
    parser_restore(pstate);
    arena_unref(pa);
    exitstatus = saved_status;
    return result;
}

/**
 * @brief Is a complete line already waiting on the terminal?
 *
 * In canonical mode, POLLIN is only ready when a complete line terminated
 * by newline or EOF is already buffered and echoed by the terminal driver;
 * uncommitted partial keystrokes do not trigger POLLIN on Linux or z/OS.
 */
static bool tty_line_queued(int fd) {
    struct pollfd pfd = {.fd = fd, .events = POLLIN};
    return poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN) != 0;
}

/**
 * @brief Read a line from the terminal with a plain read().
 *
 * Used when line editing is off, the terminal cannot support it, or a
 * complete line is already queued in canonical mode. The terminal driver
 * does the editing.
 *
 * @param in       The terminal input.
 * @param prompt   Prompt to print first.
 * @param one_line Stop at the first newline so queued lines stay separate.
 * @return Number of bytes read into in->buf. 0 at end of input.
 */
static size_t plain_read(input_src *in, const char *prompt, bool one_line) {
    out_puts(&out2, prompt);
    out_flush(&out2);
    /* Not a terminal (`sh -i <file`): read one line, a byte at a time, so
     * that commands reading the same input start after it. */
    bool by_byte = in->bytewise || in->seekable || one_line;
    size_t len = 0;
    while (len < TTY_BUFSZ) {
        ssize_t n = read(in->fd, in->buf + len, by_byte ? 1 : TTY_BUFSZ);
        if (n < 0) {
            if (errno != EINTR)
                break;
            trap_poll(); /* ^C: does not return */
            continue;
        }
        len += (size_t)n;
        /* Enter, typed while a program had the terminal in raw mode. */
        if (one_line && n > 0 && in->buf[len - 1] == '\r')
            in->buf[len - 1] = '\n';
        if (!by_byte || n == 0 || in->buf[len - 1] == '\n')
            break;
    }
    return len;
}

/**
 * @brief Run PROMPT_COMMAND before the primary prompt, as bash does.
 *
 * It is what prompt tools (a git branch, direnv, a terminal told the
 * working directory) hook into. The parser is in the middle of reading
 * input, so its state is put aside, and `$?` is kept for the prompt and
 * the next command. An error is reported and the prompt still comes; an
 * `exit` leaves the shell.
 */
static void run_prompt_command(void) {
    const char *pc = var_get("PROMPT_COMMAND");
    if (!pc || !*pc)
        return;
    alignas(max_align_t) char pstate[PARSER_STATE_SIZE];
    int saved_status = exitstatus;
    char *text = xstrdup(pc); /* it may unset or change the variable */
    int caught;
    parser_save(pstate);
    (void)eval_string_caught(text, &caught);
    parser_restore(pstate);
    free(text);
    if (caught == EXC_EXIT)
        exc_raise(EXC_EXIT);
    exitstatus = saved_status;
}

/**
 * @brief Expand history references in the line just read (`set -H`).
 *
 * The expanded line is shown, as bash and csh show it, and replaces the
 * one typed. A reference that finds nothing leaves an empty line that is
 * not recorded.
 *
 * @return The new length, or 0 if the line is to be dropped.
 */
static size_t expand_history(input_src *in, size_t len) {
    strbuf sb;
    sb_init(&sb, &scratch);
    int r = hist_expand(in->buf, len, &sb);
    if (r == 0)
        return len;
    if (r < 0)
        return 0;
    out_write(&out2, sb_cstr(&sb), sb.len);
    out_flush(&out2);
    in->buf =
        xrealloc(in->buf, sb.len + 2 > TTY_BUFSZ ? sb.len + 2 : TTY_BUFSZ);
    memcpy(in->buf, sb_cstr(&sb), sb.len);
    return sb.len;
}

/**
 * @brief Get the next line of commands from the terminal.
 *
 * @param in The terminal input. In->p and in->end are set to the line.
 * @return false at end of input.
 */
bool interact_read(input_src *in) {
    int which = prompt_state == 2 ? 2 : 1;
    if (which == 1) {
        jobs_notify();
        run_prompt_command();
    }
    static bool vi_noted;
    if (opt.vi && !vi_noted) {
        /* Profiles written for ksh select vi mode; say once what they get. */
        vi_noted = true;
        sh_warn("set -o vi: the line editor has emacs keys only");
    }

    bool ok = false;
    arena_marker mark = arena_mark(&scratch);
    const char *prompt = prompt_text(which);
    size_t len;
    /* gmacs is an editing mode too, a variant of emacs as in ksh. */
    if ((opt.emacs || opt.vi || opt.gmacs) && edit_usable()) {
        if (!edit_typeahead() && tty_line_queued(in->fd)) {
            len = plain_read(in, prompt, true);
        } else {
            const char *line = edit_readline(prompt, &len);
            if (!line)
                goto cleanup;
            if (len + 2 > TTY_BUFSZ)
                in->buf = xrealloc(in->buf, len + 2);
            memcpy(in->buf, line, len);
            in->buf[len++] = '\n';
        }
    } else {
        len = plain_read(in, prompt, false);
    }
    if (!len)
        goto cleanup;
    bool record = true;
    if (opt.histexpand && (len = expand_history(in, len)) == 0) {
        in->buf[0] = '\n';
        len = 1;
        record = false;
    }
    prompt_state = 2;
    if (record)
        hist_add(in->buf, len, which == 2);
    in->p = in->buf;
    in->end = in->buf + len;
    ok = true;

cleanup:
    arena_release(&scratch, mark);
    return ok;
}

/**
 * @brief Decide whether an end-of-file at the prompt should be ignored.
 *
 * `set -o ignoreeof` makes `^D` harmless, and a shell with stopped jobs
 * refuses to leave once, as `exit` does.
 *
 * @return true if the shell should print a new prompt instead of exiting.
 */
UNITY_STATIC bool interact_refuse_eof(void) {
    static bool warned;
    if (opt.ignoreeof) {
        sh_warn("use \"exit\" to leave the shell");
        return true;
    }
    if (!warned && jobs_stopped()) {
        warned = true;
        sh_warn("there are stopped jobs");
        return true;
    }
    return false;
}

/**
 * @brief Prepare the interactive layer: the editing mode.
 *
 * History is loaded later, by main(), once the profiles and ENV have run.
 */
UNITY_STATIC void interact_init(void) {
    if (!opt.vi)
        opt.emacs = true;
}

/** @brief Leave the interactive layer: save the history. */
UNITY_STATIC void interact_exit(void) {
    complete_cache_clear();
    if (opt.interactive)
        hist_save();
}
