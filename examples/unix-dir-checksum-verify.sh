#!/usr/bin/env zash
# unix-dir-checksum-verify.sh: Generate or verify a POSIX cksum manifest for
# a directory tree (works identically on z/OS UNIX without sha256sum).
#
# Usage:
#   unix-dir-checksum-verify.sh create DIR > manifest.cksum
#   unix-dir-checksum-verify.sh verify manifest.cksum
set -eu

if [ $# -ne 2 ]; then
    printf 'usage: %s create DIR | verify MANIFEST\n' "$0" >&2
    exit 2
fi

mode=$1
target=$2

case "$mode" in
create)
    if [ ! -d "$target" ]; then
        printf 'error: directory not found: %s\n' "$target" >&2
        exit 2
    fi
    find "$target" -type f | sort | while IFS= read -r f; do
        cksum "$f"
    done
    ;;
verify)
    if [ ! -f "$target" ]; then
        printf 'error: manifest not found: %s\n' "$target" >&2
        exit 2
    fi
    bad=0
    while IFS= read -r expected; do
        # POSIX cksum prints "sum size name" with spaces; IBM's uses tabs.
        file=${expected#*[[:blank:]]}
        file=${file#*[[:blank:]]}
        if [ ! -f "$file" ]; then
            printf 'MISSING: %s\n' "$file" >&2
            bad=$((bad + 1))
            continue
        fi
        actual=$(cksum "$file")
        if [ "$actual" != "$expected" ]; then
            printf 'MISMATCH: %s\n' "$file" >&2
            bad=$((bad + 1))
        fi
    done < "$target"
    if [ "$bad" -ne 0 ]; then
        printf '%d file(s) failed verification\n' "$bad" >&2
        exit 1
    fi
    printf 'All files verified OK\n'
    ;;
*)
    printf 'error: unknown mode %s (use create or verify)\n' "$mode" >&2
    exit 2
    ;;
esac
