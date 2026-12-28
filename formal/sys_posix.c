/**
 * @file sys_posix.c
 * @brief Proof about src/sys_posix.c: parallel-to-sequential FD permutation
 *        in add_fd_actions().
 */
#define _GNU_SOURCE
#include "proof.h"

#include <spawn.h>

/* ESBMC's <string.h> omits strsignal(). */
char *strsignal(int);

static constexpr int SIM_MAX = 16; /* SYS_NFD (10) + high fd + scratch */
static int sim_fd[SIM_MAX];
static bool sim_scratch_used[SIM_MAX];
static bool sim_saw_scratch;

static int sim_adddup2(posix_spawn_file_actions_t *fa, int src, int dst) {
    (void)fa;
    PROVE(src >= 0 && src < SIM_MAX, "dup2 source in simulated table");
    PROVE(dst >= 0 && dst < SIM_MAX, "dup2 target in simulated table");
    sim_fd[dst] = sim_fd[src];
    if (dst >= 10) {
        sim_scratch_used[dst] = true;
        sim_saw_scratch = true;
    }
    return 0;
}

static int sim_addclose(posix_spawn_file_actions_t *fa, int fd) {
    (void)fa;
    PROVE(fd >= 0 && fd < SIM_MAX, "close fd in simulated table");
    sim_fd[fd] = -1;
    return 0;
}

#define posix_spawn_file_actions_adddup2(fa, s, d) sim_adddup2((fa), (s), (d))
#define posix_spawn_file_actions_addclose(fa, f) sim_addclose((fa), (f))

#include "../src/sys_posix.c"

void check_add_fd_actions(void) {
    int map[SYS_NFD];
    for (int i = 0; i < SIM_MAX; i++) {
        sim_fd[i] = i;
        sim_scratch_used[i] = false;
    }
    sim_saw_scratch = false;

    bool saw_closed = false;
    bool saw_identity = false;
    bool saw_high_collision = false;
    for (int i = 0; i < SYS_NFD; i++) {
        int m;
        if (i < 4) {
            m = nondet_int();
            ASSUME(m == FD_CLOSED || (m >= 0 && m <= 3) || m == SYS_NFD);
        } else {
            m = i;
        }
        map[i] = m;
        if (m == FD_CLOSED)
            saw_closed = true;
        if (m == i && i < 4)
            saw_identity = true;
        if (m == SYS_NFD)
            saw_high_collision = true;
    }

    posix_spawn_file_actions_t fa;
    int rc = add_fd_actions(&fa, map);
    PROVE(rc == 0, "add_fd_actions succeeds");

    for (int i = 0; i < SYS_NFD; i++)
        PROVE(sim_fd[i] == map[i],
              "sequential actions match parallel fd map exactly");

    for (int k = SYS_NFD; k < SIM_MAX; k++) {
        if (sim_scratch_used[k])
            PROVE(sim_fd[k] == FD_CLOSED,
                  "every allocated scratch descriptor is closed");
    }

    REACH("the end");
    if (sim_saw_scratch)
        REACH("clobber scratch");
    if (sim_saw_scratch && saw_high_collision)
        REACH("scratch collision");
    if (saw_closed)
        REACH("closed fd");
    if (saw_identity)
        REACH("identity");
}
