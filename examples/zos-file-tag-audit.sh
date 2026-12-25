#!/usr/bin/env zash
# zos-file-tag-audit.sh: Audit z/OS UNIX file CCSID tags under a directory
# using zash's zero-fork `tag` builtin on z/OS (falling back to `ls -T` off
# z/OS). Optionally tag untagged files ISO8859-1 with --fix-ascii.
#
# Usage: zos-file-tag-audit.sh [--fix-ascii] [--summary] [DIR]
set -eu

fix_ascii=0
show_summary=0

while [ $# -gt 0 ]; do
    case "$1" in
    --fix-ascii)
        fix_ascii=1
        shift
        ;;
    --summary)
        show_summary=1
        shift
        ;;
    --)
        shift
        break
        ;;
    -*)
        printf 'usage: %s [--fix-ascii] [--summary] [DIR]\n' "$0" >&2
        exit 2
        ;;
    *)
        break
        ;;
    esac
done

root=${1:-.}
if [ ! -d "$root" ]; then
    printf 'error: not a directory: %s\n' "$root" >&2
    exit 2
fi

have_tag=0
if command -v tag >/dev/null 2>&1; then
    have_tag=1
fi

untagged=0
tagged=0
binary=0

# Read file list without a pipeline subshell so counters stay accurate.
list=$(find "$root" -type f)
while IFS= read -r path; do
    [ -n "$path" ] || continue
    if [ "$have_tag" -eq 1 ]; then
        if tag -q -r "$path" 2>/dev/null; then
            cs='untagged'
        elif tag -q -b "$path" 2>/dev/null; then
            cs='binary'
        else
            tag_out=$(tag -p "$path")
            IFS=' ' read -r _ cs _ <<TAG_EOF
$tag_out
TAG_EOF
            cs=${cs:-unknown}
        fi
    else
        cs=$(ls -T -- "$path" | awk '{print $2}')
    fi

    case "$cs" in
    untagged)
        printf 'UNTAGGED  %s\n' "$path"
        untagged=$((untagged + 1))
        if [ "$fix_ascii" -eq 1 ] && [ "$have_tag" -eq 1 ]; then
            tag -t -c ISO8859-1 "$path"
        fi
        ;;
    binary)
        printf 'BINARY    %s\n' "$path"
        binary=$((binary + 1))
        ;;
    *)
        printf '%-9s %s\n' "$cs" "$path"
        tagged=$((tagged + 1))
        ;;
    esac
done <<EOF
$list
EOF

if [ "$show_summary" -eq 1 ]; then
    printf 'Summary: tagged=%d binary=%d untagged=%d\n' "$tagged" "$binary" "$untagged"
fi
