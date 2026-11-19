<picture>
  <source media="(prefers-color-scheme: dark)"
          srcset="packaging/zash-mono-dark.svg">
  <img src="packaging/zash-mono-light.svg" alt="zash" width="128">
</picture>

# zash

A small, fast POSIX shell for z/OS UNIX System Services, in the Almquist
(ash) tradition. zash aims to be for z/OS what FreeBSD's `sh` is for
FreeBSD: a lean, standards-following `/bin/sh` that is quick at running
scripts and still pleasant to type at.

It is written from scratch in C17. No code is taken from another shell.

## Contents

- [Why](#why)
- [Goals](#goals)
- [Non-goals](#non-goals)
- [Toolchain](#toolchain)
- [Building](#building)
- [Testing](#testing)
- [Status](#status)
- [Roadmap](#roadmap)
- [License](#license)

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
   editing. The keys are bash's, and `bind '^[[H'=beginning-of-line`
   moves one in the BSD shells' notation. A built-in editor is the
   default and libedit is a compile-time alternative. Neither is
   initialised by a non-interactive shell.
4. **The Korn shell features z/OS scripts actually use**: `print`,
   `whence`, `typeset`, `function name { }`, `(( ))`, `let`, aliases.
   They are accepted only where they cost other scripts nothing.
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

The code is plain C17. The few attributes it uses are behind macros. See
[DESIGN.md](DESIGN.md#language-level) for the language level and the
coding style.

Where the z/OS code generator leaves measurable performance on the table,
a hot routine may be rewritten in HLASM. Any such routine keeps its C
version. That stays the reference, and it is what Linux builds use.

## Building

```sh
make                 # Linux, clang, -std=c17
make EDIT=libedit LDLIBS=-ledit   # use libedit, not the built-in editor
make check           # run the test suite
make asan            # build zash-asan (ASan + UBSan) and run the tests
make valgrind        # run the tests under Valgrind
make bench           # CPU time against dash, bash, ksh, zsh, oksh (or /bin/sh)
make compdb          # write compile_commands.json for clangd
make format tidy doc # clang-format, clang-tidy, Doxygen

make zos-ascii       # z/OS, ibm-clang, ASCII mode (zopen convention)
make zos-ebcdic      # the same in EBCDIC (IBM-1047), as zash-ebcdic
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
- **Security tests** (`tests/zos/security.sh`) check what the shell must
  never do: create a file more permissive than the umask allows, look for
  a command in the current directory, or run what an expansion or a file
  name produced.
- **Interactive tests** drive the shell through a pseudo-terminal: editor
  keys in both modes, completion, history, prompts and job control. They
  need python3 and are skipped without it.
- **On z/OS** `make zos-check` runs the same behavioural and
  process-accounting tests, plus a z/OS-only group (`tests/zos/`), in
  either character mode. There is no ASan, UBSan or Valgrind there, but
  Language Environment can put a check zone after every heap element and
  validate the heap on every request, so an overlay becomes a U4042
  abend: `make zos-heapcheck` runs the whole suite that way, and
  `tests/zos/fuzz.sh` runs its own cases under it.
- **A debugger** is `lldb` on Linux (`make debug`, `make attach`) and
  `dbx` on z/OS (`make zos-debug`, `make zos-dbx`). `make zos-amblist`
  maps the CSECTs of the program object when a module-level question
  comes up. Break by function (`st in main`) or by address. On a build
  from ibm-clang, `st at "file":line` does not resolve the source. `next`
  and `where` report file and line correctly. The tests use
  nothing beyond POSIX utilities
  (`awk`, `sed`, `tr`, `wc`, `sort`), and the few that depend on ASCII
  code points are skipped automatically for an EBCDIC build.

See [tests/README.md](tests/README.md) for the layout.

Memory and undefined-behaviour bugs are rarely platform specific: a
use-after-free Valgrind finds on Linux is the same bug on z/OS, where
there is no Valgrind. The shell stays portable, with the z/OS-specific code in one
small file. That is what makes the Linux tooling useful.

## Status

On Linux the shell is feature-complete for its first release: the
scripting core, the FreeBSD and Korn extensions, job control, and the
interactive layer (built-in editor with emacs and vi modes, completion,
history and `fc`, libedit optional). It builds warning-free with Clang and
GCC as C17 and passes its suite plain, under ASan/UBSan, and under
Valgrind.

On z/OS it builds in both character modes with Open XL, passes its suite
(including the `zos/` group, run under the LE heap checker) and debugs
with `dbx`. `make zos-debug`, `zos-dbx`, `zos-heapcheck` and
`zos-amblist` are the entry points. Data set redirection and `tso` are
the parts still written from documentation. See
[DESIGN.md](DESIGN.md#roadmap).

CPU seconds (user+sys, children included) on Linux x86-64, `make bench`.
Timings vary by a few hundredths between runs, and the two
process-creation rows by more:

| benchmark | zash | dash | bash | ksh93 | oksh |
| --- | --- | --- | --- | --- | --- |
| `$(builtin)` x 40000 | 0.01 | 9.71 | 20.25 | 0.09 | 27.83 |
| function calls | 0.03 | 0.08 | 0.25 | 0.10 | 0.12 |
| arithmetic loop | 0.07 | 0.18 | 0.54 | 0.25 | 0.32 |
| `let` and integer variables | 0.10 | n/a | 0.78 | 0.35 | 0.44 |
| `(( ))` as a command | 0.07 | n/a | 0.33 | 0.09 | 0.30 |
| `[[ ]]` in a loop | 0.04 | n/a | 0.29 | 0.13 | n/a |
| small pipelines and `$(a \| b)` | 1.21 | 2.60 | 3.47 | 1.33 | 2.62 |
| `while read` over a file | 0.06 | 0.06 | 0.22 | 0.10 | 0.09 |
| 2000 external commands | 0.52 | 0.53 | 0.79 | 0.56 | 0.83 |
| parameter expansion and `case` | 0.11 | 0.18 | 0.52 | 0.39 | 0.35 |
| `[ ]` tests in a loop | 0.06 | 0.16 | 0.43 | 0.16 | 0.23 |
| count a log by level and hour | 0.04 | 0.05 | 0.14 | 0.07 | 0.07 |
| render and check 100 configs | 0.42 | 0.48 | 0.61 | 0.26 | 0.57 |
| --- | --- | --- | --- | --- | --- |
| `$(builtin)` x 40000 | 0.01 | 13.08 | 29.48 | 0.10 | 40.03 |
| function calls | 0.02 | 0.07 | 0.24 | 0.12 | 0.12 |
| arithmetic loop | 0.08 | 0.18 | 0.53 | 0.26 | 0.32 |
| `(( ))`, `let`, integer variables | 0.08 | n/a | 0.55 | 0.22 | 0.32 |
| small pipelines and `$(a \| b)` | 2.34 | 3.78 | 5.24 | 1.54 | 3.72 |
| `while read` over a file | 0.05 | 0.07 | 0.23 | 0.11 | 0.10 |
| 2000 external commands | 0.56 | 0.53 | 0.85 | 0.58 | 0.80 |
| parameter expansion and `case` | 0.11 | 0.19 | 0.51 | 0.39 | 0.35 |
| `[ ]` tests in a loop | 0.05 | 0.16 | 0.43 | 0.17 | 0.22 |

The `bench/` scripts double as tests: `bench/run.sh` compares each
shell's output with the reference shell's, so a wrong answer fails
instead of merely being timed. `bench/report.sh` (count a log by level
and hour) and `bench/deploy.sh` (render and check 100 configs) are the
two that look most like the scripts this shell is for.

Running an external command costs zash about what it costs dash on
Linux, where `fork()` is cheap. On z/OS it is not, and that is where the
gap opens. The same benchmarks on z/OS (ASCII build), run
as `sh bench/run.sh $(pwd)/zash /bin/sh bash zsh oksh`. `run.sh` labels
`/bin/sh` **ksh88** on z/OS, because that is what it is: IBM's port of
ksh88, not ksh93 (its usage string is `sh [-abCefhikKLmnprtuvx]`, and it
rejects `${.sh.version}`). So `[[ ]]`, `let` and `typeset -i` are tested
against ksh88, and the `(( ))` command, which ksh93 added, is reported
as `n/a` there:

| benchmark | zash | ksh88 | bash | zsh | oksh |
| --- | --- | --- | --- | --- | --- |
| `$(builtin)` x 40000 | 0.04 | 19.48 | 282.56 | 226.66 | port bug |
| function calls | 0.08 | 0.66 | 1.15 | 0.61 | 0.52 |
| arithmetic loop | 0.20 | 1.56 | 2.12 | 0.99 | 1.35 |
| `let` and integer variables | 0.25 | 2.23 | 3.08 | 1.45 | 1.79 |
| `(( ))` as a command | 0.15 | n/a | 1.29 | 0.39 | 1.14 |
| `[[ ]]` in a loop | 0.08 | 0.95 | 1.16 | 0.28 | n/a |
| small pipelines and `$(a \| b)` | 0.77 | 1.68 | 34.94 | 28.05 | port bug |
| `while read` over a file | 0.30 | 0.90 | 0.83 | 3.35 | port bug |
| 2000 external commands | 0.60 | 0.54 | 14.35 | 11.64 | 10.20 |
| parameter expansion and `case` | 0.25 | 3.02 | 1.82 | 0.98 | 1.12 |
| `[ ]` tests in a loop | 0.13 | 1.40 | 1.96 | 1.07 | 0.96 |
| count a log by level and hour | 0.17 | 0.55 | 0.51 | 1.24 | port bug |
| render and check 100 configs | 0.20 | 0.24 | 2.90 | 2.38 | port bug |
| file tagging and auto-conversion | 0.42 | 1.07 | 8.48 | 7.25 | n/a |

The gap is process creation: every command substitution and pipeline
stage costs a full z/OS spawn there, from 14 s (bash, 2000 commands) to
283 s (bash, 40000 substitutions). zash does those substitutions and
`print`/`echo` pipeline stages in-shell, so its rows stay near ksh88's,
which is what z/OS shops already pay. Plain external commands cost zash what
they cost ksh88 (0.60 against 0.54), so nothing was traded away for the
rest.

The `port bug` entries are the third-party `oksh` port's, not zash's:
on there `echo hi | cat` prints two bytes of garbage, so those rows
measure nothing and the run reports a differing result. n/a means the
shell lacks the feature the benchmark uses.

## Roadmap

Linux is feature-complete for the first release (see [Status](#status)).
On z/OS, in order:

1. **Manual pages**: `zash(1)` and a page per builtin group, installed by
   `make install`, kept beside the code they document.
2. **The editor on a real terminal**: interactive tests on a 3270-style
   terminal, in both character modes.
3. **`_BPX_SHAREAS`**: the benchmark rows above re-run under
   `_BPX_SHAREAS=YES`, `NO` and `REUSE`.
4. **The remaining `VERIFY` notes**: `sys_zos.c`, `charset.h`, the EBCDIC
   `$'\cX'` codes and the data set paths, each checked on hardware and
   the note removed.
5. **z/OS conveniences**: `tag`, `alloc`/`free` and `tso` builtins, MVS
   data set redirection, job names, message IDs.

[DESIGN.md](DESIGN.md#roadmap) has the longer version, including why each
item is where it is.

## License

BSD 2-Clause. See [LICENSE](LICENSE).
