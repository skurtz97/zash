/**
 * @file linkage.h
 * @brief How a function that crosses files inside the shell is marked.
 *
 * zash is one translation unit (unity.c), so what only the shell uses needs
 * no external linkage there.  The same files also compile one by one, for
 * the z/OS debug builds, the fuzz targets, zos-lint and tidy, and then such
 * a function has to be visible to the others.
 *
 *   static        used in its own file only
 *   UNITY_STATIC  used by other files of the shell, by no other program:
 *                 static in the unity build
 *   MVS_STATIC    the same, for what only z/OS defines.  Elsewhere calls to
 *                 it are compiled out and leave a declaration, which must
 *                 not be static
 *   neither       zashcheck or zashfmt calls it or stands in for it
 *
 * ci/check-linkage.sh, which `lua build.lua zos-lint` runs, holds the sources
 * to it.
 *
 * The Linux test build with the z/OS code (ZASH_LINT_MVS) links
 * tests/tools/mvs_sim.c beside unity.c, so there it means nothing either.
 */
#ifndef ZASH_LINKAGE_H
#define ZASH_LINKAGE_H

#if defined(ZASH_UNITY) && !defined(ZASH_LINT_MVS)
#define UNITY_STATIC static
#else
#define UNITY_STATIC
#endif

#ifdef __MVS__
#define MVS_STATIC UNITY_STATIC
#else
#define MVS_STATIC
#endif

#endif
