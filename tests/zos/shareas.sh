# z/OS: with _BPX_SHAREAS=YES a spawned child shares the shell's address
# space; with NO it gets its own.  xasid is the ps(1) address space id.
# Look at a live /bin/sleep rather than asking /bin/sh to run ps: /bin/sh
# has the sticky bit on z/OS, and spawn() is required to give such a file
# its own address space regardless of _BPX_SHAREAS.
asid_of() { ps -o xasid= -p "$1" | tr -d ' '; }
me=$(asid_of $$)
_BPX_SHAREAS=YES; export _BPX_SHAREAS
/bin/sleep 1 & child=$!
shared=$(asid_of "$child")
wait "$child"
[ "$shared" = "$me" ] && echo "YES: same address space" || echo "YES: different ($me $shared)"
_BPX_SHAREAS=NO
/bin/sleep 1 & child=$!
own=$(asid_of "$child")
wait "$child"
[ "$own" != "$me" ] && echo "NO: own address space" || echo "NO: shared"
# A subshell is a fork(): always its own address space.
child=$(
    /bin/sleep 1 & p=$!
    asid_of "$p"
    wait "$p"
)
[ "$child" != "$me" ] && echo "fork: own address space" || echo "fork: shared"
