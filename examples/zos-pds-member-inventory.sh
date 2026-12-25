#!/usr/bin/env zash
# zos-pds-member-inventory.sh: Inspect a PDS/PDSE using zash's native catalog
# file tests (`-e` without HSM recall, `-d` for PDS/PDSE, `-f`/`-s`/`-r` for
# members) and MVS member globbing (//'PDS(PAT)') -- zero ZOAU or TSO needed.
#
# Usage:
#   zos-pds-member-inventory.sh SYS1.PARMLIB IEASYS00 BPXPRM00 PROG00
#   zos-pds-member-inventory.sh -g 'BPX*' SYS1.PARMLIB
#   zos-pds-member-inventory.sh SYS1.PARMLIB
set -eu
set -o pipefail

glob_pat=''
if [ $# -gt 0 ] && [ "$1" = "-g" ]; then
    if [ $# -lt 3 ]; then
        printf 'usage: %s [-g PATTERN] PDS_DSN [MEMBER ...]\n' "$0" >&2
        exit 2
    fi
    glob_pat=$2
    shift 2
fi

if [ $# -lt 1 ]; then
    printf 'usage: %s [-g PATTERN] PDS_DSN [MEMBER ...]\n' "$0" >&2
    exit 2
fi

pds=$1
shift

# -e checks the ICF catalog without opening or recalling the dataset.
if [[ ! -e "//'$pds'" ]]; then
    printf 'error: dataset %s not found in catalog\n' "$pds" >&2
    exit 1
fi

if [[ ! -d "//'$pds'" ]]; then
    printf 'error: %s is not a PDS/PDSE\n' "$pds" >&2
    exit 1
fi

if [ $# -eq 0 ]; then
    pat=${glob_pat:-*}
    count=0
    # Unquoted $pat triggers zash's native PDS/PDSE directory globbing.
    for target in //\'"$pds"\($pat\)\'; do
        if [[ ! -f "$target" ]]; then
            continue
        fi
        lines=$(wc -l < "$target" 2>/dev/null || printf '?')
        printf 'MEMBER  %-44s  %6s lines\n' "$target" "$lines"
        count=$((count + 1))
    done
    printf 'Matched %d member(s) in %s(%s)\n' "$count" "$pds" "$pat"
    exit 0
fi

missing=0
for mem in "$@"; do
    target="//'${pds}(${mem})'"
    if [[ -f "$target" ]]; then
        state='NONEMPTY'
        [[ -s "$target" ]] || state='EMPTY'
        lines=$(wc -l < "$target" 2>/dev/null || printf '?')
        printf 'OK      %-34s  %-8s  %6s lines\n' "${pds}(${mem})" "$state" "$lines"
    else
        printf 'MISSING %s(%s)\n' "$pds" "$mem"
        missing=$((missing + 1))
    fi
done

if [ "$missing" -ne 0 ]; then
    printf '%d member(s) missing from %s\n' "$missing" "$pds" >&2
    exit 1
fi
