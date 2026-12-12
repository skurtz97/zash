#!/usr/bin/env zash
# unix-log-triage.sh: Summarize ERROR and WARN counts and print the top
# repeated error lines from one or more log files using standard POSIX tools.
#
# Usage: unix-log-triage.sh LOGFILE [LOGFILE ...]
set -eu

if [ $# -lt 1 ]; then
    printf 'usage: %s LOGFILE [LOGFILE ...]\n' "$0" >&2
    exit 2
fi

errors=$(grep -c 'ERROR' "$@" 2>/dev/null || true)
warns=$(grep -c 'WARN' "$@" 2>/dev/null || true)

printf '=== Error Counts ===\n%s\n' "$errors"
printf '=== Warning Counts ===\n%s\n' "$warns"
printf '=== Top 10 Error Messages ===\n'
grep -h 'ERROR' "$@" 2>/dev/null | sort | uniq -c | sort -rn | head -n 10 || true
