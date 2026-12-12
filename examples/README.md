# zash Examples

Practical shell scripts written for **z/OS first** (z/OS UNIX, native MVS
integration, and optional IBM ZOAU workflows), formatted with `zashfmt` and
verified with `zshellcheck -t lint`.

## z/OS-Specific Examples -- No ZOAU Required (19)

| Script | Purpose |
|---|---|
| [zos-alloc-read-dataset.sh](zos-alloc-read-dataset.sh) | Allocate an MVS dataset to a DD with `alloc`, stream via `//DD:`, and `free` on `EXIT` |
| [zos-withdd-read.sh](zos-withdd-read.sh) | Scoped `withdd` block + `$ZOS_SYSNAME`/`$ZOS_SYSPLEX`/`$ZOS_SYSCLONE`/`$ZOS_LPARNAME` |
| [zos-pds-member-inventory.sh](zos-pds-member-inventory.sh) | Check PDS/PDSE catalog existence and required members with `[ -f "//'DSN(MEM)'" ]` |
| [zos-submit-jcl-template.sh](zos-submit-jcl-template.sh) | Render a JCL job from a here-document template and submit via `submit` (or `-n` dry run) |
| [zos-dd-pipeline-transform.sh](zos-dd-pipeline-transform.sh) | Filter and sort an MVS input DD directly into an output DD without temp files |
| [zos-dd-heredoc-to-dataset.sh](zos-dd-heredoc-to-dataset.sh) | Populate an allocated sequential dataset directly from a `zash` here-document |
| [zos-file-tag-audit.sh](zos-file-tag-audit.sh) | Audit z/OS UNIX file CCSID tags (`ls -T`) to find untagged or mixed-encoding files |
| [zos-ascii-ebcdic-convert.sh](zos-ascii-ebcdic-convert.sh) | Convert files between IBM-1047 and ISO8859-1/UTF-8 with `iconv` + `chtag` atomically |
| [zos-ebcdic-shebang-scan.sh](zos-ebcdic-shebang-scan.sh) | Scan `*.sh` scripts for missing shebangs before running under `zash` |
| [zos-parmlib-search.sh](zos-parmlib-search.sh) | Search across PARMLIB/PROCLIB members using `zash` MVS dataset paths |
| [zos-profile-check.sh](zos-profile-check.sh) | Validate `/etc/profile` and `~/.zashrc` with `zash -n` and `zshellcheck` before activating |
| [zos-tmpdir-safe-scratch.sh](zos-tmpdir-safe-scratch.sh) | Run a command with `TMPDIR` under `${TMPDIR:-$HOME/tmp}` instead of filling `/tmp` TFS |
| [zos-rexx-bridge.sh](zos-rexx-bridge.sh) | Invoke TSO commands via `tsocmd` cleanly from `zash` |
| [zos-batch-bpxbatch-wrapper.sh](zos-batch-bpxbatch-wrapper.sh) | Standard `BPXBATCH` / `AOPBATCH` wrapper with timestamps and RC propagation |
| [zos-steplib-runner.sh](zos-steplib-runner.sh) | Run a command with a scoped `STEPLIB` (or `STEPLIB=NONE` for LNKLST/LPA speed) |
| [zos-le-runtime-diag.sh](zos-le-runtime-diag.sh) | Run a C/C++ binary with LE `HEAPCHK`/`HEAPZONES`/`RPTSTG` via `_CEE_RUNOPTS` |
| [zos-zopen-env-check.sh](zos-zopen-env-check.sh) | Verify `_BPXK_AUTOCVT`, `_CEE_RUNOPTS`, `STEPLIB`, and zopen tool availability |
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
| [unix-ci-script-lint.sh](unix-ci-script-lint.sh) | Pre-commit / CI gate running `zashfmt -d` and `zshellcheck -t lint` |

## Verifying All Examples

```sh
zash examples/unix-ci-script-lint.sh examples
```
