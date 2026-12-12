#!/usr/bin/env zash
# zos-zoau-job-submit-and-wait.sh: Submit a JCL dataset or UNIX file via ZOAU
# jsub, poll jls until the job completes, print JESMSGLG via pjdd, and exit
# non-zero if MAXCC is not 0000. Requires IBM ZOAU.
#
# Usage: zos-zoau-job-submit-and-wait.sh JCL_PATH_OR_DSN [TIMEOUT_SEC]
set -eu

if [ $# -lt 1 ] || [ $# -gt 2 ]; then
    printf 'usage: %s JCL_PATH_OR_DSN [TIMEOUT_SEC]\n' "$0" >&2
    exit 2
fi

for tool in jsub jls pjdd; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        printf 'error: ZOAU %s not found in PATH\n' "$tool" >&2
        exit 127
    fi
done

jcl=$1
timeout=${2:-120}

jobid=$(jsub "$jcl")
printf 'Submitted %s -> %s\n' "$jcl" "$jobid"

elapsed=0
status=""
cc=""
while [ "$elapsed" -lt "$timeout" ]; do
    line=$(jls "$jobid" | head -n 1)
    status=$(printf '%s\n' "$line" | awk '{print $4}')
    cc=$(printf '%s\n' "$line" | awk '{print $5}')
    case "$status" in
    CC|ABEND|JCLERR|CANCELED)
        break
        ;;
    esac
    sleep 2
    elapsed=$((elapsed + 2))
done

printf 'Job %s finished: %s %s\n' "$jobid" "$status" "$cc"
pjdd "$jobid" JESMSGLG || true

if [ "$status" != "CC" ] || [ "$cc" != "0000" ]; then
    exit 1
fi
