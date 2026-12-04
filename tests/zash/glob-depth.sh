# Pathname expansion recurses once per path component. A pattern with very
# many components must not overflow the stack: glob_from() gives up when the
# stack is nearly spent, as pattern matching already does, and the word is
# left unexpanded.
pat=$(awk 'BEGIN { for (i = 0; i < 200000; i++) s = s "a/"; print s "*" }')
: $pat
echo "alive:$?"
