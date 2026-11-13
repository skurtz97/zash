/**
 * @file sys.h
 * @brief The platform layer.  sys_posix.c and sys_zos.c implement it; no other
 * file contains platform-specific code.
 */
#ifndef ZASH_SYS_H
#define ZASH_SYS_H

#include <signal.h>

#include "shell.h"

/**
 * @brief Descriptors 0..SYS_NFD-1 are the script's; the shell's own are above.
 */
#define SYS_NFD 10
/**
 * @brief In an fd map: the child's descriptor is to be closed.
 */
#define FD_CLOSED (-1)

/**
 * @brief Everything needed to create a process.
 */
typedef struct spawn_req {
    const char *path;
    char *const *argv;
    char *const *envp;
    /** Child descriptor i is the parent's fdmap[i], or FD_CLOSED. */
    const int *fdmap;
    /** Bit i set: parent descriptor i is open (for identity entries). */
    unsigned open_mask;
    /** Signals to reset to default in the child, or NULL. */
    const sigset_t *sigdfl;
    /** Process group for the child: -1 to inherit the shell's, 0 to start
     * a new group, otherwise the group to join.  (Job control.) */
    pid_t pgroup;
    /** When not -1: the terminal to make the child's group the foreground
     * group of, as part of creating the child.  (Job control.) */
    int tty_fd;
} spawn_req;

/* Create a process running `path`.  Returns its pid, or -1 with errno. */
pid_t sys_spawn(const spawn_req *rq);
bool sys_spawn_gives_tty(void);

/* Like pipe(), dup-above-min and open(), with close-on-exec set. */
int sys_pipe(int fd[2]);
int sys_dupfd(int fd, int min);
int sys_open(const char *path, int flags, mode_t mode);

/* Returns the mask of descriptors 0..SYS_NFD-1 open at startup. */
unsigned sys_init(void);

#endif
