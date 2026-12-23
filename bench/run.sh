#!/bin/sh
# Compare CPU time (user+sys, including children) across shells.
#
#   ./zash bench/run.sh ./zash [shell[=label] ...]
#
# A column is named after the shell's last path component, or after the
# label given as `path=label`, so a shell that is not called what it is
# can still be named: on z/OS, /bin/sh is IBM's sh, of the ksh88 lineage.
#
# Set BENCH to run only some of the benchmarks: BENCH="report deploy";
# BENCH=realistic runs the realistic/comprehensive group.
#
# CPU time is what a z/OS shop pays for, so that is what is reported, in
# seconds to the millisecond.  It comes from build/zos-tools/cpu (built by
# `lua build.lua bench`; BENCH_CLOCK names another), which reads getrusage(): a
# shell's `times` builtin counts in 1/100 s, and most rows cost less than
# a tenth of a second on z/OS, so its figures were a few ticks each.
#
# Each benchmark runs BENCH_R times per shell (default 3) and the lowest
# CPU time is reported: what disturbs a run (another job on the LPAR or
# core, cold caches) only ever adds CPU time, so the minimum is the
# closest to what the script itself costs.
#
# Where taskset exists (Linux), the whole run is pinned to one CPU, 0 or
# BENCH_PIN; BENCH_PIN= turns that off.  Unpinned, a row that starts
# processes is charged for the scheduler moving them between cores: on a
# desktop with performance and efficiency cores, pipeline.sh under zash
# cost 0.77 to 3.16 s of CPU over five runs, most of it system time, and
# 0.45 s within 1% pinned.  z/OS has no taskset and needs none.
#
# With no other shells named, whichever of dash, bash, ksh, zsh and oksh
# exist are used, or /bin/sh if none does (z/OS, where that is IBM's sh).
if [ -z "${BENCH_PINNED:-}" ] && [ -n "${BENCH_PIN-0}" ] &&
    command -v taskset >/dev/null 2>&1; then
    BENCH_PINNED=1
    export BENCH_PINNED
    exec taskset -c "${BENCH_PIN-0}" sh "$0" "$@"
fi
here=$(cd "$(dirname "$0")" && pwd)
cpu=${BENCH_CLOCK:-$here/../build/zos-tools/cpu}
rounds=${BENCH_R:-3}
[ -x "$cpu" ] || { echo "run.sh: $cpu is not built; run lua build.lua bench" >&2; exit 2; }
[ $# -gt 0 ] || { echo "usage: run.sh shell[=label] [shell ...]" >&2; exit 2; }
shells=
labels=
for a in "$@"; do
    p=${a%%=*}
    # A path is made absolute (the benchmarks run in a work directory); a
    # bare name such as `bash` is looked up on PATH, as a command would be.
    case $p in
    /*) ;;
    */*) p=$(pwd)/$p ;;
    *) p=$(command -v "$p") || { echo "run.sh: $a: not found" >&2; exit 2; } ;;
    esac
    case $a in *=*) l=${a#*=} ;; *) l= ;; esac
    [ -n "$l" ] || l=${p##*/}
    [ "$p" = /bin/sh ] && [ "$(uname -s)" = OS/390 ] && l='z/OS sh'
    shells=${shells:+$shells }$p
    labels=${labels:+$labels|}$l
done
# One shell means "this one, plus whatever else this machine has".
if [ $# -eq 1 ]; then
    found=
    for s in dash bash ksh zsh oksh; do
        if command -v "$s" >/dev/null 2>&1; then
            shells=${shells:+$shells }$s
            labels=${labels:+$labels|}${s##*/}
            found=$s
        fi
    done
    [ -n "$found" ] || { shells=$shells" /bin/sh"; labels=${labels:+$labels|}sh; }
fi
# Every run starts in a new, empty $work/run, so no benchmark sees what
# another one left (printf.sh leaves a file named out, where
# realistic/build.sh wants a directory) and every shell starts from the
# same state.  A shell's output is captured through a pipe, as a
# command substitution captures it: written to a file on z/OS, it would
# come out in whatever character set the shell picks for the file.  The
# CPU time goes to $work/us, outside $work/run, where a script that
# cleans up its own directory (realistic/build.sh) cannot delete it.
work=${TMPDIR:-/tmp}/zash-bench.$$
mkdir -p "$work" || exit 1
trap 'cd /; rm -rf "$work"' EXIT
fresh() {
    cd "$work" && rm -rf run && mkdir run && cd run || exit 1
}

# Labels are `|`-separated, so one may contain a space ("z/OS sh").
echo "CPU seconds (user + system, the shell and the children it waited for), lowest of $rounds runs"
printf '%-12s' benchmark
rest=$labels
while [ -n "$rest" ]; do
    l=${rest%%|*}
    if [ "$l" = "$rest" ]; then rest=; else rest=${rest#*|}; fi
    printf '%12s' "$l"
done
printf '\n'
# One row: run benchmark script $1 under every shell.
row() {
    b=$1
    name=${b##*/}
    name=${name%.sh}
    printf '%-12s' "$name"
    want=
    rest=$shells
    while [ -n "$rest" ]; do
        s=${rest%% *}
        if [ "$s" = "$rest" ]; then rest=; else rest=${rest#* }; fi
        best=
        verdict=
        n=0
        while [ $n -lt "$rounds" ]; do
            n=$((n + 1))
            # On stdin, not as a file name: z/OS zsh reads an ASCII-tagged
            # script as bytes and fails to parse it, while every shell here
            # reads stdin.
            rm -f "$work/us"
            fresh
            got=$("$cpu" "$work/us" "$s" <"$b" 2>/dev/null)
            rc=$?
            # No time at all is a broken run (cpu itself failed).
            us=$(cat "$work/us" 2>/dev/null)
            [ -n "$us" ] || rc=1
            [ -n "$want" ] || want=$got
            if [ $rc -ne 0 ]; then
                verdict=n/a # the shell lacks a feature the test uses
                break
            elif [ "$got" != "$want" ]; then
                verdict=differs
                break
            fi
            if [ -z "$best" ] || [ "$us" -lt "$best" ]; then best=$us; fi
        done
        if [ -n "$verdict" ]; then
            printf '%12s' "$verdict"
        else
            printf '%12s' "$(awk "BEGIN { printf \"%.3f\", $best / 1000000 }")"
        fi
    done
    printf '\n'
}

# Micro-benchmarks: one construct each, in a loop.
for b in "$here"/*.sh; do
    # run.sh, startup.sh and le-init.sh are harnesses, not scripts to time.
    case $b in "$here"/run.sh | "$here"/startup.sh | "$here"/le-init.sh) continue ;; esac
    name=${b##*/}
    case " ${BENCH:-} " in "  " | *" ${name%.sh} "*) row "$b" ;; esac
done

# Whole jobs, each a long script that does many things the way a real
# one does (bench/realistic/): printed under their own heading line.
heading=0
for b in "$here"/realistic/*.sh; do
    [ -f "$b" ] || continue
    name=${b##*/}
    name=${name%.sh}
    case " ${BENCH:-} " in "  " | *" $name "* | *" realistic "*) ;; *) continue ;; esac
    if [ $heading -eq 0 ]; then
        echo "realistic/comprehensive"
        heading=1
    fi
    row "$b"
done
