#!/usr/bin/env zash
# zos-alloc-read-dataset.sh: Allocate an MVS sequential dataset to a DD name,
# stream its records through standard UNIX tools, and free the DD on exit.
#
# Usage: zos-alloc-read-dataset.sh 'SYS1.PARMLIB(IEASYS00)'
set -eu

if [ $# -ne 1 ]; then
    printf 'usage: %s DSN\n' "$0" >&2
    exit 2
fi

dsn=$1
dd=ZINDD

cleanup() {
    free "$dd" 2>/dev/null || true
}
trap 'cleanup' EXIT

alloc "dd($dd)" "da('$dsn')" shr
wc -l < "//DD:$dd"
head -n 20 < "//DD:$dd"
