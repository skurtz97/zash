#!/usr/bin/env zash
# zos-le-runtime-diag.sh: Run a z/OS C/C++ binary with Language Environment
# memory/storage diagnostics enabled via _CEE_RUNOPTS without modifying the
# binary or JCL.
#
# Usage: zos-le-runtime-diag.sh ./myprog [ARGS ...]
set -eu

if [ $# -lt 1 ]; then
    printf 'usage: %s PROGRAM [ARGS ...]\n' "$0" >&2
    exit 2
fi

le_opts="HEAPCHK(ON,1,0,10,10,1024,0,1024,0),HEAPZONES(8,ABEND),RPTSTG(ON)"
if [ -n "${_CEE_RUNOPTS:-}" ]; then
    le_opts="${_CEE_RUNOPTS},${le_opts}"
fi

_CEE_RUNOPTS="$le_opts" "$@"
