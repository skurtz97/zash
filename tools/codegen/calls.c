/**
 * @file calls.c
 * @brief Counts how often each function of zash is entered.
 *
 * `build.sh DIR calls` compiles zash with
 * -finstrument-functions-after-inlining, which makes the compiler call
 * __cyg_profile_func_enter() at the entry of every function that is still
 * one after inlining, and links this file.  Open XL 2.2 ships no run-time
 * for its profile instrumentation (__llvm_profile_runtime is unresolved),
 * so this is how to learn which functions a workload runs.
 *
 * The counters are in a file, named by ZASH_CALLS, that every process maps
 * shared, so subshells count too.  Without ZASH_CALLS nothing is counted.
 *
 * Compiled with -DCALLS_RUN this is the program that runs a workload and
 * prints its counters: "call DISTANCE COUNT", one per line.  It has the
 * file mapped all the while.  z/OS drops what a process wrote to a shared
 * mapping if it ends without msync(), and zash ends in _exit() or exec();
 * but whoever still has the file mapped sees it.
 *
 * A function is known by its distance from main(), which is the same
 * wherever the program is loaded.
 */
#include <fcntl.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

/** Several times the number of functions, about 600. */
static constexpr size_t SLOTS = 8192;

/** Added to a distance, which can be zero or negative: 0 is a free slot. */
static constexpr uint64_t BIAS = (uint64_t)1 << 62;

/** @brief One function's counter. */
typedef struct slot {
    _Atomic uint64_t key; /**< distance from main(), plus #BIAS */
    _Atomic uint64_t count;
} slot;

/** @brief Maps a file of counters, or returns nullptr. */
static slot *map_slots(const char *path, int flags) {
    int fd = open(path, flags, 0600);
    if (fd < 0)
        return nullptr;
    void *p = MAP_FAILED;
    if (ftruncate(fd, (off_t)(SLOTS * sizeof(slot))) == 0)
        p = mmap(nullptr, SLOTS * sizeof(slot), PROT_READ | PROT_WRITE,
                 MAP_SHARED, fd, 0);
    close(fd);
    return p == MAP_FAILED ? nullptr : p;
}

#ifdef CALLS_RUN

/** @brief Runs a command, without its output, and returns its status. */
static int run(char **argv) {
    pid_t pid = fork();
    if (pid == 0) {
        int fd = open("/dev/null", O_WRONLY);
        if (fd >= 0 && dup2(fd, STDOUT_FILENO) >= 0)
            execv(argv[0], argv);
        perror(argv[0]);
        _exit(127);
    }
    int status = -1;
    return pid < 0 || waitpid(pid, &status, 0) < 0 ? -1 : status;
}

/** @brief calls-run FILE PROGRAM [ARG...]: counts in FILE, a new one. */
int main(int argc, char **argv) {
    if (argc < 3) {
        fputs("usage: calls-run FILE PROGRAM [ARG...]\n", stderr);
        return 2;
    }
    slot *v = map_slots(argv[1], O_RDWR | O_CREAT | O_TRUNC);
    if (v == nullptr || setenv("ZASH_CALLS", argv[1], 1) != 0) {
        perror(argv[1]);
        return 2;
    }
    if (run(argv + 2) != 0) {
        fprintf(stderr, "calls-run: %s failed\n", argv[2]);
        return 1;
    }
    size_t n = 0;
    for (size_t i = 0; i < SLOTS; i++)
        if (v[i].key != 0) {
            n++;
            printf("call %lld %llu\n", (long long)(v[i].key - BIAS),
                   (unsigned long long)v[i].count);
        }
    if (n == 0) {
        fprintf(stderr, "calls-run: %s counted nothing\n", argv[2]);
        return 1;
    }
    return 0;
}

#else

int main(int argc, char **argv);
void __cyg_profile_func_enter(void *fn, void *site);
void __cyg_profile_func_exit(void *fn, void *site);

/**
 * @brief The entry point of a function.
 *
 * A 64-bit XPLINK function pointer is the address of two words: the
 * callee's environment, then its entry point.
 */
static uintptr_t entry_of(const void *fn) {
    return ((const uintptr_t *)fn)[1];
}

/** @brief Counts an entry; the compiler calls it. */
void __cyg_profile_func_enter(void *fn, void *site) {
    static slot *v;
    static bool opened;
    (void)site;
    if (!opened) {
        opened = true;
        const char *path = getenv("ZASH_CALLS");
        if (path != nullptr)
            v = map_slots(path, O_RDWR | O_CREAT);
    }
    if (v == nullptr)
        return;
    uintptr_t start = entry_of((const void *)(uintptr_t)&main);
    uint64_t key = (uint64_t)(entry_of(fn) - start) + BIAS;
    size_t i = (size_t)(key >> 3) % SLOTS;
    for (size_t n = 0; n < SLOTS; n++, i = (i + 1) % SLOTS) {
        uint64_t seen = atomic_load(&v[i].key);
        if (seen == 0 && atomic_compare_exchange_strong(&v[i].key, &seen, key))
            seen = key;
        if (seen == key) {
            atomic_fetch_add(&v[i].count, 1);
            return;
        }
    }
}

/** @brief Does nothing; the compiler calls it. */
void __cyg_profile_func_exit(void *fn, void *site) {
    (void)fn;
    (void)site;
}

#endif