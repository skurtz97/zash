# Pathname expansion recurses once per path component. A pattern with very
# many components must not overflow the stack: glob_from() gives up when the
# stack is nearly spent, as pattern matching already does, and the word is
# left unexpanded.
# The pattern is built by doubling (2^18 = 262144 components): z/OS awk
# cannot hold a string this long ("insufficient memory for string storage").
pat=a/
while [ ${#pat} -lt 400000 ]; do
    pat=$pat$pat
done
pat=$pat*
: $pat
echo "alive:$?"
