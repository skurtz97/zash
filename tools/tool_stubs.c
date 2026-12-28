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

void redir_unwind(redirsave *to) {
    (void)to;
}

void scope_unwind(varscope *to) {
    (void)to;
}

void trap_poll(void) {
}

void read_sync(void) {
}

bool interact_read(input_src *in) {
    (void)in;
    return false;
}

const char *var_get(const char *name) {
    (void)name;
    return nullptr;
}

char *path_search(const char *name, const char *path, bool executable) {
    (void)name;
    (void)path;
    (void)executable;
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
bool sys_random_bytes(void *buf, size_t len) {
    (void)buf;
    (void)len;
    return false;
}

int sys_open_dir(const char *dir);
int sys_open_dir(const char *dir) {
    (void)dir;
    errno = ENOSYS;
    return -1;
}

int sys_openat_safe(int dirfd, const char *rel, int flags, mode_t mode,
                    unsigned resolve);
int sys_openat_safe(int dirfd, const char *rel, int flags, mode_t mode,
                    unsigned resolve) {
    (void)dirfd;
    (void)rel;
    (void)flags;
    (void)mode;
    (void)resolve;
    errno = ENOSYS;
    return -1;
}
#endif
