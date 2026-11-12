echo small | cat >/dev/null
printf '%0100000d' 0 | cat >/dev/null
printf '%0100000d\n' 0 | { read x; }
echo a | echo b | cat >/dev/null
nonexistent_cmd_pp 2>/dev/null | cat
x=$(nonexistent_cmd_pp 2>/dev/null)
echo "$(echo "$(ls / | cat)")" >/dev/null
