# MVS Data Set & DD Redirection and CSI Completion Design

This note records the design, trade-offs, Unix-vs-MVS semantic gaps, and open
work for:

1. **CSI Tab completion** (Catalog Address Space safety and `ls`-style paging),
2. **MVS data set and DD redirection** (`< "//'DSN'"`, `> "//'DSN(MEM)'"`,
   `>> "//'DSN'"`, `< //DD:NAME`, `> //DD:NAME`), and
3. **Dynamic allocation for data sets created by redirection (`BPXWDYN` / SVC 99)**.

Everything here respects zash's primary constraint: **zero measurable cost on
the normal UNIX shell hot path**, where zash beats `/bin/sh`, `bash`, and
`zsh`.

---

## 1. CSI Tab Completion: CAS Safety and UX

### Why the old one-level-at-a-time model hurt CAS

An MVS ICF catalog is a flat VSAM KSDS B-tree keyed by the full 44-byte data
set name, not a hierarchical directory tree. Collapsing CSI results to one
qualifier at a time (`//'SYS1.MA` -> `//'SYS1.MACROS.`) threw away the deeper
names Catalog Management had already scanned, forcing the user to press Tab
repeatedly and issue two CSI calls (`%s*` and `%s*.**`) at every qualifier
level.

### Current design

- **One CSI call per search** (`CSI_MAX_CALLS = 1` in `src/mvsfmt.c`): never
  loop on `CSIRESUM == 'Y'`.
- **Zero requested field names** (`CSINUMEN = 0`, valid per *z/OS DFSMS
  Managing Catalogs*, Ch. 11, p. 210): Catalog Management returns 50-byte
  name-only records without touching VOLSER/VVDS data.
- **Single catalog** (`CSIS1CAT = 'Y'`): never falls through from a user
  catalog to the master catalog.
- **No generic HLQ**: `hlq_ok()` requires a complete first qualifier followed
  by `.` (e.g. `//'SKURTZ.`) before calling `IGGCSI00`.
- **Single 8 KB work area** (`CSI_WORK = 8192` in `src/sys_zos.c`),
  allocated with `__malloc31()` for the call and freed before returning:
  holds up to 162 full data set names in one CAS trip (`(8192 - 14 - 50) / 50`)
  -- well below 32 KB/64 KB -- with zero persistent 31-bit storage held between
  searches.
- **CAS rate-limit & short-lived cache**: `sys_catalog_list()` keeps live
  `IGGCSI00` calls at least 150 ms apart (monotonic clock; a search that
  comes sooner waits out the remainder rather than failing), and `complete.c`
  caches the last CSI query for 5 seconds so repeated Tab presses or narrowing
  a non-truncated prefix answer from memory with **zero** extra CAS calls.
- **Single filter key & closest-to-pattern sorting**: `HLQ.**`, `HLQ.PRE*.**`,
  or `HLQ.EIGHTCHR.**` (and user-supplied `*`/`%` wildcards without forming
  invalid `**`). Returned full data set names are sorted closest to the user's
  pattern first: exact match, fewest qualifiers, shortest name, then
  alphabetical.
- **`ls`-style column-major paging**: candidates are displayed top-to-bottom,
  then left-to-right across the terminal. When the listing exceeds one screen,
  `edit_builtin.c` caches the already-fetched `completion` list so repeated
  Tab presses page through it with **zero additional CSI calls**. Any non-Tab
  key or exiting `edit_readline()` frees the cache immediately. If `CSIRESUM`
  was `'Y'`, the footer shows `162+` and prompts the user to narrow the prefix.

### AMODE 31 invocation from AMODE 64

Under `-m64`, LE `fetch()` cannot load AMODE 31 MVS modules (`IGGCSI00`,
`BPXWDY2`). `src/zos_os31.s` (`ZASHOS31`) switches to AMODE 31, `LOAD`s the
module once (caching the EPA in 64-bit static storage), invokes it with a
31-bit parameter list and save area below 2 GB, and switches back to AMODE 64
(including on the `LOAD` `ERRET` path).

---

## 2. MVS Data Set & DD Redirection

### The fundamental impedance mismatch

On z/OS UNIX:

- `open(2)` only opens z/OS UNIX filesystem paths (zFS/HFS/`/dev/...`). It does
  not understand `//'DSN'`, `//'DSN(MEM)'`, or `//DD:NAME`.
- Only the XL C/C++ stdio library `fopen(3)` understands MVS paths. Its
  `FILE *` cannot be passed to `spawn()` as the command's descriptor (and for
  sequential data sets `fileno(f) == -1`).
- Shell redirections must produce a real POSIX `int fd` that can be `dup2()`'d
  onto descriptors `0..9` and passed in `spawn()`'s `fd_map` to any external
  UNIX utility (`cat`, `grep`, `wc`, `sed`, `awk`), builtin (`read`, `echo`,
  `printf`), or compound command.

### Hot-path isolation

- In `src/redir.c` (`resolve()`), normal UNIX paths execute only:
  ```c
  if (MVS_PATH(target))
  ```
  On z/OS the macro checks the two leading bytes before calling
  `sys_is_mvs_path()`. Every relative path and every normal `/...` path fails
  on byte 0 or byte 1 with zero function calls and zero allocations.
- `redirsave.outs` and `fdplan.outs` are empty (`v == nullptr`, `n == 0`) for
  all UNIX redirections; `redir_pop()`, `plan_finish()`, and `run_external()`
  check `outs.n` in one branch.

### Staged descriptor bridge (implemented)

#### Input (`< "//'DSN'"`, `< "//'DSN(MEM)'"`, `< //DD:NAME`)

1. `sys_mvs_open_in()` opens `fopen(path, "r")`. A VSAM cluster that needs
   record mode is reopened with `rb,type=record`, and each record becomes one
   newline-terminated line.
2. **Pipe fast path**: if the entire data set is <= 512 bytes (guaranteed <=
   `PIPE_BUF`), it writes the bytes into `sys_pipe(p)`, closes `p[1]` and
   `FILE *`, and returns `p[0]` -- zero temp files.
3. **Temp-file path**: for larger data sets, it spills to an unlinked temp file
   in `$TMPDIR` (fallback `/tmp`), tagged ISO8859-1 text via `sys_tmp_tag()`,
   closes `FILE *`, rewinds to offset 0, and returns the fd.
4. **ENQ benefit**: `fclose(f)` runs *before* the command starts, so the MVS
   `SHR` ENQ is never held across a stalled pipeline or suspended job.

#### Output (`>`, `>|`, `>>` to `//'DSN'`, `//'DSN(MEM)'`, `//DD:NAME`)

1. `sys_mvs_open_out()` checks basic syntax, enforces `set -C` (`noclobber`)
   by probing `fopen(path, "r")` when `>` (not `>|`) is used, creates an
   unlinked ISO8859-1-tagged temp file `tfd`, returns a duplicate `wfd` for the
   command to write to, and keeps `tfd` + target path in an opaque handle.
2. The command (builtin, compound command, or `spawn()`ed child) writes freely
   to `wfd` as a normal POSIX descriptor.
3. Commit (`sys_mvs_close_out(h, true)`):
   - **Builtins & compound commands**: `redir_pop()` flushes `out1`, restores
     fds, then commits.
   - **Foreground external commands & pipelines**: `run_external()` commits
     foreground commands after waiting; pipeline stages and command
     substitutions hand their staged handles back to the parent shell so
     `pipe_finish()` / `cmdsub_collect()` commit in the shell's own address
     space (where `alloc` DDs live) with **zero extra forks**.
   - **Background commands (`&`)**: `run_external()` forks a small waiter
     (`fork_shell()`) ONLY when `async && plan.outs.n && !mvs`, so the
     waiter commits after the background child exits.
   - On commit, `tfd` is rewound and streamed into `fopen(path, "a")` (for
     `>>`) or `fopen(path, "w,recfm=*")` (for `>` / `>|`, preserving existing
     RECFM/LRECL/BLKSIZE on DASD, falling back to `"w"` for new data sets or
     DDs). VSAM KSDS/AIX output falls back to record mode, with each
     newline-delimited line written as one record.
   - On redirection failure (`redir_push` fail path or `spawn` failure),
     `commit = false` discards the staging file without touching the data set.

#### Bonus: DD redirection across address spaces

Because **the shell itself** performs `fopen("//DD:NAME", ...)` in its own
address space (where `alloc dd(name) ...` created the DD) and hands the child
a POSIX fd, `cmd < //DD:NAME` and `cmd > //DD:NAME` work even when
`_BPX_SHAREAS=NO` or when the child runs in a separate address space.

---

## 3. Unix Semantics vs MVS Semantics (Open Work for Future Contributors)

Data set redirection is a large topic. The staged bridge handles the common
text-stream cases cleanly, while the following areas remain open for future
design:

### 3.1 Dynamic allocation for new data sets (`BPXWDYN` / SVC 99)

- Currently, redirecting `> "//'HLQ.NEW.SEQ'"` relies on `fopen(..., "w")`
  defaults (which vary by SMS ACS routines and LE runtime defaults, typically
  `VB`/`LRECL=1028` or site default).
- For predictable creation, a future enhancement could honor a shell variable
  (e.g. `ZASH_MVS_ALLOC` or per-redirect attributes) and pre-allocate via
  `sys_dynalloc()` (`BPXWDY2`) before opening, supporting `DATACLAS`,
  `STORCLAS`, `MGMTCLAS`, `RECFM`, `LRECL`, `BLKSIZE`, `SPACE`, `TRACKS`/
  `CYLINDERS`, and `DSNTYPE=LIBRARY`.
- Recommendation: keep dynamic allocation explicit (`alloc` builtin) or
  opt-in via a shell variable rather than inventing non-POSIX redirection
  syntax.

### 3.2 Record formats (`RECFM`), `LRECL`, and trailing blanks

- **`RECFM=FB`** (e.g. `LRECL=80`): text `fopen(..., "r")` preserves trailing
  blanks on fixed records; writing a line longer than `LRECL` wraps or
  truncates depending on LE `fopen` options. Users piping between UNIX tools
  and `FB/80` PDS members often want trailing-blank stripping on read, or
  strict truncation checks on write.
- **`RECFM=VB`**: maximum payload per line is `LRECL - 4` (4-byte RDW).
- **Binary mode**: `_TAG_REDIR_IN=BIN` / `_TAG_REDIR_OUT=BIN` currently govern
  UNIX file tags. Extending them (or a `type=record` / `"rb"`/`"wb"` mode) to
  MVS redirections would allow binary streams (e.g. XMIT, PAX, or load
  modules) without newline translation or EBCDIC/ASCII conversion.

### 3.3 Character set conversion

- The staging file is tagged `ISO8859-1` text via `sys_tmp_tag()`, so both
  EBCDIC utilities (`/bin/cat`, `/bin/sed`) and ASCII utilities (`zash`
  builtins, zopen tools) read and write it in their own character set
  with no conversion step in between.
- **Verified on z/OS 3.1 (2026-11-30)**: under `-fzos-le-char-mode=ascii`,
  `fopen("//'DSN'", "r")` and `fopen("//'DSN'", "w")` still speak raw
  IBM-1047 with `0x15` as the record delimiter. `sys_mvs_open_in()` therefore
  converts with `mvs_from_ebcdic()` after `fread()`, and `sys_mvs_close_out()`
  converts with `mvs_to_ebcdic()` before `fwrite()`. With `ZASH_DSN_CODESET`
  set, tables built with `iconv()` for that code set take their place
  ([tagging.md](tagging.md), "Data sets").

### 3.4 Serialization (`ENQ` / `SPFEDIT`) and PDS safety

- `fopen("//'PDS(MEM)'", "w")` allocates the PDS with `DISP=SHR` (or `OLD`
  depending on LE options) and updates the directory via STOW on `fclose()`.
- Writing two members of the same PDS concurrently from background jobs can
  corrupt a classic PDS (PDSEs serialize member updates natively). A future
  version could acquire ISPF-compatible `SPFEDIT` ENQ or warn on classic PDS
  concurrent writes.

### 3.5 Streaming large data sets

- Staging through `$TMPDIR` works well for KB-to-tens-of-MB data sets and
  releases MVS ENQs immediately.
- For multi-hundred-MB or multi-GB sequential data sets (e.g. SMF dumps),
  staging duplicates the data in `$TMPDIR`. A future streaming mode could
  attach a pipe to a lightweight worker thread (`pthread`) or forked pump that
  streams directly between the pipe and `fopen()`, trading ENQ duration for
  zero temp disk space.

### 3.6 Unsupported / deferred redirection forms

- `<> "//'DSN'"` (`R_RDWR`): currently returns `ENOTSUP`. Random-access
  read/write does not map cleanly to sequential QSAM/BSAM streams.
- `exec > "//'DSN'"` (`redir_pop(keep=true)`): currently warns and discards
  because `exec` replaces the shell's descriptor for the remainder of the
  process lifetime; supporting it would require an `atexit` / `shell_exit`
  commit hook.
- Relative GDG names (`//'HLQ.GDG(+1)'`) and tape data sets are not yet
  tested. VSAM record-mode reads are not emulated by the Linux simulator;
  `tests/zos/mvs-records.sh` is the native contract test for record framing,
  oversize rejection, zero-length records, and open errno. It uses
  `tests/tools/mvs-record-helper.c` (built on z/OS as
  `build/helpers/mvs-record-helper`) to load fixtures, report physical record
  lengths, and check descriptor bytes directly so external `/bin/cat` output
  tags cannot reconvert the evidence. An optional `ZASH_TEST_VOLSER` is
  validated as a 1-6 character uppercase volume serial and passed as
  `VOLUMES(...)` to `DEFINE CLUSTER`.

  **Verified on z/OS 3.1 (`cbt`, 2026-12-31)** with VOLSER `CBTU02`:
  direct `sys_mvs_open_in()` on A/B/C returned `410a420a430a`; the focused
  test passed 1/0/0 and the full `./build.sh check` passed 320/2/0. Declared
  max 65537 with A/B/C gave `bytes=6 hex=410a420a430a match=yes`; the
  65536-byte tail gave `bytes=65539 nonf=3 match=yes`; 65537 and 70000 failed
  status 2 with empty output and the diagnostic `record exceeds 65536 bytes`;
  a record ending in EBCDIC `X'15'` framed as `410a0a420a`; missing input
  failed status 2 on both runs with byte-identical stderr, one line naming the
  DSN.

  Limits: the ZERO text fixture on `cbt` physically holds lengths `1,1,4`
  (the middle record is an `X'40'` blank, decoded to `0x20`), not `1,0,4` as
  the manual describes for variable text with `_EDC_ZERO_RECLEN=Y`
  (`z/OS XL C/C++ Programming Guide`,
  `c-xl-programming-guide-cbcpx01_v3r2.txt:2744-2763`, `:4920-4947`). The
  test passes zero-tail only for lengths `1,0,4`; otherwise it prints
  `zero-tail: unverified status=0 physical=1,1,4 out=410a200a5441494c0a`.
  An empty cluster fails to open with EDC5041I and
  status 2, so the test reports `fallback-empty: status=2 outbytes=0 lines=1
  fallback=unverified` and does not prove the fallback/final-`fldata()` path.
  Native heap/leak gates: `./build.sh zos-heapcheck` passed 318/2/0 under
  HEAPCHK (skip list) and 320/2/0 under HEAPZONES; `./build.sh zos-leakcheck`
  passed 319/2/0 (13808 reports in `build/leaks`).
