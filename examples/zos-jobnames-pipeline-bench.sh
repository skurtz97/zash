#!/usr/bin/env zash
# zos-jobnames-pipeline-bench.sh: Showcase zash's modern shell and z/OS
# enhancements over base /bin/sh: `set -o pipefail`, `set -o shareas`,
# `set -o jobnames`, `set -o msgid`, built-in `time` keyword on functions and
# pipelines, `local`, `(( ... ))` arithmetic, and `[[ ... =~ ... ]]` regex.
#
# Usage: zos-jobnames-pipeline-bench.sh [ITERATIONS]
set -eu
set -o pipefail
set -o shareas 2>/dev/null || true
set -o jobnames 2>/dev/null || true
set -o msgid 2>/dev/null || true

iters=${1:-200}
if [[ ! "$iters" =~ ^[0-9]+$ ]] || (( iters < 1 )); then
    printf 'usage: %s [POSITIVE_INTEGER]\n' "$0" >&2
    exit 2
fi

sum_and_match() {
    local n="$1"
    local i=0
    local total=0
    local hits=0
    local sample='JOB00421 RC=0004 SYS=CBT'
    local re='^JOB([0-9]+) RC=([0-9]+)'

    while ((i < n)); do
        ((i += 1))
        ((total += i))
        if [[ "$sample" =~ $re ]]; then
            (( hits += 1 ))
        fi
    done
    printf 'iterations=%d sum=%d regex_hits=%d\n' "$n" "$total" "$hits"
}

printf 'System=%s Options: pipefail=on shareas/jobnames/msgid=enabled\n' \
    "${ZOS_SYSNAME:-$(uname -s)}"
time sum_and_match "$iters"
