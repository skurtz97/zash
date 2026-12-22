# LE run-time options A/B on cbt, 2026-12-22

Question: does baking LE run-time options into zash with `#pragma runopts`
(Gemini's suggestion #2 after the vector-string work) change anything?
Answer: `HEAPPOOLS64(ON)` cuts CPU 5-14% on interpreter-bound benchmarks.
Nothing else measured (tuned cell sizes, `LIBHEAP64`, start-up) moves.

## Method

- Machine: cbt (IBM z16 3932), z/OS 3.2, LE V03 R01.00, Open XL 2.2,
  `-O3 -m64 -march=z15 -mzvector`, the vectorized tree (`src/vector.h`).
- Four binaries from the same source, built with `make zos` and
  `ZOPTFLAGS=... -include ro.h`, where `ro.h` holds one
  `#pragma runopts("...")` line (unity.c is the TU with `main`):

  | label | `#pragma runopts` |
  | --- | --- |
  | base | none |
  | hp | `HEAPPOOLS64(ON)` |
  | hptune | `HEAPPOOLS64(ON,8,,16,,24,,40,,48,,56,,64,,104,,528,,1648,,2080,,4096,)` (RPTSTG's suggested cells) |
  | gemini | hptune plus `LIBHEAP64(2M,1M,FREE)` |

- Each binary checked with `_CEE_RUNOPTS='RPTOPTS(ON)' zash-X -c :`: the
  options show as "Programmer default", so the pragma took effect.
- `BENCH_R=5 sh bench/run.sh` over all four (CPU seconds, lowest of 5),
  then `sh bench/startup.sh` over all four (wall ms per start).
- Scripts: cbt `~/tmp/ro-build.sh`, `~/tmp/ro-bench.sh`; raw output
  `~/tmp/ro-bench.txt`; binaries `~/tmp/ro/zash-{base,hp,hptune,gemini}`.

## Starting point

- RPTOPTS on cbt: every heap option is the IBM-supplied default, and that
  default is `HEAPPOOLS64(OFF)` (LE Programming Reference, ceea300).
- So the `HEAPPOOLS64(OFF)` row in `bench/README.md` ("LE run-time options:
  no measurable effect") set the default again. `ON` had never been
  measured, and those rows measured fork and start-up cost, not the CPU of
  a script body.
- `RPTSTG(ON)` with `HEAPPOOLS64(ON)` on `bench/strings.sh`: about 70,000
  8-byte and 290,000 32-byte cell requests, with at most a handful of cells
  in use at once -- small, short-lived allocations, which is what heap pools
  are for. 64-bit user heap 935 KB used, library heap 1.9 MB (suggested 2M),
  I/O heap 0.

## Results

CPU seconds, lowest of 5:

| benchmark | base | hp | hptune | gemini |
| --- | --- | --- | --- | --- |
| arithcmd | 0.160 | 0.148 | 0.148 | 0.148 |
| case | 0.057 | 0.053 | 0.054 | 0.054 |
| cmdsub | 0.036 | 0.034 | 0.034 | 0.035 |
| dbracket | 0.076 | 0.069 | 0.069 | 0.069 |
| deploy | 0.174 | 0.172 | 0.174 | 0.173 |
| dparen | 0.088 | 0.080 | 0.080 | 0.080 |
| fields | 0.031 | 0.028 | 0.027 | 0.027 |
| functions | 0.058 | 0.056 | 0.056 | 0.057 |
| getopts | 0.029 | 0.025 | 0.025 | 0.025 |
| heredoc | 0.280 | 0.279 | 0.277 | 0.279 |
| jobs | 0.112 | 0.114 | 0.113 | 0.114 |
| loop | 0.122 | 0.116 | 0.116 | 0.116 |
| param | 0.074 | 0.066 | 0.066 | 0.066 |
| pipeline | 0.746 | 0.745 | 0.754 | 0.727 |
| printf | 0.877 | 0.876 | 0.878 | 0.875 |
| readloop | 0.088 | 0.079 | 0.078 | 0.078 |
| recurse | 0.026 | 0.026 | 0.026 | 0.026 |
| redir | 0.189 | 0.190 | 0.189 | 0.189 |
| report | 0.067 | 0.062 | 0.062 | 0.062 |
| spawn | 0.586 | 0.583 | 0.588 | 0.587 |
| strings | 0.101 | 0.087 | 0.087 | 0.087 |
| subshell | 0.003 | 0.003 | 0.002 | 0.002 |
| subst | 0.039 | 0.036 | 0.036 | 0.036 |
| tagging | 0.350 | 0.349 | 0.350 | 0.351 |
| testloop | 0.098 | 0.093 | 0.093 | 0.092 |
| zz-bgcd | 0.113 | 0.115 | 0.114 | 0.115 |
| zz-bgsh | 0.119 | 0.118 | 0.119 | 0.119 |
| zz-bgsub | 0.112 | 0.114 | 0.114 | 0.114 |
| zz-bgtrue | 0.060 | 0.060 | 0.060 | 0.060 |
| zz-fgcd | 0.008 | 0.008 | 0.008 | 0.008 |
| zz-fgsub | 0.001 | 0.001 | 0.001 | 0.001 |
| realistic/build | differs | differs | differs | differs |
| realistic/housekeep | 0.091 | 0.091 | 0.091 | 0.090 |
| realistic/relnotes | 0.122 | 0.122 | 0.122 | 0.123 |
| realistic/settle | 0.185 | 0.160 | 0.160 | 0.160 |
| realistic/spool | 0.084 | 0.083 | 0.083 | 0.083 |

(compat, storage and measure-jobs printed n/a or 0 for every binary.)

Start-up, wall ms per start (`bench/startup.sh`):

| shell | `-c :` | script |
| --- | --- | --- |
| base | 0.95 | 0.96 |
| hp | 0.91 | 0.98 |
| hptune | 0.97 | 0.97 |
| gemini | 0.93 | 0.99 |

## Reading

- `HEAPPOOLS64(ON)` takes 5-14% off every row that spends its time in the
  interpreter: strings -14%, getopts -14%, settle -14%, param -11%,
  readloop -10%, fields -10%, dbracket and dparen -9%, arithcmd -8%,
  report, subst, loop, testloop -5 to -8%.
- Rows dominated by fork/exec, pipes or I/O (pipeline, spawn, printf,
  heredoc, redir, tagging, the zz-* background-job rows) do not move.
- The tuned cell sizes and `LIBHEAP64(2M)` add nothing over plain `ON`.
- Start-up does not move: Gemini's "cuts per-spawn LE initialization
  overhead" does not hold, which agrees with `docs/investigation.md`.
- realistic/build "differs" for all four, base included: unrelated to the
  options, not yet looked at.

## Done

- `src/main.c` sets `#pragma runopts(HEAPPOOLS64(ON))` behind `__MVS__`.
  `_CEE_RUNOPTS` outranks a programmer default, so `make zos-heapcheck`
  (which sets `HEAPPOOLS64(OFF)`) keeps its own setting.
- `bench/README.md` ("LE run-time options") and `DESIGN.md` corrected.

## Other findings from the same session

- Linux (i7-12700K, 2026-12-22): the SIMD scanners make no difference on
  `bench/run.sh`. On long-string stress loops, x86-64-v3 cut field
  splitting of a 32 KB word by 81% and a 2 KB printf format by 34%;
  memchr/strchr-style wrappers gain nothing over glibc. A default `make`
  (`-march=x86-64`) builds the scalar fallback, so Linux packages get none
  of it unless an SSE2 tier or runtime dispatch is added.
- z/OS disassembly (`make zos-dasm`): 12,481 vector instructions (was 846);
  SRST/CLST down to 1/0 (were 325/213); 2,869 XPLINK descriptor calls
  (`basr 7,6`, was 2,995).
- Open XL 2.2 calls every external-linkage function through a descriptor,
  even inside one TU and with `-fvisibility=hidden`; only `static` gets
  `brasl` (tested on cbt). 879 descriptor calls go to zash's own shared
  functions (sb_reserve 300, out_printf 157, sh_warn 152, out_write 69,
  sh_error 44, input_fill 27). They are shared through headers, so making
  them `static` would need a unity-build-only linkage macro; most of these
  sites are error or slow paths.
- `__errno` (299 call sites): the hot write/read loops read errno only
  inside `if (n < 0)`, so the normal path does not call it.
- `tools/dasm.sh` fixed: mvscmd took the relative `build/dasm/...` for a
  data set name (BGYSC0214E); OUTDIR is now made absolute.
- `asmlist` does not know LCBB: 4,379 instructions in `zash.lst` show bare
  register numbers.
- A `nohup ... &` started under zash through `zowe uss issue ssh` died
  with no output when the ssh session closed. Possibly zash ending its
  background jobs on exit; not yet investigated.