# Investigations

Probes behind the numbers in `bench/README.md`, and what they left
open.

Machine for everything here: the CBT z/OS system, z/OS 29.00, IBM Open
XL C/C++ 2.1 (clang 18.1.8), reached over SSH. Probes live in
`~/tmp/startup-probe` on that box while they are in use.

## 1. Is the 64-bit start-up cost the address mode or the C runtime?

The C runtime. A 64-bit address space costs nothing.

A `-m64` program that does nothing pays about 28 ms per start; the same
source at `-m32` pays about 1 ms. The open question was which part of
"64-bit" carries that cost: the address space, the loader, XPLINK, or
Language Environment.

### Method: take the C runtime out

Write the program in HLASM, so there is no LE, no XPLINK and no C
library at all: return code 0 in register 15, then `SVC 3` (EXIT).

```asm
TINY31   CSECT
TINY31   AMODE 31
TINY31   RMODE 31
         SR    15,15              return code 0
         SVC   3                  EXIT
         END   TINY31
```

`tiny64.s` is the same file with `AMODE 64`, `RMODE 64` and `END TINY64`.
Both assemble and link with the stock tools, and `file` confirms the
result:

```sh
as -o tiny31.o tiny31.s && ld -o tiny31 tiny31.o
as -o tiny64.o tiny64.s && ld -o tiny64 tiny64.o
file tiny31 tiny64        # amode=31 / amode=64
```

The C side is the smallest possible program, built at each width:

```sh
echo 'int main(void) { return 0; }' > tiny.c
ibm-clang -O2 -m32  -o c32  tiny.c
ibm-clang -O2 -m32n -o c32n tiny.c
ibm-clang -O2 -m64  -o c64  tiny.c
```

Measured with 100 starts each in a `/bin/sh` loop, three rounds, the
whole loop timed. `/bin/sh` is AMODE 31, so its own fork adds a constant
0.1 ms to every row and cancels out:

```sh
for p in tiny31 tiny64 c32 c32n c64; do
  time sh -c "i=0; while [ \$i -lt 100 ]; do ./$p; i=\$((i+1)); done"
done
```

### Result

| program | AMODE | run-time | per start |
| --- | --- | --- | --- |
| `tiny31` (HLASM) | 31 | none | 0.8 ms |
| `tiny64` (HLASM) | 64 | none | 0.8 ms |
| `c32` (`-m32`) | 31 | LE, XPLINK | 2.0 ms |
| `c32n` (`-m32n`) | 31 | LE, non-XPLINK | 2.0 ms |
| `c64` (`-m64`) | 64 | LE, XPLINK | 29.4 ms |

Three rounds, same numbers to 0.01 s each time.

### What it shows

- `tiny64` is RMODE 64, loads above the bar and starts in 0.8 ms, so
  the 64-bit address space and the loader that maps it are free.
- The 28 ms arrives with LE at 64 bits and only with it; at 31 bits LE
  costs about 1 ms over bare metal.
- XPLINK does not enter into it: `-m32` and `-m32n` start at the same
  speed.
- So the fix for zash was to stop using the 64-bit C run-time, not to
  stop using 64-bit addressing.

Earlier notes drew two conclusions from the 32-bit rows alone: that the
cost was "not C code", and that "only the 64-bit address space is
slow". Neither holds. The address space is free and the C run-time is
the whole cost.

### Not settled

- The 4 ms `fork()`. No assembler `fork()` probe has been written, so
  the fork penalty is attributed to LE by inference (a fixed cost that
  appears only in 64-bit children), not by measurement. `BPX1FRK` is
  callable from HLASM at either AMODE; that is the next probe.
- Where inside LE the 28 ms goes: answered in §2 -- LE's POSIX start-up
  path, and it is a wait, not work.
- Why 31-bit LE costs 1 ms. Assumed to be the same enclave work at
  smaller sizes; not measured separately.

Absolute figures drift between sessions and machines (the 32-bit C rows
read 1.0 to 1.1 ms in an earlier run, 2.0 ms here); only comparisons
made in one run are worth quoting.

## 2. Where the 28 ms goes: inside LE, and it is a wait

Answered as far as an ordinary user can: the cost is paid inside Language
Environment before the first instruction of `main`, ~1 ms of it is CPU
charged to the child, and the rest is time spent waiting on something
shared.  Which shared thing is still open -- see the end of this section.

The probes are in `~/tmp/startup-probe2` on the box; `bench/le-init.sh`
reproduces the table below.

### Method

- Phases: the child writes a timestamp as the first instruction of
  `main` and another from `atexit`, so the split needs no clock in the
  parent (`tchild.c`, `tparent.c`).
- Overlap: two children forked before the parent waits for either
  (`twin2.c`), and two `spawn` runs in parallel against one run of twice
  the size.
- Everything else: `_CEE_RUNOPTS` from outside, a battery of libc calls
  timed from inside `main` (`op.c`, built `-m32` and `-m64`), empty
  environment, `LIBPATH`, five working directories, and the CPU the
  child is charged (`times()`, child time).

### The phases, from inside the child

| phase | 64-bit | 31-bit |
| --- | --- | --- |
| fork + exec + LE init, to first instruction of `main` | 28,763 µs | 1,172 µs |
| `main` | 4 µs | 4 µs |
| `main` returns, to exit | 720 µs | 467 µs |

The 64-bit distribution is tight (min 28,429, max 29,220 µs over 20
starts), so it is not a timer or an unlucky slice, and 27 of the 28 ms
are before `main` gets control.

### The same binary, two regimes

40 starts one after another, `tests/tools/spawn.c` (child wall, then
child CPU, milliseconds per start):

| program | wall | CPU |
| --- | --- | --- |
| `tiny31` (HLASM, no LE) | 1.43 | 0.00 |
| `tiny64` (HLASM, no LE) | 1.39 | 0.00 |
| `c32` (`-m32`) | 1.76 | 0.00 |
| `c32n` (`-m32n`) | 1.47 | 0.00 |
| `c64` (`-m64`) | 5.83 | 1.00 |
| `pr64` (`-m64`, `printf`) | 6.06 | 1.25 |
| `c64`, earlier in the same session | **30.45** | 1.25 |

So the 64-bit path costs about 4 ms over the 31-bit one on a machine that
is otherwise idle, and 28 ms while something else is going on, with the
CPU charge unchanged at 1.0-1.25 ms in both cases.  The other rows do not
move between the two regimes, and a 200-million iteration loop still
costs 391 ms of CPU while they do, so this is not the LPAR getting
slower: only this path is.

### It is a wait, and while it is slow it does not overlap

Charged CPU is 1.25 ms whichever regime we are in, against 5.8 ms of
wall, so most of the cost is spent off-processor.

- Slow regime (30 ms): two children forked together both reach `main`
  after 54 ms, i.e. 2 × 28 ms, and 32 starts with 8 in flight give the
  same 5.7 ms per start as one at a time.  Serialized.
- Quiet regime (5.8 ms): two `spawn` runs of 20 in parallel take 230 ms
  where one run of 40 takes 246 ms.  They overlap.

Same code, same machine, so the shared resource has a queue that is
empty when the box is quiet and 4-5 orders of magnitude longer when it
is not.

### What it is not

- Not the program.  `int main(void) { return 0; }` and a battery of 15
  libc calls differ by ~0.2 ms; a single `printf` costs ~0.1 ms.  The
  battery's most expensive entry is `fork()` at 6.2 ms (see §1);
  `pthread_create` 269 µs, `getpwuid` 119 µs, `getpwnam` 62 µs,
  `setlocale(LC_ALL, "")` 13 µs, `tzset`, `dlopen(NULL)`, `getrlimit`,
  `isatty` all ~0.
- Not the address space or the loader: `tiny64` (HLASM, RMODE 64) is
  1.39 ms.
- Not XPLINK: `-m32` and `-m32n` start at the same speed (§1).
- Not the environment, `LIBPATH` or the working directory: empty
  environment, empty `LIBPATH`, a long `LIBPATH`, and five working
  directories (`/`, `/usr/lib`, `/etc`, `$HOME`, the probe directory) all
  give the same number.
- Not a run-time option.  Taken one at a time from outside, 30 starts
  each:

  | `_CEE_RUNOPTS` | start |
  | --- | --- |
  | (nothing) | 30.45 ms |
  | `POSIX(OFF)` | 30.5-31.0 ms |
  | `TRAP(OFF)` | 29.33 ms |
  | `HEAPPOOLS64(OFF)` | 30.69 ms |
  | `STACK64(1M,1M,4M)` | 29.40 ms |
  | `RPTOPTS(OFF)` | 30.83 ms |

  Nothing to tune, and nothing to build into the program with a
  `CELQUOPT` module.  (`MSGLEVEL(0)` is not an option on this release:
  `CEE3611I`.)

#### The `POSIX(OFF)` result that was wrong

The first version of this measurement said `POSIX(OFF)` removes the cost
entirely (1.53 ms).  It does not: properly applied, it makes no
difference.  What happened is worth writing down, because it is easy to
repeat: `_CEE_RUNOPTS` was exported to the *parent*, which was an LE
program (the first `spawn`).  With POSIX(OFF) in force, that program's
`execl` fails and every child exits 127 immediately -- 1.5 ms per failed
start, and a fork/exec loop that does not check exit status reports it as
a fast start.  `_CEE_RUNOPTS` exported from a non-LE shell does reach the
child, which is why the mistake looks like a working result from a shell
prompt.  `tests/tools/spawn.c` now builds the child's environment by hand
and passes it to `execve`, since `putenv` after LE has initialized is not
passed on either.

### Not settled

- Which resource the wait is on, and what makes it 5× worse at times.
  Everything is uncharged wall time on a shared queue.  A DLL load from
  the z/OS UNIX file system was ruled out only for the fixed part
  (`pr64` pays the same 6 ms with the same search); an SRB, a service
  address space, or the page-in of the 64-bit runtime remain candidates.
  `ps -A` shows no system address spaces to an ordinary user, z/OS
  `/proc/<pid>` has no `map`, `wchan` or `sysent`, and the z/OS UNIX
  syscall trace (`SIGTRACE` then `SIGDUMP`,
  `le-debugging-ceea100_v3r2.txt:17792`) needs dump authority.  So this
  needs the operator, or a quieter machine to compare against.
- Whether an APAR or PTF already covers it.  Everything here is z/OS
  29.00 with LE as shipped; no older release was compared.
- The 4 ms `fork()`.  From inside a 64-bit LE program it is 6.2 ms
  against 0.7 ms from the same source at `-m32`, with an identical child.
  The HLASM `BPX1FRK` probe is still unwritten, and an AMODE 64
  `BPX4FRK` attempt abended: it needs a 144-byte F8SA save area and a
  correct 64-bit parameter list (no end-of-list bit,
  `zos-unix-assembler-services-bpxb100_v3r2.txt:272`), and `RMODE 64` is
  not supported for callable services (`:246`).

### If this goes to IBM

The reproducible core, without the probes:

```sh
echo 'int main(void) { return 0; }' > tiny.c
ibm-clang -O2 -m32 -o c32 tiny.c
ibm-clang -O2 -m64 -o c64 tiny.c
# 40 starts each, one child at a time, wall clock and child CPU
build/zos-tools/spawn ./c32 40      # z/OS 29.00: 1.5 ms wall, ~0 CPU
build/zos-tools/spawn ./c64 40      # 5.8 ms wall, 1.25 ms CPU
```

What to ask: a 64-bit start spends 4.5-28 ms before the first
instruction of `main`, of which 1.0-1.25 ms is charged to the process;
the rest is wall time that does not overlap between concurrent starts
when it is at its worst, and it disappeared into 5.8 ms when the LPAR
went quiet while every other measurement on the machine stayed put.  The
same program at `-m32` costs 1.5 ms, a 64-bit HLASM program with no LE
costs 1.4 ms, and no `_CEE_RUNOPTS` option changes it, `POSIX(OFF)`
included.  Is there a known serialization (a latch, a service request, a
page-in of the 64-bit runtime) in the 64-bit LE initialization path, and
can it be traced or PTFed?

### For zash

Nothing to do.  zash is 31-bit on z/OS on purpose (`-m32`,
`Makefile:64`), which pays 1.4-1.8 ms of LE instead of 5.8 or 30 ms, and
no run-time option, environment change or link option found here buys
any of the 64-bit cost back.
