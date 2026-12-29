/**
 * @file tool_stubs.c
 * @brief Minimal shell-core hooks shared by standalone tools (`zashcheck`,
 *        `zashfmt`).
 *
 * The standalone tools link `parser.c`, `input.c`, `alias.c`, `util.c`, and
 * `mvsfmt.c` without the evaluator.  These stubs satisfy the few symbols those
 * shared modules reference that parsing alone never reaches.
 */
#include <errno.h>
#include <stdlib.h>

#include "exec.h"
#include "expand.h"
#include "interact.h"
#include "parser.h"
#include "shell.h"
#include "var.h"

options opt;
const char *arg0;
int cur_lineno;
redirsave *redir_top;
varscope *var_scope;

void arith_unwind(void) {
}

void redir_unwind([[maybe_unused]] redirsave *to) {
}

void scope_unwind([[maybe_unused]] varscope *to) {
}

void trap_poll(void) {
}

void read_sync(void) {
}

bool interact_read([[maybe_unused]] input_src *in) {
    return false;
}

const char *var_get([[maybe_unused]] const char *name) {
    return nullptr;
}

char *path_search([[maybe_unused]] const char *name,
                  [[maybe_unused]] const char *path,
                  [[maybe_unused]] bool executable) {
    return nullptr;
}

[[noreturn]] void exit_shell(int status) {
    flush_all();
    exit(status);
}

#ifndef __MVS__
/* z/OS links sys_zos.c (for sys_input_cvt()); elsewhere the stack budget and
 * entropy helper fall back to util.c's defaults. */
size_t sys_stack_size(void);
size_t sys_stack_size(void) {
    return 0;
}

bool sys_random_bytes(void *buf, size_t len);
bool sys_random_bytes([[maybe_unused]] void *buf, [[maybe_unused]] size_t len) {
    return false;
}

int sys_open_dir(const char *dir);
int sys_open_dir([[maybe_unused]] const char *dir) {
    errno = ENOSYS;
    return -1;
}

int sys_openat_safe(int dirfd, const char *rel, int flags, mode_t mode,
                    unsigned resolve);
int sys_openat_safe([[maybe_unused]] int dirfd,
                    [[maybe_unused]] const char *rel,
                    [[maybe_unused]] int flags, [[maybe_unused]] mode_t mode,
                    [[maybe_unused]] unsigned resolve) {
    errno = ENOSYS;
    return -1;
}
#endif
