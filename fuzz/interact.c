/**
 * @file interact.c
 * @brief libFuzzer target for prompt escape parsing/expansion (src/interact.c)
 *        and line-editor key-binding parsing (edit_bind() in
 *        src/edit_builtin.c).
 */
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#include "../src/ast.h"
#include "../src/charset.h"
#include "../src/exec.h"
#include "../src/expand.h"
#include "../src/interact.h"
#include "../src/parser.h"
#include "../src/shell.h"
#include "../src/sys.h"
#include "../src/var.h"

/* Minimal stubs for symbols referenced by interact.c / edit_builtin.c /
 * expand.c / var.c. */
options opt;
const char *arg0 = "fuzz-interact";
int cur_lineno = 1;
int lineno_base;
redirsave *redir_top;
pid_t last_bg_pid;
bool in_subshell;

void redir_unwind(redirsave *to) {
    (void)to;
}
void trap_poll(void) {
}
int eval_string(const char *s, unsigned flags) {
    (void)s;
    (void)flags;
    return 0;
}
int eval_string_caught(const char *s, int *caught) {
    (void)s;
    *caught = 0;
    return 0;
}
char *hist_edit_line(const char *line, size_t len) {
    (void)line;
    (void)len;
    return nullptr;
}
int hist_expand(const char *line, size_t len, strbuf *out) {
    (void)line;
    (void)len;
    (void)out;
    return 0;
}
void jobs_notify(void) {
}
int jobs_stopped(void) {
    return 0;
}
size_t sys_stack_size(void) {
    return 0;
}
void sys_input_cvt(int fd) {
    (void)fd;
}
int sys_open(const char *path, int flags, mode_t mode) {
    (void)path;
    (void)flags;
    (void)mode;
    return -1;
}
void sys_tmp_tag(int fd) {
    (void)fd;
}
const char *sys_info(sys_info_kind kind) {
    (void)kind;
    return "SYS1";
}
bool sys_has_catalog(void) {
    return false;
}
bool sys_setid(void) {
    return false;
}
bool sys_is_mvs_path(const char *path) {
    (void)path;
    return false;
}
bool sys_catalog_list(const char *filter, mvs_name_fn *fn, void *arg,
                      bool *truncated) {
    (void)filter;
    (void)fn;
    (void)arg;
    if (truncated)
        *truncated = false;
    return false;
}
bool sys_pds_members(const char *dsn, mvs_name_fn *fn, void *arg) {
    (void)dsn;
    (void)fn;
    (void)arg;
    return false;
}
bool sys_dd_names(mvs_name_fn *fn, void *arg) {
    (void)fn;
    (void)arg;
    return false;
}
char *path_search(const char *name, const char *path, bool executable) {
    (void)name;
    (void)path;
    (void)executable;
    return nullptr;
}
const char *option_letters(void) {
    return "";
}
pid_t shell_pid(void) {
    return 1000;
}
char *cmdsub_run(node *n, size_t *len) {
    (void)n;
    *len = 2;
    return arena_strndup(&scratch, "ok", 2);
}
void hist_add(const char *line, size_t len, bool append) {
    (void)line;
    (void)len;
    (void)append;
}
void hist_save(void) {
}
const char *hist_entry(int index) {
    (void)index;
    return nullptr;
}
int hist_count(void) {
    return 0;
}
void complete_line(const char *line, size_t cursor, completion *c) {
    (void)line;
    (void)cursor;
    memset(c, 0, sizeof *c);
}
void complete_free(completion *c) {
    (void)c;
}
void complete_cache_clear(void) {
}
char *complete_escaped(const char *s, size_t n, bool quoted) {
    (void)s;
    (void)n;
    (void)quoted;
    return xstrdup("");
}
char *complete_listing_page(const completion *c, size_t cols, size_t rows,
                            size_t offset, size_t *shown_out) {
    (void)c;
    (void)cols;
    (void)rows;
    (void)offset;
    if (shown_out)
        *shown_out = 0;
    return xstrdup("\n");
}

[[noreturn]] void exit_shell(int status) {
    (void)status;
    abort();
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    static bool initialized;
    if (!initialized) {
        initialized = true;
        out2.fd = -1;
        stack_init();
        var_set("HOME", "/home/user", 0);
        var_set("PWD", "/home/user/src/zash", 0);
        var_set("USER", "tester", 0);
    }
    if (size < 2 || size > 512)
        return 0;

    unsigned mode = data[0] % 3u;
    size_t len = size - 1;
    char *s = malloc(len + 2);
    if (!s)
        return 0;

    arena_marker smark = arena_mark(&scratch);
    if (mode == 0) {
        /* 1. Escape sequence scanner: always starts with CH_ESC. */
        s[0] = (char)CH_ESC;
        for (size_t i = 0; i < len; i++)
            s[1 + i] = data[1 + i] ? (char)data[1 + i] : 'a';
        s[1 + len] = '\0';
        size_t n = esc_seq_len(s);
        if (n == 0 || n > len + 1)
            abort();
    } else if (mode == 1) {
        /* 2. Prompt escape + parameter expansion. */
        for (size_t i = 0; i < len; i++)
            s[i] = data[1 + i] ? (char)data[1 + i] : ' ';
        s[len] = '\0';
        (void)expand_quietly(s, (data[0] & 8u) != 0);
    } else {
        /* 3. Key-binding parser (`bind 'keys'=action`). */
        for (size_t i = 0; i < len; i++)
            s[i] = data[1 + i] ? (char)data[1 + i] : '=';
        s[len] = '\0';
        (void)edit_bind(s);
    }

    arena_release(&scratch, smark);
    free(s);
    return 0;
}
