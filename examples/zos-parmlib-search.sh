#!/usr/bin/env zash
# zos-parmlib-search.sh: Search one or more PARMLIB/PROCLIB members for a
# keyword using zash's MVS dataset paths.
#
# Usage: zos-parmlib-search.sh KEYWORD 'DSN(MEM)' ['DSN(MEM)' ...]
set -eu

if [ $# -lt 2 ]; then
    printf 'usage: %s KEYWORD DSN(MEM) [DSN(MEM) ...]\n' "$0" >&2
    exit 2
fi

keyword=$1
shift

found=0
for spec in "$@"; do
    path="//'$spec'"
    if [ ! -f "$path" ]; then
        printf 'skip (not found): %s\n' "$spec" >&2
        continue
    fi
    if matches=$(grep -n -F -- "$keyword" < "$path"); then
        printf '%s\n' "$matches" | sed "s|^|${spec}:|"
        found=1
    fi
done

if [ "$found" -eq 0 ]; then
    printf 'No matches for %s\n' "$keyword" >&2
    exit 1
fi
