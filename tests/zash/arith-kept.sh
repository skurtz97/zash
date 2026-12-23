# An expression in the script remembers its compiled form. More of them
# than there are places for, so that they push each other out; one that runs
# itself; and one that failed the time before.
s='t=0; for r in 1 2 3 4; do '
i=0; while [ $i -lt 200 ]; do s="$s t=\$((t + $i * r)); u$i=\$((r + $i));"; i=$((i + 1)); done
eval "$s done"; echo "$t $u0 $u77 $u199"
f() { [ $1 -le 1 ] && r=1 || { f $(($1 - 1)); r=$((r * $1)); }; }; f 10; echo $r
x='y + 1' y='z * 2' z=3; for i in 1 2 3; do echo $((x)) $((y)) $((x + y)); z=$((z + 1)); done
g() { echo $((10 / d)); }; for d in 5 0 2 0 1; do (g) 2>/dev/null || echo failed; done
for d in 5 2 1; do g; done
n=0; while ((n < 5)); do ((n += 2, m = n)); done; echo $n $m
h() { v=$((v + 1)); }; v=1; h; h; h; unset v; h; h; h; v=abc abc=41; h; echo $v
for i in 1 2 3; do eval "echo \$((i * $i))" $((i * i)); done
