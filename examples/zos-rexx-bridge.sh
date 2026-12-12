#!/usr/bin/env zash
# zos-rexx-bridge.sh: Invoke a TSO command via tsocmd from zash, capture its
# output cleanly, and propagate a clear error if TSO returns non-zero.
#
# Usage: zos-rexx-bridge.sh "LISTALC STATUS"
set -eu

if [ $# -ne 1 ]; then
    printf 'usage: %s "TSO_COMMAND"\n' "$0" >&2
    exit 2
fi

tso_cmd=$1
if ! command -v tsocmd >/dev/null 2>&1; then
    printf 'error: tsocmd not found in PATH\n' >&2
    exit 127
fi

out=$(tsocmd "$tso_cmd")
printf '%s\n' "$out"
