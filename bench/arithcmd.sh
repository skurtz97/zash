# The Korn-style arithmetic commands: (( )), let and integer variables.
# Shells without them (dash) are reported as n/a: the probe below exits.
(eval "((1))") 2>/dev/null || exit 3
typeset -i n=0
i=0
sum=0
while ((i < 200000)); do
    ((sum += i * 2))
    let "i = i + 1"
    n=n+1
done
echo "$i $sum $n"
