#!/usr/bin/env zash
# zos-zoau-pds-grep-and-diff.sh: Search a PDS/PDSE with ZOAU dgrep or diff
# two PDS members with ddiff, pre-checking catalog existence with zash.
# Requires IBM ZOAU.
#
# Usage:
#   zos-zoau-pds-grep-and-diff.sh grep PATTERN PDS_DSN
#   zos-zoau-pds-grep-and-diff.sh diff 'PDS1(MEM)' 'PDS2(MEM)'
set -eu

if [ $# -ne 3 ]; then
    printf 'usage: %s grep PATTERN PDS | diff DSN1 DSN2\n' "$0" >&2
    exit 2
fi

mode=$1
a=$2
b=$3

case "$mode" in
grep)
    if ! command -v dgrep >/dev/null 2>&1; then
        printf 'error: ZOAU dgrep not found in PATH\n' >&2
        exit 127
    fi
    if [ ! -e "//'$b'" ]; then
        printf 'error: dataset %s not found in catalog\n' "$b" >&2
        exit 1
    fi
    dgrep -n "$a" "$b"
    ;;
diff)
    if ! command -v ddiff >/dev/null 2>&1; then
        printf 'error: ZOAU ddiff not found in PATH\n' >&2
        exit 127
    fi
    for d in "$a" "$b"; do
        if [ ! -e "//'$d'" ]; then
            printf 'error: dataset %s not found in catalog\n' "$d" >&2
            exit 1
        fi
    done
    ddiff "$a" "$b"
    ;;
*)
    printf 'error: unknown mode %s (use grep or diff)\n' "$mode" >&2
    exit 2
    ;;
esac
