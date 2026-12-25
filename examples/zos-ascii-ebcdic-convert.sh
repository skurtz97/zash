#!/usr/bin/env zash
# zos-ascii-ebcdic-convert.sh: Convert a file between IBM-1047 and ISO8859-1
# (or UTF-8) using iconv, tag the output with zash's zero-fork `tag` builtin
# on z/OS (falling back to `chtag` off z/OS), verify via `tag -u`, and swap
# atomically.
#
# Usage: zos-ascii-ebcdic-convert.sh [-f] FROM_CCSID TO_CCSID FILE
set -eu

force=0
if [ $# -gt 0 ] && [ "$1" = "-f" ]; then
    force=1
    shift
fi

if [ $# -ne 3 ]; then
    printf 'usage: %s [-f] FROM_CCSID TO_CCSID FILE\n' "$0" >&2
    exit 2
fi

from_ccsid=$1
to_ccsid=$2
file=$3

if [ ! -f "$file" ]; then
    printf 'error: file not found: %s\n' "$file" >&2
    exit 1
fi

have_tag=0
if command -v tag >/dev/null 2>&1; then
    have_tag=1
fi

# Zero-fork skip if already tagged in the target code set (unless -f).
if [ "$have_tag" -eq 1 ] && [ "$force" -eq 0 ]; then
    if tag -q -t -c "$to_ccsid" "$file" 2>/dev/null; then
        printf 'Already tagged %s: %s (use -f to force)\n' "$to_ccsid" "$file"
        exit 0
    fi
fi

tmp="${file}.cvt.$$"
cleanup() {
    rm -f -- "$tmp"
}
trap 'cleanup' EXIT

iconv -f "$from_ccsid" -t "$to_ccsid" < "$file" > "$tmp"
if [ "$have_tag" -eq 1 ]; then
    tag -t -c "$to_ccsid" "$tmp"
    exec 3< "$tmp"
    tag -q -u 3 -c "$to_ccsid"
    exec 3<&-
else
    chtag -tc "$to_ccsid" "$tmp"
fi
mv -- "$tmp" "$file"
printf 'Converted %s (%s -> %s)\n' "$file" "$from_ccsid" "$to_ccsid"
