#!/usr/bin/env zash
# zos-dd-pipeline-transform.sh: Read records from an input MVS dataset,
# filter and sort them with standard UNIX utilities, and write the result
# directly to an output DD without creating intermediate UNIX files.
#
# Usage: zos-dd-pipeline-transform.sh IN_DSN OUT_DSN PATTERN
set -eu

if [ $# -ne 3 ]; then
    printf 'usage: %s IN_DSN OUT_DSN PATTERN\n' "$0" >&2
    exit 2
fi

in_dsn=$1
out_dsn=$2
pattern=$3

cleanup() {
    free ZPIPEIN 2>/dev/null || true
    free ZPIPEOUT 2>/dev/null || true
}
trap 'cleanup' EXIT

alloc "dd(ZPIPEIN)" "da('$in_dsn')" shr
alloc "dd(ZPIPEOUT)" "da('$out_dsn')" old

grep -F -- "$pattern" < "//DD:ZPIPEIN" | sort > "//DD:ZPIPEOUT"
printf 'Filtered %s -> %s (pattern: %s)\n' "$in_dsn" "$out_dsn" "$pattern"
