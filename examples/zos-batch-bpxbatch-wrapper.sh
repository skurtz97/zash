#!/usr/bin/env zash
# zos-batch-bpxbatch-wrapper.sh: Standard wrapper for running a UNIX workload
# under BPXBATCH or AOPBATCH with zash's `pipefail`, `msgid` (ZSHnnnnE IDs in
# JES job logs), `jobnames` (per-command SDSF/SMF 30 job names), and $ZOS_*
# job context in structured timestamps.
#
# Usage (from JCL PARM='SH /path/to/zos-batch-bpxbatch-wrapper.sh ...'):
#   zos-batch-bpxbatch-wrapper.sh WORKDIR COMMAND [ARGS ...]
set -eu
set -o pipefail
set -o msgid 2>/dev/null || true
set -o jobnames 2>/dev/null || true

if [ $# -lt 2 ]; then
    printf 'usage: %s WORKDIR COMMAND [ARGS ...]\n' "$0" >&2
    exit 12
fi

workdir=$1
shift

log() {
    printf '[%s %s/%s] %s\n' \
        "$(date '+%Y-%m-%d %H:%M:%S')" \
        "${ZOS_SYSNAME:-UNIX}" "${ZOS_JOBID:-$$}" "$1"
}

cd "$workdir" || {
    log "FATAL: cannot chdir to $workdir" >&2
    exit 12
}

log "START: $*"
if "$@"; then
    log "END: RC=0"
    exit 0
else
    rc=$?
    log "END: FAILED RC=$rc" >&2
    exit "$rc"
fi
