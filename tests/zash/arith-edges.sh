# Arithmetic that NetBSD's suite checks and zash got wrong.

# The middle operand of ?: is a full expression, commas included (as in C).
echo $(( ( 0 , 3 ) ? 7 , 8 / 2 : ( 11 , 13 ) ))
i=0
while [ $i -lt 3 ]; do
	echo $(( i < 2 ? 1, 2 : 3 )) # compiled after the first pass
	i=$((i + 1))
done

# Under set -u, ++, -- and op= on an unset variable are errors; a plain
# reference still reads 0.
(set -u; echo $(( X++ ))) 2>/dev/null || echo "post-increment: error"
(set -u; echo $(( --X ))) 2>/dev/null || echo "pre-decrement: error"
(set -u; unset x; echo $(( x += 3 ))) 2>/dev/null || echo "op-assign: error"
(set -u; echo $(( y )) $(( 0 ? z++ : 5 )))
