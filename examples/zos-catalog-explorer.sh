#!/usr/bin/env zash
# zos-catalog-explorer.sh: Browse the MVS ICF catalog and PDS/PDSE directories
# purely with zash's native MVS globbing (//'HLQ.PAT*' and //'PDS(*)') and
# catalog-aware file tests (-e without HSM recall, -d for PDS/PDSE/GDG, -f
# for sequential/VSAM) -- zero ZOAU, zero TSO LISTCAT/LISTDS.
#
# Usage:
#   zos-catalog-explorer.sh 'SYS1.PARM*'
#   zos-catalog-explorer.sh -m 'SYS1.PARMLIB' [MEM_PATTERN]
set -eu
set -o pipefail

list_members=0
if [ $# -gt 0 ] && [ "$1" = "-m" ]; then
    list_members=1
    shift
fi

if [ $# -lt 1 ] || [ $# -gt 2 ]; then
    printf 'usage: %s HLQ.PATTERN | -m PDS_DSN [MEM_PATTERN]\n' "$0" >&2
    exit 2
fi

if [ "$list_members" -eq 1 ]; then
    pds=$1
    mpat=${2:-*}
    if [[ ! -e "//'$pds'" ]]; then
        printf 'error: %s not found in catalog\n' "$pds" >&2
        exit 1
    fi
    if [[ ! -d "//'$pds'" ]]; then
        printf 'error: %s is not a PDS/PDSE\n' "$pds" >&2
        exit 1
    fi
    n=0
    for item in //\'"$pds"\($mpat\)\'; do
        if [[ ! -f "$item" ]]; then
            continue
        fi
        printf 'MEM  %s\n' "$item"
        n=$((n + 1))
    done
    printf 'Total members matched: %d\n' "$n"
    exit 0
fi

pat=$1
if [[ "$pat" != *.* ]]; then
    printf 'error: pattern must include a complete HLQ and dot (e.g. SYS1.PARM*)\n' >&2
    exit 2
fi

n=0
# Unquoted $pat triggers zash's IGGCSI00 catalog globbing (up to 256 matches).
for dsn in //\'$pat\'; do
    if [[ ! -e "$dsn" ]]; then
        continue
    fi
    if [[ -d "$dsn" ]]; then
        kind='PDS/PDSE'
    elif [[ -f "$dsn" ]]; then
        kind='SEQ/VSAM'
    else
        kind='CATALOG'
    fi
    printf '%-8s  %s\n' "$kind" "$dsn"
    n=$((n + 1))
done
printf 'Total datasets matched: %d\n' "$n"
