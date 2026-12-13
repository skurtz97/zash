# An alias is not expanded again inside its own text, even when that text
# ends at the word that names it (FreeBSD parser/alias8, alias13).
alias echo=echo
echo plain
x=`eval echo backquoted`
echo "$x"
alias a=b b=a
a 2>/dev/null || echo "a: not found"
unalias -a
alias command=command
alias true='echo bad'
eval 'command true'
echo "command true: $?"
# A value ending in a blank still lets the next word be an alias.
unalias -a
alias x='echo ' y=word
x y
alias say='echo '
say say
