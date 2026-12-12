# Working on z/OS from Linux

What worked, and what cost time, driving a z/OS development system from
a Linux checkout with Zowe CLI 8 and ssh. Written 2026-12-12.

## Which tool for what

| Job | Use | Why |
| --- | --- | --- |
| Put a file in a PDS member | `zowe zos-files upload file-to-data-set file "HLQ.LIB(MEM)"` | converts to EBCDIC and fills fixed records |
| Read a member back | `zowe zos-files view data-set` or `download data-set -f file` | trailing blanks come back stripped |
| Data set attributes | `zowe zos-files list data-set DSN -a --rfj` | `recfm`, `lrecl`, `dsorg` as JSON |
| Find and cancel jobs | `zowe zos-jobs list jobs --owner USER` and `delete job JOBID` | |
| Run shell commands, build, benchmark | plain `ssh -o BatchMode=yes` | clean output, exit status |
| Check many UNIX paths | one `ssh` running `ls -ld` | seconds, not minutes |

## What cost time

- `zowe zos-ssh issue command` runs the command through an interactive
  shell: the output holds every keystroke echoed with line-editing
  escape sequences, and the status is hard to get. For anything a
  script reads, plain `ssh` with the same key is better.
- One `zowe zos-files list uss-files` per path starts Node and makes a
  REST call each time, and a directory with many entries is slow to
  list. Fourteen paths took over three minutes; one ssh running
  `ls -ld` on all of them took a few seconds.
- An upload to a member that is open in ISPF edit fails, even when the
  member does not exist yet:

  ```
  ISGENQ obtain for SPFEDIT/HLQ.EXEC  MEMBER failed: RC/REASON=0x40404
  ```

  ISPF holds the `SPFEDIT` enqueue for the member while it is in edit.
  Leave the edit (`CANCEL`), or as a last resort end the TSO session:
  `zowe zos-jobs list jobs --owner USER` shows it as the active `TSU`
  job, and `zowe zos-jobs delete job TSUnnnnn` cancels and purges it,
  losing whatever was unsaved.

## Building and running on z/OS

- `make zash` takes about 15 s on z/OS 3.1. A second tree for an older
  commit is a `git worktree add --detach`; remove it with
  `git worktree remove --force` when done.
- A command over ssh gets no login profile: set `PATH` (IBM's `/bin`
  first, then where `ibm-clang` and the zopen tools are),
  `_BPXK_AUTOCVT=ON` and `TMPDIR` in the command itself.
- Anything longer than a minute runs detached with `nohup`, output to a
  file, and is checked with a later ssh. A dropped connection then
  costs nothing.
- `git` tags files it writes as UTF-8; IBM's sh cannot read them.
  `chtag -tc ISO8859-1` on shell scripts before running them with
  anything but zash.
