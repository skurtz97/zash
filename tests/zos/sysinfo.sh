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
sysinfo -Z 2>/dev/null; echo "badopt=$?"
sysinfo extra 2>/dev/null; echo "extra=$?"
