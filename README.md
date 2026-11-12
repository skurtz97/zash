# zash

A small, fast POSIX shell for z/OS UNIX System Services, in the Almquist
(ash) tradition. zash aims to be for z/OS what FreeBSD's `sh` is for
FreeBSD: a lean, standards-following `/bin/sh` that is quick at running
scripts and still pleasant to type at.

It is written from scratch in C23. No code is taken from another shell.

## Why

The z/OS `/bin/sh` is dated, and the usual alternatives are bash and zsh.
Those are comfortable interactively but slow as scripting shells, large,
and encourage scripts that run nowhere else. On z/OS that cost is real:
CPU time is billed, and every `fork()` copies an address space.

zash is for shops that care about that:

- **Low-MSU shops and anyone watching script CPU time.** The shell avoids
  creating processes wherever the language allows, and when it must create
  one it prefers `spawn()` so `_BPX_SHAREAS` can keep the child in the same
  address space.
- **Shops that want a modern `/bin/sh`, not a different language.** Scripts
  written for zash are POSIX `sh` scripts. They run under the existing
  `/bin/sh`, dash, FreeBSD sh and bash.
- **People who type at it.** File and command completion, history and line
  editing are in scope, provided they cost a script nothing.

Think "the dash of z/OS", but more usable interactively than dash.

## Goals

1. **A drop-in replacement for the z/OS `/bin/sh`** for POSIX scripts,
   including the z/OS behaviours scripts rely on (`_BPX_SHAREAS`,
   `_BPX_SPAWN_SCRIPT`, `STEPLIB`, file tagging).
2. **Script performance at least equal to `/bin/sh`**, measured on z/OS,
   by using `spawn()` instead of `fork()` and by not creating a process at
   all for builtins, even in pipelines and command substitutions.
3. **Interactive comfort that is free for scripts**: tab completion for
   files and commands, history, emacs-style editing. A built-in editor is
   the default; libedit is a compile-time alternative. Neither is loaded
   or initialised by a non-interactive shell.
4. **ASCII or EBCDIC, chosen at compile time.** The source makes no
   assumption about the character set.
5. **Small and readable.** A few thousand lines, one directory, a plain
   POSIX Makefile.
6. **Heavily tested.** See [Testing](#testing).

## Non-goals

- bash or ksh93 extensions: arrays, `[[ ]]`, process substitution,
  `${var//a/b}`, brace expansion, coprocesses.
- Being buildable with the legacy z/OS XL C/C++ compiler (`xlc`). It does
  not support C23.
- Portability to every UNIX. Linux is supported because that is where
  most development and all sanitizer testing happens; other POSIX systems
  will probably work but are not a target.

## Toolchain

| Platform | Compiler | Standard |
|---|---|---|
| Linux | Clang 21 | `-std=c23` |
| z/OS | IBM Open XL C/C++ (`ibm-clang64`, Clang 21 based) | `-std=c23` |

Clang on both sides is deliberate: one front end, one set of diagnostics,
one language level. The code uses C23 freely (`constexpr`, `nullptr`,
`bool`, attributes, `typeof`, `auto`, fixed-width enums,
`<stdckdint.h>`, `static_assert`); see
[DESIGN.md](DESIGN.md#language-level).

Where the z/OS code generator leaves measurable performance on the table,
a hot routine may be rewritten in HLASM. Any such routine keeps its C
version, which remains the reference and is what Linux builds use.

## Building

```sh
make                 # Linux, clang, -std=c23
make check           # run the test suite
make asan            # build zash-asan (ASan + UBSan) and run the tests
make valgrind        # run the tests under Valgrind
make bench           # CPU time against dash, bash, ksh (or /bin/sh)
make compdb          # write compile_commands.json for clangd

make zos-ascii       # z/OS, ibm-clang, ASCII mode (zopen convention)
make zos-ebcdic      # z/OS, ibm-clang, EBCDIC (IBM-1047) mode
make zos-check       # z/OS: functional tests only, no sanitizers
```

Use `make CC=clang-21` if `clang` is older than 21. The Makefile is one
flat, plain `.POSIX` makefile: it works with any `make` and never invokes
make recursively. Variant builds (sanitizers, the z/OS modes) are single
compile-and-link commands over the source list.

## Testing

Testing is a first-class part of the project, not an afterthought:

- **Behavioural tests** for every feature, as shell scripts with expected
  output. Portable tests are also run under dash and the results compared,
  so a disagreement with an existing ash-family shell is always visible.
- **AddressSanitizer and UndefinedBehaviorSanitizer** builds run the whole
  suite on Linux.
- **Valgrind** runs the whole suite on Linux, including leak checking.
- **Process accounting tests** assert that a construct creates exactly the
  processes it is supposed to (for example, that `$(echo x)` creates
  none), so a performance regression fails the suite.
- **On z/OS** `make zos-check` runs the same behavioural and
  process-accounting tests, plus a z/OS-only group (`tests/zos/`), in
  either character mode. It checks functionality only: there is no ASan,
  UBSan or Valgrind there. The tests use nothing beyond POSIX utilities
  (`awk`, `sed`, `tr`, `wc`, `sort`), and the few that depend on ASCII
  code points are skipped automatically for an EBCDIC build.

See [tests/README.md](tests/README.md) for the layout.

Most memory and undefined-behaviour bugs are not platform specific: a
use-after-free that Valgrind finds on Linux is the same bug on z/OS, where
Valgrind does not exist. Keeping nearly all of the shell portable, with
the z/OS-specific code confined to one small file, is what makes the
Linux tooling worth so much.

## Status

Early development. The scripting core (parser, expansion, spawn-first
execution, redirection, traps, builtins) builds warning-free and passes
its suite on Linux under ASan/UBSan and Valgrind. The interactive layer
follows. **Nothing has been compiled or run on z/OS yet**; `sys_zos.c`
and `tests/zos/` are written from documentation. See
[DESIGN.md](DESIGN.md#roadmap).

CPU seconds (user+sys, children included) on Linux x86-64, `make bench`:

| benchmark | zash | dash | bash |
|---|---|---|---|
| `$(builtin)` x 40000 | 0.01 | 8.00 | 13.83 |
| function calls | 0.03 | 0.09 | 0.35 |
| arithmetic loop | 0.09 | 0.26 | 0.73 |
| small pipelines and `$(a \| b)` | 1.75 | 2.72 | 3.65 |
| `while read` over a file | 0.06 | 0.43 | 0.24 |
| 2000 external commands | 1.56 | 1.79 | 2.18 |
| parameter expansion and `case` | 0.15 | 0.22 | 0.62 |

Linux `fork()` is cheap; on z/OS, where it is not, the process-creation
rows should favour zash by much more. That is still to be measured.

## License

BSD 2-Clause. See [LICENSE](LICENSE).
