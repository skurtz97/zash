#!/usr/bin/env zash
# zos-zoau-oper-cmd-audit.sh: Capture read-only z/OS operator display commands
# via ZOAU opercmd into a timestamped audit log under ${TMPDIR:-$HOME/tmp}.
# Requires IBM ZOAU and OPERCMDS authority.
#
# Usage: zos-zoau-oper-cmd-audit.sh [OUTFILE]
set -eu

if ! command -v opercmd >/dev/null 2>&1; then
    printf 'error: ZOAU opercmd not found in PATH\n' >&2
    exit 127
fi

base="${TMPDIR:-$HOME/tmp}"
mkdir -p -- "$base"
stamp=$(date '+%Y%m%d-%H%M%S')
out=${1:-"${base}/oper-audit-${stamp}.log"}

{
    printf '=== Operator Audit %s ===\n' "$stamp"
    for cmd in "D IPLINFO" "D PARMLIB" "D PROG,LNKLST"; do
        printf '\n--- %s ---\n' "$cmd"
        opercmd "$cmd"
    done
} > "$out"

printf 'Wrote operator audit to %s\n' "$out"
