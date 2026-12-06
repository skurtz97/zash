<p align="center">
  <img src="docs/zash-logo.svg" alt="zash" width="220">
</p>

# zash

<p align="center">Sean Kurtz</p>

[![CI](https://github.com/skurtz97/zash/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/skurtz97/zash/actions/workflows/ci.yml)

A small, fast POSIX shell for z/OS UNIX System Services, in the Almquist
(ash) tradition. zash aims to be for z/OS what FreeBSD's `sh` is for
FreeBSD: a lean, standards-following `/bin/sh` that is quick at running
scripts and still pleasant to type at.

It is written from scratch in C23. No code is taken from another shell.

## Contents

- [Why](#why)
- [Goals](#goals)
- [Non-goals](#non-goals)
- [Toolchain](#toolchain)
- [Building](#building)
- [Checking a script's portability](#checking-a-scripts-portability)
- [Testing](#testing)
  - [Security testing on z/OS](#security-testing-on-zos)
- [Status](#status)
- [Recommendations](#recommendations)
- [Roadmap](#roadmap)
- [License](#license)

## Why

The z/OS `/bin/sh` is dated, and the usual alternatives are bash and zsh.
Those are comfortable interactively but slow as scripting shells, large,
and encourage scripts that run nowhere else. On z/OS that cost is real:
CPU time is billed, and every `fork()` copies an address space.

zash is for shops that care about that:

- Low-MSU shops and anyone watching script CPU time. The shell does its
  work in-process wherever the language allows. When a process is needed it
  uses `spawn()`, so `_BPX_SHAREAS` can keep the child in the same address
  space.
- Shops that want a modern `/bin/sh`, not a different language. Scripts
  written for zash are POSIX `sh` scripts. They run under the existing
  `/bin/sh`, dash, FreeBSD sh and bash.
- People who type at it. File and command completion, history and line
  editing are in scope, provided they cost a script nothing.

It aims to be the dash of z/OS, but more usable interactively, and the
successor to the shell it replaces: IBM's `/bin/sh` is of the KornShell
line, and the ksh88 constructs z/OS scripts use (`print`, `whence`,
`typeset`, `function f { }`, `[[ ]]`, `let`, `select`, aliases, `trap
... ERR`, `read -u`) are all here, so a script written for the IBM shell
runs under zash unchanged.  (`(( ))` and `read -t` are here too, but the
IBM shell has neither: `zshellcheck` below says what it lacks.) Where the two do differ, it is because the IBM
shell departs from POSIX, or because the feature is one zash declines;
[Deliberate differences](DESIGN.md#deliberate-differences-from-other-shells)
says which, and `bench/README.md` records every difference the two shells
show on the POSIX test corpus.

## Goals

1. A drop-in replacement for the z/OS `/bin/sh` for POSIX scripts and
   for the ksh88 constructs those scripts use, including the z/OS
   behaviours scripts rely on (`_BPX_SHAREAS`, `_BPX_SPAWN_SCRIPT`,
   `STEPLIB`, file tagging).
2. Script performance at least equal to `/bin/sh`, measured on z/OS,
   by using `spawn()` instead of `fork()` and by not creating a process at
   all for builtins, even in pipelines and command substitutions.
3. Interactive comfort that is free for scripts: job control, tab
   completion for files and commands, history, emacs- and vi-style
   editing. The keys are bash's, and `bind '^[[H'=beginning-of-line`
   moves one in the BSD shells' notation. The editor is built in, with
   no terminfo or curses dependency, and a non-interactive shell never
   initialises it.
4. The Korn shell features z/OS scripts actually use: `print`,
   `whence`, `typeset`, `function name { }`, `let`, aliases.
   They are accepted only where they cost other scripts nothing.
5. ASCII and zopen compliance is the primary build, but an EBCDIC version can be chosen at compile time. The source makes no assumption about the character set and so both should work, although ASCII is our main target.
6. Small and readable. One directory, a plain POSIX Makefile, every
   function documented.
7. Heavily tested. See [Testing](#testing).

## Non-goals

- bash or ksh93 extensions: arrays, process substitution,
  `${var//a/b}`, brace expansion, coprocesses.
- Being buildable with the z/OS XL C/C++ compiler (`xlc`).
- Portability to every UNIX. Linux is supported: most development and all
  sanitizer testing happens there. Other POSIX systems will probably work,
  but are not a target.

## Toolchain

| Platform | Compiler | Standard |
| --- | --- | --- |
| Linux | Clang | `-std=c23` |
| z/OS | IBM Open XL C/C++ (`ibm-clang`) | `-std=c23` |

The code is plain C23. It draws the line at the language itself: no
`<stdbit.h>`, `<stdckdint.h>` or other library additions newer than the
platforms' C libraries, so a system whose libc is older still builds it. See
[DESIGN.md](DESIGN.md#language-level) for the language level and the
coding style.

The z/OS build is 64-bit (`-m64`) XPLINK. It used to be 31-bit, because a
64-bit `fork()` cost 4.2 ms against 0.10 and a start 29.5 ms against 1.1;
both were the 64-bit C run-time being loaded out of the linklist on every
start, and with that run-time in the LPA the two widths cost the same. See
[bench/README.md](bench/README.md#is-it-the-address-mode-or-the-c-runtime)
for the measurements and [Recommendations](#recommendations) for the LPA
change on a z/OS system.

Where the z/OS code generator leaves measurable performance on the table,
a hot routine may be rewritten in HLASM. Any such routine keeps its C
version. That stays the reference, and it is what Linux builds use.

## Building

```sh
make                 # Linux, clang, -std=c23
make zash            # Linux: the same build, named exactly
make check           # run the test suite
make asan            # build zash-asan (ASan + UBSan) and run the tests
make valgrind        # run the tests under Valgrind
make bench           # CPU time against dash, bash, ksh, zsh, oksh (or /bin/sh)
make compdb          # write compile_commands.json for clangd
make format tidy     # clang-format, clang-tidy
make install         # copy ./zash and man pages into $(DESTDIR)$(PREFIX)
make man             # check man/zash.1 and man/zashbuiltins.1 with groff -mdoc
make doc             # the source reference: build/docs/html, build/docs/zash-reference.pdf
make docs            # that, plus HTML and PDF of this file and DESIGN.md
make spec            # docs/zash-spec.pdf, typeset with typst
make other-docs      # spec and doc: the documentation tools z/OS lacks

make zos-ascii       # z/OS default (make, make zash): 64-bit ASCII ./zash
make zos-check       # z/OS: functional tests only, no sanitizers
make zos-heapcheck   # z/OS: the same tests with LE heap check zones on
make zos-lint        # z/OS code paths compiled on Linux, against shims
make mvs-asan        # the suite with SYS_MVS forced on, under ASan
make zos-debug       # z/OS: unoptimised ./zash-dbg for dbx
make zos-dbx         # z/OS: run ./zash-dbg under dbx
make zos-amblist     # z/OS: CSECT map of the program object
make listing         # z/OS: formatted Open XL listing for sys_zos.c
```

Set `CC`, `CLANG_FORMAT` and `CLANG_TIDY` to pick tool versions. The
Makefile is one flat, plain `.POSIX` makefile with no GNU extensions, so
any `make` can read it. On z/OS the default build, `make` or `make zash`, is
the 64-bit ASCII `./zash` (EBCDIC builds are deprecated and removed). Variant builds
(sanitizers, the z/OS modes) are single compile-and-link commands over the
source list; the only places that re-enter `make` are the switchovers on z/OS
(`all`, `check`) and the LaTeX pass inside `doc`.

`make doc` needs Doxygen, and for the PDF a working `pdflatex` with the
packages Doxygen's LaTeX output uses (the Fedora list is a comment above
the `doc` target in the Makefile); without `pdflatex` it builds
`build/docs/html` and says so. `make docs` also needs `pandoc` and a
Chrome/Chromium to turn the two Markdown documents into HTML and PDF, and
`make spec` needs `typst` (the CLI, or the Python package from
`pip install typst`).

On z/OS the tree carries a zopen `buildenv`, so `zopen build -gp`
builds both test passes, installs into `$ZOPEN_INSTALL_DIR`, and writes a
pax under `install/`.  `zopen build -s` stops in the prepared shell.

## Checking a script's portability

`zshellcheck` reports what in a script POSIX sh or the z/OS `/bin/sh`
would not run, so that a script written under zash can be kept to what
the old shell runs as well:

```sh
$ make zshellcheck
$ ./zshellcheck -t ibm deploy.sh
deploy.sh:12: (( )) arithmetic command (not in z/OS sh)
deploy.sh:30: set -o pipefail (not in z/OS sh)
```

It is a separate program built from zash's own parser; zash carries none
of it. `-t posix` reports what POSIX.1-2024 sh lacks, `-t ibm` what the
z/OS `/bin/sh` lacks, and the default both. What the IBM shell lacks was
measured on z/OS, not taken from the ksh88 documentation
([DESIGN.md](DESIGN.md#zshellcheck) has the list). Exit status 0 means
nothing was found, 1 that something was, 2 an error. See
`man/zshellcheck.1`.

## Testing

The project is tested at several levels:

- Behavioral tests for every feature, as shell scripts with expected
  output. Portable tests are also run under dash and the results compared,
  so a disagreement with an existing ash-family shell is always visible.
- AddressSanitizer and UndefinedBehaviorSanitizer builds run the whole
  suite on Linux.
- Valgrind runs the whole suite on Linux, including leak checking.
- Process accounting tests assert the exact process count of a
  construct (for example, `$(echo x)` creates none), so a performance
  regression fails the suite.
- Security tests check what the shell must never do: create a file more
  permissive than the umask allows, look for a command in the current
  directory, run what an expansion, a file name or an inherited variable
  produced, or pass a control character from data to the terminal
  (`tests/zash/security.sh`, `tests/zos/security.sh`). A here-document
  too big for a pipe is `0600` under any umask and already unlinked when
  the command reads it (`tests/zash/heredoc-private.sh`). On z/OS the
  tests also run the shell as a user RACF refuses things to (below).
- Interactive tests drive the shell through a pseudo-terminal using the
  bundled C23 PTY driver (`tests/tools/ptydrive.c`): editor keys in both
  modes, completion, history, prompts and job control.
- On z/OS `make zos-check` runs the same behavioural and
  process-accounting tests, plus a z/OS-only group (`tests/zos/`), via the
  parallel C23 test runner (`tests/tools/runtest.c`). There is no ASan,
  UBSan or Valgrind there, but Language Environment can put a check zone
  after every heap element and validate the heap on every request, so an
  overlay becomes a U4042 abend: `make zos-heapcheck` runs the whole suite
  that way, and `tests/zos/fuzz.sh` runs its own cases under it.
  `zos-check` also puts a bundled `sleep` first in `PATH`, because
  `/bin/sleep` rejects a fractional interval and four tests of job ordering
  need one. Under the heap checker two signal tests fail, as they do not
  in `zos-check` (see [DESIGN.md](DESIGN.md#testing)).
- A debugger is `lldb` on Linux (`make debug`, `make attach`) and
  `dbx` on z/OS (`make zos-debug`, `make zos-dbx`). `make zos-amblist`
  maps the CSECTs of the program object when a module-level question
  comes up. Break by function (`st in main`) or by address. On a build
  from ibm-clang, `st at "file":line` does not resolve the source. `next`
  and `where` report file and line correctly. The tests use nothing
  beyond POSIX utilities (`awk`, `sed`, `tr`, `wc`, `sort`, `cat`,
  `grep`, `sleep`).

See [tests/README.md](tests/README.md) for the layout.

### Security testing on z/OS

A user with SPECIAL, OPERATIONS or a UNIXPRIV superuser grant is never
refused anything, and RACF gives every user ALTER to the data sets under
their own high-level qualifier. Testing as the developer would show
none of the paths where z/OS says no. `tests/tools/zos-racf-setup.sh`
defines a second identity for that: `ZASHTST`, an unprivileged user in
its own group that cannot log on, and a SURROGAT profile that lets the
person running the tests `su -s ZASHTST` without a password. The tests
that need it skip when it is not defined.

- `zos/racf-datasets` makes a data set under a discrete profile for the
  run, then has ZASHTST use it with no access, with READ and with
  UPDATE. A refused read or write fails the command, leaves the data set
  as it was and leaves no staging file behind. With UPDATE the same
  commands write, which shows the refusals were RACF's.
- `zos/racf-unix` checks that `test -r`, `-w` and `-x` agree with what
  open and exec allow, that a refused redirection changes nothing, and
  that `.` of an unreadable file, an execute-only script and closed
  directories fail cleanly.
- `zos/racf-setid` runs a set-user-ID copy of zash as ZASHTST. Nothing
  the invoking user controls may run with the owner's ID: not the `ENV`
  file, not `$HOME/.profile`, not a `PS4` or an `FPATH` from the
  environment. The same copy without the bit runs all four, which shows
  each probe works.

Each refused data set access is logged by RACF (ICH408I, SMF type 80),
so a run leaves a few of those. Everything else is removed: the data
sets, their profiles and the scratch directories in `/tmp`.

These tests, and a review of the work after them, found real bugs. All
are fixed and each has a test that failed before the fix:

| what went wrong | fixed in |
| --- | --- |
| Output to an MVS data set that RACF refused when the command ended still returned 0 from a builtin, function, `{ }` or loop, so `echo "$x" >"//'HLQ.BACKUP'" && echo saved` printed `saved` | #106 |
| A set-user-ID shell ran a command substitution from an inherited `PS4` with the owner's ID | #106 |
| A set-ID shell kept its privileges. It now gives them up unless `-p` is given, as bash and dash do, and on Linux that includes capabilities from `setcap` | #107, #114 |
| A set-ID shell started with `-p` loaded functions through an inherited `FPATH` | #114 |
| Control characters in a value or a name reached the terminal raw from `set`, `alias`, `trap`, `type` and error messages | #108, #114 |
| `cmd 2>/dev/null </missing` printed its error anyway, and a missing command's "not found" ignored the stderr it was redirected to | #105, #109, #112 |
| An expansion error part way through a command's redirections leaked descriptors in an interactive shell | #112 |
| A diagnostic made of control characters could outgrow a small pipe and block the shell writing it | #113 |

Memory and undefined-behaviour bugs are rarely platform specific: a
use-after-free Valgrind finds on Linux is the same bug on z/OS, where
there is no Valgrind. The shell stays portable, with the z/OS-specific
code in one small file. That is what makes the Linux tooling useful.

## Status

On Linux the shell is feature-complete for its first release: the
scripting core, the FreeBSD and Korn extensions, job control, and the
interactive layer (built-in editor with emacs and vi modes, completion,
history and `fc`). It builds warning-free with Clang as
C23 and passes its suite plain, under ASan/UBSan, and under Valgrind.

On z/OS it builds 64-bit ASCII with Open XL, passes its suite (including
the `zos/` group) and debugs with `dbx`. The LE heap-checker run is the
one exception: two signal tests fail there and pass in `zos-check`.
`make zos-debug`, `zos-dbx`, `zos-heapcheck` and `zos-amblist` are the
entry points. See [DESIGN.md](DESIGN.md#roadmap).

CPU seconds (user+sys, children included) on Linux x86-64, `make bench`,
on 2026-12-05. The rows that run inside the shell were measured again
after the performance work (#116 to #119): the best of fifteen runs for
zash and five for the other shells, all in one session with the host's
`BASH_ENV` unset. The rows that create processes (`$(builtin)`,
pipelines, external commands, subshells, background jobs and the config
render) did not change with that work and keep the morning's
measurement: the best of fifteen runs for zash and bash, ten for dash
and ksh93 and five for oksh. Timings vary by a few hundredths between
runs, and the rows that create processes by more:

| benchmark | zash | dash | bash | ksh93 | oksh |
| --- | --- | --- | --- | --- | --- |
| `$(builtin)` x 40000 | 0.01 | 5.98 | 12.12 | 0.09 | 60.10 |
| function calls | 0.03 | 0.07 | 0.24 | 0.11 | 0.12 |
| arithmetic loop | 0.05 | 0.18 | 0.50 | 0.26 | 0.31 |
| `let` and integer variables | 0.07 | n/a | 0.76 | 0.34 | 0.43 |
| `(( ))` as a command | 0.03 | n/a | 0.32 | 0.08 | 0.30 |
| `[[ ]]` in a loop | 0.03 | n/a | 0.27 | 0.13 | n/a |
| `[ ]` tests in a loop | 0.06 | 0.15 | 0.42 | 0.17 | 0.22 |
| `case` dispatch | 0.02 | 0.06 | 0.18 | 0.09 | 0.13 |
| small pipelines and `$(a \| b)` | 0.83 | 1.54 | 1.95 | 1.34 | 5.22 |
| 2000 external commands | 0.54 | 0.51 | 0.78 | 0.54 | 0.82 |
| subshells | 0.00 | 0.35 | 0.57 | 0.01 | 0.48 |
| background jobs | 0.02 | 0.02 | 0.04 | 0.04 | 0.03 |
| redirections | 0.01 | 0.04 | 0.05 | 0.04 | 5.52 |
| here-documents | 0.04 | 0.03 | 0.08 | 0.09 | 0.05 |
| `while read` over a file | 0.05 | 0.06 | 0.19 | 0.10 | 0.09 |
| recursion | 0.01 | 0.04 | 0.16 | 0.03 | 0.05 |
| `printf` | 0.05 | 0.09 | 0.19 | 0.14 | 18.76 |
| `getopts` | 0.01 | 0.02 | 0.09 | 0.03 | 0.04 |
| parameter trimming | 0.03 | 0.09 | 0.30 | 0.20 | 0.14 |
| `${v/a/b}` substitutions | n/a | n/a | 0.16 | 0.08 | n/a |
| IFS field splitting | 0.02 | 0.04 | 0.10 | 0.05 | 0.05 |
| pattern matching and `case` | 0.04 | 0.18 | 0.51 | 0.37 | 0.34 |
| count a log by level and hour | 0.04 | 0.04 | 0.12 | 0.06 | 0.07 |
| render and check 100 configs | 0.26 | 0.33 | 0.36 | 0.24 | 0.93 |

The `bench/` scripts double as tests: `bench/run.sh` compares each
shell's output with the reference shell's, so a wrong answer fails
instead of merely being timed. `bench/report.sh` (count a log by level
and hour) and `bench/deploy.sh` (render and check 100 configs) are the
two that look most like the scripts this shell is for.

Running an external command costs zash about what it costs dash on
Linux, where `fork()` is cheap. On z/OS it is not, and that is where the
gap opens. The same benchmarks on z/OS (ASCII build), run
as `sh bench/run.sh $(pwd)/zash /bin/sh bash zsh oksh`. The `z/OS sh`
column is IBM's `/bin/sh`. It is not ksh93 (its usage string is
`sh [-abCefhikKLmnprtuvx]`, and it rejects `${.sh.version}`), so `[[ ]]`,
`let` and `typeset -i` are measured against it, and the `(( ))` command,
which ksh93 added, is `n/a` there: IBM's `sh` reads `((1))` as two nested
subshells and reports `1: FSUM7351 not found`. `run.sh` gives that
column the label `z/OS sh` when it is handed `/bin/sh` on z/OS. The
better of two runs for every shell, all measured together on 2026-12-05
after the performance work (#116 to #119), z/OS 3.1:

| benchmark | zash | z/OS sh | bash | zsh | oksh |
| --- | --- | --- | --- | --- | --- |
| `$(builtin)` x 40000 | 0.03 | 12.17 | 108.55 | 51.31 | port bug |
| function calls | 0.06 | 0.68 | 1.14 | 0.61 | 0.52 |
| arithmetic loop | 0.12 | 1.55 | 2.08 | 0.99 | 1.35 |
| `let` and integer variables | 0.17 | 2.21 | 3.06 | 1.47 | 1.80 |
| `(( ))` as a command | 0.09 | n/a | 1.28 | 0.37 | 1.16 |
| `[[ ]]` in a loop | 0.08 | 0.94 | 1.14 | 0.28 | n/a |
| `[ ]` tests in a loop | 0.12 | 1.41 | 1.95 | 1.09 | 0.97 |
| `case` dispatch | 0.06 | 0.64 | 0.78 | 0.34 | 0.59 |
| small pipelines and `$(a \| b)` | 0.63 | 1.40 | 13.13 | 6.66 | port bug |
| 2000 external commands | 0.49 | 0.53 | 5.42 | 2.90 | 1.39 |
| subshells | 0.00 | 0.79 | 7.91 | 3.72 | 1.41 |
| background jobs | 0.09 | 0.12 | 0.52 | 0.22 | 0.10 |
| redirections | 0.25 | 0.34 | 0.44 | 0.32 | 9.01 |
| here-documents | 0.30 | 1.06 | 0.49 | 0.97 | 1.03 |
| `while read` over a file | 0.32 | 0.93 | 0.81 | 3.35 | port bug |
| recursion | 0.02 | 0.24 | 0.63 | 0.23 | 0.20 |
| `printf` | 1.08 | 1.92 | 1.90 | 1.40 | 30.42 |
| `getopts` | 0.03 | 0.28 | 0.39 | 0.21 | 0.16 |
| parameter trimming | 0.08 | 0.98 | 1.05 | 0.59 | 0.54 |
| `${v/a/b}` substitutions | n/a | n/a | 0.66 | 0.26 | n/a |
| IFS field splitting | 0.04 | 0.32 | 0.43 | differs | 0.24 |
| pattern matching and `case` | 0.12 | 3.05 | 1.80 | 1.00 | 1.12 |
| count a log by level and hour | 0.19 | 0.55 | 0.48 | 1.24 | port bug |
| render and check 100 configs | 0.16 | 0.21 | 1.12 | 0.61 | port bug |
| file tagging and auto-conversion | 0.37 | 1.00 | 3.60 | 2.35 | n/a |

The gap is process creation: every command substitution and pipeline
stage costs a full z/OS spawn there, from 12 s (`sh`, 40000
substitutions) to 51 s (zsh) and 109 s (bash). zash does those
substitutions and `print`/`echo` pipeline stages in-shell, so it beats
the `z/OS sh` column on every row they both run. Plain external
commands cost zash 0.49 against `sh` 0.53, so nothing was traded away
for the rest, and `zz-fgcd`, 200 foreground subshells, the one row it
used to lose, is now 0.00 against `sh` 0.05.

The performance work of #116 to #119 took the in-shell rows further
down. On z/OS, pattern matching went from 0.36 to 0.12 s, parameter
trimming from 0.14 to 0.08 and `(( ))` from 0.15 to 0.09; on Linux,
pattern matching went from 0.13 to 0.04. A trim such as `${p##*/}` now
finds the literal once instead of matching the pattern at every place
the value could be cut, and an arithmetic expression is compiled the
second time it comes instead of being read again every time.

A `fork()` costs more on z/OS than a `spawn()`, because the fork copies
the address space where the spawn can share it. That used to be visible
in the subshell row: 3000 `( : )` shells, each forking, took 14.2 s. A
subshell whose body is one output-only builtin now runs in the shell,
like a pipeline stage already did, so the same 3000 cost 0.00 s here
against the 0.78 of `sh`.

The fork itself used to cost 4.2 ms, against 0.10 for a 31-bit shell,
and a program start 29.5 ms against 1.1. Both were the 64-bit C run-time
being loaded out of the linklist in every address space. With the
run-time in the dynamic LPA a 64-bit `fork()` is 0.10 ms and a start
1.3 ms, so zash is built 64-bit and the rows above are measured that
way. [bench/README.md](bench/README.md) has the before-and-after table,
and [Recommendations](#recommendations) says what to change on the
system.

The `port bug` entries are the third-party `oksh` port's, not zash's:
on z/OS its command substitutions come back garbled (`$(...)` of a
counter prints unreadable bytes, and the log report counts no errors at
all), so those rows measure nothing and the run reports a differing
result. Re-checked on 2026-12-05: under that build `x=$(echo hello)`
still gives unreadable bytes, so the fault is still the port's. n/a means the shell lacks the feature the benchmark uses, or
here that the build on z/OS has neither: ksh93's syntax and `(( ))` are
in neither IBM's sh nor `oksh`. `differs` means the shell computed something else: zsh,
which does not split fields on an unquoted expansion even in sh mode,
answers the IFS benchmark with one word instead of eight. Every row is
the better of two runs, since the same binary can read 50% slower an
hour later on a loaded LPAR.

## Recommendations

### z/OS: put the C run-time in the LPA

A z/OS system that runs 64-bit programs often should load the 64-bit C
run-time once, into the dynamic LPA, from the linklist library it already
lives in. Without it every program load pays to load and relocate the
same DLL for itself; it is also the one change that made a 64-bit `fork()`
as cheap as a 31-bit one on the machine these numbers come from. One
command:

```text
SETPROG LPA,ADD,MODNAME=CELQLIB,DSNAME=CEE.SCEERUN2
```

and the same for `CELQDCPP`, `CELQDEST`, `CELQDMNP`, `CELQDSNF`,
`CELQIOTD`, `CELQMCHK`, `CELQV004` and `IBMHV011`, about 14 MB in all.
The permanent form is an `LPA ADD` in the PROGxx member that `PROG=` in
`IEASYSxx` names:

```text
LPA ADD DSNAME(CEE.SCEERUN2) MODNAME(CELQDCPP,CELQDEST,CELQDMNP,CELQDSNF,
                                       CELQIOTD,CELQLIB,CELQMCHK,
                                       CELQV004,IBMHV011)
```

The installer may want `CSAMIN=(4M,0)` on that statement: a dynamic LPA
add takes extended common storage, and this system's LPA runs with no
floor at all (`D PROG,LPA,CSAMIN` answers `0,0`). `docs/celq-lpa.rexx`
and `docs/celq-lpa.jcl` issue the command through SDSF if the operator
would rather not type it.

On the machine measured here PLPA is full, so the IPL-time LPA already
overflows into the common page data set (`ILR005E`). That is a system to
clean up rather than a reason to skip the add: the add put 12 MB into the
common area, which had 255 MB free.

### Avoid double pipe conversion between ASCII tools

By default `zash` tags pipes IBM-1047 (EBCDIC) so that EBCDIC readers see
EBCDIC. Between two ASCII programs (such as zopen utilities) that costs
two conversions per byte: write through the tag to 1047, then read
through it back to ASCII. `set +o pipetag` avoids both conversions when
no EBCDIC tool is in the pipeline. The setting can go in `.profile` or a
per-script `set +o pipetag` at the top.

```sh
# Make pipes between ASCII tools pay zero conversion:
set +o pipetag
```

## Roadmap

Linux is feature-complete for the first release (see [Status](#status)).
On z/OS, `tag`, `alloc`/`free`, `set -o jobnames`/`shareas`/`msgid`,
`ZOS_*` variables, MVS data set/PDS/PDSE/DD Tab completion, MVS/DD
redirection, manual pages (`man/zash.1`, `man/zashbuiltins.1`), all
`sys_zos.c` hardware checks, and the `_BPX_SHAREAS` benchmark sweep are
complete. Remaining items:

1. `test` and `[[ ]]` on MVS names, so that a script can ask about a data
   set the way it asks about a file before it `alloc`s or redirects to
   it: `[ -e "//'SKURTZ.JCL(TEST)'" ]`, `[ -d "//'SKURTZ.JCL'" ]`,
   `[ -e //DD:SYSIN ]`. Today every such test is false, in zash and in
   the IBM shell alike, because the name is looked up as a UNIX path.

A `tso` builtin was on this list and is declined: `tsocmd` runs a TSO/E
command in under 0.02 s with no measurable CPU and keeps its return code,
and `alloc`/`free` already cover what scripts need TSO for most.

[DESIGN.md](DESIGN.md#roadmap) has the longer version, including why each
item is where it is.

## License

SPDX: `MIT OR Apache-2.0`, at your option. See
[LICENSE](LICENSE).
