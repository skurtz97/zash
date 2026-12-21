/**
 * @file runtest.c
 * @brief Parallel C test runner for zash (drop-in replacement for
 * tests/run.sh).
 *
 *     runtest [-v] [-t] [-j N] shell [pattern]
 *
 * Runs tests concurrently in isolated scratch directories using spawn() on
 * z/OS and posix_spawnp() on Linux (zero harness fork()s, zero per-test
 * rm/mkdir/sed/tail/cmp subprocesses).  Normalizes output and compares
 * against .exp files in memory, invoking diff only on failure.
 *
 * -t prints each test's wall time (the slowest TIMING_TOP), the suite's
 * wall time, and the sum of the tests' times, before the summary line.
 */
#ifdef __MVS__
#include <_Nascii.h>
#endif
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

/** @brief Growable byte buffer. */
typedef struct buf {
    char *data;
    size_t len;
    size_t cap;
} buf;

static void buf_put(buf *b, const char *s, size_t n) {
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

/** @brief Recursively remove a directory or file (like `rm -rf`). */
static void rm_rf(const char *path) {
    struct stat st;
    if (lstat(path, &st) < 0)
        return;
    if (!S_ISDIR(st.st_mode)) {
        (void)unlink(path);
        return;
    }
    DIR *d = opendir(path);
    if (d) {
        const struct dirent *e;
        while ((e = readdir(d)) != nullptr) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
                continue;
            char child[PATH_MAX];
            int n = snprintf(child, sizeof child, "%s/%s", path, e->d_name);
            if (n > 0 && (size_t)n < sizeof child)
                rm_rf(child);
        }
        closedir(d);
    }
    (void)rmdir(path);
}

/** @brief Read an entire file into `b`. Returns false on open/read error. */
static bool read_file_all(const char *path, buf *b) {
    b->len = 0;
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return false;
    char tmp[8192];
    for (;;) {
        ssize_t n = read(fd, tmp, sizeof tmp);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            close(fd);
            return false;
        }
        if (n == 0)
            break;
        buf_put(b, tmp, (size_t)n);
    }
    close(fd);
    if (!b->data)
        buf_put(b, "", 0);
    return true;
}

/** @brief Find an executable `name` on PATH into `out`. */
static bool find_on_path(const char *name, char *out, size_t outsz) {
    const char *path = getenv("PATH");
    if (!path)
        return false;
    for (const char *p = path;;) {
        size_t len = strcspn(p, ":");
        int n = snprintf(out, outsz, "%.*s/%s", (int)(len ? len : 1),
                         len ? p : ".", name);
        if (n > 0 && (size_t)n < outsz && access(out, X_OK) == 0)
            return true;
        if (!p[len])
            break;
        p += len + 1;
    }
    return false;
}

/** @brief True if `word` appears as a space-delimited token in `list`. */
static bool in_word_list(const char *list, const char *word) {
    if (!list || !*list)
        return false;
    size_t wlen = strlen(word);
    for (const char *p = list; *p;) {
        while (*p == ' ' || *p == '\t')
            p++;
        const char *s = p;
        while (*p && *p != ' ' && *p != '\t')
            p++;
        if ((size_t)(p - s) == wlen && memcmp(s, word, wlen) == 0)
            return true;
    }
    return false;
}

/** @brief One discovered test case. */
typedef struct test_case {
    char *path; /**< full path to .sh */
    char *name; /**< relative name without .sh, e.g. "posix/redir" */
} test_case;

static int cmp_test_case(const void *a, const void *b) {
    const test_case *ta = a;
    const test_case *tb = b;
    return strcmp(ta->name, tb->name);
}

/** @brief Append sorted *.sh tests from `tests_dir/subdir` into `list`. */
static void collect_dir(const char *tests_dir, const char *subdir,
                        test_case **list, size_t *count, size_t *cap) {
    char dpath[PATH_MAX];
    int dn = snprintf(dpath, sizeof dpath, "%s/%s", tests_dir, subdir);
    if (dn <= 0 || (size_t)dn >= sizeof dpath)
        return;
    DIR *d = opendir(dpath);
    if (!d)
        return;
    size_t start = *count;
    const struct dirent *e;
    while ((e = readdir(d)) != nullptr) {
        size_t nlen = strlen(e->d_name);
        if (nlen <= 3 || strcmp(e->d_name + nlen - 3, ".sh") != 0)
            continue;
        char full[PATH_MAX];
        int fn = snprintf(full, sizeof full, "%s/%s", dpath, e->d_name);
        if (fn <= 0 || (size_t)fn >= sizeof full)
            continue;
        struct stat st;
        if (stat(full, &st) < 0 || !S_ISREG(st.st_mode))
            continue;
        char rel[PATH_MAX];
        snprintf(rel, sizeof rel, "%s/%.*s", subdir, (int)(nlen - 3),
                 e->d_name);
        if (*count == *cap) {
            *cap = *cap ? *cap * 2 : 128;
            *list = realloc(*list, *cap * sizeof **list);
            if (!*list)
                abort();
        }
        (*list)[*count].path = strdup(full);
        (*list)[*count].name = strdup(rel);
        if (!(*list)[*count].path || !(*list)[*count].name)
            abort();
        (*count)++;
    }
    closedir(d);
    if (*count > start + 1)
        qsort(*list + start, *count - start, sizeof **list, cmp_test_case);
}

/** @brief Build a child envp with PWD set and ZASH_PROCSTAT set or removed. */
static char **make_envp(bool procstat, char *pwd_entry) {
    size_t n = 0;
    while (environ[n])
        n++;
    char **envp = malloc((n + 3) * sizeof *envp);
    if (!envp)
        abort();
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        if (strncmp(environ[i], "ZASH_PROCSTAT=", 14) == 0 ||
            strncmp(environ[i], "PWD=", 4) == 0)
            continue;
        envp[k++] = environ[i];
    }
    envp[k++] = pwd_entry;
    if (procstat)
        envp[k++] = "ZASH_PROCSTAT=1";
    envp[k] = nullptr;
    return envp;
}

/** @brief Write all `len` bytes to `fd`, retrying EINTR and short writes. */
static int write_all(int fd, const char *p, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, p + off, len - off);
        if (w < 0 && errno == EINTR)
            continue;
        if (w <= 0)
            return -1;
        off += (size_t)w;
    }
    return 0;
}

/** @brief Spawn `argv` with stdin=`in_fd` and stdout/stderr=`out_fd`. */
static pid_t spawn_child(char *const *argv, char *const *envp, int in_fd,
                         int out_fd) {
#ifdef __MVS__
    int fd_map[3] = {in_fd, out_fd, out_fd};
    struct inheritance inh = {0};
    return spawn(argv[0], 3, fd_map, &inh, (const char **)argv,
                 (const char **)envp);
#else
    posix_spawn_file_actions_t fa;
    posix_spawnattr_t attr;
    bool have_fa = false;
    bool have_attr = false;
    pid_t pid = -1;
    int rc = posix_spawn_file_actions_init(&fa);
    if (rc != 0)
        goto cleanup;
    have_fa = true;
    rc = posix_spawn_file_actions_adddup2(&fa, in_fd, 0);
    if (rc == 0)
        rc = posix_spawn_file_actions_adddup2(&fa, out_fd, 1);
    if (rc == 0)
        rc = posix_spawn_file_actions_adddup2(&fa, out_fd, 2);
    for (int fd = 3; rc == 0 && fd < 10; fd++)
        rc = posix_spawn_file_actions_addclose(&fa, fd);
    if (rc != 0)
        goto cleanup;
    /* Reset inherited ignored signals (e.g. SIGHUP from non-interactive
     * runners) so signal tests see standard defaults. */
    rc = posix_spawnattr_init(&attr);
    if (rc != 0)
        goto cleanup;
    have_attr = true;
    sigset_t def;
    sigemptyset(&def);
    sigaddset(&def, SIGHUP);
    sigaddset(&def, SIGINT);
    sigaddset(&def, SIGQUIT);
    sigaddset(&def, SIGTERM);
    sigaddset(&def, SIGPIPE);
    rc = posix_spawnattr_setsigdefault(&attr, &def);
    if (rc == 0)
        rc = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF);
    if (rc == 0)
        rc = posix_spawnp(&pid, argv[0], &fa, &attr, argv, envp);
cleanup:
    if (have_attr)
        posix_spawnattr_destroy(&attr);
    if (have_fa)
        posix_spawn_file_actions_destroy(&fa);
    if (rc != 0) {
        errno = rc;
        return -1;
    }
    return pid;
#endif
}

/** @brief Check whether `line[0..len)` is a z/OS LE signal banner. */
static bool is_cee5_banner(const char *line, size_t len) {
    static const char mid[] = "S The signal SIG";
    static const char tail[] = " was received.";
    if (len < 8 + sizeof mid - 1 + sizeof tail - 1)
        return false;
    if (memcmp(line, "CEE5", 4) != 0)
        return false;
    for (size_t i = 4; i < 7; i++) {
        if (!isdigit((unsigned char)line[i]))
            return false;
    }
    if (memcmp(line + 7, mid, sizeof mid - 1) != 0)
        return false;
    return memcmp(line + len - (sizeof tail - 1), tail, sizeof tail - 1) == 0;
}

/**
 * @brief Normalize test output: replace script/shell paths and strip z/OS
 *        LE signal banners and EDC message IDs.
 */
static void normalize_output(const char *in, size_t inlen, const char *script,
                             const char *shell, bool zos, buf *out) {
    out->len = 0;
    size_t slen = strlen(script);
    size_t hlen = strlen(shell);
    buf line = {0};
    size_t pos = 0;
    while (pos < inlen) {
        const char *nl = memchr(in + pos, '\n', inlen - pos);
        size_t end = nl ? (size_t)(nl - in) : inlen;
        line.len = 0;
        for (size_t i = pos; i < end;) {
            if (slen && end - i >= slen && memcmp(in + i, script, slen) == 0) {
                buf_put(&line, "SCRIPT", 6);
                i += slen;
            } else if (hlen && end - i >= hlen &&
                       memcmp(in + i, shell, hlen) == 0) {
                buf_put(&line, "SHELL", 5);
                i += hlen;
            } else {
                buf_put(&line, in + i, 1);
                i++;
            }
        }
        if (zos) {
            if (is_cee5_banner(line.data, line.len)) {
                pos = nl ? end + 1 : inlen;
                continue;
            }
            /* Strip first "EDCddddI " and trailing '.' if present. */
            for (size_t i = 0; i + 9 <= line.len; i++) {
                if (memcmp(line.data + i, "EDC", 3) == 0 &&
                    isdigit((unsigned char)line.data[i + 3]) &&
                    isdigit((unsigned char)line.data[i + 4]) &&
                    isdigit((unsigned char)line.data[i + 5]) &&
                    isdigit((unsigned char)line.data[i + 6]) &&
                    line.data[i + 7] == 'I' && line.data[i + 8] == ' ') {
                    memmove(line.data + i, line.data + i + 9,
                            line.len - (i + 9));
                    line.len -= 9;
                    if (line.len && line.data[line.len - 1] == '.')
                        line.len--;
                    break;
                }
            }
        }
        buf_put(out, line.data, line.len);
        if (nl)
            buf_put(out, "\n", 1);
        pos = nl ? end + 1 : inlen;
    }
    free(line.data);
}

/** @brief True if the last line of `b` is "[status 77]". */
static bool is_skip_status(const buf *b) {
    static const char tag[] = "[status 77]\n";
    size_t tlen = sizeof tag - 1;
    if (b->len < tlen)
        return false;
    if (memcmp(b->data + b->len - tlen, tag, tlen) != 0)
        return false;
    return b->len == tlen || b->data[b->len - tlen - 1] == '\n';
}

/** @brief Run `diffcmd exp got` indented by 4 spaces on stderr. */
static void show_diff(const char *diffcmd, const char *exp, const char *got) {
    char cmd[PATH_MAX * 2 + 64];
    snprintf(cmd, sizeof cmd, "\"%s\" \"%s\" \"%s\" | sed 's/^/    /' >&2",
             diffcmd, exp, got);
    (void)system(cmd);
}

/** @brief How many of the slowest tests -t lists. */
static constexpr size_t TIMING_TOP = 15;

/** @brief Monotonic clock in seconds. */
static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/** @brief One finished test's wall time, for -t. */
typedef struct timing {
    double secs;
    size_t test_idx;
} timing;

static int cmp_timing_desc(const void *a, const void *b) {
    double x = ((const timing *)a)->secs;
    double y = ((const timing *)b)->secs;
    return (x < y) - (x > y);
}

/** @brief Active worker slot. */
typedef struct slot {
    pid_t pid;
    double start;
    size_t test_idx;
    char dir[PATH_MAX];
    char pwd_env[PATH_MAX + 5];
    char out_path[PATH_MAX];
    char **envp;
} slot;

static char g_work[PATH_MAX];

static void on_signal(int sig) {
    (void)sig;
    if (g_work[0])
        rm_rf(g_work);
    _exit(1);
}

/** @brief Probe whether `shell` is an ASCII build (`printf '\101'` == "A"). */
static bool probe_ascii(const char *shell, int devnull, const char *work) {
    char out_path[PATH_MAX];
    snprintf(out_path, sizeof out_path, "%s/probe", work);
    int fd = open(out_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0)
        return true;
    char *argv[] = {(char *)shell, "-c", "printf '\\101'", nullptr};
    pid_t pid = spawn_child(argv, environ, devnull, fd);
    close(fd);
    if (pid > 0) {
        int st = 0;
        while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
            ;
    }
    buf b = {0};
    bool ok = read_file_all(out_path, &b) && b.len == 1 && b.data[0] == 'A';
    free(b.data);
    (void)unlink(out_path);
    return ok;
}

int main(int argc, char **argv) {
    bool verbose = false;
    bool timings = false;
    int jobs = 0;
    int argi = 1;
    while (argi < argc && argv[argi][0] == '-') {
        if (strcmp(argv[argi], "-v") == 0) {
            verbose = true;
            argi++;
        } else if (strcmp(argv[argi], "-t") == 0) {
            timings = true;
            argi++;
        } else if (strcmp(argv[argi], "-j") == 0 && argi + 1 < argc) {
            jobs = atoi(argv[argi + 1]);
            argi += 2;
        } else {
            break;
        }
    }
    if (argi >= argc) {
        fprintf(stderr, "usage: runtest [-v] [-t] [-j N] shell [pattern]\n");
        return 2;
    }
    const char *shell_arg = argv[argi++];
    const char *pattern = argi < argc ? argv[argi] : "";

    char orig_cwd[PATH_MAX];
    if (!getcwd(orig_cwd, sizeof orig_cwd)) {
        perror("getcwd");
        return 1;
    }
    char shell[PATH_MAX];
    if (shell_arg[0] == '/')
        snprintf(shell, sizeof shell, "%s", shell_arg);
    else
        snprintf(shell, sizeof shell, "%s/%s", orig_cwd, shell_arg);

    const char *tests_env = getenv("TESTS");
    char tests_dir[PATH_MAX];
    if (tests_env && *tests_env)
        snprintf(tests_dir, sizeof tests_dir, "%s", tests_env);
    else
        snprintf(tests_dir, sizeof tests_dir, "%s/tests", orig_cwd);

    setenv("TSH", shell, 1);
    setenv("TESTS", tests_dir, 1);
    setenv("ENV", "", 1); /* keep host /etc/zashrc and ~/.zashrc out of tests */

    /* Export PTYDRIVE to compiled C ptydrive next to runtest, else ptydrive.py.
     */
    if (!getenv("PTYDRIVE")) {
        char pty[PATH_MAX];
        const char *sl = strrchr(argv[0], '/');
        if (sl) {
            snprintf(pty, sizeof pty, "%.*s/ptydrive", (int)(sl - argv[0]),
                     argv[0]);
            if (pty[0] != '/') {
                char abs_pty[PATH_MAX];
                snprintf(abs_pty, sizeof abs_pty, "%s/%s", orig_cwd, pty);
                snprintf(pty, sizeof pty, "%s", abs_pty);
            }
        } else {
            pty[0] = '\0';
        }
        if (!pty[0] || access(pty, X_OK) != 0)
            snprintf(pty, sizeof pty, "%s/tools/ptydrive.py", tests_dir);
        setenv("PTYDRIVE", pty, 1);
    }

    const char *tmpdir = getenv("TMPDIR");
    snprintf(g_work, sizeof g_work, "%s/zash-test.%ld",
             tmpdir && *tmpdir ? tmpdir : "/tmp", (long)getpid());
    if (mkdir(g_work, 0700) < 0) {
        perror(g_work);
        return 1;
    }
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

#ifdef __MVS__
    if (__ae_autoconvert_state(_CVTSTATE_QUERY) == _CVTSTATE_OFF)
        __ae_autoconvert_state(_CVTSTATE_ON);
    const bool is_zos = true;
    const char *platform = "zos";
    unsetenv("_BPX_SHAREAS");
    unsetenv("_BPX_SPAWN_SCRIPT");
    unsetenv("_TAG_REDIR_IN");
    unsetenv("_TAG_REDIR_OUT");
    unsetenv("_TAG_REDIR_ERR");
    char gnudir[PATH_MAX];
    snprintf(gnudir, sizeof gnudir, "%s/gnu", g_work);
    if (mkdir(gnudir, 0700) == 0) {
        static const char *const gnu_tools[] = {"sleep", "wc", "sort", "tr",
                                                "od"};
        for (size_t i = 0; i < sizeof gnu_tools / sizeof gnu_tools[0]; i++) {
            char gname[32];
            char target[PATH_MAX];
            snprintf(gname, sizeof gname, "g%s", gnu_tools[i]);
            if (find_on_path(gname, target, sizeof target)) {
                char linkp[PATH_MAX];
                snprintf(linkp, sizeof linkp, "%s/%s", gnudir, gnu_tools[i]);
                (void)symlink(target, linkp);
            }
        }
        const char *old_path = getenv("PATH");
        size_t plen = strlen(gnudir) + (old_path ? strlen(old_path) : 0) + 2;
        char *new_path = malloc(plen);
        if (new_path) {
            snprintf(new_path, plen, "%s:%s", gnudir, old_path ? old_path : "");
            setenv("PATH", new_path, 1);
            free(new_path);
        }
    }
#elif defined(__linux__)
    const bool is_zos = false;
    const char *platform = "linux";
#else
    const bool is_zos = false;
    const char *platform = "none";
#endif

    char diffcmd[PATH_MAX];
    if (!find_on_path("gdiff", diffcmd, sizeof diffcmd))
        snprintf(diffcmd, sizeof diffcmd, "diff");

#ifndef __MVS__
    /* Close inherited high fds from parent runners (e.g. CI/IDE harnesses)
     * so tests like zash/read-u see a clean descriptor table. */
    for (int fd = 3; fd < 256; fd++)
        (void)close(fd);
#endif

    int devnull = open("/dev/null", O_RDONLY);
    if (devnull < 0) {
        perror("/dev/null");
        rm_rf(g_work);
        return 1;
    }
#ifndef __MVS__
    /* On z/OS, spawn() propagates FD_CLOEXEC onto the child's fd 0..2 and
     * already closes descriptors >= fd_count (3). */
    (void)fcntl(devnull, F_SETFD, FD_CLOEXEC);
#endif

    bool ascii = probe_ascii(shell, devnull, g_work);
    const char *skip_env = getenv("ZASH_TEST_SKIP");
    const char *wrap_env = getenv("ZASH_TEST_WRAP");
    const char *exp_suffix = getenv("ZASH_EXP_SUFFIX");
    if (is_zos && (!exp_suffix || !*exp_suffix))
        exp_suffix = ".zos";

    /* Parse ZASH_TEST_WRAP into words (if set). */
    char *wrap_copy = wrap_env && *wrap_env ? strdup(wrap_env) : nullptr;
    char *wrap_argv[32];
    int nwrap = 0;
    if (wrap_copy) {
        for (char *p = wrap_copy; *p && nwrap < 28;) {
            while (*p == ' ' || *p == '\t')
                p++;
            if (!*p)
                break;
            wrap_argv[nwrap++] = p;
            while (*p && *p != ' ' && *p != '\t')
                p++;
            if (*p)
                *p++ = '\0';
        }
    }

    static const char *const base_dirs[] = {"posix",   "scripts", "zash",
                                            "freebsd", "netbsd",  "interactive",
                                            "proc",    "perf"};
    test_case *all = nullptr;
    size_t nall = 0;
    size_t cap = 0;
    for (size_t i = 0; i < sizeof base_dirs / sizeof base_dirs[0]; i++)
        collect_dir(tests_dir, base_dirs[i], &all, &nall, &cap);
    collect_dir(tests_dir, platform, &all, &nall, &cap);

    /* Filter into runnable queue. */
    size_t *queue = malloc((nall ? nall : 1) * sizeof *queue);
    size_t nqueue = 0;
    int pass = 0;
    int fail = 0;
    int skip = 0;
    for (size_t i = 0; i < nall; i++) {
        size_t plen = strlen(all[i].path);
        if (!ascii && plen > 9 &&
            strcmp(all[i].path + plen - 9, ".ascii.sh") == 0)
            continue;
        if (*pattern && !strstr(all[i].name, pattern))
            continue;
        if (in_word_list(skip_env, all[i].name))
            continue;
        queue[nqueue++] = i;
    }

    if (jobs <= 0) {
#ifdef __MVS__
        jobs = 4;
#else
        long ncpu = sysconf(_SC_NPROCESSORS_ONLN);
        jobs = ncpu > 8 ? 8 : (ncpu > 1 ? (int)ncpu : 1);
#endif
    }
    if ((size_t)jobs > nqueue && nqueue > 0)
        jobs = (int)nqueue;
    if (jobs < 1)
        jobs = 1;

    slot *slots = calloc((size_t)jobs, sizeof *slots);
    if (!slots)
        abort();
    for (int s = 0; s < jobs; s++) {
        snprintf(slots[s].dir, sizeof slots[s].dir, "%s/d%d", g_work, s);
        snprintf(slots[s].pwd_env, sizeof slots[s].pwd_env, "PWD=%s",
                 slots[s].dir);
        snprintf(slots[s].out_path, sizeof slots[s].out_path, "%s/out%d",
                 g_work, s);
    }

    timing *times = calloc(nqueue ? nqueue : 1, sizeof *times);
    if (!times)
        abort();
    size_t ntimes = 0;
    double suite_start = now_sec();
    size_t next = 0;
    int active = 0;
    buf raw = {0};
    buf got = {0};
    buf exp = {0};

    while (next < nqueue || active > 0) {
        while (next < nqueue && active < jobs) {
            int s = -1;
            for (int k = 0; k < jobs; k++) {
                if (slots[k].pid == 0) {
                    s = k;
                    break;
                }
            }
            size_t idx = queue[next++];
            rm_rf(slots[s].dir);
            if (mkdir(slots[s].dir, 0700) < 0) {
                perror(slots[s].dir);
                fail++;
                continue;
            }
            /* A new file for each test, not the last one's truncated: on
             * z/OS a program can tag its standard output (IBM dd tags it
             * binary), and F_SETTAG below then succeeds without changing
             * that tag, so every later test in the slot would inherit it. */
            (void)unlink(slots[s].out_path);
            int ofd = open(slots[s].out_path, O_WRONLY | O_CREAT | O_TRUNC,
                           S_IRUSR | S_IWUSR);
            if (ofd < 0) {
                perror(slots[s].out_path);
                fail++;
                continue;
            }
#ifdef __MVS__
            /*
             * Tag the transcript IBM-1047 text before anything writes it,
             * which is what zash and /bin/sh make of a standard stream
             * that arrives untagged (sys_init() in sys_zos.c): every
             * writer then lands EBCDIC, and reading it back here converts
             * it. Left untagged, the first writer decided, and a pty test
             * whose only writer is ptydrive left it untagged, so the
             * EBCDIC in it was compared as it was. The .ebcdic runs want
             * the raw bytes and convert them below.
             */
            if (!exp_suffix || strcmp(exp_suffix, ".ebcdic") != 0) {
                struct file_tag tag = {.ft_ccsid = 1047, .ft_txtflag = 1};
                (void)fcntl(ofd, F_SETTAG, &tag);
            }
#endif
#ifndef __MVS__
            (void)fcntl(ofd, F_SETFD, FD_CLOEXEC);
#endif
            char *cargv[32];
            int ca = 0;
            for (int w = 0; w < nwrap; w++)
                cargv[ca++] = wrap_argv[w];
            cargv[ca++] = shell;
            cargv[ca++] = all[idx].path;
            cargv[ca] = nullptr;

            bool procstat = strncmp(all[idx].name, "proc/", 5) == 0;
            slots[s].envp = make_envp(procstat, slots[s].pwd_env);
            if (chdir(slots[s].dir) < 0) {
                close(ofd);
                free(slots[s].envp);
                slots[s].envp = nullptr;
                fail++;
                continue;
            }
            pid_t pid = spawn_child(cargv, slots[s].envp, devnull, ofd);
            (void)chdir(orig_cwd);
            close(ofd);
            if (pid < 0) {
                fprintf(stderr, "FAIL %s (spawn: %s)\n", all[idx].name,
                        strerror(errno));
                free(slots[s].envp);
                slots[s].envp = nullptr;
                fail++;
                continue;
            }
            slots[s].pid = pid;
            slots[s].start = now_sec();
            slots[s].test_idx = idx;
            active++;
        }

        if (active == 0)
            break;
        int wstatus = 0;
        pid_t done = waitpid(-1, &wstatus, 0);
        if (done < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        int s = -1;
        for (int k = 0; k < jobs; k++) {
            if (slots[k].pid == done) {
                s = k;
                break;
            }
        }
        if (s < 0)
            continue;
        slots[s].pid = 0;
        times[ntimes].secs = now_sec() - slots[s].start;
        times[ntimes].test_idx = slots[s].test_idx;
        ntimes++;
        free(slots[s].envp);
        slots[s].envp = nullptr;
        active--;

        const test_case *tc = &all[slots[s].test_idx];
        int code = WIFEXITED(wstatus)     ? WEXITSTATUS(wstatus)
                   : WIFSIGNALED(wstatus) ? 128 + WTERMSIG(wstatus)
                                          : 1;
        if (exp_suffix && strcmp(exp_suffix, ".ebcdic") == 0) {
            char icmd[PATH_MAX * 2 + 64];
            char conv[PATH_MAX];
            snprintf(conv, sizeof conv, "%s/conv%d", g_work, s);
            snprintf(
                icmd, sizeof icmd,
                "iconv -f IBM-1047 -t ISO8859-1 \"%s\" >\"%s\" 2>/dev/null "
                "&& mv \"%s\" \"%s\"",
                slots[s].out_path, conv, conv, slots[s].out_path);
            (void)system(icmd);
        }
        (void)read_file_all(slots[s].out_path, &raw);
        char stline[32];
        int stn = snprintf(stline, sizeof stline, "[status %d]\n", code);
        buf_put(&raw, stline, (size_t)stn);

        if (is_skip_status(&raw)) {
            skip++;
            if (verbose)
                printf("skip %s\n", tc->name);
            continue;
        }
        normalize_output(raw.data, raw.len, tc->path, shell, is_zos, &got);

        char exp_path[PATH_MAX];
        size_t plen = strlen(tc->path);
        bool used_sfx = false;
        if (exp_suffix && *exp_suffix) {
            snprintf(exp_path, sizeof exp_path, "%.*s%s.exp", (int)(plen - 3),
                     tc->path, exp_suffix);
            if (access(exp_path, R_OK) == 0)
                used_sfx = true;
        }
        if (!used_sfx) {
            snprintf(exp_path, sizeof exp_path, "%.*s.exp", (int)(plen - 3),
                     tc->path);
        }
        bool matched =
            read_file_all(exp_path, &exp) && got.len == exp.len &&
            (got.len == 0 || memcmp(got.data, exp.data, got.len) == 0);
        if (matched) {
            pass++;
            if (verbose)
                printf("ok   %s\n", tc->name);
        } else {
            fail++;
            fprintf(stderr, "FAIL %s\n", tc->name);
            char got_path[PATH_MAX];
            snprintf(got_path, sizeof got_path, "%s/got%d", g_work, s);
            int gfd = open(got_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            if (gfd >= 0) {
#ifdef __MVS__
                /* Untagged, zopen's diff guesses, and takes ASCII with one
                 * other byte in it for EBCDIC. */
                struct file_tag tag = {.ft_ccsid = 819, .ft_txtflag = 1};
                (void)fcntl(gfd, F_SETTAG, &tag);
#endif
                int wrc = write_all(gfd, got.data, got.len);
                close(gfd);
                if (wrc == 0)
                    show_diff(diffcmd, exp_path, got_path);
            }
        }
    }

    if (timings && ntimes) {
        double suite = now_sec() - suite_start;
        double sum = 0;
        for (size_t i = 0; i < ntimes; i++)
            sum += times[i].secs;
        qsort(times, ntimes, sizeof *times, cmp_timing_desc);
        printf("slowest tests (wall seconds):\n");
        for (size_t i = 0; i < ntimes && i < TIMING_TOP; i++)
            printf("  %8.3f  %s\n", times[i].secs, all[times[i].test_idx].name);
        printf("suite %.3f s wall, %zu tests, %.3f s summed, -j %d\n", suite,
               ntimes, sum, jobs);
    }
    free(times);
    printf("zash tests: %d passed, %d skipped, %d failed\n", pass, skip, fail);
    close(devnull);
    rm_rf(g_work);
    free(raw.data);
    free(got.data);
    free(exp.data);
    free(slots);
    free(queue);
    free(wrap_copy);
    for (size_t i = 0; i < nall; i++) {
        free(all[i].path);
        free(all[i].name);
    }
    free(all);
    return fail == 0 ? 0 : 1;
}
