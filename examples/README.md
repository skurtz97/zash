# zash Examples

Practical shell scripts written for **z/OS first** (native MVS dataset and DD
integration, lazy `$ZOS_*` control-block variables, zero-fork `tag`/`alloc`/
`withdd`/`steplib` builtins, modern `[[ =~ ]]`/`pipefail`/`(( ))` scripting,
and optional IBM ZOAU workflows), formatted with `zashfmt` and verified with
`zashcheck -t lint`.

## Key zash Capabilities Demonstrated Over `/bin/sh`

- **Native MVS dataset & DD paths:** `< "//'DSN'"`, `> "//'PDS(MEM)'"`,
  `>| //DD:NAME` (`set -C` noclobber), `ZASH_DSN_CODESET` (`IBM-037`/`IBM-1047`).
- **MVS globbing & catalog tests:** `//'HLQ.PAT*'`, `//'PDS(MEM*)'`, `//DD:SYS*`,
  zero-HSM-recall `[ -e "//'DSN'" ]`, `[ -d ]` (PDS/PDSE), `[ -f ]`/`[ -s ]`.
- **Zero-fork z/OS builtins:** `alloc -v`/`-q`/`-p`, `free`, scoped `withdd`,
  `tag -p`/`-q`/`-t`/`-b`/`-r`/`-u fd`, `steplib -c` / `steplib VAL -- cmd`.
- **Lazy `$ZOS_*` dynamic variables:** 19 control-block & `BPXPRMxx` variables
  (`$ZOS_SYSNAME`, `$ZOS_SYSPLEX`, `$ZOS_IPLVOL`, `$ZOS_JOBID`, `$ZOS_BPXPRM`,
  `$ZOS_MAXPROCSYS`, ...) read on demand with zero startup cost.
- **Mainframe & modern shell options:** `set -o shareas`, `set -o jobnames`,
  `set -o msgid`, `set -o pipefail`, built-in `time` keyword, `ulimit -M`,
  `[[ ... =~ ... ]]`, `(( ... ))`, and `local`.

## z/OS-Specific Examples -- No ZOAU Required (23)

| Script | Purpose |
|---|---|
| [zos-catalog-explorer.sh](zos-catalog-explorer.sh) | Pure-`zash` ICF catalog & PDS/PDSE browser via `//'HLQ.PAT*'` and `//'PDS(*)'` globbing + `-e`/`-d`/`-f` |
| [zos-sysinfo-dashboard.sh](zos-sysinfo-dashboard.sh) | Zero-fork LPAR, job, `BPXPRMxx`, `MEMLIMIT`, `steplib -c`, and `//DD:*` TIOT dashboard |
| [zos-codeset-dataset-sync.sh](zos-codeset-dataset-sync.sh) | Bidirectional PDS/PDSE <-> UNIX sync with `ZASH_DSN_CODESET`, `[[ =~ ]]`, `set -C`/`>|`, and `tag` |
| [zos-jobnames-pipeline-bench.sh](zos-jobnames-pipeline-bench.sh) | Showcase `shareas`, `jobnames`, `msgid`, `pipefail`, `time` keyword, `local`, `(( ))`, and `[[ =~ ]]` |
| [zos-alloc-read-dataset.sh](zos-alloc-read-dataset.sh) | Auto-named `alloc -v`, `alloc -q`/`-p`, `[[ -s //DD: ]]`, `ZASH_DSN_CODESET`, and `free` on `EXIT` |
| [zos-withdd-read.sh](zos-withdd-read.sh) | Multi-DD `withdd` block, `//DD:*` TIOT globbing, `alloc -p`, and `$ZOS_*` control-block identity |
| [zos-pds-member-inventory.sh](zos-pds-member-inventory.sh) | Catalog `-e`/`-d`/`-f`/`-s` checks and `-g PATTERN` PDS member globbing with line counts |
| [zos-parmlib-search.sh](zos-parmlib-search.sh) | Search PARMLIB/PROCLIB via explicit specs or `-p PDS GLOB` member globbing + `-E` `[[ =~ ]]` regex |
| [zos-dd-pipeline-transform.sh](zos-dd-pipeline-transform.sh) | Multi-DD `withdd` pipeline transform with `shareas`, `pipefail`, `set -C`/`>|`, and `time` |
| [zos-dd-heredoc-to-dataset.sh](zos-dd-heredoc-to-dataset.sh) | Populate a sequential dataset via `alloc -v` + `set -C` (`-f`/`-a`) stamped with `$ZOS_*` metadata |
| [zos-file-tag-audit.sh](zos-file-tag-audit.sh) | Audit CCSID tags via zero-fork `tag` builtin (fallback `ls -T`), with `--fix-ascii` and `--summary` |
| [zos-ascii-ebcdic-convert.sh](zos-ascii-ebcdic-convert.sh) | Convert IBM-1047 <-> ISO8859-1/UTF-8 with zero-fork `tag` (`-q` skip, `-u 3` verify) and atomic swap |
| [zos-steplib-runner.sh](zos-steplib-runner.sh) | Catalog-verify `STEPLIB` (`steplib -c`) or scope `STEPLIB` per command via `steplib VAL -- cmd` |
| [zos-zopen-env-check.sh](zos-zopen-env-check.sh) | Inspect `$ZOS_*` / `BPXPRMxx` limits, `ulimit -M`, `steplib -c`, `_BPXK_AUTOCVT`, and zopen tools |
| [zos-batch-bpxbatch-wrapper.sh](zos-batch-bpxbatch-wrapper.sh) | Batch wrapper with `pipefail`, `msgid` (`ZSHnnnnE`), `jobnames`, `$ZOS_*` job banners, and RC propagation |
| [zos-submit-jcl-template.sh](zos-submit-jcl-template.sh) | Render a JCL job from a here-document template and submit via `submit` (or `-n` dry run) |
| [zos-ebcdic-shebang-scan.sh](zos-ebcdic-shebang-scan.sh) | Scan `*.sh` scripts for missing shebangs before running under `zash` |
| [zos-profile-check.sh](zos-profile-check.sh) | Validate `/etc/profile` and `~/.zashrc` with `zash -n` and `zashcheck` before activating |
| [zos-tmpdir-safe-scratch.sh](zos-tmpdir-safe-scratch.sh) | Run a command with `TMPDIR` under `${TMPDIR:-$HOME/tmp}` instead of filling `/tmp` TFS |
| [zos-rexx-bridge.sh](zos-rexx-bridge.sh) | Invoke TSO commands via `tsocmd` cleanly from `zash` |
| [zos-le-runtime-diag.sh](zos-le-runtime-diag.sh) | Run a C/C++ binary with LE `HEAPCHK`/`HEAPZONES`/`RPTSTG` via `_CEE_RUNOPTS` |
| [zos-jcl-return-code-gate.sh](zos-jcl-return-code-gate.sh) | Map UNIX exit codes to mainframe JCL condition codes (`0`/`4`/`8`/`12`) |
| [zos-smf-log-rotate.sh](zos-smf-log-rotate.sh) | Rotate and compress z/OS UNIX application logs with bounded retention |

## z/OS + IBM ZOAU Examples (5)

These scripts combine `zash` with IBM Z Open Automation Utilities (`dcp`, `dls`,
`dgrep`, `ddiff`, `jsub`, `jls`, `pjdd`, `opercmd`) and are excluded from the
normal `zash` test suite.

| Script | Purpose |
|---|---|
| [zos-zoau-dataset-backup.sh](zos-zoau-dataset-backup.sh) | Verify catalog existence with `[ -e "//'DSN'" ]` and back up via `dcp` preserving DCB |
| [zos-zoau-job-submit-and-wait.sh](zos-zoau-job-submit-and-wait.sh) | Submit JCL with `jsub`, poll `jls` until completion, print `JESMSGLG` via `pjdd`, gate RC |
| [zos-zoau-pds-grep-and-diff.sh](zos-zoau-pds-grep-and-diff.sh) | Pre-check catalog existence with `zash` and run `dgrep` or `ddiff` on PDS/PDSEs |
| [zos-zoau-dataset-space-report.sh](zos-zoau-dataset-space-report.sh) | Format `dls -s` output into a clean used-vs-allocated dataset space report |
| [zos-zoau-oper-cmd-audit.sh](zos-zoau-oper-cmd-audit.sh) | Capture read-only operator displays (`D IPLINFO`, `D PARMLIB`, `D PROG,LNKLST`) via `opercmd` |

## z/OS UNIX / POSIX Examples (7)

| Script | Purpose |
|---|---|
| [unix-safe-deploy.sh](unix-safe-deploy.sh) | Atomic file deployment with timestamped backup and explicit permissions |
| [unix-log-triage.sh](unix-log-triage.sh) | Summarize `ERROR`/`WARN` counts and top messages with POSIX `grep`/`sort`/`uniq` |
| [unix-csv-report.sh](unix-csv-report.sh) | Parse CSV safely with `while IFS=, read -r` |
| [unix-parallel-jobs.sh](unix-parallel-jobs.sh) | Bounded-concurrency job runner using background jobs and `wait` |
| [unix-retry-backoff.sh](unix-retry-backoff.sh) | Exponential-backoff retry wrapper in pure POSIX shell |
| [unix-dir-checksum-verify.sh](unix-dir-checksum-verify.sh) | Create and verify portable `cksum` manifests for release trees |
| [unix-ci-script-lint.sh](unix-ci-script-lint.sh) | Pre-commit / CI gate running `zashfmt -d` and `zashcheck -t lint` |

## Verifying All Examples

```sh
zash examples/unix-ci-script-lint.sh examples
```
