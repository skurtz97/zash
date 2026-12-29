/**
 * @file edit_builtin.c
 * @brief The built-in line editor.
 *
 * A small emacs-style editor with bash's default key bindings.  It needs
 * nothing but a terminal that understands a handful of ANSI control sequences
 * (carriage return, "erase to end of line", "cursor right N", "clear screen"),
 * so it has no terminfo or curses dependency, which matters on z/OS.
 *
 * ## Display
 *
 * The line is drawn on a single screen row.  When it is wider than the
 * terminal the view scrolls sideways to keep the cursor visible.  Every
 * change redraws the row: return to column 0, write the prompt and the
 * visible slice of the line, erase what is left of the row, and move the
 * cursor to its place.  That is one write() per keystroke and cannot get
 * out of step with the terminal the way incremental updates can.
 *
 * ## Characters
 *
 * The editor works on bytes.  In an ASCII build, UTF-8 continuation
 * bytes are treated as part of the preceding character for cursor motion,
 * deletion and width, which is enough for text made of single-width
 * characters.  Control characters in the line (a newline inside a
 * recalled multi-line command, for instance) are shown as `^X`.
 *
 * ## Signals
 *
 * The terminal is put in a mode where it still generates signals, so
 * `^C` arrives as SIGINT and interrupts the read.  The editor then gives
 * the terminal back and lets trap_poll() abandon the line.
 */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <termios.h>
#include <unistd.h>

#include "charset.h"
#include "exec.h"
#include "interact.h"
#include "shell.h"
#include "var.h"

/** @brief Keys that are not single bytes. */
enum : int {
    K_EOF = -1,
    K_INTR = -2,
    K_UP = 0x100,
    K_DOWN = 257,
    K_LEFT = 258,
    K_RIGHT = 259,
    K_HOME = 260,
    K_END = 261,
    K_DELETE = 262,
    K_WORD_LEFT = 263,
    K_WORD_RIGHT = 264,
    K_PASTE = 265,     /**< ESC [200~: bracketed paste begins */
    K_EDIT_LINE = 266, /**< edit the line in an editor (^X^E) */
    K_META = 0x1000,   /**< Added to a byte: ESC followed by that byte. */
};

/** @brief Everything the editor knows about the line being edited. */
typedef struct editor {
    char *buf; /**< The line (not NUL-terminated while editing). */
    size_t len;
    size_t cap;
    size_t pos;

    const char *prompt;
    size_t pwidth;
    size_t off; /**< First screen cell of the line that is shown. */

    int hidx;      /**< History entry on show; hist_count() is the new line. */
    char *pending; /**< The new line, kept while history is browsed. */

    char *kill; /**< Last killed (cut) text, for yank / put. */
    size_t kill_len;

    struct termios saved; /**< Terminal modes to restore. */
    bool raw;             /**< The terminal is in editing mode. */
    bool typeahead;       /**< Keys were waiting when raw_off() ran. */
    int unread;           /**< A key pushed back by a sub-mode, or 0. */
} editor;

static editor ed;

/* ---- terminal -------------------------------------------------------- */

static void ob_putc(char c);
static void ob_puts(const char *s);
static void ob_flush(void);

/**
 * @brief Can lines be edited on this terminal?
 * @return true if stdin and stderr are terminals and TERM is not "dumb".
 */
UNITY_STATIC bool edit_usable(void) {
    const char *term = var_get("TERM");
    if (!term || !*term || streq(term, "dumb") || streq(term, "emacs"))
        return false;
    return isatty(0) && isatty(2);
}

/**
 * @brief Put the terminal in editing mode.
 *
 * Input is delivered a byte at a time and not echoed. Signal generation
 * stays on, and output processing stays on so that "\n" still means
 * "start of next line".
 */
static void raw_on(void) {
    if (ed.raw || tcgetattr(0, &ed.saved) < 0)
        return;
    struct termios t = ed.saved;
    t.c_lflag &= ~(tcflag_t)(ICANON | ECHO | IEXTEN);
    t.c_iflag &= ~(tcflag_t)(IXON | ICRNL | INLCR);
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;
    if (tcsetattr(0, TCSADRAIN, &t) == 0) {
        ed.raw = true;
        /* Bracketed paste: the terminal marks pasted text, so a pasted
         * newline is part of the line and does not run it. */
        ob_putc(CH_ESC);
        ob_puts("[?2004h");
        ob_flush();
    }
}

/** @brief Is there a key to read? */
static bool key_waiting(void) {
    struct pollfd pfd = {.fd = 0, .events = POLLIN};
    return poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN) != 0;
}

/**
 * @brief Give the terminal back the modes it had before raw_on().
 *
 * Keys typed ahead stay in the terminal's queue as they came in editing
 * mode: Enter is a carriage return and ^A is a character.  Only the editor
 * can read those, so their presence is noted for edit_typeahead().  Look
 * after the switch too, for a key that came just before it.
 *
 * @param nl Also emit a trailing newline after disabling bracketed paste.
 */
static void raw_off(bool nl) {
    if (ed.raw) {
        ob_putc(CH_ESC);
        ob_puts("[?2004l");
    }
    if (nl)
        ob_putc('\n');
    ob_flush();
    if (ed.raw) {
        ed.typeahead = key_waiting();
        tcsetattr(0, TCSADRAIN, &ed.saved);
        ed.typeahead = ed.typeahead || key_waiting();
        ed.raw = false;
    }
}

UNITY_STATIC bool edit_typeahead(void) {
    return ed.typeahead;
}

/* ---- buffered terminal output ---------------------------------------- */

/**
 * @brief Bytes queued for the terminal. Sent in one write by ob_flush().
 */
static char *obuf;
static size_t obuf_len;
static size_t obuf_cap;

/** @brief Queue bytes for the terminal. */
static void ob_put(const char *s, size_t n) {
    if (obuf_len + n > obuf_cap) {
        obuf_cap = (obuf_len + n) * 2 + 64;
        obuf = xrealloc(obuf, obuf_cap);
    }
    memcpy(obuf + obuf_len, s, n);
    obuf_len += n;
}

/** @brief Queue a string for the terminal. */
static void ob_puts(const char *s) {
    ob_put(s, strlen(s));
}

/** @brief Queue one byte for the terminal. */
static void ob_putc(char c) {
    ob_put(&c, 1);
}

/**
 * @brief Queue a control sequence: ESC `[`, an optional number, a final
 *        letter.
 * @param n     Parameter, or 0 for none.
 * @param final The letter that ends the sequence.
 */
static void ob_csi(size_t n, char final) {
    char num[INT_BUFSZ];
    ob_putc(CH_ESC);
    ob_putc('[');
    if (n)
        ob_puts(fmt_int((intmax_t)n, num));
    ob_putc(final);
}

/** @brief Send everything queued to the terminal in one write. */
static void ob_flush(void) {
#ifndef ZASH_FUZZ /* the fuzzer has no terminal: drop the output */
    size_t done = 0;
    while (done < obuf_len) {
        ssize_t n = write(2, obuf + done, obuf_len - done);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        done += (size_t)n;
    }
#endif
    obuf_len = 0;
}

/* ---- characters and cells -------------------------------------------- */

/** @brief Is this byte the second or later byte of a UTF-8 character? */
static bool is_cont(char c) {
    return ((unsigned char)c & 0xc0) == 0x80;
}

/**
 * @brief Screen cells a byte occupies: 0 for a UTF-8 continuation byte,
 *        2 for a control character (shown as `^X`), otherwise 1.
 */
static size_t cell_width(char c) {
    if (is_cont(c))
        return 0;
    return iscntrl((unsigned char)c) ? 2 : 1;
}

/** @brief Byte offset of the character before `pos`. */
static size_t prev_char(size_t pos) {
    if (pos)
        pos--;
    while (pos && is_cont(ed.buf[pos]))
        pos--;
    return pos;
}

/** @brief Byte offset of the character after the one at `pos`. */
static size_t next_char(size_t pos) {
    if (pos < ed.len)
        pos++;
    while (pos < ed.len && is_cont(ed.buf[pos]))
        pos++;
    return pos;
}

/** @brief Is this byte part of a word, for word motions? */
static bool is_word(char c) {
    return isalnum((unsigned char)c) || c == '_' || is_cont(c) ||
           (unsigned char)c >= 0x80;
}

/** @brief Start of the word before `pos`. */
static size_t word_left(size_t pos) {
    while (pos && !is_word(ed.buf[pos - 1]))
        pos--;
    while (pos && is_word(ed.buf[pos - 1]))
        pos--;
    return pos;
}

/** @brief End of the word after `pos`. */
static size_t word_right(size_t pos) {
    while (pos < ed.len && !is_word(ed.buf[pos]))
        pos++;
    while (pos < ed.len && is_word(ed.buf[pos]))
        pos++;
    return pos;
}

/**
 * @brief Columns a prompt occupies on screen.
 *
 * Control sequences in the prompt are for the terminal, not the screen:
 * colour, a title, a character-set reset from `tput`, a hyperlink.  They
 * are skipped, including the ones a terminal's terminfo entry writes as
 * more than `ESC [` and a final byte.
 *
 * @param s The prompt (one line).
 * @return Its width in columns.
 */
static size_t prompt_width(const char *s) {
    size_t w = 0;
    while (*s) {
        if (*s == CH_ESC) {
            s += esc_seq_len(s);
            continue;
        }
        w += cell_width(*s) ? 1 : 0;
        s++;
    }
    return w;
}

/* ---- drawing --------------------------------------------------------- */

/**
 * @brief Redraw the edited line and place the cursor.
 *
 * See the file comment for the method.  `ed.off` (the horizontal scroll
 * position) is adjusted here so that the cursor is always on screen.
 */
static void refresh(void) {
    size_t cols = term_cols();
    size_t pwidth = ed.pwidth;
    bool show_prompt = pwidth + 10 < cols;
    if (!show_prompt)
        pwidth = 0;
    size_t avail = cols - pwidth - 1;

    size_t cursor = 0; /* cell index of the cursor */
    for (size_t i = 0; i < ed.pos; i++)
        cursor += cell_width(ed.buf[i]);
    if (cursor < ed.off)
        ed.off = cursor;
    else if (cursor >= ed.off + avail)
        ed.off = cursor - avail + 1;

    ob_putc('\r');
    if (show_prompt)
        ob_puts(ed.prompt);
    size_t cell = 0;
    bool shown = false;
    for (size_t i = 0; i < ed.len; i++) {
        char c = ed.buf[i];
        size_t w = cell_width(c);
        if (w == 0) {
            if (shown)
                ob_putc(c);
            continue;
        }
        shown = cell >= ed.off && cell + w <= ed.off + avail;
        if (shown) {
            if (w == 2) {
                ob_putc('^');
                ob_putc((char)((unsigned char)c ^ 0x40));
            } else {
                ob_putc(c);
            }
        }
        cell += w;
    }
    ob_csi(0, 'K');
    ob_putc('\r');
    if (pwidth + cursor > ed.off)
        ob_csi(pwidth + cursor - ed.off, 'C');
    ob_flush();
}

/* ---- changing the line ----------------------------------------------- */

/** @brief Make room for `extra` more bytes in the line. */
static void reserve(size_t extra) {
    if (ed.len + extra + 1 > ed.cap) {
        ed.cap = (ed.len + extra + 1) * 2;
        ed.buf = xrealloc(ed.buf, ed.cap);
    }
}

/* Cap line length so repeated kill/yank loops cannot grow unboundedly. */
static constexpr size_t EDIT_LINE_MAX = 1u << 20;

/**
 * @brief Insert bytes at the cursor and move the cursor past them.
 * @param s Bytes to insert.
 * @param n How many.
 */
static void insert(const char *s, size_t n) {
    if (!n || n > EDIT_LINE_MAX || ed.len > EDIT_LINE_MAX - n)
        return;
    reserve(n);
    memmove(ed.buf + ed.pos + n, ed.buf + ed.pos, ed.len - ed.pos);
    memcpy(ed.buf + ed.pos, s, n);
    ed.len += n;
    ed.pos += n;
}

/** @brief Make the bytes in [from, to) the kill buffer. */
static void kill_set(size_t from, size_t to) {
    if (from >= to)
        return;
    free(ed.kill);
    ed.kill_len = to - from;
    ed.kill = xmalloc(ed.kill_len);
    memcpy(ed.kill, ed.buf + from, ed.kill_len);
}

/**
 * @brief Remove the bytes in [from, to) and put the cursor at `from`.
 * @param from First byte to remove.
 * @param to   One past the last.
 * @param save Whether the text becomes the kill buffer (for yank).
 */
static void remove_range(size_t from, size_t to, bool save) {
    if (from >= to)
        return;
    if (save)
        kill_set(from, to);
    memmove(ed.buf + from, ed.buf + to, ed.len - to);
    ed.len -= to - from;
    ed.pos = from;
}

/**
 * @brief Replace the whole line.
 * @param s New contents (NUL-terminated).
 */
static void set_line(const char *s) {
    size_t n = strlen(s);
    ed.len = 0;
    reserve(n);
    memcpy(ed.buf, s, n);
    ed.len = ed.pos = n;
    ed.off = 0;
}

/**
 * @brief Show another history entry.
 *
 * The line being typed is remembered when the user first leaves it and
 * comes back when they return past the newest entry.
 *
 * @param index Entry to show. hist_count() means the line being typed.
 * @return false if `index` is out of range.
 */
static bool show_history(int index) {
    int count = hist_count();
    if (index < 0 || index > count)
        return false;
    if (ed.hidx == count) {
        free(ed.pending);
        ed.pending = xmalloc(ed.len + 1);
        memcpy(ed.pending, ed.buf, ed.len);
        ed.pending[ed.len] = '\0';
    }
    ed.hidx = index;
    set_line(index == count ? ed.pending : hist_entry(index));
    return true;
}

/* ---- bindings -------------------------------------------------------- */

/** @brief The longest key sequence `bind` accepts. */
static constexpr size_t BIND_SEQ_MAX = 8;
/** @brief How many bindings there is room for. */
static constexpr size_t BIND_MAX = 24;

/** @brief One key sequence and the code of the action it runs. */
typedef struct binding {
    char seq[BIND_SEQ_MAX];
    unsigned char len;
    int key;
} binding;

static binding binds[BIND_MAX];
static int nbind;

/** @brief The actions `bind` can name, and the code each one runs. */
static const struct {
    const char *name;
    int key;
} bind_actions[] = {
    {"accept-line", '\r'},
    {"backward-char", CH_CTRL_B},
    {"backward-word", K_WORD_LEFT},
    {"beginning-of-line", CH_CTRL_A},
    {"clear-screen", CH_CTRL_L},
    {"complete", '\t'},
    {"delete-char-backward", CH_CTRL_H},
    {"delete-char-forward", CH_CTRL_D},
    {"delete-word-backward", CH_CTRL_W},
    {"delete-word-forward", K_META + 'd'},
    {"down-history", CH_CTRL_N},
    {"edit-command-line", K_EDIT_LINE},
    {"end-of-line", CH_CTRL_E},
    {"forward-char", CH_CTRL_F},
    {"forward-word", K_WORD_RIGHT},
    {"kill-to-end-of-line", CH_CTRL_K},
    {"kill-to-start-of-line", CH_CTRL_U},
    {"transpose-chars", CH_CTRL_T},
    {"up-history", CH_CTRL_P},
    {"yank", CH_CTRL_Y},
};

/**
 * @brief The action a `bind` line gave this key sequence, or `k` itself.
 *
 * The defaults are the ones bash has. A binding only takes over for the
 * sequences it names.
 */
static int bind_key(int k, const char *seq, size_t n) {
    for (int i = 0; i < nbind; i++)
        if (binds[i].len == n && memcmp(binds[i].seq, seq, n) == 0)
            return binds[i].key;
    return k;
}

/**
 * @brief Decode the character after `^` in a `bind` key specification.
 *
 * `^[` is Escape, `^?` is Delete, and `^@`..`^_` (letters case-insensitive)
 * map to their control codes in the build's character set.
 *
 * @return The control byte, or -1 if `d` does not name one.
 */
static int ctrl_byte(unsigned char d) {
    if (d == '[')
        return CH_ESC;
    if (d == '?')
        return CH_DEL;
    d = (unsigned char)toupper(d);
    if (d >= '@' && d <= '_')
        return (int)((unsigned)d & 0x1fu);
    return -1;
}

/**
 * @brief Turn the key notation of a `bind` line into bytes.
 *
 * `^X` is a control key, `^[` is Escape and `^?` is Delete. Anything else
 * stands for itself.
 *
 * @return 0, or -1 if the notation is invalid or does not fit BIND_SEQ_MAX.
 */
static int bind_keys(const char *s, size_t len, char *out, size_t *outlen) {
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '^' && i + 1 < len) {
            int cb = ctrl_byte((unsigned char)s[++i]);
            if (cb < 0)
                return -1;
            c = (unsigned char)cb;
        }
        if (n == BIND_SEQ_MAX)
            return -1;
        out[n++] = (char)c;
    }
    if (n == 0)
        return -1;
    *outlen = n;
    return 0;
}

/** @brief Parse and apply one `bind` specification (`'keys'=action`). */
UNITY_STATIC int edit_bind(const char *spec) {
    const char *eq = strchr(spec, '=');
    if (eq == nullptr) {
        sh_warn("bind: %s: expected keys=action", spec);
        return -1;
    }
    char keys[BIND_SEQ_MAX];
    size_t nk = 0;
    if (bind_keys(spec, (size_t)(eq - spec), keys, &nk) < 0) {
        sh_warn("bind: %.*s: that is not a key sequence", (int)(eq - spec),
                spec);
        return -1;
    }
    size_t nact = ARRAY_LEN(bind_actions);
    int key = -1;
    for (size_t i = 0; i < nact; i++)
        if (streq(eq + 1, bind_actions[i].name)) {
            key = bind_actions[i].key;
            break;
        }
    if (key < 0) {
        sh_warn("bind: %s: no such editing command", eq + 1);
        return -1;
    }
    for (int i = 0; i < nbind; i++)
        if (binds[i].len == nk && memcmp(binds[i].seq, keys, nk) == 0) {
            binds[i].key = key;
            return 0;
        }
    if (nbind == BIND_MAX) {
        sh_warn("bind: no room for another binding");
        return -1;
    }
    memcpy(binds[nbind].seq, keys, nk);
    binds[nbind].len = (unsigned char)nk;
    binds[nbind].key = key;
    nbind++;
    return 0;
}

/** @brief Print all bindable line-editor action names (`bind -l`). */
UNITY_STATIC void edit_bind_list(void) {
    for (size_t i = 0; i < ARRAY_LEN(bind_actions); i++)
        out_printf(&out1, "%s\n", bind_actions[i].name);
}

/* ---- reading keys ---------------------------------------------------- */

/**
 * @brief Read one byte from the terminal.
 * @return The byte, K_EOF, or K_INTR if a signal interrupted the read.
 */
static int read_byte(void) {
#ifdef ZASH_FUZZ
    return fuzz_edit_read_byte();
#else
    unsigned char c;
    ssize_t n = read(0, &c, 1);
    if (n == 1)
        return c;
    return n < 0 && errno == EINTR ? K_INTR : K_EOF;
#endif
}

/**
 * @brief Read one key, decoding arrow and function-key sequences.
 *
 * A key sequence starts with ESC.  ESC on its own (nothing follows
 * within 50 ms) is returned as ESC. ESC followed by an ordinary byte is
 * a "meta" key. ESC `[` or ESC `O` introduces a cursor or editing key.
 *
 * @return A byte value, one of the K_ codes, or K_META plus a byte.
 */
static int read_key(void) {
    if (ed.unread) {
        int k = ed.unread;
        ed.unread = 0;
        return k;
    }
    int c = read_byte();
    if (c < 0)
        return c;
    char seq[BIND_SEQ_MAX];
    size_t n = 0;
    seq[n++] = (char)c;
    if (c != CH_ESC)
        return bind_key(c, seq, n);
#ifdef ZASH_FUZZ
    if (!fuzz_edit_has_byte())
        return bind_key(CH_ESC, seq, n);
#else
    struct pollfd pfd = {.fd = 0, .events = POLLIN};
    if (poll(&pfd, 1, 50) <= 0)
        return bind_key(CH_ESC, seq, n);
#endif
    c = read_byte();
    if (c < 0)
        return c;
    seq[n++] = (char)c;
    if (c != '[' && c != 'O')
        return bind_key(K_META + c, seq, n);

    int args[2] = {0, 0};
    int np = 0;
    for (;;) {
        c = read_byte();
        if (c < 0)
            return c;
        if (n < BIND_SEQ_MAX)
            seq[n++] = (char)c;
        if (isdigit(c)) {
            if (args[np] < 100000)
                args[np] = args[np] * 10 + (c - '0');
        } else if (c == ';') {
            if (np < 1)
                np++;
        } else {
            break;
        }
    }
    bool ctrl = args[1] == 5 || args[1] == 3; /* Ctrl- or Alt-arrow */
    int k;
    switch (c) {
    case 'A':
        k = K_UP;
        break;
    case 'B':
        k = K_DOWN;
        break;
    case 'C':
        k = ctrl ? K_WORD_RIGHT : K_RIGHT;
        break;
    case 'D':
        k = ctrl ? K_WORD_LEFT : K_LEFT;
        break;
    case 'H':
        k = K_HOME;
        break;
    case 'F':
        k = K_END;
        break;
    case '~':
        switch (args[0]) {
        case 1:
        case 7:
            k = K_HOME;
            break;
        case 4:
        case 8:
            k = K_END;
            break;
        case 3:
            k = K_DELETE;
            break;
        case 200:
            k = K_PASTE;
            break;
        default:
            k = 0;
            break;
        }
        break;
    default:
        k = 0; /* a key the editor has no use for */
        break;
    }
    return bind_key(k, seq, n);
}

/* ---- completion ------------------------------------------------------ */

/**
 * @brief Insert completion text, escaping characters the shell would
 *        otherwise treat specially.
 * @param s      Text to insert.
 * @param n      Its length.
 * @param quoted The word is inside quotes: insert it unchanged.
 */
static void insert_escaped(const char *s, size_t n, bool quoted) {
    char *escaped = complete_escaped(s, n, quoted);
    insert(escaped, strlen(escaped));
    free(escaped);
}

/**
 * @brief Does a lone candidate ending in `last` finish the word?
 *
 * Not if it is a directory (`/`), or for data set names a qualifier
 * with more below it (`.`) or a PDS awaiting a member (`(`): the next
 * Tab continues from there.
 */
static bool is_final(const completion *c, char last) {
    return last != '/' && !(c->mvs && (last == '.' || last == '('));
}

/**
 * @brief Cached completion list for Tab-to-page without re-querying CAS or fs.
 *
 * Cleared on every non-Tab key and before edit_readline() returns, so no
 * memory is held outside an active paging sequence.
 */
typedef struct comp_pager {
    completion c;
    size_t offset;
    bool active;
} comp_pager;

static comp_pager pager;

/** @brief Dismiss and free the active completion pager state. */
static void pager_clear(void) {
    if (!pager.active)
        return;
    complete_free(&pager.c);
    pager.offset = 0;
    pager.active = false;
}

/**
 * @brief Complete the word before the cursor (the Tab key).
 *
 * One candidate is inserted whole, followed by a space (or nothing after
 * a directory, so the next Tab descends into it).  Several candidates
 * are completed as far as they agree.  If that adds nothing, one screenful
 * is listed in ls-style columns; pressing Tab again pages through the
 * cached candidates without hitting the catalog or filesystem again.
 */
static void complete(void) {
    if (pager.active) {
        if (pager.offset >= (size_t)pager.c.count)
            pager.offset = 0;
        size_t shown = 0;
        char *listing = complete_listing_page(
            &pager.c, term_cols(), term_rows(), pager.offset, &shown);
        ob_puts(listing);
        ob_flush();
        free(listing);
        pager.offset += shown;
        return;
    }
    completion c;
    complete_line(ed.buf, ed.pos, &c);
    if (!c.count) {
        ob_putc('\a');
        ob_flush();
        goto cleanup;
    }
    size_t common = strlen(c.list[0]);
    for (int i = 1; i < c.count; i++) {
        size_t k = 0;
        while (k < common && c.list[i][k] == c.list[0][k])
            k++;
        common = k;
    }
    /* What the user typed, without escapes, is a prefix of every
     * candidate. Replace it only if completion makes it longer. */
    size_t typed = 0;
    for (size_t i = c.start; i < ed.pos; i++) {
        if (ed.buf[i] == '\\' && !c.quoted && i + 1 < ed.pos)
            i++;
        typed++;
    }
    if (c.count == 1 || common > typed) {
        remove_range(c.start, ed.pos, false);
        insert_escaped(c.list[0], common, c.quoted);
        if (c.count == 1 && common && is_final(&c, c.list[0][common - 1])) {
            if (c.quote)
                insert(&c.quote, 1);
            insert(" ", 1);
        }
        goto cleanup;
    }
    size_t shown = 0;
    char *listing =
        complete_listing_page(&c, term_cols(), term_rows(), 0, &shown);
    ob_puts(listing);
    ob_flush();
    free(listing);
    if (shown < (size_t)c.count) {
        pager.c = c; /* the pager's to free now */
        pager.offset = shown;
        pager.active = true;
        return;
    }

cleanup:
    complete_free(&c);
}

/* ---- incremental search (emacs ^R) ----------------------------------- */

/**
 * @brief Search the history backwards as the user types (`^R`).
 *
 * Each printable key extends the pattern. `^R` again finds the next
 * older match. Backspace shortens the pattern. `^G` gives up and restores
 * the line. Enter accepts and runs the match. Any other key accepts the
 * match and is then handled as an ordinary editing key.
 *
 * @return true if the user pressed Enter on a match.
 */
static bool search_history(void) {
    char pat[128];
    size_t plen = 0;
    int idx = hist_count();
    int found = -1;
    char *orig = xmalloc(ed.len + 1);
    memcpy(orig, ed.buf, ed.len);
    orig[ed.len] = '\0';
    bool accepted = false;

    for (;;) {
        const char *match = found >= 0 ? hist_entry(found) : "";
        ob_putc('\r');
        ob_puts("(search)`");
        ob_put(pat, plen);
        ob_puts("': ");
        size_t room = term_cols() > plen + 16 ? term_cols() - plen - 16 : 0;
        for (size_t i = 0; match[i] && i < room; i++)
            ob_putc(iscntrl((unsigned char)match[i]) ? ' ' : match[i]);
        ob_csi(0, 'K');
        ob_flush();

        int k = read_key();
        bool again = false;
        if (k == CH_CTRL_R) {
            idx = found >= 0 ? found : idx;
            again = true;
        } else if (k == CH_DEL || k == CH_CTRL_H) {
            if (plen)
                plen--;
            idx = hist_count();
            again = true;
        } else if (k >= 0 && k < 0x100 && !iscntrl(k) &&
                   plen + 1 < sizeof pat) {
            pat[plen++] = (char)k;
            idx = found >= 0 ? found + 1 : idx;
            again = true;
        }
        if (again) {
            pat[plen] = '\0';
            int hit = -1;
            for (int i = idx - 1; i >= 0 && plen; i--) {
                if (strstr(hist_entry(i), pat)) {
                    hit = i;
                    break;
                }
            }
            if (hit >= 0)
                found = hit;
            else if (plen)
                ob_putc('\a');
            else
                found = -1;
            continue;
        }
        if (k == CH_CTRL_G || k == K_INTR || k == K_EOF) {
            set_line(orig);
            if (k != CH_CTRL_G)
                ed.unread = k;
            break;
        }
        if (found >= 0) {
            ed.hidx = hist_count();
            show_history(found);
        }
        if (k == '\r' || k == '\n')
            accepted = true;
        else
            ed.unread = k;
        break;
    }
    free(orig);
    return accepted;
}

/* ---- the main loop --------------------------------------------------- */

/**
 * @brief Handle a signal that interrupted the editor.
 *
 * The terminal is handed back first, because trap_poll() usually does
 * not return: for `^C` at the prompt it abandons the line by raising an
 * exception.  If it does return (a trap action ran), editing resumes.
 */
static void interrupted(void) {
    raw_off(false);
    trap_poll();
    raw_on();
}

/**
 * @brief Insert pasted text, up to the terminal's ESC [201~.
 *
 * Every byte goes in as it is, a newline included, so that nothing runs
 * until Enter; a carriage return, which is what most terminals paste for
 * a line end, becomes a newline. A paste that never ends stops at end of
 * input or an interruption.
 */
static void paste(void) {
    static const char endmark[] = {CH_ESC, '[', '2', '0', '1', '~'};
    char buf[256];
    size_t n = 0;
    size_t matched = 0;
    bool prev_cr = false;
    for (;;) {
        int c = read_byte();
        if (c < 0)
            break;
        if ((char)c == endmark[matched]) {
            if (++matched == sizeof endmark)
                break;
            continue;
        }
        /* A partial end mark was text after all. */
        if (matched)
            prev_cr = false;
        for (size_t i = 0; i < matched; i++) {
            if (n == sizeof buf) {
                insert(buf, n);
                n = 0;
            }
            buf[n++] = endmark[i];
        }
        matched = (char)c == endmark[0] ? 1 : 0;
        if (matched)
            continue;
        if (c == '\r') {
            c = '\n';
            prev_cr = true;
        } else if (c == '\n' && prev_cr) {
            prev_cr = false;
            continue; /* the \n of a pasted \r\n */
        } else {
            prev_cr = false;
        }
        if (n == sizeof buf) {
            insert(buf, n);
            n = 0;
        }
        buf[n++] = (char)c;
    }
    insert(buf, n);
}

/**
 * @brief `^X^E`: edit the line in VISUAL or EDITOR, then run it.
 *
 * The parser is in the middle of reading this line, so its state is put
 * aside while the editor command is parsed and run.
 *
 * @return true if the edited text replaced the line and should run.
 */
static bool edit_in_editor(void) {
    raw_off(true);
    alignas(max_align_t) char pstate[PARSER_STATE_SIZE];
    parser_save(pstate);
    int saved_status = exitstatus;
    jmploc jl;
    jmploc *prev = exc_handler;
    char *volatile text = nullptr;
    volatile int caught = 0;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        text = hist_edit_line(ed.buf, ed.len);
    } else {
        caught = exc_code;
    }
    exc_handler = prev;
    parser_restore(pstate);
    if (caught == EXC_EXIT)
        exc_raise(EXC_EXIT);
    exitstatus = saved_status;
    raw_on();
    if (!text)
        return false;
    set_line(text);
    free(text);
    return true;
}

/**
 * @brief Carry out one editing key.
 * @param k The key.
 * @return true if the line is to be accepted.
 */
static bool edit_key(int k) {
    if (k != '\t')
        pager_clear();
    switch (k) {
    case '\r':
    case '\n':
        return true;
    case K_PASTE:
        paste();
        break;
    case K_EDIT_LINE:
        return edit_in_editor();
    case CH_CTRL_X:
        if (read_key() == CH_CTRL_E)
            return edit_in_editor();
        break;
    case CH_CTRL_A:
    case K_HOME:
        ed.pos = 0;
        break;
    case CH_CTRL_E:
    case K_END:
        ed.pos = ed.len;
        break;
    case CH_CTRL_B:
    case K_LEFT:
        ed.pos = prev_char(ed.pos);
        break;
    case CH_CTRL_F:
    case K_RIGHT:
        ed.pos = next_char(ed.pos);
        break;
    case K_META + 'b':
    case K_WORD_LEFT:
        ed.pos = word_left(ed.pos);
        break;
    case K_META + 'f':
    case K_WORD_RIGHT:
        ed.pos = word_right(ed.pos);
        break;
    case CH_CTRL_P:
    case K_UP:
        show_history(ed.hidx - 1);
        break;
    case CH_CTRL_N:
    case K_DOWN:
        show_history(ed.hidx + 1);
        break;
    case K_META + '<':
        show_history(0);
        break;
    case K_META + '>':
        show_history(hist_count());
        break;
    case CH_DEL:
    case CH_CTRL_H:
        remove_range(prev_char(ed.pos), ed.pos, false);
        break;
    case CH_CTRL_D:
    case K_DELETE:
        remove_range(ed.pos, next_char(ed.pos), false);
        break;
    case CH_CTRL_K:
        remove_range(ed.pos, ed.len, true);
        break;
    case CH_CTRL_U:
        remove_range(0, ed.pos, true);
        break;
    case CH_CTRL_W: {
        size_t from = ed.pos;
        while (from && (ed.buf[from - 1] == ' ' || ed.buf[from - 1] == '\t'))
            from--;
        while (from && ed.buf[from - 1] != ' ' && ed.buf[from - 1] != '\t')
            from--;
        remove_range(from, ed.pos, true);
        break;
    }
    case K_META + CH_DEL:
    case K_META + CH_CTRL_H:
        remove_range(word_left(ed.pos), ed.pos, true);
        break;
    case K_META + 'd':
        remove_range(ed.pos, word_right(ed.pos), true);
        break;
    case K_META + 'u':
    case K_META + 'l':
    case K_META + 'c': {
        /* Change the case of the word after the cursor, as bash does.
         * `\c` capitalises its first character and lowercases the rest. */
        size_t to = word_right(ed.pos);
        bool first = true;
        for (size_t i = ed.pos; i < to; i++) {
            unsigned char c = (unsigned char)ed.buf[i];
            if (k == K_META + 'u')
                ed.buf[i] = (char)toupper(c);
            else if (k == K_META + 'l' || !first)
                ed.buf[i] = (char)tolower(c);
            else
                ed.buf[i] = (char)toupper(c);
            if (is_word(ed.buf[i]))
                first = false;
        }
        ed.pos = to;
        break;
    }
    case K_META + 't': {
        /* Transpose the words on either side of the cursor, as bash does:
         * word1, space, word2 becomes word2, space, word1 in place. */
        size_t a1 = word_left(ed.pos), b1 = ed.pos;
        while (b1 > a1 && !is_word(ed.buf[b1 - 1]))
            b1--;
        size_t a2 = ed.pos;
        while (a2 < ed.len && !is_word(ed.buf[a2]))
            a2++;
        size_t b2 = word_right(a2);
        if (a1 == b1 || a2 == b2)
            break; /* there is no word on one side */
        size_t n1 = b1 - a1, gap = a2 - b1, n2 = b2 - a2;
        char *tmp = xmalloc(n1 + gap + n2);
        memcpy(tmp, ed.buf + a2, n2);
        memcpy(tmp + n2, ed.buf + b1, gap);
        memcpy(tmp + n2 + gap, ed.buf + a1, n1);
        memcpy(ed.buf + a1, tmp, n1 + gap + n2);
        free(tmp);
        ed.pos = b2;
        break;
    }
    case K_META + '.': {
        /* Insert the last word of the previous line, as bash does. */
        int idx = ed.hidx < hist_count() ? ed.hidx - 1 : hist_count() - 1;
        if (idx < 0)
            break;
        const char *h = hist_entry(idx);
        size_t n = strlen(h);
        while (n && (h[n - 1] == ' ' || h[n - 1] == '\t'))
            n--;
        size_t from = n;
        while (from && h[from - 1] != ' ' && h[from - 1] != '\t')
            from--;
        if (from < n)
            insert(h + from, n - from);
        break;
    }
    case K_META + '\\': {
        /* Delete the blanks around the cursor, as bash does. */
        size_t from = ed.pos, to = ed.pos;
        while (from && (ed.buf[from - 1] == ' ' || ed.buf[from - 1] == '\t'))
            from--;
        while (to < ed.len && (ed.buf[to] == ' ' || ed.buf[to] == '\t'))
            to++;
        if (from < to)
            remove_range(from, to, false);
        break;
    }
    case CH_CTRL_Y:
        if (ed.kill_len)
            insert(ed.kill, ed.kill_len);
        break;
    case CH_CTRL_T:
        if (ed.pos && ed.len > 1) {
            size_t b = ed.pos < ed.len ? ed.pos : prev_char(ed.pos);
            size_t a = prev_char(b);
            size_t end = next_char(b);
            size_t alen = b - a;
            size_t blen = end - b;
            char tmp[16];
            if (alen <= sizeof tmp) {
                memcpy(tmp, ed.buf + a, alen);
                memmove(ed.buf + a, ed.buf + b, blen);
                memcpy(ed.buf + a + blen, tmp, alen);
                ed.pos = end;
            }
        }
        break;
    case CH_CTRL_L:
        ob_csi(0, 'H');
        ob_csi(2, 'J');
        break;
    case CH_CTRL_R:
        return search_history();
    case CH_CTRL_V: {
        int c = read_key();
        if (c >= 0 && c < 0x100) {
            char ch = (char)c;
            insert(&ch, 1);
        }
        break;
    }
    case '\t':
        complete();
        break;
    default:
        if (k > 0 && k < 0x100 && !iscntrl(k)) {
            char ch = (char)k;
            insert(&ch, 1);
        }
        break;
    }
    return false;
}

/**
 * @brief Read one line with editing.
 *
 * @param prompt Text to show before the line.  If it has several lines,
 *               all but the last are printed once and the last is the
 *               prompt that is redrawn.
 * @param len    Receives the length of the line.
 * @return The line, NUL-terminated and without a newline, valid until the
 *         next call. nullptr at end of input (`^D` on an empty line).
 */
UNITY_STATIC char *edit_readline(const char *prompt, size_t *len) {
    const char *last = strrchr(prompt, '\n');
    if (last) {
        ob_put(prompt, (size_t)(last - prompt) + 1);
        prompt = last + 1;
    }
    ed.prompt = prompt;
    ed.pwidth = prompt_width(prompt);
    ed.len = ed.pos = ed.off = 0;
    ed.hidx = hist_count();
    ed.unread = 0;
    reserve(64);
    raw_on();

    bool eof = false;
    for (;;) {
        refresh();
        int k = read_key();
        if (k == K_INTR) {
            pager_clear();
            interrupted();
            continue;
        }
        if (k == K_EOF || (k == CH_CTRL_D && ed.len == 0)) {
            pager_clear();
            eof = true;
            break;
        }
        if (edit_key(k))
            break;
    }
    pager_clear();
    ed.pos = ed.len;
    if (!eof)
        refresh();
    raw_off(true);
    if (eof)
        return nullptr;
    ed.buf[ed.len] = '\0';
    *len = ed.len;
    return ed.buf;
}
