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
| [security-tests.md](security-tests.md) | What the security tests cover, and what #129 removed |
| [login-shell.md](login-shell.md) | zash as a z/OS login shell: RACF `PROGRAM` against a profile switch |
| [zos-workflow.md](zos-workflow.md) | Working on a z/OS system from Linux: Zowe, ssh, ISPF, TSO |
| [simd.md](simd.md) | SIMD and vectorization architecture: z15 minimum/ceiling, outlining metrics, and `zos-dasmcheck` |
| [esbmc.md](esbmc.md) | Formal verification with ESBMC: 59 proofs across 12 modules, tutorial, and next steps |
| [bpx4-callable-services.md](bpx4-callable-services.md) | Evaluation of `clone` (`BPX4CLN`) and audit of non-authorized `BPX4*` callable services vs LE C |
| [dasm-analysis-2026-12-23.md](dasm-analysis-2026-12-23.md) | z/OS z15 ASMDASM disassembly analysis and before/after outlining metrics |
| [goals-2026-12-23.md](goals-2026-12-23.md) | 2026-12-23 audit, test, SIMD, and ESBMC goals (completed in v0.8.6) |
| [review-2026-11-27.md](review-2026-11-27.md) | Code review of 2026-11-27 |
| [notes/](notes/) | Smaller or less settled write-ups (see below) |

## docs/ or docs/notes/

`docs/` is for what someone else should be able to read in a year.
`docs/notes/` is for smaller documents, or ones we are not yet sure
about: a measurement that has not been acted on, a finding still to be
confirmed, a to-do list. It is committed like the rest of `docs/`, so a
note survives a lost session. Each note still gives its date and method.
When a note turns out to matter, rewrite it here and delete the note.

Files here are plain ASCII (`--` for a dash), because a z/OS checkout
tags them ISO8859-1 and IBM tools read any other byte as garbage
(#132).
