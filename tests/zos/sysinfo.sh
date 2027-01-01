# z/OS: the sysinfo builtin (system control blocks + BPX4RMG resource monitor).
sysinfo >/dev/null && echo "default: ok"
sysinfo -r | grep -q '^OMVS syscalls:' && echo "human_rmon: ok"
sysinfo -r | grep -q '^processes ' && echo "human_proc: ok"
sysinfo -s -p | grep -q '^SYSNAME=' && echo "sys_p: ok"
sysinfo -s -p | grep -q '^RMON_' || echo "sys_no_rmon: ok"
sysinfo -r -p | grep -q '^SYSNAME=' || echo "rmon_no_sys: ok"
# Validate numeric BPX4RMG values and basic invariants via forkless $(...).
rmon_out=$(sysinfo -r -p)
maxp=$(printf '%s\n' "$rmon_out" | sed -n 's/^RMON_MAXPROC=//p')
nump=$(printf '%s\n' "$rmon_out" | sed -n 's/^RMON_NUMPROC=//p')
maxu=$(printf '%s\n' "$rmon_out" | sed -n 's/^RMON_MAXUID=//p')
numu=$(printf '%s\n' "$rmon_out" | sed -n 's/^RMON_NUMUID=//p')
sysc=$(printf '%s\n' "$rmon_out" | sed -n 's/^RMON_SYSCALLS=//p')
maxsl=$(printf '%s\n' "$rmon_out" | sed -n 's/^RMON_MAXSHRLIBRGN=//p')
cursl=$(printf '%s\n' "$rmon_out" | sed -n 's/^RMON_CURSHRLIBRGN=//p')
maxqs=$(printf '%s\n' "$rmon_out" | sed -n 's/^RMON_MAXQUEUEDSIGS=//p')
[ "$maxp" -gt 0 ] && [ "$nump" -ge 1 ] && [ "$nump" -le "$maxp" ] && echo "proc_bounds: ok"
[ "$maxu" -gt 0 ] && [ "$numu" -ge 1 ] && [ "$numu" -le "$maxu" ] && echo "uid_bounds: ok"
[ "$maxsl" -gt 0 ] && [ "$cursl" -le "$maxsl" ] && [ "$maxqs" -gt 0 ] && echo "tail_bounds: ok"
case $sysc in [0-9]*) echo "syscalls_num: ok" ;; esac
# Per-process metrics via BPX4GTH (-P pid).
proc_out=$(sysinfo -P "$$" -p)
ppid_got=$(printf '%s\n' "$proc_out" | sed -n 's/^PROC_PID=//p')
[ "$ppid_got" = "$$" ] && echo "proc_pid: ok"
proc0_pid=$(sysinfo -P 0 -p | sed -n 's/^PROC_PID=//p')
[ "$proc0_pid" = "$$" ] && echo "proc_zero: ok"
printf '%s\n' "$proc_out" | grep -q '^PROC_JOBNAME=.' && echo "proc_job: ok"
printf '%s\n' "$proc_out" | grep -q '^PROC_ASID=[0-9A-F][0-9A-F][0-9A-F][0-9A-F]$' && echo "proc_asid: ok"
open_fds=$(printf '%s\n' "$proc_out" | sed -n 's/^PROC_OPEN_FDS=//p')
[ "$open_fds" -ge 1 ] && echo "proc_fds: ok"
sysinfo -P "$$" | grep -q '^pid ' && echo "proc_human: ok"
sysinfo -P abc 2>/dev/null; echo "badpid=$?"
sysinfo -P -1 2>/dev/null; echo "negpid=$?"
sysinfo -P 999999999 2>/dev/null; echo "nopid=$?"
# MVS system symbol substitution via ASASYMBF (-S template).
sn=$(sysinfo -s -p | sed -n 's/^SYSNAME=//p')
sym_sn=$(sysinfo -S '&SYSNAME.')
[ "$sym_sn" = "$sn" ] && echo "sym_sysname: ok"
sym_p=$(sysinfo -p -S '&SYSNAME.')
[ "$sym_p" = "SYMBOL=$sn" ] && echo "sym_parseable: ok"
sym_dt=$(sysinfo -S '&YYMMDD.')
case $sym_dt in [0-9][0-9][0-9][0-9][0-9][0-9]) echo "sym_yymmdd: ok" ;; esac
sym_lit=$(sysinfo -S 'literal-only')
[ "$sym_lit" = 'literal-only' ] && echo "sym_literal: ok"
sym_empty=$(sysinfo -S '')
[ -z "$sym_empty" ] && echo "sym_empty: ok"
# CPC / LPAR hardware info via CSRSI (-c).
csrsi_out=$(sysinfo -c -p)
printf '%s\n' "$csrsi_out" | grep -Eq '^CPC_VARIETY=(MACHINE|LPAR|VM)$' && echo "csrsi_variety: ok"
printf '%s\n' "$csrsi_out" | grep -q '^CPC_TYPE=[0-9][0-9][0-9][0-9]$' && echo "csrsi_type: ok"
printf '%s\n' "$csrsi_out" | grep -q '^CPC_MANUFACTURER=.' && echo "csrsi_mfg: ok"
sysinfo -c | grep -q '^cpc ' && echo "csrsi_human: ok"
sysinfo -Z 2>/dev/null; echo "badopt=$?"
sysinfo extra 2>/dev/null; echo "extra=$?"
