#!/usr/bin/env zash
# zos-steplib-runner.sh: Run a command with a scoped STEPLIB (or STEPLIB=NONE
# when Language Environment and compilers are in LNKLST/LPA for faster spawn).
#
# Usage: zos-steplib-runner.sh STEPLIB_VALUE COMMAND [ARGS ...]
#   e.g. zos-steplib-runner.sh NONE make -j4
#        zos-steplib-runner.sh CBC.SCCNCMP:CEE.SCEERUN cc -o app app.c
set -eu

if [ $# -lt 2 ]; then
    printf 'usage: %s STEPLIB_VALUE COMMAND [ARGS ...]\n' "$0" >&2
    exit 2
fi

steplib_val=$1
shift

STEPLIB="$steplib_val" exec "$@"
