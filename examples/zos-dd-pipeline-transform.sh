#!/usr/bin/env zash
# zos-dd-pipeline-transform.sh: Stream an MVS input dataset through a UNIX
# pipeline directly into an output dataset using zash's scoped `withdd`
# (zero manual trap/free), `set -o pipefail`, `set -o shareas`, `set -C`
# noclobber protection, optional ZASH_DSN_CODESET, and built-in `time`.
#
# Usage: zos-dd-pipeline-transform.sh [-f] [-c CODESET] IN_DSN OUT_DSN PATTERN
set -eu
set -o pipefail

force=0
codeset=${ZASH_DSN_CODESET:-}

while [ $# -gt 0 ]; do
    case "$1" in
    -f)
        force=1
        shift
        ;;
    -c)
        codeset=$2
        shift 2
        ;;
    --)
        shift
        break
        ;;
    -*)
        printf 'usage: %s [-f] [-c CODESET] IN_DSN OUT_DSN PATTERN\n' "$0" >&2
        exit 2
        ;;
    *)
        break
        ;;
    esac
done

if [ $# -ne 3 ]; then
    printf 'usage: %s [-f] [-c CODESET] IN_DSN OUT_DSN PATTERN\n' "$0" >&2
    exit 2
fi

in_dsn=$1
out_dsn=$2
pattern=$3

if [ -n "$codeset" ]; then
    ZASH_DSN_CODESET=$codeset
    export ZASH_DSN_CODESET
fi

# Run foreground commands in the same address space on z/OS.
set -o shareas 2>/dev/null || true

transform() {
    if [ "$force" -eq 1 ]; then
        set -C
        time grep -F -- "$pattern" < //DD:ZPIPEIN | sort >| //DD:ZPIPEOUT
    else
        time grep -F -- "$pattern" < //DD:ZPIPEIN | sort > //DD:ZPIPEOUT
    fi
}

withdd "ZPIPEIN=${in_dsn}:shr" "ZPIPEOUT=${out_dsn}:old" -- transform
printf 'Filtered %s -> %s (pattern: %s, codeset: %s)\n' \
    "$in_dsn" "$out_dsn" "$pattern" "${ZASH_DSN_CODESET:-IBM-1047}"
