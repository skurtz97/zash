# A word inside an expansion assigns to the parameter being expanded. The
# value is the one from before, as in bash; it was read after it was freed.
x=abcdef; echo "1 ${x%$((x=5))} $x"
x=abcdef; echo "2 ${x#${x:=q}$((x=7))} $x"
x=abcdef; echo "3 ${x:$((x=2)):3} $x"
x=abcabc; echo "5 ${x/b/$((x=8))} $x"
x=abcabc; echo "6 ${x//b/$((x=8))} $x"
x=aXbXc; echo "24 ${x%%X$((x=5))*} ${x:-$((x=1))}"
x='x=5, x+1'; echo "25 $((x)) $x"
x='y=x=7, y'; echo "26 $((x + 0))"
x=abcabc; echo "27 ${x/#$((x=1))/q} ${x/%b/$((x=3))} $x"
x=abcdef; echo "28 ${x:1:$((x=2))} ${x}"
x=abcdef; echo "29 ${x:x=1:3} ${x}"
# New values in the space of the old one, and values made from the old one.
x=hello; x=$x; echo "7 $x"; x=${x#he}; echo "8 $x"; x=$x$x$x$x$x$x$x$x; echo "9 $x"
f() { local x=1; x=22; x=333; echo "10 $x"; }
x=out; f; echo "11 $x"; x=in; echo "12 $x"
x=abc; (x=zz; echo "13 $x"); y=$(x=q; echo $x); echo "14 $x $y"
export x=one; x=two; sh -c 'echo "15 $x"'; x=three; sh -c 'echo "16 $x"'
unset x; sh -c 'echo "17 ${x-unset}"'
