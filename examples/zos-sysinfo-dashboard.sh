#!/usr/bin/env zash
# zos-sysinfo-dashboard.sh: Zero-fork z/OS LPAR, job, OMVS/BPXPRMxx, MEMLIMIT,
# STEPLIB, and TIOT DD dashboard using zash's lazy $ZOS_* dynamic variables
# (read directly from CVT, ECVT, ASCB, JSAB, SMCA, UCB, and __get_system_settings)
# plus //DD:* globbing and `alloc -p`.
#
# Usage: zos-sysinfo-dashboard.sh
set -eu

printf '=== z/OS System & Job Identity ===\n'
printf 'SYSNAME:      %s\n' "${ZOS_SYSNAME:-<non-z/OS>}"
printf 'SYSPLEX:      %s\n' "${ZOS_SYSPLEX:-<non-z/OS>}"
printf 'SYSCLONE:     %s\n' "${ZOS_SYSCLONE:-<non-z/OS>}"
printf 'LPARNAME:     %s\n' "${ZOS_LPARNAME:-<non-z/OS>}"
printf 'SMFID:        %s\n' "${ZOS_SMFID:-<non-z/OS>}"
printf 'RELEASE:      %s\n' "${ZOS_RELEASE:-<non-z/OS>}"
printf 'IPLVOL:       %s\n' "${ZOS_IPLVOL:-<non-z/OS>}"
printf 'JOBNAME:      %s\n' "${ZOS_JOBNAME:-<non-z/OS>}"
printf 'JOBID:        %s\n' "${ZOS_JOBID:-<non-z/OS>}"
printf 'ASID:         %s\n' "${ZOS_ASID:-<non-z/OS>}"

printf '\n=== OMVS / BPXPRMxx Settings ===\n'
printf 'BPXPRM:       %s\n' "${ZOS_BPXPRM:-<non-z/OS>}"
printf 'AUTOCVT:      %s\n' "${ZOS_AUTOCVT:-<non-z/OS>}"
printf 'OMVS_SYSPLEX: %s\n' "${ZOS_OMVS_SYSPLEX:-<non-z/OS>}"
printf 'MAXPROCSYS:   %s\n' "${ZOS_MAXPROCSYS:-<non-z/OS>}"
printf 'MAXPROCUSER:  %s\n' "${ZOS_MAXPROCUSER:-<non-z/OS>}"
printf 'MAXFILEPROC:  %s\n' "${ZOS_MAXFILEPROC:-<non-z/OS>}"
printf 'MAXTHREADS:   %s\n' "${ZOS_MAXTHREADS:-<non-z/OS>}"
printf 'MAXASSIZE:    %s\n' "${ZOS_MAXASSIZE:-<non-z/OS>}"
if memlim=$(ulimit -M 2>/dev/null); then
    printf 'MEMLIMIT:     %s\n' "$memlim"
fi

if command -v steplib >/dev/null 2>&1; then
    printf '\n=== STEPLIB ===\n'
    steplib -c || true
fi

dd_path() {
    alloc -p "$1" 2>/dev/null || printf '?'
}

if command -v alloc >/dev/null 2>&1; then
    printf '\n=== Allocated TIOT DDs ===\n'
    dd_count=0
    for d in //DD:*; do
        if [[ -e "$d" ]]; then
            name=${d#//DD:}
            printf '  %-8s  %s\n' "$name" "$(dd_path "$name")"
            dd_count=$((dd_count + 1))
        fi
    done
    printf 'Total DDs: %d\n' "$dd_count"
fi
