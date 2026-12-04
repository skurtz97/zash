# A variable whose value names another is evaluated through the chain, as in
# ksh and bash.  A chain 500 deep works (bash allows 1024); a cycle is still
# an error, not a hang or a crash.
a0=7
i=1
while [ "$i" -le 500 ]; do
    eval "a$i=a$((i - 1))"
    i=$((i + 1))
done
echo $((a500 + 1))

out=$("$TSH" -c 'a=b; b=a; echo $((a))' 2>&1)
echo "status $?: ${out#*line 1: }"
