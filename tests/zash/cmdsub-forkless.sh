# shellcheck disable=SC2034,SC2030,SC2031,SC2016
# $(function) runs without a fork, and must look exactly like a subshell.
# Whatever it cannot put back forks at that point: the output is then
# what came before the fork followed by what the child wrote.

# Variables, through the function's own scope, locals, temporaries.
f() { x=inner; echo "f:$1"; }
v=$(f a); echo "1 v=$v x=${x-unset}"
x=global
l() { local x; x=local; y=set; echo "in:$x"; }
w=$(l); echo "2 w=$w x=$x y=${y-unset}"
cnt=0; inc() { cnt=$((cnt + 1)); echo $cnt; }
for i in 1 2 3; do c=$(inc); done; echo "3 c=$c cnt=$cnt"
ro() { readonly z=1; echo ro; }
r=$(ro); z=2 && echo "4 z=$z"
ex() { export EXP=1; env | grep -c '^EXP='; }
echo "5 ex=$(ex) parent=$(env | grep -c '^EXP=')"

# Options, the directory, getopts, $_ and the exit status.
m() { set -u; set -f; echo "$-"; }
o=$(m); case $- in *u* | *f*) echo "6 leaked: $-" ;; *) echo "6 options kept" ;; esac
here=$(pwd)
g() { cd / && pwd; }
echo "7 $(g) $([ "$(pwd)" = "$here" ] && echo same)"
set -- -ab
getopts ab opt; echo "8 first=$opt"
gg() { OPTIND=1; getopts ab o2; echo "$o2"; }
q=$(gg); getopts ab opt; echo "8 inner=$q next=$opt"
k() { exit 7; }
s=$(k); echo "9 status=$?"
e() { false; }
s=$(e); echo "9 false=$?"
se() { set -e; false; echo not reached; }
s=$(se); echo "9 errexit=$? [$s]"

# Output: builtins and redirections of descriptor 1 on them.
w1() { printf 'to file\n' >wfile; echo kept; }
y=$(w1); echo "10 y=$y file=$(cat wfile)"
w2() { echo out; echo err >&2; }
y=$(w2 2>/dev/null); echo "10 y=$y"

# What forks: an external command, a pipeline, a redirected group, a
# function definition, a trap, a background job.  Output keeps its order.
h() { echo before; /bin/echo external; echo after; }
echo "11 [$(h)]"
p() { echo a; echo b | tr b B; echo c; }
echo "12 [$(p)]"
grp() { echo one; { echo two; } >gfile; echo three; cat gfile; }
echo "13 [$(grp)]"
def() { echo pre; inner() { echo inner; }; inner; }
echo "14 [$(def)] $(command -v inner || echo none)"
tr1() { trap 'echo bye' EXIT; echo body; }
echo "15 [$(tr1)]"
bg() { echo pre; sleep 0 & wait; echo post; }
echo "16 [$(bg)]"
big() { echo start; i=0; while [ $i -lt 2000 ]; do echo "line $i"; i=$((i + 1)); done | /bin/cat | tail -1; }
echo "17 [$(big)]"
xf() { cnt2=5; /bin/true; cnt2=6; exit 3; }
cnt2=0; s=$(xf); echo "18 status=$? cnt2=$cnt2"
ce() { echo pre; command eval '/bin/echo via-command-eval'; echo post; }
echo "19 [$(ce)]"

# Nesting, and the trap a signal sets off waits until the end.
outer() { echo "o:$(f n)"; }
echo "20 $(outer)"
deep() { if [ "$1" -gt 0 ]; then echo "$1 $(deep $(($1 - 1)))"; else echo 0; fi; }
echo "21 $(deep 30 | wc -w | tr -d ' ')"
trap 'echo trapped' USR1
sig() { kill -USR1 $$; echo sent; }
echo "22 [$(sig)]"
trap - USR1

# hash -r inside $(func) must not clear the parent's command hash table.
ls >/dev/null
hr() { hash -r; }
_=$(hr)
echo "23 hash=$(hash | grep -c '/ls$')"

# $_ is hidden state: a forkless $(func) puts back both short inline and long
# heap values, alternating between them.
short_value=short-value
long_value=0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-long
arg_restore() { set -- inner; echo "inside:$_"; }
set -- "$short_value"
out1=$(arg_restore); got1=$_
set -- "$long_value"
out2=$(arg_restore); got2=$_
set -- "$short_value"
out3=$(arg_restore); got3=$_
if [ "$got1" = "$short_value" ] && [ "$got2" = "$long_value" ] &&
    [ "$got3" = "$short_value" ]; then
    echo "24 underscore short/long/short kept: $out1"
else
    echo "24 underscore lost: [$got1] [${#got2}] [$got3]"
fi

# $RANDOM, $SECONDS and $_ are all restored after a forkless $(func).
hidden_restore() { RANDOM=1; SECONDS=42; set -- inner; echo "inside:$_"; }
RANDOM=7; SECONDS=1000; set -- outer
before_random=$RANDOM
RANDOM=7
hidden_out=$(hidden_restore)
after_random=$RANDOM
got_underscore=$_
if [ "$before_random" = "$after_random" ]; then
    random_result=kept
else
    random_result=lost
fi
if [ "$SECONDS" -ge 1000 ]; then
    seconds_result=kept
else
    seconds_result=lost
fi
echo "25 hidden rand=$random_result sec=$seconds_result us=$got_underscore [$hidden_out]"
