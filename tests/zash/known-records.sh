# A command that runs again finds the variable or command it found before.
# What the name means can have changed in between.
show() { echo "${v-unset} ${v:-none} $((v + 1))"; }
show; v=5; show; unset v; show; v=7; show
f() { local v=1; show; v=2; show; }; f; show
(v=sub; echo "$v"); show
set_v() { v=$1; }; for i in 1 2 3; do set_v $i; show; [ $i = 2 ] && unset v; done; show
typeset -i v; set_v 3+4; show; unset v; set_v 3+4; echo "$v"; v=1
incr() { n=$((n + 1)); : $((m += n, k++)); }; incr; incr; unset n; incr; echo "$n $m $k"
readonly r=1; g() { r=2; }; (g; echo no) 2>/dev/null; echo "r=$r $?"
run() { cmd a; }
cmd() { echo "one $1"; }; run; cmd() { echo "two $1"; }; run
unset -f cmd; run 2>/dev/null; echo "gone $?"
mkdir a b; echo 'echo from a' >a/cmd; echo 'echo from b' >b/cmd; chmod +x a/cmd b/cmd
old=$PATH; PATH=$PWD/a:$old; run; PATH=$PWD/b:$old; run; hash -r; run
PATH=$PWD/a:$old command cmd; run; cmd() { echo "three $1"; }; run; command cmd
e() { echo() { command echo "wrapped $*"; }; }; w() { echo hi; }; w; e; w; unset -f echo; w
d() { $c v2=$v; }; c=:; w2='a b'; v='x y'; c=export; d; command echo "$v2"
q() { export z=$w2; command export z3=$w2; }; q; echo "$z $z3"
for x in RANDOM; do s() { t=$RANDOM; }; s; unset RANDOM; s; echo "[$t]"; done
a=1 b=2 c=$a; echo "$a$b$c"; u=~; [ "$u" = "$HOME" ] && echo tilde; p=a:~; echo "${p#a:}" | { read h; [ "$h" = "$HOME" ] && echo tilde2; }
