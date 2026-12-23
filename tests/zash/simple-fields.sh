# Words that are nothing but one parameter: split, matched and kept as ever.
n() { echo "$#:$*"; }
touch f1 f2
v='a b'; n $v "$v"; v=; n $v "$v" x; unset v; n $v "$v" x; v='f*'; n $v "$v"
v='f[12]'; n $v; v='f?'; n $v; (set -f; n $v); v='a\*b'; n $v "$v"; v='f\1'; n $v
v=12345678901234567890123456789012; n $v; v=${v}3; n $v "$v"; v="$v x"; n $v
IFS=:; v=a:b; n $v "$v"; v=:a; n $v; v='a b'; n $v; IFS=1; v=212; n $v "$v"
IFS=; v='a b'; n $v; unset IFS; v='a	b'; n $v
set -- 'p q' r 's*' ''; n $1 "$1" $2 $3 "$4" $4 $9 "$9"
i=1; n $i $((i = 5)) $i "$i" $((i = 77)) $i
(set -u; n $v; n $nope) 2>/dev/null; echo "u $?"; n $0 | sed 's/:.*//'
n $RANDOM | sed 's/:.*//'; n $LINENO "$LINENO"
