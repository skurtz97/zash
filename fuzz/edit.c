/**
 * @file edit.c
 * @brief libFuzzer target for the built-in emacs/vi line editor
 *        (src/edit_builtin.c).
 *
 * Drives edit_readline() with arbitrary byte streams (control keys, UTF-8,
 * ANSI escape sequences, ^R incremental search, vi counts/motions/operators,
 * undo, `.` repeat, Tab completion) across varying terminal widths under
 * ASan/UBSan/LSan.
 */
#include <setjmp.h>
#include <stdlib.h>
#include <string.h>

#include "../src/ast.h"
#include "../src/exec.h"
#include "../src/expand.h"
#include "../src/interact.h"
#include "../src/parser.h"
#include "../src/shell.h"
#include "../src/sys.h"
#include "../src/var.h"

/* In-memory input stream fed into edit_builtin.c under ZASH_FUZZ. */
static const unsigned char *fuzz_in;
static size_t fuzz_len;
static size_t fuzz_pos;
static size_t fuzz_cols = 80;
static size_t fuzz_rows = 24;

static int fuzz_edit_read_byte(void) {
    if (fuzz_pos >= fuzz_len)
        return -1; /* K_EOF */
    return fuzz_in[fuzz_pos++];
}

static bool fuzz_edit_has_byte(void) {
    return fuzz_pos < fuzz_len;
}

#define ZASH_FUZZ 1
#include "../src/edit_builtin.c"

/* Minimal stubs for symbols referenced by edit_builtin.c / util.c. */
options opt;
const char *arg0 = "fuzz-edit";
int cur_lineno = 1;
varscope *var_scope;
redirsave *redir_top;
input_src *input;

void arith_unwind(void) {
}
void redir_unwind(redirsave *to) {
    (void)to;
}
void scope_unwind(varscope *to) {
    (void)to;
}
void input_unwind(input_src *to) {
    (void)to;
}
void trap_poll(void) {
}
size_t sys_stack_size(void) {
    return 0;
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
const char *var_get(const char *name) {
    (void)name;
    return nullptr;
}
size_t term_cols(void) {
    return fuzz_cols;
}
size_t term_rows(void) {
    return fuzz_rows;
}
size_t esc_seq_len(const char *s) {
    size_t i = 1;
    if (s[i] == '[') {
        for (i++; s[i] && !(s[i] >= '@' && s[i] <= '~'); i++)
            ;
        return s[i] ? i + 1 : i;
    }
    return s[i] ? 2 : 1;
}
static const char *const fake_hist[] = {
    "echo hello world",
    "printf '%s\\n' foo bar",
    "for i in 1 2 3; do echo $i; done",
};
int hist_count(void) {
    return (int)ARRAY_LEN(fake_hist);
}
/* ^X^E: the editor "returns" a fixed command, so the replace-and-run path
 * is reached. */
char *hist_edit_line(const char *line, size_t len) {
    (void)line;
    (void)len;
    return xstrdup("echo edited");
}
void parser_save(void *state) {
    (void)state;
}
void parser_restore(const void *state) {
    (void)state;
}
const char *hist_entry(int index) {
    if (index < 0 || index >= (int)ARRAY_LEN(fake_hist))
        return nullptr;
    return fake_hist[index];
}
void complete_line(const char *line, size_t cursor, completion *c) {
    (void)line;
    memset(c, 0, sizeof *c);
    c->start = cursor;
    c->list = xmalloc(2 * sizeof(char *));
    c->list[0] = xstrdup("alpha");
    c->list[1] = xstrdup("alphanumeric");
    c->count = 2;
}
void complete_free(completion *c) {
    for (int i = 0; i < c->count; i++)
        free(c->list[i]);
    free(c->list);
    memset(c, 0, sizeof *c);
}
char *complete_escaped(const char *s, size_t n, bool quoted) {
    (void)quoted;
    char *r = xmalloc(n + 1);
    memcpy(r, s, n);
    r[n] = '\0';
    return r;
}
char *complete_listing_page(const completion *c, size_t cols, size_t rows,
                            size_t offset, size_t *shown_out) {
    (void)cols;
    (void)rows;
    if (shown_out)
        *shown_out = offset < (size_t)c->count ? (size_t)c->count - offset : 0;
    return xstrdup("\nalpha  alphanumeric\n");
}

[[noreturn]] void exit_shell(int status) {
    (void)status;
    abort();
}

/** @brief Fuzzer entry point. */
int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size);

int LLVMFuzzerTestOneInput(const unsigned char *data, size_t size) {
    if (size < 3 || size > 512)
        return 0;

    opt.vi = (data[0] & 1u) != 0;
    opt.emacs = !opt.vi;
    fuzz_cols = (size_t)(data[1] % 120u) + 1u; /* 1..120 columns */
    fuzz_rows = (size_t)(data[2] % 40u) + 1u;  /* 1..40 rows */
    fuzz_in = data + 3;
    fuzz_len = size - 3;
    fuzz_pos = 0;

    out1 = (output){.fd = -1};
    out2.fd = -1;
    stack_init();
    arena_marker smark = arena_mark(&scratch);

    const char *prompt = (data[0] & 2u) ? "\033[32m$\033[0m " : "$ ";
    size_t len = 0;
    char *line = edit_readline(prompt, &len);
    (void)line;

    free(ed.kill);
    ed.kill = nullptr;
    ed.kill_len = 0;
    nbind = 0;

    arena_release(&scratch, smark);
    return 0;
}
