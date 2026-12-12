#!/usr/bin/env zash
# zos-file-tag-audit.sh: Audit z/OS UNIX file CCSID tags under a directory
# using ls -T and report untagged or mixed-encoding files.
#
# Usage: zos-file-tag-audit.sh [DIR]
set -eu

root=${1:-.}
if [ ! -d "$root" ]; then
    printf 'error: not a directory: %s\n' "$root" >&2
    exit 2
fi

untagged=0
tagged=0

find "$root" -type f | while IFS= read -r path; do
    tag=$(ls -T -- "$path" | awk '{print $2}')
    case "$tag" in
    untagged)
        printf 'UNTAGGED  %s\n' "$path"
        untagged=$((untagged + 1))
        ;;
    *)
        printf '%-9s %s\n' "$tag" "$path"
        tagged=$((tagged + 1))
        ;;
    esac
done
