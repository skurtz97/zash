#!/usr/bin/env zash
# zos-jcl-return-code-gate.sh: Run a UNIX script/command and map its exit code
# to standard mainframe JCL condition codes: 0 (OK), 4 (WARNING), 8 (ERROR),
# 12 (SEVERE).
#
# Usage: zos-jcl-return-code-gate.sh COMMAND [ARGS ...]
set -eu

if [ $# -lt 1 ]; then
    printf 'usage: %s COMMAND [ARGS ...]\n' "$0" >&2
    exit 12
fi

rc=0
"$@" || rc=$?

case "$rc" in
0)
    exit 0
    ;;
1)
    printf 'WARNING: command exited 1 -> JCL RC=4\n' >&2
    exit 4
    ;;
2)
    printf 'ERROR: command exited 2 -> JCL RC=8\n' >&2
    exit 8
    ;;
*)
    printf 'SEVERE: command exited %d -> JCL RC=12\n' "$rc" >&2
    exit 12
    ;;
esac
