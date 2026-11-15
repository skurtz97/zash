# Builtins that run in-shell for $( ) must not leak side effects.
x=1
y=$(echo "${x:=2}${z:=3}"); echo "$y $x [${z-unset}]"
y=$(printf '%s' "$((x+=5))"); echo "$y $x"
y=$(echo a; exit 7); echo "$y $?"
y=$(pwd); [ "$y" = "$PWD" ] && echo pwd-ok
y=$(type echo); echo "$y"
y=$(test -d /; echo $?); echo $y
y=$([ 1 = 2 ]); echo "test status $?"
y=$(false); echo "false status $?"
y=$(echo -n no-newline); echo "[$y]"
y=$(printf 'a\0b' | wc -c | tr -d ' '); echo "$y"
y=$(echo "$(echo "$(echo nested)")"); echo $y
y=$(echo out; echo err >&2) 2>/dev/null; echo "[$y]"
y=$(echo to-stderr >&2) 2>&1; echo "[$y]"
exec 3>&1; y=$(echo to-3 >&3); echo "[$y]"; exec 3>&-
y=$(printf '%s\n' a b c); echo "$y" | wc -l | tr -d ' '
y=$(printf '%05000d' 1); echo ${#y}
y=$(echo ${nope?errmsg}) 2>/dev/null; echo "err status $?"
echo "still running"
y=$(printf '%d' notanumber 2>/dev/null); echo "[$y] $?"
