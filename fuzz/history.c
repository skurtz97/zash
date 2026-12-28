/**
 * @file history.c
 * @brief libFuzzer target for command history, `fc` range/substitution
 *        parsing and the loading of HISTFILE (src/history.c).
 *
 * Pre-populates a history list and drives `fc -l` (list with numeric,
 * negative, and prefix-string ranges + `-r`/`-n`) and `fc -s old=new`
 * substitution parsing under ASan/UBSan/LSan without executing commands.
 *
 * With bit 2 of the first byte set the input is a history file.  It has to
 * give the entries and event numbers that hist_add() gives for its lines one
 * by one: the loader passes over the lines that would not stay.
 */
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../src/history.c"
#include "../src/ast.h"
#include "../src/expand.h"
#include "../src/parser.h"
#include "../src/shell.h"
#include "../src/sys.h"

/* Stubs this harness needs beyond the defaults in fuzz/stubs.c. */

/* Every command, editor included, "fails": fc never reads the temp file. */
int eval_string_caught(const char *s, int *caught) {
    (void)s;
    *caught = 0;
    return 1;
}

int sys_open(const char *path, int flags, mode_t mode) {
    return open(path, flags | O_CLOEXEC, mode);
}

int sys_open_nofollow(const char *path, int flags, mode_t mode) {
    return open(path, flags | O_CLOEXEC | O_NOFOLLOW, mode);
}

static char hist_path[] = "/tmp/zash-fuzz-history.XXXXXX";
static const char *set_histfile;
static const char *set_histsize;
static const char *set_histcontrol;

const char *var_get(const char *name) {
    if (streq(name, "HISTFILE"))
        return set_histfile;
    if (streq(name, "HISTSIZE"))
        return set_histsize;
    return streq(name, "HISTCONTROL") ? set_histcontrol : nullptr;
}

/** @brief The history list, to be put aside. */
typedef struct saved_list {
    char **v;
    int n;
    size_t cap;
    int base;
} saved_list;

/** @brief Take the history list away, leaving an empty one. */
static saved_list take_list(void) {
    saved_list l = {.v = hist, .n = hist_n, .cap = hist_cap, .base = hist_base};
    hist = nullptr;
    hist_n = 0;
    hist_cap = 0;
    hist_base = 1;
    hist_skipping = false;
    return l;
}

static void free_list(saved_list *l) {
    for (int i = 0; i < l->n; i++)
        free(l->v[i]);
    free(l->v);
}

static void remove_hist_file(void) {
    (void)unlink(hist_path);
}

/**
 * @brief Load a history file and hold the result against hist_add().
 * @param how  Bits for the settings the loader reads.
 * @param text The file.
 * @param len  Its length.
 */
static void load_file(unsigned how, const unsigned char *text, size_t len) {
    static int fd = -1;
    if (fd < 0) {
        fd = mkstemp(hist_path);
        if (fd < 0 || atexit(remove_hist_file) != 0)
            abort();
    }
    if (ftruncate(fd, 0) != 0 || pwrite(fd, text, len, 0) != (ssize_t)len)
        abort();
    static const char *const sizes[] = {nullptr, "1",  "2", "3",
                                        "7",     "40", "0", "x"};
    set_histfile = hist_path;
    set_histsize = sizes[how & 7u];
    set_histcontrol = how & 8u ? "ignorespace" : nullptr;

    saved_list seeds = take_list();
    hist_init();
    bool skipping = hist_skipping;
    saved_list got = take_list();

    char *copy = malloc(len + 1);
    if (!copy)
        abort();
    memcpy(copy, text, len);
    copy[len] = '\0';
    for (const char *p = copy; *p;) {
        size_t n = strcspn(p, "\n");
        hist_add(p, n, false);
        p += n + (p[n] == '\n');
    }
    free(copy);
    bool want_skipping = hist_skipping;
    saved_list want = take_list();

    if (got.n != want.n || got.base != want.base || skipping != want_skipping)
        abort();
    for (int i = 0; i < got.n; i++)
        if (!streq(got.v[i], want.v[i]))
            abort();
    free_list(&got);
    free_list(&want);
    hist = seeds.v;
    hist_n = seeds.n;
    hist_cap = seeds.cap;
    hist_base = seeds.base;
    set_histfile = set_histsize = set_histcontrol = nullptr;
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    static bool initialized;
    if (!initialized) {
        initialized = true;
        stack_init();
        static const char *const seed[] = {
            "echo hello world",     "printf '%s\\n' alpha beta",
            "ls -la /tmp",          "for i in 1 2 3; do echo $i; done",
            "var=value; echo $var",
        };
        for (size_t i = 0; i < ARRAY_LEN(seed); i++)
            hist_add(seed[i], strlen(seed[i]), false);
    }
    if (size < 2)
        return 0;
    if (data[0] & 4u) {
        load_file(data[0] >> 3, data + 1, size - 1);
        return 0;
    }
    if (size > 512)
        return 0;

    unsigned mode = data[0] & 3u;
    size_t len = size - 1;
    char *buf = malloc(len + 1);
    if (!buf)
        return 0;
    memcpy(buf, data + 1, len);
    buf[len] = '\0';

    char *argv[10];
    int argc = 0;
    argv[argc++] = "fc";
    if (mode == 0)
        argv[argc++] = "-l";
    else if (mode == 1)
        argv[argc++] = "-lnr";
    else if (mode == 2)
        argv[argc++] = "-s";
    else
        argv[argc++] = "-lr";

    char *p = buf;
    char *end = buf + len;
    while (p <= end && argc < 9) {
        argv[argc++] = p;
        char *nul = memchr(p, '\0', (size_t)(end - p));
        if (!nul)
            break;
        p = nul + 1;
    }
    argv[argc] = nullptr;

    out1 = (output){.fd = OUT_MEM};
    out2.fd = -1;
    arena_marker smark = arena_mark(&scratch);
    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        /* History expansion reads the input as a typed line, against the
         * seeded history; buf is not cut at the first NUL. */
        strbuf sb;
        sb_init(&sb, &scratch);
        (void)hist_expand(buf, len, &sb);
        (void)builtin_fc(argc, argv);
    }
    exc_handler = prev;
    free(out1.buf);
    out1 = (output){.fd = -1};
    arena_release(&scratch, smark);
    free(buf);
    return 0;
}
