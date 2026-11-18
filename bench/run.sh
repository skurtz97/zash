#!/bin/sh
# Compare CPU time (user+sys, including children) across shells.
#
#   sh bench/run.sh ./zash [other-shell ...]
#
# CPU time is what a z/OS shop pays for, so that is what is reported; it
# comes from the `times` builtin and needs nothing beyond POSIX sh and awk.
# With no other shells named, whichever of dash, bash, ksh, zsh and oksh
# exist are used, or /bin/sh if none does (z/OS, where that is ksh88).
here=$(cd "$(dirname "$0")" && pwd)
shells=$*
[ $# -gt 0 ] || { echo "usage: run.sh shell [shell ...]" >&2; exit 2; }
if [ $# -eq 1 ]; then
    for s in dash bash ksh zsh oksh; do
        command -v "$s" >/dev/null 2>&1 && shells="$shells $s"
    done
    [ "$shells" = "$1" ] && shells="$shells /bin/sh"
fi
work=${TMPDIR:-/tmp}/zash-bench.$$
mkdir -p "$work" && cd "$work" || exit 1
trap 'cd /; rm -rf "$work"' EXIT

# Children's user+sys CPU so far, in seconds.  `times` must run in this
# shell, not in a substitution, so it goes through a file.  The format
# differs: ksh88 writes "0m 1.16s", bash "0m1.160s", oksh "0m01.16s".
cpu() {
    times >"$work/times"
    cpu=$(awk 'NR == 2 {
        t = 0
        for (i = 1; i <= NF; i++) {
            v = $i
            if (v ~ /m/) {
                split(v, a, "m")
                t += a[1] * 60
                if (a[2] != "") { sub(/s$/, "", a[2]); t += a[2] }
            } else if (v ~ /s$/) { sub(/s$/, "", v); t += v }
        }
        printf "%.2f", t
    }' "$work/times")
}

printf '%-12s' benchmark
for s in $shells; do printf '%12s' "${s##*/}"; done
printf '\n'
for b in "$here"/*.sh; do
    [ "$b" = "$here/run.sh" ] && continue
    name=${b##*/}
    printf '%-12s' "${name%.sh}"
    want=
    for s in $shells; do
        cpu; before=$cpu
        # On stdin, not as a file name: z/OS zsh reads an ASCII-tagged script
        # as bytes and fails to parse it, while every shell here reads stdin.
        got=$($s <"$b" 2>/dev/null)
        rc=$?
        cpu; after=$cpu
        [ -n "$want" ] || want=$got
        if [ $rc -ne 0 ]; then
            printf '%12s' "n/a" # the shell lacks a feature the test uses
        elif [ "$got" = "$want" ]; then
            printf '%12s' "$(awk "BEGIN { printf \"%.2f\", $after - $before }")"
        else
            printf '%12s' "differs"
        fi
    done
    printf '\n'
done
