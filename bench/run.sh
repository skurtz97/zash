#!/bin/sh
# Compare CPU time (user+sys, including children) across shells.
#
#   sh bench/run.sh ./zash [other-shell ...]
#
# CPU time is what a z/OS shop pays for, so that is what is reported; it
# comes from the `times` builtin and needs nothing beyond POSIX sh and awk.
# With no other shells named, whichever of dash, bash and ksh exist are
# used, or /bin/sh if none does (z/OS).
here=$(cd "$(dirname "$0")" && pwd)
shells=$*
[ $# -gt 0 ] || { echo "usage: run.sh shell [shell ...]" >&2; exit 2; }
if [ $# -eq 1 ]; then
    for s in dash bash ksh; do
        command -v "$s" >/dev/null 2>&1 && shells="$shells $s"
    done
    [ "$shells" = "$1" ] && shells="$shells /bin/sh"
fi
work=${TMPDIR:-/tmp}/zash-bench.$$
mkdir -p "$work" && cd "$work" || exit 1
trap 'cd /; rm -rf "$work"' EXIT

# Children's user+sys CPU so far, in seconds.  `times` must run in this
# shell, not in a substitution, so it goes through a file.
cpu() {
    times >"$work/times"
    cpu=$(awk 'NR == 2 { t = 0; for (i = 1; i <= 2; i++) { split($i, a, "m"); sub("s", "", a[2]); t += a[1] * 60 + a[2] }; printf "%.2f", t }' "$work/times")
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
        got=$($s "$b" 2>/dev/null)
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
