# typeset -f prints the word of "${x-word}" so that it reads back the same:
# inside double quotes single quotes are literal, so quoted text there
# must be written with backslashes.
g() { echo "${x-c d}" "${x:-a\"b\$c\`d}" "${x+$y z}" "${x#'*'}" "${x%"a b"}"; }
a=$(typeset -f g)
echo "$a"
eval "$a"
b=$(typeset -f g)
[ "$a" = "$b" ] && echo round-trip=ok
y=Y
g
x='*a b'
g
