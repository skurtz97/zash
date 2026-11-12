/*
 * redir.c: redirection.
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
#include "expand.h"

/* A here-document up to this size fits in a pipe without blocking. */
#ifdef PIPE_BUF
constexpr size_t HEREDOC_PIPE_MAX = PIPE_BUF;
#else
constexpr size_t HEREDOC_PIPE_MAX = 512; /* _POSIX_PIPE_BUF */
#endif

/* Where shell-private descriptors start. */
constexpr int PRIVATE_FD = SYS_NFD;

enum resolved : unsigned char {
    RK_ERROR,
    RK_FD,   /* a newly opened descriptor, to be closed after use */
    RK_DUP,  /* an existing descriptor number */
    RK_CLOSE /* n>&- */
};

struct redirsave *redir_top;
unsigned fd_open_mask;

static void note_fd(int fd, bool open) {
    if (fd < SYS_NFD) {
        if (open)
            fd_open_mask |= 1u << fd;
        else
            fd_open_mask &= ~(1u << fd);
    }
}

static bool write_all(int fd, const char *s, size_t n) {
    while (n) {
        ssize_t w = write(fd, s, n);
        if (w < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        s += w;
        n -= (size_t)w;
    }
    return true;
}

/* Open a descriptor from which the here-document text can be read. */
static int heredoc_open(const struct redir *r) {
    const char *text = expand_string(r->target->parts, 0);
    size_t len = strlen(text);
    if (len <= HEREDOC_PIPE_MAX) {
        int p[2];
        if (sys_pipe(p) < 0)
            return -1;
        bool ok = write_all(p[1], text, len);
        close(p[1]);
        if (ok)
            return p[0];
        close(p[0]);
        return -1;
    }
    const char *dir = var_get("TMPDIR");
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/zashXXXXXX", dir && *dir ? dir : "/tmp");
    int fd = mkstemp(path);
    if (fd < 0)
        return -1;
    unlink(path);
    if (!write_all(fd, text, len) || lseek(fd, 0, SEEK_SET) < 0) {
        close(fd);
        return -1;
    }
    int copy = sys_dupfd(fd, PRIVATE_FD);
    close(fd);
    return copy;
}

static int open_file(const struct redir *r, const char *path) {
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
        if (opt.noclobber) {
            struct stat st;
            if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
                errno = EEXIST;
                return -1;
            }
        }
        [[fallthrough]];
    default:
        flags = O_WRONLY | O_CREAT | O_TRUNC;
        break;
    }
    return sys_open(path, flags, 0666);
}

/* Work out what a redirection refers to, reporting any error. */
static enum resolved resolve(const struct redir *r, int *fdp) {
    if (r->op == R_HERE) {
        *fdp = heredoc_open(r);
        if (*fdp < 0) {
            sh_warn("cannot create here-document: %s", strerror(errno));
            return RK_ERROR;
        }
        return RK_FD;
    }
    const char *target = expand_string(r->target->parts, XS_TILDE);
    if (r->op == R_DUPIN || r->op == R_DUPOUT) {
        if (!strcmp(target, "-"))
            return RK_CLOSE;
        long n;
        if (!parse_long(target, &n) || n < 0 || n >= SYS_NFD) {
            sh_warn("%s: bad file descriptor", target);
            return RK_ERROR;
        }
        *fdp = (int)n;
        return RK_DUP;
    }
    *fdp = open_file(r, target);
    if (*fdp < 0) {
        sh_warn("cannot %s %s: %s", r->op == R_IN ? "open" : "create", target,
                strerror(errno));
        return RK_ERROR;
    }
    return RK_FD;
}

static int count_redirs(const struct redir *r) {
    int n = 0;
    for (; r; r = r->next)
        n++;
    return n;
}

/* ---- applying redirections to the shell itself ----------------------- */

static bool is_saved(const struct redirsave *sv, int fd) {
    for (int i = 0; i < sv->n; i++) {
        if (sv->e[i].fd == fd)
            return true;
    }
    return false;
}

/* Remember descriptor `fd` so redir_pop can put it back. */
static void save_fd(struct redirsave *sv, int fd, bool was_closed) {
    if (is_saved(sv, fd))
        return;
    int copy = was_closed ? -1 : sys_dupfd(fd, PRIVATE_FD);
    sv->e[sv->n].fd = fd;
    sv->e[sv->n].copy = copy;
    sv->n++;
}

static void begin_save(struct redirsave *sv, int max) {
    sv->e = arena_alloc(&scratch, (size_t)(max ? max : 1) * sizeof *sv->e);
    sv->n = 0;
    sv->prev = redir_top;
    redir_top = sv;
}

bool redir_push(const struct redir *list, struct redirsave *sv) {
    begin_save(sv, count_redirs(list));
    for (const struct redir *r = list; r; r = r->next) {
        int src = -1;
        enum resolved k = resolve(r, &src);
        if (k == RK_ERROR)
            goto fail;
        if (k == RK_DUP && src == r->fd)
            continue;
        if (k == RK_FD && src == r->fd) {
            /* open() returned the very descriptor wanted, so it was
             * closed before; it only needs close-on-exec cleared. */
            save_fd(sv, r->fd, true);
            fcntl(src, F_SETFD, 0);
            note_fd(r->fd, true);
            continue;
        }
        save_fd(sv, r->fd, false);
        if (k == RK_CLOSE) {
            close(r->fd);
            note_fd(r->fd, false);
            continue;
        }
        if (dup2(src, r->fd) < 0) {
            sh_warn("%d: bad file descriptor", src);
            if (k == RK_FD)
                close(src);
            goto fail;
        }
        if (k == RK_FD)
            close(src);
        note_fd(r->fd, true);
    }
    return true;
fail:
    redir_pop(false);
    return false;
}

/* Redirect one descriptor to `src`, which is consumed. */
void redir_push_fd(struct redirsave *sv, int fd, int src) {
    begin_save(sv, 1);
    save_fd(sv, fd, false);
    dup2(src, fd);
    close(src);
    note_fd(fd, true);
}

/*
 * Undo the most recent redir_push.  With `keep` the redirections stay in
 * force (the `exec` builtin) and only the saved copies are discarded.
 */
void redir_pop(bool keep) {
    struct redirsave *sv = redir_top;
    for (int i = sv->n; i-- > 0;) {
        int fd = sv->e[i].fd;
        int copy = sv->e[i].copy;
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
    redir_top = sv->prev;
}

void redir_unwind(struct redirsave *to) {
    while (redir_top != to)
        redir_pop(false);
}

/* ---- planning redirections for a child ------------------------------- */

void plan_init(struct fdplan *p, int in, int out) {
    for (int i = 0; i < SYS_NFD; i++)
        p->map[i] = i;
    if (in >= 0)
        p->map[0] = in;
    if (out >= 0)
        p->map[1] = out;
    p->temps = nullptr;
    p->ntemps = 0;
}

bool plan_redirs(struct fdplan *p, const struct redir *list) {
    int max = count_redirs(list);
    if (max)
        p->temps = arena_alloc(&scratch, (size_t)max * sizeof *p->temps);
    for (const struct redir *r = list; r; r = r->next) {
        int src = -1;
        switch (resolve(r, &src)) {
        case RK_ERROR:
            return false;
        case RK_FD:
            if (src == r->fd) {
                /* Keep plan sources distinct from the slots they fill, so
                 * "inherit descriptor n" never means a temporary. */
                int moved = sys_dupfd(src, PRIVATE_FD);
                close(src);
                src = moved;
            }
            p->temps[p->ntemps++] = src;
            p->map[r->fd] = src;
            break;
        case RK_DUP:
            p->map[r->fd] = p->map[src];
            break;
        case RK_CLOSE:
            p->map[r->fd] = FD_CLOSED;
            break;
        }
    }
    return true;
}

void plan_close(struct fdplan *p) {
    for (int i = 0; i < p->ntemps; i++)
        close(p->temps[i]);
    p->ntemps = 0;
}

/*
 * Make the shell's own descriptors match the plan.  This is only used
 * immediately before exec() replaces the shell, so nothing is saved.
 */
void plan_apply(struct fdplan *p) {
    /* Move every source out of the 0..9 range so no dup2 below can
     * overwrite a descriptor that is still needed. */
    for (int i = 0; i < SYS_NFD; i++) {
        int src = p->map[i];
        if (src == i || src < 0 || src >= SYS_NFD)
            continue;
        int moved = sys_dupfd(src, PRIVATE_FD);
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
