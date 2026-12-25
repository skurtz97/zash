#!/usr/bin/env zash
# zos-withdd-read.sh: Showcase zash's scoped `withdd` block with multiple DDs,
# TIOT //DD:* globbing, `alloc -p`, MVS file tests, and lazy $ZOS_* variables
# read directly from MVS control blocks (CVT, ECVT, ASCB, JSAB, UCB).
#
# Usage: zos-withdd-read.sh 'SYS1.PARMLIB(IEASYS00)' [LINES]
set -eu
set -o pipefail

if [ $# -lt 1 ] || [ $# -gt 2 ]; then
    printf 'usage: %s DSN [LINES]\n' "$0" >&2
    exit 2
fi

dsn=$1
lines=${2:-15}

printf 'System=%s Sysplex=%s Clone=%s LPAR=%s Release=%s IPLVol=%s\n' \
    "${ZOS_SYSNAME:-?}" "${ZOS_SYSPLEX:-?}" "${ZOS_SYSCLONE:-?}" \
    "${ZOS_LPARNAME:-?}" "${ZOS_RELEASE:-?}" "${ZOS_IPLVOL:-?}"
printf 'Job=%s(%s) ASID=%s\n' \
    "${ZOS_JOBNAME:-?}" "${ZOS_JOBID:-?}" "${ZOS_ASID:-?}"

dd_path() {
    alloc -p "$1"
}

inspect_and_read() {
    local d
    printf 'Allocated ZIN* DDs in TIOT:\n'
    for d in //DD:ZIN*; do
        if [[ -e "$d" ]]; then
            printf '  %-12s -> %s\n' "$d" "$(dd_path "${d#//DD:}")"
        fi
    done

    if [[ ! -s //DD:ZIN ]]; then
        printf '(empty dataset)\n'
        return 0
    fi
    printf '--- first %s lines of %s ---\n' "$lines" "$(dd_path ZIN)"
    head -n "$lines" < //DD:ZIN
}

# All DDs are freed in reverse order on return, error, or interrupt.
withdd "ZIN=${dsn}:shr" "ZINDUM=dummy" -- inspect_and_read
