#!/usr/bin/env zash
# zos-ascii-ebcdic-convert.sh: Convert a file between IBM-1047 and ISO8859-1
# (or UTF-8) using iconv, tag the output with chtag, and swap atomically.
#
# Usage: zos-ascii-ebcdic-convert.sh FROM_CCSID TO_CCSID FILE
set -eu

if [ $# -ne 3 ]; then
    printf 'usage: %s FROM_CCSID TO_CCSID FILE\n' "$0" >&2
    exit 2
fi

from_ccsid=$1
to_ccsid=$2
file=$3

if [ ! -f "$file" ]; then
    printf 'error: file not found: %s\n' "$file" >&2
    exit 1
fi

tmp="${file}.cvt.$$"
cleanup() {
    rm -f -- "$tmp"
}
trap 'cleanup' EXIT

iconv -f "$from_ccsid" -t "$to_ccsid" < "$file" > "$tmp"
chtag -tc "$to_ccsid" "$tmp"
mv -- "$tmp" "$file"
printf 'Converted %s (%s -> %s)\n' "$file" "$from_ccsid" "$to_ccsid"
