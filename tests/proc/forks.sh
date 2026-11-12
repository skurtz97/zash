(echo subshell) >/dev/null
x=$(echo a; echo b)
x=$(f() { :; }; f)
for i in 1 2; do echo $i; done | cat >/dev/null
{ echo a; } | cat >/dev/null
(exit 1) | cat
{ :; } &
wait
t=$(test -d / && echo yes)
