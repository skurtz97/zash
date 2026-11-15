f() { local x=in y; echo "$x [${y-unset}]"; x=changed; g; echo "$x"; }
g() { echo "g sees $x"; x=by-g; }
x=global; f; echo "$x"
h() { local x; x=1; local x=2; echo $x; }; h; echo "$x"
k() { local a=1 b=2; echo $a $b; local; }; k | sort | tr '\n' ' '; echo
r() { local n=$1; [ $n -gt 0 ] && r $((n-1)); echo -n "$n "; }; r 3; echo
(local x) 2>/dev/null; echo "local outside function $?"
u() { local x; unset x; echo "[${x-unset}]"; }; u; echo $x
e() { local x=exp; export x; $TSH -c 'echo $x'; }; e; $TSH -c 'echo "[${x-not exported}]"'
o() { local IFS=:; set -- a:b; echo $1; }; o; set -- 'a b'; echo $1
ro() { local -; set -e 2>/dev/null; }; echo ok
p() { local "$@"; echo "$v1 $v2"; }; p v1=a v2='b c'
