# bench

The benchmark scripts, and what the numbers cost on z/OS.

Each script is also a test: `run.sh` compares every shell's output with
the reference shell's, so a wrong answer fails instead of merely being
timed.  `startup.sh` is the exception: it times one process start, and
there is no output to check.

## Running

On Linux, `make bench`: the body benchmarks, then the start-up table.

On z/OS (ASCII build), from the source directory:

```sh
make build/zos-tools/cpu build/zos-tools/now
export PATH=/bin:/usr/bin:$PATH TMPDIR=$HOME/tmp _BPXK_AUTOCVT=ON
sh bench/run.sh ./zash /bin/sh bash zsh oksh
sh bench/startup.sh "$(pwd)/zash" /bin/sh bash zsh
```

Git tags the scripts it checks out ISO8859-1 on z/OS. One copied there
some other way (`scp`) is untagged, and IBM's sh reads it as garbage
(`FSUM7332 syntax error`): tag it first, or run it with zash.

```sh
chtag -tc ISO8859-1 bench/startup.sh
```

Three things about the commands above are not optional:

- IBM's `/bin` and `/usr/bin` come first in `PATH`, so the scripts get
  IBM's `awk` and `sed`. The rest of `PATH` stays after them: `run.sh`
  looks a bare name such as `bash` up there, and stops with "not found"
  when it is not. A path such as `./zash` is made absolute, because
  `run.sh` changes to a work directory before running anything. (Before
  2026-12-05 a bare name was taken as a file in the current directory,
  so `bash` printed `n/a` in every row.)
- `_BPXK_AUTOCVT=ON`. The scripts are tagged ISO8859-1. Without it,
  /bin/sh and the other shells cannot read them and fail with
  `FSUM7332 syntax error: got ), expecting Newline`. zash is not
  affected: it converts by tag itself.
- `TMPDIR` on a writable filesystem. That is where the work directory
  goes.

A full run is best run detached
(`nohup ... > bench.txt 2>&1 < /dev/null &`); otherwise an interrupted
`ssh` session takes the run with it.

## How the CPU time is measured

`run.sh` reports CPU seconds, user plus system, to the millisecond. Each
benchmark runs three times per shell (`BENCH_R`) and the lowest figure
is kept. The clock is `build/zos-tools/cpu` (`tests/tools/cpu.c`): it
forks the shell, waits for it, and takes the difference in
`getrusage(RUSAGE_CHILDREN)`.

Every run starts in a new, empty directory, so no benchmark sees files
another left behind. The shell's output is captured through a pipe, as
a command substitution would capture it, and must match the first
shell's or the cell reads `differs`. A pipe rather than a file because
on z/OS a shell writing a file picks the file's character set itself
(`/bin/sh` writes untagged IBM-1047, zash ISO8859-1 with a tag), and two right answers would compare unequal.

Until 2026-12-06 the harness used the shell's `times` builtin. That
reports `times()`, which counts in ticks of 1/100 s on both systems, and
most rows cost under a tenth of a second on z/OS: a figure such as 0.03
was three ticks, give or take one. The same 20,000-iteration loop read 0
ticks and about 8,000 µs from `getrusage()`.

What the numbers can be trusted for:

- **z/OS.** Eight runs of `loop`, `strings`, `pipeline` and `spawn` were
  each within 0.6 to 1.6% of their fastest. Two things the figure leaves
  out:
  - The user/system split. z/OS `getrusage()` reports a fixed three
    quarters of the address space's CPU as user and a quarter as system,
    whatever the program does (an arithmetic loop and a loop of 5,000
    redirections split exactly alike), so `cpu` prints only the sum.
  - Work done in another address space. `times()` and `getrusage()`
    cover the job step's own TCB and SRB time (z/OS UNIX Assembler
    Callable Services, BPX1TIM). zFS runs in its own colony address space
    or in OMVS's, so the CPU it spends on a file the script reads or
    writes is charged to neither shell. Rows heavy on file I/O undercount
    on every shell alike.
  - Processes that share an address space. A process's time is its
    address space's: TIMSUTIME is the job step's SRB plus TCB time
    less the kernel portion (BPX1TIM, "MVS-related information"), and
    `w_getpsent()` says that with more than one process in an address
    space the figure is the whole address space's. A child spawned with
    `_BPX_SHAREAS=YES` (or REUSE, or MUST) runs in its parent's address
    space, and the two figures then overlap. zash asks for that only
    under `set -o shareas`, which is off by default, so before trusting
    a z/OS table check that `_BPX_SHAREAS` is not exported in the
    measuring session (it was not on the system behind the README
    tables, 2026-12-08).
- **Both systems.** Only children that were waited for are counted.
  `getrusage()` and `times()` add a child's time to the parent's when
  `wait()` or `waitpid()` reports it, and discard it if the child is
  never waited for (C Runtime Library Reference, `getrusage()`; BPX1TIM
  usage notes). A shell that left a pipeline stage or a background job
  unreaped would look cheaper than it is. On Linux this was checked on
  2026-12-08 against `perf stat -e task-clock`, which counts every
  descendant whether or not it was waited for. Every row and every shell
  agreed within 1% on rows that create no process. On rows that do,
  `perf` read lower by up to 21% (dash, 40,000 substitutions), for zash
  and the other shells alike. That is the cost of creating the processes,
  which `perf` attributes differently; the harness is not missing any
  CPU time.
- **Linux.** On this desktop (performance and efficiency cores) a row
  that starts processes is charged for the scheduler moving them between
  cores: `pipeline` under zash cost 0.77 to 3.16 s over five unpinned
  runs, 0.45 s within 1% pinned. `run.sh` therefore re-runs itself under
  `taskset -c 0` when `taskset` exists (`BENCH_PIN` picks the CPU;
  `BENCH_PIN=` turns pinning off). For before/after comparisons of a
  change to zash itself, callgrind instruction counts are steadier still.

Neither zoslib nor zopen measures CPU time: zoslib's `clock_gettime()`
reads the TOD clock with STCKF, which is wall time. The MVS TIMEUSED
macro gives a task's CPU time to the microsecond as well, but only for
the calling task, and a benchmark's cost is in a child process, which
`getrusage()` already covers.

The tables in the top-level README were measured with this harness on
2026-12-07. Figures quoted elsewhere from before 2026-12-06 came from the
old one: two decimals, and unpinned on Linux.

## realistic/comprehensive

The rows above the `realistic/comprehensive` line are micro-benchmarks:
one construct in a loop.  The rows below it are whole jobs, from
`bench/realistic/`, each a long script that does many things one after
another, the way a script in production does.  `BENCH=realistic` runs
only them.

| script | the job | what it leans on |
| --- | --- | --- |
| `settle` | a nightly settlement batch: 20,000 transactions validated, posted to accounts, rejects logged, a report printed | `IFS=, read`, `case` validation, functions, eval'd per-key variables, `$( )` per amount, a side descriptor, `sort`/`uniq`/`head` |
| `build` | a build driver: `getopts`, a dependency file, a recursive topological sort, levels built with `-j 4` background jobs, then an incremental rebuild after three edits | recursion through positional parameters, `&` and `wait`, `cksum`/`sed`/`cat` per target, `trap` |
| `housekeep` | config-driven log housekeeping: an INI file parsed in shell, logs rotated by size, generations pruned, error thresholds checked | parameter-expansion trimming, globbing, `mv`/`rm`/`wc`/`grep` per file, subshells that `cd` |
| `relnotes` | release notes from a commit log: last tag, semver bump, conventional commits grouped by type and scope, lines wrapped, contributors counted | prefix/suffix stripping, word-by-word wrapping, `tr`/`sort`/`uniq` pipelines, here-documents |
| `spool` | a spool drainer: 36 job files checked against the checksum the producer stamped on them, short payloads retried from the mirror, reports rendered with control totals, dead letters filed, a run report printed | `IFS='\|' read`, `cksum` in `$( )`, functions with `printf` tables, cents arithmetic, `cut`/`sort`/`uniq`/`head` pipelines, `trap` cleanup |

They are written to the same rule as the rest: POSIX only, no `local`,
no arrays, no reliance on unquoted field splitting (zsh does not split),
and output that is the same under every shell, which `run.sh` checks.
Each one cleans up the files it makes.

On z/OS, zsh 5.8.1 reads `differs` on the four that use a
here-document: it garbles here-document text when it reads an ISO8859-1
script on standard input (`cat <<EOF` of `hello` prints bytes, where
`/bin/sh` and bash print `hello`). That is the zsh port, not the script.

IBM's `/bin/sh` reads `differs` on `build`, and that is a real defect in
it: inside concurrent background jobs, a command substitution sometimes
returns another job's output as well as its own, so signatures come out
wrong and the incremental build rebuilds nearly everything.  Four jobs
each running `x=$(echo A | cat)` 200 times get the wrong value 66 to 113
times each under `/bin/sh`, and never under zash or bash (z/OS 3.1).  A
z/OS script that runs `$( )` in parallel `&` jobs should not rely on
`/bin/sh`.

The times in `run.sh`'s table are CPU seconds, user + sys, children
included, so they do not include wall-clock start-up. See [Start-up](#start-up),
which is measured separately and by the clock, not by CPU.

## What a process costs on z/OS

Measured on z/OS 29.00 with IBM Open XL C/C++, the same compiler and the
same source in both modes, so the only variable is the width the C
run-time is built at. The address mode is not a variable: [an assembler
program with no C run-time](#is-it-the-address-mode-or-the-c-runtime)
starts in 0.8 ms at either width.

Before the run-time was LPA-resident (2.1 era). The `fork()` rows are
CPU time, parent plus child, from `times()` in `bench/probes/fk3.c`; the
start row is wall-clock time, from `time` around a loop of starts in
`bench/probes/run.sh`. Milliseconds per operation:

| | `-m64` | `-m32` | ratio |
| --- | --- | --- | --- |
| `fork()` + `wait()`, empty parent (CPU) | 4.20 ms | 0.10 ms | 42× |
| the same, 8 MB touched (CPU) | 7.20 ms | 3.30 ms | 2× |
| the same, 64 MB touched (CPU) | 28.2 ms | 27.7 ms | 1.0× |
| start a trivial program (wall) | 29.5 ms | 1.1 ms | 27× |

`times()` counts in ticks of 1/100 s, and `fk3` divides the tick count
of 100 forks by 100, so 0.10 ms is a single tick: the resolution of the
probe, not a measured 0.10. Each of the four `times()` fields it sums is
truncated separately, so what it shows is that the fork costs well under
half a millisecond of CPU, not how far under. `N=10000 sh
bench/probes/run.sh` resolves it to a hundredth of that.

Those two fixed costs are gone. With the 64-bit run-time in the LPA
(2.2, `-std=c23`), the same probes read 1.5-1.6 ms per start at either
width and 0.10 ms per `fork()`; the per-byte copy cost stays. [It was
the LPA](#it-was-the-lpa) has the either-side table.

The mechanism those old numbers exposed is worth keeping in mind, since
any z/OS system without the LPA change still has it:

- A fixed penalty for being 64-bit. About 4 ms per `fork()` and about
  28 ms per program start, paid whatever the program does and whatever
  storage it holds. A ten-line program that returns 0 pays it.
- A per-byte copy cost that both modes pay. Roughly 0.4 ms per MB of
  touched private storage, identical at `-m64` and `-m32`. At 64 MB it
  dominates and the address mode stops mattering.

Program load is ruled out: a 28 KB program and a 900 KB program cost the
same, and the sticky bit changes nothing (29.4 ms either way). I/O is
ruled out too: the process uses under 1 ms of CPU in that time and
simply waits. XPLINK is ruled out by the same programs built at the
other two modes Open XL spells, `-m32` (32-bit XPLINK) and `-m32n`
(32-bit non-XPLINK); both start in about 1 ms. The address space is
ruled out by the assembler probe: no C run-time, and it starts in 0.8 ms
at 31 bits *and* at 64 bits (see [Is it the address mode or the
C runtime?](#is-it-the-address-mode-or-the-c-runtime)). zash's own
storage is too small to matter: LE reports 76 KB of user heap, 94 KB of
library heap and 1 MB of stack for `zash -c :`, so a fork has almost
nothing to copy.

What was slow, at 64 bits only, was the C run-time being loaded out of
the linklist in every new address space. Two passages in IBM's own
books point at it: the [LE Programming Guide for 64-bit](https://www.ibm.com/docs/en/zos)
warns that "the creation and termination of that HLL environment
multiple times is needlessly inefficient", and the initialization
manual's answer to that is the dynamic LPA. On a system with the
run-time in the LPA that cost is 1.3 ms of wall time per start at
either width, and no LE option moves it.

For scale, `/bin/sh` (z/OS sh, AMODE 31) starts in 2.2 ms. In the 2.1 era
that compared against 6.01 s for 200 zash starts at `-m64`. With the
run-time in the LPA, zash starts in 1.34 ms: the shell is now the faster
of the two.

### Probing it yourself

The probes are in `bench/probes/`: `fk3.c` measures `fork()` against the
storage the parent holds, `tiny.c` is the program that does nothing, and
`tiny31.s`/`tiny64.s` are the same start in HLASM, with no C runtime at
all. `run.sh` builds and times all of them at both widths:

```sh
sh bench/probes/run.sh                        # N=..., TUNE='-mtune=native'
```

Two traps, both of which produced wrong answers here first:

- Check the build, not the flag. `-m31` is rejected; `-m32` is the
  spelling that works, and `file` prints `amode=31` for the result.
  `ibm-clang -print-targets` lists `systemz32` as a registered target.
- Make sure the probe measures what you think. `return p ? 0 : 0;` lets
  the compiler delete the allocation, and the "8 MB" row then reads the
  same as "0 MB". Touch the memory after the loop.

## Is it the address mode or the C runtime?

It is the C runtime, and the address mode is free. The probe is the
same empty program written in HLASM, with no LE and no XPLINK, just a
return code and `SVC 3` (EXIT), at each width, against the C version:

100 starts each, three rounds, the same numbers every round. Wall-clock
milliseconds per start:

| program | AMODE | run-time | per start (wall) |
| --- | --- | --- | --- |
| `tiny31` | 31 | none | 0.8 ms |
| `tiny64` | 64 | none | 0.8 ms |
| `c32` | 31 | LE, XPLINK | 2.0 ms |
| `c32n` | 31 | LE, non-XPLINK | 2.0 ms |
| `c64` | 64 | LE, XPLINK | 29.4 ms |

A 64-bit address space costs nothing: `tiny64` loads above the bar and
starts as fast as `tiny31`. The 28 ms arrives with LE at 64 bits and
only with it, and the 31-bit LE start is about 1 ms. (The 32-bit C rows
read 1.0 to 1.1 ms in an earlier session; the absolute figures drift, the
comparison holds.)

The `fork()` penalty was not split the same way, since no assembler
`fork()` probe exists, but it is the cheapest explanation of a fixed
4 ms that appears only in 64-bit children: the child re-creates the
enclave the parent had. The LPA result below rules that explanation out:
the 4 ms was the child loading the runtime, and with it loaded once the
64-bit `fork()` is 0.10 ms, the 31-bit number.

The probes are kept in `bench/probes/`; [docs/investigation.md](../docs/investigation.md)
has the reasoning behind them and lists what they leave open.

## LE run-time options: none moves fork or start; heap pools help the body

The obvious suspect for a 4 ms `fork()` and a 28 ms start is LE's own
sizing: `HEAP64`, `HEAPPOOLS64`, `STACK64`. None of them moves the
number.

What `HEAPPOOLS64(ON)` does move is the CPU a script's body costs, which
the table below does not measure. On cbt the effective default is
`HEAPPOOLS64(OFF)`, so the `HEAPPOOLS64(OFF)` row below sets the default
again; `ON` was first measured on 2026-12-22, built in with
`#pragma runopts`. It took 5-14% off every `run.sh` row that spends its
time in the interpreter (`strings` 0.101 to 0.087 s, `param` 0.074 to
0.066 s, `getopts` 0.029 to 0.025 s, `realistic/settle` 0.185 to
0.160 s); rows dominated by fork, exec, pipes or I/O did not move, nor did
start-up. LE's suggested cell sizes and a 2M `LIBHEAP64` gained nothing
over plain `ON`. `src/main.c` now sets `#pragma runopts(HEAPPOOLS64(ON))`;
the full tables are in
[docs/notes/le-runopts-ab-2026-12-22.md](../docs/notes/le-runopts-ab-2026-12-22.md).

`fork` is CPU milliseconds per `fork()` + `wait()` (`fk3`, from
`times()`); `start` is wall-clock milliseconds per start.

| `_CEE_RUNOPTS` | fork (CPU) | start (wall) |
| --- | --- | --- |
| defaults | 4.4 ms | 29.4 ms |
| `HEAPPOOLS64(OFF)` | 4.2 ms | 29.4 ms |
| `HEAP64(256M,256M,KEEP,16M,16M,KEEP,4M,4M,FREE),HEAPPOOLS64(OFF)` | 4.4 ms | — |
| `STACK64(1M,1M,4M)` | — | 29.3 ms |
| `STACK64(1M,1M,64M)` | 4.2 ms | 29.7 ms |
| all of the small ones together | — | 29.4 ms |

Everything lands inside the run-to-run spread: the fork and start cost
is not in the sizes LE is asked for.

`HEAP64` numbers are in megabytes and must carry an `M`
(`HEAP64(256K,...)` is rejected). To see the effective options and the
storage actually used, in case a future LE release behaves differently:

```sh
_CEE_RUNOPTS='RPTOPTS(ON),RPTSTG(ON)' ./zash -c : 2>rpt.txt
```

The report lists each option, its value, and where it was set:
installation default, `CELQUOPT`, or the `_CEE_RUNOPTS` override. Both
reports go to the message file, stderr by default. `_CEE_RUNOPTS` is
inherited, so any LE child of the process prints its own report; `-c :`
keeps that to one.

### None of them does: the cost is a wait

No option moves it. Not one, including POSIX. Wall-clock milliseconds
per start:

| `_CEE_RUNOPTS` | start (wall) |
| --- | --- |
| defaults | 30.5 ms |
| `POSIX(OFF)` | 30.5-31.0 ms |
| `TRAP(OFF)` | 29.3 ms |
| `RPTOPTS(OFF)` | 30.8 ms |

What moves it is the machine. The same binary read 30.5, then 21.5, then
5.8 ms in one session while `tiny64` (1.39), `c32` (1.76) and a CPU
calibration loop stayed put: the 64-bit path is waiting for something
shared, and its queue is long when the LPAR is busy. The child is
charged 1.0-1.25 ms of CPU either way, against 5.8 to 30.5 ms of wall,
so the rest is not spent on a processor; and while it is at 30 ms two
concurrent 64-bit starts do not overlap at all (54 ms each), where at
5.8 ms they do.

Measure it with `bench/le-init.sh` -- z/OS only, since it builds the
31-bit, 64-bit and HLASM programs it times:

```sh
make bench                                    # builds build/zos-tools/spawn
sh bench/le-init.sh
```

What is still open, and the measurement that had to be thrown away to
get this far, is in [docs/investigation.md](../docs/investigation.md).

### It was the LPA

The wait is the load. The 64-bit runtime is not LPA-resident by default, so
every address space loads and relocates the DLL for itself; put it in the
dynamic LPA from the linklist library it already lives in and the cost
goes away:

```text
SETPROG LPA,ADD,MODNAME=CELQLIB,DSNAME=CEE.SCEERUN2     # + CELQDCPP, CELQDEST,
                                                       # CELQDMNP, CELQDSNF,
                                                       # CELQIOTD, CELQMCHK,
                                                       # CELQV004, IBMHV011
```

Measured either side of that, 40 starts, milliseconds per start. The
`fork()` row is CPU time (`fk3`, `times()`, so 0.10 is the one-tick
floor described above); every other row is wall-clock time
(`build/zos-tools/spawn`):

| | before | after |
| --- | --- | --- |
| `c32` (`-m32`), wall | 1.61 | 1.61 |
| `c64` (`-m64`), wall | 5.83 | 1.63 |
| `pr64` (`-m64`, `printf`), wall | 6.06 | 1.79 |
| `fork()` + `wait()`, empty parent, `-m64`, CPU | 4.20 | 0.10 |
| `/bin/zsh`, the 64-bit shell, wall | 31.42 | 2.83 |
| two 64-bit starts at once, wall | 2 × 28 ms | 2 × 1.6 ms |

So the 27× ratio of this section was a system not running the advice IBM
gives in its own 64-bit programming guide, and the address mode keeps its
clean record. `zsh` confirms it independently: a 64-bit program nobody
here wrote, 31.4 ms to 2.8 ms. The change is gone at the next IPL, which
rebuilds the dynamic LPA, so a system that wants this needs the `LPA ADD`
in a PROGxx member or those commands in `COMMNDxx`. `README.md` has the
permanent form and `docs/investigation.md` the full table.

## Start-up

`run.sh` takes CPU time, so the milliseconds a process spends before it
runs anything are invisible to every row: `subshell` and `zz-fgsub` can
read 0.00 for zash while `zash -c :` costs wall time. Starting a
process is mostly waiting for the runtime to come up, which costs almost
no CPU. `startup.sh` measures it, by the wall clock, one start per
`shell -c :` and one per `shell script`.

A cell is the fastest of `BENCH_R` rounds (default 5) of `BENCH_N`
starts (default 100), and the two columns of a row are measured one
after the other inside each round, so they see the same load. A minimum
is the right summary because contention only ever adds time; the
comment at the top of the script says why `awk` is not used. On a shared
z/OS machine the absolute numbers still move with whatever else the LPAR
is running: read a run's rows against each other, not against a table
from a different day.

It matters for anything that starts zash often: a script with a `#!`
line, `zash -c`, a spawned subshell. It does not matter for a long
interactive session.

Measured with 100 starts each: `-c :` is a bare start, `script` is the
kernel starting the shell on a one-line file, which is what a `#!` line
does. Milliseconds per start, the fastest of five rounds, 2026-12-05.

z/OS 3.1, ASCII build, 64-bit, C run-time in the dynamic LPA:

| shell | `-c :` (wall) | `script` (wall) |
| --- | --- | --- |
| zash | 1.37 ms | 1.40 ms |
| z/OS sh (IBM's `/bin/sh`) | 2.17 ms | 2.23 ms |
| zsh | 2.72 ms | 2.69 ms |
| oksh | 1.45 ms | 1.51 ms |
| bash (zopen) | 24.63 ms | 26.09 ms |

zash starts faster than the sh it replaces and than every other shell
measured. bash pays for loading its own 64-bit run-time, which is not in
the LPA.

Linux x86-64, the same script, with the host's `BASH_ENV` unset (an
lmod start-up file there made every non-interactive bash take 22 ms):

| shell | `-c :` (wall) | `script` (wall) |
| --- | --- | --- |
| zash | 0.50 ms | 0.51 ms |
| dash | 0.56 ms | 0.53 ms |
| oksh | 0.83 ms | 0.73 ms |
| ksh93 | 1.01 ms | 1.04 ms |
| bash | 1.13 ms | 0.99 ms |

A `#!` line costs about the same as `-c :`: reading one line of script
is not what the time goes on.

## The host's sh

`compat.sh` runs every `tests/posix` script under zash and under the
shell this host calls `sh`, each in its own directory, and lists the ones
whose output or status differ:

```sh
sh bench/compat.sh ./zash [/bin/sh]
```

The `.exp` files are a reference shell's output, so this is not a test.
It measures how close a script that names `#!/bin/sh` gets to the meaning
that name has here, which is the compatibility zash aims for. On z/OS
today, 10 of the 38 scripts agree and 28 differ: most differences are
wording that POSIX leaves to the shell (an IBM sh says `FSUM7351 not
found` where zash says `not found`), and the rest are behaviour worth
reading one at a time. Linux numbers are lower-information, because
`/bin/sh` there is usually bash while the `.exp` files come from dash.

Every one of the 28 has been read, and none of them is a zash bug: zash
agrees with dash on all 38 (that is what the suite says), and the
falling-out is the IBM shell's. The groups:

| Scripts | What IBM sh does | POSIX / other shells |
| --- | --- | --- |
| charset, collate.ascii, test-ops | `[ a \< b ]` fails with `FSUM6807 expression syntax error` | required by POSIX since 1992 |
| functions, func-edge | arithmetic that spans a newline is `FSUM7425 unknown operator` | whitespace, as in every other shell |
| readcmd | no `fc`, so `$(fc ...)` is `FSUM7351 not found` | `fc` is a POSIX special builtin |
| invoke | a script read from standard input loses its backquotes | — |
| builtins, control | `echo -n` prints `-n` as text | `-n` is unspecified but universal |
| heredoc | an unterminated here-document at end of file is an error | dash ends it silently, bash warns |
| arith, arith-edge | `9223372036854775807 + 1` is a fatal error | overflow is undefined; zash wraps |
| edge, expand-edge | quotes inside `${y:-"q r"}` stay literal; unquoted `$@` keeps empty fields | the dash meaning is the usual one |
| split | a trailing `IFS` delimiter makes an empty last field | both families drop it |
| cmdsub | `: $(exit 7)` is 7 | `:` succeeds, so 0 |
| errexit, errexit-edge | `set -e` reaches into `&&` lists and subshells | it does not |
| traps | a subshell survives `kill -INT $$`; the script runs on with status 0 instead of dying at 130 | zash and dash die, like the shell itself would |
| misc | `echo ~` with `HOME` unset stays `~` | unspecified; ash prints nothing |
| misc-builtins | `type nosuch` is status 1 and says `not a shell builtin` | a status over 0; zash says 127, like bash |
| params, read-edge, redir, redir-edge, vars | every failure is status 1 | the ash family uses 2 for redirection and assignment errors ([Deliberate differences](../DESIGN.md#deliberate-differences-from-other-shells)) |
| printf-ext | bytes 193-194 where zash prints 65-66 | the IBM sh is EBCDIC on that path |

The `params, read-edge, redir, redir-edge, vars` row is the only one
where the choice is ours rather than IBM's: zash follows the ash family,
as `DESIGN.md` says it would, so a script written for ksh on z/OS that
tests `$?` against 1 will see 2 for a failed redirection.

z/OS, ASCII build, `-m64`, 200 starts:

| shell | `-c :` (wall) | `script` (wall) |
| --- | --- | --- |
| zash | 1.34 ms | 1.37 ms |
| /bin/sh (IBM's) | 2.21 ms | 2.24 ms |
| zsh | 2.83 ms | 2.83 ms |

zsh is shown both ways on purpose. It used to start in 31.4 ms here,
which is the 64-bit start-up cost described above and nothing to do with
zsh; with the run-time in the LPA it starts in 2.8, and zash's 1.3 is
zash being small. A `#!` line costs about the same as `-c :`: reading
one line of script is not what the time goes on.

Linux, same framework, 200 starts:

| shell | `-c :` (wall) | `script` (wall) |
| --- | --- | --- |
| zash | 1.08 ms | 1.15 ms |
| oksh | 1.10 ms | 0.92 ms |
| dash | 1.21 ms | 1.13 ms |
| ksh | 1.50 ms | 2.02 ms |
| zsh | 1.58 ms | 1.82 ms |
| bash | 16.88 ms | 18.67 ms |

Two runs an hour apart differ by as much as 50% on the same binary (an
earlier pair read zash 0.53 and 1.08 for `-c :`), so these numbers are
for comparing rows within one run, not across machines or days.

The clock is `tests/tools/now.c`, ten lines, because `/bin/date` on z/OS
has no sub-second format. `BENCH_N` sets the number of starts, and
`BENCH_NOW` points at a different clock.

## The line editor

The editor is built in, and `editor.py` is what made that decision easy.
It measures the two costs the off-the-shelf editor changed, both in the
interactive path that `run.sh` and `startup.sh` do not touch, on a
pseudo-terminal: `BENCH_N` starts, each timed from just before the fork
to the first byte of the prompt, then `BENCH_KEYS` keys typed one at a
time, each timed from the write to its echo.

```sh
python3 bench/editor.py ./zash dash bash     # any shells, it types at each
```

Linux, `-O3`, 20 and then 50 starts, keys medians of 200, all
wall-clock time on a pseudo-terminal:

| editor | start (wall) | one key (wall) |
| --- | --- | --- |
| built-in | 0.94-1.02 ms | 7.2-8.5 us |
| libedit | 1.20-1.27 ms | 7.2-7.4 us |

libedit, which zash could be built against (`make EDIT=libedit`) until it
was dropped, paid about a third of a millisecond more to get to the
prompt: three more shared libraries to load (libedit, ncurses, and the
terminfo entry it reads), `el_init()`, an `~/.editrc` attempt, and the
copy of the shell's history into libedit. Every key costs the same either
way; the round trip is the terminal driver and the scheduler, and the
editor's own work on a key is too small to see through that.

So the built-in editor wins the start that never edits, which is the case
`make check` and a `#!` line are; for a session spent typing, the two are
the same. Neither forks or execs per key, which is the cost that would
have mattered. DESIGN.md records the rest of the reason: FreeBSD and
NetBSD `sh` use libedit because it is in their base system, and z/OS has
no such thing.

## Address mode: 64-bit now

zash is built 64-bit (AMODE 64) XPLINK, which is what the z/OS Makefile
targets do. It was 31-bit for a while, because at that time the 64-bit
start and `fork()` costs above were paid by every process; they were the
start-up load of the 64-bit runtime, and [the LPA change](#is-it-the-address-mode-or-the-c-runtime)
removed them. With both widths equal, the default is the width IBM
builds for.

The same sources build at either width with the same compiler:

```sh
ibm-clang ... -O3 -m64 -fzos-le-char-mode=ascii -o zash $(COMMON) src/sys_zos.c
```

(`-m32` is 32-bit XPLINK, `-m32n` is 32-bit non-XPLINK, `-m64` is 64-bit
XPLINK. `-m31` does not exist and is rejected.)

Measured against `/bin/sh`, CPU seconds, ASCII build, same box:

| benchmark (CPU seconds) | zash `-m64` | zash `-m32` | z/OS sh |
| --- | --- | --- | --- |
| `jobs` (200 `( : ) &`) | 0.08 | 0.07 | 0.12 |
| `zz-bgsub` (200 `( : ) &`) | 0.06 | 0.08 | 0.12 |
| `zz-bgcd` (200 `( cd / ) &`) | 0.07 | 0.08 | 0.12 |
| `zz-fgcd` (200 `( cd / )` fg) | 0.08 | 0.08 | 0.05 |
| `zz-fgsub` (200 `( : )` fg) | 0.00 | 0.00 | 0.05 |
| `zz-bgtrue` (200 `/bin/true &`) | 0.07 | 0.05 | 0.11 |
| `zz-bgsh` (200 `/bin/sh -c : &`) | 0.07 | 0.05 | 0.13 |

The rows that fork improve by a factor of ten and stop being losses,
except `zz-fgcd`, which is 0.08 against `sh` 0.05 and was 0.84 before.
(Measured again on 2026-12-05 with the current tree, `zz-fgcd` reads
0.01 against 0.05, and no row is lost to `sh`: see the tables in
[README.md](../README.md#status).)
Nothing else moves: `report` 0.18 → 0.17, `deploy` 0.15 → 0.16, `spawn`
0.47 → 0.49, `cmdsub` 0.04 → 0.04, `strings` 0.28 → 0.27, `printf`
1.17 → 1.19.

The `-m32` column is the earlier run, taken before the last speed-ups;
the `-m64` column and the `sh` column are from one later run on the same
box. The two widths are within noise of each other on every row, which
is what [It was the LPA](#it-was-the-lpa) predicts.

Two things had to be settled for the 31-bit build, and the first one is
still the open question at 64-bit:

1. The catalog search. It used to need `zos_csi.s`, an `AMODE 64`
   routine that switched modes with `SAM31`/`SAM64` around IGGCSI00 and
   passed a `__malloc31` block. At 31-bit the C code called IGGCSI00
   directly, with `fetch()` and `#pragma linkage(..., OS_UPSTACK)`, and
   the assembler was gone. Two traps cost a day between them: under
   `-m32` plain `OS` means `OS_NOSTACK` and the call takes a program
   check (use `OS_UPSTACK`), and the name given to `fetch()` must be an
   ordinary literal, because `__fetch_a` converts it and EBCDIC bytes
   get converted twice. `OS_UPSTACK` does not exist at `-m64`, so the
   64-bit build declares the module with plain `OS` linkage, which is the
   mode-switching glue the compiler reference describes for a 64-bit
   XPLINK call to an AMODE 31 routine. Neither IGGCSI00 nor BPXWDY2 loads
   on the machine these numbers come from, so on this system that path
   is untested; if it abends, `csi_call()` catches the program check and
   completion falls back to file names.
2. Address space. A 31-bit shell was limited to storage below 2 GB, which
   is plenty for a shell but not for `x=$(<hugefile)`; that limit is gone
   with the 64-bit build.

## Diagnostics

What to run when a number here is surprising.

### Which address mode is this program, and does every CSECT agree?

```sh
file ./zash                                  # amode=31 or amode=64
 echo ' LISTLOAD OUTPUT=BOTH' | amblist ./zash > zash.amblist   # note the leading blank
grep -nE 'AMODE|RMODE|ENTRY POINT' zash.amblist
```

`make zos-amblist` does this for `./zash`. At 31-bit there is no
assembler CSECT left to check, so the listing should show one member and
`AMODE 31` throughout.

### What storage does the program actually use?

This is the input to fork cost, and the reason a big shell forks more
slowly than a small one. On z/OS:

```sh
make zos-storage
```

`storage.sh` runs each workload under `RPTOPTS(ON)` and `RPTSTG(ON)`,
prints a line for it, and keeps Language Environment's whole reports in
`build/storage`: heap and stack use, and every run-time option with its
value and where it was set.

The baseline, in bytes, from z/OS 3.1 at `d88a18f` (2026-12-19). Two runs
agreed in every figure, so a difference from this table is a change in
zash, the compiler or the C run-time, not noise.

| workload | user heap | library heap | stack | segments | gets | frees |
| --- | --- | --- | --- | --- | --- | --- |
| startup (`-c :`) | 77,600 | 96,608 | 1M | 0 | 77 | 4 |
| `loop` | 81,984 | 96,608 | 1M | 0 | 400,084 | 400,006 |
| `functions` | 86,272 | 97,760 | 1M | 0 | 120,226 | 120,143 |
| `recurse` | 98,464 | 131,744 | 1M | 0 | 2,084 | 2,005 |
| `strings` | 82,240 | 96,608 | 1M | 0 | 360,090 | 360,007 |
| `heredoc` | 82,240 | 96,608 | 1M | 0 | 36,090 | 36,007 |
| `readloop` | 84,352 | 97,184 | 1M | 0 | 320,107 | 320,020 |

`HEAPCHK` is off here because it adds storage of its own;
`make zos-leakcheck` is the run for it.

### Where is the shell spending CPU?

`dbx` works on z/OS and is the target of `make zos-debug` and
`make zos-dbx`. The costs above are not CPU: nearly all of the 28 ms is
a wait, so a profile taken inside zash will not show them. That is why
the probes here are separate programs rather than shell built-ins.

### What did the compiler emit?

`ibm-clang -S` gives assembly, and `-fsave-optimization-record` (or
`-Rpass=`) gives clang's remarks about what was and was not optimised.

## Reading the two tables

`n/a` means the shell lacks the feature the benchmark uses. `differs`
means it computed something else, and the run says so. `port bug` marks
the third-party oksh port's own breakage (`echo hi | cat` prints garbage
there), not anything zash did.

Rows that create processes move by a few hundredths between runs, and
the fork-heavy ones move more, so treat a 0.01 to 0.02 difference as noise
and re-run before believing it.
