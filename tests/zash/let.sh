# let and (( )).
let "x = 3 * 4"; echo $x
let x+=1 "y = x * 2"; echo $x $y
let 0; echo "let 0: $?"
let 1; echo "let 1: $?"
let 2>/dev/null; echo "no args: $?"
((x > 10)) && echo "x > 10"
((x < 10)) || echo "not x < 10"
((z = x + 1)); echo $z
(( z++ )); echo $z
((0)); echo "((0)): $?"
(( 5 )); echo "((5)): $?"
i=0; while ((i < 3)); do echo "i=$i"; ((i++)); done
if ((i == 3)); then echo three; fi
((a = (1 + 2) * 3)); echo $a
(( b = a > 5 ? 1 : 0 )); echo $b
n=4; (( $n * 2 == 8 )) && echo expanded
(( ${n} + 1 )) && echo braced
((x=1)) >/dev/null; echo "redir: $x"
# These are nested subshells, not arithmetic.
((echo nested); echo subshells)
((echo a) | tr a b)
( (echo spaced) )
((true) && echo and)
((false); echo "st=$?")
echo "$((1 + 2))"
set -e; ((0)) || echo "tested: no exit"; ((1)); echo still-here
