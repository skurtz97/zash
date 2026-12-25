# TODO: ZASHBTCH -- Native MVS Batch Launcher for zash

**Date:** 2026-12-24
**Status:** Planned (not yet implemented)

## Motivation: Why BPXBATCH / BPXBATSL Fall Short for zash

Per IBM *z/OS UNIX System Services Command Reference* (`bpxa500_v3r2`,
Appendix D):

1. **No in-stream `//STDIN DD *`:** `BPXBATCH` only accepts `PATH=` on `STDIN`
   and cannot run inline JCL scripts.
2. **Static JCL DDs are lost:** `BPXBATCH` spawns into a separate address
   space and forbids DDs other than `STDIN`/`STDOUT`/`STDERR`/`STDENV`/
   `STDPARM`. `BPXBATSL` runs a local spawn, but **requires UID 0 for `SH`**
   and rejects sticky-bit/extlink executables -- crippling `zash`'s native
   `< //DD:INDD`, `> //DD:OUTDD`, `//DD:SYS*` globbing, and `test -e //DD:`.
3. **Hardwired to RACF OMVS `PROGRAM` in `SH` mode:** Batch IDs configured
   with `/bin/sh` will not run `zash` via `BPXBATCH SH`, while `PGM` skips
   login setup and shell quoting.
4. **EBCDIC-first & RC * 256:** `BPXBATCH` does not set `_BPXK_AUTOCVT=ON`,
   multiplies exit codes by 256 unless `SHRC`/`PGMRC` is used, and `STDPARM`
   overrides `STDIN`.

## Recommended Design (Option A): Dedicated `ZASHBTCH` PDSE Program Object

Build a small (~25-40 KB) native 64-bit ASCII tool (`tools/zashbatch.c`)
installed into a PDSE as `ZASHBTCH` (`cp -X`), while `zash` itself remains in
zFS / zopen:

- **Same address space, no UID 0:** Uses `__spawn2()` with `SPAWN_MUSTBELOCAL`
  (and `_BPX_SHAREAS=MUST`) + `SPAWN_SETCWD`, so all static JCL DDs (`//INDD`,
  `//OUTDD`, `//SYSUT1`, ...) remain live in the TIOT for `zash`.
- **Upgrades stay in zFS:** Locate `zash` via `STDENV` `ZASH=`, `PATH`,
  `/usr/local/zopen/usr/local/bin/zash`, or `/usr/local/bin/zash`.
- **Clean LE options:** Compile with `#pragma runopts(POSIX(ON),NOEXECOPS)` so
  `/` in `PARM='/u/user/script.sh'` is never eaten as an LE option separator
  (`//CEEOPTS DD *` remains available for LE tuning).
- **Full DD bridging (reusing `src/sys_zos.c` TIOT/JFCB helpers):**
  - `//STDIN`: `DD *`, sequential/PDS/PDSE, `DD DUMMY`, or `PATH=` (EBCDIC ->
    ISO8859-1 pipe for MVS data sets; pass `PATH=` directly).
  - `//STDOUT` & `//STDERR`: `SYSOUT=*`, sequential/PDS/PDSE, `DD DUMMY`, or
    `PATH=` (ISO8859-1 pipe -> EBCDIC records for SYSOUT/MVS data sets).
  - `//STDENV`: `DD *`, MVS data set, or `PATH=` (`KEY=VALUE`, `#` comments,
    auto-seed `HOME`/`LOGNAME`/`USER`/`SHELL` and default `_BPXK_AUTOCVT=ON`).
  - `//STDPARM` + JCL `PARM=` / `PARMDD=`: pass `zash` flags/args without
    clobbering `//STDIN`.
- **Direct MVS step RC:** Child exit code `0..255` maps 1:1 to MVS step RC.

## Open Decisions to Finalize Before Implementation

1. **Login shell by default?** Run `zash -l` by default (like `COZBATCH` and
   `BPXBATCH SH`), with `--nologin` / `ZASH_BATCH_LOGIN=0` opt-out?
2. **Unallocated `STDOUT`/`STDERR`:** Default to `SYSOUT=*` (visible in SDSF)
   or `/dev/null` (like `BPXBATCH`)?
3. **`PARM=` syntax:** Direct `zash` flags/args only, or also support
   `BPXBATCH`-style `SH`/`PGM` prefixes?
4. **Signal/error RC mapping:** Straight `0..255` (`128+sig` on signal), plus
   optional `ABEND` mode for schedulers expecting a user abend?
