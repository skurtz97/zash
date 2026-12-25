#!/usr/bin/env zash
# zos-steplib-runner.sh: Scope STEPLIB for a single command using zash's
# built-in `steplib` command (including optional `-c` catalog verification of
# every STEPLIB dataset before launch, or STEPLIB=NONE for LNKLST/LPA speed).
#
# Usage:
#   zos-steplib-runner.sh -c
#   zos-steplib-runner.sh STEPLIB_VALUE COMMAND [ARGS ...]
#   e.g. zos-steplib-runner.sh NONE ./build.sh
#        zos-steplib-runner.sh CBC.SCCNCMP:CEE.SCEERUN cc -o app app.c
set -eu

if [ $# -eq 1 ] && [ "$1" = "-c" ]; then
    if command -v steplib >/dev/null 2>&1; then
        steplib -c
    else
        printf 'STEPLIB=%s\n' "${STEPLIB:-<unset>}"
    fi
    exit 0
fi

if [ $# -lt 2 ]; then
    printf 'usage: %s -c | STEPLIB_VALUE COMMAND [ARGS ...]\n' "$0" >&2
    exit 2
fi

steplib_val=$1
shift

if command -v steplib >/dev/null 2>&1; then
    steplib "$steplib_val" -- "$@"
else
    STEPLIB="$steplib_val" exec "$@"
fi
