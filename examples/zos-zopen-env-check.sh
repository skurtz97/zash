#!/usr/bin/env zash
# zos-zopen-env-check.sh: Inspect a z/OS UNIX / zopen community environment
# for ASCII auto-conversion settings, STEPLIB, and core development tools.
#
# Usage: zos-zopen-env-check.sh
set -eu

printf '=== z/OS UNIX & zopen Environment ===\n'
printf 'OS:            %s\n' "$(uname -a)"
printf '_BPXK_AUTOCVT: %s\n' "${_BPXK_AUTOCVT:-<unset>}"
printf '_CEE_RUNOPTS:  %s\n' "${_CEE_RUNOPTS:-<unset>}"
printf 'STEPLIB:       %s\n' "${STEPLIB:-<unset>}"
printf 'TMPDIR:        %s\n' "${TMPDIR:-<unset>}"

if [ "${_BPXK_AUTOCVT:-}" != "ON" ]; then
    printf 'WARN: _BPXK_AUTOCVT is not ON; ASCII auto-conversion may fail\n' >&2
fi

printf '\n=== Tool Availability ===\n'
for tool in zash zashcheck zashfmt ibm-clang lua ninja git; do
    if loc=$(command -v "$tool" 2>/dev/null); then
        printf 'OK      %-12s %s\n' "$tool" "$loc"
    else
        printf 'MISSING %-12s\n' "$tool"
    fi
done
