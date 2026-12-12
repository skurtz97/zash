#!/usr/bin/env zash
# unix-parallel-jobs.sh: Run a command over a list of arguments with bounded
# concurrency using pure shell background jobs (no GNU parallel required).
#
# Usage: unix-parallel-jobs.sh MAX_JOBS COMMAND ARG [ARG ...]
set -eu

if [ $# -lt 3 ]; then
    printf 'usage: %s MAX_JOBS COMMAND ARG [ARG ...]\n' "$0" >&2
    exit 2
fi

max_jobs=$1
cmd=$2
shift 2

running=0
failed=0

for item in "$@"; do
    "$cmd" "$item" &
    running=$((running + 1))
    if [ "$running" -ge "$max_jobs" ]; then
        wait || failed=$((failed + 1))
        running=0
    fi
done

wait || failed=$((failed + 1))

if [ "$failed" -ne 0 ]; then
    printf '%d batch(es) reported failures\n' "$failed" >&2
    exit 1
fi
