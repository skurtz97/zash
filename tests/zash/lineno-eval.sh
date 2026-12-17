# $LINENO in text that eval, a trap or a . file runs is the line in the
# file: the eval's line plus the line within its text.  0.8.0 counted
# from wherever the parser had got to, one line too far at the top level
# and the caller's line inside a function.
eval 'echo "eval on 5: $LINENO"'
eval 'echo "eval on 6: $LINENO"
echo "second line, 7: $LINENO"'
f() {
    eval 'echo "eval in f on 9: $LINENO"'
}
:
f
eval 'eval "echo nested on 13: \$LINENO"'
x=$(eval 'echo "in \$( ) on 14: $LINENO"'); echo "$x"
trap 'echo "USR1 trap, kill on 16: $LINENO"' USR1
kill -USR1 $$
trap - USR1
printf 'g() {\n    eval "echo eval on line 2 of the . file: \\$LINENO"\n}\n' >dotf
. ./dotf
g
eval 'echo "after the evals, 21: $LINENO"'; echo "same line, 21: $LINENO"
eval 'true
nosuch_lineno_eval'
h() {
    eval nosuch_lineno_in_h
}
h
trap 'echo "EXIT trap, last command on 29: $LINENO"' EXIT
echo end
