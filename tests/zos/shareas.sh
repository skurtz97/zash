# z/OS: with _BPX_SHAREAS=YES a spawned child shares the shell's address
# space; with NO it gets its own.  xasid is the ps(1) address space id.
me=$(ps -o xasid= -p $$ | tr -d ' ')
_BPX_SHAREAS=YES; export _BPX_SHAREAS
child=$(/bin/sh -c 'ps -o xasid= -p $$' | tr -d ' ')
[ "$child" = "$me" ] && echo "YES: same address space" || echo "YES: different ($me $child)"
_BPX_SHAREAS=NO
child=$(/bin/sh -c 'ps -o xasid= -p $$' | tr -d ' ')
[ "$child" != "$me" ] && echo "NO: own address space" || echo "NO: shared"
# A subshell is a fork(): always its own address space.
child=$( (ps -o xasid= -p $(/bin/sh -c 'echo $PPID')) | tr -d ' ')
[ "$child" != "$me" ] && echo "fork: own address space" || echo "fork: shared"
