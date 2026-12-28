<p align="center">
  <img src="docs/zash-logo.svg" alt="zash" width="220">
</p>

# zash

<p align="center">Sean Kurtz</p>

[![CI](https://github.com/skurtz97/zash/actions/workflows/ci.yml/badge.svg?branch=main)](https://github.com/skurtz97/zash/actions/workflows/ci.yml)
[![z/OS](https://github.com/skurtz97/zash/actions/workflows/zos.yml/badge.svg)](https://github.com/skurtz97/zash/actions/workflows/zos.yml)
[![GitHub Advanced Security](https://github.com/skurtz97/zash/actions/workflows/agents/github-advanced-security/badge.svg)](https://github.com/skurtz97/zash/actions/workflows/agents/github-advanced-security)
[![AI security scan](https://github.com/skurtz97/zash/actions/workflows/github-code-scanning/ai-scan/badge.svg)](https://github.com/skurtz97/zash/actions/workflows/github-code-scanning/ai-scan)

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
- [Installing](#installing)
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
IBM shell has neither: `zashcheck` below says what it lacks.) Where the two do differ, it is because the IBM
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
   completion for files and commands, history, and emacs-style line
   editing. The keys are bash's, and `bind '^[[H'=beginning-of-line`
   moves one in the BSD shells' notation. The editor is built in, with
   no terminfo or curses dependency, and a non-interactive shell never
   initialises it.
4. The Korn shell features z/OS scripts actually use: `print`,
   `whence`, `typeset`, `function name { }`, `let`, aliases.
   They are accepted only where they cost other scripts nothing.
5. 64-bit ASCII (zopen-compliant) is the only supported z/OS build; the
   EBCDIC build was removed.
6. Small and readable. One directory, one build program, every
   function documented.
7. Heavily tested. See [Testing](#testing).

## Non-goals

- bash or ksh93 extensions: arrays, brace expansion, coprocesses.
  (Here-strings, `<<<`, and the most used
  parameter expansions, `${v:off:len}`, `${v/pat/rep}` and `${!v}`, are
  implemented, and `zashcheck` reports them as not portable to
  `/bin/sh`.)
- Being buildable with the z/OS XL C/C++ compiler (`xlc`).
- Portability to every UNIX. Linux is supported: most development and all
  sanitizer testing happens there. Other POSIX systems will probably work,
  but are not a target.

## Toolchain

| Platform | Compiler | Standard |
| --- | --- | --- |
| Linux | Clang 19 or later (CI uses clang 21, the clang Open XL 2.2 is built on) | `-std=c23` |
| z/OS | IBM Open XL C/C++ (`ibm-clang`) | `-std=c23` |

The code is plain C23. It uses `<stdckdint.h>` where available and
compiler builtins for checked arithmetic elsewhere. It does not require
`<stdbit.h>`. See [DESIGN.md](DESIGN.md#language-level) for the language
level and the coding style.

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

## Installing

| You want | Use |
| --- | --- |
| The most recent build, on an RPM-based Linux | The [Copr repository](https://copr.fedorainfracloud.org/coprs/skurtz97/zash/) |
| A verified, signed version | A [GitHub release](https://github.com/skurtz97/zash/releases) |
| zash for z/OS | A [GitHub release](https://github.com/skurtz97/zash/releases); Copr has no z/OS builds |

**Most recent builds (Copr).** `dnf` then keeps zash up to date. The Copr
page lists the releases and architectures it is built for.

```sh
sudo dnf copr enable skurtz97/zash      # Fedora, RHEL, AlmaLinux, Rocky, CentOS
sudo dnf install zash
```

On openSUSE, with `opensuse-tumbleweed` in place of `opensuse-leap-16.0` if
that is what you run:

```sh
sudo zypper addrepo https://copr.fedorainfracloud.org/coprs/skurtz97/zash/repo/opensuse-leap-16.0/skurtz97-zash-opensuse-leap-16.0.repo
sudo zypper install zash
```

Mageia 10 and Amazon Linux 2027 have a `.repo` file on the Copr page to put in
`/etc/yum.repos.d`. A distribution needs Clang 19 or later to build zash, which
leaves out Amazon Linux 2023, Azure Linux 3, Mageia 9 and openEuler.

Copr signs its packages with its own key, which `dnf` asks you to accept.
Its s390x packages are for Linux on IBM Z, not for z/OS.

**Verified versions (GitHub releases).** A release has been through the full
[test suite](#testing) and the formal proofs. It has an RPM for Fedora, a
`.deb` for Debian, the source, and `SHA256SUMS`. From the directory you
downloaded the files to:

```sh
sha256sum -c --ignore-missing SHA256SUMS

sudo rpm --import RPM-GPG-KEY-zash      # Fedora: once, for the release key
sudo dnf install ./zash-[0-9]*.x86_64.rpm

sudo apt install ./zash_[0-9]*_amd64.deb      # Debian
```

**z/OS.** Download the release's `zash-<version>.zos.pax.Z` and unpack it on
z/OS, where `-p p` keeps the file tags:

```sh
pax -r -z -p p -f zash-<version>.zos.pax.Z
```

## Building

`./build.sh` builds everything: `zash`, `zashcheck` and `zashfmt`. The rest
is for tests and development:

```sh
./build.sh                       # Linux, clang, -std=c23
./build.sh zash                  # Linux: the same build, named exactly
./build.sh check                 # run the test suite
./build.sh fuzz                  # 21 libFuzzer targets, 60 seconds each by default
./build.sh prove                 # 73 ESBMC proofs
./build.sh conform               # the whole FreeBSD sh test suite
./build.sh asan                  # build zash-asan (ASan + UBSan) and run the tests
./build.sh valgrind              # run the tests under Valgrind
./build.sh bench                 # CPU time against dash, bash, ksh, zsh, oksh (or /bin/sh)
./build.sh compdb                # write compile_commands.json for clangd
./build.sh format tidy           # clang-format, clang-tidy
./build.sh install               # copy programs, man pages, and startup files into $(DESTDIR)$(PREFIX)
./build.sh man                   # check all four man pages with groff -mdoc
./build.sh doc                   # the source reference: build/docs/html, build/docs/zash-reference.pdf
./build.sh docs                  # that, plus HTML and PDF of this file and DESIGN.md
./build.sh zos-lint              # z/OS code paths compiled on Linux, against shims
./build.sh mvs-paths-linux-asan  # Linux: the suite with the z/OS code paths
                                  # compiled in, under ASan and UBSan

./build.sh                # z/OS: ./zash, ./zashcheck, ./zashfmt, 64-bit ASCII
./build.sh check          # z/OS: functional tests only, no sanitizers
./build.sh zos-heapcheck  # z/OS: the same tests under LE HEAPCHK, then HEAPZONES
./build.sh zos-storage    # z/OS: heap and stack use, from LE's storage report
./build.sh zos-dasm       # z/OS: ASMDASM disassembly of ./zash into build/dasm/
./build.sh zos-dasmcheck  # z/OS: check build/dasm/zash.s for SIMD regressions
```

The build is one POSIX shell script, `build.sh` (runs under `dash`, `zash`, and
IBM's `/bin/sh` ksh88 on z/OS; no Lua required). It uses
[Ninja](https://ninja-build.org) or `samu` when found on `PATH` or in standard
system directories (zopen has Ninja for z/OS), and otherwise generates a
`.POSIX:` `build/Makefile` for `make` (including IBM `/bin/make`). `./build.sh --help`
lists every target and option, and an option goes on the same line:
`./build.sh check CC=clang-21`. Those that change what is built (`CC`,
`TARGET`, `CFLAGS`, `LDFLAGS` and so on) are kept for later runs until
`./build.sh clean`, so `./build.sh install` installs what was built.
`build/options` lists them, and can be edited.

By default the programs need z/OS 3.1 on a z15 (arch13) or later (no
post-z15 instructions are emitted), or, on x86-64 Linux, a CPU with AVX2
(`x86-64-v3`). `TARGET` holds the flags for that: on Linux, `TARGET=` builds
for any x86-64 CPU.

The shell itself compiles as one file, `src/unity.c`, which includes the
other sources. Objects go to `build/obj/`, a directory for each kind of
build, and clang records which headers each one used, so an edit rebuilds
what it affects.

`./build.sh doc` needs Doxygen, and for the PDF a working `pdflatex` with
the packages Doxygen's LaTeX output uses (`build.sh` has the Fedora list);
without `pdflatex` it builds `build/docs/html` and says so.
`./build.sh docs` also needs `pandoc` and a Chrome/Chromium to turn the
two Markdown documents into HTML and PDF.
`./build.sh prove` needs ESBMC built with Bitwuzla, and `./build.sh fuzz` needs
Clang's libFuzzer and sanitizers.

On z/OS the tree is its own zopen port (`buildenv`, with
`ZOPEN_DEV_TYPE=LOCAL`), so `zopen build -gp` builds this checkout, runs
the test suite, installs into `$ZOPEN_INSTALL_DIR`, and writes a pax
under `install/`. `zopen build -s` stops in the prepared shell. The files
zopencommunity's pipeline uses (`cicd-*.groovy`, `CODEOWNERS`, and the
`build_and_test`, `bump` and `codeql-workflow` workflows) are in place.
The workflows run only once the repository belongs to zopencommunity;
`ci.yml` is the CI here. [CONTRIBUTING.md](CONTRIBUTING.md) has the
checks to run before a pull request.

## Checking a script's portability

`zashcheck` reports what in a script POSIX sh or the z/OS `/bin/sh`
would not run, so that a script written under zash can be kept to what
the old shell runs as well:

```sh
$ ./build.sh zashcheck
$ ./zashcheck -t ibm deploy.sh
deploy.sh:12: (( )) arithmetic command (not in z/OS sh)
deploy.sh:30: set -o pipefail (not in z/OS sh)
```

It is a separate program built from zash's own parser; zash carries none
of it. `-t posix` reports what POSIX.1-2024 sh lacks, `-t ibm` what the
z/OS `/bin/sh` lacks, and the default both. What the IBM shell lacks was
measured on z/OS, not taken from the ksh88 documentation
([DESIGN.md](DESIGN.md#zashcheck) has the list). Exit status 0 means
nothing was found, 1 that something was, 2 an error. See
`man/zashcheck.1`.

## Testing

The project is tested at several levels:

- Behavioral tests for every feature, as shell scripts with expected
  output. Portable tests are also run under dash and the results compared,
  so a disagreement with an existing ash-family shell is always visible.
- AddressSanitizer and UndefinedBehaviorSanitizer builds run the whole
  suite on Linux.
- Valgrind runs the whole suite on Linux, including leak checking.
- Selected tests from FreeBSD and NetBSD (`tests/conformance/{freebsd,netbsd}`)
  run in every `./build.sh check`, alongside native edge-case tests. The
  whole FreeBSD suite is run by hand (`./build.sh conform`). The 73 ESBMC
  proofs run on a release's pull request and tag, not on every push.
- The 21 libFuzzer targets run under ASan/UBSan. CI smoke-fuzzes each one;
  a parser changed for a release also gets a longer run.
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
  bundled C23 PTY driver (`tests/tools/ptydrive.c`): emacs-style editor
  keys, completion, history, prompts and job control.
- On z/OS `check` runs the same behavioural and
  process-accounting tests, plus a z/OS-only group (`tests/zos/`), via the
  parallel C23 test runner (`tests/tools/runtest.c`). There is no ASan,
  UBSan or Valgrind there, but Language Environment has two heap
  checkers, and either turns damage into a U4042 abend. IBM advises
  against using them together, so `./build.sh zos-heapcheck` runs the whole
  suite twice: once validating the heap on every request (`HEAPCHK`, heap
  pools off, new and freed storage filled), once with a check zone after
  every element (`HEAPZONES`). `scripts/bigdata` and `zos/tag-chars`, whose
  values are huge, run only in the second. `tests/zos/fuzz.sh` runs its own cases
  under the first.
  `check` also puts a bundled `sleep` first in `PATH`, because
  `/bin/sleep` rejects a fractional interval and four tests of job ordering
  need one.
- On z/OS, `zos-dasm` disassembles the shell as it ships. The tests use nothing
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
builtins, decoders, and platform code separated and compiled out of the
Linux build. That is what makes the Linux tooling useful.

## Status

On Linux the shell is feature-complete for its first release: the
scripting core, the FreeBSD and Korn extensions, job control, and the
interactive layer (built-in emacs-style editor, completion,
history and `fc`). It builds warning-free with Clang as
C23 and passes its suite plain, under ASan/UBSan, and under Valgrind.

On z/OS it builds 64-bit ASCII with Open XL, passes its suite (including
the `zos/` group) plain and under both LE heap checkers. `tag`, `alloc`/`free`, `set -o jobnames`/`shareas`/`msgid`,
the `ZOS_*` variables, and completion, redirection, globbing and file
tests on data set and DD names all work there:
`[ -e "//'SKURTZ.JCL(TEST)'" ]` and `[ -e //DD:SYSIN ]` answer as the PDS
directory and the DD list say, where the IBM shell answers false. See
[the z/OS layer](DESIGN.md#the-zos-layer).

Both tables below measure **CPU time, in seconds**: user plus system
time of the shell and of every child process it waited for, from
`getrusage(RUSAGE_CHILDREN)`. They do not measure wall-clock time.
Lower is better, and each cell is the lowest of three runs. Wall-clock
start-up time is measured separately, in milliseconds, by
`bench/startup.sh` (see [bench/README.md](bench/README.md#start-up)).

Linux x86-64, `./build.sh bench` on 2026-12-07: every shell measured in one
session, pinned to one CPU, with the host's `BASH_ENV` unset (see
[bench/README.md](bench/README.md#how-the-cpu-time-is-measured)). Two
complete runs agreed to within about 2% on every row that costs more
than a few milliseconds. On 2026-12-08 every row was measured again and
cross-checked against `perf stat` task-clock, which counts every
descendant whether it was waited for or not. Every row costing more than
0.1 s was within 2% of this table, and the smallest rows within a few
thousandths of a second. `perf` never read higher than the harness for
any shell, so no shell's children were missed.
Earlier tables were measured unpinned, and the rows that create
processes read as much as seven times higher for it: the scheduler
moving processes between this desktop's performance and efficiency
cores was charged to the shell.

| benchmark (CPU seconds) | zash | dash | bash | ksh93 | oksh |
| --- | --- | --- | --- | --- | --- |
| `$(builtin)` x 40000 \* | 0.010 | 2.512 | 5.027 | 0.092 | 8.270 |
| function calls | 0.022 | 0.067 | 0.236 | 0.112 | 0.116 |
| arithmetic loop | 0.047 | 0.179 | 0.505 | 0.256 | 0.307 |
| `let` and integer variables | 0.063 | n/a | 0.757 | 0.335 | 0.431 |
| `(( ))` as a command | 0.033 | n/a | 0.319 | 0.081 | 0.295 |
| `[[ ]]` in a loop | 0.027 | n/a | 0.266 | 0.127 | n/a |
| `[ ]` tests in a loop | 0.036 | 0.147 | 0.428 | 0.164 | 0.219 |
| `case` dispatch | 0.021 | 0.064 | 0.181 | 0.094 | 0.128 |
| small pipelines and `$(a \| b)` | 0.433 | 0.747 | 1.062 | 0.883 | 0.810 |
| 2000 external commands | 0.310 | 0.312 | 0.470 | 0.355 | 0.482 |
| subshells \* | 0.001 | 0.154 | 0.306 | 0.005 | 0.237 |
| background jobs | 0.016 | 0.013 | 0.026 | 0.030 | 0.021 |
| redirections | 0.016 | 0.027 | 0.047 | 0.040 | 3.429 |
| here-documents | 0.034 | 0.028 | 0.075 | 0.085 | 0.051 |
| `while read` over a file | 0.043 | 0.052 | 0.192 | 0.098 | 0.087 |
| recursion | 0.008 | 0.029 | 0.156 | 0.037 | 0.050 |
| `printf` | 0.043 | 0.094 | 0.197 | 0.137 | 11.686 |
| `getopts` | 0.011 | 0.026 | 0.084 | 0.032 | 0.041 |
| parameter trimming | 0.028 | 0.089 | 0.301 | 0.194 | 0.144 |
| `${v/a/b}` substitutions | n/a | n/a | 0.156 | 0.075 | n/a |
| IFS field splitting | 0.012 | 0.033 | 0.097 | 0.045 | 0.056 |
| pattern matching and `case` | 0.038 | 0.178 | 0.500 | 0.374 | 0.333 |
| count a log by level and hour | 0.034 | 0.038 | 0.120 | 0.055 | 0.068 |
| render and check 100 configs | 0.148 | 0.161 | 0.202 | 0.168 | 0.218 |

\* zash creates no process in these rows, and neither does ksh93, while
dash and bash create one per substitution or subshell: about 40,000
and 3,000 processes, counted from the kernel's PID counter on
2026-12-08. These ratios therefore compare running the construct inside
the shell against creating a process for it, which is why they reach
hundreds to thousands rather than the 3 to 12 times of the rows where
every shell does the same work (about 3 times dash and 10 times bash).
Against ksh93, the other shell that keeps these in-process, zash is
about 9 times faster on `$(builtin)`. The subshell row, at 0.001 against
0.005, is too close to the table's millisecond rounding to give a
ratio.

The `bench/` scripts double as tests: `bench/run.sh` compares each
shell's output with the reference shell's, so a wrong answer fails
instead of merely being timed. `bench/report.sh` (count a log by level
and hour) and `bench/deploy.sh` (render and check 100 configs) are the
two that look most like the scripts this shell is for.

Running an external command costs zash about what it costs dash on
Linux, where `fork()` is cheap. On z/OS it is not, and that is where the
gap opens. The same benchmarks on z/OS (ASCII build), run
as `./zash bench/run.sh $(pwd)/zash /bin/sh bash zsh oksh`. The `z/OS sh`
column is IBM's `/bin/sh`. It is not ksh93 (its usage string is
`sh [-abCefhikKLmnprtuvx]`, and it rejects `${.sh.version}`), so `[[ ]]`,
`let` and `typeset -i` are measured against it, and the `(( ))` command,
which ksh93 added, is `n/a` there: IBM's `sh` reads `((1))` as two nested
subshells and reports `1: FSUM7351 not found`. `run.sh` gives that
column the label `z/OS sh` when it is handed `/bin/sh` on z/OS. CPU
seconds, the lowest of three runs for every shell, all measured together
on 2026-12-07, z/OS 3.1.

z/OS keeps CPU time per address space, not per process: a process's
time is its address space's job-step TCB and SRB time (z/OS UNIX
Assembler Callable Services, `times`, BPX1TIM). A child spawned with
`_BPX_SHAREAS=YES` shares its parent's address space, and the two
figures then overlap. This table was measured with `_BPX_SHAREAS`
unset, so every child had its own address space. That is inferred from
the figures, since the run's environment was not recorded: measured
again on 2026-12-08, the `2000 external commands` row reads 0.495
against 0.537 unset, matching the table, and 0.464 against 0.414 with
`_BPX_SHAREAS=YES`.

That setting matters, because on the system behind these tables
`/etc/profile` exports `_BPX_SHAREAS=YES` and `_BPX_SPAWN_SCRIPT=YES`
to every login shell, and both shells pass it to the commands they
start. In a login session the 2000 external commands take 0.78 s of
wall time under zash and 0.73 under `sh`, against about 2.0 and 2.1 s
without it. Both shells run them about 2.6 times faster, and `sh`
then edges ahead of zash on this row. zash adds `_BPX_SHAREAS=YES` on
its own only under `set -o shareas`, which is off by default.

| benchmark (CPU seconds) | zash | z/OS sh | bash | zsh | oksh |
| --- | --- | --- | --- | --- | --- |
| `$(builtin)` x 40000 \* | 0.038 | 12.123 | 108.119 | 51.358 | port bug |
| function calls | 0.063 | 0.672 | 1.130 | 0.616 | 0.519 |
| arithmetic loop | 0.130 | 1.531 | 2.095 | 0.985 | 1.352 |
| `let` and integer variables | 0.173 | 2.240 | 3.010 | 1.461 | 1.803 |
| `(( ))` as a command | 0.092 | n/a | 1.287 | 0.380 | 1.165 |
| `[[ ]]` in a loop | 0.083 | 0.949 | 1.141 | 0.270 | n/a |
| `[ ]` tests in a loop | 0.108 | 1.407 | 1.963 | 1.093 | 0.970 |
| `case` dispatch | 0.062 | 0.649 | 0.787 | 0.346 | 0.587 |
| small pipelines and `$(a \| b)` | 0.626 | 1.392 | 13.109 | 6.683 | port bug |
| 2000 external commands | 0.488 | 0.531 | 5.363 | 2.880 | 1.402 |
| subshells \* | 0.003 | 0.763 | 7.901 | 3.734 | 1.413 |
| background jobs | 0.084 | 0.121 | 0.512 | 0.235 | 0.094 |
| redirections | 0.255 | 0.346 | 0.439 | 0.323 | 8.961 |
| here-documents | 0.304 | 1.230 | 0.491 | 0.976 | 1.016 |
| `while read` over a file | 0.318 | 0.939 | 0.816 | 3.326 | port bug |
| recursion | 0.028 | 0.238 | 0.622 | 0.231 | 0.198 |
| `printf` | 1.076 | 1.921 | 1.916 | 1.419 | 30.406 |
| `getopts` | 0.036 | 0.286 | 0.390 | 0.212 | 0.160 |
| parameter trimming | 0.085 | 0.997 | 1.050 | 0.586 | 0.542 |
| `${v/a/b}` substitutions | n/a | n/a | 0.652 | 0.273 | n/a |
| IFS field splitting | 0.037 | 0.337 | 0.427 | differs | 0.239 |
| pattern matching and `case` | 0.120 | 3.000 | 1.786 | 0.988 | 1.117 |
| count a log by level and hour | 0.183 | 0.549 | 0.469 | 1.213 | port bug |
| render and check 100 configs | 0.158 | 0.207 | 1.131 | 0.626 | port bug |
| file tagging and auto-conversion | 0.364 | 0.764 | 2.040 | 2.357 | n/a |

\* As on Linux, zash creates no process in these rows and the other
shells create one per substitution or subshell. The gap is process
creation: in the other shells every command substitution and pipeline
stage is a new z/OS process, and 40,000 substitutions cost from 12 s
(`sh`, 0.3 ms each) to 51 s (zsh) and 108 s (bash, 2.7 ms each). zash
runs them inside the shell for about 1 µs each, so the ratio in these
rows is the cost of a z/OS process divided by the cost of a few hundred
instructions. That is roughly 300 to 3,000 times, and it is not a
measure of how fast zash interprets: the rows where every shell does
the same work, from function calls to `getopts`, put zash at 8 to 13
times faster than `sh`, and 25 times on pattern matching. zash does those substitutions and
`print`/`echo` pipeline stages in-shell, so it beats
the `z/OS sh` column on every row they both run. Plain external
commands cost zash 0.49 against `sh` 0.53 in separate address spaces,
and 0.46 against 0.41 with `_BPX_SHAREAS=YES` (above), so on that one
row `sh` keeps a small edge in a login session. `zz-fgcd`, 200
foreground subshells, the other row zash used to lose, is now 0.009
against `sh` 0.053.

The performance work of #116 to #119 took the in-shell rows further
down (as the old two-decimal harness measured it). On z/OS, pattern matching went from 0.36 to 0.12 s, parameter
trimming from 0.14 to 0.08 and `(( ))` from 0.15 to 0.09; on Linux,
pattern matching went from 0.13 to 0.04. A trim such as `${p##*/}` now
finds the literal once instead of matching the pattern at every place
the value could be cut, and an arithmetic expression is compiled the
second time it comes instead of being read again every time.

A `fork()` costs more on z/OS than a `spawn()`, because the fork copies
the address space where the spawn can share it. That used to be visible
in the subshell row: 3000 `( : )` shells, each forking, took 14.2 s. A
subshell whose body is one output-only builtin now runs in the shell,
like a pipeline stage already did, so the same 3000 cost 0.003 s here
against the 0.763 of `sh`.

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
answers the IFS benchmark with one word instead of eight. Every figure
is the lowest of three runs, since what else runs on a shared LPAR only
ever adds CPU time.

## Recommendations

### z/OS: put the C run-time in the LPA

A z/OS system that runs 64-bit programs often should have the 64-bit C
run-time libraries (`CELQLIB` and the other `CELQ` modules of
`CEE.SCEERUN2`) in the LPA. Without that, every program load pays to load
and relocate the same DLLs for itself; it is also the one change that made
a 64-bit `fork()` as cheap as a 31-bit one on the machine these numbers
come from.

### Binary data through pipes

Text is converted only when the reader uses the other character set, so a
pipeline of ASCII programs (zopen utilities) converts nothing. Binary data
copied through a program of the other character set, such as
`gzip -c x | /bin/cat >y`, is converted as if it were text: use the `cat`
that matches (zopen's after `gzip`).

### Data sets that are not IBM-1047

A data set does not say what code set it is in. zash takes it to be
IBM-1047 unless told otherwise:

```sh
export ZASH_DSN_CODESET=IBM-037
```

That holds for `<` and `>` on data sets, and for `/bin/cp` and `/bin/mv`
of a text file to one. [docs/tagging.md](docs/tagging.md) has all the rules
for tags and character sets.

## Roadmap

Linux is feature-complete for the first release (see [Status](#status)). The
next wave of work focuses on z/OS batch execution, `BPX4*` and MVS callable
services that unlock capabilities not exposed by the LE C runtime or base
`/bin/sh`, and packaging:

### Batch & Packaging
- **`ZASHBTCH` native MVS batch runner** ([docs/notes/zashbtch-todo.md](docs/notes/zashbtch-todo.md)):
  a small 64-bit ASCII PDSE Program Object (`COZBATCH`-style) that bridges
  `//STDIN DD *`, `//STDOUT`, `//STDERR`, `//STDENV`, and `//STDPARM` and
  spawns `zash` locally (`__spawn2` + `SPAWN_MUSTBELOCAL`, no UID 0 required)
  so static JCL DDs stay live in the TIOT for `//DD:NAME` redirections with
  1:1 MVS step return codes.
- **zopen port & z/OS RPM**: publish `zopencommunity/zashport` and build the
  native z/OS RPM once z/OS `rpmbuild` prerequisites settle.

### z/OS Performance & `BPX4*` Callable-Service Upgrades
Full audit in [docs/bpx4-callable-services.md](docs/bpx4-callable-services.md):
- ~~**`__spawn2()` / `BPX4SPN` forkless fast paths**~~ (**done**): `sys_spawn()`
  uses `__spawn2()` for atomic `SPAWN_SETCWD`, `SPAWN_SETUMASK`, and
  `SPAWN_SETJOBNAME`, running `(cd dir && cmd)` and `(umask ... && cmd)`
  without `fork()` and setting job names without mutating child `envp`
  (`SPAWN_MUSTBELOCAL` is intentionally not forced on `set -o shareas` so
  setuid/APF/sticky/jobname commands still fall back cleanly).
- ~~**`BPX4RD2` (`__readdir2_64`) batched directory + `stat`**~~ (**done**):
  `sys_dir_open()` / `sys_dir_next()` uses `__opendir2(32K)` + `__readdir2()`
  on z/OS (13.1x faster on `/bin` scans on `cbt`: 2.22 ms -> 0.17 ms) and
  `d_type` on Linux to eliminate per-entry `stat()`/`lstat()`/`opendir()`
  syscalls in globbing and tab completion while keeping plain
  `opendir()`/`readdir()` (`0.05 ms`) for name-only globs.
- ~~**`BPX4FCT` `F_DUPFD3` & `F_CLOSFD`**~~ (**done**): `sys_close_range()`
  uses `F_CLOSFD` on z/OS (`close_range()` on Linux) for single-syscall
  FD-range cleanup in `spawn_dsn_writer()`; verified on z/OS 3.1 that
  `F_DUPFD3` (`dup3()`) is exact-target `dup2` + `O_CLOEXEC` (not
  `F_DUPFD_CLOEXEC`), so `sys_dupfd()` keeps `F_DUPFD` + `F_SETFD`.
- ~~**`BPX4SA2` (`__sigactionset`)**~~ (**done**): `sys_sigaction_set()`
  batches startup, job-control, async-ignore, subshell/exec reset, and
  multi-signal `trap` updates into a single syscall on z/OS (1.70x faster
  for 6-signal resets on `cbt`: 1.80 us -> 1.06 us).
- ~~**`BPX4WTE` (`wait4`/`waitid`) & `BPX4GRD` (`getrandom`)**~~ (**done**):
  `sys_random_bytes()` uses `getrandom()` (`BPX4GRD`, `1.01 us` vs `10.65 us`
  for `/dev/urandom` on `cbt`, 10.5x faster, zero FDs) for `$RANDOM` seeding
  and `sh_tmpfile()`; `time` uses `wait4()` directly on Linux and keeps
  `getrusage(RUSAGE_CHILDREN)` minus unrelated `jobs_reap()` reaps on z/OS
  (after verifying on `cbt` that z/OS 3.1 `BPX4WTE` truncates to 10 ms ticks
  and omits grandchildren).
- ~~**`BPX4OAT` (`openat2` `RESOLVE_*`) & `BPX4CRA` (`chattrat`)**~~ (**done**):
  `sh_tmpfile()` pins `TMPDIR` with `O_PATH | O_DIRECTORY` and creates files
  via `openat2()` (`RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS`), `hist_open()`
  refuses symlinks atomically via `openat2()` (`O_NOFOLLOW`), and
  `sys_tag_set()`/`sys_fifo_tag()` use dirfd-pinned `fstatat()` +
  `__chattrat()` (`BPX4CRA`).

### z/OS System Integration & Shell Features
- **`ddlist` builtin (ISPF `DDLIST` / `ISRDDN`-style)**: inspect active
  TIOT/XTIOT DD allocations and concatenations in-process (DD names, dataset
  names, volumes, dispositions, `MEMBER <name>` search across allocated
  PDS/PDSEs, `ONLY`/`EXCLUDE` filtering, and `ENQ` contention info) without
  leaving the shell.
- **`ASASYMBM` / `ASASYMBF` MVS system symbol substitution & `CSRSI` system
  info**: expose site-defined MVS static/dynamic symbols and CPC/LPAR capacity
  identity lazily without spawning external utilities.
- **`BPX4PRC` (`prctl`) & `BPX4PRL` (`prlimit`)**: `PR_SET_NAME` for SDSF/`ps`
  visibility, `PR_SET_PDEATHSIG` / `PR_SET_CHILD_SUBREAPER`, and `prlimit`
  inspection/control of `RLIMIT_MEMLIMIT` in `ulimit`.
- **`BPX4RDX` (`read_extlink`)**: native external symbolic link inspection in
  `test` and tab completion.
- **`BPX4GTH` (`__getthent`), `BPX4RMG` (`resource`), `BPX4PIO` (`w_pioctl`),
  & `BPX4PCT` (`pfsctl`)**: native 64-bit process/FD/OMVS-metric inspection and
  open-free zFS queries without 31-bit thunks.
- **`BPX4INI` (`inotify`)**: event-driven `MAILCHECK` and file-change watching
  without periodic `stat()` polling.
- **`BPX4LOD` / `BPX4LDX` / `BPX4DEL` (`loadhfs`/`deletehfs`)**: evaluate
  problem-state dynamic loading of USS modules for optional loadable shell
  builtins.
- **Process substitution (`<(list)` and `>(list)`)**: on both Linux and z/OS,
  using a spawn-first, forkless-when-possible plan.

**Boundary with IBM ZOAU:** Direct MVS load-module execution (`BPX4EXM` /
`BPX4ATM`) and general dataset/JES/operator administration stay intentionally
with IBM ZOAU (`mvscmd`, `dls`, `dcp`, `jsub`, `opercmd`) so `zash` remains
complementary rather than competitive.

[DESIGN.md](DESIGN.md#roadmap) has the detail and the open questions, and
[what was declined](DESIGN.md#deferred-or-declined) and why.

## License

MIT. See [LICENSE](LICENSE). The tests in `tests/conformance/freebsd` and
`tests/conformance/netbsd` come from those projects and keep their BSD licenses
([tests/README.md](tests/README.md#tests-from-freebsd-and-netbsd)). They are
not part of the shell or its packages.
