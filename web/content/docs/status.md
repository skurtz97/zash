---
weight: 30
title: Status
description: What works on Linux and on z/OS today, and what is still from documentation.
---


## Linux

Feature-complete for a first release: the scripting core, the FreeBSD and Korn
extensions, job control, and the interactive layer (built-in editor with emacs
and vi modes, completion, history, `fc`, libedit optional). It builds
warning-free with Clang as C23 and passes its suite plain, under ASan/UBSan and
under Valgrind.

## z/OS

Builds in both character modes with Open XL, 64-bit, passes its suite including
the `zos/` group, and debugs with `dbx`. The Language Environment heap-checker
run is the one exception: two signal tests fail there and pass in `zos-check`.

Data set redirection and `tso` are the parts still written from documentation.

## Language level

Plain C23, and the project draws the line at the language itself: no
`<stdbit.h>`, `<stdckdint.h>` or other library additions newer than the
platforms' C libraries. A system whose libc is older still builds it.

## Not planned

- bash or ksh93 extensions: arrays, process substitution, `${var//a/b}`, brace
  expansion, coprocesses.
- The legacy z/OS XL C/C++ compiler (`xlc`).
- Portability to every UNIX. Linux is supported and most development and all
  sanitizer testing happens there; other POSIX systems will probably work but
  are not a target.

The roadmap and the reasoning behind each decision are in `DESIGN.md` in the
source tree.
