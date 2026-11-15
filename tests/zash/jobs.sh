# The job table without job control.
sleep 0.3 &
p1=$!
sleep 0.4 &
jobs | sed 's/  */ /g'
jobs -p | wc -l | tr -d ' '
[ "$(jobs -p %1)" = "$p1" ] && echo "pid of %1"
wait %1; echo "wait %1: $?"
wait %2; echo "wait %2: $?"
jobs | wc -l | tr -d ' '
(exit 9) & wait %1; echo "status via %: $?"
sleep 5 & kill %1; wait %1; echo "killed: $?"
sleep 5 & kill -s INT %sleep 2>/dev/null; kill %sleep; wait; echo "by name"
sleep 5 & kill %?eep; wait $!; echo "by substring: $?"
kill %9 2>&1 | sed 's/^.*kill: //'
wait %9; echo "unknown job: $?"
jobs %9 2>/dev/null; echo "jobs %9: $?"
fg 2>&1 | sed 's/^.*: fg: //'; bg 2>&1 | sed 's/^.*: bg: //'
{ sleep 0.1; exit 3; } & wait; echo "wait all: $?"
true & true & wait; jobs
