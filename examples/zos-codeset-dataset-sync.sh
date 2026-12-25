#!/usr/bin/env zash
# zos-codeset-dataset-sync.sh: Export PDS/PDSE members to an ISO8859-1-tagged
# z/OS UNIX directory (or import them back) using zash's native MVS member
# globbing, ZASH_DSN_CODESET (e.g. IBM-037 vs IBM-1047), [[ =~ ]] member-name
# validation, `set -C` noclobber safety, and zero-fork `tag`.
#
# Usage:
#   zos-codeset-dataset-sync.sh [-f] [-c CODESET] export PDS_DSN OUT_DIR [MEM_GLOB]
#   zos-codeset-dataset-sync.sh [-f] [-c CODESET] import IN_DIR PDS_DSN
set -eu
set -o pipefail

force=0
codeset=${ZASH_DSN_CODESET:-IBM-1047}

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
        printf 'usage: %s [-f] [-c CODESET] export PDS OUT_DIR [GLOB] | import IN_DIR PDS\n' "$0" >&2
        exit 2
        ;;
    *)
        break
        ;;
    esac
done

if [ $# -lt 3 ]; then
    printf 'usage: %s [-f] [-c CODESET] export PDS OUT_DIR [GLOB] | import IN_DIR PDS\n' "$0" >&2
    exit 2
fi

mode=$1
shift
ZASH_DSN_CODESET=$codeset
export ZASH_DSN_CODESET

set -C

case "$mode" in
export)
    pds=$1
    outdir=$2
    pat=${3:-*}
    if [[ ! -d "//'$pds'" ]]; then
        printf 'error: PDS/PDSE not found: %s\n' "$pds" >&2
        exit 1
    fi
    mkdir -p -- "$outdir"
    count=0
    for src in //\'"$pds"\($pat\)\'; do
        [[ -f "$src" ]] || continue
        mem=${src#*\(}
        mem=${mem%\)*}
        dst="$outdir/$mem"
        if [ "$force" -eq 1 ]; then
            cat < "$src" >| "$dst"
        else
            cat < "$src" > "$dst"
        fi
        if command -v tag >/dev/null 2>&1; then
            tag -t -c ISO8859-1 "$dst"
        fi
        count=$((count + 1))
    done
    printf 'Exported %d member(s) from %s -> %s (codeset=%s)\n' \
        "$count" "$pds" "$outdir" "$ZASH_DSN_CODESET"
    ;;
import)
    indir=$1
    pds=$2
    if [ ! -d "$indir" ]; then
        printf 'error: directory not found: %s\n' "$indir" >&2
        exit 1
    fi
    if [[ ! -d "//'$pds'" ]]; then
        printf 'error: PDS/PDSE not found: %s\n' "$pds" >&2
        exit 1
    fi
    count=0
    mem_re='^[A-Z@#$][A-Z0-9@#$]{0,7}$'
    for f in "$indir"/*; do
        [ -f "$f" ] || continue
        mem=${f##*/}
        if [[ ! "$mem" =~ $mem_re ]]; then
            printf 'skip (invalid MVS member name): %s\n' "$mem" >&2
            continue
        fi
        dst="//'${pds}(${mem})'"
        if [ "$force" -eq 1 ]; then
            cat < "$f" >| "$dst"
        else
            cat < "$f" > "$dst"
        fi
        count=$((count + 1))
    done
    printf 'Imported %d member(s) from %s -> %s (codeset=%s)\n' \
        "$count" "$indir" "$pds" "$ZASH_DSN_CODESET"
    ;;
*)
    printf 'error: mode must be export or import\n' >&2
    exit 2
    ;;
esac
