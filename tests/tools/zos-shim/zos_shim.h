/*
 * zos_shim.h - just enough of the z/OS C library's declarations to
 * compile src/sys_zos.c on Linux with -fsyntax-only (./build.sh zos-lint).
 *
 * This catches typos, type errors, missing includes and warnings in the
 * z/OS layer before it reaches a z/OS compiler.  It proves nothing about
 * behaviour, and the declarations are transcribed from the z/OS headers
 * (fcntl.h is in the project docs; the rest from the XL C/C++ Runtime
 * Library Reference), so a mismatch here is a mismatch to fix here.
 * Forced in with -include, after the real system headers.
 */
#ifndef ZOS_SHIM_H
#define ZOS_SHIM_H
/* Tell the sources they are being checked, not built: this is 64-bit
 * Linux, and sys_zos.c asserts the real build is 31-bit. */
#define ZASH_ZOS_SHIM 1
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <spawn.h>
#include <stdint.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <unistd.h>

#define __MVS__ 1

/* -fzos-le-char-mode=ascii, the ASCII build: __CHARSET_LIB is 1 there
 * (the z/OS <le/features.h> defaults it to __EBCDIC, 0), so the tagging
 * code's double guard (STANDARDS.md 5.2) compiles here as on z/OS. */
#define __CHARSET_LIB 1

/* <fcntl.h> with __FX (_OPEN_SYS_FILE_EXT) */
/* getrlimit(): storage above the 2 GB bar, RACF's MEMLIMIT (sys/resource.h,
 * value from z/OS 3.1). */
#define RLIMIT_MEMLIMIT 7
int prlimit(pid_t, int, const struct rlimit *, struct rlimit *);

#define F_CLOSFD 9
#define F_SETTAG 12
#define F_CONTROL_CVT 13
struct f_cnvrt {
    int cvtcmd;
    short pccsid;
    short fccsid;
};
#define SETCVTOFF 0
#define SETCVTON 1
#define SETAUTOCVTON 2
#define QUERYCVT 3
#define SETCVTALL 4
#define SETAUTOCVTALL 5

/* <fcntl.h> with _XPLATFORM_SOURCE (BPX4OAT openat2) */
#ifndef O_PATH
#define O_PATH 0x00080000
#endif
#ifndef O_NOFOLLOW
#define O_NOFOLLOW 0x00004000
#endif
#ifndef O_DIRECTORY
#define O_DIRECTORY 0x00008000
#endif
#define RESOLVE_NO_SYMLINKS 0x04
#define RESOLVE_BENEATH 0x08
struct open_how {
    uint64_t flags;
    uint64_t mode;
    uint64_t resolve;
};
long openat2(int, const char *, struct open_how *, size_t);

/* <unistd.h> with _XPLATFORM_SOURCE */
int pipe2(int[2], int);

/* <sys/stat.h>: the tag lives in struct stat; Linux's has none, so the
 * shim's stat(), fstat() and lstat() take a z/OS-shaped structure. */
typedef unsigned short __ccsid_t;
struct file_tag {
    unsigned short ft_ccsid;
    unsigned int ft_txtflag : 1;
    unsigned int ft_deferred : 1;
    unsigned int ft_rsvflags : 14;
};
struct zos_stat {
    dev_t st_dev;
    ino_t st_ino;
    nlink_t st_nlink;
    mode_t st_mode;
    uid_t st_uid;
    gid_t st_gid;
    off_t st_size;
    struct timespec st_mtim; /* st_mtime is a macro for a part of it */
    unsigned int st_genvalue;
    struct file_tag st_tag;
};
/* <sys/modes.h>: external symbolic link flag in st_genvalue */
#define S_IFEXTL 0x00000001u
#define S_ISEXTL(m, gv) (S_ISLNK(m) && ((gv) & S_IFEXTL))
/* "stat" names both the structure and the function, as on z/OS. */
int zos_stat(const char *, struct zos_stat *);
int zos_fstat(int, struct zos_stat *);
int zos_lstat(const char *, struct zos_stat *);
int zos_fstatat(int, const char *, struct zos_stat *, int);
#define stat zos_stat
#define fstat zos_fstat
#define lstat zos_lstat
#define fstatat zos_fstatat

/* <dirent.h> (__OE_4): __opendir2() and __readdir2() */
DIR *__opendir2(const char *, size_t);
struct dirent *__readdir2(DIR *, struct stat *);

/* __chattr() and attrib_t (<sys/stat.h>, _OPEN_SYS_FILE_EXT) */
typedef struct {
    unsigned int att_filetagchg : 1;
    struct file_tag att_filetag;
} attrib_t;
int __chattr(char *, attrib_t *, int);
int __fchattr(int, attrib_t *, int);
int __chattrat(int, char *, attrib_t *, int, int);

/* <_Ccsid.h> */
#define _CSNAME_LEN_MAX 16
__ccsid_t __toCcsid(char *);
int __toCSName(__ccsid_t, char *);

/* <_Nascii.h> */
#define _CVTSTATE_OFF 0
#define _CVTSTATE_ON 1
#define _CVTSTATE_QUERY 4
int __ae_autoconvert_state(int);

/* <stdlib.h>: storage below 2 GB, i.e. reachable with 31 bits */
void *__malloc31(size_t);
void __free31(void *);

/* <sys/utsname.h> */
int __osname(struct utsname *);

/* <stdlib.h> fetch() */
typedef int (*__fetch_t)(void);
__fetch_t fetch(const char *);
int release(void (*)(void));

/* <signal.h>: LE's abend signal and __sigactionset() (BPX4SA2). */
#ifndef SIGABND
#define SIGABND 18
#endif
#define __SSET_IGINVALID 0x80000000
typedef struct __sigactionset_s {
    sigset_t __sa_signals;
    void (*__sa_handler)(int);
    sigset_t __sa_mask;
    void (*__sa_sigaction)(int, siginfo_t *, void *);
    int __sa_flags;
    char __sa_resv[4];
} __sigactionset_t;
int __sigactionset(size_t, const __sigactionset_t[], size_t *,
                   __sigactionset_t[], int);

/* <spawn.h> (z/OS spawn() / __spawn2(), not posix_spawn) */
struct inheritance {
    short flags;
    pid_t pgroup;
    sigset_t sigmask;
    sigset_t sigdefault;
    int ctlttyfd;
};
struct __inheritance {
    short flags;
    pid_t pgroup;
    sigset_t sigmask;
    sigset_t sigdefault;
    int ctlttyfd;
    char *cwdptr;
    int cwdlen;
    int acctdatalen;
    char *acctdataptr;
    int umask;
    char userid[9];
    char jobname[9];
    int regionsize;
    int timelimit;
};
#define SPAWN_SETGROUP 0x01
#define SPAWN_SETSIGMASK 0x02
#define SPAWN_SETSIGDEF 0x04
#define SPAWN_SETTCPGRP 0x08
#define SPAWN_SETCWD 0x10
#define SPAWN_SETUMASK 0x20
#define SPAWN_SETJOBNAME 0x40
#define SPAWN_MUSTBELOCAL 0x80
#define SPAWN_NEWPGROUP (-1)
#define SPAWN_FDCLOSED (-1)
pid_t spawn(const char *, const int, const int[], const struct inheritance *,
            const char *[], const char *[]);
pid_t __spawn2(const char *, const int, const int[],
               const struct __inheritance *, const char *[], const char *[]);

/* #pragma linkage is ignored by clang on Linux */
#pragma GCC diagnostic ignored "-Wunknown-pragmas"
/* <stdio.h>: fldata(), for sys_mvs_stat().  The bit-fields up to
 * __dsorgPDSE as z/OS 3.1's stdio.h declares them; the device type, which
 * is an enum there, and the device-specific union are not used here. */
#include <stdio.h>
typedef struct __fileData {
    unsigned int __recfmF : 1, __recfmV : 1, __recfmU : 1, __recfmS : 1,
        __recfmBlk : 1, __recfmASA : 1, __recfmM : 1, __dsorgPO : 1,
        __dsorgPDSmem : 1, __dsorgPDSdir : 1, __dsorgPS : 1,
        __dsorgConcat : 1, __dsorgMem : 1, __dsorgHiper : 1,
        __dsorgTemp : 1, __dsorgVSAM : 1, __dsorgHFS : 1, __openmode : 2,
        __modeflag : 4, __dsorgPDSE : 1, __vsamRLS : 3, __vsamEA : 1,
        __recfmB : 1, __reserve2 : 3;
    int __device;
    unsigned long __blksize, __maxreclen;
    char *__dsname;
} fldata_t;
int fldata(FILE *file, char *filename, fldata_t *info);

typedef struct __amrctype {
    union {
        int __error;
        struct {
            unsigned short __syscode, __rc;
        } __abend;
        struct {
            unsigned char __fdbk_fill, __rc, __ftncd, __fdbk;
        } __feedback;
        struct {
            unsigned short __svc99_info, __svc99_error;
        } __alloc;
    } __code;
    unsigned int __RBA;
    unsigned int __last_op;
} __amrc_type;

extern __amrc_type *__amrc;
#define __IO_INIT 0
#define __SVC99_ALLOC 50
#define __SVC99_ALLOC_NEW 51
#define __SVC99_UNALLOC 52
#define __VSAM_OPEN_FAIL 100

#endif
