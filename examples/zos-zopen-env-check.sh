#!/usr/bin/env zash
# zos-zopen-env-check.sh: Inspect a z/OS UNIX / zopen environment using zash's
# lazy $ZOS_* system and BPXPRMxx variables (zero extra forks), `steplib -c`,
# `ulimit -M` (MEMLIMIT), and tool availability.
#
# Usage: zos-zopen-env-check.sh
set -eu

printf '=== z/OS UNIX & zopen Environment ===\n'
printf 'OS:            %s\n' "$(uname -a)"
if [ -n "${ZOS_SYSNAME:-}" ]; then
    printf 'System:        %s (Sysplex=%s LPAR=%s Release=%s IPLVol=%s)\n' \
        "$ZOS_SYSNAME" "${ZOS_SYSPLEX:-?}" "${ZOS_LPARNAME:-?}" \
        "${ZOS_RELEASE:-?}" "${ZOS_IPLVOL:-?}"
    printf 'Job/ASID:      %s(%s) ASID=%s\n' \
        "${ZOS_JOBNAME:-?}" "${ZOS_JOBID:-?}" "${ZOS_ASID:-?}"
    printf 'BPXPRMxx:      %s  AUTOCVT=%s  SYSPLEX=%s\n' \
        "${ZOS_BPXPRM:-?}" "${ZOS_AUTOCVT:-?}" "${ZOS_OMVS_SYSPLEX:-?}"
    printf 'OMVS Limits:   MAXPROCSYS=%s MAXPROCUSER=%s MAXFILEPROC=%s MAXTHREADS=%s MAXASSIZE=%s\n' \
        "${ZOS_MAXPROCSYS:-?}" "${ZOS_MAXPROCUSER:-?}" "${ZOS_MAXFILEPROC:-?}" \
        "${ZOS_MAXTHREADS:-?}" "${ZOS_MAXASSIZE:-?}"
fi
printf '_BPXK_AUTOCVT: %s\n' "${_BPXK_AUTOCVT:-<unset>}"
printf '_CEE_RUNOPTS:  %s\n' "${_CEE_RUNOPTS:-<unset>}"
printf 'STEPLIB:       %s\n' "${STEPLIB:-<unset>}"
printf 'TMPDIR:        %s\n' "${TMPDIR:-<unset>}"

if memlim=$(ulimit -M 2>/dev/null); then
    printf 'MEMLIMIT:      %s\n' "$memlim"
fi

if [ "${_BPXK_AUTOCVT:-}" != "ON" ]; then
    printf 'WARN: _BPXK_AUTOCVT is not ON; ASCII auto-conversion may fail\n' >&2
fi

if command -v steplib >/dev/null 2>&1; then
    printf '\n=== STEPLIB Catalog Check ===\n'
    steplib -c || true
fi

printf '\n=== Tool Availability ===\n'
for tool in zash zashcheck zashfmt ibm-clang ninja git; do
    if loc=$(command -v "$tool" 2>/dev/null); then
        printf 'OK      %-12s %s\n' "$tool" "$loc"
    else
        printf 'MISSING %-12s\n' "$tool"
    fi
done
