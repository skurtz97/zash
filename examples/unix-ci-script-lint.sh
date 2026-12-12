#!/usr/bin/env zash
# unix-ci-script-lint.sh: Check formatting and lint all shell scripts in a
# directory using zashfmt and zshellcheck (suitable for pre-commit or CI).
#
# Usage: unix-ci-script-lint.sh [DIR]
set -eu

dir=${1:-.}
if [ ! -d "$dir" ]; then
    printf 'error: not a directory: %s\n' "$dir" >&2
    exit 2
fi

fmt_bin=${ZASHFMT:-zashfmt}
chk_bin=${ZSHELLCHECK:-zshellcheck}
failed=0

for script in "$dir"/*.sh; do
    [ -f "$script" ] || continue
    if ! "$fmt_bin" -d "$script"; then
        failed=1
    fi
    if ! "$chk_bin" -t lint "$script"; then
        failed=1
    fi
done

if [ "$failed" -ne 0 ]; then
    printf 'Script checks failed\n' >&2
    exit 1
fi
printf 'All scripts in %s passed zashfmt and zshellcheck\n' "$dir"
