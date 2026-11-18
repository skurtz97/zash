# zash

A small, fast POSIX shell for z/OS UNIX System Services, in the Almquist
(ash) tradition. zash aims to be for z/OS what FreeBSD's `sh` is for
FreeBSD: a lean, standards-following `/bin/sh` that is quick at running
scripts and still pleasant to type at.

It is written from scratch in C11. No code is taken from another shell.

## Why

The z/OS `/bin/sh` is dated, and the usual alternatives are bash and zsh.
Those are comfortable interactively but slow as scripting shells, large,
and encourage scripts that run nowhere else. On z/OS that cost is real:
CPU time is billed, and every `fork()` copies an address space.

zash is for shops that care about that:

- **Low-MSU shops and anyone watching script CPU time.** The shell does its
  work in-process wherever the language allows. When a process is needed it
  uses `spawn()`, so `_BPX_SHAREAS` can keep the child in the same address
  space.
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
3. **Interactive comfort that is free for scripts**: job control, tab
   completion for files and commands, history, emacs- and vi-style
   editing. A built-in editor is the default; libedit is a compile-time
   alternative. Neither is initialised by a non-interactive shell.
4. **The Korn shell features z/OS scripts actually use**: `print`,
   `whence`, `typeset`, `function name { }`, `(( ))`, `let`, aliases;
   accepted only where they cost other scripts nothing.
5. **ASCII or EBCDIC, chosen at compile time.** The source makes no
   assumption about the character set.
6. **Small and readable.** One directory, a plain POSIX Makefile, every
   function documented.
7. **Heavily tested.** See [Testing](#testing).

## Non-goals

- bash or ksh93 extensions: arrays, process substitution,
  `${var//a/b}`, brace expansion, coprocesses. (`[[ ]]` is planned.)
- Being buildable with the legacy z/OS XL C/C++ compiler (`xlc`).
- Portability to every UNIX. Linux is supported: most development and all
  sanitizer testing happens there. Other POSIX systems will probably work,
  but are not a target.

## Toolchain

| Platform | Compiler | Standard |
| --- | --- | --- |
| Linux | Clang (GCC also builds it cleanly) | `-std=c17` |
| z/OS | IBM Open XL C/C++ (`ibm-clang`) | `-std=c17` |

The code is plain C11; the few attributes it uses are behind macros. See
[DESIGN.md](DESIGN.md#language-level) for the language level and the
coding style.

Where the z/OS code generator leaves measurable performance on the table,
a hot routine may be rewritten in HLASM. Any such routine keeps its C
version, which remains the reference and is what Linux builds use.

## Building

```sh
make                 # Linux, clang, -std=c17
make EDIT=libedit LDLIBS=-ledit   # use libedit, not the built-in editor
make check           # run the test suite
make asan            # build zash-asan (ASan + UBSan) and run the tests
make valgrind        # run the tests under Valgrind
make bench           # CPU time against dash, bash, ksh (or /bin/sh)
make compdb          # write compile_commands.json for clangd
make format tidy doc # clang-format, clang-tidy, Doxygen

make zos-ascii       # z/OS, ibm-clang, ASCII mode (zopen convention)
make zos-ebcdic      # z/OS, ibm-clang, EBCDIC (IBM-1047) mode
make zos-check       # z/OS: functional tests only, no sanitizers
make zos-heapcheck   # z/OS: the same tests with LE heap check zones on
make zos-debug       # z/OS: unoptimised ./zash-dbg for dbx
make zos-dbx         # z/OS: run ./zash-dbg under dbx
make zos-amblist     # z/OS: CSECT map of the program object
```

Set `CC`, `CLANG_FORMAT` and `CLANG_TIDY` to pick tool versions. The
Makefile is one flat, plain `.POSIX` makefile: it works with any `make`
and never invokes make recursively. Variant builds (sanitizers, the
z/OS modes) are single compile-and-link commands over the source list.

## Testing

The project is tested at several levels:

- **Behavioural tests** for every feature, as shell scripts with expected
  output. Portable tests are also run under dash and the results compared,
  so a disagreement with an existing ash-family shell is always visible.
- **AddressSanitizer and UndefinedBehaviorSanitizer** builds run the whole
  suite on Linux.
- **Valgrind** runs the whole suite on Linux, including leak checking.
- **Process accounting tests** assert the exact process count of a
  construct (for example, `$(echo x)` creates none), so a performance
  regression fails the suite.
- **Interactive tests** drive the shell through a pseudo-terminal: editor
  keys in both modes, completion, history, prompts and job control. They
  need python3 and are skipped without it.
- **On z/OS** `make zos-check` runs the same behavioural and
  process-accounting tests, plus a z/OS-only group (`tests/zos/`), in
  either character mode. There is no ASan, UBSan or Valgrind there, but
  Language Environment can put a check zone after every heap element and
  validate the heap on every request, which turns an overlay into a
  U4042 abend: `make zos-heapcheck` runs the whole suite that way, and
  `tests/zos/fuzz.sh` runs its own cases under it.
- **A debugger** is `lldb` on Linux (`make debug`, `make attach`) and
  `dbx` on z/OS (`make zos-debug`, `make zos-dbx`); `make zos-amblist`
  maps the CSECTs of the program object when a module-level question
  comes up. Break by function (`st in main`) or by address; on a build
  from ibm-clang, `st at "file":line` does not resolve the source, while
  `next` and `where` report file and line correctly. The tests use
  nothing beyond POSIX utilities
  (`awk`, `sed`, `tr`, `wc`, `sort`), and the few that depend on ASCII
  code points are skipped automatically for an EBCDIC build.

See [tests/README.md](tests/README.md) for the layout.

Memory and undefined-behaviour bugs are rarely platform specific: a
use-after-free Valgrind finds on Linux is the same bug on z/OS, which has
no Valgrind. The shell stays portable, with the z/OS-specific code in one
small file. That is what makes the Linux tooling useful.

## Status

On Linux the shell is feature-complete for its first release: the
scripting core, the FreeBSD and Korn extensions, job control, and the
interactive layer (built-in editor with emacs and vi modes, completion,
history, `fc`; libedit optional). It builds warning-free with Clang and
GCC as C11 and passes its suite plain, under ASan/UBSan, and under
Valgrind.

**Nothing has been compiled or run on z/OS yet.** `sys_zos.c`, the EBCDIC
control codes in `charset.h` and `tests/zos/` are written from
documentation. That build is the next milestone; see
[DESIGN.md](DESIGN.md#roadmap).

CPU seconds (user+sys, children included) on Linux x86-64, `make bench`.
Timings vary by a few hundredths between runs, and the two
process-creation rows by more:

| benchmark | zash | dash | bash |
| --- | --- | --- | --- |
| `$(builtin)` x 40000 | 0.02 | 7.80 | 13.44 |
| function calls | 0.03 | 0.08 | 0.25 |
| arithmetic loop | 0.08 | 0.20 | 0.56 |
| `(( ))`, `let`, integer variables | 0.11 | n/a | 0.72 |
| small pipelines and `$(a \| b)` | 1.66 | 2.58 | 3.55 |
| `while read` over a file | 0.05 | 0.38 | 0.30 |
| 2000 external commands | 1.46 | 1.42 | 1.97 |
| parameter expansion and `case` | 0.15 | 0.18 | 0.74 |

Running an external command costs zash about what it costs dash on
Linux, where `fork()` is cheap. On z/OS, where it is not, the
process-creation rows should favour zash by much more. That is still to
be measured.

## License

BSD 2-Clause. See [LICENSE](LICENSE).
