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
sysinfo -Z 2>/dev/null; echo "badopt=$?"
sysinfo extra 2>/dev/null; echo "extra=$?"
END
