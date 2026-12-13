# Parameter and grammar edges from NetBSD's suite.

# ${#op...}: $# with an operator, not the length of $? or $-.
set -- a b c
echo ${#?bogus} ${#-x} ${#+y} ${#:-z}
echo ${#?} ${#-} ${##}

# An empty subshell is a syntax error.
(eval '()') 2>/dev/null || echo "() rejected"
(eval '(   )') 2>/dev/null || echo "(   ) rejected"

# `( jobs )` and `( echo "$(jobs)" )` have no jobs to list.
sleep 1 &
(jobs)
(printf '[%s]\n' "$(jobs)")
wait
