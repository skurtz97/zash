#!/usr/bin/env zash
# zos-batch-bpxbatch-wrapper.sh: Standard wrapper for running a UNIX workload
# under BPXBATCH or AOPBATCH with timestamps, structured logging, and clean
# exit-code propagation back to JES.
#
# Usage (from JCL PARM='SH /path/to/zos-batch-bpxbatch-wrapper.sh ...'):
#   zos-batch-bpxbatch-wrapper.sh WORKDIR COMMAND [ARGS ...]
set -eu

if [ $# -lt 2 ]; then
    printf 'usage: %s WORKDIR COMMAND [ARGS ...]\n' "$0" >&2
    exit 12
fi

workdir=$1
shift

log() {
    printf '[%s] %s\n' "$(date '+%Y-%m-%d %H:%M:%S')" "$1"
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
