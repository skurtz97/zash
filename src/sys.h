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

/**
 * @brief Descriptors 0..SYS_NFD-1 are the script's. The shell's own are above.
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
    /** Signals to reset to default in the child, or nullptr. */
    const sigset_t *sigdfl;
    /** Process group for the child: -1 to inherit the shell's, 0 to start
     * a new group, otherwise the group to join.  (Job control.) */
    pid_t pgroup;
    /** When not -1: the terminal to make the child's group the foreground
     * group of, as part of creating the child.  (Job control.) */
    int tty_fd;
} spawn_req;

/* Create a process running `path`.  Returns its pid, or -1 with errno. */
[[nodiscard]] pid_t sys_spawn(const spawn_req *rq);
bool sys_spawn_gives_tty(void);

/* Like pipe(), dup-above-min and open(), with close-on-exec set. */
[[nodiscard]] int sys_pipe(int fd[2]);
[[nodiscard]] int sys_dupfd(int fd, int min);
[[nodiscard]] int sys_open(const char *path, int flags, mode_t mode);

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
bool sys_setid(void);

/**
 * @brief Give up any capabilities the shell holds (Linux; elsewhere a no-op).
 * @return false if some are still held afterwards.
 */
[[nodiscard]] bool sys_drop_caps(void);

/* How much stack the shell may count on, in bytes; 0 if nothing bounds it. */
size_t sys_stack_size(void);

/* Description of a signal, as strsignal() (which z/OS lacks). */
const char *sys_strsignal(int sig);

/**
 * @brief 1 when built for z/OS (file tags, MVS services), else 0.
 *
 * A compile-time constant, so that on other systems the calls guarded by
 * it are removed entirely.
 */
#if defined(__MVS__) || defined(ZASH_LINT_MVS) /* lint: make zos-lint */
#define SYS_MVS 1
#else
#define SYS_MVS 0
#endif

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

tag_mode tag_value(const char *v);

/**
 * @brief Does this platform have file tags at all?
 *
 * False on Linux, where the calls below do nothing and are never made.
 */
bool sys_has_tags(void);

void sys_redir_tag(int fd, tag_stream stream, tag_mode mode, bool created);
void sys_tmp_tag(int fd);
void sys_input_cvt(int fd);

/**
 * @brief A file's tag, as `tag` and `chtag -p` show it.
 */
typedef struct sys_tag {
    int ccsid;        /**< 0: untagged; 65535: binary */
    bool text;        /**< the text flag */
    char codeset[32]; /**< name of the CCSID, or "" */
} sys_tag;

[[nodiscard]] int sys_tag_get(const char *path, sys_tag *tag);
[[nodiscard]] int sys_tag_get_fd(int fd, sys_tag *tag);
[[nodiscard]] int sys_tag_set(const char *path, const char *codeset, int text);

/* ---- MVS services (z/OS) --------------------------------------------- */

/**
 * @brief Facts about the system, for the ZOS_* variables and the prompt.
 */
typedef enum sys_info_kind : uint8_t {
    SI_SYSNAME,      /**< system name (&SYSNAME, CVTSNAME) */
    SI_SYSPLEX,      /**< sysplex name (&SYSPLEX, ECVTSPLX) */
    SI_SYSCLONE,     /**< system clone ID (&SYSCLONE, ECVTCLON) */
    SI_LPARNAME,     /**< LPAR name (&LPARNAME, ECVTLPNM) */
    SI_RELEASE,      /**< z/OS version and release, "03.02" */
    SI_ASID,         /**< address space ID of the shell, 4 hex digits */
    SI_JOBNAME,      /**< job name of the shell's address space */
    SI_JOBID,        /**< JES job ID (ASCBASSB -> ASSBJSAB -> JSABJBID) */
    SI_SMFID,        /**< SMF system ID (CVTSMCA -> SMCASID) */
    SI_IPLVOL,       /**< SYSRES IPL volume serial (CVTSYSAD -> UCBVOLI) */
    SI_MAXPROCSYS,   /**< BPXPRMxx MAXPROCSYS (cached, 10m TTL) */
    SI_MAXPROCUSER,  /**< BPXPRMxx MAXPROCUSER (cached, 10m TTL) */
    SI_MAXFILEPROC,  /**< BPXPRMxx MAXFILEPROC (cached, 10m TTL) */
    SI_MAXTHREADS,   /**< BPXPRMxx MAXTHREADS (cached, 10m TTL) */
    SI_MAXASSIZE,    /**< BPXPRMxx MAXASSIZE (cached, 10m TTL) */
    SI_AUTOCVT,      /**< BPXPRMxx AUTOCVT ("ON"/"OFF", cached, 10m TTL) */
    SI_OMVS_SYSPLEX, /**< BPXPRMxx SYSPLEX ("YES"/"NO", cached, 10m TTL) */
    SI_BPXPRM,       /**< active BPXPRMxx parmlib member (cached, 10m TTL) */
} sys_info_kind;

const char *sys_info(sys_info_kind kind);

bool sys_has_catalog(void);
[[nodiscard]] bool sys_catalog_list(const char *filter, mvs_name_fn *fn,
                                    void *arg, bool *truncated);
[[nodiscard]] bool sys_pds_members(const char *dsn, mvs_name_fn *fn, void *arg);
[[nodiscard]] bool sys_dd_names(mvs_name_fn *fn, void *arg);
[[nodiscard]] int sys_dd_info(const char *ddname, char *out, size_t outsz);
[[nodiscard]] int sys_dynalloc(const char *request, char *msg, size_t msglen);

bool sys_is_mvs_path(const char *path);
mvs_kind sys_mvs_stat(const char *path, bool want_kind);
bool sys_mvs_access(const char *path, char op);
[[nodiscard]] int sys_mvs_open_in(const char *path, const char *tmpdir);
[[nodiscard]] int sys_mvs_open_out(const char *path, bool append,
                                   bool noclobber, const char *tmpdir,
                                   void **out);
int sys_mvs_out_fd(const void *out);
[[nodiscard]] bool sys_mvs_close_out(void *out, bool commit);

typedef enum vsam_op : uint8_t { VSAM_GET, VSAM_SCAN, VSAM_COUNT } vsam_op;
typedef void vsam_emit_fn(const char *rec, size_t len, void *ctx);
[[nodiscard]] int sys_vsam(vsam_op op, const char *path, const char *key,
                           vsam_emit_fn *emit, void *ctx, size_t *count_out,
                           char *err, size_t errsz);

#endif
