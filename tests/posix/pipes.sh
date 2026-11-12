seq() { awk "BEGIN { for (i = $1; i <= $2; i++) print i }"; }
echo a | cat
echo a | cat | cat | cat
echo a b c | tr ' ' '\n' | sort -r | tr '\n' ' '; echo
true | false; echo $?
false | true; echo $?
! true; echo $?
! false; echo $?
! true | false; echo $?
echo x | (cat; echo y)
echo x | { cat; echo y; }
{ echo 1; echo 2; } | wc -l | tr -d ' '
for i in a b; do echo $i; done | tr a-z A-Z
while read x; do echo "r:$x"; done <<EOF | sort -r
1
2
EOF
if true; then echo t; fi | cat
f() { echo f1; cat; }; echo in | f
echo out | f | f
printf 'a\nb\n' | while read l; do echo "<$l>"; done
seq 1 5000 | tail -1
echo a |
  cat
true && echo and | cat
false || echo or | cat
exit 3 | true; echo "after $?"
: | : | : ; echo $?
x=$(echo a | tr a b); echo $x
echo "$(echo nested | cat)" | cat
printf '%s\n' c b a | sort | head -1
cat /dev/null | wc -c | tr -d ' '
(exit 5) | (exit 6); echo $?
printf '%0100000d\n' 0 | wc -c | tr -d ' '
printf '%0100000d\n' 0 | { read big; echo ${#big}; }
printf '%0100000d\n' 0 | true; echo "writer ignored $?"
echo a | echo b | cat
printf '%0100000d\n' 0 | echo mid | cat
echo small | { read s; echo "[$s]"; }
x=before; echo y | x=after; echo "pipe status $?"
nonexistent_cmd_q 2>/dev/null | cat; echo "nf first $?"
echo z | nonexistent_cmd_q 2>/dev/null; echo "nf last $?"
(echo "${unset_var?msg}" | cat) 2>/dev/null; echo "err stage $?"
