# sysinfo builtin over the Linux simulated MVS layer (mvs_sim.c).
[ "$(command -v sysinfo)" = sysinfo ] || exit 77 # needs ./build.sh mvs-paths-linux-asan
ZASH_TEST_SYSINFO=1 "$TSH" <<'END'
sysinfo -s -p
echo "---"
sysinfo -r -p | grep -E '^RMON_(SYSCALLS|CPUTIME_CS|NUMPROC|MAXPROC|OVRPROC|NUMUID|MAXUID|MAXSHRPAGES|CURSHRLIBRGN|MAXSHRLIBRGN|MAXQUEUEDSIGS)='
echo "---"
sysinfo -r | head -n 4
echo "---"
# Forkless command substitution (BI_PURE | BI_WRITER).
out=$(sysinfo -s -p | grep '^SYSNAME=')
echo "sub=$out"
echo "---"
# Process inspection via BPX4GTH (-P pid).
sysinfo -P 0 -p | grep -E '^PROC_(ASID|JOBNAME|LOGIN|THREADS|SYSCALLS|USER_US|SYS_US|MEMLIMIT|MEMUSAGE|OPEN_FDS|CMD)='
pid_out=$(sysinfo -P "$$" -p | sed -n 's/^PROC_PID=//p')
[ "$pid_out" = "$$" ] && echo "proc_self=ok"
sysinfo -P "$$" | grep -q '^fds ' && echo "proc_human=ok"
sysinfo -P abc 2>/dev/null; echo "badpid=$?"
sysinfo -P -1 2>/dev/null; echo "negpid=$?"
sysinfo -P 999999999 2>/dev/null; echo "nopid=$?"
# MVS system symbol substitution (-S template).
sysinfo -S '&SYSNAME..&SYSPLEX..&SYSCLONE.'
sysinfo -p -S 'LPAR=&LPARNAME'
sym_sub=$(sysinfo -S '&SYSNAME-&LPARNAME')
echo "sym_sub=$sym_sub"
sysinfo -S 'plain-text'
sysinfo -S ''
sysinfo -S '&UNKNOWN.ok'
echo "---"
# CPC / LPAR hardware info via CSRSI (-c).
sysinfo -c -p
sysinfo -c
csrsi_sub=$(sysinfo -c -p | grep '^CPC_TYPE=')
echo "csrsi_sub=$csrsi_sub"
sysinfo -Z 2>/dev/null; echo "badopt=$?"
sysinfo extra 2>/dev/null; echo "extra=$?"
END
