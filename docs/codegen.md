# Looking at the generated code

How to see what Open XL makes of zash, why, and whether it matters.
Written 2026-12-20, with Open XL 2.2 on z/OS 3.1.

| Question | Command |
| --- | --- |
| Where is the code, and which functions have loops, calls, spills? | `make zos-codegen` |
| What did the compiler not optimise, and why? | `make zos-codegen-opt` |
| Which functions did a change alter? | `make zos-codegen-diff OLD=rev` |
| Did it make a benchmark faster, and through which functions? | `make zos-codegen-bench OLD=rev` |
| Which source line did this crash come from? | `make zos-codegen-dump DUMP=file` |

Each target builds what it needs under `build/codegen` (about 30 s a
build, nothing if the source is unchanged) and runs
`build/zos-tools/codegen` (`tools/codegen.c`) on it. The scripts that
drive the compiler, the benchmarks and IPCS are in `tools/codegen/` and
run under the installed `zash`; `SCRIPTSH=./zash` or `SCRIPTSH=sh` picks
another shell.

Only making a build needs z/OS. A build is a directory of text, so it can
be copied to Linux and read there with the same program:

```sh
make build/zos-tools/codegen
build/zos-tools/codegen show build/codegen/now pat_match_range
build/zos-tools/codegen show build/codegen/now exec.c:379
build/zos-tools/codegen opt build/codegen/now pat_match_range
build/zos-tools/codegen diff build/codegen/old build/codegen/now lex_word
```

`codegen -h` lists the options.

## What is in a build

`tools/codegen/build.sh` compiles with the Makefile's own release flags and
keeps, for every file, the compiler's listing, its optimisation record
(`-fsave-optimization-record`) and the same code with source lines
(`-S -g1`). Neither the record nor `-g1` changes an instruction; the tool
compares the two and stops if they differ. AMBLIST's map of the program
gives each function its place in it.

The files are compiled one by one, because IBM's listing formatter runs out
of memory on the whole shell. The zash that ships is a unity build
(`src/unity.c`), which also inlines across files. So the reports show the
code within a file, not that inlining, and `bench` compares two builds made
the separate way.

## Reading the reports

- **show** prints the source line, what the compiler said about it, and
  its instructions. `|` marks a loop, one for each level. Loops come from
  the control flow, not from backward branches, so a shared exit block
  does not count as one.
- **opt** lists the calls that were not inlined with the smallest callee
  first. The compiler stops adding up a cost once it is over the limit, so
  its "cost 230, threshold 225" does not mean that it was close.
- **diff** ignores addresses and label numbers. A function is listed only
  if its instructions, its registers or its stack frame changed.
- **bench** puts the times and the storage of both builds above the
  functions the workload enters whose code changed, ranked by entries
  times the change in size. That is where to look first, not a profile:
  loops inside a function and the path taken through it are not counted.
  `changed: none` means a difference in time did not come from zash's own
  code, so look for noise first
  ([measuring-a-change.md](measuring-a-change.md)).

The function entries come from a third build, compiled with
`-finstrument-functions-after-inlining` and a counter in a shared mapping
(`tools/codegen/calls.c`). `calls-run` keeps that mapping open while the
workload runs: z/OS drops what a process wrote to one if the process ends
without `msync()`. Open XL 2.2 has no run-time for its own profile
instrumentation: the link fails on `__llvm_profile_runtime`. The counted
build is never timed.

## Crashes

`DUMP` is a CEEDUMP, or the data set name of a system dump, which
`tools/codegen/ipcs.sh` has IPCS format in batch (it needs ZOAU's
`mvscmdauth`). One crash can leave both:

```sh
_CEE_DMPTARG=$HOME/tmp \
_CEE_RUNOPTS='TRAP(ON),TERMTHDACT(UADUMP),DYNDUMP(HLQ,FORCE,TDUMP)' \
    zash script
```

- The report takes the failing instruction from the PSW. LE's traceback
  puts a failure in a function without a stack frame down to its caller.
- A system dump names the failing function but not its callers; the
  CEEDUMP has those.
- The build has to be the one that crashed. The tool compares the code in
  the dump with the listing and refuses if they differ. An installed zash is
  a unity build and can differ: reproduce the crash with
  `build/codegen/now/zash`, which `make zos-codegen` leaves.
- A system dump of zash is over 100 MB. Delete it (`drm`) when done.