# shellcheck disable=SC2034,SC2030,SC2031  # fills variables; subshells
# `read` keeps what it reads past a line of a regular file for the next
# `read` (DESIGN.md, "read's read-ahead").  Whatever else uses the file
# offset must still find it just after the last line read: another
# process, a redirection, the shell's own input, `read` from another
# descriptor.  The output is what zash printed before it kept anything.
printf '1\n2\n3\n4\n5\n' >f5
printf 'g1\ng2\ng3\ng4\ng5\n' >g5
: >empty

# Lines of every length up to 4 digits across blocks of 512 bytes to 8K.
i=0
while [ $i -lt 3000 ]; do
    i=$((i + 1))
    echo "line $i"
done >big
n=0 len=0
while IFS= read -r l; do
    n=$((n + 1))
    len=$((len + ${#l}))
    last=$l
done <big
echo "loop $n $len $last"

# A line longer than any block, then one more.
x=xxxxxxxxxx
for _ in 1 2 3 4 5 6 7 8 9 10 11; do x=$x$x; done # 20480 bytes
{ echo "$x"; echo after; } >long
{ read -r a; read -r b; echo "long ${#a} $b"; } <long

# A backslash-newline split between the first two blocks (511 + 1).
y=$(printf '%.511s' "$x")
printf '%s\\\nmore\nnext\n' "$y" >split
{ read a; read b; echo "split ${#a} $b"; } <split

# -d, NUL bytes and a last line without a newline, from a kept block.
printf 'a:b:c\n' >colons
{ read -d : a; read -d : b; read c; echo "d [$a][$b][$c]"; } <colons
printf 'n\000u\000l\nend' >nul
{ read a; read b; echo "nul [$a][$b] $?"; } <nul
{ read -t 5 a; read -t 5 b; echo "t [$a][$b]"; } <f5

# Another process reads on after the line: spawned, forked, exec'd.
{ read a; read b; echo "cat after $a$b:"; cat; } <f5
{ read a; dd bs=1 count=2 2>/dev/null; read c; echo "dd $a $c"; } <f5
while read l; do
    echo "loop $l"
    "$TSH" -c 'read skip'
done <f5
{ read a; (read b; echo "subshell $b"); read c; echo "then $c"; } <f5
{ read a; { read b; echo "bg $b"; } & wait; read c; echo "then $c"; } <f5
{ read a; read b | :; read c; echo "pipeline $a $c"; } <f5
{ read a; b=$(read x; echo "$x"); read c; echo "cmdsub $a $b $c"; } <f5
{ read a; "$TSH" -c 'read b; echo "child $b"; exit 3'; echo "status $?"; read c; echo "then $c"; } <f5
{ read a; "$TSH" -c 'read b; echo "child $b"'; read c; echo "then $c"; } <f5
"$TSH" -c 'read a; echo "exec after $a:"; exec cat' <f5
"$TSH" -c 'read a; echo "last after $a:"; cat' <f5
{ "$TSH" -c 'read a; cat <empty'; read b; echo "redirected exec then $b"; } <f5

# A redirection moving or closing the descriptor.
exec 3<f5
read -u3 a
{ read -u3 b; } 3<g5
read -u3 c
echo "inner [$a][$b][$c]"
exec 3<g5
read -u3 d
echo "reopened [$d]"
exec 3<&-
read -u3 e 2>/dev/null
echo "closed $?"

# Two descriptors on one open file, and on two files in turn.
exec 3<f5 4<&3
read -u3 a
read -u4 b
read -u3 c
read d <&4
echo "shared $a $b $c $d"
exec 3<&- 4<&-
exec 3<f5 4<g5
while read -u3 a && read -u4 b; do printf '%s ' "$a$b"; done
echo
exec 3<&- 4<&-

# The shell reading its own script from the file `read` reads.
cat >self <<'EOF'
read x
this line is data
echo "got: $x"
read y; read z
first
second
echo "then: $y $z"
EOF
"$TSH" <self

# A file open to write too is not kept, so writing through it lands after
# the line.  Opening the file again to write gives back what was kept.
printf '1\n2\n3\n' >rw
exec 3<>rw
read -u3 a
echo X >&3
exec 3<&-
echo "rw [$a]" $(cat rw)
printf '1\n2\n3\n' >t
while read l; do
    echo "trunc $l"
    : >t
done <t
printf '1\n2\n3\n' >t
while read l; do
    echo "append $l"
    [ "$l" = 1 ] && echo 4 >>t
done <t
: >grow
exec 3<grow
read -u3 a
echo "grow $?"
echo more >>grow
read -u3 b
echo "grow [$b] $?"
exec 3<&-
