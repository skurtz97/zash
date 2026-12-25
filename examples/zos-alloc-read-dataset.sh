#!/usr/bin/env zash
# zos-alloc-read-dataset.sh: Dynamically allocate an MVS dataset using zash's
# auto-named `alloc -v`, verify it via `alloc -q` / `alloc -p` and MVS file
# tests on //DD:, stream through standard UNIX tools, and free on EXIT.
#
# Usage: zos-alloc-read-dataset.sh [-n LINES] [-c CODESET] 'SYS1.PARMLIB(IEASYS00)'
set -eu
set -o pipefail

lines=20
codeset=${ZASH_DSN_CODESET:-}

while [ $# -gt 0 ]; do
    case "$1" in
    -n)
        lines=$2
        shift 2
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
        printf 'usage: %s [-n LINES] [-c CODESET] DSN\n' "$0" >&2
        exit 2
        ;;
    *)
        break
        ;;
    esac
done

if [ $# -ne 1 ]; then
    printf 'usage: %s [-n LINES] [-c CODESET] DSN\n' "$0" >&2
    exit 2
fi

dsn=$1
dd=''

cleanup() {
    if [ -n "$dd" ] && alloc -q "$dd" 2>/dev/null; then
        free "$dd" 2>/dev/null || true
    fi
}
trap 'cleanup' EXIT

if [ -n "$codeset" ]; then
    ZASH_DSN_CODESET=$codeset
    export ZASH_DSN_CODESET
fi

dd_path() {
    alloc -p "$1"
}

# alloc -v picks an unused ZASH0001..ZASH9999 DD name automatically.
alloc -v dd "da('$dsn')" shr
backing=$(dd_path "$dd")

if [[ ! -s "//DD:$dd" ]]; then
    printf 'DD %s (%s) is empty\n' "$dd" "$backing"
    exit 0
fi

total=$(wc -l < "//DD:$dd")
printf 'DD=%s backing=%s lines=%s codeset=%s\n' \
    "$dd" "$backing" "$total" "${ZASH_DSN_CODESET:-IBM-1047}"
head -n "$lines" < "//DD:$dd"
