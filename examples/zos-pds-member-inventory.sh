#!/usr/bin/env zash
# zos-pds-member-inventory.sh: Verify a PDS/PDSE exists and check for required
# members using zash's native catalog-aware [ -f "//'DSN(MEM)'" ] file tests.
#
# Usage: zos-pds-member-inventory.sh SYS1.PARMLIB IEASYS00 BPXPRM00 PROG00
set -eu

if [ $# -lt 2 ]; then
    printf 'usage: %s PDS_DSN MEMBER [MEMBER ...]\n' "$0" >&2
    exit 2
fi

pds=$1
shift

if [ ! -e "//'$pds'" ]; then
    printf 'error: dataset %s not found in catalog\n' "$pds" >&2
    exit 1
fi

missing=0
for mem in "$@"; do
    target="//'${pds}(${mem})'"
    if [ -f "$target" ]; then
        printf 'OK      %s(%s)\n' "$pds" "$mem"
    else
        printf 'MISSING %s(%s)\n' "$pds" "$mem"
        missing=$((missing + 1))
    fi
done

if [ "$missing" -ne 0 ]; then
    printf '%d member(s) missing from %s\n' "$missing" "$pds" >&2
    exit 1
fi
