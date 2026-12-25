#!/usr/bin/env zash
# zos-parmlib-search.sh: Search PARMLIB/PROCLIB members using zash's native
# MVS dataset paths, PDS member globbing, and [[ ... =~ ... ]] regex matching
# -- no ZOAU `dgrep` or intermediate UNIX copies required.
#
# Usage:
#   zos-parmlib-search.sh [-E] KEYWORD 'DSN(MEM)' ['DSN(MEM)' ...]
#   zos-parmlib-search.sh [-E] -p PDS_DSN 'MEM_GLOB' KEYWORD
set -eu
set -o pipefail

use_regex=0
pds_mode=0
pds=''
mem_glob=''

while [ $# -gt 0 ]; do
    case "$1" in
    -E)
        use_regex=1
        shift
        ;;
    -p)
        if [ $# -lt 4 ]; then
            printf 'usage: %s [-E] -p PDS_DSN MEM_GLOB KEYWORD\n' "$0" >&2
            exit 2
        fi
        pds_mode=1
        pds=$2
        mem_glob=$3
        shift 3
        ;;
    --)
        shift
        break
        ;;
    -*)
        printf 'usage: %s [-E] KEYWORD DSN(MEM) ... | -p PDS_DSN MEM_GLOB KEYWORD\n' "$0" >&2
        exit 2
        ;;
    *)
        break
        ;;
    esac
done

search_one() {
    local label="$1"
    local path="$2"
    local pat="$3"
    local lno=0
    local line
    local hit=0

    if [ "$use_regex" -eq 1 ]; then
        while IFS= read -r line; do
            lno=$((lno + 1))
            if [[ "$line" =~ $pat ]]; then
                printf '%s:%d:%s\n' "$label" "$lno" "$line"
                hit=1
            fi
        done < "$path"
    else
        local matches
        if matches=$(grep -n -F -- "$pat" < "$path"); then
            printf '%s\n' "$matches" | sed "s|^|${label}:|"
            hit=1
        fi
    fi
    return $((1 - hit))
}

found=0
if [ "$pds_mode" -eq 1 ]; then
    if [ $# -ne 1 ]; then
        printf 'usage: %s [-E] -p PDS_DSN MEM_GLOB KEYWORD\n' "$0" >&2
        exit 2
    fi
    keyword=$1
    if [[ ! -d "//'$pds'" ]]; then
        printf 'error: PDS/PDSE not found: %s\n' "$pds" >&2
        exit 1
    fi
    for path in //\'"$pds"\($mem_glob\)\'; do
        if [[ ! -f "$path" ]]; then
            continue
        fi
        label=${path#//\'}
        label=${label%\'}
        if search_one "$label" "$path" "$keyword"; then
            found=1
        fi
    done
else
    if [ $# -lt 2 ]; then
        printf 'usage: %s [-E] KEYWORD DSN(MEM) [DSN(MEM) ...]\n' "$0" >&2
        exit 2
    fi
    keyword=$1
    shift
    for spec in "$@"; do
        path="//'$spec'"
        if [[ ! -f "$path" ]]; then
            printf 'skip (not found): %s\n' "$spec" >&2
            continue
        fi
        if search_one "$spec" "$path" "$keyword"; then
            found=1
        fi
    done
fi

if [ "$found" -eq 0 ]; then
    printf 'No matches for %s\n' "$keyword" >&2
    exit 1
fi
