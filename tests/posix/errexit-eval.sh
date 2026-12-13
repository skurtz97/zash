# errexit is off for every command of an eval or dot file whose status is
# tested, and break, continue and return leave eval and dot at once
# (FreeBSD set-e/eval1, set-e/not2, builtins/eval1, eval7, break1).
set -e
eval false || echo "eval false || ...: survived"
! eval false
! eval 'false
'
if eval 'false; true'; then echo "if eval: survived"; fi
set +e
while :; do
    eval "break
echo not-reached-1"
    echo not-reached-2
done
for i in 1 2; do
    eval "continue; echo not-reached-3"
done
echo 'break; echo not-reached-4' > dotbreak
while :; do
    . ./dotbreak
    echo not-reached-5
done
f() { eval 'return 3; echo not-reached-6'; }
f
echo "eval return: $?"
# `! return` returns the status it was given; `!` never runs.
g() { ! return $1; }
g 0; echo "! return 0: $?"
g 1; echo "! return 1: $?"
h() { while return 4; do echo not-reached-7; done; }
h; echo "while return 4: $?"
# A bare exit in a trap action exits with the status from before it.
$TSH -c 'trap "false; exit" 0; true'; echo "exit in EXIT trap: $?"
$TSH -c 'trap "false; exit" 0; exit 5'; echo "exit 5 then trap: $?"
