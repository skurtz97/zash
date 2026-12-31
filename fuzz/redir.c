/**
 * @file redir.c
 * @brief libFuzzer target for redirection planning, fd dup/close, MVS path
 *        dispatch, and heredoc expansion in src/redir.c under ASan/UBSan/LSan.
 *
 * `sys_open` is stubbed to never open or modify host files (only returning a
 * dup of `/dev/null` when asked for `/dev/null`, or EACCES otherwise), while
 * heredocs up to PIPE_BUF are exercised in-memory over real pipes and closed
 * cleanly by `plan_close()` / `plan_finish()`.
 */
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../src/redir.c"
#include "../src/interact.h"
#include "../src/parser.h"

/* Stubs this harness needs beyond the defaults in fuzz/stubs.c. */

static int devnull_fd = -1;

char *cmdsub_run(node *n, size_t *len) {
    (void)n;
    *len = 0;
    return "";
}
int sys_pipe(int fd[2]) {
    return pipe(fd);
}
int sys_dupfd(int fd, int min) {
    return fcntl(fd, F_DUPFD_CLOEXEC, min);
}
int sys_open(const char *path, int flags, mode_t mode) {
    (void)flags;
    (void)mode;
    if (path && !strcmp(path, "/dev/null") && devnull_fd >= 0)
        return fcntl(devnull_fd, F_DUPFD_CLOEXEC, 3);
    errno = EACCES;
    return -1;
}
bool sys_is_mvs_path(const char *path) {
    return path && path[0] == '/' && path[1] == '/';
}
int sys_mvs_open_out(const char *path, bool append, bool noclobber,
                     const char *tmpdir, void **out, char *left,
                     size_t leftsz) {
    (void)path;
    (void)append;
    (void)noclobber;
    (void)tmpdir;
    if (out)
        *out = nullptr;
    if (left && leftsz)
        left[0] = '\0';
    errno = EACCES;
    return -1;
}
int sys_mvs_out_fd(const void *out) {
    (void)out;
    return -1;
}
int sys_tag_set(const char *path, const char *codeset, int text) {
    (void)path;
    (void)codeset;
    (void)text;
    return 0;
}

/** @brief Walk an AST and plan every redirection list attached to any node. */
static void plan_walk(const node *n, int depth) {
    if (!n || depth > 32)
        return;
    if (n->redirs) {
        fdplan p;
        plan_init(&p, 0, 1);
        (void)plan_redirs(&p, n->redirs);
        plan_close(&p);
        (void)plan_finish(&p, false);
    }
    switch (n->kind) {
    case N_SEQ:
    case N_AND:
    case N_OR:
        plan_walk(n->u.bin.left, depth + 1);
        plan_walk(n->u.bin.right, depth + 1);
        break;
    case N_NOT:
    case N_SUBSHELL:
    case N_GROUP:
    case N_BG:
    case N_TIME:
        plan_walk(n->u.body, depth + 1);
        break;
    case N_PIPE:
        for (int i = 0; i < n->u.pipe.n; i++)
            plan_walk(n->u.pipe.cmds[i], depth + 1);
        break;
    case N_IF:
        plan_walk(n->u.if_.cond, depth + 1);
        plan_walk(n->u.if_.then_part, depth + 1);
        plan_walk(n->u.if_.else_part, depth + 1);
        break;
    case N_WHILE:
    case N_UNTIL:
        plan_walk(n->u.loop.cond, depth + 1);
        plan_walk(n->u.loop.body, depth + 1);
        break;
    case N_FOR:
        plan_walk(n->u.for_.body, depth + 1);
        break;
    case N_FUNC:
        plan_walk(n->u.func.body, depth + 1);
        break;
    default:
        break;
    }
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size < 2 || size > 512)
        return 0;

    static bool initialized;
    if (!initialized) {
        devnull_fd = open("/dev/null", O_RDWR | O_CLOEXEC);
        char *empty_env[] = {nullptr};
        var_init(empty_env);
        var_set("x", "hello", 0);
        initialized = true;
    }

    opt = (options){
        .noclobber = (data[0] & 1u) != 0,
        .noglob = true,
    };
    fd_open_mask = 7u;

    size_t len = size - 1;
    char *src = malloc(len + 1);
    if (!src)
        return 0;
    memcpy(src, data + 1, len);
    src[len] = '\0';

    out1 = (output){.fd = OUT_MEM};
    out2.fd = -1;
    stack_init();
    arena_marker smark = arena_mark(&scratch);
    arena *cmd_a = arena_new();
    input_src *top_in = input;

    jmploc jl;
    jmploc *prev = exc_handler;
    if (setjmp(jl.buf) == 0) {
        exc_catch(&jl);
        input_push_string(src, len);
        bool eof = false;
        node *n = parse_command(cmd_a, &eof);
        if (n)
            plan_walk(n, 0);
        input_pop();
    }
    exc_handler = prev;

    input_unwind(top_in);
    arith_unwind();
    arena_unref(cmd_a);
    free(out1.buf);
    out1 = (output){.fd = -1};
    arena_release(&scratch, smark);
    free(src);
    return 0;
}
