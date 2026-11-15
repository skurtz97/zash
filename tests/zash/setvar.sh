# setvar: assign to a variable named by an argument (FreeBSD sh).
setvar v "a b; echo injected"; echo "[$v]"
setvar w '$(echo no) `echo no` $HOME'; echo "[$w]"
put() { setvar "$1" "$2"; }
put name value; echo "$name"
put name ''; echo "[$name]"
setvar 'x; echo bad' y 2>/dev/null; echo "status=$?"
setvar 1x y 2>/dev/null; echo "status=$?"
setvar only-one 2>/dev/null; echo "status=$?"
readonly r=1; (setvar r 2) 2>/dev/null; echo "ro status=$? r=$r"
f() { local l; setvar l inner; echo "$l"; }; l=outer; f; echo "$l"
