# `!` does not act on a break, continue or return: the jump comes first.
while :; do
	! break
	echo not-reached
done
echo "break: $?"
for i in 1 2; do
	! continue
	echo not-reached
done
echo "continue: $?"
f() { ! return 3; }
f
echo "return: $?"
