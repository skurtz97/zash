#!/usr/bin/env zash
# zos-profile-check.sh: Validate /etc/profile or ~/.zashrc syntax and lint rules
# with zash -n and zshellcheck before activating changes (prevents SSH lockouts).
#
# Usage: zos-profile-check.sh [FILE ...]
set -eu

if [ $# -eq 0 ]; then
    set -- /etc/profile "$HOME/.zashrc"
fi

chk=${ZSHELLCHECK:-zshellcheck}
failed=0

for f in "$@"; do
    if [ ! -f "$f" ]; then
        printf 'skip (missing): %s\n' "$f"
        continue
    fi
    if zash -n "$f"; then
        printf 'SYNTAX OK: %s\n' "$f"
    else
        printf 'SYNTAX ERROR: %s\n' "$f" >&2
        failed=1
    fi
    if command -v "$chk" >/dev/null 2>&1; then
        "$chk" -t lint "$f" || failed=1
    fi
done

exit "$failed"
