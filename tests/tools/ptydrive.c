/**
 * @file ptydrive.c
 * @brief Drive an interactive program on a pseudo-terminal.
 *
 *     ptydrive [-c COLS] program [args...] < script
 *
 * Script commands (one per line; blank lines and `#` comments ignored):
 *
 *     send TEXT     type TEXT (C-style escapes: \r, \n, \t, \xHH, \\, ...)
 *     wait SECS     read and pause for SECS seconds
 *     expect TEXT   wait up to 5 s for TEXT to appear in cleaned output
 *                   since the previous send
 *
 * Output is written to stdout with ANSI CSI sequences, carriage-return
 * redraws, and BEL bytes stripped, matching tests/tools/ptydrive.py.
 * Unlike the Python driver, startup and post-send waits stop as soon as
 * output settles (and skip waiting altogether before an `expect`), cutting
 * interactive test wall time by an order of magnitude.
 *
 * A line is typed when the shell is ready for it, not after a pause: keys
 * that reach the terminal while a command runs are echoed twice, by the
 * terminal and again by the editor.  The editor says when it is ready, with
 * the sequences that turn bracketed paste on (it reads a line) and off (it
 * has one).  So a slow shell, as under a heap checker, gives the same
 * transcript.  A program that never sends them gets the pauses.
 */
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

/** @brief Growable byte buffer. */
typedef struct byte_buf {
    char *data;
    size_t len;
    size_t cap;
} byte_buf;

/** @brief Append `n` bytes to `b`. */
static void bb_put(byte_buf *b, const char *s, size_t n) {
    if (b->len + n + 1 > b->cap) {
        size_t ncap = b->cap ? b->cap * 2 : 4096;
        while (ncap < b->len + n + 1)
            ncap *= 2;
        char *p = realloc(b->data, ncap);
        if (!p)
            abort();
        b->data = p;
        b->cap = ncap;
    }
    if (n)
        memcpy(b->data + b->len, s, n);
    b->len += n;
    b->data[b->len] = '\0';
}

/** @brief Append one byte to `b`. */
static void bb_putc(byte_buf *b, char c) {
    bb_put(b, &c, 1);
}

/** @brief Monotonic clock in milliseconds. */
static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

/** @brief Parse one hex digit, or -1. */
static int hex_val(char c) {
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/** @brief Decode C-style escapes in a `send` argument into `out`. */
static void decode_escapes(const char *s, byte_buf *out) {
    out->len = 0;
    for (; *s; s++) {
        if (*s != '\\' || !s[1]) {
            bb_putc(out, *s);
            continue;
        }
        s++;
        switch (*s) {
        case 'r':
            bb_putc(out, '\r');
            break;
        case 'n':
            bb_putc(out, '\n');
            break;
        case 't':
            bb_putc(out, '\t');
            break;
        case 'b':
            bb_putc(out, '\b');
            break;
        case 'f':
            bb_putc(out, '\f');
            break;
        case 'v':
            bb_putc(out, '\v');
            break;
        case 'a':
            bb_putc(out, '\a');
            break;
        case '\\':
            bb_putc(out, '\\');
            break;
        case '0':
            bb_putc(out, '\0');
            break;
        case 'x': {
            int hi = hex_val(s[1]);
            int lo = hi >= 0 ? hex_val(s[2]) : -1;
            if (hi >= 0 && lo >= 0) {
                bb_putc(out, (char)((hi << 4) | lo));
                s += 2;
            } else {
                bb_putc(out, '\\');
                bb_putc(out, 'x');
            }
            break;
        }
        default:
            bb_putc(out, '\\');
            bb_putc(out, *s);
            break;
        }
    }
}

/**
 * @brief Strip ANSI CSI sequences, carriage-return redraws, and BEL bytes.
 *
 * Matches tests/tools/ptydrive.py's clean(): CSI (`ESC [ [0-9;?]* [A-Za-z]`)
 * is removed, `\r\n` becomes `\n`, each line keeps only the last non-empty
 * `\r`-separated segment, and `\x07` is dropped.
 */
static void clean_output(const char *in, size_t inlen, byte_buf *out) {
    byte_buf tmp = {0};
    /* Pass 1: strip CSI sequences and convert \r\n -> \n, dropping BEL. */
    for (size_t i = 0; i < inlen;) {
        unsigned char c = (unsigned char)in[i];
        if (c == 0x1b && i + 1 < inlen && in[i + 1] == '[') {
            size_t j = i + 2;
            while (j < inlen && ((in[j] >= '0' && in[j] <= '9') ||
                                 in[j] == ';' || in[j] == '?'))
                j++;
            if (j < inlen && ((in[j] >= 'A' && in[j] <= 'Z') ||
                              (in[j] >= 'a' && in[j] <= 'z'))) {
                i = j + 1;
                continue;
            }
        }
        if (c == '\r' && i + 1 < inlen && in[i + 1] == '\n') {
            bb_putc(&tmp, '\n');
            i += 2;
            continue;
        }
        if (c == 0x07) {
            i++;
            continue;
        }
        bb_putc(&tmp, (char)c);
        i++;
    }
    /* Pass 2: for each line, keep the last non-empty \r-separated segment. */
    out->len = 0;
    if (tmp.len == 0) {
        free(tmp.data);
        return;
    }
    size_t pos = 0;
    while (pos <= tmp.len) {
        const char *nl = memchr(tmp.data + pos, '\n', tmp.len - pos);
        size_t end = nl ? (size_t)(nl - tmp.data) : tmp.len;
        size_t seg_start = pos;
        size_t last_s = pos;
        size_t last_e = pos;
        for (size_t k = pos; k <= end; k++) {
            if (k == end || tmp.data[k] == '\r') {
                if (k > seg_start) {
                    last_s = seg_start;
                    last_e = k;
                }
                seg_start = k + 1;
            }
        }
        bb_put(out, tmp.data + last_s, last_e - last_s);
        if (!nl)
            break;
        bb_putc(out, '\n');
        pos = end + 1;
    }
    free(tmp.data);
}

/** @brief True if `hay[0..hlen)` contains `needle[0..nlen)`. */
static bool mem_contains(const char *hay, size_t hlen, const char *needle,
                         size_t nlen) {
    if (nlen == 0)
        return true;
    if (nlen > hlen)
        return false;
    for (size_t i = 0; i <= hlen - nlen; i++) {
        if (hay[i] == needle[0] && memcmp(hay + i, needle, nlen) == 0)
            return true;
    }
    return false;
}

/**
 * @brief Read from `fd` into `out` until `total_ms` elapses, EOF, or
 *        `idle_ms` of silence after receiving at least one byte.
 * @return false on EOF/error.
 */
static bool pump(int fd, byte_buf *out, int total_ms, int idle_ms) {
    long long end = now_ms() + total_ms;
    bool got_any = false;
    char buf[4096];
    for (;;) {
        long long left = end - now_ms();
        if (left <= 0)
            return true;
        int wait_ms = (int)left;
        if (got_any && idle_ms > 0 && idle_ms < wait_ms)
            wait_ms = idle_ms;
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        int r = poll(&pfd, 1, wait_ms);
        if (r < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        if (r == 0)
            return true;
        if (pfd.revents & POLLIN) {
            ssize_t n = read(fd, buf, sizeof buf);
            if (n <= 0)
                return false;
            bb_put(out, buf, (size_t)n);
            got_any = true;
            continue;
        }
        if (pfd.revents & (POLLHUP | POLLERR | POLLNVAL))
            return false;
    }
}

/**
 * @brief What the line editor has announced so far.
 */
typedef struct editor {
    size_t seen;  /**< bytes of the output looked at */
    size_t lines; /**< lines it has accepted */
    bool reading; /**< it is waiting for keys */
    bool known;   /**< the program has such an editor */
} editor;

/** @brief Bring `ed` up to date with the output. */
static void editor_scan(editor *ed, const byte_buf *out) {
    static const char seq[] = "\x1b[?2004";
    static constexpr size_t LEN = sizeof seq - 1;
    for (; ed->seen + LEN < out->len; ed->seen++) {
        const char *p = out->data + ed->seen;
        if (*p != seq[0] || memcmp(p, seq, LEN) != 0)
            continue;
        if (p[LEN] == 'h') {
            ed->reading = ed->known = true;
        } else if (p[LEN] == 'l') {
            ed->reading = false;
            ed->lines++;
        }
    }
}

/** @brief A pause that ends a key sequence, in milliseconds. */
static constexpr int KEY_GAP_MS = 80;

/**
 * @brief Read until the editor waits for keys and has accepted `lines` lines.
 *
 * Gives up after 2 s: a command that reads the terminal itself is running.
 *
 * @param ed      The editor.
 * @param fd      The terminal.
 * @param out     Gets the output.
 * @param lines   How many lines it has to have accepted in all.
 * @param entered The keys before ended a line.  If not, the last of them may
 *                be an ESC, which is a key of its own only if a pause follows.
 * @return false on EOF/error.
 */
static bool editor_wait(editor *ed, int fd, byte_buf *out, size_t lines,
                        bool entered) {
    if (!entered && !pump(fd, out, KEY_GAP_MS, 0))
        return false;
    long long end = now_ms() + 2000;
    for (;;) {
        editor_scan(ed, out);
        if (ed->reading && ed->lines >= lines)
            return pump(fd, out, 20, 1); /* the prompt itself */
        long long left = end - now_ms();
        if (left <= 0)
            return true;
        if (!pump(fd, out, left < 50 ? (int)left : 50, 1))
            return false;
    }
}

/** @brief Write all bytes to `fd`. */
static void write_all(int fd, const char *s, size_t n) {
    while (n) {
        ssize_t w = write(fd, s, n);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        s += w;
        n -= (size_t)w;
    }
}

/** @brief One parsed script command. */
typedef enum cmd_op : uint8_t { OP_SEND, OP_WAIT, OP_EXPECT } cmd_op;

typedef struct cmd {
    cmd_op op;
    char *arg;
} cmd;

/** @brief Read all script lines from stdin so `send` can peek ahead. */
static cmd *read_script(size_t *ncmd_out) {
    cmd *list = nullptr;
    size_t n = 0;
    size_t cap = 0;
    char line[4096];
    while (fgets(line, sizeof line, stdin)) {
        size_t len = strlen(line);
        while (len && (line[len - 1] == '\n' || line[len - 1] == '\r'))
            line[--len] = '\0';
        if (!len || line[0] == '#')
            continue;
        char *sp = strchr(line, ' ');
        size_t oplen = sp ? (size_t)(sp - line) : len;
        const char *arg = sp ? sp + 1 : "";
        cmd_op op;
        if (oplen == 4 && memcmp(line, "send", 4) == 0)
            op = OP_SEND;
        else if (oplen == 4 && memcmp(line, "wait", 4) == 0)
            op = OP_WAIT;
        else if (oplen == 6 && memcmp(line, "expect", 6) == 0)
            op = OP_EXPECT;
        else
            continue;
        if (n == cap) {
            cap = cap ? cap * 2 : 32;
            list = realloc(list, cap * sizeof *list);
            if (!list)
                abort();
        }
        list[n].op = op;
        list[n].arg = strdup(arg);
        if (!list[n].arg)
            abort();
        n++;
    }
    *ncmd_out = n;
    return list;
}

int main(int argc, char **argv) {
    int cols = 80;
    int argi = 1;
    if (argi + 1 < argc && strcmp(argv[argi], "-c") == 0) {
        cols = atoi(argv[argi + 1]);
        if (cols < 1)
            cols = 80;
        argi += 2;
    }
    if (argi >= argc) {
        fprintf(stderr, "usage: ptydrive [-c COLS] program [args...]\n");
        return 2;
    }

    int status = 1;
    byte_buf out = {0};
    byte_buf tmp = {0};
    size_t ncmd = 0;
    cmd *cmds = read_script(&ncmd);

    int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0 || grantpt(master) < 0 || unlockpt(master) < 0) {
        perror("ptydrive: posix_openpt");
        goto cleanup;
    }
    const char *sname = ptsname(master);
    if (!sname) {
        perror("ptydrive: ptsname");
        goto cleanup;
    }
#ifdef __MVS__
    /*
     * A z/OS pty slave is tagged IBM-1047 text, so the ASCII program
     * under test has its terminal I/O converted to EBCDIC on the way out
     * and back on the way in, as it does under sshd. Convert this end of
     * the pty the same way, as sshd does, so that the script and the
     * transcript are ASCII and the program sees what a user's session
     * gives it. Without this, every byte read here is EBCDIC.
     */
    struct f_cnvrt cvt = {.cvtcmd = SETCVTON, .pccsid = 819, .fccsid = 1047};
    if (fcntl(master, F_CONTROL_CVT, &cvt) < 0) {
        perror("ptydrive: F_CONTROL_CVT");
        goto cleanup;
    }
#endif
    char slave_path[256];
    snprintf(slave_path, sizeof slave_path, "%s", sname);

    struct winsize ws = {.ws_row = 24, .ws_col = (unsigned short)cols};
    (void)ioctl(master, TIOCSWINSZ, &ws);

    pid_t pid = fork();
    if (pid < 0) {
        perror("ptydrive: fork");
        goto cleanup;
    }
    if (pid == 0) {
        close(master);
        setsid();
        int slave = open(slave_path, O_RDWR);
        if (slave < 0)
            _exit(126);
#ifdef TIOCSCTTY
        (void)ioctl(slave, TIOCSCTTY, 0);
#endif
        (void)ioctl(slave, TIOCSWINSZ, &ws);
        /*
         * Give the terminal the special characters an ssh client sends
         * from an ordinary terminal, which are also a Linux pty's
         * defaults. A bare z/OS pty has quit on ^V, so a ^V the test
         * types would raise SIGQUIT and flush the input after it, which
         * no user logged in with ssh ever sees.
         */
        struct termios tio;
        if (tcgetattr(slave, &tio) == 0) {
            tio.c_cc[VINTR] = 0x03;  /* ^C */
            tio.c_cc[VQUIT] = 0x1c;  /* ^\ */
            tio.c_cc[VERASE] = 0x7f; /* ^? */
            tio.c_cc[VKILL] = 0x15;  /* ^U */
            tio.c_cc[VEOF] = 0x04;   /* ^D */
            tio.c_cc[VSUSP] = 0x1a;  /* ^Z */
            tio.c_cc[VSTART] = 0x11; /* ^Q */
            tio.c_cc[VSTOP] = 0x13;  /* ^S */
            (void)tcsetattr(slave, TCSANOW, &tio);
        }
        dup2(slave, 0);
        dup2(slave, 1);
        dup2(slave, 2);
        if (slave > 2)
            close(slave);
        setenv("TERM", "vt100", 1);
        execvp(argv[argi], argv + argi);
        _exit(127);
    }

    size_t mark = 0;
    bool ok = true;
    editor ed = {0};
    size_t lines = 0;    /* the editor has to have accepted before a send */
    bool entered = true; /* the last send had an Enter in it */
    bool alive = pump(master, &out, 300, 20);
    editor_scan(&ed, &out);

    for (size_t i = 0; i < ncmd; i++) {
        if (cmds[i].op == OP_SEND) {
            mark = out.len;
            decode_escapes(cmds[i].arg, &tmp);
            editor_scan(&ed, &out);
            lines = ed.lines;
            entered = memchr(tmp.data, '\r', tmp.len) != nullptr;
            if (ed.reading && entered)
                lines++;
            write_all(master, tmp.data, tmp.len);
            cmd_op next = i + 1 < ncmd ? cmds[i + 1].op : OP_WAIT;
            if (next == OP_SEND && alive)
                alive = ed.known
                            ? editor_wait(&ed, master, &out, lines, entered)
                            : pump(master, &out, 150, 15);
            else if (next == OP_WAIT && alive)
                alive = pump(master, &out, 150, 15);
        } else if (cmds[i].op == OP_WAIT) {
            int ms = (int)(strtod(cmds[i].arg, nullptr) * 1000.0);
            if (ms > 0 && alive)
                alive = pump(master, &out, ms, 0);
        } else if (cmds[i].op == OP_EXPECT) {
            size_t wlen = strlen(cmds[i].arg);
            long long end = now_ms() + 5000;
            bool found = false;
            for (;;) {
                clean_output(out.data + mark, out.len - mark, &tmp);
                if (mem_contains(tmp.data, tmp.len, cmds[i].arg, wlen)) {
                    found = true;
                    break;
                }
                long long left = end - now_ms();
                if (!alive || left <= 0)
                    break;
                alive = pump(master, &out, left < 50 ? (int)left : 50, 5);
            }
            if (!found) {
                fprintf(stderr, "ptydrive: expected '%s'\n", cmds[i].arg);
                ok = false;
            } else if (alive) {
                /* Let the command and next prompt settle before next send. */
                bool next_send = i + 1 < ncmd && cmds[i + 1].op == OP_SEND;
                alive = ed.known && next_send
                            ? editor_wait(&ed, master, &out, lines, entered)
                            : pump(master, &out, 120, 20);
            }
        }
    }

    if (alive)
        (void)pump(master, &out, 200, 15);
    (void)kill(pid, SIGHUP);
    close(master);
    master = -1;
    int st = 0;
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
        ;

    clean_output(out.data, out.len, &tmp);
    if (tmp.len)
        (void)fwrite(tmp.data, 1, tmp.len, stdout);
    status = ok ? 0 : 1;

cleanup:
    if (master >= 0)
        close(master);
    for (size_t i = 0; i < ncmd; i++)
        free(cmds[i].arg);
    free(cmds);
    free(out.data);
    free(tmp.data);
    return status;
}
