#!/usr/bin/env zash
# zos-zoau-dataset-space-report.sh: List datasets matching a pattern via ZOAU
# dls -s and summarize used vs allocated space per dataset. Requires IBM ZOAU.
#
# Usage: zos-zoau-dataset-space-report.sh 'USER.*'
set -eu

if [ $# -ne 1 ]; then
    printf 'usage: %s DSN_PATTERN\n' "$0" >&2
    exit 2
fi

if ! command -v dls >/dev/null 2>&1; then
    printf 'error: ZOAU dls not found in PATH\n' >&2
    exit 127
fi

pattern=$1
printf '%-44s %-4s %-4s %10s %10s\n' "DATASET" "ORG" "FM" "USED" "ALLOC"
dls -s "$pattern" | awk '{
    printf "%-44s %-4s %-4s %10s %10s\n", $1, $2, $3, $6, $7
}'
