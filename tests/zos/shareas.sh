# z/OS: with _BPX_SHAREAS=YES a spawned child shares the shell's address
# space; with NO it gets its own.  xasid is the ps(1) address space id.
# ps cannot write to a pipe the shell made two spawns up (issue #1), so
# each child writes its address space id to a file and the shell reads it.
asid() { "$@" >asid.out 2>/dev/null; tr -d ' ' <asid.out; }
me=$(ps -o xasid= -p $$ | tr -d ' ')
_BPX_SHAREAS=YES; export _BPX_SHAREAS
child=$(asid /bin/sh -c 'ps -o xasid= -p $$')
[ "$child" = "$me" ] && echo "YES: same address space" || echo "YES: different ($me $child)"
_BPX_SHAREAS=NO
child=$(asid /bin/sh -c 'ps -o xasid= -p $$')
[ "$child" != "$me" ] && echo "NO: own address space" || echo "NO: shared"
# A subshell is a fork(): always its own address space.
child=$( (ps -o xasid= -p $(/bin/sh -c 'echo $PPID') >asid.out 2>/dev/null); tr -d ' ' <asid.out )
[ "$child" != "$me" ] && echo "fork: own address space" || echo "fork: shared"
