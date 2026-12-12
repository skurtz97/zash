#!/usr/bin/env zash
# unix-retry-backoff.sh: Run a command with bounded exponential backoff retries
# using pure POSIX shell arithmetic and sleep.
#
# Usage: unix-retry-backoff.sh MAX_ATTEMPTS INITIAL_DELAY_SEC COMMAND [ARGS ...]
set -eu

if [ $# -lt 3 ]; then
    printf 'usage: %s MAX_ATTEMPTS INITIAL_DELAY_SEC COMMAND [ARGS ...]\n' "$0" >&2
    exit 2
fi

max_attempts=$1
delay=$2
shift 2

attempt=1
while [ "$attempt" -le "$max_attempts" ]; do
    rc=0
    "$@" || rc=$?
    if [ "$rc" -eq 0 ]; then
        exit 0
    fi
    if [ "$attempt" -eq "$max_attempts" ]; then
        printf 'failed after %d attempt(s) (rc=%d)\n' "$attempt" "$rc" >&2
        exit "$rc"
    fi
    printf 'attempt %d failed (rc=%d); retrying in %ds...\n' "$attempt" "$rc" "$delay" >&2
    sleep "$delay"
    delay=$((delay * 2))
    attempt=$((attempt + 1))
done
