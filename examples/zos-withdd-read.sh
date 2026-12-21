#!/usr/bin/env zash
# zos-withdd-read.sh: Use zash's scoped `withdd` builtin to allocate an MVS
# dataset into a DD, run a command against //DD:ZIN, and automatically free
# the DD on return or error (no manual trap needed).
#
# Usage: zos-withdd-read.sh 'SYS1.PARMLIB(IEASYS00)'
set -eu

if [ $# -ne 1 ]; then
    printf 'usage: %s DSN\n' "$0" >&2
    exit 2
fi

dsn=$1
printf 'System=%s Sysplex=%s Clone=%s LPAR=%s\n' \
    "${ZOS_SYSNAME:-?}" "${ZOS_SYSPLEX:-?}" \
    "${ZOS_SYSCLONE:-?}" "${ZOS_LPARNAME:-?}"

read_member() {
    head -n 10 < //DD:ZIN
}

withdd "ZIN=${dsn}:shr" -- read_member
