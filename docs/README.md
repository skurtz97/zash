# docs

Write-ups that stay: designs, investigations, procedures and the
lessons behind them. Each one says what was measured or decided, how,
and on what date, so a later reader can tell whether it still holds.

| File | What it is |
| --- | --- |
| [investigation.md](investigation.md) | Probes behind the numbers in `bench/README.md` |
| [tagging.md](tagging.md) | File tags and character sets on z/OS: what zash promises, and the test for each promise |
| [mvs-redirection.md](mvs-redirection.md) | MVS data set and DD redirection, CSI completion |
| [measuring-a-change.md](measuring-a-change.md) | How to tell whether a change made zash slower, and the 2026-12-11 run |
| [codegen.md](codegen.md) | What the compiler made of zash: code, missed optimisations, a change's effect, the line a crash came from |
| [security-tests.md](security-tests.md) | What the security tests cover, and what #129 removed |
| [login-shell.md](login-shell.md) | zash as a z/OS login shell: RACF `PROGRAM` against a profile switch |
| [zos-workflow.md](zos-workflow.md) | Working on a z/OS system from Linux: Zowe, ssh, ISPF, TSO |
| [review-2026-11-27.md](review-2026-11-27.md) | Code review of 2026-11-27 |
| `zash-spec.*`, `spec-pdf.sh` | The specification and its generator |
| `celq-lpa.jcl`, `celq-lpa.rexx` | Putting the 64-bit C run-time in the LPA |

## docs/ or notes/

`docs/` is for what someone else should be able to read in a year. A
scratch file, a to-do list, raw benchmark output or a half-finished
thought goes in `notes/` at the top of the tree instead: it is in
`.gitignore`, so nothing there is committed by accident. When a note
turns out to matter, rewrite it here with its date and method.

Files here are plain ASCII (`--` for a dash), because a z/OS checkout
tags them ISO8859-1 and IBM tools read any other byte as garbage
(#132).
