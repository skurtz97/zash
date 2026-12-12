#!/usr/bin/env zash
# zos-dataset-exists-and-backup.sh: Check that an MVS dataset exists before
# copying it to a timestamped backup dataset. Uses ZOAU dcp when available to
# preserve DCB attributes (RECFM/LRECL/DSORG), falling back to IBM /bin/cp.
#
# Usage: zos-dataset-exists-and-backup.sh USER.CONFIG.DATA USER.CONFIG.BAK
set -eu

if [ $# -ne 2 ]; then
    printf 'usage: %s SRC_DSN DST_PREFIX\n' "$0" >&2
    exit 2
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

if command -v dcp >/dev/null 2>&1; then
    dcp "$src" "$dst"
else
    /bin/cp "//'$src'" "//'$dst'"
fi
printf 'Backed up %s -> %s\n' "$src" "$dst"
