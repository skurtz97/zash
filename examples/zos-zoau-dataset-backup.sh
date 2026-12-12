#!/usr/bin/env zash
# zos-zoau-dataset-backup.sh: Check that an MVS dataset exists using zash's
# catalog-aware [ -e "//'DSN'" ] test, then back it up with ZOAU dcp to
# preserve DCB attributes (RECFM/LRECL/DSORG). Requires IBM ZOAU.
#
# Usage: zos-zoau-dataset-backup.sh USER.CONFIG.DATA USER.CONFIG.BAK
set -eu

if [ $# -ne 2 ]; then
    printf 'usage: %s SRC_DSN DST_PREFIX\n' "$0" >&2
    exit 2
fi

if ! command -v dcp >/dev/null 2>&1; then
    printf 'error: ZOAU dcp not found in PATH\n' >&2
    exit 127
fi

src=$1
dst_prefix=$2
stamp=$(date '+D%y%m%d.T%H%M')
dst="${dst_prefix}.${stamp}"

if [ ! -e "//'$src'" ]; then
    printf 'error: source dataset %s does not exist\n' "$src" >&2
    exit 1
fi

if [ -e "//'$dst'" ]; then
    printf 'error: backup dataset %s already exists\n' "$dst" >&2
    exit 1
fi

dcp "$src" "$dst"
printf 'Backed up %s -> %s\n' "$src" "$dst"
