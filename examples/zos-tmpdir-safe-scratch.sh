#!/usr/bin/env zash
# zos-tmpdir-safe-scratch.sh: Create a scratch directory under ${TMPDIR:-$HOME/tmp}
# rather than /tmp (which is often a small TFS on z/OS), run a command with
# TMPDIR exported to it, and clean up safely on exit.
#
# Usage: zos-tmpdir-safe-scratch.sh COMMAND [ARGS ...]
set -eu

if [ $# -lt 1 ]; then
    printf 'usage: %s COMMAND [ARGS ...]\n' "$0" >&2
    exit 2
fi

base="${TMPDIR:-$HOME/tmp}"
mkdir -p -- "$base"
work="${base}/zash-work.$$"
mkdir -p -- "$work"

cleanup() {
    rm -rf -- "${work:?}"
}
trap 'cleanup' EXIT

TMPDIR="$work" "$@"
