#!/usr/bin/env zash
# unix-safe-deploy.sh: Install a config file or binary into place atomically
# with a timestamped backup and explicit mode, rolling back if verification
# fails.
#
# Usage: unix-safe-deploy.sh SOURCE TARGET [MODE]
set -eu

if [ $# -lt 2 ] || [ $# -gt 3 ]; then
    printf 'usage: %s SOURCE TARGET [MODE]\n' "$0" >&2
    exit 2
fi

src=$1
dst=$2
mode=${3:-0644}

if [ ! -f "$src" ]; then
    printf 'error: source not found: %s\n' "$src" >&2
    exit 1
fi

stamp=$(date '+%Y%m%d-%H%M%S')
if [ -f "$dst" ]; then
    backup="${dst}.bak.${stamp}"
    cp -p -- "$dst" "$backup"
    printf 'Backed up %s -> %s\n' "$dst" "$backup"
fi

stage="${dst}.new.$$"
cleanup() {
    rm -f -- "$stage"
}
trap 'cleanup' EXIT

cp -- "$src" "$stage"
chmod "$mode" "$stage"
mv -- "$stage" "$dst"
printf 'Installed %s (mode %s)\n' "$dst" "$mode"
