f() { echo "f: $# $1 $2"; }
f; f a; f a b
g() { return 7; }; g; echo $?
h() { echo before; return; echo no; }; h; echo $?
k() { false; }; k; echo $?
p() { echo "$0" | grep -c . ; echo "$#"; }; p x y z
set -- outer; q() { echo "$1"; set -- inner; echo "$1"; }; q arg; echo "$1"
r() { x=changed; }; x=orig; r; echo $x
rec() { [ $1 -le 0 ] && return; echo $1; rec $(($1-1)); }; rec 3
fact() { if [ $1 -le 1 ]; then echo 1; else echo $(($1 * $(fact $(($1-1))))); fi; }; fact 10
o() { echo o1; }; o() { echo o2; }; o
w() { for i in 1 2 3; do [ $i = 2 ] && return 4; echo $i; done; }; w; echo $?
s() ( x=sub; echo $x ); x=main; s; echo $x
t() { echo redirected; } >fout; t; cat fout
u() { cat; }; echo piped | u
aa() { bb; }; bb() { echo bb; }; aa
unset -f o; (o) 2>/dev/null; echo "unset $?"
z() { echo "$@"; }; z "a b" c
z2() { z "$@"; }; z2 'x y' z
e() { exit 9; }; (e); echo "exit in func $?"
l() { while true; do return 2; done; }; l; echo $?
n() { return $1; }; n 0 && echo zero; n 1 || echo one
loop() { for i in 1 2; do inner; echo "after $i"; done; }; inner() { return 0; }; loop
f3() { echo $1; shift; echo $1; }; f3 a b
