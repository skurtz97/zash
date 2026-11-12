# $(a | b) spawns its stages directly: no subshell is forked.
x=$(ls / | cat); [ -n "$x" ] && echo captured
x=$(echo hello | tr a-z A-Z); echo $x
x=$(printf '%s\n' c a b | sort | head -1); echo $x
x=$(ls / | cat | wc -l | tr -d ' '); [ "$x" -gt 0 ] && echo counted
x=$(echo a | echo b); echo $x
x=$(awk 'BEGIN { for (i = 0; i < 20000; i++) print "line", i }' | cat | wc -l | tr -d ' '); echo $x
x=$(printf '%0100000d\n' 0 | cat); echo ${#x}
x=$(false | true); echo $?
x=$(true | false); echo $?
x=$(nonexistent_cmd_cp 2>/dev/null | cat); echo "[$x] $?"
v=1; x=$(echo "${v:=2}${w:=3}" | cat); echo "$x [${w-unset}]"
