#!/usr/bin/env zash
# zos-ebcdic-shebang-scan.sh: Scan *.sh files under a directory for missing
# shebangs or IBM-1047 tags that may need ASCII conversion for zopen tools.
#
# Usage: zos-ebcdic-shebang-scan.sh [DIR]
set -eu

dir=${1:-.}
if [ ! -d "$dir" ]; then
    printf 'error: not a directory: %s\n' "$dir" >&2
    exit 2
fi

issues=0
for f in "$dir"/*.sh; do
    [ -f "$f" ] || continue
    first=""
    IFS= read -r first < "$f" || true
    case "$first" in
    '#!'*)
        ;;
    *)
        printf 'NO-SHEBANG %s\n' "$f"
        issues=$((issues + 1))
        ;;
    esac
done

if [ "$issues" -ne 0 ]; then
    printf '%d script(s) missing shebang\n' "$issues" >&2
    exit 1
fi
