# Functions.
f() { echo "args=$# 1=$1"; }
f; f a; f "a b" c
g() { return; }; false; g; echo "bare return keeps \$?=$?"
h() { false; return; }; h; echo "return after false=$?"
rec() { [ "$1" -le 0 ] && return 0; echo "$1"; rec $(($1 - 1)); }; rec 3
outer() { inner() { echo inner-defined; }; }; outer; inner
x=global; s() { x=changed; }; s; echo "$x"
set -- p1 p2; p() { echo "$1"; }; p q1; echo "$1"
v() { echo "$0" | sed 's|.*/||'; }; v
c() { echo "$@"; shift; echo "$@"; }; c 1 2 3
u() { unset -f u; echo "unset self"; }; u; type u >/dev/null 2>&1 || echo gone
f() { echo redefined; }; f
k() { echo "in k"; } >kout; k; cat kout
m() ( echo "subshell body"; exit 4 ); m; echo "m=$?"
n() { local a=1; echo "$a"; }; a=0; n; echo "$a"
fact() { if [ $1 -le 1 ]; then echo 1; else echo $(( $1 * $(fact $(($1 - 1))) )); fi; }
fact 10
cnt=0; loop() { while true; do cnt=$((cnt+1)); [ $cnt -ge 3 ] && return 7; done; }; loop; echo "cnt=$cnt status=$?"
brk() { for i in 1 2 3; do [ $i = 2 ] && break; echo $i; done; echo after; }; brk
