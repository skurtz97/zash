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

- `lua build.lua zash` takes about 15 s on z/OS 3.1. A second tree for an older
  commit is a `git worktree add --detach`; remove it with
  `git worktree remove --force` when done.
- A command over ssh gets no login profile: set `PATH` (IBM's `/bin`
  first, then where `ibm-clang` and the zopen tools are),
  `_BPXK_AUTOCVT=ON` and `TMPDIR` in the command itself.
- Anything longer than a minute runs detached with `nohup`, output to a
  file, and is checked with a later ssh. A dropped connection then
  costs nothing.
- zopen's Git converts and tags what it checks out as `.gitattributes`
  says, after a clone, a pull or `git worktree add` alike: ISO8859-1,
  which IBM's sh reads under `_BPXK_AUTOCVT=ON`. No `chtag` is needed
  (checked with Git 2.56.1, 2026-12-18). A file copied there with `scp`
  arrives untagged and does need `chtag -tc ISO8859-1`.
- The few files `.gitattributes` leaves in UTF-8 are tagged UTF-8, which
  `_BPXK_AUTOCVT=ON` does not convert. `git config --global
  core.utf8ccsid 819` before cloning, as zopen's porting guide has it,
  tags them ISO8859-1 as well.
- A change to a file's encoding in `.gitattributes` does not reach a
  checkout that already has the file: `rm` it and `git checkout -- ` it.
