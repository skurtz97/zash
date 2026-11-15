# The text `jobs` shows for each kind of command (rebuilt from the tree).
x=a
for i in 1 2 3; do :; done
{ sleep 5; echo "a b"; } &
if true; then sleep 5; else :; fi &
while false; do :; done; until true; do :; done
while sleep 5; do break; done &
for x in a 'b c' $HOME; do sleep 5; done &
case $x in a | b) sleep 5 ;; *) : ;; esac &
( sleep 5 ) &
! sleep 5 &
sleep 5 | cat >/dev/null &
sleep 5 2>/dev/null 3<&0 &
x=1 y="two words" sleep 5 &
sleep 5 && echo "$x" "${x:-d}" "${#x}" "${x#?}" $(echo s) $((1 + 2)) &
f() { sleep 5; }; f &
[[ -n $x && $x == a* ]] && sleep 5 &
((${#x} > 0)) && sleep 5 &
jobs | sed 's/^\[[0-9]*\] [-+ ] *Running *//'
kill $(jobs -p) 2>/dev/null
wait
