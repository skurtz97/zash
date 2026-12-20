# Measuring a change

How to tell whether zash got slower, learned while re-measuring the
README and website tables on 2026-12-11. `bench/README.md` says how the
harness works; this is about using it to compare two versions.

## Compare builds, not days

Run the old build next to the new one, in the same session, on the
same machine. Never compare a new run against a published table.

The z/OS LPAR moves by more than any change worth finding. The
2026-12-07 build (`ff47ac8`), measured again on 2026-12-11, read:

| row | table of 2026-12-07 | same build, 2026-12-11 |
| --- | --- | --- |
| `printf` | 1.076 s | 0.857 s |
| redirections | 0.255 s | 0.187 s |
| here-documents | 0.304 s | 0.293 s |

Same binary, same scripts: 20% on `printf` came from the machine. A 2%
regression is invisible against that unless both builds run together.

`run.sh` takes `shell=label`, so two zash builds can sit in one table:

```sh
git worktree add --detach ~/tmp/zash-old <old-commit>
(cd ~/tmp/zash-old && make zash)
make zash
sh bench/run.sh "$PWD/zash=zash-new" ~/tmp/zash-old/zash=zash-old \
    /bin/sh bash zsh oksh
sh bench/startup.sh "$PWD/zash" ~/tmp/zash-old/zash /bin/sh zsh oksh bash
```

`startup.sh` has no labels: it prints the program's base name, so both
builds come out as `zash`, in the order given.

## Confirm a small difference

A row that differs by a few percent in one run needs repeating before
it means anything. Alternate the two builds so drift hits both alike,
and run only that row. `build/zos-tools/cpu` writes the CPU time in
microseconds to the file named as its first argument; its standard
output is the script's, not the time:

```sh
cpu=$PWD/build/zos-tools/cpu w=$HOME/tmp/one; mkdir -p "$w"; cd "$w"
for i in 1 2 3 4 5 6 7 8; do
  for z in new:$HOME/src/zash/zash old:$HOME/tmp/zash-old/zash; do
    rm -f us; "$cpu" us "${z#*:}" < ~/src/zash/bench/printf.sh >/dev/null 2>&1
    echo "${z%%:*} $(cat us)"
  done
done
```

On 2026-12-11 that settled `printf` on z/OS: 875 to 887 ms for `main`
against 857 to 870 ms for 2026-12-07, every one of the 8 pairs the same
way round. A real 2%, and the width and precision cap of #129 is the
change on that path. Linux showed the same step (0.044 s against
0.043 s).

On z/OS, `make zos-codegen-bench OLD=rev` does this for a few workloads,
and names the functions they enter whose code changed
([codegen.md](codegen.md)).

## On z/OS

`bench/README.md` lists the environment (`PATH` with IBM's `/bin`
first, `_BPXK_AUTOCVT=ON`, a writable `TMPDIR`). Also:

- Unset `_BPX_SHAREAS` when the result is for the published table,
  which says it was measured that way.
- A script copied over with `scp` is untagged, and IBM's sh cannot read
  it: `chtag -tc ISO8859-1` first. What Git checks out is tagged already.
- Run it detached (`nohup sh -c '...' > out 2>&1 < /dev/null &`) and
  check on it with a fresh ssh. The whole run took 37 minutes on
  2026-12-11, almost all of it in the other shells: bash needs 108 s
  for one round of the `$(builtin)` row, zsh 51 s, oksh 30 s for
  `printf`, and every row runs three times. Linux takes 3 minutes.
- A z/OS build of zash takes about 15 s (`make zash`), so building the
  old commit in a worktree costs nothing worth avoiding.

## From run.sh to the tables

The tables in README and on zash.abendless.com label rows by what they
test; `run.sh` names them by script:

| table row | script |
| --- | --- |
| `$(builtin)` x 40000 * | cmdsub |
| function calls | functions |
| arithmetic loop | loop |
| `let` and integer variables | arithcmd |
| `(( ))` as a command | dparen |
| `[[ ]]` in a loop | dbracket |
| `[ ]` tests in a loop | testloop |
| `case` dispatch | case |
| small pipelines and `$(a \| b)` | pipeline |
| 2000 external commands | spawn |
| subshells * | subshell |
| background jobs | jobs |
| redirections | redir |
| here-documents | heredoc |
| `while read` over a file | readloop |
| recursion | recurse |
| `printf` | printf |
| `getopts` | getopts |
| parameter trimming | param |
| `${v/a/b}` substitutions | subst |
| IFS field splitting | fields |
| pattern matching and `case` | strings |
| count a log by level and hour | report |
| render and check 100 configs | deploy |
| file tagging and auto-conversion | tagging (z/OS only) |

On z/OS an oksh cell that reads `differs` is printed as `port bug`: the
oksh port garbles command substitution there, which is not a difference
in what the script computed. zsh's `differs` on field splitting is a
real difference and stays.

## The 2026-12-11 run

`main` at `874a554` (after 0.7.2, before 0.8.0) against `ff47ac8`
(2026-12-07). z/OS 3.1, 64-bit ASCII build, C run-time in the dynamic
LPA, `_BPX_SHAREAS` unset; Linux x86-64 pinned to one CPU.

- Linux: every row within 0.002 s of the 2026-12-07 table; start-up
  0.50 ms.
- z/OS: every row within 0.003 s of the 2026-12-07 build except
  `printf` (+2%, above) and `realistic/spool`, 0.190 s to 0.074 s from
  the forkless `$(function)` of 0.7.1. Start-up 1.36 ms against
  1.37 ms.
- Ratios against z/OS sh on the rows where both shells do the same
  work: 7.9x (`getopts`) to 13.0x (`[ ]` tests).

These are the figures on zash.abendless.com from that date. 0.8.0
(2026-12-12) adds SIMD pattern matching and other changes on hot paths,
so its numbers need a run of their own, against `874a554`.
