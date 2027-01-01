/**
 * @file sys.h
 * @brief The platform layer.  sys_posix.c and sys_zos.c implement it. No other
 * file contains platform-specific code.
 */
#ifndef ZASH_SYS_H
#define ZASH_SYS_H

#include <signal.h>

#include "mvsfmt.h"
#include "shell.h"

struct rlimit;
struct rusage;

/**
 * @brief Descriptors 0..SYS_NFD-1 are the script's. The shell's own are above.
 */
static constexpr int SYS_NFD = 10;
/**
 * @brief In an fd map: the child's descriptor is to be closed.
 */
static constexpr int FD_CLOSED = -1;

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
    /** Signals to reset to default in the child, or nullptr. */
    const sigset_t *sigdfl;
    /** The child's signal mask, or nullptr to inherit the shell's. */
    const sigset_t *sigmask;
    /** Process group for the child: -1 to inherit the shell's, 0 to start
     * a new group, otherwise the group to join.  (Job control.) */
    pid_t pgroup;
    /** When not -1: the terminal to make the child's group the foreground
     * group of, as part of creating the child.  (Job control.) */
    int tty_fd;
    /** Working directory for the child, or nullptr to inherit the shell's. */
    const char *cwd;
    /** File creation mask for the child when set_umask is true. */
    mode_t umask;
    bool set_umask;
    /** z/OS MVS job name (1..8 chars, NUL-terminated), or nullptr. */
    const char *jobname;
} spawn_req;

/* Create a process running `path`.  Returns its pid, or -1 with errno. */
[[nodiscard]] UNITY_STATIC pid_t sys_spawn(const spawn_req *rq);
UNITY_STATIC bool sys_spawn_gives_tty(void);
UNITY_STATIC bool sys_spawn_has_chdir(void);
UNITY_STATIC bool sys_spawn_has_umask(void);

/* Like pipe(), dup-above-min and open(), with close-on-exec set. */
[[nodiscard]] UNITY_STATIC int sys_pipe(int fd[2]);
[[nodiscard]] UNITY_STATIC int sys_dupfd(int fd, int min);
[[nodiscard]] UNITY_STATIC int sys_open(const char *path, int flags,
                                        mode_t mode);

/**
 * @brief Resolution constraints for sys_openat_safe() (`openat2` `RESOLVE_*`).
 */
enum : unsigned {
    SYS_RESOLVE_NO_SYMLINKS = 1u << 0, /**< reject any symlink component */
    SYS_RESOLVE_BENEATH = 1u << 1,     /**< stay strictly under dirfd */
};

[[nodiscard]] int sys_open_dir(const char *dir);
[[nodiscard]] int sys_openat_safe(int dirfd, const char *rel, int flags,
                                  mode_t mode, unsigned resolve);
[[nodiscard]] UNITY_STATIC int sys_open_nofollow(const char *path, int flags,
                                                 mode_t mode);
/* Close every open descriptor in [lo..hi] (or [lo..OPEN_MAX) when hi < 0). */
UNITY_STATIC void sys_close_range(int lo, int hi);

/**
 * @brief File type of a directory entry returned by sys_dir_next().
 *
 * Matches lstat() semantics: a symbolic link is always SYS_DT_LNK, so
 * callers that follow symlinks (e.g. directory trailing `/` or exec test)
 * fall back to stat() only on SYS_DT_LNK and SYS_DT_UNKNOWN.
 */
typedef enum sys_dir_type : uint8_t {
    SYS_DT_UNKNOWN, /**< type not provided; caller must stat()/lstat() */
    SYS_DT_REG,     /**< regular file */
    SYS_DT_DIR,     /**< directory */
    SYS_DT_LNK,     /**< symbolic link (target type unknown) */
    SYS_DT_EXTL,    /**< z/OS external symbolic link (MVS load module, etc.) */
    SYS_DT_OTHER,   /**< FIFO, socket, device, etc. */
} sys_dir_type;

/**
 * @brief Directory stream handle for sys_dir_open()/sys_dir_next().
 */
typedef struct sys_dir {
    void *handle;   /**< underlying DIR * */
    bool want_type; /**< true to retrieve entry types (__readdir2 on z/OS) */
} sys_dir;

[[nodiscard]] UNITY_STATIC bool sys_dir_open(sys_dir *d, const char *path,
                                             bool want_type);
UNITY_STATIC const char *sys_dir_next(sys_dir *d, sys_dir_type *type_out);
UNITY_STATIC void sys_dir_close(sys_dir *d);

/* Returns the mask of descriptors 0..SYS_NFD-1 open at startup. */
unsigned sys_init(void);
/**
 * @brief Was the shell started with privileges its invoker does not have?
 *
 * True when the real and effective user or group IDs differed at start-up
 * (a set-user-ID or set-group-ID shell) and, on Linux, when a non-root
 * shell holds capabilities from its file (`setcap`).  The kernel's secure
 * execution flag (AT_SECURE) alone does not count: an SELinux or AppArmor
 * transition sets it for an ordinary login shell, which has nothing to
 * give up and still reads its profiles, as in bash and dash.  Decided on
 * the first call, which main() makes first, so it stays true after the
 * shell has dropped those privileges.
 */
UNITY_STATIC bool sys_setid(void);

/**
 * @brief Give up any capabilities the shell holds (Linux; elsewhere a no-op).
 * @return false if some are still held afterwards.
 */
[[nodiscard]] UNITY_STATIC bool sys_drop_caps(void);

/* How much stack the shell may count on, in bytes; 0 if nothing bounds it. */
size_t sys_stack_size(void);

/* Description of a signal, as strsignal() (which z/OS lacks). */
UNITY_STATIC const char *sys_strsignal(int sig);

/**
 * @brief One entry in a batched signal-action update (sys_sigaction_set()).
 */
typedef struct sys_sigact {
    sigset_t signals;
    void (*handler)(int);
} sys_sigact;

/* Install signal actions for one or more sets of signals (batched on z/OS). */
UNITY_STATIC void sys_sigaction_set(const sys_sigact *acts, size_t n);

/* Fill `buf` with `len` kernel random bytes via getrandom(). */
[[nodiscard]] bool sys_random_bytes(void *buf, size_t len);

/* Wait for a child process, optionally collecting rusage via wait4(). */
[[nodiscard]] UNITY_STATIC pid_t sys_wait(pid_t pid, int *wstatus, int options,
                                          struct rusage *ru);

/* True if sys_wait() with `ru` gives microsecond accuracy incl. grandchildren.
 */
UNITY_STATIC bool sys_wait_rusage_exact(void);

/* Get and/or set resource limits for `pid` (0 = self) via prlimit(). */
[[nodiscard]] UNITY_STATIC int sys_prlimit(pid_t pid, int resource,
                                           const struct rlimit *new_lim,
                                           struct rlimit *old_lim);

/**
 * @brief 1 when built for z/OS (file tags, MVS services), else 0.
 *
 * Code shared by both platforms puts what only z/OS has behind
 * `if (SYS_MVS)`, not `#if`: the compiler checks it on Linux as well and
 * then leaves it out.  The functions marked z/OS below are not linked into
 * the Linux shell, so a call without the guard fails to link there.
 *
 * ZASH_LINT_MVS switches the z/OS code on for Linux test builds (`./build.sh
 * zos-lint`, `./build.sh mvs-paths-linux-asan`).
 */
#if defined(__MVS__) || defined(ZASH_LINT_MVS)
#define SYS_MVS 1
#else
#define SYS_MVS 0
#endif

/**
 * @brief Does a name belong to MVS: `//'DSN'` or `//DD:NAME`?
 *
 * Two bytes settle it for nearly every UNIX path.  A macro, because the
 * constant has to reach the caller's `if` for what that guards to be left
 * out of an unoptimised build too.
 */
#define MVS_PATH(p)                                                            \
    (SYS_MVS && (p)[0] == '/' && (p)[1] == '/' && sys_is_mvs_path(p))

/* ---- file tags and automatic conversion (z/OS) ------------------------ */

/**
 * @brief What a `_TAG_REDIR_*` variable asks for.
 */
typedef enum tag_mode : uint8_t {
    TAG_UNSET, /**< variable not set: the default behaviour */
    TAG_TXT,   /**< treat or tag as text */
    TAG_BIN,   /**< treat or tag as binary */
} tag_mode;

/**
 * @brief Which standard stream a redirection is for.
 */
typedef enum tag_stream : uint8_t { TAG_IN, TAG_OUT, TAG_ERR } tag_stream;

/**
 * @brief The cached values of `_TAG_REDIR_IN`, `_OUT` and `_ERR`,
 *        indexed by tag_stream.  Maintained by variable hooks, so the
 *        redirection code tests a byte and never searches the environment.
 */
extern tag_mode tag_redir[3];

MVS_STATIC tag_mode tag_value(const char *v);

MVS_STATIC void sys_redir_tag(int fd, const char *path, tag_stream stream,
                              tag_mode mode, bool created);
MVS_STATIC void sys_fifo_tag(const char *path);
MVS_STATIC bool sys_autocvt_on(void);
MVS_STATIC void sys_pipe_writer(int rd, int wr, const char *path);
MVS_STATIC void sys_dsn_codeset(const char *value);
MVS_STATIC int sys_dsn_ccsid(void);
MVS_STATIC void sys_dsn_stdin(int fd);
MVS_STATIC void sys_tmp_tag(int fd);
void sys_input_cvt(int fd);

/**
 * @brief A file's tag, as `tag` and `chtag -p` show it.
 */
typedef struct sys_tag {
    int ccsid;        /**< 0: untagged; 65535: binary */
    bool text;        /**< the text flag */
    char codeset[32]; /**< name of the CCSID, or "" */
} sys_tag;

[[nodiscard]] MVS_STATIC int sys_tag_get(const char *path, sys_tag *tag);
[[nodiscard]] MVS_STATIC int sys_tag_get_fd(int fd, sys_tag *tag);
[[nodiscard]] int sys_tag_set(const char *path, const char *codeset, int text);

/* ---- MVS services (z/OS) --------------------------------------------- */

/**
 * @brief The z/OS facts a script can read, each as `$ZOS_<name>` and from
 *        sys_info(SI_<name>).
 *
 * This list is the only place a fact is named: the enum below, the
 * variables' getters and their registration in var_init() are all made
 * from it, so adding a fact is one line here and its case in sys_zos.c.
 * The BPXPRMxx values are cached for ten minutes.
 */
#define ZOS_INFO(X)                                                            \
    X(SYSNAME)      /* system name (&SYSNAME, CVTSNAME) */                     \
    X(SYSPLEX)      /* sysplex name (&SYSPLEX, ECVTSPLX) */                    \
    X(SYSCLONE)     /* system clone ID (&SYSCLONE, ECVTCLON) */                \
    X(LPARNAME)     /* LPAR name (&LPARNAME, ECVTLPNM) */                      \
    X(RELEASE)      /* z/OS version and release, "03.02.00" */                 \
    X(ASID)         /* address space ID of the shell, 4 hex digits */          \
    X(JOBNAME)      /* job name of the shell's address space */                \
    X(JOBID)        /* JES job ID (ASCBASSB -> ASSBJSAB -> JSABJBID) */        \
    X(SMFID)        /* SMF system ID (CVTSMCA -> SMCASID) */                   \
    X(IPLVOL)       /* SYSRES IPL volume serial (CVTSYSAD -> UCBVOLI) */       \
    X(MAXPROCSYS)   /* BPXPRMxx MAXPROCSYS */                                  \
    X(MAXPROCUSER)  /* BPXPRMxx MAXPROCUSER */                                 \
    X(MAXFILEPROC)  /* BPXPRMxx MAXFILEPROC */                                 \
    X(MAXTHREADS)   /* BPXPRMxx MAXTHREADS */                                  \
    X(MAXASSIZE)    /* BPXPRMxx MAXASSIZE */                                   \
    X(AUTOCVT)      /* BPXPRMxx AUTOCVT, "ON" or "OFF" */                      \
    X(OMVS_SYSPLEX) /* BPXPRMxx SYSPLEX, "YES" or "NO" */                      \
    X(BPXPRM)       /* the active BPXPRMxx parmlib member */

typedef enum sys_info_kind : uint8_t {
#define SI_ENUM(name) SI_##name,
    ZOS_INFO(SI_ENUM)
#undef SI_ENUM
} sys_info_kind;

MVS_STATIC const char *sys_info(sys_info_kind kind);
[[nodiscard]] MVS_STATIC bool sys_rmon(mvs_rmon *out);
MVS_STATIC bool sys_is_extlink(const char *path);
[[nodiscard]] MVS_STATIC ssize_t sys_read_extlink(const char *path, char *buf,
                                                  size_t bufsz);
[[nodiscard]] MVS_STATIC bool sys_proc_info(pid_t pid, mvs_proc_info *out);
[[nodiscard]] MVS_STATIC ssize_t sys_mvs_sym_subst(const char *pattern,
                                                   char *out, size_t outsz);
[[nodiscard]] MVS_STATIC bool sys_csrsi(mvs_csrsi *out);

MVS_STATIC bool sys_has_catalog(void);
[[nodiscard]] MVS_STATIC bool sys_catalog_list(const char *filter,
                                               mvs_name_fn *fn, void *arg,
                                               bool *truncated);
[[nodiscard]] MVS_STATIC bool sys_pds_members(const char *dsn, mvs_name_fn *fn,
                                              void *arg);
[[nodiscard]] MVS_STATIC bool sys_dd_names(mvs_name_fn *fn, void *arg);
[[nodiscard]] MVS_STATIC int sys_dd_info(const char *ddname, char *out,
                                         size_t outsz);
[[nodiscard]] MVS_STATIC int sys_dynalloc(const char *request, char *msg,
                                          size_t msglen);

MVS_STATIC bool sys_is_mvs_path(const char *path);
MVS_STATIC mvs_kind sys_mvs_stat(const char *path, bool want_kind);
MVS_STATIC bool sys_mvs_access(const char *path, char op);
[[nodiscard]] MVS_STATIC int sys_mvs_open_in(const char *path,
                                             const char *tmpdir, char *err,
                                             size_t errsz, char *left,
                                             size_t leftsz);
[[nodiscard]] MVS_STATIC int sys_mvs_open_out(const char *path, bool append,
                                              bool noclobber,
                                              const char *tmpdir, void **out,
                                              char *left, size_t leftsz);
MVS_STATIC int sys_mvs_out_fd(const void *out);
[[nodiscard]] MVS_STATIC bool sys_mvs_close_out(void *out, bool commit);

#endif
