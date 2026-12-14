# Arithmetic that NetBSD's suite checks and zash got wrong.

# The middle operand of ?: is a full expression, commas included (as in C).
echo $(( ( 0 , 3 ) ? 7 , 8 / 2 : ( 11 , 13 ) ))
i=0
while [ $i -lt 3 ]; do
	echo $(( i < 2 ? 1, 2 : 3 )) # compiled after the first pass
	i=$((i + 1))
done

# Under set -u, reading an unset variable is an error here too, as in
# bash, ksh and FreeBSD sh: ++, --, op= and a plain reference.  A branch
# that is not evaluated reads nothing, and assigning reads nothing.
(set -u; echo $(( X++ ))) 2>/dev/null || echo "post-increment: error"
(set -u; echo $(( --X ))) 2>/dev/null || echo "pre-decrement: error"
(set -u; unset x; echo $(( x += 3 ))) 2>/dev/null || echo "op-assign: error"
(set -u; echo $(( y ))) 2>/dev/null || echo "plain reference: error"
(set -u; echo $(( 0 ? z++ : 5 )) $(( 0 && w )) $(( v = 2 )))
