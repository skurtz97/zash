# read.
printf 'a b c\n' | { read x y; echo "<$x><$y>"; }
printf 'a b c\n' | { read x; echo "<$x>"; }
printf '  lead trail  \n' | { read x; echo "<$x>"; }
printf '  lead trail  \n' | { IFS= read x; echo "<$x>"; }
printf 'a\\ b c\n' | { read x y; echo "<$x><$y>"; }
printf 'a\\ b c\n' | { read -r x y; echo "<$x><$y>"; }
printf 'cont\\\nnued\n' | { read x; echo "<$x>"; }
printf 'no newline' | { read x; echo "status=$? <$x>"; }
printf '' | { read x; echo "empty status=$? <$x>"; }
printf 'a:b:c\n' | { IFS=: read x y z; echo "<$x><$y><$z>"; }
printf 'a::c\n' | { IFS=: read x y z; echo "<$x><$y><$z>"; }
printf 'a:b:c:d\n' | { IFS=: read x y; echo "<$x><$y>"; }
printf 'a b\n' | { read x y z; echo "<$x><$y><${z-unset}>"; }
printf 'one\ntwo\nthree\n' | { read a; read b; echo "$b"; cat; }
printf 'v\n' | { read 1bad 2>/dev/null; echo "badname=$?"; }
{ read l1; read l2; } <<END
first
second
END
echo "$l1/$l2"
printf 'a b\n' >in; read p q <in; echo "$p-$q"
n=0
while IFS= read -r line; do n=$((n + 1)); done <<'END'
 one
two\
three
END
echo "lines=$n"
printf 'x y\n' | while read a b; do echo "$b $a"; done
