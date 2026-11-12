ls >/dev/null
ls / >/dev/null 2>&1
x=$(ls /)
ls / | cat >/dev/null
ls / | cat | cat >/dev/null
cat <<E >/dev/null
here
E
V=1 ls >/dev/null
ls >/dev/null &
wait
