/**
 * @file unity.c
 * @brief The whole shell as one translation unit: what the Makefile
 *        compiles for zash, all but its two z/OS debug builds.
 *
 * The compiler then sees every call and can inline across files, on z/OS
 * too, without link-time optimisation.  In return a file-scope name, static
 * or not, has to be unique across src/ (STANDARDS.md, 7.3).
 *
 * Each file still compiles on its own, and `make zos-lint`, `make tidy` and
 * the fuzz targets build them that way.  A new source file is added here
 * and to COMMON or MVSSRC in the Makefile; zos-lint compares the lists.
 *
 * This file is committed, not generated: text a z/OS shell writes is
 * EBCDIC, and the sources around it are ISO8859-1.
 */

/* UNITY_STATIC (linkage.h) is `static` here. */
#define ZASH_UNITY 1

/* An included file counts as a header, where a global without `extern` is
 * most likely a mistake.  These are not headers. */
#ifdef __clang__
#if __has_warning("-Wtentative-definitions")
#pragma clang diagnostic ignored "-Wtentative-definitions"
#endif
#endif

/* First, because it defines the feature-test macro (_GNU_SOURCE,
 * _XPLATFORM_SOURCE) its system headers need, and only the first inclusion
 * of a system header counts. */
#ifdef __MVS__
#include "sys_zos.c"
#else
#include "sys_posix.c"
#endif

#include "alias.c"
#include "arith.c"
#include "builtin.c"
#include "builtin_ext.c"
#include "complete.c"
#include "cond.c"
#include "edit_builtin.c"
#include "exec.c"
#include "expand.c"
#include "history.c"
#include "input.c"
#include "interact.c"
#include "jobs.c"
#include "main.c"
#include "parser.c"
#include "pattern.c"
#include "printf.c"
#include "redir.c"
#include "test.c"
#include "trap.c"
#include "unparse.c"
#include "util.c"
#include "var.c"

/* What only z/OS has, and the Linux test build that simulates it. */
#if SYS_MVS
#include "builtin_zos.c"
#include "mvsfmt.c"
#endif
