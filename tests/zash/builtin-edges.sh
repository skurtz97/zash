# Builtins that FreeBSD's suite checks and zash got wrong.

# $? in eval's string is the status before eval, or a command
# substitution's in its arguments; a string with no command returns 0.
false; eval 'echo "eval after false: $?"'
true; eval 'echo "eval with \$(false): $?"' $(false)
false; eval ''; echo "empty eval: $?"
eval false; echo "eval false: $?"

# command -v and -V name a utility by an absolute pathname, even when a
# PATH entry is relative.
mkdir -p d && printf '#!/bin/sh\n' > d/tool && chmod +x d/tool
here=$(pwd)
v=$(cd d && PATH=. command -v tool)
[ "$v" = "$here/d/tool" ] && echo "command -v: absolute"
V=$(cd d && PATH=. command -V tool)
[ "$V" = "tool is $here/d/tool" ] && echo "command -V: absolute"

# builtin runs the builtin even over a function, and fails for anything
# that is not one.
pwd() { echo "the function"; }
[ "$(builtin pwd)" = "$here" ] && echo "builtin pwd: the builtin"
unset -f pwd
builtin nosuchtool 2>/dev/null || echo "builtin nosuchtool: fails"

# exec -- with only redirections keeps them, as exec without -- does.
(exec -- >/dev/null; echo "exec --: not kept")
echo "exec --: done"

# local -- is accepted.
f() { local -- x; x=2; echo "local --: x=$x"; }
x=1; f; echo "after f: x=$x"

# read -t that times out assigns what it read (nothing) and is over 128.
mkfifo fifo
{ sleep 3; } > fifo &
exec 3< fifo
v=old
read -t 1 v <&3
r=$?
[ "$r" -gt 128 ] && echo "read -t: status over 128, v=[$v]"
exec 3<&-
wait

# A background command keeps the stdin an enclosing command redirected.
echo from-file > in
{ cat & wait; } < in
