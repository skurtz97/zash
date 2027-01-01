/**
 * @file redir.c
 * @brief Redirection.
 *
 * Every redirection is first resolved to a descriptor, a duplicate, or a
 * close.  It is then either applied to the shell's own descriptors (for
 * builtins, functions and compound commands) or recorded in an fd plan
 * that describes the descriptors of a child about to be spawned, leaving
 * the shell's untouched.
 */
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "exec.h"
#include "var.h"
#include "expand.h"

/* A here-document up to this size fits in a pipe without blocking. */
#ifdef PIPE_BUF
static constexpr size_t HEREDOC_PIPE_MAX = (size_t)PIPE_BUF;
#else
static constexpr size_t HEREDOC_PIPE_MAX = 512; /* _POSIX_PIPE_BUF */
#endif

/**
 * @brief Where shell-private descriptors start: above everything a script can
 * name.
 */
static constexpr int PRIVATE_FD = SYS_NFD;

/**
 * @brief What a redirection turned out to refer to.
 */
typedef enum resolved : uint8_t {
    RK_ERROR,
    RK_FD,    /**< a newly opened descriptor, to be closed after use */
    RK_DUP,   /**< an existing descriptor number */
    RK_CLOSE, /**< n>&- */
} resolved;

/**
 * @brief The innermost set of redirections applied to the shell itself.
 */
redirsave *redir_top;
/**
 * @brief Bit i is set when descriptor i (0..9) is open.  z/OS spawn() must not
 * be asked to pass on a descriptor that is closed.
 */
unsigned fd_open_mask;

/**
 * @brief Record in #fd_open_mask that a low descriptor was opened or closed.
 */
static void note_fd(int fd, bool open) {
    if (fd < SYS_NFD) {
        if (open)
            fd_open_mask |= 1u << fd;
        else
            fd_open_mask &= ~(1u << fd);
    }
}

/**
 * @brief Open a descriptor from which a here-document's text can be read.
 *
 * A short document is written into a pipe, which costs no file.  A long
 * one, which could block the pipe, goes to an unlinked temporary file.
 *
 * @param r      The here-document redirection.
 * @param left   Receives the name of the staging file when it was created and
 *               could not be unlinked, or stays empty.
 * @param leftsz Capacity of `left`.
 * @return A readable descriptor, or -1.
 */
static int heredoc_open(const redir *r, char *left, size_t leftsz) {
    int in = -1;  /* what the command reads */
    int out = -1; /* what the text is written to */
    const char *text;
    size_t len;
    if (r->op == R_HERESTR) {
        /* <<< word: the word expanded as a double-quoted string would be,
         * tilde first, and a newline. */
        strbuf sb;
        sb_init(&sb, &scratch);
        sb_puts(&sb, expand_string(r->target->parts, XS_TILDE));
        sb_putc(&sb, '\n');
        len = sb.len;
        text = sb_cstr(&sb);
    } else {
        text = expand_string(r->target->parts, 0);
        len = strlen(text);
    }
    if (len <= HEREDOC_PIPE_MAX) {
        int p[2];
        if (sys_pipe(p) < 0)
            return -1;
        in = p[0];
        out = p[1];
        if (!write_all(out, text, len)) {
            close(in);
            in = -1;
        }
        goto cleanup;
    }
    /* The helper closes its staging descriptor on failure and places the
     * created pathname in `left` when it may remain linked.  The command must
     * not run with a document still reachable by name. */
    out = sh_tmpfile_unlinked(var_get("TMPDIR"), "zash", left, leftsz);
    if (out < 0)
        return -1;
    if (SYS_MVS)
        sys_tmp_tag(out);
    if (write_all(out, text, len) && lseek(out, 0, SEEK_SET) == 0)
        in = sys_dupfd(out, PRIVATE_FD);

cleanup:
    close(out);
    return in;
}

/**
 * @brief Open an output file under `set -C`.
 *
 * O_EXCL makes the check and the creation one step, so the `set -C; echo $$ >
 * lock` idiom has one winner.  A file that exists and is not a regular file
 * (/dev/null, a FIFO) is opened as usual, as bash does.
 *
 * @param path The file name.
 * @return A descriptor, or -1 with errno set (EEXIST if the file exists).
 */
static int open_noclobber(const char *path) {
    int fd = sys_open(path, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd >= 0 || errno != EEXIST)
        return fd;
    struct stat st;
    if (stat(path, &st) == 0 && !S_ISREG(st.st_mode))
        return sys_open(path, O_WRONLY, 0666);
    errno = EEXIST;
    return -1;
}

/**
 * @brief Open the file a redirection names, honouring `noclobber`.
 * @param r    The redirection (its operator decides the open mode).
 * @param path The expanded file name.
 * @return A descriptor, or -1 with errno set.
 */
static int open_file(const redir *r, const char *path) {
    int flags;
    switch (r->op) {
    case R_IN:
        flags = O_RDONLY;
        break;
    case R_RDWR:
        flags = O_RDWR | O_CREAT;
        break;
    case R_APPEND:
        flags = O_WRONLY | O_CREAT | O_APPEND;
        break;
    case R_OUT:
        if (opt.noclobber)
            return open_noclobber(path);
        [[fallthrough]];
    default:
        flags = O_WRONLY | O_CREAT | O_TRUNC;
        break;
    }
    return sys_open(path, flags, 0666);
}

/**
 * @brief The `_TAG_REDIR_*` setting that governs a redirection.
 *
 * `_TAG_REDIR_IN` governs `<` on descriptor 0, `_TAG_REDIR_OUT` output
 * to descriptor 1 and `_TAG_REDIR_ERR` output to descriptor 2, as in the
 * z/OS shell.  Other descriptors get the default treatment only.
 */
static tag_mode redir_tag_mode(const redir *r) {
    if (r->op == R_IN)
        return r->fd == 0 ? tag_redir[TAG_IN] : TAG_UNSET;
    if (r->fd == 1 || r->fd == 2)
        return tag_redir[r->fd == 2 ? TAG_ERR : TAG_OUT];
    return TAG_UNSET;
}

/**
 * @brief Apply file tagging and conversion control to a redirection's
 *        newly opened file (z/OS. See sys_redir_tag()).
 * @param r    The redirection.
 * @param path The file's name.
 * @param fd   The descriptor it opened.
 */
static void redir_tag(const redir *r, const char *path, int fd) {
    bool created = r->op == R_OUT || r->op == R_CLOBBER || r->op == R_APPEND;
    tag_stream stream = r->op == R_IN ? TAG_IN : r->fd == 2 ? TAG_ERR : TAG_OUT;
    sys_redir_tag(fd, path, stream, redir_tag_mode(r), created);
}

/**
 * @brief Report a problem with a redirection.
 *
 * For a planned command it goes where the plan sends that command's
 * standard error so far: `cmd 2>/dev/null <missing` reports nothing.
 *
 * @param p   The plan, or nullptr for a redirection of the shell itself.
 * @param fmt printf() format.
 */
static void redir_warn(const fdplan *p, const char *fmt, ...) PRINTFLIKE(2, 3);
static void redir_warn(const fdplan *p, const char *fmt, ...) {
    int saved = p ? err_redirect(plan_errfd(p)) : 0;
    va_list ap;
    va_start(ap, fmt);
    sh_vwarn(fmt, ap);
    va_end(ap);
    if (p)
        err_restore(saved);
}

/**
 * @brief Open an MVS data set (`//'...'`) or DD (`//DD:...`) for redirection.
 *
 * Kept out of the UNIX hot path: only reached for an MVS_PATH().
 */
static resolved resolve_mvs(const redir *r, const char *target, int *fdp,
                            void **mvs_out, const fdplan *p, char *left,
                            size_t leftsz) {
    char err[128] = {};
    switch (r->op) {
    case R_IN:
        *fdp = sys_mvs_open_in(target, var_get("TMPDIR"), err, sizeof err, left,
                               leftsz);
        break;
    case R_OUT:
    case R_CLOBBER:
    case R_APPEND:
        *fdp = sys_mvs_open_out(target, r->op == R_APPEND,
                                r->op == R_OUT && opt.noclobber,
                                var_get("TMPDIR"), mvs_out, left, leftsz);
        break;
    default:
        errno = ENOTSUP;
        *fdp = -1;
        break;
    }
    if (*fdp < 0) {
        int errnum = errno;
        const char *verb = r->op == R_IN ? "open" : "create";
        const char *why = sh_tmpfile_error(errnum, left);
        if (*left)
            redir_warn(p,
                       "cannot %s %s: %s (temporary file created as %s may "
                       "remain linked)",
                       verb, target, why, left);
        else if (*err)
            redir_warn(p, "cannot %s %s: %s: %s", verb, target, why, err);
        else
            redir_warn(p, "cannot %s %s: %s", verb, target, why);
        errno = errnum;
        return RK_ERROR;
    }
    return RK_FD;
}

/**
 * @brief Add a data set to a list, unless `handle` is nullptr.
 * @param max How many redirections the command has (sizes the list).
 */
static void mvs_outs_add(mvs_outs *o, void *handle, int max) {
    if (!SYS_MVS || !handle)
        return;
    if (!o->v)
        o->v = arena_alloc(&scratch, (size_t)max * sizeof *o->v);
    o->v[o->n++] = handle;
}

/**
 * @brief Write the staged data sets, or give them up, and empty the list.
 * @return false if one could not be written (a message has been printed).
 */
UNITY_STATIC bool mvs_outs_finish(mvs_outs *o, bool commit) {
    bool ok = true;
    if (SYS_MVS) {
        for (int i = 0; i < o->n; i++)
            ok &= sys_mvs_close_out(o->v[i], commit);
    }
    *o = (mvs_outs){};
    return ok;
}

/** The signal that interrupted the last failed redirection, or 0. */
int redir_interrupted;

/**
 * @brief The status of a command whose redirections failed: 128 plus the
 *        signal if a trapped signal interrupted an open, else 2.
 *
 * Reading it clears the record.
 */
UNITY_STATIC int redir_fail_status(void) {
    int sig = redir_interrupted;
    redir_interrupted = 0;
    return sig ? 128 + sig : 2;
}

/**
 * @brief Work out what a redirection refers to, reporting any error.
 * @param r       The redirection.
 * @param fdp     Receives a descriptor for RK_FD and RK_DUP.
 * @param mvs_out Receives a staged MVS output handle, or nullptr.
 * @param p       The plan it is for, or nullptr (redir_warn()).
 * @return The kind of result.
 */
static resolved resolve(const redir *r, int *fdp, void **mvs_out,
                        const fdplan *p) {
    *mvs_out = nullptr;
    char left[PATH_MAX] = {};
    if (r->op == R_HERE || r->op == R_HERESTR) {
        *fdp = heredoc_open(r, left, sizeof left);
        if (*fdp < 0) {
            int errnum = errno;
            const char *why = sh_tmpfile_error(errnum, left);
            if (*left)
                redir_warn(p,
                           "cannot create here-document: %s (temporary file "
                           "created as %s may remain linked)",
                           why, left);
            else
                redir_warn(p, "cannot create here-document: %s", why);
            errno = errnum;
            return RK_ERROR;
        }
        return RK_FD;
    }
    const char *target = expand_string(r->target->parts, XS_TILDE);
    if (r->op == R_DUPIN || r->op == R_DUPOUT) {
        if (streq(target, "-"))
            return RK_CLOSE;
        long n;
        if (!parse_long(target, &n) || n < 0 || n >= SYS_NFD) {
            redir_warn(p, "%s: bad file descriptor", target);
            return RK_ERROR;
        }
        *fdp = (int)n;
        return RK_DUP;
    }
    if (MVS_PATH(target))
        return resolve_mvs(r, target, fdp, mvs_out, p, left, sizeof left);
    /*
     * In a plan nothing has moved yet: in `cat 9<&0 </dev/fd/9` the
     * child's 9 is still the shell's 0.  Open what N will be, as the
     * redirections are made left to right.
     */
    char devfd[sizeof "/dev/fd/" + 12];
    /* /dev/stdin, /dev/stdout and /dev/stderr are /dev/fd/0-2, so that a
     * plan maps them too: in `echo x | cat </dev/stdin` the shell's own
     * stdin is not cat's.  On z/OS they also link to /proc/self/fd/N,
     * which cannot be opened on a pipe (EDC5122I), while /dev/fd/N can. */
    static const char *const stdnames[] = {
        "/dev/stdin",
        "/dev/stdout",
        "/dev/stderr",
    };
    for (int k = 0; k < 3; k++) {
        if (streq(target, stdnames[k])) {
            snprintf(devfd, sizeof devfd, "/dev/fd/%d", k);
            target = devfd;
        }
    }
    if (p && STR_PREFIX(target, "/dev/fd/") && is_digit(target[8]) &&
        !target[9]) {
        int n = target[8] - '0';
        if (p->map[n] == FD_CLOSED) {
            errno = EBADF;
            redir_warn(p, "cannot open %s: %s", target, strerror(errno));
            return RK_ERROR;
        }
        if (p->map[n] != n) {
            snprintf(devfd, sizeof devfd, "/dev/fd/%d", p->map[n]);
            target = devfd;
        }
    }
    /*
     * Opening a FIFO waits for its other end.  A signal that interrupts it
     * and whose trap can run ends the redirection quietly with 128 plus the
     * signal, as it would end `wait`, and the trap runs after the command:
     * `trap 'exit 1' INT; read x <fifo` must stop on ^C.  Any other
     * interruption (SIGCHLD, a trap that cannot run yet) retries.
     */
    if (SYS_MVS && redir_tag_mode(r) == TAG_UNSET)
        sys_fifo_tag(target);
    while ((*fdp = open_file(r, target)) < 0 && errno == EINTR) {
        if (trap_pending && trap_can_run()) {
            redir_interrupted = (int)trap_pending;
            return RK_ERROR;
        }
        if (opt.interactive && trap_pending == SIGINT)
            break;
    }
    if (*fdp < 0) {
        redir_warn(p, "cannot %s %s: %s", r->op == R_IN ? "open" : "create",
                   target, strerror(errno));
        return RK_ERROR;
    }
    if (r->op != R_IN)
        read_sync_file(*fdp);
    if (SYS_MVS)
        redir_tag(r, target, *fdp);
    return RK_FD;
}

/**
 * @brief Number of redirections in a list.
 */
static int count_redirs(const redir *r) {
    int n = 0;
    for (; r; r = r->next)
        n++;
    return n;
}

/* ---- applying redirections to the shell itself ----------------------- */

/**
 * @brief Has descriptor `fd` already been saved in this set?
 */
static bool is_saved(const redirsave *sv, int fd) {
    for (int i = 0; i < sv->n; i++) {
        if (sv->e[i].fd == fd)
            return true;
    }
    return false;
}

/**
 * @brief Remember a descriptor so that redir_pop() can put it back.
 * @param sv         The save set.
 * @param fd         The descriptor about to be changed.
 * @param was_closed It is not open now, so "putting it back" means closing.
 * @return false if the descriptor could not be duplicated (e.g. EMFILE).
 */
static bool save_fd(redirsave *sv, int fd, bool was_closed) {
    if (is_saved(sv, fd))
        return true;
    int copy = -1;
    if (!was_closed) {
        copy = sys_dupfd(fd, PRIVATE_FD);
        if (copy < 0 && errno != EBADF) {
            sh_warn("%d: cannot save descriptor: %s", fd, strerror(errno));
            return false;
        }
    }
    sv->e[sv->n].fd = fd;
    sv->e[sv->n].copy = copy;
    sv->n++;
    return true;
}

/**
 * @brief Start a save set with room for `max` descriptors and make it
 * innermost.
 */
static void begin_save(redirsave *sv, int max) {
    sv->e = arena_alloc(&scratch, (size_t)(max ? max : 1) * sizeof *sv->e);
    sv->n = 0;
    sv->outs = (mvs_outs){};
    sv->stdin_set = false;
    sv->prev = redir_top;
    redir_top = sv;
}

static bool redir_pop_ex(bool keep, bool commit);

/**
 * @brief Apply a list of redirections to the shell's own descriptors.
 *
 * The previous state of each descriptor touched is saved in `sv`. Undo
 * with redir_pop().  On failure everything done so far is undone.
 *
 * @param list The redirections.
 * @param sv   Caller-provided save set.
 * @return false if a redirection failed (a message has been printed).
 */
UNITY_STATIC bool redir_push(const redir *list, redirsave *sv) {
    /* A command substitution without a fork collects in memory, not on
     * descriptor 1, so moving 1 needs the real subshell, and so does
     * copying it: `f 2>&1` must send f's errors where its output goes.  A
     * duplication from a word that is not a plain number may be from 1. */
    for (const redir *r = list; r && forkless_active(); r = r->next) {
        bool dup = r->op == R_DUPOUT || r->op == R_DUPIN;
        const char *src = dup && r->target ? r->target->plain : nullptr;
        if (r->fd == 1 || (dup && (!src || streq(src, "1"))))
            forkless_need_fork();
    }
    int opened = -1; /* a descriptor from resolve(), ours to close */
    int max = count_redirs(list);
    begin_save(sv, max);
    for (const redir *r = list; r; r = r->next) {
        if (r->fd == 0)
            sv->stdin_set = true; /* stdin_redirected() in exec.c */
    }
    for (const redir *r = list; r; r = r->next) {
        int src = -1;
        void *mvs_out = nullptr;
        resolved k = resolve(r, &src, &mvs_out, nullptr);
        if (k == RK_ERROR)
            goto fail;
        if (k == RK_FD)
            opened = src;
        mvs_outs_add(&sv->outs, mvs_out, max);
        if (k == RK_DUP && src == r->fd)
            continue;
        if (r->fd == read_ahead_fd)
            read_sync(); /* before the descriptor names another file */
        if (k == RK_FD && src == r->fd) {
            /* open() returned the very descriptor wanted, so it was
             * closed before. It only needs close-on-exec cleared. */
            opened = -1;
            (void)save_fd(sv, r->fd, true);
            fcntl(src, F_SETFD, 0);
            note_fd(r->fd, true);
            continue;
        }
        if (!save_fd(sv, r->fd, false))
            goto fail;
        if (k == RK_CLOSE) {
            close(r->fd);
            note_fd(r->fd, false);
            continue;
        }
        if (dup2(src, r->fd) < 0) {
            sh_warn("%d: bad file descriptor", src);
            goto fail;
        }
        if (opened >= 0)
            close(opened);
        opened = -1;
        note_fd(r->fd, true);
    }
    return true;

fail:
    if (opened >= 0)
        close(opened);
    (void)redir_pop_ex(false, false);
    return false;
}

/**
 * @brief Redirect one descriptor of the shell to another, saving the old one.
 * @param sv  Caller-provided save set.
 * @param fd  Descriptor to replace.
 * @param src Descriptor to put there. It is consumed (closed).
 */
UNITY_STATIC void redir_push_fd(redirsave *sv, int fd, int src) {
    if (fd == read_ahead_fd)
        read_sync();
    begin_save(sv, 1);
    if (!save_fd(sv, fd, false)) {
        close(src);
        (void)redir_pop(false);
        sh_error("%d: cannot redirect descriptor", fd);
    }
    dup2(src, fd);
    close(src);
    note_fd(fd, true);
}

/**
 * @brief Undo the most recent redir_push(), committing or aborting any staged
 *        MVS output redirections.
 * @return false if a staged MVS output could not be committed (a message
 *         has been printed).
 */
static bool redir_pop_ex(bool keep, bool commit) {
    redirsave *sv = redir_top;
    bool ok = true;
    if (sv->outs.n && commit && !keep)
        out_flush(&out1);
    for (int i = sv->n; i-- > 0;) {
        int fd = sv->e[i].fd;
        int copy = sv->e[i].copy;
        if (copy == SAVE_FORGOTTEN)
            continue;
        if (!keep && fd == read_ahead_fd)
            read_sync();
        if (keep) {
            if (copy >= 0)
                close(copy);
        } else if (copy >= 0) {
            dup2(copy, fd);
            close(copy);
            note_fd(fd, true);
        } else {
            close(fd);
            note_fd(fd, false);
        }
    }
    if (SYS_MVS && sv->outs.n && keep) {
        sh_warn("exec: MVS output redirection cannot persist across exec");
        commit = false;
        ok = false;
    }
    ok &= mvs_outs_finish(&sv->outs, commit);
    redir_top = sv->prev;
    return ok;
}

/**
 * @brief Undo the most recent redir_push().
 *
 * An MVS data set or DD named by `>` or `>>` is written only now, from the
 * staging file, so this is where RACF or a full data set refuses it.  The
 * caller turns false into a failing status, as run_external() does for an
 * external command.
 *
 * @param keep Leave the redirections in force (the `exec` builtin) and
 *             only discard the saved copies.
 * @return false if a staged MVS output could not be written.
 */
UNITY_STATIC bool redir_pop(bool keep) {
    return redir_pop_ex(keep, true);
}

/**
 * @brief Give up putting back what the innermost redir_push() replaced.
 *
 * For a command after which this process runs nothing (EV_EXIT): the
 * saved copies are only kept to be put back, and holding them can keep a
 * pipe open.  `$( f >&- & )` would wait for f, because f's copy of the
 * substitution's pipe outlived the `>&-`.  The redirections stay as they
 * are when the set is popped.
 */
UNITY_STATIC void redir_forget_saved(void) {
    redirsave *sv = redir_top;
    for (int i = 0; i < sv->n; i++) {
        if (sv->e[i].copy >= 0)
            close(sv->e[i].copy);
        sv->e[i].copy = SAVE_FORGOTTEN;
    }
}

/**
 * @brief Undo redirections until `to` is the innermost set again.
 */
void redir_unwind(redirsave *to) {
    while (redir_top != to)
        (void)redir_pop(false);
}

/* ---- planning redirections for a child ------------------------------- */

/**
 * @brief Start a descriptor plan in which the child inherits 0..9 unchanged.
 * @param p   The plan.
 * @param in  Descriptor for the child's stdin, or -1.
 * @param out Descriptor for the child's stdout, or -1.
 */
UNITY_STATIC void plan_init(fdplan *p, int in, int out) {
    for (int i = 0; i < SYS_NFD; i++)
        p->map[i] = i;
    if (in >= 0)
        p->map[0] = in;
    if (out >= 0)
        p->map[1] = out;
    p->temps = nullptr;
    p->ntemps = 0;
    p->outs = (mvs_outs){};
}

/**
 * @brief Add one redirection to a plan.
 * @param p   The plan.
 * @param r   The redirection.
 * @param max How many redirections the command has (sizes the arrays).
 * @return false if it failed (a message has been printed).
 */
static bool plan_one(fdplan *p, const redir *r, int max) {
    int src = -1;
    void *mvs_out = nullptr;
    resolved k = resolve(r, &src, &mvs_out, p);
    mvs_outs_add(&p->outs, mvs_out, max);
    switch (k) {
    case RK_ERROR:
        return false;
    case RK_FD:
        if (src == r->fd) {
            /* Keep plan sources distinct from the slots they fill, so
             * "inherit descriptor n" never means a temporary. */
            int moved = sys_dupfd(src, PRIVATE_FD);
            if (moved < 0) {
                close_err(src);
                redir_warn(p, "%d: cannot duplicate descriptor: %s", r->fd,
                           strerror(errno));
                return false;
            }
            close(src);
            src = moved;
        }
        p->temps[p->ntemps++] = src;
        p->map[r->fd] = src;
        break;
    case RK_DUP:
        if (src == r->fd)
            break;
        if (p->map[src] == FD_CLOSED ||
            (p->map[src] == src && fcntl(src, F_GETFD) < 0)) {
            redir_warn(p, "%d: bad file descriptor", src);
            return false;
        }
        p->map[r->fd] = p->map[src];
        break;
    case RK_CLOSE:
        p->map[r->fd] = FD_CLOSED;
        break;
    }
    return true;
}

/**
 * @brief Add a command's redirections to a plan.
 *
 * Files are opened in the shell, but the shell's descriptors 0..9 are not
 * changed: the plan only records which descriptor the child should get in
 * each slot.  A failed redirection is reported where the plan sends the
 * command's standard error so far, as it would be if the redirections
 * were made one by one: `cmd 2>/dev/null <missing` reports nothing, as in
 * other shells.  An error while expanding a word (`>${u?}`) is the
 * shell's own and is reported on its standard error.  The descriptors
 * opened so far are closed before it is passed on.
 *
 * @param p    The plan.
 * @param list The redirections.
 * @return false if a redirection failed (a message has been printed).
 */
UNITY_STATIC bool plan_redirs(fdplan *p, const redir *list) {
    int max = count_redirs(list);
    if (!max)
        return true;
    p->temps = arena_alloc(&scratch, (size_t)max * sizeof *p->temps);
    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf)) {
        exc_handler = prev;
        plan_close(p);
        (void)plan_finish(p, false);
        exc_raise(exc_code);
    }
    exc_catch(&jl);
    bool ok = true;
    for (const redir *r = list; ok && r; r = r->next)
        ok = plan_one(p, r, max);
    exc_handler = prev;
    return ok;
}

/**
 * @brief Where a plan sends the command's standard error, for err_redirect().
 * @return A descriptor, or #OUT_NULL when it is closed.
 */
UNITY_STATIC int plan_errfd(const fdplan *p) {
    return p->map[2] == FD_CLOSED ? OUT_NULL : p->map[2];
}

/**
 * @brief Close the descriptors that were opened for a plan.
 */
UNITY_STATIC void plan_close(fdplan *p) {
    for (int i = 0; i < p->ntemps; i++)
        close(p->temps[i]);
    p->ntemps = 0;
}

/**
 * @brief Commit or abort any staged MVS output redirections in a plan.
 * @return false if committing to an MVS target failed.
 */
UNITY_STATIC bool plan_finish(fdplan *p, bool commit) {
    return mvs_outs_finish(&p->outs, commit);
}

/**
 * @brief Make the shell's own descriptors match a plan.
 *
 * Used only immediately before exec() replaces the shell, so nothing is
 * saved.
 */
UNITY_STATIC void plan_apply(fdplan *p) {
    read_sync(); /* while its descriptor is still where it was */
    /* Move every source out of the 0..9 range so no dup2 below can
     * overwrite a descriptor that is still needed. */
    for (int i = 0; i < SYS_NFD; i++) {
        int src = p->map[i];
        if (src == i || src < 0 || src >= SYS_NFD)
            continue;
        int moved = sys_dupfd(src, PRIVATE_FD);
        if (moved < 0)
            continue;
        for (int j = i; j < SYS_NFD; j++) {
            if (p->map[j] == src)
                p->map[j] = moved;
        }
        for (int t = 0; t < p->ntemps; t++) {
            if (p->temps[t] == src) {
                close(src);
                p->temps[t] = -1;
            }
        }
    }
    for (int i = 0; i < SYS_NFD; i++) {
        if (p->map[i] == FD_CLOSED)
            close(i);
        else if (p->map[i] != i)
            dup2(p->map[i], i);
    }
    for (int t = 0; t < p->ntemps; t++) {
        if (p->temps[t] >= SYS_NFD)
            close(p->temps[t]);
    }
    p->ntemps = 0;
}
