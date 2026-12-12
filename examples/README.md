# zash Examples

Practical shell scripts written for **z/OS first** (z/OS UNIX and MVS
integration), formatted with `zashfmt` and verified with `zshellcheck -t lint`.

## z/OS-Specific Examples (16)

| Script | Purpose |
|---|---|
| [zos-alloc-read-dataset.sh](zos-alloc-read-dataset.sh) | Allocate an MVS dataset to a DD with `alloc`, stream via `//DD:`, and `free` on `EXIT` |
| [zos-pds-member-inventory.sh](zos-pds-member-inventory.sh) | Check PDS/PDSE catalog existence and required members with `[ -f "//'DSN(MEM)'" ]` |
| [zos-dataset-exists-and-backup.sh](zos-dataset-exists-and-backup.sh) | Verify an MVS dataset exists and copy it to a timestamped backup dataset |
| [zos-submit-jcl-template.sh](zos-submit-jcl-template.sh) | Render a JCL job from a here-document template and submit via `submit` (or `-n` dry run) |
| [zos-dd-pipeline-transform.sh](zos-dd-pipeline-transform.sh) | Filter and sort an MVS input DD directly into an output DD without temp files |
| [zos-file-tag-audit.sh](zos-file-tag-audit.sh) | Audit z/OS UNIX file CCSID tags (`ls -T`) to find untagged or mixed-encoding files |
| [zos-ascii-ebcdic-convert.sh](zos-ascii-ebcdic-convert.sh) | Convert files between IBM-1047 and ISO8859-1/UTF-8 with `iconv` + `chtag` atomically |
| [zos-parmlib-search.sh](zos-parmlib-search.sh) | Search across PARMLIB/PROCLIB members using `zash` MVS dataset paths |
| [zos-tmpdir-safe-scratch.sh](zos-tmpdir-safe-scratch.sh) | Run a command with `TMPDIR` under `${TMPDIR:-$HOME/tmp}` instead of filling `/tmp` TFS |
| [zos-rexx-bridge.sh](zos-rexx-bridge.sh) | Invoke TSO commands via `tsocmd` cleanly from `zash` |
| [zos-batch-bpxbatch-wrapper.sh](zos-batch-bpxbatch-wrapper.sh) | Standard `BPXBATCH` / `AOPBATCH` wrapper with timestamps and RC propagation |
| [zos-steplib-runner.sh](zos-steplib-runner.sh) | Run a command with a scoped `STEPLIB` (or `STEPLIB=NONE` for LNKLST/LPA speed) |
| [zos-le-runtime-diag.sh](zos-le-runtime-diag.sh) | Run a C/C++ binary with LE `HEAPCHK`/`HEAPZONES`/`RPTSTG` via `_CEE_RUNOPTS` |
| [zos-zopen-env-check.sh](zos-zopen-env-check.sh) | Verify `_BPXK_AUTOCVT`, `_CEE_RUNOPTS`, `STEPLIB`, and zopen tool availability |
| [zos-jcl-return-code-gate.sh](zos-jcl-return-code-gate.sh) | Map UNIX exit codes to mainframe JCL condition codes (`0`/`4`/`8`/`12`) |
| [zos-smf-log-rotate.sh](zos-smf-log-rotate.sh) | Rotate and compress z/OS UNIX application logs with bounded retention |

## z/OS UNIX / POSIX Examples (6)

| Script | Purpose |
|---|---|
| [unix-safe-deploy.sh](unix-safe-deploy.sh) | Atomic file deployment with timestamped backup and explicit permissions |
| [unix-log-triage.sh](unix-log-triage.sh) | Summarize `ERROR`/`WARN` counts and top messages with POSIX `grep`/`sort`/`uniq` |
| [unix-csv-report.sh](unix-csv-report.sh) | Parse CSV safely with `while IFS=, read -r` |
| [unix-parallel-jobs.sh](unix-parallel-jobs.sh) | Bounded-concurrency job runner using background jobs and `wait` |
| [unix-dir-checksum-verify.sh](unix-dir-checksum-verify.sh) | Create and verify portable `cksum` manifests for release trees |
| [unix-ci-script-lint.sh](unix-ci-script-lint.sh) | Pre-commit / CI gate running `zashfmt -d` and `zshellcheck -t lint` |

## Verifying All Examples

```sh
zash examples/unix-ci-script-lint.sh examples
```
