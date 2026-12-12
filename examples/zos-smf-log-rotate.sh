#!/usr/bin/env zash
# zos-smf-log-rotate.sh: Rotate a z/OS UNIX application log file with date
# stamps, compress older archives, and keep only the newest N copies.
# Uses only POSIX utilities available on z/OS UNIX.
#
# Usage: zos-smf-log-rotate.sh LOGFILE [KEEP_COUNT]
set -eu

if [ $# -lt 1 ] || [ $# -gt 2 ]; then
    printf 'usage: %s LOGFILE [KEEP_COUNT]\n' "$0" >&2
    exit 2
fi

logfile=$1
keep=${2:-7}

if [ ! -f "$logfile" ]; then
    printf 'nothing to rotate: %s\n' "$logfile"
    exit 0
fi

stamp=$(date '+%Y%m%d-%H%M%S')
archived="${logfile}.${stamp}"

cp -- "$logfile" "$archived"
: > "$logfile"
compress "$archived" 2>/dev/null || gzip "$archived" 2>/dev/null || true

count=0
for old in "${logfile}".*; do
    [ -e "$old" ] || continue
    count=$((count + 1))
done

if [ "$count" -gt "$keep" ]; then
    drop=$((count - keep))
    removed=0
    for old in "${logfile}".*; do
        [ -e "$old" ] || continue
        if [ "$removed" -lt "$drop" ]; then
            rm -f -- "$old"
            removed=$((removed + 1))
        fi
    done
fi
